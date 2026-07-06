#pragma once

#include "fg/exchange.hpp"

#include <array>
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

    // Copies a freshly captured unique frame into the next source slot, kicks
    // off backend generation for the (previous, current) pair, and waits for
    // the interpolated frames. Fills `out_frames` with real+interpolated
    // images to present in order (size == multiplier). Returns false on error.
    bool generate(vk::Context& ctx, VkImage src_frame,
                  std::vector<VkImage>& out_frames);

    void close(vk::Context& ctx);

    static std::filesystem::path resolveDllPath(const std::string& explicit_path);

private:
    bool recordCopyIn(vk::Context& ctx, VkImage src_frame);

    std::unique_ptr<lsfgvk::backend::Instance> instance_;
    lsfgvk::backend::Context* ctx_backend_ = nullptr;

    int multiplier_ = 2;
    uint32_t width_ = 0, height_ = 0;
    std::array<fg::ExportImage, 2> source_;
    std::vector<fg::ExportImage> dest_;
    fg::ExportTimeline timeline_;

    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;

    uint64_t idx_ = 1;   // next timeline value the app will signal (lockstep
                         // with the backend's own idx, both start at 1)
    uint64_t fidx_ = 0;  // real source-frame counter
};

} // namespace lsfg
