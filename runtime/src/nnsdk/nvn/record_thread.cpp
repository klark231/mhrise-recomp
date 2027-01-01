// The executor's vkCmd* calls, run by a second thread (VkRecord): about a quarter of NvnSubmit's time was inside the
// driver recording them. Between begin() and end() the volk pointers of every vkCmd* the executor uses queue the call
// with a copy of its arrays, and VkRecord makes the calls in order. Other command buffers go straight to the driver.
#include "nnsdk/nvn/record_thread.h"

#include <pthread.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <tuple>

#include "nnsdk/nvn/vk.h"

namespace nvn::record_thread {
namespace {

constexpr uint64_t kRing = 8u << 20;
constexpr uint64_t kPublishEvery = 2048;  // each publication takes a cache line back from VkRecord
constexpr size_t kLine = 128;
uint8_t* g_ring = nullptr;
// NvnSubmit's: where the next call goes, and the g_read it last saw
alignas(kLine) uint64_t g_reserved = 0;
uint64_t g_known_read = 0;
alignas(kLine) std::atomic<uint64_t> g_written{0};  // VkRecord may read up to here
alignas(kLine) std::atomic<uint64_t> g_read{0};
alignas(kLine) std::atomic<VkCommandBuffer> g_active{VK_NULL_HANDLE};

struct Header {
    void (*run)(void*);
    uint64_t size;
};

constexpr uint64_t round16(uint64_t n) { return (n + 15) & ~uint64_t{15}; }

void wait_read(uint64_t at_least) {
    if (g_known_read >= at_least) return;
    g_written.store(g_reserved, std::memory_order_release);
    while ((g_known_read = g_read.load(std::memory_order_acquire)) < at_least) g_read.wait(g_known_read);
}
// Until the ring has room up to this position
void wait_room(uint64_t end) {
    if (end > kRing) wait_read(end - kRing);
}

void* reserve(void (*run)(void*), uint64_t payload) {
    const uint64_t size = round16(sizeof(Header) + payload);
    const uint64_t to_end = kRing - g_reserved % kRing;
    if (to_end < size) {  // a call never wraps: the rest of the ring is skipped
        wait_room(g_reserved + to_end);
        new (g_ring + g_reserved % kRing) Header{[](void*) {}, to_end};
        g_reserved += to_end;
    }
    wait_room(g_reserved + size);
    auto* header = new (g_ring + g_reserved % kRing) Header{run, size};
    g_reserved += size;
    return header + 1;
}

void publish() {
    if (g_reserved - g_written.load(std::memory_order_relaxed) >= kPublishEvery) g_written.store(g_reserved, std::memory_order_release);
}

// The core sleeps (WFE) until g_written is no longer `seen`, or up to about 0.1 ms (the kernel's event stream)
void sleep_until_written(uint64_t seen) {
    uint64_t now;
    __asm__ volatile("ldaxr %0, [%1]" : "=&r"(now) : "r"(&g_written) : "memory");
    if (now == seen) __asm__ volatile("wfe" ::: "memory");
}

void consume() {
    pthread_setname_np(pthread_self(), "VkRecord");
    uint64_t read = 0;
    for (;;) {
        const uint64_t written = g_written.load(std::memory_order_acquire);
        if (read == written) {
            // No futex inside a command buffer: waking this thread for each call cost NvnSubmit what the driver had
            if (g_active.load(std::memory_order_acquire)) sleep_until_written(written);
            else g_active.wait(VK_NULL_HANDLE);
            continue;
        }
        while (read != written) {
            auto* header = reinterpret_cast<Header*>(g_ring + read % kRing);
            header->run(header + 1);
            read += header->size;
            g_read.store(read, std::memory_order_release);
        }
        g_read.notify_all();
    }
}

bool queued(VkCommandBuffer cmd) { return cmd == g_active.load(std::memory_order_relaxed); }

// A call with arrays: the arrays go right after the call's own struct, inside its ring entry
template <class Call>
struct Pending {
    Call* call;
    uint8_t* tail;
    template <class T>
    const T* array(const T* source, uint64_t count) {
        if (!source || !count) return nullptr;
        auto* copy = reinterpret_cast<T*>(tail);
        memcpy(copy, source, count * sizeof(T));
        tail += round16(count * sizeof(T));
        return copy;
    }
};
template <class T>
constexpr uint64_t bytes(uint64_t count) { return round16(count * sizeof(T)); }
template <class Call>
Pending<Call> reserve_call(void (*run)(void*), uint64_t arrays) {
    auto* call = static_cast<Call*>(reserve(run, round16(sizeof(Call)) + arrays));
    return {call, reinterpret_cast<uint8_t*>(call) + round16(sizeof(Call))};
}

// A call whose arguments are all values
template <auto Real>
struct Plain;
template <class... A, void (VKAPI_PTR** Real)(VkCommandBuffer, A...)>
struct Plain<Real> {
    struct Call {
        VkCommandBuffer cmd;
        std::tuple<A...> args;
    };
    static VKAPI_ATTR void VKAPI_CALL thunk(VkCommandBuffer cmd, A... a) {
        if (!queued(cmd)) return (*Real)(cmd, a...);
        new (reserve(run, sizeof(Call))) Call{cmd, {a...}};
        publish();
    }
    static void run(void* p) {
        auto* c = static_cast<Call*>(p);
        std::apply([c](A... a) { (*Real)(c->cmd, a...); }, c->args);
    }
};

#define NVN_RECORD_PLAIN(X)                                                                                                    \
    X(vkCmdBindPipeline) X(vkCmdDraw) X(vkCmdDrawIndexed) X(vkCmdDrawIndirect) X(vkCmdDrawIndexedIndirect) X(vkCmdDispatch)     \
    X(vkCmdDispatchIndirect) X(vkCmdFillBuffer) X(vkCmdWriteTimestamp) X(vkCmdResetQueryPool) X(vkCmdSetDepthBias)             \
    X(vkCmdSetStencilWriteMask) X(vkCmdSetStencilTestEnableEXT) X(vkCmdSetStencilReference) X(vkCmdSetStencilOpEXT)            \
    X(vkCmdSetStencilCompareMask) X(vkCmdSetFrontFaceEXT) X(vkCmdSetDepthWriteEnableEXT) X(vkCmdSetDepthTestEnableEXT)         \
    X(vkCmdSetDepthCompareOpEXT) X(vkCmdSetCullModeEXT) X(vkCmdEndRenderPass) X(vkCmdBindIndexBuffer)
#define NVN_RECORD_ARRAYS(X)                                                                                                   \
    X(vkCmdPipelineBarrier) X(vkCmdCopyBuffer) X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkCmdCopyBufferToImage)                   \
    X(vkCmdCopyImageToBuffer) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdClearColorImage)                         \
    X(vkCmdClearDepthStencilImage) X(vkCmdClearAttachments) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetBlendConstants)   \
    X(vkCmdSetVertexInputEXT) X(vkCmdBindVertexBuffers) X(vkCmdBeginRenderPass)

#define NVN_RECORD_REAL(name) PFN_##name real_##name = nullptr;
NVN_RECORD_PLAIN(NVN_RECORD_REAL)
NVN_RECORD_ARRAYS(NVN_RECORD_REAL)
PFN_vkCmdDrawIndexedIndirectCountKHR real_draw_indexed_indirect_count = nullptr;
PFN_vkCmdDrawIndirectCountKHR real_draw_indirect_count = nullptr;

VKAPI_ATTR void VKAPI_CALL pipeline_barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                            VkDependencyFlags flags, uint32_t memory_count, const VkMemoryBarrier* memory,
                                            uint32_t buffer_count, const VkBufferMemoryBarrier* buffers, uint32_t image_count,
                                            const VkImageMemoryBarrier* images) {
    if (!queued(cmd)) return real_vkCmdPipelineBarrier(cmd, src, dst, flags, memory_count, memory, buffer_count, buffers, image_count, images);
    struct Call {
        VkCommandBuffer cmd;
        VkPipelineStageFlags src, dst;
        VkDependencyFlags flags;
        uint32_t memory_count, buffer_count, image_count;
        const VkMemoryBarrier* memory;
        const VkBufferMemoryBarrier* buffers;
        const VkImageMemoryBarrier* images;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdPipelineBarrier(c.cmd, c.src, c.dst, c.flags, c.memory_count, c.memory, c.buffer_count, c.buffers, c.image_count, c.images);
        },
        bytes<VkMemoryBarrier>(memory_count) + bytes<VkBufferMemoryBarrier>(buffer_count) + bytes<VkImageMemoryBarrier>(image_count));
    *p.call = {cmd, src, dst, flags, memory_count, buffer_count, image_count, nullptr, nullptr, nullptr};
    p.call->memory = p.array(memory, memory_count);
    p.call->buffers = p.array(buffers, buffer_count);
    p.call->images = p.array(images, image_count);
    publish();
}

VKAPI_ATTR void VKAPI_CALL copy_buffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t count, const VkBufferCopy* regions) {
    if (!queued(cmd)) return real_vkCmdCopyBuffer(cmd, src, dst, count, regions);
    struct Call {
        VkCommandBuffer cmd;
        VkBuffer src, dst;
        uint32_t count;
        const VkBufferCopy* regions;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdCopyBuffer(c.cmd, c.src, c.dst, c.count, c.regions);
        },
        bytes<VkBufferCopy>(count));
    *p.call = {cmd, src, dst, count, p.array(regions, count)};
    publish();
}

// vkCmdCopyImage and vkCmdBlitImage: image to image, with their region type (and a filter for the blit)
template <class Region, auto Real, class... Extra>
void image_to_image(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout, VkImage dst, VkImageLayout dst_layout, uint32_t count,
                    const Region* regions, Extra... extra) {
    if (!queued(cmd)) return (*Real)(cmd, src, src_layout, dst, dst_layout, count, regions, extra...);
    struct Call {
        VkCommandBuffer cmd;
        VkImage src, dst;
        VkImageLayout src_layout, dst_layout;
        uint32_t count;
        const Region* regions;
        std::tuple<Extra...> extra;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            std::apply([&c](Extra... e) { (*Real)(c.cmd, c.src, c.src_layout, c.dst, c.dst_layout, c.count, c.regions, e...); }, c.extra);
        },
        bytes<Region>(count));
    new (p.call) Call{cmd, src, dst, src_layout, dst_layout, count, p.array(regions, count), {extra...}};
    publish();
}
VKAPI_ATTR void VKAPI_CALL copy_image(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout, VkImage dst, VkImageLayout dst_layout,
                                      uint32_t count, const VkImageCopy* regions) {
    image_to_image<VkImageCopy, &real_vkCmdCopyImage>(cmd, src, src_layout, dst, dst_layout, count, regions);
}
VKAPI_ATTR void VKAPI_CALL blit_image(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout, VkImage dst, VkImageLayout dst_layout,
                                      uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    image_to_image<VkImageBlit, &real_vkCmdBlitImage>(cmd, src, src_layout, dst, dst_layout, count, regions, filter);
}

VKAPI_ATTR void VKAPI_CALL copy_buffer_to_image(VkCommandBuffer cmd, VkBuffer src, VkImage dst, VkImageLayout layout, uint32_t count,
                                                const VkBufferImageCopy* regions) {
    if (!queued(cmd)) return real_vkCmdCopyBufferToImage(cmd, src, dst, layout, count, regions);
    struct Call {
        VkCommandBuffer cmd;
        VkBuffer src;
        VkImage dst;
        VkImageLayout layout;
        uint32_t count;
        const VkBufferImageCopy* regions;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdCopyBufferToImage(c.cmd, c.src, c.dst, c.layout, c.count, c.regions);
        },
        bytes<VkBufferImageCopy>(count));
    *p.call = {cmd, src, dst, layout, count, p.array(regions, count)};
    publish();
}

VKAPI_ATTR void VKAPI_CALL copy_image_to_buffer(VkCommandBuffer cmd, VkImage src, VkImageLayout layout, VkBuffer dst, uint32_t count,
                                                const VkBufferImageCopy* regions) {
    if (!queued(cmd)) return real_vkCmdCopyImageToBuffer(cmd, src, layout, dst, count, regions);
    struct Call {
        VkCommandBuffer cmd;
        VkImage src;
        VkImageLayout layout;
        VkBuffer dst;
        uint32_t count;
        const VkBufferImageCopy* regions;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdCopyImageToBuffer(c.cmd, c.src, c.layout, c.dst, c.count, c.regions);
        },
        bytes<VkBufferImageCopy>(count));
    *p.call = {cmd, src, layout, dst, count, p.array(regions, count)};
    publish();
}

VKAPI_ATTR void VKAPI_CALL bind_descriptor_sets(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first,
                                                uint32_t count, const VkDescriptorSet* sets, uint32_t offset_count,
                                                const uint32_t* offsets) {
    if (!queued(cmd)) return real_vkCmdBindDescriptorSets(cmd, point, layout, first, count, sets, offset_count, offsets);
    struct Call {
        VkCommandBuffer cmd;
        VkPipelineBindPoint point;
        VkPipelineLayout layout;
        uint32_t first, count, offset_count;
        const VkDescriptorSet* sets;
        const uint32_t* offsets;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdBindDescriptorSets(c.cmd, c.point, c.layout, c.first, c.count, c.sets, c.offset_count, c.offsets);
        },
        bytes<VkDescriptorSet>(count) + bytes<uint32_t>(offset_count));
    *p.call = {cmd, point, layout, first, count, offset_count, nullptr, nullptr};
    p.call->sets = p.array(sets, count);
    p.call->offsets = p.array(offsets, offset_count);
    publish();
}

VKAPI_ATTR void VKAPI_CALL push_constants(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset,
                                          uint32_t size, const void* values) {
    if (!queued(cmd)) return real_vkCmdPushConstants(cmd, layout, stages, offset, size, values);
    struct Call {
        VkCommandBuffer cmd;
        VkPipelineLayout layout;
        VkShaderStageFlags stages;
        uint32_t offset, size;
        const uint8_t* values;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdPushConstants(c.cmd, c.layout, c.stages, c.offset, c.size, c.values);
        },
        bytes<uint8_t>(size));
    *p.call = {cmd, layout, stages, offset, size, p.array(static_cast<const uint8_t*>(values), size)};
    publish();
}

// vkCmdClearColorImage and vkCmdClearDepthStencilImage
template <class Value, auto Real>
void clear_image(VkCommandBuffer cmd, VkImage image, VkImageLayout layout, const Value* value, uint32_t count,
                 const VkImageSubresourceRange* ranges) {
    if (!queued(cmd)) return (*Real)(cmd, image, layout, value, count, ranges);
    struct Call {
        VkCommandBuffer cmd;
        VkImage image;
        VkImageLayout layout;
        Value value;
        uint32_t count;
        const VkImageSubresourceRange* ranges;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            (*Real)(c.cmd, c.image, c.layout, &c.value, c.count, c.ranges);
        },
        bytes<VkImageSubresourceRange>(count));
    *p.call = {cmd, image, layout, *value, count, p.array(ranges, count)};
    publish();
}
VKAPI_ATTR void VKAPI_CALL clear_color_image(VkCommandBuffer cmd, VkImage image, VkImageLayout layout, const VkClearColorValue* value,
                                             uint32_t count, const VkImageSubresourceRange* ranges) {
    clear_image<VkClearColorValue, &real_vkCmdClearColorImage>(cmd, image, layout, value, count, ranges);
}
VKAPI_ATTR void VKAPI_CALL clear_depth_stencil_image(VkCommandBuffer cmd, VkImage image, VkImageLayout layout,
                                                     const VkClearDepthStencilValue* value, uint32_t count,
                                                     const VkImageSubresourceRange* ranges) {
    clear_image<VkClearDepthStencilValue, &real_vkCmdClearDepthStencilImage>(cmd, image, layout, value, count, ranges);
}

VKAPI_ATTR void VKAPI_CALL clear_attachments(VkCommandBuffer cmd, uint32_t count, const VkClearAttachment* attachments,
                                             uint32_t rect_count, const VkClearRect* rects) {
    if (!queued(cmd)) return real_vkCmdClearAttachments(cmd, count, attachments, rect_count, rects);
    struct Call {
        VkCommandBuffer cmd;
        uint32_t count, rect_count;
        const VkClearAttachment* attachments;
        const VkClearRect* rects;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdClearAttachments(c.cmd, c.count, c.attachments, c.rect_count, c.rects);
        },
        bytes<VkClearAttachment>(count) + bytes<VkClearRect>(rect_count));
    *p.call = {cmd, count, rect_count, nullptr, nullptr};
    p.call->attachments = p.array(attachments, count);
    p.call->rects = p.array(rects, rect_count);
    publish();
}

// vkCmdSetViewport and vkCmdSetScissor
template <class Item, auto Real>
void set_items(VkCommandBuffer cmd, uint32_t first, uint32_t count, const Item* items) {
    if (!queued(cmd)) return (*Real)(cmd, first, count, items);
    struct Call {
        VkCommandBuffer cmd;
        uint32_t first, count;
        const Item* items;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            (*Real)(c.cmd, c.first, c.count, c.items);
        },
        bytes<Item>(count));
    *p.call = {cmd, first, count, p.array(items, count)};
    publish();
}
VKAPI_ATTR void VKAPI_CALL set_viewport(VkCommandBuffer cmd, uint32_t first, uint32_t count, const VkViewport* viewports) {
    set_items<VkViewport, &real_vkCmdSetViewport>(cmd, first, count, viewports);
}
VKAPI_ATTR void VKAPI_CALL set_scissor(VkCommandBuffer cmd, uint32_t first, uint32_t count, const VkRect2D* scissors) {
    set_items<VkRect2D, &real_vkCmdSetScissor>(cmd, first, count, scissors);
}

VKAPI_ATTR void VKAPI_CALL set_blend_constants(VkCommandBuffer cmd, const float constants[4]) {
    if (!queued(cmd)) return real_vkCmdSetBlendConstants(cmd, constants);
    struct Call {
        VkCommandBuffer cmd;
        float constants[4];
    };
    auto* call = static_cast<Call*>(reserve(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdSetBlendConstants(c.cmd, c.constants);
        },
        sizeof(Call)));
    call->cmd = cmd;
    memcpy(call->constants, constants, sizeof call->constants);
    publish();
}

VKAPI_ATTR void VKAPI_CALL set_vertex_input(VkCommandBuffer cmd, uint32_t binding_count,
                                            const VkVertexInputBindingDescription2EXT* bindings, uint32_t attribute_count,
                                            const VkVertexInputAttributeDescription2EXT* attributes) {
    if (!queued(cmd)) return real_vkCmdSetVertexInputEXT(cmd, binding_count, bindings, attribute_count, attributes);
    struct Call {
        VkCommandBuffer cmd;
        uint32_t binding_count, attribute_count;
        const VkVertexInputBindingDescription2EXT* bindings;
        const VkVertexInputAttributeDescription2EXT* attributes;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdSetVertexInputEXT(c.cmd, c.binding_count, c.bindings, c.attribute_count, c.attributes);
        },
        bytes<VkVertexInputBindingDescription2EXT>(binding_count) + bytes<VkVertexInputAttributeDescription2EXT>(attribute_count));
    *p.call = {cmd, binding_count, attribute_count, nullptr, nullptr};
    p.call->bindings = p.array(bindings, binding_count);
    p.call->attributes = p.array(attributes, attribute_count);
    publish();
}

VKAPI_ATTR void VKAPI_CALL bind_vertex_buffers(VkCommandBuffer cmd, uint32_t first, uint32_t count, const VkBuffer* buffers,
                                               const VkDeviceSize* offsets) {
    if (!queued(cmd)) return real_vkCmdBindVertexBuffers(cmd, first, count, buffers, offsets);
    struct Call {
        VkCommandBuffer cmd;
        uint32_t first, count;
        const VkBuffer* buffers;
        const VkDeviceSize* offsets;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdBindVertexBuffers(c.cmd, c.first, c.count, c.buffers, c.offsets);
        },
        bytes<VkBuffer>(count) + bytes<VkDeviceSize>(count));
    *p.call = {cmd, first, count, nullptr, nullptr};
    p.call->buffers = p.array(buffers, count);
    p.call->offsets = p.array(offsets, count);
    publish();
}

VKAPI_ATTR void VKAPI_CALL begin_render_pass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    if (!queued(cmd)) return real_vkCmdBeginRenderPass(cmd, info, contents);
    if (info->pNext) {  // a chain is not copied: the call is made here, after what is queued
        wait_read(g_reserved);
        return real_vkCmdBeginRenderPass(cmd, info, contents);
    }
    struct Call {
        VkCommandBuffer cmd;
        VkRenderPassBeginInfo info;
        VkSubpassContents contents;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            auto& c = *static_cast<Call*>(v);
            real_vkCmdBeginRenderPass(c.cmd, &c.info, c.contents);
        },
        bytes<VkClearValue>(info->clearValueCount));
    *p.call = {cmd, *info, contents};
    p.call->info.pClearValues = p.array(info->pClearValues, info->clearValueCount);
    publish();
}

struct DescriptorWrite {
    VkDescriptorSet set;
    uint32_t binding;
    VkDescriptorType type;
    bool is_image;
    union {
        VkDescriptorImageInfo image;
        VkDescriptorBufferInfo buffer;
    };
};
constexpr uint32_t kMaxWrites = 64;

}  // namespace

void update_descriptor_sets(VkCommandBuffer cmd, VkDevice device, uint32_t count, const VkWriteDescriptorSet* writes) {
    if (!queued(cmd) || count > kMaxWrites) return vkUpdateDescriptorSets(device, count, writes, 0, nullptr);
    struct Call {
        VkDevice device;
        uint32_t count;
    };
    auto p = reserve_call<Call>(
        [](void* v) {
            const auto& c = *static_cast<Call*>(v);
            const auto* from = reinterpret_cast<const DescriptorWrite*>(static_cast<uint8_t*>(v) + round16(sizeof(Call)));
            VkWriteDescriptorSet to[kMaxWrites];
            for (uint32_t k = 0; k < c.count; k++)
                to[k] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, from[k].set, from[k].binding, 0, 1, from[k].type,
                         from[k].is_image ? &from[k].image : nullptr, from[k].is_image ? nullptr : &from[k].buffer, nullptr};
            vkUpdateDescriptorSets(c.device, c.count, to, 0, nullptr);
        },
        bytes<DescriptorWrite>(count));
    *p.call = {device, count};
    auto* to = reinterpret_cast<DescriptorWrite*>(p.tail);
    for (uint32_t k = 0; k < count; k++) {
        const VkWriteDescriptorSet& w = writes[k];
        to[k].set = w.dstSet, to[k].binding = w.dstBinding, to[k].type = w.descriptorType, to[k].is_image = w.pImageInfo;
        if (w.pImageInfo) to[k].image = *w.pImageInfo;
        else to[k].buffer = *w.pBufferInfo;
    }
    publish();
}

void install() {
    static std::once_flag started;
    std::call_once(started, [] {
        g_ring = new uint8_t[kRing];
        std::thread(consume).detach();
    });
#define NVN_RECORD_INSTALL_PLAIN(name) real_##name = name, name = Plain<&real_##name>::thunk;
    NVN_RECORD_PLAIN(NVN_RECORD_INSTALL_PLAIN)
#define NVN_RECORD_SAVE(name) real_##name = name;
    NVN_RECORD_ARRAYS(NVN_RECORD_SAVE)
    vkCmdPipelineBarrier = pipeline_barrier;
    vkCmdCopyBuffer = copy_buffer;
    vkCmdCopyImage = copy_image;
    vkCmdBlitImage = blit_image;
    vkCmdCopyBufferToImage = copy_buffer_to_image;
    vkCmdCopyImageToBuffer = copy_image_to_buffer;
    vkCmdBindDescriptorSets = bind_descriptor_sets;
    vkCmdPushConstants = push_constants;
    vkCmdClearColorImage = clear_color_image;
    vkCmdClearDepthStencilImage = clear_depth_stencil_image;
    vkCmdClearAttachments = clear_attachments;
    vkCmdSetViewport = set_viewport;
    vkCmdSetScissor = set_scissor;
    vkCmdSetBlendConstants = set_blend_constants;
    vkCmdSetVertexInputEXT = set_vertex_input;
    vkCmdBindVertexBuffers = bind_vertex_buffers;
    vkCmdBeginRenderPass = begin_render_pass;
}

PFN_vkCmdDrawIndexedIndirectCountKHR draw_indexed_indirect_count(PFN_vkCmdDrawIndexedIndirectCountKHR real) {
    real_draw_indexed_indirect_count = real;
    return real ? Plain<&real_draw_indexed_indirect_count>::thunk : nullptr;
}
PFN_vkCmdDrawIndirectCountKHR draw_indirect_count(PFN_vkCmdDrawIndirectCountKHR real) {
    real_draw_indirect_count = real;
    return real ? Plain<&real_draw_indirect_count>::thunk : nullptr;
}

void begin(VkCommandBuffer cmd) {
    g_active.store(cmd, std::memory_order_release);
    g_active.notify_one();
}

void end() {
    if (!g_active.load(std::memory_order_relaxed)) return;
    wait_read(g_reserved);
    g_active.store(VK_NULL_HANDLE, std::memory_order_release);
}

}  // namespace nvn::record_thread
