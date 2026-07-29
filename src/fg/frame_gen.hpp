#pragma once

#include "fg/exchange.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

namespace lsfgvk::backend {
class Instance;
class ContextImpl;
using Context = ContextImpl;
} // namespace lsfgvk::backend

namespace lsfg {

struct Options;
class Renderer;
namespace vk {
class Context;
}

// Owns the lsfg-vk frame-generation backend and drives interpolation. The
// backend parses Lossless.dll, extracts its SPIR-V shaders, and runs its own
// Vulkan device; we exchange frames with it over OPAQUE_FD-shared images plus
// a timeline semaphore.
//
// Per source frame the protocol advances a shared timeline (starting at 1):
// the app signals value `idx` when a new source image is filled, the backend
// signals `idx+1 .. idx+(multiplier-1)` as each interpolated frame lands in a
// dest image, and idx advances by `multiplier`.
class FrameGen {
public:
    FrameGen();
    ~FrameGen();

    bool load(const vk::Context& ctx, const Options& opts);
    bool loaded() const { return instance_ != nullptr; }

    // Allocates the shared source/dest images + timeline and opens a backend
    // context for the given source size. multiplier 2 => 1 interpolated frame.
    bool openInterpolation(vk::Context& ctx, uint32_t width, uint32_t height,
                           int multiplier, float flow_scale, bool hdr);
    bool interpolating() const { return ctx_backend_ != nullptr; }
    int multiplier() const { return multiplier_; }

    // Lifetime counts of interpolated frames: how many the backend produced,
    // and how many actually reached the screen (they differ when the source
    // stalls or a scene cut drops them).
    uint64_t generatedProduced() const { return gen_produced_; }
    uint64_t generatedPresented() const { return gen_presented_; }

    // Copies a freshly captured unique frame into the next source slot, kicks
    // off backend generation for the (previous, current) pair, waits for the
    // interpolated frames, and updates the display sequence (previous real +
    // interpolated frames) to be paced out over the next source interval.
    bool generate(vk::Context& ctx, VkImage src_frame, bool scene_cut);

    // Presents one frame of the current display sequence, chosen by how far
    // we are through the source interval — real for the first 1/mult, then
    // each interpolated frame in turn. Call every render iteration; FIFO
    // paces it. This is the one-frame-delayed, temporally-even presentation.
    bool presentPaced(vk::Context& ctx, Renderer& renderer);
    bool hasPair() const { return have_pair_; }

    void close(vk::Context& ctx);

    static std::filesystem::path resolveDllPath(const std::string& explicit_path);

private:
    bool recordCopyIn(vk::Context& ctx, VkImage src_frame, int hold_slot);

    std::unique_ptr<lsfgvk::backend::Instance> instance_;
    lsfgvk::backend::Context* ctx_backend_ = nullptr;

    int multiplier_ = 2;
    uint32_t width_ = 0, height_ = 0;
    VkFormat fmt_ = VK_FORMAT_R8G8B8A8_UNORM;
    std::array<fg::ExportImage, 2> source_;
    std::vector<fg::ExportImage> dest_;
    fg::ExportTimeline timeline_;

    // Stable copies of the two most recent real frames (the pool recycles its
    // images), so the previous real can be displayed while the next is
    // captured. Presentable directly.
    struct HoldImage {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    std::array<HoldImage, 2> holds_;
    int cur_hold_ = 0; // slot holding the most recent real

    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;

    std::atomic<uint64_t> gen_produced_{0};
    std::atomic<uint64_t> gen_presented_{0};

    uint64_t idx_ = 1;   // next timeline value the app will signal (lockstep
                         // with the backend's own idx, both start at 1)
    uint64_t fidx_ = 0;  // real source-frame counter

    // Display sequence paced across a source interval: [prev real, interp0,
    // interp1, ...] (size == multiplier).
    std::vector<VkImage> display_slots_;
    bool have_pair_ = false;
    double slot_start_ = 0.0;   // when the current sequence began
    double interval_ = 1.0 / 24.0; // smoothed source frame interval (seconds)
    double last_gen_time_ = 0.0;

    bool createHold(vk::Context& ctx, HoldImage& h);
    void destroyHold(vk::Context& ctx, HoldImage& h);
};

} // namespace lsfg
