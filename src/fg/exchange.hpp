#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

namespace lsfg {
namespace vk {
class Context;
}

// Resources shared with the LSFG backend over OPAQUE_FD. Created in our device;
// the exported fd is handed to backend::openContext, which imports the same
// memory/semaphore into its own device. Image creation mirrors
// lsfg-vk-common's vk::Image (2D, dedicated alloc, OPAQUE_FD export) so the
// backend's import parameters line up on the same GPU.
namespace fg {

struct ExportImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    int fd = -1;             // OPAQUE_FD; ownership passes to the backend
    uint32_t width = 0, height = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // tracked host-side
};

struct ExportTimeline {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    int fd = -1;
};

bool createExportImage(vk::Context& ctx, uint32_t width, uint32_t height,
                       VkFormat format, VkImageUsageFlags usage,
                       ExportImage& out);
void destroyExportImage(vk::Context& ctx, ExportImage& img);

bool createExportTimeline(vk::Context& ctx, uint64_t initial,
                          ExportTimeline& out);
void destroyExportTimeline(vk::Context& ctx, ExportTimeline& tl);

} // namespace fg
} // namespace lsfg
