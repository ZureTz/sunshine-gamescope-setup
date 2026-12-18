# Sunshine + Headless Gamescope Streaming Setup (Linux / KDE Wayland)

A self-contained headless Gamescope + Sunshine setup for LAN game streaming (e.g., to Steam Deck or Xbox via Moonlight) on hybrid-GPU Linux systems (NVIDIA dGPU for rendering + AMD iGPU VA-API for encoding), with per-app switching between Gamescope and the real KDE Wayland desktop.

Detailed Chinese notes and change history: [README.zh-CN.md](README.zh-CN.md)

## Structure

- `gamescope/` — Session supervisor with `nice -11` compositor priority & on-demand Steam library sync RPC (`run.py`), exact NTSC/integer FPS & early MangoHud sync (`stream_fps.py`), Steam/Gamescope controller & game-exit auto-close monitor (`session-host.py`, `control.py`, `local-steam.py`, `stream_games.py`, `sync-games.py`, `watch-app.py`), `nice -11` private XDG ScreenCast portal adapter (`private-session.py`, `portal-adapter.py`, `capture-select.py`), PipeWire SHM capture, XFixes cursor overlay & AMD iGPU NIS v1.0.3 2K→4K upscaler shim (`capture-shm.c`, `nis-upscale.h`), `libxcb` input routing, window-aspect-fit mouse/touch geometry, Xbox gamepad `View+RB -> F12` / Guide chord & `/applist` sync hook (`input-route.c`, `input-geometry.c/.h`), and KWin desktop capture helper (`desktop-capture/`).
- `bin/` — User wrappers placed in `~/.local/bin/` (`sunshine-gamescope`, `steam-gaming`, `steam-game-run`).
- `steam-game-defaults/` — Per-game Steam launch-option sync (`apply-game-defaults.py`).
- `config/` — Sanitized `sunshine.conf`, systemd user drop-in (`gamescope.conf`), and hidden `.desktop` entry granting KWin screencast permission.

## Building Native Helpers

```sh
sh gamescope/build-capture-shm.sh
sh gamescope/build-input-route.sh
sh gamescope/desktop-capture/build.sh
```

> Note: Hardware-specific identifiers such as GPU PCI/device IDs (`10de:28e0`, `pci-0000:66:00.0-render`) and display output name (`eDP-2`) in `gamescope/run.py`, `gamescope/private-session.py`, and `gamescope/portal-adapter.py` should be adjusted to match your machine. Replace `<HOME>` in `config/applications/org.local.SunshineDesktopCapture.desktop` with your absolute home path.
