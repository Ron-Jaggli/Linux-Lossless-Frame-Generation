# PLAN — Linux-Lossless-Frame-Generation (lsfg-cap)

> **Rewritten 2026-07-28.** Earlier revisions of this file described an empty
> repository and planned work that has since been built, run, and validated on
> real hardware. Read the state below before planning anything.

## Current state: working end to end

`lsfg-cap` captures a window via the xdg-desktop-portal ScreenCast API,
detects unique frames, interpolates between them with Lossless Scaling's
shaders, optionally upscales with an Anime4K-style pass, and presents the
result in its own Vulkan window. A separate Qt/QML panel drives it live.

Verified on: Bazzite (Fedora 43 base), KDE Plasma / Wayland, NVIDIA RTX
3060 Ti, Crunchyroll in Firefox.

| Area | State |
|---|---|
| Capture (PipeWire + portal, DMA-BUF w/ SHM fallback) | done |
| DRM black-frame test (`--drm-test`) | done — capture is **not** black |
| Duplicate detection + cadence recovery | done |
| LSFG interpolation 2×/3×/4× | done — confirmed visibly smoother |
| Scene-cut handling, stall fallback | done |
| Anime4K-style upscaling + presets | done |
| Qt/QML control panel, live settings over a socket | done |
| `--overlay` takeover mode | implemented, lightly tested |

## Architecture

```
portal ScreenCast ─▶ Capture (PipeWire thread)
                        │  160x90 GPU fingerprint -> unique? scene cut?
                        ▼
                  FramePool (triple-buffered VkImages)
                        │
                        ▼
                  FrameGen ──▶ lsfg-vk-backend (its own VkDevice)
                        │        OPAQUE_FD images + timeline semaphore
                        │        two real frames in -> N generated out
                        ▼
                  time-paced presentation ──▶ fx::Upscaler ──▶ swapchain
```

Key files: `src/capture.cpp` (dedup/cadence), `src/fg/frame_gen.cpp`
(interpolation + pacing), `src/fg/exchange.cpp` (OPAQUE_FD sharing),
`src/fx/upscaler.cpp` + `shaders/anime4k.comp`, `src/control.cpp` (socket),
`ui/` (Qt panel). The LSFG backend is vendored at `third_party/lsfg-vk`
(submodule, GPL-3.0).

## Hard-won facts — do not re-derive these

- **The LSFG shaders are SPIR-V**, shipped as PE resources inside
  `Lossless.dll`. No DXBC→SPIR-V transpiler is required.
- **Timeline lockstep:** app and backend both start `idx` at 1 and advance by
  `multiplier` per frame. Signalling out of step (e.g. an extra warm-up
  signal) makes every subsequent wait time out and freezes the window.
- **Layouts:** source images stay `TRANSFER_DST_OPTIMAL` after copy-in; dest
  images are read as `TRANSFER_SRC_OPTIMAL`.
- **Formats:** capture is B8G8R8A8, internal working images are R8G8B8A8. Use
  `vkCmdBlitImage` (converts) not `vkCmdCopyImage` (raw bytes → red/blue swap).
- **KDE/Wayland delivers damage-driven uniques**, not a fixed-rate stream, so
  23.976 fps content reads as a steady ~23.8 fps and pulldown detection rarely
  fires. The cadence tracker handles both delivery styles.
- **Anime is limited animation**: dialogue is genuinely ~8–12 unique fps
  (drawings held 2–3 frames). A fingerprint coarser than ~160x90 averages a
  moving mouth away and misreads a real frame as a duplicate.
- **Never interpolate across a scene cut** — it melts one shot into the next.
  Also never hold a generated frame when the source stalls; step to the real
  frame, since a generated frame is only valid at its own instant.
- **Input forwarding was tried and reverted.** RemoteDesktop-portal injection
  does work, but grants cannot persist, which forces the picker open every run
  and invites capturing this tool's own window (infinite mirror). Do not
  re-add without solving self-capture and overlay pointer interception.
- The games drive may be mounted at `/var/mnt/games` **or**
  `/run/media/<user>/<uuid>`; `Lossless.dll` lookup validates the configured
  path and searches known Steam roots when it has gone stale.

## Remaining work

1. Config file (`~/.config/lsfg-cap/config.toml`) for defaults.
2. Reopen the interpolation context on source resize (opened once today).
3. Cadence-locked pacing for irregular sources.
4. Verify `--overlay` more thoroughly (present-rate behaviour under KWin).
5. Latency telemetry through the frame-gen path (only the passthrough path
   currently updates the EMA).

## Ground rules

- Build inside a container on immutable hosts, and verify with a real run —
  a successful compile proves very little here.
- Do not bundle Lossless Scaling assets; read them from the user's own copy.
- The project is GPL-3.0 (it links lsfg-vk's backend).
