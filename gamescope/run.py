#!/usr/bin/python3
"""Supervise Gamescope and Sunshine as one existing user service."""
import json,os,re,signal,subprocess,time
from pathlib import Path
ROOT=Path(__file__).parent
RUNTIME=Path(os.environ['XDG_RUNTIME_DIR'])/'sunshine-gamescope'
children=[]
def stop(*_):raise KeyboardInterrupt
signal.signal(signal.SIGTERM,stop);signal.signal(signal.SIGINT,stop)

def main():
    RUNTIME.mkdir(mode=0o700,exist_ok=True)
    try:
        subprocess.run(['/usr/bin/python3',str(ROOT/'sync-games.py')],check=True,timeout=20)
    except (OSError, subprocess.SubprocessError) as error:
        print('Could not refresh game entries; using the saved Sunshine list:',type(error).__name__,flush=True)
    env=os.environ.copy()
    for k in ('LD_PRELOAD','MANGOHUD','MANGOHUD_CONFIG','__EGL_VENDOR_LIBRARY_FILENAMES'):env.pop(k,None)
    (RUNTIME/'desktop-env.json').write_text(json.dumps(env));(RUNTIME/'desktop-env.json').chmod(0o600)
    (RUNTIME/'display.json').unlink(missing_ok=True)
    imports=subprocess.run(['nm','-D','/usr/bin/sunshine'],capture_output=True,text=True,check=True).stdout
    if 'libevdev_uinput_create_from_device' not in imports or ' write@' not in imports:
        raise RuntimeError('Sunshine input ABI changed; revalidate input isolation before use.')
    # Standard SDR Gamescope output (HDR and color-conversion shims disabled).
    for key in ('GAMESCOPE_PIPEWIRE_HDR','SUNSHINE_NATIVE_HDR','SUNSHINE_SDR_TO_HDR','DXVK_HDR','ENABLE_GAMESCOPE_WSI'):
        env.pop(key,None)
    print('Gamescope SDR output enabled (HDR disabled).',flush=True)
    with (ROOT/'gamescope.log').open('w') as log:
        gs=subprocess.Popen(['/usr/bin/gamescope','--backend','headless','--prefer-vk-device','10de:28e0',
            '-W','2560','-H','1440','-w','2560','-h','1440','-r','90','--framerate-limit','90',
            '--','/usr/bin/python3',str(ROOT/'session-host.py')],env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
    children.append(gs)
    deadline=time.monotonic()+20
    while time.monotonic()<deadline:
        if gs.poll() is not None:raise RuntimeError('Gamescope failed to start')
        items=json.loads(subprocess.run(['pw-dump'],capture_output=True,text=True,check=True,timeout=3).stdout)
        clients={x['id'] for x in items if str(x.get('info',{}).get('props',{}).get('application.process.id'))==str(gs.pid)}
        nodes=[x for x in items if x['type']=='PipeWire:Interface:Node' and x.get('info',{}).get('props',{}).get('client.id') in clients]
        if nodes and (RUNTIME/'display.json').exists():break
        time.sleep(.1)
    else:raise RuntimeError('Gamescope did not expose its display/video node')
    node=nodes[0]; serial=node['info']['props']['object.serial']
    display=json.loads((RUNTIME/'display.json').read_text())
    with (ROOT/'keepalive.log').open('w') as log:
        keep_command=['gst-launch-1.0','-q','pipewiresrc','target-object='+str(serial),'!','video/x-raw,format=BGRx','!','fakesink','sync=false']
        keep=subprocess.Popen(keep_command,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
    children.append(keep)
    time.sleep(.5)
    if gs.poll() is not None or keep.poll() is not None:raise RuntimeError('Gamescope video source failed')
    (Path.home()/'.config/sunshine/portal_token').write_text('gamescope-session')
    env['GAMESCOPE_PRIVATE_PORTAL']='1';env['GAMESCOPE_ORIGINAL_BUS']=env['DBUS_SESSION_BUS_ADDRESS']
    sun=subprocess.Popen(['dbus-run-session','--','/usr/bin/python3',str(ROOT/'private-session.py'),str(node['id']),str(serial),str(gs.pid),display['WAYLAND_DISPLAY'],display['DISPLAY']],env=env,start_new_session=True)
    children.append(sun)
    print('Gamescope ready: native 2560x1440 at 90 Hz for rendering and capture; Sunshine scales and encodes at the Moonlight-requested resolution (720p preferred).',flush=True)
    # Blocking wait: no log watcher, frame-limit polling or periodic config writes.
    pid,status=os.wait()
    raise RuntimeError(f'Streaming component {pid} exited ({status})')

try:main()
except KeyboardInterrupt:pass
finally:
    for p in reversed(children):
        try:os.killpg(p.pid,signal.SIGTERM)
        except ProcessLookupError:pass
    for p in reversed(children):
        try:p.wait(timeout=12)
        except subprocess.TimeoutExpired:
            try:os.killpg(p.pid,signal.SIGKILL)
            except ProcessLookupError:pass
            p.wait()
