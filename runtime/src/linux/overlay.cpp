#include "linux/overlay.h"

#include "nnsdk/host.h"
#include "nnsdk/nvn/commands.h"
#include "nnsdk/nvn/fsr.h"
#include "nnsdk/nvn/nvn.h"
#include "nnsdk/nvn/vk.h"
#include "nnsdk/runtime.h"

namespace nvn::overlay {

bool create_target(PresentImage& target, VkFormat format, VkExtent2D extent) {
    if (!nnsdk::host().draw_overlay) return true;
    const VkRenderPass pass = present_pass(format, VK_ATTACHMENT_LOAD_OP_LOAD);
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
    begin.renderPass = present_pass(window.format, VK_ATTACHMENT_LOAD_OP_LOAD);
    begin.renderArea.extent = window.extent;
    for (const PresentImage& target : window.images)
        if (target.image == image) begin.framebuffer = target.framebuffer;
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    host.draw_overlay({c->instance, c->gpu, c->device, c->queue, c->queue_family, begin.renderPass, cmd,
                       window.hdr10 ? fsr::white_nits() : 0});
    vkCmdEndRenderPass(cmd);
}

}  // namespace nvn::overlay
