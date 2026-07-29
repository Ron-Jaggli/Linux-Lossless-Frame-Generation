#include "fg/frame_gen.hpp"

#include "log.hpp"
#include "options.hpp"
#include "renderer.hpp"
#include "vk/context.hpp"

#include <lsfg-vk-backend/lsfgvk.hpp>

#include <cstdlib>
#include <fstream>
#include <string>

namespace lsfg {

static const char* TAG = "framegen";

// ------------------------------------------------------------- DLL discovery

std::filesystem::path FrameGen::resolveDllPath(const std::string& explicit_path) {
    std::error_code ec;
    auto usable = [&](const std::filesystem::path& p) {
        return !p.empty() && std::filesystem::exists(p, ec);
    };

    if (!explicit_path.empty())
        return explicit_path; // honour the user's choice, even if missing
    if (const char* env = std::getenv("LSFG_DLL_PATH"); env && *env)
        return env;

    const char* home = std::getenv("HOME");
    if (!home)
        return {};
    const std::filesystem::path h(home);

    // lsfg-vk's configured path first — but only if it still resolves. Drives
    // get remounted (e.g. /run/media/... -> /var/mnt/...), which leaves that
    // config stale, so fall through to a search rather than just failing.
    std::ifstream f(h / ".config" / "lsfg-vk" / "conf.toml");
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
        if (q1 != std::string::npos && q2 != std::string::npos) {
            std::filesystem::path p = line.substr(q1 + 1, q2 - q1 - 1);
            if (usable(p))
                return p;
            logWarn(TAG, "lsfg-vk config points at %s, which no longer exists "
                         "(drive remounted?) - searching for Lossless.dll",
                    p.c_str());
            break;
        }
    }

    // Common Steam library roots, including secondary drives.
    static const char* kSuffix =
        "steamapps/common/Lossless Scaling/Lossless.dll";
    std::vector<std::filesystem::path> roots = {
        h / ".local/share/Steam",
        h / ".steam/steam",
        h / ".var/app/com.valvesoftware.Steam/data/Steam",
    };
    for (const char* base : {"/var/mnt", "/run/media", "/mnt", "/media"}) {
        std::filesystem::path bp(base);
        if (!std::filesystem::exists(bp, ec))
            continue;
        // one or two levels down: /var/mnt/games/SteamLibrary, /run/media/user/disk/...
        for (auto lvl1 : std::filesystem::directory_iterator(bp, ec)) {
            if (!lvl1.is_directory(ec))
                continue;
            roots.push_back(lvl1.path() / "SteamLibrary");
            roots.push_back(lvl1.path() / "Steam");
            for (auto lvl2 : std::filesystem::directory_iterator(lvl1.path(), ec)) {
                if (lvl2.is_directory(ec)) {
                    roots.push_back(lvl2.path() / "SteamLibrary");
                    roots.push_back(lvl2.path() / "Steam");
                }
            }
        }
    }
    for (const auto& r : roots) {
        std::filesystem::path cand = r / kSuffix;
        if (usable(cand)) {
            logInfo(TAG, "found Lossless.dll at %s", cand.c_str());
            return cand;
        }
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

// ------------------------------------------------------------ hold images

bool FrameGen::createHold(vk::Context& ctx, HoldImage& h) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt_;
    ici.extent = {width_, height_, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &h.image) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx.device, h.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex =
        ctx.findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(ctx.device, &mai, nullptr, &h.memory) != VK_SUCCESS ||
        vkBindImageMemory(ctx.device, h.image, h.memory, 0) != VK_SUCCESS) {
        destroyHold(ctx, h);
        return false;
    }
    return true;
}

void FrameGen::destroyHold(vk::Context& ctx, HoldImage& h) {
    if (h.image)
        vkDestroyImage(ctx.device, h.image, nullptr);
    if (h.memory)
        vkFreeMemory(ctx.device, h.memory, nullptr);
    h.image = VK_NULL_HANDLE;
    h.memory = VK_NULL_HANDLE;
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

    fmt_ = hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat fmt = fmt_;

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
    for (auto& h : holds_)
        if (!createHold(ctx, h))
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
    cur_hold_ = 0;
    have_pair_ = false;
    display_slots_.clear();
    last_gen_time_ = 0.0;
    logInfo(TAG, "interpolation ready: %ux%u, %dx (%d interpolated/frame)",
            width, height, multiplier_, multiplier_ - 1);
    return true;
}

// ------------------------------------------------------------- generation

// Records, into cmd_: a blit of the captured frame into the current source
// slot (for the backend) and a second copy into hold slot `hold_slot` (a
// stable, presentable copy of this real frame).
bool FrameGen::recordCopyIn(vk::Context&, VkImage src_frame, int hold_slot) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(width_), int32_t(height_), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = {int32_t(width_), int32_t(height_), 1};

    auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to,
                       VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b);
    };

    // 1. blit into the shared source image. Leave it TRANSFER_DST_OPTIMAL
    //    afterwards, as the lsfg-vk layer does (the backend reads it via its
    //    own imported image/layout).
    VkImage src_img = source_[fidx_ % 2].image;
    barrier(src_img, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdBlitImage(cmd_, src_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src_img,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);

    // 2. copy into the stable hold, ending in TRANSFER_SRC for presentation.
    VkImage hold = holds_[hold_slot].image;
    barrier(hold, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdBlitImage(cmd_, src_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hold,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);
    barrier(hold, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);

    vkEndCommandBuffer(cmd_);
    return true;
}

bool FrameGen::generate(vk::Context& ctx, VkImage src_frame, bool scene_cut) {
    if (!ctx_backend_)
        return false;

    const int next_hold = cur_hold_ ^ 1; // stable copy of this new real frame

    // Enqueue backend generation for this pair. Its prepass waits on the
    // shared timeline reaching idx_ (our upcoming source signal) and signals
    // the interpolated frames at idx_+1 .. idx_+(multiplier-1). The app and
    // backend both start idx at 1 and advance by `multiplier` each frame, so
    // they stay in lockstep — no warm-up signalling.
    try {
        instance_->scheduleFrames(*ctx_backend_);
    } catch (const std::exception& e) {
        logError(TAG, "scheduleFrames failed: %s", e.what());
        return false;
    }

    recordCopyIn(ctx, src_frame, next_hold);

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

    // Wait for the backend to finish all interpolated frames for this pair.
    const uint64_t final_value = idx_ + uint64_t(multiplier_ - 1);
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline_.semaphore;
    wi.pValues = &final_value;
    if (vkWaitSemaphores(ctx.device, &wi, 500ull * 1000 * 1000) != VK_SUCCESS) {
        logWarn(TAG, "timed out waiting for interpolated frame %llu",
                (unsigned long long)final_value);
        return false;
    }

    // Build the display sequence to pace over the *next* source interval:
    // [previous real, interp0, interp1, ...]. The interpolated frames sit
    // temporally between the previous real (in holds_[cur_hold_]) and the new
    // one (just copied into holds_[next_hold]); presenting them mid-interval
    // is what turns 2x into visibly smoother motion. One source frame of
    // display latency, as the milestone intends.
    double now = nowSeconds();
    if (last_gen_time_ > 0.0) {
        double dt = now - last_gen_time_;
        if (dt > 0.0 && dt < 0.5) // ignore pauses/seeks
            interval_ = interval_ * 0.7 + dt * 0.3;
    }
    last_gen_time_ = now;
    slot_start_ = now;

    display_slots_.clear();
    if (fidx_ == 0 || scene_cut) {
        // First frame, or a scene cut: show the NEW real frame immediately (a
        // clean hard cut). Interpolating across a cut melts one shot into the
        // next, and showing the *previous* real here would withhold the new
        // shot for a whole interval. We still ran the backend above to keep
        // the timeline in lockstep.
        display_slots_.push_back(holds_[next_hold].image);
    } else {
        display_slots_.push_back(holds_[cur_hold_].image); // previous real
        for (auto& d : dest_)
            display_slots_.push_back(d.image);             // interpolated
        gen_produced_.fetch_add(dest_.size());
    }
    have_pair_ = true;
    cur_hold_ = next_hold;

    idx_ += uint64_t(multiplier_);
    fidx_++;
    return true;
}

bool FrameGen::presentPaced(vk::Context& ctx, Renderer& renderer) {
    if (!have_pair_ || display_slots_.empty())
        return true;
    const double span = interval_ > 1e-3 ? interval_ : 1.0 / 24.0;
    double frac = (nowSeconds() - slot_start_) / span;
    if (frac < 0.0)
        frac = 0.0;

    size_t n = display_slots_.size();
    // Past the end of the interpolated window the source has stalled (a held
    // cel, a pause, or dedup finding nothing new). Step to the newest *real*
    // frame rather than freezing on a synthesized midpoint — an interpolated
    // frame is only correct at its instant in time, so holding one indefinitely
    // shows content that never existed.
    if (frac >= 1.0)
        return renderer.presentImage(ctx, holds_[cur_hold_].image, width_,
                                     height_,
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

    size_t slot = size_t(frac * double(n));
    if (slot >= n)
        slot = n - 1;
    if (slot > 0) // slot 0 is the real frame; the rest are interpolated
        gen_presented_.fetch_add(1);
    return renderer.presentImage(ctx, display_slots_[slot], width_, height_,
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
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
    for (auto& h : holds_)
        destroyHold(ctx, h);
    fg::destroyExportTimeline(ctx, timeline_);
}

} // namespace lsfg
