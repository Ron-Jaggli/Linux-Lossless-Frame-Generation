#pragma once

#include <cstdint>
#include <string>

namespace lsfg {

// Upscale presets: an output size plus tuning suited to that scale factor.
// Shared by the CLI parser and the interactive shell so they cannot drift.
struct Preset {
    int w = 0, h = 0;      // 0 = keep the current window size
    float strength = 0.4f;
    float sharpness = 0.35f;
};

inline bool lookupPreset(const std::string& name, Preset& out) {
    if (name == "720p-1440p")       out = {2560, 1440, 0.55f, 0.45f};
    else if (name == "1080p-4k")    out = {3840, 2160, 0.55f, 0.45f};
    else if (name == "1080p-1440p") out = {2560, 1440, 0.35f, 0.30f};
    else if (name == "1440p-4k")    out = {3840, 2160, 0.40f, 0.35f};
    else if (name == "sharpen")     out = {0, 0, 0.20f, 0.50f};
    else return false;
    return true;
}

inline const char* kPresetNames =
    "720p-1440p, 1080p-4k, 1080p-1440p, 1440p-4k, sharpen";

struct Options {
    int multiplier = 2;          // frame-gen multiplier (unused until milestone 3)
    bool fullscreen = false;
    bool overlay = false;        // borderless, always-on-top, fullscreen takeover
    std::string present_mode = "fifo"; // fifo | mailbox | immediate
    bool drm_test = false;       // capture, measure brightness, report, exit
    double drm_test_seconds = 12.0;
    bool no_dmabuf = false;      // force SHM capture path
    bool no_dedup = false;       // publish every frame (still measures cadence)
    int dedup_sensitivity = 90;  // 1..100; higher = more frames judged unique
    bool validate = false;       // enable Vulkan validation layers
    bool verbose = false;
    bool no_restore = false;     // ignore saved portal restore token
    bool shell = false;          // interactive prompt on stdin (default: no args)

    // frame generation (milestone 3)
    bool frame_gen = false;      // enable LSFG interpolation
    std::string dll_path;        // Lossless.dll; empty = autodetect from lsfg-vk
    float flow_scale = 1.0f;     // LSFG motion flow scale
    bool allow_fp16 = false;     // load low-precision shader variants if supported
    bool fg_probe = false;       // load the LSFG backend, report, and exit
    std::string control_socket;  // Unix socket for the GUI/runtime control

    // Anime4K-style upscaling (milestone 5)
    bool upscale = false;        // enable the Anime4K compute pass
    float a4k_strength = 0.4f;   // line push/thinning strength
    float a4k_sharpness = 0.35f; // detail restoration
    int out_w = 0, out_h = 0;    // preset output size; 0 = use the window size
};

} // namespace lsfg
