#pragma once
// The loader's overlay (the MOD UI, NnsdkHost::draw_overlay) over the picture of a swapchain image.

#include "nnsdk/nvn/objects.h"

namespace nvn::overlay {

bool create_target(PresentImage& target, VkFormat format, VkExtent2D extent);
void destroy_target(PresentImage& target);
// The image is, and stays, in TRANSFER_DST_OPTIMAL.
void record(VkCommandBuffer cmd, const Window& window, VkImage image);

}  // namespace nvn::overlay
