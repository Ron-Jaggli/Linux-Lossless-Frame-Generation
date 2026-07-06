#include "fg/exchange.hpp"

#include "log.hpp"
#include "vk/context.hpp"

#include <unistd.h>

namespace lsfg::fg {

static const char* TAG = "fg-xchg";

bool createExportImage(vk::Context& ctx, uint32_t width, uint32_t height,
                       VkFormat format, VkImageUsageFlags usage,
                       ExportImage& out) {
    VkExternalMemoryImageCreateInfo ext{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &out.image) != VK_SUCCESS) {
        logError(TAG, "vkCreateImage(export) failed");
        return false;
    }

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx.device, out.image, &req);

    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = out.image;
    VkExportMemoryAllocateInfo exp{
        VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated};
    exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;

    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exp};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex =
        ctx.findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(ctx.device, &mai, nullptr, &out.memory) != VK_SUCCESS) {
        logError(TAG, "vkAllocateMemory(export) failed");
        destroyExportImage(ctx, out);
        return false;
    }
    if (vkBindImageMemory(ctx.device, out.image, out.memory, 0) != VK_SUCCESS) {
        logError(TAG, "vkBindImageMemory(export) failed");
        destroyExportImage(ctx, out);
        return false;
    }

    VkMemoryGetFdInfoKHR gi{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    gi.memory = out.memory;
    gi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;
    if (ctx.pfn_get_memory_fd(ctx.device, &gi, &out.fd) != VK_SUCCESS) {
        logError(TAG, "vkGetMemoryFdKHR failed");
        destroyExportImage(ctx, out);
        return false;
    }
    out.width = width;
    out.height = height;
    out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

void destroyExportImage(vk::Context& ctx, ExportImage& img) {
    // The backend dup'd the fd on import; close our copy if still open.
    if (img.fd >= 0) {
        close(img.fd);
        img.fd = -1;
    }
    if (img.image)
        vkDestroyImage(ctx.device, img.image, nullptr);
    if (img.memory)
        vkFreeMemory(ctx.device, img.memory, nullptr);
    img.image = VK_NULL_HANDLE;
    img.memory = VK_NULL_HANDLE;
}

bool createExportTimeline(vk::Context& ctx, uint64_t initial,
                          ExportTimeline& out) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = initial;
    VkExportSemaphoreCreateInfo exp{
        VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, &type};
    exp.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;

    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exp};
    if (vkCreateSemaphore(ctx.device, &sci, nullptr, &out.semaphore) !=
        VK_SUCCESS) {
        logError(TAG, "vkCreateSemaphore(timeline export) failed");
        return false;
    }

    VkSemaphoreGetFdInfoKHR gi{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    gi.semaphore = out.semaphore;
    gi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    if (ctx.pfn_get_semaphore_fd(ctx.device, &gi, &out.fd) != VK_SUCCESS) {
        logError(TAG, "vkGetSemaphoreFdKHR failed");
        destroyExportTimeline(ctx, out);
        return false;
    }
    return true;
}

void destroyExportTimeline(vk::Context& ctx, ExportTimeline& tl) {
    if (tl.fd >= 0) {
        close(tl.fd);
        tl.fd = -1;
    }
    if (tl.semaphore)
        vkDestroySemaphore(ctx.device, tl.semaphore, nullptr);
    tl.semaphore = VK_NULL_HANDLE;
}

} // namespace lsfg::fg
