# Vibeshine Patches

Local patches applied on top of upstream [`Nonary/Vibeshine`](https://github.com/Nonary/Vibeshine) at commit `9a05afeb90d1b4b6dfde15d996fbdb84aa870180`.

## Patch List

1. **`01-pyrowave-nis-pipewire-and-linux-build.patch`**
   - Vulkan NIS upscaling shader (`pyrowave.comp`) and PyroWave encoder/core integration (`pyrowave_core.h`, `pyrowave_core.cpp`, `pyrowave_encode.cpp`)
   - PipeWire capture & cursor handling improvements (`pipewire.cpp`)
   - Guard RTX HDR synthesis with `#ifdef SUNSHINE_ENABLE_NV_TRUEHDR` for Linux builds (`video.cpp`)

2. **`02-nvhttp-refresh-applist.patch`**
   - Refresh `apps.json` (`proc::refresh`) when Moonlight requests `/applist` while idle (including optional `gamescope_sync_games_before_applist` hook and mtime/size check) so recently played/installed/uninstalled games update immediately (`nvhttp.cpp`)

3. **`03-virtual-keyboard-shift-pacing.patch`**
   - Pace 0 ms virtual-keyboard modifier bursts (`Shift + key` arriving in the same millisecond from Xbox/Steam Deck clients) so KWin/Wayland/Qt6 do not drop uppercase letters (`inputtino_keyboard.cpp`, `input.cpp`)
   - Translate printable ASCII `platf::unicode()` packets into real `Shift + VK` scancodes instead of `Ctrl+Shift+U` hex entry
   - Optional `SUNSHINE_DEBUG_KEYBOARD` logging

4. **`04-audio-persistent-sinks-and-stream-migration.patch`**
   - Keep `sink-sunshine-stereo`, `sink-sunshine-surround51`, and `sink-sunshine-surround71` persistent across session switches and service restarts instead of calling `unload_null()`, avoiding PulseAudio `SINK_REMOVE` crashes in Linux voice apps (e.g., QQ `libAVSDKPlugin.so` `AudioCapturePulse::OnDeviceRemoved`)
   - Fall back `sink.host` to a real hardware output (`alsa_output.*` / `bluez_output.*`) if the default sink was already `sink-sunshine-*` on startup
   - Automatically migrate existing playback streams from hardware / `sink-sunshine-*` sinks to the active streaming sink while leaving `AudioRelay` (`audiorelay-virtual-mic-sink`) untouched (`audio.cpp`)

5. **`05-broadcast-socket-leak-and-cloexec.patch`**
   - Call `~element_type()` in `safe::shared_t::ref()` when `_construct()` fails (`thread_safe.h`), preventing permanent socket/resource leaks when `start_broadcast()` fails mid-bind (e.g., transient UDP port collision leaving control port `47999` permanently wedged and causing Stage 4 RTSP error 500)
   - Roll back partially bound `control_server._host`, `video_sock`, and `audio_sock` via `util::fail_guard` in `start_broadcast()`, and mark all three UDP sockets `FD_CLOEXEC` on Linux (`stream.cpp`)

## Applying & Building

```sh
git clone https://github.com/Nonary/Vibeshine.git ~/.local/share/sunshine-setup/src/vibeshine
cd ~/.local/share/sunshine-setup/src/vibeshine
git checkout 9a05afeb90d1b4b6dfde15d996fbdb84aa870180
git apply /path/to/sunshine-gamescope-setup/patches/vibeshine/*.patch
/path/to/sunshine-gamescope-setup/gamescope/build-vibeshine.sh
```
