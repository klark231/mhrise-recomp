#pragma once
// Escalado de la imagen del juego a la pantalla con FSR 1 de AMD (EASU reconstruye de 1280x720 a 1920x1080, RCAS añade
// nitidez), en vez del blit lineal: el mismo coste que un efecto de posproceso pequeño (~1 ms) y bastante más nítido.
// <datos>/no_fsr vuelve al blit de siempre en vivo.

#include "nnsdk/nvn/hdr.h"
#include "nnsdk/nvn/vk.h"

namespace nvn::fsr {

// What the HDR10 swapchain has (hdr.h). record() then makes that picture, scaled linearly.
constexpr VkFormat kHdr10Format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;

float white_nits();
// Whether record() draws the HDR10 picture into frame
bool draws_hdr10(VkFramebuffer frame);
void release_if_resized(VkExtent2D output, VkFormat format);

// Escala src (vista muestreable, en GENERAL, de tamaño src_extent) a dst, una imagen del swapchain en
// TRANSFER_DST_OPTIMAL (dst_extent, formato dst_format). false si no puede (formato, recursos, push descriptors): quien
// llama hace el blit de siempre.
// viewport: la zona de src (desde 0,0) que se escala; src_extent, el tamaño de la textura entera.
// dst_extent and dst_offset: the rectangle of dst the picture goes to (the aspect ratio setting, window.cpp).
// frame: dst as the target of present_pass, if it has one. The HDR10 picture is then drawn straight into it.
// final_pass: src is what the game's last pass reads, and that pass is done here too (only if draws_hdr10).
bool record(VkCommandBuffer cmd, VkImageView src, VkExtent2D src_extent, VkExtent2D viewport, VkImage dst,
            VkFormat dst_format, VkExtent2D dst_extent, VkOffset2D dst_offset = {}, VkFramebuffer frame = VK_NULL_HANDLE,
            const hdr::Brightness* final_pass = nullptr);

}  // namespace nvn::fsr
