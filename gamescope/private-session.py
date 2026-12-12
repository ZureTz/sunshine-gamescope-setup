#!/usr/bin/python3
"""Private capture bus with app-selected Gamescope or KDE capture and input."""
import json, os, signal, subprocess, sys, time
from pathlib import Path
root=Path(__file__).parent
runtime=Path(os.environ['XDG_RUNTIME_DIR'])/'sunshine-gamescope'
ready=runtime/'portal-ready';ready.unlink(missing_ok=True)
children=[]
def stop(*_): raise KeyboardInterrupt
signal.signal(signal.SIGTERM,stop);signal.signal(signal.SIGINT,stop)
try:
    portal=subprocess.Popen(['/usr/bin/python3',str(root/'portal-adapter.py'),*sys.argv[1:4],str(ready)])
    children.append(portal)
    for _ in range(100):
        if portal.poll() is not None:raise RuntimeError('Private capture adapter exited')
        if ready.exists():break
        time.sleep(.05)
    else:raise RuntimeError('Private capture adapter timeout')
    env=os.environ.copy()
    desktop_env=json.loads((runtime/'desktop-env.json').read_text())
    env.update(WAYLAND_DISPLAY=sys.argv[4],DISPLAY=sys.argv[5],QT_QPA_PLATFORM='offscreen',
               __EGL_VENDOR_LIBRARY_FILENAMES='/usr/share/glvnd/egl_vendor.d/50_mesa.json',
               GAMESCOPE_INPUT_REDIRECT='1',GAMESCOPE_INPUT_GEOMETRY='1',
               SUNSHINE_PIPEWIRE_FORCE_SHM='1',
               LD_PRELOAD=str(root/'input-route.so')+':'+str(root/'capture-shm.so'),
               GAMESCOPE_CAPTURE_MODE=str(runtime/'capture-mode'),
               GAMESCOPE_DESKTOP_WAYLAND=desktop_env['WAYLAND_DISPLAY'])
    env.pop('SUNSHINE_SDR_TO_HDR',None)
    env.pop('SUNSHINE_NATIVE_HDR',None)
    # Resolve the stable AMD PCI path each start; DRM render-node numbers may change.
    adapter=Path('/dev/dri/by-path/pci-0000:66:00.0-render').resolve(strict=True)
    sun=subprocess.Popen(['/usr/bin/setpriv','--no-new-privs','/usr/bin/sunshine',
                          'adapter_name='+str(adapter)],env=env)
    children.append(sun)
    raise SystemExit(sun.wait())
except KeyboardInterrupt:pass
finally:
    for p in reversed(children):
        if p.poll() is None:
            p.terminate()
            try:p.wait(timeout=10)
            except subprocess.TimeoutExpired:p.kill();p.wait()
