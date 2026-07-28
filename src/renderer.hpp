#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

namespace lsfg {

namespace vk {
class Context;
class FramePool;
}
namespace fx {
class Upscaler;
}

// Presents the latest pool frame to the swapchain, letterboxed, once per
// display refresh (or as fast as the present mode allows).
class Renderer {
public:
    bool init(vk::Context& ctx, vk::FramePool& pool);
    void destroy();

    // Returns false on unrecoverable error.
    bool drawFrame();

    // Present a single arbitrary image, letterboxed (used by frame generation
    // to present real + interpolated frames). src_layout is the image's
    // current layout; it is transitioned to TRANSFER_SRC for the blit.
    bool presentImage(vk::Context& ctx, VkImage src, uint32_t w, uint32_t h,
                      VkImageLayout src_layout);

    void notifyResize() { needs_recreate_ = true; }

    // When set, frames are run through the Anime4K pass before presentation.
    // Pass nullptr to disable.
    void setUpscaler(fx::Upscaler* u) { upscaler_ = u; }

    uint64_t presentedFrames() const { return presented_; }
    // EMA of (present time - capture time) in milliseconds, -1 before data
    double latencyMs() const { return latency_ms_; }

private:
    vk::Context* ctx_ = nullptr;
    vk::FramePool* pool_ = nullptr;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkSemaphore sem_acquire_ = VK_NULL_HANDLE;
    VkSemaphore sem_render_ = VK_NULL_HANDLE;
    bool needs_recreate_ = false;
    uint64_t presented_ = 0;
    double latency_ms_ = -1.0;
    fx::Upscaler* upscaler_ = nullptr;
};

} // namespace lsfg
