#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace lsfg {

enum class PresentMode { Fifo = 0, Mailbox = 1, Immediate = 2 };

// Runtime-adjustable settings shared between the control server (writer) and
// the render loop (reader). The loop compares against its last-applied copy
// each iteration and applies whatever changed, so no per-field dirty flags are
// needed. All fields are atomic.
struct LiveSettings {
    std::atomic<int> multiplier{2};
    std::atomic<int> present_mode{int(PresentMode::Fifo)};
    std::atomic<bool> overlay{false};
    std::atomic<bool> fullscreen{false};
    std::atomic<int> scenecut_pct{45}; // % of fingerprint that = a scene cut
    std::atomic<int> dedup_sens{90};   // 1..100, duplicate-detection sensitivity
    std::atomic<float> flow_scale{1.0f};
    std::atomic<bool> frame_gen{false};
    std::atomic<bool> upscale{false};       // Anime4K pass
    std::atomic<float> a4k_strength{0.4f};
    std::atomic<float> a4k_sharpness{0.35f};
    // Requested output size; 0 = leave the window as-is. Presets use this to
    // target e.g. 4K output from a 1080p source.
    std::atomic<int> out_w{0};
    std::atomic<int> out_h{0};
    std::atomic<bool> quit{false};
};

// Live stats the control server reports back to the UI (written by the loop).
struct LiveStats {
    std::atomic<double> capture_fps{0.0};
    std::atomic<double> unique_fps{0.0};
    std::atomic<double> present_fps{0.0};
    std::atomic<double> generated_fps{0.0};   // interpolated frames produced/s
    std::atomic<double> gen_shown_fps{0.0};   // interpolated frames shown/s
    std::atomic<double> source_fps{0.0};
    std::atomic<double> latency_ms{-1.0};
    std::atomic<bool> using_dmabuf{false};
    std::atomic<bool> interpolating{false};
    std::atomic<int> src_w{0};   // captured source resolution
    std::atomic<int> src_h{0};
    std::atomic<int> out_w{0};   // presented output resolution
    std::atomic<int> out_h{0};
    char pattern[48]{"-"};      // guarded loosely; single writer, short string
    char device[64]{"-"};
};

// Line-based control server over a Unix domain socket. Commands (one per line):
//   set multiplier N | set flow F | set present fifo|mailbox|immediate
//   set overlay 0|1  | set fullscreen 0|1 | set scenecut PCT | set fg 0|1
//   quit
// Emits a `stats { ...json... }` line to each connected client ~4x/second.
class ControlServer {
public:
    ~ControlServer();
    bool start(const std::string& socket_path, LiveSettings& settings,
               LiveStats& stats);
    void stop();

private:
    void run();
    void handleLine(const std::string& line);

    int listen_fd_ = -1;
    std::string path_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    LiveSettings* settings_ = nullptr;
    LiveStats* stats_ = nullptr;
};

} // namespace lsfg
