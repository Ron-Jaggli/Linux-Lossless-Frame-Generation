#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace lsfgvk::backend {
class Instance;
}

namespace lsfg {

struct Options;
namespace vk {
class Context;
}

// Owns the lsfg-vk frame-generation backend. The backend parses Lossless.dll,
// extracts its SPIR-V shader resources, and runs its own Vulkan device; we
// exchange frames with it over OPAQUE_FD-shared images and a timeline
// semaphore (wired in a later stage). This class currently handles backend
// construction and Lossless.dll discovery.
class FrameGen {
public:
    FrameGen();
    ~FrameGen();

    // Loads the backend, selecting the same GPU the capture/present device
    // uses (matched by name). Returns false with a logged reason on failure
    // (missing/invalid DLL, extraction error, unsupported device).
    bool load(const vk::Context& ctx, const Options& opts);

    bool loaded() const { return instance_ != nullptr; }

    // Resolves the Lossless.dll path: explicit --dll, then $LSFG_DLL_PATH,
    // then the `dll = "..."` entry in ~/.config/lsfg-vk/conf.toml. Empty if
    // none found.
    static std::filesystem::path resolveDllPath(const std::string& explicit_path);

private:
    std::unique_ptr<lsfgvk::backend::Instance> instance_;
};

} // namespace lsfg
