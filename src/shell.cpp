#include "shell.hpp"

#include "control.hpp"
#include "log.hpp"
#include "options.hpp"

#include <unistd.h>

#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

namespace lsfg {

namespace {

bool parseOnOff(const std::string& v, bool& out) {
    if (v == "on" || v == "1" || v == "true" || v == "yes")  { out = true;  return true; }
    if (v == "off" || v == "0" || v == "false" || v == "no") { out = false; return true; }
    return false;
}

void prompt() {
    if (isatty(STDIN_FILENO)) {
        std::fputs("lsfg> ", stdout);
        std::fflush(stdout);
    }
}

} // namespace

Shell::~Shell() { stop(); }

void Shell::start(LiveSettings& settings, LiveStats& stats) {
    s_ = &settings;
    st_ = &stats;
    running_.store(true);
    thread_ = std::thread([this] { run(); });
}

void Shell::stop() {
    running_.store(false);
    // The thread is parked in getline; it exits when stdin closes or the
    // process ends. Detach so shutdown is never blocked by a pending read.
    if (thread_.joinable())
        thread_.detach();
}

void Shell::printHelp() {
    std::puts(
        "\ncommands:\n"
        "  fg on|off               frame generation\n"
        "  mult 2|3|4              interpolation multiplier\n"
        "  flow <0.25..2.0>        LSFG motion flow scale\n"
        "  upscale on|off          Anime4K pass\n"
        "  preset <name>           720p-1440p | 1080p-4k | 1080p-1440p |\n"
        "                          1440p-4k | sharpen   (implies upscale on)\n"
        "  lines <0..1>            Anime4K line thinning\n"
        "  detail <0..1>           Anime4K detail restore\n"
        "  size <w> <h>            output window size (0 0 = leave alone)\n"
        "  sens <1..100>           new-frame sensitivity (dedup)\n"
        "  cut <10..90>            scene-cut sensitivity, % of frame\n"
        "  present fifo|mailbox|immediate\n"
        "  overlay on|off          borderless always-on-top takeover\n"
        "  fullscreen on|off\n"
        "  log debug|info|warn     console verbosity\n"
        "  stats                   one-shot stats read-out\n"
        "  status                  current settings\n"
        "  help, quit\n");
}

void Shell::printStatus() const {
    static const char* modes[] = {"fifo", "mailbox", "immediate"};
    int pm = s_->present_mode.load();
    std::printf(
        "\n  frame gen   %s   mult %d×   flow %.2f\n"
        "  upscale     %s   lines %.2f   detail %.2f\n"
        "  output      %d×%d %s\n"
        "  sens        %d%% (new-frame)   cut %d%%\n"
        "  present     %s   overlay %s   fullscreen %s\n",
        s_->frame_gen.load() ? "on " : "off", s_->multiplier.load(),
        double(s_->flow_scale.load()),
        s_->upscale.load() ? "on " : "off", double(s_->a4k_strength.load()),
        double(s_->a4k_sharpness.load()), s_->out_w.load(), s_->out_h.load(),
        s_->out_w.load() ? "" : "(window size)", s_->dedup_sens.load(),
        s_->scenecut_pct.load(), modes[(pm >= 0 && pm <= 2) ? pm : 0],
        s_->overlay.load() ? "on" : "off",
        s_->fullscreen.load() ? "on" : "off");
}

void Shell::printStats() const {
    std::printf(
        "\n  source      %.2f fps [%s]\n"
        "  capture     %.1f fps   unique %.1f fps\n"
        "  generated   %.1f fps   (shown %.1f/s)\n"
        "  present     %.1f fps   delay %.1f ms\n"
        "  path        %s   frame gen %s\n"
        "  resolution  %d×%d → %d×%d\n",
        st_->source_fps.load(), st_->pattern, st_->capture_fps.load(),
        st_->unique_fps.load(), st_->generated_fps.load(),
        st_->gen_shown_fps.load(), st_->present_fps.load(),
        st_->latency_ms.load(), st_->using_dmabuf.load() ? "DMA-BUF" : "SHM",
        st_->interpolating.load() ? "active" : "off", st_->src_w.load(),
        st_->src_h.load(), st_->out_w.load(), st_->out_h.load());
}

void Shell::handle(const std::string& line) {
    std::istringstream is(line);
    std::string cmd;
    if (!(is >> cmd) || cmd.empty() || cmd[0] == '#')
        return;

    auto onOff = [&](std::atomic<bool>& target, const char* label) {
        std::string v;
        bool b = false;
        if (is >> v && parseOnOff(v, b)) {
            target.store(b);
            std::printf("  %s %s\n", label, b ? "on" : "off");
        } else {
            std::printf("  usage: %s on|off\n", label);
        }
    };

    if (cmd == "help" || cmd == "?") {
        printHelp();
    } else if (cmd == "quit" || cmd == "exit" || cmd == "q") {
        s_->quit.store(true);
        running_.store(false);
    } else if (cmd == "status" || cmd == "show") {
        printStatus();
    } else if (cmd == "stats") {
        printStats();
    } else if (cmd == "fg") {
        onOff(s_->frame_gen, "frame gen");
    } else if (cmd == "upscale") {
        onOff(s_->upscale, "upscale");
    } else if (cmd == "overlay") {
        onOff(s_->overlay, "overlay");
    } else if (cmd == "fullscreen") {
        onOff(s_->fullscreen, "fullscreen");
    } else if (cmd == "mult") {
        int v = 0;
        if ((is >> v) && v >= 2 && v <= 4) {
            s_->multiplier.store(v);
            std::printf("  multiplier %d×\n", v);
        } else {
            std::puts("  usage: mult 2|3|4");
        }
    } else if (cmd == "flow") {
        float v = 0;
        if ((is >> v) && v > 0.0f && v <= 4.0f) {
            s_->flow_scale.store(v);
            std::printf("  flow %.2f\n", double(v));
        } else {
            std::puts("  usage: flow 0.25..2.0");
        }
    } else if (cmd == "lines" || cmd == "detail") {
        float v = 0;
        if ((is >> v) && v >= 0.0f && v <= 1.0f) {
            if (cmd == "lines")
                s_->a4k_strength.store(v);
            else
                s_->a4k_sharpness.store(v);
            std::printf("  %s %.2f\n", cmd.c_str(), double(v));
        } else {
            std::printf("  usage: %s 0..1\n", cmd.c_str());
        }
    } else if (cmd == "sens") {
        int v = 0;
        if ((is >> v) && v >= 1 && v <= 100) {
            s_->dedup_sens.store(v);
            std::printf("  new-frame sensitivity %d%%\n", v);
        } else {
            std::puts("  usage: sens 1..100  (higher = more frames count as new)");
        }
    } else if (cmd == "cut") {
        int v = 0;
        if ((is >> v) && v >= 10 && v <= 90) {
            s_->scenecut_pct.store(v);
            std::printf("  scene-cut sensitivity %d%%\n", v);
        } else {
            std::puts("  usage: cut 10..90");
        }
    } else if (cmd == "size") {
        int w = 0, h = 0;
        if ((is >> w >> h) && w >= 0 && h >= 0) {
            s_->out_w.store(w);
            s_->out_h.store(h);
            std::printf("  output %d×%d%s\n", w, h, w ? "" : " (window size)");
        } else {
            std::puts("  usage: size <w> <h>");
        }
    } else if (cmd == "preset") {
        std::string name;
        Preset p;
        if ((is >> name) && lookupPreset(name, p)) {
            s_->upscale.store(true);
            s_->a4k_strength.store(p.strength);
            s_->a4k_sharpness.store(p.sharpness);
            if (p.w && p.h) {
                s_->out_w.store(p.w);
                s_->out_h.store(p.h);
            }
            std::printf("  preset %s (lines %.2f, detail %.2f%s)\n", name.c_str(),
                        double(p.strength), double(p.sharpness),
                        p.w ? ", resized" : "");
        } else {
            std::printf("  usage: preset <name>\n  presets: %s\n", kPresetNames);
        }
    } else if (cmd == "present") {
        std::string m;
        if (is >> m) {
            if (m == "fifo")
                s_->present_mode.store(int(PresentMode::Fifo));
            else if (m == "mailbox")
                s_->present_mode.store(int(PresentMode::Mailbox));
            else if (m == "immediate")
                s_->present_mode.store(int(PresentMode::Immediate));
            else {
                std::puts("  usage: present fifo|mailbox|immediate");
                return;
            }
            std::printf("  present %s\n", m.c_str());
        } else {
            std::puts("  usage: present fifo|mailbox|immediate");
        }
    } else if (cmd == "log") {
        std::string lvl;
        if (is >> lvl) {
            if (lvl == "debug") g_log_level = LogLevel::Debug;
            else if (lvl == "info") g_log_level = LogLevel::Info;
            else if (lvl == "warn") g_log_level = LogLevel::Warn;
            else { std::puts("  usage: log debug|info|warn"); return; }
            std::printf("  log level %s\n", lvl.c_str());
        } else {
            std::puts("  usage: log debug|info|warn");
        }
    } else {
        std::printf("  unknown command '%s' — try 'help'\n", cmd.c_str());
    }
}

void Shell::run() {
    if (isatty(STDIN_FILENO)) {
        std::puts("\nlsfg-cap interactive shell — 'help' for commands, "
                  "'quit' to exit.");
        std::puts("(per-second stats are quiet by default here; use 'stats', "
                  "or 'log info' to stream them)");
    }
    prompt();
    std::string line;
    while (running_.load() && std::getline(std::cin, line)) {
        handle(line);
        if (!running_.load())
            break;
        prompt();
    }
    // EOF (Ctrl-D) closes the session too.
    if (running_.load())
        s_->quit.store(true);
}

} // namespace lsfg
