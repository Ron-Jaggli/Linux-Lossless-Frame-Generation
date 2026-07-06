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

std::filesystem::path FrameGen::resolveDllPath(const std::string& explicit_path) {
    if (!explicit_path.empty())
        return explicit_path;

    if (const char* env = std::getenv("LSFG_DLL_PATH"); env && *env)
        return env;

    // Reuse lsfg-vk's own configured path if present: conf.toml has a line
    // like  dll = "/path/to/Lossless.dll"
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

bool FrameGen::load(const vk::Context& ctx, const Options& opts) {
    std::filesystem::path dll = resolveDllPath(opts.dll_path);
    if (dll.empty()) {
        logError(TAG, "no Lossless.dll found (pass --dll PATH, set "
                      "LSFG_DLL_PATH, or configure lsfg-vk). Frame generation "
                      "needs Lossless Scaling installed.");
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(dll, ec)) {
        logError(TAG, "Lossless.dll not found at %s", dll.c_str());
        return false;
    }

    // Select the same physical device the capture/present pipeline chose, so
    // OPAQUE_FD image sharing stays on one GPU.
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

    // The Vulkan loader cannot cleanly destroy the extra instance/device the
    // backend creates; leak them deliberately (as lsfg-vk does) to avoid a
    // teardown crash.
    lsfgvk::backend::makeLeaking();

    logInfo(TAG, "LSFG backend loaded from %s (device '%s', fp16 %s)",
            dll.c_str(), want.c_str(), opts.allow_fp16 ? "requested" : "off");
    return true;
}

} // namespace lsfg
