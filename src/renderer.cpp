#include "renderer.hpp"

#include "fx/upscaler.hpp"
#include "log.hpp"
#include "vk/context.hpp"
#include "vk/frame_pool.hpp"

#include <algorithm>
#include <mutex>

namespace lsfg {

static const char* TAG = "render";

bool Renderer::init(vk::Context& ctx, vk::FramePool& pool) {
    ctx_ = &ctx;
    pool_ = &pool;

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = ctx.queue_family;
    if (vkCreateCommandPool(ctx.device, &pci, nullptr, &cmd_pool_) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = cmd_pool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(ctx.device, &cai, &cmd_) != VK_SUCCESS)
        return false;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(ctx.device, &fci, nullptr, &fence_) != VK_SUCCESS)
        return false;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (vkCreateSemaphore(ctx.device, &sci, nullptr, &sem_acquire_) != VK_SUCCESS ||
        vkCreateSemaphore(ctx.device, &sci, nullptr, &sem_render_) != VK_SUCCESS)
        return false;
    return true;
}

void Renderer::destroy() {
    if (!ctx_ || !ctx_->device)
        return;
    vkDeviceWaitIdle(ctx_->device);
    if (sem_acquire_)
        vkDestroySemaphore(ctx_->device, sem_acquire_, nullptr);
    if (sem_render_)
        vkDestroySemaphore(ctx_->device, sem_render_, nullptr);
    if (fence_)
        vkDestroyFence(ctx_->device, fence_, nullptr);
    if (cmd_pool_)
        vkDestroyCommandPool(ctx_->device, cmd_pool_, nullptr);
    sem_acquire_ = sem_render_ = VK_NULL_HANDLE;
    fence_ = VK_NULL_HANDLE;
    cmd_pool_ = VK_NULL_HANDLE;
}

bool Renderer::drawFrame() {
    // With the Anime4K pass active, route through presentImage so passthrough
    // frames get the same enhancement as the frame-generation path.
    if (upscaler_ && upscaler_->ready() && ctx_) {
        auto lease = pool_->acquireRead();
        if (lease.index >= 0) {
            bool ok = presentImage(*ctx_, lease.image, lease.width, lease.height,
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            if (ok) {
                double lat = (nowSeconds() - lease.t_capture) * 1000.0;
                latency_ms_ = latency_ms_ < 0 ? lat : latency_ms_ * 0.9 + lat * 0.1;
            }
            pool_->releaseRead(lease);
            return ok;
        }
        pool_->releaseRead(lease);
    }

    if (needs_recreate_) {
        vkDeviceWaitIdle(ctx_->device);
        if (!ctx_->createSwapchain())
            return true; // window probably minimized; retry next frame
        needs_recreate_ = false;
    }

    uint32_t image_index = 0;
    VkResult res = vkAcquireNextImageKHR(ctx_->device, ctx_->swapchain,
                                         100000000ull, // 100ms
                                         sem_acquire_, VK_NULL_HANDLE,
                                         &image_index);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        needs_recreate_ = true;
        return true;
    }
    if (res == VK_TIMEOUT || res == VK_NOT_READY)
        return true;
    if (res != VK_SUCCESS) {
        logError(TAG, "vkAcquireNextImageKHR failed (%d)", res);
        return false;
    }

    auto lease = pool_->acquireRead();

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);

    VkImage swap_img = ctx_->swap_images[image_index];
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.srcAccessMask = 0;
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = swap_img;
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_dst);

    VkClearColorValue clear{{0.05f, 0.05f, 0.05f, 1.0f}};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd_, swap_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         &clear, 1, &range);

    if (lease.index >= 0) {
        // letterboxed fit
        double sw = ctx_->swap_extent.width, sh = ctx_->swap_extent.height;
        double scale = std::min(sw / lease.width, sh / lease.height);
        int32_t dw = int32_t(lease.width * scale);
        int32_t dh = int32_t(lease.height * scale);
        int32_t dx = (int32_t(sw) - dw) / 2;
        int32_t dy = (int32_t(sh) - dh) / 2;

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {int32_t(lease.width), int32_t(lease.height), 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.dstOffsets[0] = {dx, dy, 0};
        blit.dstOffsets[1] = {dx + dw, dy + dh, 1};
        vkCmdBlitImage(cmd_, lease.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       swap_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                       VK_FILTER_LINEAR);
    }

    VkImageMemoryBarrier to_present = to_dst;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_present);
    vkEndCommandBuffer(cmd_);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &sem_acquire_;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &sem_render_;
    {
        std::lock_guard lock(ctx_->queue_mutex);
        if (vkQueueSubmit(ctx_->queue, 1, &si, fence_) != VK_SUCCESS) {
            logError(TAG, "vkQueueSubmit failed");
            pool_->releaseRead(lease);
            return false;
        }
    }
    // Wait for the blit before releasing the pool lease; keeps capture-side
    // recreation safe. Cheap at passthrough workloads.
    vkWaitForFences(ctx_->device, 1, &fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(ctx_->device, 1, &fence_);
    pool_->releaseRead(lease);

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &sem_render_;
    pi.swapchainCount = 1;
    pi.pSwapchains = &ctx_->swapchain;
    pi.pImageIndices = &image_index;
    {
        std::lock_guard lock(ctx_->queue_mutex);
        res = vkQueuePresentKHR(ctx_->queue, &pi);
    }
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR)
        needs_recreate_ = true;
    else if (res != VK_SUCCESS) {
        logError(TAG, "vkQueuePresentKHR failed (%d)", res);
        return false;
    }

    presented_++;
    if (lease.index >= 0) {
        double lat = (nowSeconds() - lease.t_capture) * 1000.0;
        latency_ms_ = latency_ms_ < 0 ? lat : latency_ms_ * 0.9 + lat * 0.1;
    }
    return true;
}

bool Renderer::presentImage(vk::Context& ctx, VkImage src, uint32_t w,
                            uint32_t h, VkImageLayout src_layout) {
    // Anime4K pass: enhance/upscale before presentation. Runs on real and
    // interpolated frames alike. Output is already TRANSFER_SRC_OPTIMAL.
    if (upscaler_ && upscaler_->ready() &&
        src_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        uint32_t ow = 0, oh = 0;
        VkImage out = VK_NULL_HANDLE;
        if (upscaler_->resize(ctx, w, h, ctx.swap_extent.width,
                              ctx.swap_extent.height) &&
            upscaler_->run(ctx, src, w, h, out, ow, oh)) {
            src = out;
            w = ow;
            h = oh;
        }
    }

    if (needs_recreate_) {
        vkDeviceWaitIdle(ctx.device);
        if (!ctx.createSwapchain())
            return true;
        needs_recreate_ = false;
    }

    uint32_t image_index = 0;
    VkResult res = vkAcquireNextImageKHR(ctx.device, ctx.swapchain,
                                         100000000ull, sem_acquire_,
                                         VK_NULL_HANDLE, &image_index);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        needs_recreate_ = true;
        return true;
    }
    if (res == VK_TIMEOUT || res == VK_NOT_READY)
        return true;
    if (res != VK_SUCCESS)
        return false;

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);

    // Bring the source into TRANSFER_SRC (preserving contents).
    if (src_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        VkImageMemoryBarrier to_src{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_src.srcAccessMask = 0;
        to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        to_src.oldLayout = src_layout;
        to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_src.image = src;
        to_src.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &to_src);
    }

    VkImage swap_img = ctx.swap_images[image_index];
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.srcAccessMask = 0;
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = swap_img;
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_dst);

    VkClearColorValue clear{{0.05f, 0.05f, 0.05f, 1.0f}};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd_, swap_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         &clear, 1, &range);

    double sw = ctx.swap_extent.width, sh = ctx.swap_extent.height;
    double scale = std::min(sw / w, sh / h);
    int32_t dw = int32_t(w * scale), dh = int32_t(h * scale);
    int32_t dx = (int32_t(sw) - dw) / 2, dy = (int32_t(sh) - dh) / 2;
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(w), int32_t(h), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0] = {dx, dy, 0};
    blit.dstOffsets[1] = {dx + dw, dy + dh, 1};
    vkCmdBlitImage(cmd_, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swap_img,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);

    VkImageMemoryBarrier to_present = to_dst;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_present);
    vkEndCommandBuffer(cmd_);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &sem_acquire_;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &sem_render_;
    {
        std::lock_guard lock(ctx.queue_mutex);
        if (vkQueueSubmit(ctx.queue, 1, &si, fence_) != VK_SUCCESS)
            return false;
    }
    vkWaitForFences(ctx.device, 1, &fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(ctx.device, 1, &fence_);

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &sem_render_;
    pi.swapchainCount = 1;
    pi.pSwapchains = &ctx.swapchain;
    pi.pImageIndices = &image_index;
    {
        std::lock_guard lock(ctx.queue_mutex);
        res = vkQueuePresentKHR(ctx.queue, &pi);
    }
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR)
        needs_recreate_ = true;
    else if (res != VK_SUCCESS)
        return false;
    presented_++;
    return true;
}

} // namespace lsfg
