#include "linux/overlay.h"

#include "nnsdk/host.h"
#include "nnsdk/nvn/commands.h"
#include "nnsdk/nvn/nvn.h"
#include "nnsdk/nvn/vk.h"
#include "nnsdk/runtime.h"

namespace nvn::overlay {
namespace {

VkRenderPass render_pass(VkFormat format) {
    static VkRenderPass pass = VK_NULL_HANDLE;
    static VkFormat pass_format = VK_FORMAT_UNDEFINED;
    if (pass && pass_format == format) return pass;
    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = color.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    const VkAccessFlags draws = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    const VkSubpassDependency dependencies[] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT, draws, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, 0}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    if (VkResult r = vkCreateRenderPass(vk()->device, &info, nullptr, &pass); r != VK_SUCCESS) {
        NVN_LOG("overlay render pass: %s\n", vk_result_name(r));
        return VK_NULL_HANDLE;
    }
    pass_format = format;
    return pass;
}

}  // namespace

bool create_target(PresentImage& target, VkFormat format, VkExtent2D extent) {
    if (!nnsdk::host().draw_overlay) return true;
    const VkRenderPass pass = render_pass(format);
    if (!pass) return false;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = target.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkResult r = vkCreateImageView(vk()->device, &view, nullptr, &target.view);
    if (r == VK_SUCCESS) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = pass;
        info.attachmentCount = 1;
        info.pAttachments = &target.view;
        info.width = extent.width;
        info.height = extent.height;
        info.layers = 1;
        r = vkCreateFramebuffer(vk()->device, &info, nullptr, &target.framebuffer);
    }
    if (r != VK_SUCCESS) NVN_LOG("overlay target: %s\n", vk_result_name(r));
    return r == VK_SUCCESS;
}

void destroy_target(PresentImage& target) {
    vkDestroyFramebuffer(vk()->device, target.framebuffer, nullptr);
    vkDestroyImageView(vk()->device, target.view, nullptr);
}

void record(VkCommandBuffer cmd, const Window& window, VkImage image) {
    const NnsdkHost& host = nnsdk::host();
    if (!host.draw_overlay || !host.overlay_pending()) return;
    const VkContext* c = vk();
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = render_pass(window.format);
    begin.renderArea.extent = window.extent;
    for (const PresentImage& target : window.images)
        if (target.image == image) begin.framebuffer = target.framebuffer;
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    host.draw_overlay({c->instance, c->gpu, c->device, c->queue, c->queue_family, begin.renderPass, cmd});
    vkCmdEndRenderPass(cmd);
}

}  // namespace nvn::overlay
