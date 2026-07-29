#include "control.hpp"

#include "log.hpp"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <sstream>

namespace lsfg {

static const char* TAG = "control";

ControlServer::~ControlServer() { stop(); }

bool ControlServer::start(const std::string& socket_path, LiveSettings& settings,
                          LiveStats& stats) {
    settings_ = &settings;
    stats_ = &stats;
    path_ = socket_path;

    listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        logError(TAG, "socket() failed");
        return false;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
    unlink(path_.c_str()); // clear a stale socket
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        logError(TAG, "bind(%s) failed", path_.c_str());
        close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    if (listen(listen_fd_, 1) < 0) {
        logError(TAG, "listen() failed");
        close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    running_.store(true);
    thread_ = std::thread([this] { run(); });
    logInfo(TAG, "control socket listening at %s", path_.c_str());
    return true;
}

void ControlServer::stop() {
    if (!running_.exchange(false))
        return;
    if (thread_.joinable())
        thread_.join();
    if (listen_fd_ >= 0)
        close(listen_fd_);
    listen_fd_ = -1;
    if (!path_.empty())
        unlink(path_.c_str());
}

void ControlServer::handleLine(const std::string& line) {
    std::istringstream is(line);
    std::string verb, key;
    is >> verb;
    if (verb == "quit") {
        settings_->quit.store(true);
        return;
    }
    if (verb != "set")
        return;
    is >> key;
    if (key == "multiplier") {
        int v = 2;
        is >> v;
        if (v >= 2 && v <= 4)
            settings_->multiplier.store(v);
    } else if (key == "flow") {
        float v = 1.0f;
        is >> v;
        if (v > 0.0f && v <= 4.0f)
            settings_->flow_scale.store(v);
    } else if (key == "present") {
        std::string m;
        is >> m;
        if (m == "fifo")
            settings_->present_mode.store(int(PresentMode::Fifo));
        else if (m == "mailbox")
            settings_->present_mode.store(int(PresentMode::Mailbox));
        else if (m == "immediate")
            settings_->present_mode.store(int(PresentMode::Immediate));
    } else if (key == "overlay") {
        int v = 0;
        is >> v;
        settings_->overlay.store(v != 0);
    } else if (key == "fullscreen") {
        int v = 0;
        is >> v;
        settings_->fullscreen.store(v != 0);
    } else if (key == "scenecut") {
        int v = 45;
        is >> v;
        if (v >= 1 && v <= 100)
            settings_->scenecut_pct.store(v);
    } else if (key == "fg") {
        int v = 0;
        is >> v;
        settings_->frame_gen.store(v != 0);
    } else if (key == "dedup") {
        int v = 90;
        is >> v;
        if (v >= 0 && v <= 100)
            settings_->dedup_sens.store(v);
    } else if (key == "upscale") {
        int v = 0;
        is >> v;
        settings_->upscale.store(v != 0);
    } else if (key == "a4kstrength") {
        float v = 0.4f;
        is >> v;
        if (v >= 0.0f && v <= 1.0f)
            settings_->a4k_strength.store(v);
    } else if (key == "a4ksharpness") {
        float v = 0.35f;
        is >> v;
        if (v >= 0.0f && v <= 1.0f)
            settings_->a4k_sharpness.store(v);
    } else if (key == "outsize") {
        int w = 0, h = 0;
        is >> w >> h;
        if (w >= 0 && h >= 0 && w <= 16384 && h <= 16384) {
            settings_->out_w.store(w);
            settings_->out_h.store(h);
        }
    }
}

void ControlServer::run() {
    std::string rxbuf;
    int client = -1;
    double last_stats = nowSeconds();

    while (running_.load()) {
        pollfd fds[2];
        int n = 0;
        fds[n++] = {listen_fd_, POLLIN, 0};
        if (client >= 0)
            fds[n++] = {client, POLLIN, 0};
        int pr = poll(fds, n, 100);
        if (pr < 0)
            break;

        if (fds[0].revents & POLLIN) {
            int c = accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (c >= 0) {
                if (client >= 0)
                    close(client); // one client at a time
                client = c;
                rxbuf.clear();
                // Send the engine's current settings so the UI starts in sync
                // rather than at its own widget defaults (otherwise toggling a
                // control that is already on just turns it off).
                char sb[512];
                static const char* modes[] = {"fifo", "mailbox", "immediate"};
                int pm = settings_->present_mode.load();
                int sl = std::snprintf(
                    sb, sizeof(sb),
                    "state {\"fg\":%d,\"multiplier\":%d,\"flow\":%.2f,"
                    "\"present\":\"%s\",\"overlay\":%d,\"fullscreen\":%d,"
                    "\"scenecut\":%d,\"dedup\":%d,\"upscale\":%d,"
                    "\"a4k_strength\":%.2f,\"a4k_sharpness\":%.2f}\n",
                    settings_->frame_gen.load() ? 1 : 0,
                    settings_->multiplier.load(),
                    double(settings_->flow_scale.load()),
                    modes[(pm >= 0 && pm <= 2) ? pm : 0],
                    settings_->overlay.load() ? 1 : 0,
                    settings_->fullscreen.load() ? 1 : 0,
                    settings_->scenecut_pct.load(), settings_->dedup_sens.load(),
                    settings_->upscale.load() ? 1 : 0,
                    double(settings_->a4k_strength.load()),
                    double(settings_->a4k_sharpness.load()));
                if (sl > 0 && write(client, sb, size_t(sl)) < 0) {
                    close(client);
                    client = -1;
                }
            }
        }
        if (client >= 0 && n > 1 && (fds[1].revents & (POLLIN | POLLHUP))) {
            char tmp[512];
            ssize_t r = read(client, tmp, sizeof(tmp));
            if (r <= 0) {
                close(client);
                client = -1;
            } else {
                rxbuf.append(tmp, size_t(r));
                size_t pos;
                while ((pos = rxbuf.find('\n')) != std::string::npos) {
                    handleLine(rxbuf.substr(0, pos));
                    rxbuf.erase(0, pos + 1);
                }
            }
        }

        double now = nowSeconds();
        if (client >= 0 && now - last_stats >= 0.25) {
            last_stats = now;
            char buf[512];
            int len = std::snprintf(
                buf, sizeof(buf),
                "stats {\"capture_fps\":%.1f,\"unique_fps\":%.1f,"
                "\"generated_fps\":%.1f,\"gen_shown_fps\":%.1f,"
                "\"present_fps\":%.1f,\"source_fps\":%.2f,\"latency_ms\":%.1f,"
                "\"dmabuf\":%d,\"interpolating\":%d,\"pattern\":\"%s\","
                "\"device\":\"%s\",\"src_w\":%d,\"src_h\":%d,"
                "\"out_w\":%d,\"out_h\":%d}\n",
                stats_->capture_fps.load(), stats_->unique_fps.load(),
                stats_->generated_fps.load(), stats_->gen_shown_fps.load(),
                stats_->present_fps.load(), stats_->source_fps.load(),
                stats_->latency_ms.load(), stats_->using_dmabuf.load() ? 1 : 0,
                stats_->interpolating.load() ? 1 : 0, stats_->pattern,
                stats_->device, stats_->src_w.load(), stats_->src_h.load(),
                stats_->out_w.load(), stats_->out_h.load());
            if (len > 0 && write(client, buf, size_t(len)) < 0) {
                close(client);
                client = -1;
            }
        }
    }
    if (client >= 0)
        close(client);
}

} // namespace lsfg
