#!/usr/bin/python3
"""Supervise Gamescope and Sunshine as one existing user service."""
import importlib.util, json, os, re, select, signal, socket, subprocess, time
from pathlib import Path
from stream_fps import DEFAULT_FPS, normalize_fps, normalize_fps_limit, write_stream_mangohud_conf

ROOT = Path(__file__).parent
RUNTIME = Path(os.environ['XDG_RUNTIME_DIR']) / 'sunshine-gamescope'
active_gs = None
active_keep = None
active_sun = None
sup_server = None
library_sync = None
sup_path = RUNTIME / 'supervisor.sock'


def load_library_sync(initial_synced, assume_idle=False):
    try:
        spec = importlib.util.spec_from_file_location('sync_games_mod', ROOT / 'sync-games.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        cmd = ['/usr/bin/python3', str(ROOT / 'sync-games.py'), '--fail-if-busy']
        if assume_idle:
            cmd.append('--assume-idle')
        return mod.OnDemandLibrarySync(cmd, initial_synced=initial_synced)
    except Exception as error:
        print('Could not initialize on-demand Steam library sync:', type(error).__name__, error, flush=True)
        return None


def stop(*_):
    raise KeyboardInterrupt


signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)


def unix_rpc(sock_path, payload, timeout=55):
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(timeout)
        client.connect(str(sock_path))
        client.sendall(json.dumps(payload).encode() + b'\n')
        return json.loads(client.makefile('rb').readline())


def stop_process_group(proc, timeout=8):
    if proc is None or proc.poll() is not None:
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except ProcessLookupError:
        return
    try:
        proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait()


def start_gamescope_stack(base_env, fps, append_log=False):
    (RUNTIME / 'display.json').unlink(missing_ok=True)
    (RUNTIME / 'control.sock').unlink(missing_ok=True)
    gs_env = base_env.copy()
    gs_env['SUNSHINE_GAMESCOPE_HZ'] = str(fps)
    mode = 'a' if append_log else 'w'
    gs = None
    keep = None
    try:
        with (ROOT / 'gamescope.log').open(mode) as log:
            if append_log:
                log.write(f'\n=== Starting Gamescope at {fps} Hz ===\n')
                log.flush()
            gs = subprocess.Popen(
                [
                    '/usr/bin/nice', '-n', '-11',
                    '/usr/bin/gamescope', '--backend', 'headless', '--prefer-vk-device', '10de:28e0',
                    '-W', '2560', '-H', '1440', '-w', '2560', '-h', '1440',
                    '-r', str(fps),
                    '--', '/usr/bin/python3', str(ROOT / 'session-host.py'),
                ],
                env=gs_env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
            )
        deadline = time.monotonic() + 20
        nodes = []
        while time.monotonic() < deadline:
            if gs.poll() is not None:
                raise RuntimeError('Gamescope failed to start')
            items = json.loads(subprocess.run(['pw-dump'], capture_output=True, text=True, check=True, timeout=3).stdout)
            clients = {
                x['id'] for x in items
                if str(x.get('info', {}).get('props', {}).get('application.process.id')) == str(gs.pid)
            }
            nodes = [
                x for x in items
                if x['type'] == 'PipeWire:Interface:Node' and x.get('info', {}).get('props', {}).get('client.id') in clients
            ]
            if nodes and (RUNTIME / 'display.json').exists() and (RUNTIME / 'control.sock').exists():
                break
            time.sleep(0.1)
        else:
            raise RuntimeError('Gamescope did not expose its display/video node')
        node = nodes[0]
        serial = node['info']['props']['object.serial']
        display = json.loads((RUNTIME / 'display.json').read_text())
        with (ROOT / 'keepalive.log').open(mode) as log:
            keep_command = [
                'gst-launch-1.0', '-q', 'pipewiresrc', 'target-object=' + str(serial),
                '!', 'video/x-raw,format=BGRx', '!', 'fakesink', 'sync=false', 'enable-last-sample=false',
            ]
            keep = subprocess.Popen(keep_command, env=gs_env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        time.sleep(0.4)
        if gs.poll() is not None or keep.poll() is not None:
            raise RuntimeError('Gamescope video source failed')
        return gs, keep, node['id'], serial, display
    except Exception:
        stop_process_group(keep)
        stop_process_group(gs)
        raise


def main():
    global active_gs, active_keep, active_sun, sup_server, library_sync
    RUNTIME.mkdir(mode=0o700, exist_ok=True)
    initial_synced = False
    try:
        subprocess.run(['/usr/bin/python3', str(ROOT / 'sync-games.py')], check=True, timeout=20)
        initial_synced = True
    except (OSError, subprocess.SubprocessError) as error:
        print('Could not refresh game entries; using the saved Sunshine list:', type(error).__name__, flush=True)
    env = os.environ.copy()
    for k in ('LD_PRELOAD', 'MANGOHUD', 'MANGOHUD_CONFIG', 'MANGOHUD_CONFIGFILE', '__EGL_VENDOR_LIBRARY_FILENAMES'):
        env.pop(k, None)
    (RUNTIME / 'desktop-env.json').write_text(json.dumps(env))
    (RUNTIME / 'desktop-env.json').chmod(0o600)
    backend = env.get('SUNSHINE_BACKEND', 'vibeshine').strip().lower()
    vibeshine_bin = ROOT.parent / 'vibeshine/bin/vibeshine'
    server_bin = '/usr/bin/sunshine'
    if backend == 'vibeshine' and vibeshine_bin.is_file():
        ldd = subprocess.run(['ldd', str(vibeshine_bin)], capture_output=True, text=True, check=False)
        missing = [line.strip() for line in ldd.stdout.splitlines() if 'not found' in line]
        if ldd.returncode == 0 and not missing:
            server_bin = str(vibeshine_bin)
        else:
            print(
                f'[run] Vibeshine missing shared libs ({", ".join(missing) or ldd.stderr.strip()}); '
                f'run {ROOT / "build-vibeshine.sh"} to rebuild. Falling back to /usr/bin/sunshine.',
                flush=True,
            )
            env['SUNSHINE_BACKEND'] = 'sunshine'
    library_sync = load_library_sync(initial_synced=initial_synced, assume_idle=(server_bin == str(vibeshine_bin)))
    imports = subprocess.run(['nm', '-D', server_bin], capture_output=True, text=True, check=True).stdout
    if 'libevdev_uinput_create_from_device' not in imports or ' write@' not in imports:
        raise RuntimeError(f'Streaming server ({server_bin}) input ABI changed; revalidate input isolation before use.')
    # Standard SDR Gamescope output (HDR and color-conversion shims disabled).
    for key in ('GAMESCOPE_PIPEWIRE_HDR', 'SUNSHINE_NATIVE_HDR', 'SUNSHINE_SDR_TO_HDR', 'DXVK_HDR', 'ENABLE_GAMESCOPE_WSI'):
        env.pop(key, None)
    print('Gamescope SDR output enabled (HDR disabled).', flush=True)

    clean_gs_env = env.copy()
    current_fps = DEFAULT_FPS
    write_stream_mangohud_conf(current_fps)
    active_gs, active_keep, node_id, serial, display = start_gamescope_stack(clean_gs_env, current_fps, append_log=False)

    for cfg_dir in (Path.home() / '.config/sunshine', Path.home() / '.config/vibeshine'):
        if cfg_dir.is_dir():
            (cfg_dir / 'portal_token').write_text('gamescope-session')
    env['GAMESCOPE_PRIVATE_PORTAL'] = '1'
    env['GAMESCOPE_ORIGINAL_BUS'] = env['DBUS_SESSION_BUS_ADDRESS']
    active_sun = subprocess.Popen(
        [
            'dbus-run-session', '--', '/usr/bin/python3', str(ROOT / 'private-session.py'),
            str(node_id), str(serial), str(active_gs.pid), display['WAYLAND_DISPLAY'], display['DISPLAY'],
        ],
        env=env, start_new_session=True,
    )

    sup_path.unlink(missing_ok=True)
    sup_server = socket.socket(socket.AF_UNIX)
    sup_server.bind(str(sup_path))
    sup_path.chmod(0o600)
    sup_server.listen(3)
    print(
        f'Gamescope ready: native 2560x1440 at {current_fps} Hz (dynamic client FPS enabled); '
        'Sunshine scales and encodes at the Moonlight-requested resolution.',
        flush=True,
    )

    while True:
        ready, _, _ = select.select([sup_server], [], [], 0.5)
        for label, proc in (('sunshine', active_sun), ('gamescope', active_gs), ('keepalive', active_keep)):
            status = proc.poll()
            if status is not None:
                raise RuntimeError(f'Streaming component {label} ({proc.pid}) exited ({status})')
        if sup_server in ready:
            conn, _ = sup_server.accept()
            with conn:
                conn.settimeout(5)
                respawn_failed = False
                try:
                    req = json.loads(conn.makefile('rb').readline())
                    cmd = req.get('command')
                    if cmd == 'status':
                        reply = {
                            'ok': True,
                            'gamescope_hz': current_fps,
                            'gamescope_pid': active_gs.pid,
                            'message': json.dumps({'gamescope_hz': current_fps, 'gamescope_pid': active_gs.pid}),
                        }
                    elif cmd == 'sync-games':
                        if library_sync is None:
                            reply = {'ok': False, 'synced': False, 'message': 'Library sync unavailable'}
                        else:
                            res = library_sync.sync_if_changed()
                            reply = {
                                'ok': bool(res.get('ok')),
                                'synced': bool(res.get('synced')),
                                'message': res.get('reason', ''),
                            }
                    elif cmd == 'ensure-fps':
                        target_fps = normalize_fps(req.get('fps'))
                        if target_fps is None:
                            reply = {'ok': False, 'message': 'Invalid FPS value; must be between 24 and 240.'}
                        else:
                            limit_fps = normalize_fps_limit(req.get('fps_limit')) or normalize_fps_limit(target_fps)
                            write_stream_mangohud_conf(limit_fps)
                            if target_fps == current_fps:
                                reply = {
                                    'ok': True,
                                    'fps': current_fps,
                                    'restarted': False,
                                    'message': f'Gamescope already running at {current_fps} Hz.',
                                }
                            else:
                                prep = unix_rpc(RUNTIME / 'control.sock', {'command': 'prepare-respawn'}, timeout=55)
                                if not prep.get('ok'):
                                    reply = {
                                        'ok': True,
                                        'fps': current_fps,
                                        'limit_fps': limit_fps,
                                        'restarted': False,
                                        'message': f'Game running; kept Gamescope at {current_fps} Hz and updated MangoHud cap to {limit_fps} FPS.',
                                    }
                                else:
                                    saved_restore = json.loads(prep['message']).get('restore_desktop', False)
                                    stop_process_group(active_keep)
                                    stop_process_group(active_gs)
                                    active_keep = None
                                    active_gs = None
                                    try:
                                        active_gs, active_keep, node_id, serial, display = start_gamescope_stack(
                                            clean_gs_env, target_fps, append_log=True
                                        )
                                        cap_reply = unix_rpc(
                                            RUNTIME / 'capture.sock',
                                            {
                                                'source': 'update-gamescope',
                                                'node': node_id,
                                                'serial': serial,
                                                'pid': active_gs.pid,
                                                'display': display['DISPLAY'],
                                            },
                                            timeout=10,
                                        )
                                        if not cap_reply.get('ok'):
                                            raise RuntimeError('Failed to update portal capture source: ' + str(cap_reply))
                                        if saved_restore:
                                            unix_rpc(
                                                RUNTIME / 'control.sock',
                                                {'command': 'seed-state', 'restore_desktop': True},
                                                timeout=10,
                                            )
                                        current_fps = target_fps
                                        reply = {
                                            'ok': True,
                                            'fps': current_fps,
                                            'restarted': True,
                                            'message': f'Gamescope switched to {current_fps} Hz (node={node_id}, serial={serial}).',
                                        }
                                    except Exception:
                                        respawn_failed = True
                                        raise
                    else:
                        reply = {'ok': False, 'message': 'Unknown supervisor command'}
                except Exception as error:
                    reply = {'ok': False, 'message': str(error)}
                    conn.sendall(json.dumps(reply).encode() + b'\n')
                    if respawn_failed:
                        raise
                else:
                    conn.sendall(json.dumps(reply).encode() + b'\n')


try:
    main()
except KeyboardInterrupt:
    pass
finally:
    if sup_server is not None:
        try:
            sup_server.close()
        except OSError:
            pass
    sup_path.unlink(missing_ok=True)
    for proc in (active_sun, active_keep, active_gs):
        stop_process_group(proc, timeout=12)
