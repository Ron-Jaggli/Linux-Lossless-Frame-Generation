#include "capture.hpp"
#include "control.hpp"
#include "fg/frame_gen.hpp"
#include "fx/upscaler.hpp"
#include "log.hpp"
#include "options.hpp"
#include "portal.hpp"
#include "renderer.hpp"
#include "vk/context.hpp"
#include "vk/frame_pool.hpp"

#include <SDL3/SDL.h>
#include <getopt.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace lsfg {

static const char* TAG = "main";
static std::atomic<bool> g_quit{false};

static void onSignal(int) { g_quit.store(true); }

static void printUsage() {
    std::printf(
        "lsfg-cap - capture a window and re-present it (frame generation soon)\n"
        "\n"
        "usage: lsfg-cap [options]\n"
        "  -m, --multiplier N       frame-gen multiplier (parsed; active in milestone 3)\n"
        "  -f, --fullscreen         start fullscreen (F toggles at runtime)\n"
        "      --overlay            borderless always-on-top fullscreen takeover\n"
        "      --present-mode M     fifo (vsync, default) | mailbox | immediate\n"
        "      --drm-test           run the black-frame test and exit with a verdict\n"
        "      --drm-test-seconds S sampling duration for --drm-test (default 12)\n"
        "      --no-dmabuf          force the SHM (CPU copy) capture path\n"
        "      --no-dedup           present every frame (skip duplicate detection)\n"
        "      --dedup-sensitivity N  1..100, how readily a frame counts as new\n"
        "                             (default 90; lower = more duplicates)\n"
        "      --fg                 enable LSFG frame generation (interpolation)\n"
        "      --dll PATH           Lossless.dll for frame gen (else autodetect)\n"
        "      --flow-scale F       LSFG motion flow scale (default 1.0)\n"
        "      --fp16               load low-precision LSFG shaders if supported\n"
        "      --fg-probe           load the LSFG backend, report, and exit\n"
        "      --control-socket P   Unix socket for the GUI / runtime control\n"
        "      --upscale            Anime4K-style upscale/enhance pass\n"
        "      --preset NAME        upscale preset; implies --upscale. One of:\n"
        "                             720p-1440p, 1080p-4k, 1080p-1440p,\n"
        "                             1440p-4k, sharpen\n"
        "      --a4k-strength F     line thinning strength 0..1 (default 0.40)\n"
        "      --a4k-sharpness F    detail restoration 0..1 (default 0.35)\n"
        "      --no-restore         always show the window picker\n"
        "      --validate           enable Vulkan validation layers\n"
        "  -v, --verbose            debug logging\n"
        "  -h, --help               this text\n"
        "\n"
        "keys: F fullscreen | Esc/Q quit\n");
}

static std::filesystem::path configDir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    std::filesystem::path base =
        xdg && *xdg ? std::filesystem::path(xdg)
                    : std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") /
                          ".config";
    return base / "lsfg-cap";
}

static std::string loadRestoreToken() {
    std::ifstream f(configDir() / "restore_token");
    std::string token;
    if (f)
        std::getline(f, token);
    return token;
}

static void saveRestoreToken(const std::string& token) {
    if (token.empty())
        return;
    std::error_code ec;
    std::filesystem::create_directories(configDir(), ec);
    std::ofstream f(configDir() / "restore_token", std::ios::trunc);
    f << token << "\n";
}

static bool parseArgs(int argc, char** argv, Options& opts) {
    static const option long_opts[] = {
        {"multiplier", required_argument, nullptr, 'm'},
        {"fullscreen", no_argument, nullptr, 'f'},
        {"present-mode", required_argument, nullptr, 1000},
        {"drm-test", no_argument, nullptr, 1001},
        {"drm-test-seconds", required_argument, nullptr, 1002},
        {"no-dmabuf", no_argument, nullptr, 1003},
        {"no-restore", no_argument, nullptr, 1004},
        {"validate", no_argument, nullptr, 1005},
        {"no-dedup", no_argument, nullptr, 1006},
        {"dedup-sensitivity", required_argument, nullptr, 1019},
        {"dll", required_argument, nullptr, 1007},
        {"fp16", no_argument, nullptr, 1008},
        {"fg-probe", no_argument, nullptr, 1009},
        {"fg", no_argument, nullptr, 1010},
        {"flow-scale", required_argument, nullptr, 1011},
        {"overlay", no_argument, nullptr, 1012},
        {"control-socket", required_argument, nullptr, 1013},
        {"upscale", no_argument, nullptr, 1014},
        {"preset", required_argument, nullptr, 1017},
        {"a4k-strength", required_argument, nullptr, 1015},
        {"a4k-sharpness", required_argument, nullptr, 1016},
        {"verbose", no_argument, nullptr, 'v'},
        {"help", no_argument, nullptr, 'h'},
        {nullptr, 0, nullptr, 0},
    };
    int c;
    while ((c = getopt_long(argc, argv, "m:fvh", long_opts, nullptr)) != -1) {
        switch (c) {
        case 'm': opts.multiplier = std::atoi(optarg); break;
        case 'f': opts.fullscreen = true; break;
        case 'v': opts.verbose = true; break;
        case 1000: opts.present_mode = optarg; break;
        case 1001: opts.drm_test = true; break;
        case 1002: opts.drm_test_seconds = std::atof(optarg); break;
        case 1003: opts.no_dmabuf = true; break;
        case 1004: opts.no_restore = true; break;
        case 1005: opts.validate = true; break;
        case 1006: opts.no_dedup = true; break;
        case 1019: opts.dedup_sensitivity = std::atoi(optarg); break;
        case 1007: opts.dll_path = optarg; break;
        case 1008: opts.allow_fp16 = true; break;
        case 1009: opts.fg_probe = true; break;
        case 1010: opts.frame_gen = true; break;
        case 1011: opts.flow_scale = std::atof(optarg); break;
        case 1012: opts.overlay = true; break;
        case 1013: opts.control_socket = optarg; break;
        case 1014: opts.upscale = true; break;
        case 1017: {
            // Presets pick an output resolution plus tuning suited to the
            // scale factor; bigger jumps want stronger line work.
            std::string p = optarg;
            opts.upscale = true;
            if (p == "720p-1440p") {
                opts.out_w = 2560; opts.out_h = 1440;
                opts.a4k_strength = 0.55f; opts.a4k_sharpness = 0.45f;
            } else if (p == "1080p-4k") {
                opts.out_w = 3840; opts.out_h = 2160;
                opts.a4k_strength = 0.55f; opts.a4k_sharpness = 0.45f;
            } else if (p == "1080p-1440p") {
                opts.out_w = 2560; opts.out_h = 1440;
                opts.a4k_strength = 0.35f; opts.a4k_sharpness = 0.30f;
            } else if (p == "1440p-4k") {
                opts.out_w = 3840; opts.out_h = 2160;
                opts.a4k_strength = 0.40f; opts.a4k_sharpness = 0.35f;
            } else if (p == "sharpen") {
                opts.a4k_strength = 0.20f; opts.a4k_sharpness = 0.50f;
            } else {
                std::fprintf(stderr, "unknown preset '%s'\n", p.c_str());
                printUsage();
                return false;
            }
            break;
        }
        case 1015: opts.a4k_strength = std::atof(optarg); break;
        case 1016: opts.a4k_sharpness = std::atof(optarg); break;
        case 'h': printUsage(); return false;
        default: printUsage(); return false;
        }
    }
    return true;
}

static int run(const Options& opts) {
    vk::Context ctx;
    if (!ctx.init(opts))
        return 1;

    // Milestone 3 stage 1: verify the LSFG backend loads and extracts shaders
    // from the user's Lossless.dll, then exit. No capture/portal needed.
    if (opts.fg_probe) {
        FrameGen fg;
        bool ok = fg.load(ctx, opts);
        logInfo(TAG, "fg-probe: %s", ok ? "OK - backend ready for interpolation"
                                         : "FAILED");
        ctx.shutdown();
        return ok ? 0 : 1;
    }

    vk::FramePool pool;
    Renderer renderer;
    if (!renderer.init(ctx, pool))
        return 1;

    // Runtime control state. Started before the portal handshake so the GUI can
    // connect (and show progress) while the window picker is still open.
    LiveSettings live;
    LiveStats lstats;
    ControlServer control;
    live.multiplier.store(opts.multiplier);
    live.flow_scale.store(opts.flow_scale);
    live.overlay.store(opts.overlay);
    live.fullscreen.store(opts.fullscreen);
    live.frame_gen.store(opts.frame_gen);
    live.upscale.store(opts.upscale);
    live.a4k_strength.store(opts.a4k_strength);
    live.a4k_sharpness.store(opts.a4k_sharpness);
    live.out_w.store(opts.out_w);
    live.out_h.store(opts.out_h);
    live.dedup_sens.store(opts.dedup_sensitivity);
    live.present_mode.store(opts.present_mode == "mailbox"
                                ? int(PresentMode::Mailbox)
                            : opts.present_mode == "immediate"
                                ? int(PresentMode::Immediate)
                                : int(PresentMode::Fifo));
    std::snprintf(lstats.device, sizeof(lstats.device), "%s",
                  ctx.device_name.c_str());
    if (!opts.control_socket.empty())
        control.start(opts.control_socket, live, lstats);

    std::atomic<bool> session_closed{false};
    PortalSession portal;
    portal.on_closed = [&] { session_closed.store(true); };
    std::string token = opts.no_restore ? "" : loadRestoreToken();
    if (!portal.begin(token))
        return 1;

    auto pumpEvents = [&](Renderer& r) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT:
                g_quit.store(true);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.key == SDLK_ESCAPE || ev.key.key == SDLK_Q)
                    g_quit.store(true);
                else if (ev.key.key == SDLK_F) {
                    bool fs = (SDL_GetWindowFlags(ctx.window) &
                               SDL_WINDOW_FULLSCREEN) != 0;
                    SDL_SetWindowFullscreen(ctx.window, !fs);
                }
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_RESIZED:
                r.notifyResize();
                break;
            default:
                break;
            }
        }
    };

    // Wait for the user to pick a window in the portal dialog, keeping the
    // output window alive meanwhile.
    while (portal.pump() && !g_quit.load()) {
        pumpEvents(renderer);
        if (!renderer.drawFrame())
            return 1;
    }
    if (g_quit.load())
        return 0;
    if (!portal.succeeded()) {
        logError(TAG, "portal setup failed: %s", portal.error().c_str());
        return 1;
    }
    saveRestoreToken(portal.restoreToken());

    Capture capture;
    // In DRM-test mode present every delivered frame so luminance is sampled
    // as widely as possible; dedup would drop identical repaints unread.
    capture.setDedup(!opts.no_dedup && !opts.drm_test);
    capture.setDedupSensitivity(opts.dedup_sensitivity);
    if (!capture.start(ctx, pool, portal.stream().pipewire_fd,
                       portal.stream().node_id, !opts.no_dmabuf))
        return 1;

    FrameGen fg;
    bool fg_active = false;
    if (opts.frame_gen) {
        if (fg.load(ctx, opts)) {
            fg_active = true;
            logInfo(TAG, "frame generation enabled (%dx); interpolation opens "
                         "on the first captured frame",
                    opts.multiplier);
        } else {
            logWarn(TAG, "frame generation unavailable; falling back to "
                         "passthrough");
        }
    }
    if (!fg_active)
        logInfo(TAG, "passthrough running (multiplier %d requested; pass --fg "
                     "for interpolation)",
                opts.multiplier);
    if (opts.drm_test)
        logInfo(TAG, "DRM black-frame test: sampling for %.0f seconds - play "
                     "your protected video now",
                opts.drm_test_seconds);

    // Runtime control (GUI / socket). Settings are seeded from the CLI opts;
    // the render loop applies whatever changed each iteration.
    auto presentToVk = [](int m) {
        switch (PresentMode(m)) {
        case PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
        case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
        default: return VK_PRESENT_MODE_FIFO_KHR;
        }
    };
    // Anime4K upscale/enhance pass (shared by passthrough and frame-gen paths).
    fx::Upscaler upscaler;
    bool upscale_ok = upscaler.init(ctx);
    bool upscale_on = false;
    if (opts.upscale && upscale_ok) {
        upscaler.setStrength(opts.a4k_strength);
        upscaler.setSharpness(opts.a4k_sharpness);
        renderer.setUpscaler(&upscaler);
        upscale_on = true;
        logInfo(TAG, "Anime4K upscaling enabled (strength %.2f, sharpness %.2f)",
                opts.a4k_strength, opts.a4k_sharpness);
    }

    if (opts.out_w > 0 && opts.out_h > 0 && !opts.overlay && !opts.fullscreen) {
        SDL_SetWindowSize(ctx.window, opts.out_w, opts.out_h);
        renderer.notifyResize();
        logInfo(TAG, "output size %dx%d (preset)", opts.out_w, opts.out_h);
    }

    // Reflect what actually came up (fg/upscale may have failed to load).
    live.upscale.store(upscale_on);
    live.frame_gen.store(fg_active);

    int applied_mult = opts.multiplier, applied_present = live.present_mode.load();
    float applied_flow = opts.flow_scale;
    bool applied_overlay = opts.overlay, applied_fs = opts.fullscreen;
    int applied_scenecut = 45;
    int applied_dedup = opts.dedup_sensitivity;
    bool fg_load_failed = false;
    int applied_out_w = opts.out_w, applied_out_h = opts.out_h;
    uint32_t cur_w = 0, cur_h = 0;

    double t_start = nowSeconds();
    double t_last_stats = t_start;
    uint64_t last_cap_frames = 0, last_unique = 0, last_presented = 0;
    uint64_t last_fg_seq = 0;
    uint64_t last_gen_produced = 0, last_gen_shown = 0;
    bool verdict_logged = false;

    while (!g_quit.load()) {
        pumpEvents(renderer);
        portal.pump();

        // --- apply live settings ---
        if (live.quit.load())
            break;
        {
            bool want_fg = live.frame_gen.load();
            if (want_fg && !fg_active) {
                if (fg.loaded() || fg.load(ctx, opts)) {
                    fg_active = true;
                    logInfo(TAG, "frame generation enabled at runtime");
                } else if (!fg_load_failed) {
                    // Report once; the loop would otherwise retry every frame.
                    fg_load_failed = true;
                    logError(TAG, "frame generation could not be enabled; "
                                  "leaving it off");
                    live.frame_gen.store(false);
                }
            } else if (!want_fg && fg_active) {
                fg.close(ctx);
                fg_active = false;
                logInfo(TAG, "frame generation disabled at runtime");
            }
            int m = live.multiplier.load();
            float fl = live.flow_scale.load();
            if (fg_active && fg.interpolating() &&
                (m != applied_mult || fl != applied_flow) && cur_w) {
                fg.close(ctx);
                fg.openInterpolation(ctx, cur_w, cur_h, m, fl, false);
            }
            applied_mult = m;
            applied_flow = fl;
            int pm = live.present_mode.load();
            if (pm != applied_present) {
                ctx.setWantedPresentMode(presentToVk(pm));
                renderer.notifyResize();
                applied_present = pm;
            }
            bool ov = live.overlay.load();
            bool fsv = live.fullscreen.load();
            if (ov != applied_overlay || fsv != applied_fs) {
                SDL_SetWindowBordered(ctx.window, ov ? false : true);
                SDL_SetWindowAlwaysOnTop(ctx.window, ov);
                SDL_SetWindowFullscreen(ctx.window, ov || fsv);
                applied_overlay = ov;
                applied_fs = fsv;
            }
            int sc = live.scenecut_pct.load();
            if (sc != applied_scenecut) {
                capture.setSceneCutPct(sc);
                applied_scenecut = sc;
            }
            int ds = live.dedup_sens.load();
            if (ds != applied_dedup) {
                capture.setDedupSensitivity(ds);
                applied_dedup = ds;
            }
            bool up = live.upscale.load() && upscale_ok;
            if (up != upscale_on) {
                renderer.setUpscaler(up ? &upscaler : nullptr);
                upscale_on = up;
            }
            if (upscale_on) {
                upscaler.setStrength(live.a4k_strength.load());
                upscaler.setSharpness(live.a4k_sharpness.load());
            }
            // Preset-requested output resolution: resize the window, which the
            // upscaler targets (it renders at swapchain size).
            int ow = live.out_w.load(), oh = live.out_h.load();
            if (ow > 0 && oh > 0 && (ow != applied_out_w || oh != applied_out_h)) {
                if (!applied_overlay && !applied_fs)
                    SDL_SetWindowSize(ctx.window, ow, oh);
                renderer.notifyResize();
                applied_out_w = ow;
                applied_out_h = oh;
            }
        }

        if (fg_active) {
            // Interpolation path: on each new unique frame, drive the LSFG
            // backend to build the paced display sequence; every iteration
            // presents the temporally-correct frame from that sequence.
            auto lease = pool.acquireRead();
            if (lease.index >= 0) {
                cur_w = lease.width;
                cur_h = lease.height;
                // Open the backend context once the source size is known.
                // (Window-resize reopen is milestone-4 polish.)
                if (!fg.interpolating())
                    fg.openInterpolation(ctx, lease.width, lease.height,
                                         applied_mult, applied_flow,
                                         /*hdr=*/false);
                if (fg.interpolating() && lease.seq != last_fg_seq) {
                    last_fg_seq = lease.seq;
                    fg.generate(ctx, lease.image, lease.scene_cut);
                }
            }
            pool.releaseRead(lease);
            if (fg.hasPair()) {
                if (!fg.presentPaced(ctx, renderer))
                    break;
            } else if (!renderer.drawFrame()) { // nothing captured yet
                break;
            }
        } else {
            if (pool.valid()) {
                cur_w = pool.width();
                cur_h = pool.height();
            }
            if (!renderer.drawFrame())
                break;
        }

        if (session_closed.load()) {
            logWarn(TAG, "capture session ended (source closed or sharing "
                         "stopped) - exiting");
            break;
        }
        if (capture.hasError()) {
            logError(TAG, "capture stream error - exiting");
            break;
        }

        double now = nowSeconds();
        if (now - t_last_stats >= 1.0) {
            double dt = now - t_last_stats;
            uint64_t cf = capture.frameCount();
            uint64_t uf = capture.uniqueCount();
            uint64_t pf = renderer.presentedFrames();
            auto cad = capture.cadence();
            char src[64];
            if (cad.valid)
                std::snprintf(src, sizeof(src), "source %5.2f fps [%s]",
                              cad.source_fps, cad.pattern.c_str());
            else
                std::snprintf(src, sizeof(src), "source     - [measuring]");
            uint64_t gp = fg_active ? fg.generatedProduced() : 0;
            uint64_t gs = fg_active ? fg.generatedPresented() : 0;
            double gen_fps = double(gp - last_gen_produced) / dt;
            double gen_shown = double(gs - last_gen_shown) / dt;
            last_gen_produced = gp;
            last_gen_shown = gs;

            char gen[48];
            if (fg_active)
                std::snprintf(gen, sizeof(gen), "gen %4.1f/s (shown %4.1f/s)",
                              gen_fps, gen_shown);
            else
                std::snprintf(gen, sizeof(gen), "gen off");
            logInfo(TAG,
                    "capture %5.1f fps (%s) | unique %5.1f fps | %s | %s | "
                    "present %5.1f fps | delay %5.1f ms | luma %.0f/%.0f",
                    double(cf - last_cap_frames) / dt,
                    capture.usingDmaBuf() ? "dmabuf" : "shm",
                    double(uf - last_unique) / dt, src, gen,
                    double(pf - last_presented) / dt, renderer.latencyMs(),
                    capture.lastLuma(), capture.maxLuma());
            lstats.capture_fps.store(double(cf - last_cap_frames) / dt);
            lstats.unique_fps.store(double(uf - last_unique) / dt);
            lstats.generated_fps.store(gen_fps);
            lstats.gen_shown_fps.store(gen_shown);
            lstats.present_fps.store(double(pf - last_presented) / dt);
            lstats.source_fps.store(cad.valid ? cad.source_fps : 0.0);
            lstats.latency_ms.store(renderer.latencyMs());
            lstats.using_dmabuf.store(capture.usingDmaBuf());
            lstats.interpolating.store(fg_active && fg.interpolating());
            lstats.src_w.store(int(cur_w));
            lstats.src_h.store(int(cur_h));
            lstats.out_w.store(int(ctx.swap_extent.width));
            lstats.out_h.store(int(ctx.swap_extent.height));
            std::snprintf(lstats.pattern, sizeof(lstats.pattern), "%s",
                          cad.valid ? cad.pattern.c_str() : "measuring");
            last_cap_frames = cf;
            last_unique = uf;
            last_presented = pf;
            t_last_stats = now;
        }

        // Black-capture verdict: after enough samples, say so once (or, in
        // --drm-test mode, print the verdict and exit).
        double elapsed = now - t_start;
        bool test_done = opts.drm_test && elapsed >= opts.drm_test_seconds;
        if ((test_done || (!verdict_logged && !opts.drm_test && elapsed > 6.0)) &&
            capture.lumaSamples() >= 3) {
            verdict_logged = true;
            double max_luma = capture.maxLuma();
            if (max_luma < 2.0) {
                logWarn(TAG, "==================================================");
                logWarn(TAG, "VERDICT: captured frames are BLACK (max luma %.2f)",
                        max_luma);
                logWarn(TAG, "The source is very likely DRM-protected at the");
                logWarn(TAG, "compositor level. Try another browser or source.");
                logWarn(TAG, "==================================================");
                if (opts.drm_test)
                    return 2;
            } else {
                logInfo(TAG, "VERDICT: capture is NOT black (max luma %.1f) - "
                             "frame generation is viable",
                        max_luma);
                if (opts.drm_test)
                    return 0;
            }
        }
        if (opts.drm_test && elapsed >= opts.drm_test_seconds + 5.0) {
            logError(TAG, "DRM test: no probe samples arrived (no frames?) - "
                          "capture is not delivering; verdict INCONCLUSIVE");
            return 3;
        }
    }

    capture.stop();
    renderer.setUpscaler(nullptr);
    upscaler.destroy(ctx);
    if (fg_active)
        fg.close(ctx);
    renderer.destroy();
    pool.destroy();
    ctx.shutdown();
    return 0;
}

} // namespace lsfg

int main(int argc, char** argv) {
    lsfg::Options opts;
    if (!lsfg::parseArgs(argc, argv, opts))
        return 0;
    if (opts.verbose)
        lsfg::g_log_level = lsfg::LogLevel::Debug;
    std::signal(SIGINT, lsfg::onSignal);
    std::signal(SIGTERM, lsfg::onSignal);
    return lsfg::run(opts);
}
