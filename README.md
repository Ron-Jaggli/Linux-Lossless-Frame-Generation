# Linux-Lossless-Frame-Generation (lsfg-cap)

Lossless Scaling-style **capture-based frame generation for any window on
Linux** — aimed at video playback (e.g. Crunchyroll in Firefox), not games.
Unlike [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk), which injects into a
game's Vulkan swapchain, this tool captures an arbitrary window through the
desktop portal and presents an interpolated stream in its own window.

## Pipeline

```
PipeWire screencast (xdg-desktop-portal, DMA-BUF zero-copy w/ SHM fallback)
  → duplicate detection + cadence recovery        [milestone 2]
  → LSFG frame interpolation 2x/3x/4x             [milestone 3]
  → Vulkan presentation window (SDL3)             [milestone 1 ✓]
```

## Status

All milestones are implemented and validated on real content (Crunchyroll in
Firefox, KDE/Wayland, RTX 3060 Ti).

| Milestone | State |
|---|---|
| 0 — DRM black-frame test (`--drm-test`) | done — verified NOT black on Crunchyroll/Firefox (max luma ~179) |
| 1 — capture → display passthrough | done — DMA-BUF, ~25 ms end-to-end delay |
| 2 — duplicate detection + source cadence recovery | done — 160×90 fingerprint + damage dedup, cadence tracker |
| 3 — LSFG interpolation | done — 2×/3×/4×, time-paced, confirmed visibly smoother |
| 4 — polish | partial — scene-cut handling, `--overlay`, Anime4K upscaling, Qt control panel |

Frame generation consumes Lossless Scaling's shipped shaders the same way
lsfg-vk does — **you must own Lossless Scaling on Steam**; no assets are
bundled here, they are read from your own copy at runtime.

### Extras beyond the original scope

- **Anime4K-style upscaling** (`--upscale` / `--preset`) — a compute-shader
  reimplementation of the classic Anime4K gradient algorithm, applied to real
  *and* interpolated frames.
- **Qt/QML control panel** (`lsfg-cap-ui`) — live runtime control over a Unix
  socket: multiplier, flow scale, scene-cut sensitivity, upscale presets,
  present mode, overlay/fullscreen, with live stats.

## Building

Dependencies (Fedora names): `cmake ninja-build gcc-c++ pipewire-devel
vulkan-loader-devel vulkan-headers SDL3-devel libportal-devel glib2-devel
glslang`, plus `qt6-qtbase-devel qt6-qtdeclarative-devel` for the optional
control panel (skipped automatically if Qt6 is absent).

Clone with submodules — the LSFG backend is vendored from lsfg-vk:

```sh
git clone --recurse-submodules https://github.com/Ron-Jaggli/Linux-Lossless-Frame-Generation
```

On an immutable distro (Bazzite/Silverblue), build inside a distrobox — and
**match the container's Fedora release to the host's**. Qt's QML libraries link
private API that is versioned per Qt minor release, so a control panel built
against a different Qt than the host runs will fail at launch with
`version 'Qt_6.X_PRIVATE_API' not found`. Check with `rpm -q qt6-qtbase` on the
host and use the matching `fedora-toolbox` tag. (The engine itself only uses
stable APIs and is not affected.)

```sh
distrobox create --name lsfg-dev --image registry.fedoraproject.org/fedora-toolbox:44 --nvidia --yes  # match your host
distrobox enter lsfg-dev -- sudo dnf install -y gcc-c++ cmake ninja-build \
    pipewire-devel vulkan-loader-devel vulkan-headers SDL3-devel \
    libportal-devel glib2-devel
distrobox enter lsfg-dev -- cmake -B build -G Ninja
distrobox enter lsfg-dev -- cmake --build build
```

The binary talks to the host's portal/PipeWire/GPU, so it runs fine from
inside the box: `distrobox enter lsfg-dev -- ./build/lsfg-cap`.

## Usage

```sh
# frame generation + Anime4K upscaling (the usual way to run it)
lsfg-cap --fg --preset 1080p-1440p

lsfg-cap                     # passthrough only, no interpolation
lsfg-cap --fg -m 4           # 4x interpolation (3 generated frames per pair)
lsfg-cap --fg --overlay      # borderless always-on-top fullscreen takeover
lsfg-cap --drm-test          # is the capture black? (exit 2 = black)
lsfg-cap --fg-probe          # check the LSFG backend loads, then exit
```

Upscale presets: `720p-1440p`, `1080p-4k`, `1080p-1440p`, `1440p-4k`,
`sharpen`. Each sets an output resolution plus tuning suited to that scale
factor; `--preset` implies `--upscale`.

Keys: `F` fullscreen, `Esc`/`Q` quit.

### Control panel

Start the engine with a control socket, then run the UI against it:

```sh
lsfg-cap --fg --preset 1080p-1440p --control-socket /tmp/lsfg-cap.sock
lsfg-cap-ui /tmp/lsfg-cap.sock
```

Everything in the panel applies live — no restart. The engine sends its actual
settings on connect, so the controls start in sync, and streams stats back
(source cadence, capture/unique/present fps, latency, capture path).

The portal window picker appears on first run; the grant is remembered via a
portal restore token (`~/.config/lsfg-cap/restore_token`), so later runs
reattach without a dialog. `--no-restore` forces the picker.

### The DRM test (do this first)

The whole project hinges on protected video not being blacked out by the
compositor. Play a Crunchyroll video in Firefox, then:

```sh
lsfg-cap --drm-test
```

Pick the Firefox window. The tool samples mean luminance of every captured
frame for ~12 s and prints a verdict:

- `VERDICT: capture is NOT black` — proceed, frame generation is viable.
- `VERDICT: captured frames are BLACK` — the browser/compositor protects the
  surface. Plan B: different browser (Chromium flatpak), or a different
  source. Exit code 2.

On Linux, Firefox's Widevine (L3) decodes in software without a protected
video path, so window capture is *expected* to work — but verify before
building on it.

## Design notes

- **Language: C++20.** Milestone 3 integrates lsfg-vk's Vulkan pipeline
  (C++); PipeWire's C API and spa pod macros translate directly; Rust would
  put an FFI boundary exactly where the hardest integration lives.
- **Capture:** libportal drives the ScreenCast handshake; a `pw_thread_loop`
  consumes the stream. DMA-BUF is negotiated with explicit DRM format
  modifiers (queried from Vulkan, offered to the compositor, fixated on its
  choice); the SHM path is kept as an automatic fallback, including mid-stream
  renegotiation if a DMA-BUF import fails.
- **Threading:** capture thread copies each frame into a triple-buffered pool
  of `VkImage`s and fence-waits before requeueing the PipeWire buffer; the
  render thread blits the latest pool image to the swapchain. One shared
  graphics queue guarded by a mutex.
- **Latency:** every stats line logs end-to-end video delay (PipeWire pts →
  present), EMA-smoothed. Target < 50 ms so lipsync with browser audio holds.
- **Edge cases:** source resize renegotiates and rebuilds the pool; stream
  errors/session-close are detected and reported; corrupted chunks skipped;
  black frames detected by a 16×16 GPU downscale probe (every 30th frame in
  normal operation, every frame under `--drm-test`).

## Roadmap details

- **Milestone 2 (done):** every frame is downscaled to a 48×27 GPU
  fingerprint and byte-compared against the previous one; compositor
  `SPA_META_VideoDamage` short-circuits duplicates before any GPU work (only
  trusted after the first real frame). Only unique frames reach the pool. The
  duplicate/unique stream feeds a cadence tracker that recovers the true
  source fps and names the repaint pattern (e.g. `3:2 pulldown`) in the
  per-second stats line. `--no-dedup` presents every frame for comparison.
- **Milestone 3 (done):** links `lsfg-vk-backend` (GPL-3.0, vendored as a
  submodule), which extracts the SPIR-V shaders from your `Lossless.dll` — no
  transpiler needed, they ship as SPIR-V PE resources. Frames are exchanged
  over OPAQUE_FD-shared images plus a timeline semaphore; app and backend
  advance the timeline in lockstep. Presentation is **time-paced**: the
  previous real frame is shown for the first 1/N of each source interval, then
  the generated frames, evenly spaced. That costs one source frame of latency
  (the "buffer one frame ahead" requirement) and is what makes 2× actually
  look smoother rather than flashing a generated frame next to a real one.
- **Scene cuts:** interpolating across a cut warps one shot into the next
  (a melting artifact). The dedup fingerprint doubles as a cut detector — when
  most of the frame changes at once, the generated frames are dropped and the
  new real frame is shown immediately. When the source stalls (a held cel, a
  pause), presentation settles on the newest *real* frame rather than freezing
  on a synthesized midpoint.
- **Anime4K (done):** Anime4K ships as mpv GLSL hook shaders, which cannot be
  loaded into a Vulkan pipeline, so `shaders/anime4k.comp` reimplements the
  classic gradient algorithm: Catmull-Rom upscale, Sobel luma-gradient line
  detection, the "push" step that thins/darkens lineart, and a
  neighbourhood-clamped unsharp pass. Compiled to SPIR-V at build time.
- **Still open:** config file for defaults; window-resize reopen of the
  interpolation context; cadence-locked pacing against irregular sources.

## Notes from bringing this up on real hardware

- On KDE/Wayland the compositor delivers **damage-driven unique frames**, not
  a fixed-rate stream, so 23.976 fps content reads as a steady ~23.8 fps and a
  3:2 pulldown detector rarely fires. The cadence tracker handles both.
- TV anime uses **limited animation**: dialogue is genuinely ~8–12 unique fps
  (drawings held for 2–3 frames) while pans run at ~24. The dedup fingerprint
  must be fine enough (160×90, not 48×27) or a talking character's mouth
  averages away and a real frame is misread as a duplicate.
- Input forwarding (clicking through to the captured window) was implemented
  via the RemoteDesktop portal and then **reverted**: it works, but the portal
  refuses to persist remote-control grants, so the picker opens every run and
  it becomes easy to capture this tool's own window into an infinite mirror.
