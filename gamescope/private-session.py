#!/usr/bin/python3
"""Private capture bus with app-selected Gamescope or KDE capture and input."""
import json, os, signal, subprocess, sys, time
from pathlib import Path
from stream_fps import fps_from_pacing_line, write_stream_mangohud_conf

root = Path(__file__).parent
runtime = Path(os.environ['XDG_RUNTIME_DIR']) / 'sunshine-gamescope'
ready = runtime / 'portal-ready'
ready.unlink(missing_ok=True)
children = []


def stop(*_):
    raise KeyboardInterrupt


signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)
try:
    portal = subprocess.Popen(['/usr/bin/python3', str(root / 'portal-adapter.py'), *sys.argv[1:4], str(ready)])
    children.append(portal)
    for _ in range(100):
        if portal.poll() is not None:
            raise RuntimeError('Private capture adapter exited')
        if ready.exists():
            break
        time.sleep(0.05)
    else:
        raise RuntimeError('Private capture adapter timeout')
    env = os.environ.copy()
    desktop_env = json.loads((runtime / 'desktop-env.json').read_text())
    env.update(
        WAYLAND_DISPLAY=sys.argv[4],
        DISPLAY=sys.argv[5],
        QT_QPA_PLATFORM='offscreen',
        __EGL_VENDOR_LIBRARY_FILENAMES='/usr/share/glvnd/egl_vendor.d/50_mesa.json',
        GAMESCOPE_INPUT_REDIRECT='1',
        GAMESCOPE_INPUT_GEOMETRY='1',
        SUNSHINE_PIPEWIRE_FORCE_SHM='1',
        SUNSHINE_UPSCALER=env.get('SUNSHINE_UPSCALER', 'nis'),
        SUNSHINE_UPSCALER_SHARPNESS=env.get('SUNSHINE_UPSCALER_SHARPNESS', '0.30'),
        LD_PRELOAD=str(root / 'input-route.so') + ':' + str(root / 'capture-shm.so'),
        GAMESCOPE_CAPTURE_MODE=str(runtime / 'capture-mode'),
        GAMESCOPE_DESKTOP_WAYLAND=desktop_env['WAYLAND_DISPLAY'],
        SUNSHINE_SUPERVISOR_SOCK=str(runtime / 'supervisor.sock'),
    )
    env.pop('SUNSHINE_SDR_TO_HDR', None)
    env.pop('SUNSHINE_NATIVE_HDR', None)
    # Resolve the stable AMD PCI path each start; DRM render-node numbers may change.
    adapter = Path('/dev/dri/by-path/pci-0000:66:00.0-render').resolve(strict=True)
    backend = env.get('SUNSHINE_BACKEND', 'vibeshine').strip().lower()
    vibeshine_bin = root.parent / 'vibeshine/bin/vibeshine'
    server_bin = '/usr/bin/sunshine'
    if backend == 'vibeshine' and vibeshine_bin.is_file():
        ldd = subprocess.run(['ldd', str(vibeshine_bin)], capture_output=True, text=True, check=False)
        missing = [line.strip() for line in ldd.stdout.splitlines() if 'not found' in line]
        if ldd.returncode == 0 and not missing:
            # Pin Vulkan PyroWave to AMD Radeon 780M (RADV) so RTX 4060 stays dedicated to Gamescope rendering.
            env.setdefault('VK_DRIVER_FILES', '/usr/share/vulkan/icd.d/radeon_icd.json')
            server_bin = str(vibeshine_bin)
        else:
            print(
                f'[private-session] Vibeshine missing shared libs ({", ".join(missing) or ldd.stderr.strip()}); '
                f'run {root / "build-vibeshine.sh"} to rebuild. Falling back to /usr/bin/sunshine.',
                flush=True,
            )
    print(f'[private-session] Launching streaming backend: {server_bin} (adapter={adapter})', flush=True)
    sun = subprocess.Popen(
        ['/usr/bin/nice', '-n', '-11', '/usr/bin/setpriv', '--no-new-privs', server_bin, 'adapter_name=' + str(adapter)],
        env=env, stdout=subprocess.PIPE, text=True, errors='replace', bufsize=1,
    )
    children.append(sun)
    client_connected = False
    if sun.stdout is not None:
        for line in sun.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            if 'CLIENT CONNECTED' in line:
                client_connected = True
            elif 'CLIENT DISCONNECTED' in line:
                client_connected = False
            elif client_connected:
                fps = fps_from_pacing_line(line)
                if fps is not None:
                    try:
                        if write_stream_mangohud_conf(fps):
                            print(f'[stream-fps] Updated active stream FPS limit to {fps}', flush=True)
                    except OSError as error:
                        print(f'[stream-fps] Could not update MangoHud config: {error}', flush=True)
    raise SystemExit(sun.wait())
except KeyboardInterrupt:
    pass
finally:
    for p in reversed(children):
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
