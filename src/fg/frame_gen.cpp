#include "fg/frame_gen.hpp"

#include "log.hpp"
#include "options.hpp"
#include "vk/context.hpp"

#include <lsfg-vk-backend/lsfgvk.hpp>

#include <cstdlib>
#include <fstream>
#include <string>

namespace lsfg {

static const char* TAG = "framegen";

// ------------------------------------------------------------- DLL discovery

std::filesystem::path FrameGen::resolveDllPath(const std::string& explicit_path) {
    if (!explicit_path.empty())
        return explicit_path;
    if (const char* env = std::getenv("LSFG_DLL_PATH"); env && *env)
        return env;
    const char* home = std::getenv("HOME");
    if (!home)
        return {};
    std::filesystem::path conf =
        std::filesystem::path(home) / ".config" / "lsfg-vk" / "conf.toml";
    std::ifstream f(conf);
    std::string line;
    while (std::getline(f, line)) {
        auto pos = line.find("dll");
        if (pos == std::string::npos)
            continue;
        auto eq = line.find('=', pos);
        if (eq == std::string::npos)
            continue;
        auto q1 = line.find('"', eq);
        auto q2 = q1 == std::string::npos ? std::string::npos : line.find('"', q1 + 1);
        if (q1 != std::string::npos && q2 != std::string::npos)
            return line.substr(q1 + 1, q2 - q1 - 1);
    }
    return {};
}

FrameGen::FrameGen() = default;
FrameGen::~FrameGen() = default;

// --------------------------------------------------------------- backend load

bool FrameGen::load(const vk::Context& ctx, const Options& opts) {
    if (!ctx.fg_supported) {
        logError(TAG, "device lacks OPAQUE_FD external memory/semaphore "
                      "support; frame generation unavailable");
        return false;
    }
    std::filesystem::path dll = resolveDllPath(opts.dll_path);
    if (dll.empty()) {
        logError(TAG, "no Lossless.dll found (pass --dll PATH, set "
                      "LSFG_DLL_PATH, or configure lsfg-vk)");
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(dll, ec)) {
        logError(TAG, "Lossless.dll not found at %s", dll.c_str());
        return false;
    }

    const std::string want = ctx.device_name;
    lsfgvk::backend::DevicePicker picker =
        [want](const std::string& name,
               std::pair<const std::string&, const std::string&>,
               const std::optional<std::string>&) { return name == want; };

    try {
        instance_ = std::make_unique<lsfgvk::backend::Instance>(
            picker, dll, opts.allow_fp16);
    } catch (const std::exception& e) {
        logError(TAG, "failed to load LSFG backend: %s", e.what());
        instance_.reset();
        return false;
    }
    lsfgvk::backend::makeLeaking();
    logInfo(TAG, "LSFG backend loaded from %s (device '%s', fp16 %s)",
            dll.c_str(), want.c_str(), opts.allow_fp16 ? "requested" : "off");
    return true;
}

// ------------------------------------------------------------ context setup

bool FrameGen::openInterpolation(vk::Context& ctx, uint32_t width,
                                 uint32_t height, int multiplier,
                                 float flow_scale, bool hdr) {
    if (!instance_)
        return false;
    multiplier_ = std::max(2, multiplier);
    width_ = width;
    height_ = height;

    const VkFormat fmt =
        hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;

    for (auto& s : source_) {
        if (!fg::createExportImage(ctx, width, height, fmt,
                                   VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                       VK_IMAGE_USAGE_SAMPLED_BIT,
                                   s))
            return false;
    }
    dest_.resize(multiplier_ - 1);
    for (auto& d : dest_) {
        if (!fg::createExportImage(ctx, width, height, fmt,
                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                       VK_IMAGE_USAGE_SAMPLED_BIT,
                                   d))
            return false;
    }
    if (!fg::createExportTimeline(ctx, 0, timeline_))
        return false;

    std::vector<int> destFds;
    destFds.reserve(dest_.size());
    for (auto& d : dest_)
        destFds.push_back(d.fd);

    try {
        ctx_backend_ = &instance_->openContext(
            {source_[0].fd, source_[1].fd}, destFds, timeline_.fd, width, height,
            hdr, flow_scale > 0.0f ? 1.0f / flow_scale : 1.0f, /*perf=*/false);
    } catch (const std::exception& e) {
        logError(TAG, "openContext failed: %s", e.what());
        return false;
    }

    // OPAQUE_FD import consumes the fds (driver owns them now); don't close.
    for (auto& s : source_)
        s.fd = -1;
    for (auto& d : dest_)
        d.fd = -1;
    timeline_.fd = -1;

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = ctx.queue_family;
    if (vkCreateCommandPool(ctx.device, &pci, nullptr, &cmd_pool_) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo cai{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = cmd_pool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(ctx.device, &cai, &cmd_) != VK_SUCCESS)
        return false;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(ctx.device, &fci, nullptr, &fence_) != VK_SUCCESS)
        return false;

    idx_ = 1;
    fidx_ = 0;
    have_prev_ = false;
    logInfo(TAG, "interpolation ready: %ux%u, %dx (%d interpolated/frame)",
            width, height, multiplier_, multiplier_ - 1);
    return true;
}

// ------------------------------------------------------------- generation

// Records the blit of a captured frame into the current source slot.
bool FrameGen::recordCopyIn(vk::Context&, VkImage src_frame) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);

    VkImage dst = source_[fidx_ % 2].image;
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.srcAccessMask = 0;
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = dst;
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_dst);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(width_), int32_t(height_), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = {int32_t(width_), int32_t(height_), 1};
    // The captured pool image is published in TRANSFER_SRC_OPTIMAL.
    vkCmdBlitImage(cmd_, src_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);

    // Hand the image to the backend in GENERAL layout (it samples/reads it).
    VkImageMemoryBarrier to_gen = to_dst;
    to_gen.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_gen.dstAccessMask = 0;
    to_gen.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_gen.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_gen);
    vkEndCommandBuffer(cmd_);
    return true;
}

bool FrameGen::generate(vk::Context& ctx, VkImage src_frame,
                        std::vector<VkImage>& out_frames) {
    out_frames.clear();
    if (!ctx_backend_)
        return false;

    // Schedule backend generation for the (previous, current) source pair,
    // then signal the timeline once the new source frame is copied in.
    if (have_prev_) {
        try {
            instance_->scheduleFrames(*ctx_backend_);
        } catch (const std::exception& e) {
            logError(TAG, "scheduleFrames failed: %s", e.what());
            return false;
        }
    }

    recordCopyIn(ctx, src_frame);

    const uint64_t signal_value = idx_;
    VkTimelineSemaphoreSubmitInfo tl{
        VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    tl.signalSemaphoreValueCount = 1;
    tl.pSignalSemaphoreValues = &signal_value;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, &tl};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &timeline_.semaphore;
    {
        std::lock_guard lock(ctx.queue_mutex);
        if (vkQueueSubmit(ctx.queue, 1, &si, fence_) != VK_SUCCESS) {
            logError(TAG, "copy-in submit failed");
            return false;
        }
    }
    vkWaitForFences(ctx.device, 1, &fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(ctx.device, 1, &fence_);

    if (!have_prev_) {
        // Warm-up: only one source frame exists; present it as-is.
        have_prev_ = true;
        fidx_++;
        idx_ += 1;
        out_frames.push_back(src_frame);
        return true;
    }

    // Wait for the backend to finish all interpolated frames for this pair.
    const uint64_t final_value = idx_ + uint64_t(multiplier_ - 1);
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline_.semaphore;
    wi.pValues = &final_value;
    if (vkWaitSemaphores(ctx.device, &wi, 200ull * 1000 * 1000) != VK_SUCCESS) {
        logWarn(TAG, "timed out waiting for interpolated frames");
        return false;
    }

    // Present order: interpolated frames between prev and curr, then curr.
    for (auto& d : dest_)
        out_frames.push_back(d.image);
    out_frames.push_back(src_frame);

    idx_ += uint64_t(multiplier_);
    fidx_++;
    return true;
}

void FrameGen::close(vk::Context& ctx) {
    if (ctx.device)
        vkDeviceWaitIdle(ctx.device);
    if (ctx_backend_ && instance_) {
        try {
            instance_->closeContext(*ctx_backend_);
        } catch (...) {
        }
        ctx_backend_ = nullptr;
    }
    if (fence_)
        vkDestroyFence(ctx.device, fence_, nullptr);
    if (cmd_pool_)
        vkDestroyCommandPool(ctx.device, cmd_pool_, nullptr);
    fence_ = VK_NULL_HANDLE;
    cmd_pool_ = VK_NULL_HANDLE;
    for (auto& s : source_)
        fg::destroyExportImage(ctx, s);
    for (auto& d : dest_)
        fg::destroyExportImage(ctx, d);
    fg::destroyExportTimeline(ctx, timeline_);
}

} // namespace lsfg
