// FSR 1 al presentar (ver fsr.h). Todo en el hilo que presenta, con executor_mutex() tomado por quien llama.

#include "nnsdk/nvn/fsr.h"

#include <cmath>
#include <cstring>

#include "nnsdk/nvn/flags.h"
#include "nnsdk/nvn/hdr.h"
#include "nnsdk/nvn/commands.h"
#include "nnsdk/nvn/nvn.h"
#include "nnsdk/nvn/present_image.h"
#include "nnsdk/nvn/shaders/spirv.h"

namespace nvn::fsr {
namespace {

uint32_t as_uint(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

uint32_t find_memory(uint32_t bits, VkMemoryPropertyFlags props) {
    const VkPhysicalDeviceMemoryProperties& m = vk()->memory;
    for (uint32_t k = 0; k < m.memoryTypeCount; k++)
        if ((bits & (1u << k)) && (m.memoryTypes[k].propertyFlags & props) == props) return k;
    return UINT32_MAX;
}

class Fsr {
public:
    void release_if_resized(VkExtent2D out, VkFormat format) {
        if (!out_.image || (extent_.width == out.width && extent_.height == out.height && format_ == format)) return;
        // Called between pictures, before either producer records. Retire the shared working
        // images only when the actual output rectangle changes.
        VkContext* c = vk();
        std::lock_guard lock(vk_queue_mutex());
        if (vkQueueWaitIdle(c->queue) != VK_SUCCESS) { fail("vkQueueWaitIdle"); return; }
        release(mid_);
        release(out_);
        extent_ = {};
    }
    bool record(VkCommandBuffer cmd, VkImageView src, VkExtent2D in, VkExtent2D viewport, VkImage dst, VkFormat format,
                VkExtent2D out, VkOffset2D at, VkFramebuffer frame, const hdr::Brightness* final_pass) {
        const bool hdr10 = format == kHdr10Format;
        if (failed_ || !src || (!hdr10 && (format != VK_FORMAT_R8G8B8A8_UNORM || NVN_FLAG("no_fsr")))) return false;
        if (!setup()) return false;
        const bool draws = hdr10 ? final_pass || draws_hdr10(frame) : frame && rcas_draw_.pipeline && !NVN_FLAG("no_fsr_draw");
        const bool scales = !hdr10 && !(in.width == out.width && in.height == out.height && viewport.width == out.width &&
                                        viewport.height == out.height && !NVN_FLAG("fsr_same_size"));
        if ((!draws || scales) && !images(out, format)) return false;

        // Lo de antes en la cola (el frame del juego, el FSR del frame anterior que leía estas imágenes) antes que esto.
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, kPipelineStages, 0, 1, &mb, 0, nullptr, 0, nullptr);

        if (hdr10) {
            float constants[11] = {float(viewport.width) / in.width / out.width,
                                   float(viewport.height) / in.height / out.height, white_nits(), 0,
                                   float(at.x), float(at.y)};
            if (draws) {
                if (final_pass) memcpy(constants + 8, final_pass, sizeof *final_pass);
                draw(cmd, final_pass ? hdr10_final_ : hdr10_draw_, format, src, frame, constants, sizeof constants, {at, out});
                return true;
            }
            dispatch(cmd, hdr10_, src, out_.view, constants, sizeof constants, out);
            copy_out(cmd, dst, out, at);
            return true;
        }
        if (antialias(cmd, src, in)) {
            src = aa_.view;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, kPipelineStages, 0, 1, &mb, 0, nullptr, 0, nullptr);
        }

        // EASU: de src (in) a mid_ (out). Las constantes, como FsrEasuCon de ffx_fsr1.h.
        // con0 va con la zona que se escala (viewport) y el resto con el tamaño de la textura, como en FsrEasuCon.
        const float iw = static_cast<float>(in.width), ih = static_cast<float>(in.height);
        const float vw = static_cast<float>(viewport.width), vh = static_cast<float>(viewport.height);
        const float ow = static_cast<float>(out.width), oh = static_cast<float>(out.height);
        const uint32_t easu[16] = {as_uint(vw / ow), as_uint(vh / oh), as_uint(0.5f * vw / ow - 0.5f), as_uint(0.5f * vh / oh - 0.5f),
                                   as_uint(1.0f / iw), as_uint(1.0f / ih), as_uint(1.0f / iw), as_uint(-1.0f / ih),
                                   as_uint(-1.0f / iw), as_uint(2.0f / ih), as_uint(1.0f / iw), as_uint(2.0f / ih),
                                   as_uint(0.0f), as_uint(4.0f / ih), 0, 0};
        if (scales) {
            dispatch(cmd, easu_, src, mid_.view, easu, sizeof easu, out);
            src = mid_.view;
        }
        VkMemoryBarrier rw{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        rw.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        rw.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, kPipelineStages, 0, 1, &rw, 0, nullptr, 0, nullptr);

        // RCAS: a la pantalla o a out_, con la nitidez en "stops" (0 = la máxima; 0,25 un poco menos, sin halos).
        const uint32_t rcas[6] = {as_uint(std::exp2(-0.25f)), 0, 0, 0, static_cast<uint32_t>(at.x), static_cast<uint32_t>(at.y)};
        if (draws) {
            draw(cmd, rcas_draw_, format, src, frame, rcas, sizeof rcas, {at, out});
            return true;
        }
        dispatch(cmd, rcas_, src, out_.view, rcas, sizeof rcas, out);
        copy_out(cmd, dst, out, at);
        return true;
    }

    bool draws_hdr10(VkFramebuffer frame) const { return frame && hdr10_draw_.pipeline && !NVN_FLAG("no_hdr_draw"); }

private:
    void copy_out(VkCommandBuffer cmd, VkImage dst, VkExtent2D out, VkOffset2D at) {
        VkMemoryBarrier rw{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        rw.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        rw.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &rw, 0, nullptr,
                             0, nullptr);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {out.width, out.height, 1};
        region.dstOffset = {at.x, at.y, 0};
        vkCmdCopyImage(cmd, out_.image, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    static void release(Image& img) {
        const auto device = vk()->device;
        vkDestroyImageView(device, img.view, nullptr);
        vkDestroyImage(device, img.image, nullptr);
        vkFreeMemory(device, img.memory, nullptr);
        img = {};
    }
    struct Pass {
        VkPipeline pipeline = VK_NULL_HANDLE;
    };

    bool fail(const char* why) {
        NVN_LOG("fsr: %s; se escala con el blit de siempre\n", why);
        failed_ = true;
        return false;
    }

    bool setup() {
        if (layout_) return true;
        VkContext* c = vk();
        if (!c->push_descriptor) return fail("sin VK_KHR_push_descriptor");
        push_ = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR"));
        if (!push_) return fail("sin vkCmdPushDescriptorSetKHR");
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(c->device, &si, nullptr, &sampler_) != VK_SUCCESS) return fail("vkCreateSampler");
        const VkDescriptorSetLayoutBinding b[2] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kStages, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dl.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
        dl.bindingCount = 2;
        dl.pBindings = b;
        if (vkCreateDescriptorSetLayout(c->device, &dl, nullptr, &set_layout_) != VK_SUCCESS)
            return fail("vkCreateDescriptorSetLayout");
        const VkPushConstantRange pc{kStages, 0, 64};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &set_layout_;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(c->device, &pl, nullptr, &layout_) != VK_SUCCESS) return fail("vkCreatePipelineLayout");
        // En FP16 si el dispositivo lo tiene (shaderFloat16 y shaderInt16, que vk.cpp enciende si están): el Adreno 650 hace
        // el doble de FP16 por ciclo y el EASU es casi todo aritmética. <datos>/fsr_fp32 (al arrancar): los de FP32.
        bool half = vk()->shader_float16 && !NVN_FLAG("fsr_fp32");
        if (half && !(pipeline(easu_, k_fsr_easu_h_spv, sizeof k_fsr_easu_h_spv) &&
                      pipeline(rcas_, k_fsr_rcas_h_spv, sizeof k_fsr_rcas_h_spv)))
            half = false;
        if (!half &&
            (!pipeline(easu_, k_fsr_easu_spv, sizeof k_fsr_easu_spv) || !pipeline(rcas_, k_fsr_rcas_spv, sizeof k_fsr_rcas_spv)))
            return fail("no se crearon sus pipelines");
        NVN_LOG("fsr: listo (EASU + RCAS, %s)\n", half ? "FP16" : "FP32");
        if (hdr::wanted() && !pipeline(hdr10_, k_hdr10_spv, sizeof k_hdr10_spv)) return fail("no HDR10 pipeline");
        if (hdr::wanted() && !(draw_pipeline(hdr10_final_, k_hdr10_final_spv, sizeof k_hdr10_final_spv, kHdr10Format) &&
                               draw_pipeline(hdr10_draw_, k_hdr10_draw_spv, sizeof k_hdr10_draw_spv, kHdr10Format)))
            NVN_LOG("hdr10: no pipeline to draw with; computed and copied\n");
        if (!hdr::wanted() && !draw_pipeline(rcas_draw_, k_fsr_rcas_draw_spv, sizeof k_fsr_rcas_draw_spv, VK_FORMAT_R8G8B8A8_UNORM))
            NVN_LOG("fsr: no pipeline to draw with; computed and copied\n");
        if (!pipeline(fxaa_, k_fxaa_spv, sizeof k_fxaa_spv)) NVN_LOG("fxaa: its pipeline could not be made; off\n");
        return true;
    }

    static VkShaderModule shader(const uint32_t* code, size_t size) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = size;
        mi.pCode = code;
        VkShaderModule module;
        return vkCreateShaderModule(vk()->device, &mi, nullptr, &module) == VK_SUCCESS ? module : VK_NULL_HANDLE;
    }

    bool pipeline(Pass& pass, const uint32_t* code, size_t size) {
        VkContext* c = vk();
        const VkShaderModule module = shader(code, size);
        if (!module) return false;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = layout_;
        const VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, nullptr, &pass.pipeline);
        vkDestroyShaderModule(c->device, module, nullptr);
        return r == VK_SUCCESS;
    }

    // One triangle over the whole viewport, for present_pass
    bool draw_pipeline(Pass& pass, const uint32_t* code, size_t size, VkFormat format) {
        const VkDevice device = vk()->device;
        const VkRenderPass target = present_pass(format, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
        const VkShaderModule vertex = shader(k_whole_target_spv, sizeof k_whole_target_spv), fragment = shader(code, size);
        VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                     {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[0].pName = stages[1].pName = "main";
        const VkPipelineVertexInputStateCreateInfo no_vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo triangles{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        triangles.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState written{};
        written.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                 VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &written;
        const VkDynamicState at_draw[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = at_draw;
        VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gi.stageCount = 2;
        gi.pStages = stages;
        gi.pVertexInputState = &no_vertices;
        gi.pInputAssemblyState = &triangles;
        gi.pViewportState = &viewport;
        gi.pRasterizationState = &raster;
        gi.pMultisampleState = &samples;
        gi.pColorBlendState = &blend;
        gi.pDynamicState = &dynamic;
        gi.layout = layout_;
        gi.renderPass = target;
        const bool ok = target && vertex && fragment &&
                        vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gi, nullptr, &pass.pipeline) == VK_SUCCESS;
        vkDestroyShaderModule(device, vertex, nullptr);
        vkDestroyShaderModule(device, fragment, nullptr);
        return ok;
    }

    bool image(Image& img, VkExtent2D extent, VkImageUsageFlags usage, VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
        VkContext* c = vk();
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D;
        ii.format = format;
        ii.extent = {extent.width, extent.height, 1};
        ii.mipLevels = ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT;
        ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = usage;
        ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(c->device, &ii, nullptr, &img.image) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(c->device, img.image, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(c->device, &ai, nullptr, &img.memory) != VK_SUCCESS ||
            vkBindImageMemory(c->device, img.image, img.memory, 0) != VK_SUCCESS)
            return false;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return vkCreateImageView(c->device, &vi, nullptr, &img.view) == VK_SUCCESS;
    }

    bool images(VkExtent2D out, VkFormat format) {
        if (out_.image) return extent_.width == out.width && extent_.height == out.height && format_ == format;
        const VkFormat stored = format == kHdr10Format ? VK_FORMAT_R32_UINT : format;  // (the GPU may not store 10 bits)
        if (!image(mid_, out, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
            !image(out_, out, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, stored)) {
            release(mid_);
            release(out_);
            return fail("no se crearon sus imágenes");
        }
        extent_ = out;
        format_ = format;
        pending_layout_ = true;
        return true;
    }

    // FXAA (<data>/fxaa, live) from src to aa_, which is then what gets scaled
    bool antialias(VkCommandBuffer cmd, VkImageView src, VkExtent2D in) {
        if (!NVN_FLAG("fxaa") || !fxaa_.pipeline) return false;
        if (!aa_.image) {
            if (!image(aa_, in, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
                release(aa_);
                fxaa_ = {};
                NVN_LOG("fxaa: its image could not be made; off\n");
                return false;
            }
            aa_extent_ = in;
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = aa_.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &b);
        }
        if (aa_extent_.width != in.width || aa_extent_.height != in.height) return false;  // a picture of another size
        dispatch(cmd, fxaa_, src, aa_.view, nullptr, 0, in);
        return true;
    }

    void dispatch(VkCommandBuffer cmd, const Pass& pass, VkImageView src, VkImageView dst, const void* constants,
                  uint32_t size, VkExtent2D out) {
        if (pending_layout_) {  // la primera vez: de UNDEFINED a GENERAL
            pending_layout_ = false;
            VkImageMemoryBarrier b[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
            for (int k = 0; k < 2; k++) {
                b[k].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                b[k].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                b[k].newLayout = VK_IMAGE_LAYOUT_GENERAL;
                b[k].srcQueueFamilyIndex = b[k].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b[k].image = k ? out_.image : mid_.image;
                b[k].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            }
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 2, b);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.pipeline);
        VkDescriptorImageInfo in{sampler_, src, VK_IMAGE_LAYOUT_GENERAL}, store{VK_NULL_HANDLE, dst, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[0].pImageInfo = &in;
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[1].pImageInfo = &store;
        push_(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 2, w);
        if (size) vkCmdPushConstants(cmd, layout_, kStages, 0, size, constants);
        vkCmdDispatch(cmd, (out.width + 15) / 16, (out.height + 15) / 16, 1);  // 64 hilos, 16x16 píxeles cada grupo
    }

    void draw(VkCommandBuffer cmd, const Pass& pass, VkFormat format, VkImageView src, VkFramebuffer frame, const void* constants,
              uint32_t size, VkRect2D area) {
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = present_pass(format, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
        begin.framebuffer = frame;
        begin.renderArea = area;
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline);
        const VkViewport viewport{float(area.offset.x), float(area.offset.y), float(area.extent.width),
                                  float(area.extent.height), 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &area);
        const VkDescriptorImageInfo in{sampler_, src, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet source{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        source.descriptorCount = 1;
        source.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        source.pImageInfo = &in;
        push_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &source);
        vkCmdPushConstants(cmd, layout_, kStages, 0, size, constants);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    static constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    static constexpr VkPipelineStageFlags kPipelineStages =
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    bool failed_ = false, pending_layout_ = false;
    PFN_vkCmdPushDescriptorSetKHR push_ = nullptr;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    Pass easu_, rcas_, fxaa_, hdr10_, hdr10_draw_, hdr10_final_, rcas_draw_;
    Image mid_, out_, aa_;
    VkExtent2D extent_{}, aa_extent_{};
    VkFormat format_ = VK_FORMAT_UNDEFINED;
};

Fsr g_fsr;

}  // namespace

// The light of the game's white. 203 is ITU-R BT.2408's
float white_nits() {
    if (NVN_FLAG("hdr_white_100")) return 100;
    if (NVN_FLAG("hdr_white_150")) return 150;
    if (NVN_FLAG("hdr_white_300")) return 300;
    if (NVN_FLAG("hdr_white_400")) return 400;
    return 203;
}

bool draws_hdr10(VkFramebuffer frame) { return g_fsr.draws_hdr10(frame); }

void release_if_resized(VkExtent2D output, VkFormat format) { g_fsr.release_if_resized(output, format); }

bool record(VkCommandBuffer cmd, VkImageView src, VkExtent2D src_extent, VkExtent2D viewport, VkImage dst,
            VkFormat dst_format, VkExtent2D dst_extent, VkOffset2D dst_offset, VkFramebuffer frame,
            const hdr::Brightness* final_pass) {
    return g_fsr.record(cmd, src, src_extent, viewport, dst, dst_format, dst_extent, dst_offset, frame, final_pass);
}

}  // namespace nvn::fsr
