#!/usr/bin/python3
"""Own a static idle window and start Steam inside this Gamescope on request."""
import json, os, re, select, signal, socket, subprocess, time
from contextlib import contextmanager
from pathlib import Path
from Xlib import X, Xatom, display
from stream_games import terminate_streaming_games

try:
    if os.getpriority(os.PRIO_PROCESS, 0) < 0:
        os.setpriority(os.PRIO_PROCESS, 0, 0)
except OSError:
    pass

ROOT = Path(__file__).parent
RUNTIME = Path(os.environ['XDG_RUNTIME_DIR']) / 'sunshine-gamescope'
CURRENT_HZ = int(os.environ.get('SUNSHINE_GAMESCOPE_HZ', '90'))
base_env = json.loads((RUNTIME/'desktop-env.json').read_text())
steam_child = None
steam_mode = None
desktop_unit = None
restore_desktop = False
stopping = False
DIALOG_APPID = 770
STANDALONE_APPID = 771
# Linux /proc/<pid>/comm truncates to 15 chars ('srt-client-container' -> 'srt-client-cont').
CONTAINER_COMMS = ('srt-client-cont', 'srt-client-container', 'srt-bwrap', 'pv-adverb')

def steam_processes():
    found = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid() or (p/'comm').read_text().strip() != 'steam': continue
            env = dict(x.split('=', 1) for x in (p/'environ').read_bytes().decode(errors='replace').split('\0') if '=' in x)
            found.append((int(p.name), env.get('SUNSHINE_GAMESCOPE') == '1'))
        except (OSError, ValueError): pass
    return found

def steam_runtime_processes():
    found = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid(): continue
            comm = (p/'comm').read_text().strip()
            if comm == 'steamwebhelper' or comm in CONTAINER_COMMS:
                found.append(int(p.name))
        except OSError: pass
    return found

def is_steam_update_ui(pid):
    try:
        return b'-child-update-ui\x00' in (Path('/proc') / str(pid) / 'cmdline').read_bytes()
    except OSError:
        return False

def gamescope_runtime_state():
    has_container = False
    has_webhelper = False
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid(): continue
            comm = (p/'comm').read_text().strip()
            if comm != 'steamwebhelper' and comm not in CONTAINER_COMMS:
                continue
            if b'SUNSHINE_GAMESCOPE=1' not in (p/'environ').read_bytes().split(b'\0'):
                continue
            if comm == 'steamwebhelper':
                has_webhelper = True
            else:
                has_container = True
        except OSError:
            pass
    return has_container, has_webhelper

def reap_steam_child():
    global steam_child
    if steam_child is not None and steam_child.poll() is not None:
        try:
            steam_child.wait(timeout=1)
        except (OSError, subprocess.SubprocessError):
            pass
        steam_child = None

def steam_launcher_processes():
    found = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid(): continue
            cmd = (p/'cmdline').read_bytes()
            if (b'/steam-gaming\x00' in cmd or b'/Steam/steam.sh\x00' in cmd) and b'-shutdown' not in cmd:
                found.append(int(p.name))
        except OSError: pass
    return found

def desktop_unit_active():
    if not desktop_unit:
        return False
    try:
        res = subprocess.run(['systemctl', '--user', 'is-active', '--quiet', desktop_unit], env=base_env, timeout=3)
        return res.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False

def active_steam_pid():
    try:
        pid = int((Path.home() / '.steam/steam.pid').read_text().strip())
    except (OSError, ValueError):
        return None
    if pid <= 0:
        return None
    p = Path('/proc') / str(pid)
    try:
        if p.stat().st_uid == os.getuid() and (p / 'comm').read_text().strip() == 'steam' and not is_steam_update_ui(pid):
            return pid
    except OSError:
        pass
    return None

def running_game_appids():
    appids = set()
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid(): continue
            command = (p/'cmdline').read_bytes() if (p/'comm').read_text().strip() == 'reaper' else b''
            if b'SteamLaunch' in command:
                match = re.search(rb'(?:^|\x00)AppId=([0-9]+)(?:\x00|$)', command)
                appids.add(int(match[1]) if match else 0)
        except OSError: pass
    return appids

def running_standalone_processes():
    found = []
    for p in Path('/proc').iterdir():
        if not p.name.isdigit(): continue
        try:
            if p.stat().st_uid != os.getuid(): continue
            stat_text = (p / 'stat').read_text()
            if stat_text.rsplit(')', 1)[1].split()[0] == 'Z':
                continue
            raw_env = (p / 'environ').read_bytes().split(b'\0')
            if b'SUNSHINE_GAMESCOPE=1' in raw_env and b'SUNSHINE_GAMESCOPE_STANDALONE=1' in raw_env:
                found.append(int(p.name))
        except (OSError, IndexError, ValueError):
            pass
    return found

def running_games():
    return bool(running_game_appids()) or bool(running_standalone_processes())

@contextmanager
def desktop_rendering_for_shutdown(processes):
    # KDE stops presenting desktop frames with every output in DPMS off.
    # The desktop Steam client can then stall while closing its web UI.
    # Wake only for the handoff, keep the lock intact, and restore DPMS even
    # when Steam refuses to exit. Headless Steam does not need this workaround.
    restore_off = False
    env = dict(base_env, LC_ALL='C', QT_QPA_PLATFORM='wayland')
    command = ['/usr/bin/kscreen-doctor', '--dpms']
    try:
        if any(not inside for _, inside in processes):
            try:
                result = subprocess.run(command+['show'], env=env, capture_output=True,
                                        text=True, check=True, timeout=5)
                states = re.findall(r'^dpms mode for screen .+: (\w+)$', result.stdout, re.M)
                if states and all(state == 'off' for state in states):
                    restore_off = True
                    print('Temporarily waking KDE outputs so desktop Steam can exit.', flush=True)
                    subprocess.run(command+['on'], env=env, capture_output=True, check=True, timeout=5)
            except (OSError, subprocess.SubprocessError) as error:
                print('Desktop DPMS preparation failed:', type(error).__name__, flush=True)
        yield
    finally:
        if restore_off:
            try:
                subprocess.run(command+['off'], env=env, capture_output=True, check=True, timeout=5)
                print('Restored KDE outputs to DPMS off.', flush=True)
            except (OSError, subprocess.SubprocessError) as error:
                print('Could not restore DPMS off:', type(error).__name__, flush=True)

def shutdown_steam():
    global desktop_unit
    # If a Steam launch (e.g., just-restored desktop Steam) is mid-bootstrap,
    # wait for its client process to appear so we shut it down cleanly instead
    # of racing with it.
    boot_deadline = time.monotonic() + 10
    while not steam_processes() and (desktop_unit_active() or steam_launcher_processes()) and time.monotonic() < boot_deadline:
        time.sleep(.2)
    processes = steam_processes()
    if processes:
        if running_games(): raise RuntimeError('A Steam game is running. Exit the game before switching Steam sessions.')
        with desktop_rendering_for_shutdown(processes):
            deadline = time.monotonic() + 35
            next_send = 0.0
            while steam_processes() and time.monotonic() < deadline:
                now = time.monotonic()
                if now >= next_send:
                    try:
                        subprocess.run(['/usr/bin/steam', '-shutdown'], env=base_env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
                    except (subprocess.TimeoutExpired, OSError):
                        pass
                    next_send = now + 2.0
                time.sleep(.2)
            if steam_processes(): raise RuntimeError('Steam did not exit; it has been left running. Close its dialog and retry.')
    # Wait briefly for SteamRT3 container, launcher, and webhelper teardown to finish
    # so the next Steam instance does not race with the exiting session.
    drain = time.monotonic() + 6
    while (steam_runtime_processes() or steam_launcher_processes() or active_steam_pid() is not None or desktop_unit_active()) and time.monotonic() < drain:
        time.sleep(.2)
    if not desktop_unit_active():
        desktop_unit = None

def launch_desktop():
    global desktop_unit
    # A new process session is insufficient: it would still belong to
    # Sunshine's systemd cgroup and get killed when Sunshine restarts.
    unit = 'app-steam-local-' + str(time.time_ns())
    command=['systemd-run','--user','--collect','--quiet','--unit='+unit]
    for key in ('DISPLAY','WAYLAND_DISPLAY','DBUS_SESSION_BUS_ADDRESS','XAUTHORITY','XDG_RUNTIME_DIR'):
        if key in base_env:command.append('--setenv='+key+'='+base_env[key])
    command.extend([str(Path.home()/'.local/bin/steam-gaming'),'-silent'])
    subprocess.run(command,env=base_env,check=True,timeout=10)
    desktop_unit = unit + '.service'

def validate_appid(value):
    if not isinstance(value, str) or not re.fullmatch(r'[1-9][0-9]{0,9}', value) or int(value) > 0xffffffff:
        raise ValueError('A positive numeric Steam App ID is required.')
    return int(value)

def focus_direct_game(appid):
    # Keep a static fallback while the game loads and after it exits.
    # Priority: selected game > interactive Steam pre-launch dialogs (e.g. Vulkan
    # shader compilation / Skip, cloud conflict) > static idle backdrop.
    show_idle()
    screen.root.change_property(d.intern_atom('GAMESCOPECTRL_BASELAYER_APPID'), Xatom.CARDINAL, 32, [appid, DIALOG_APPID, 769])
    d.flush()


def tag_direct_dialogs():
    """Expose interactive Steam pre-launch dialogs (shader cache, cloud sync, etc.)
    in Gamescope while keeping tiny desktop notification toasts hidden."""
    if steam_mode != 'direct':
        return
    atom_steam_game = d.intern_atom('STEAM_GAME')
    changed = False
    try:
        children = screen.root.query_tree().children
    except Exception:
        return
    for w in children:
        if w.id == window.id:
            continue
        try:
            attr = w.get_attributes()
            if attr.map_state != X.IsViewable or attr.override_redirect:
                continue
            prop = w.get_full_property(atom_steam_game, Xatom.CARDINAL)
            if prop and prop.value and prop.value[0] != 0:
                continue
            geom = w.get_geometry()
            # Keep tiny desktop toasts (e.g. 283x70 Steam notifications) hidden.
            if geom.width <= 360 and geom.height <= 140:
                continue
            w.change_property(atom_steam_game, Xatom.CARDINAL, 32, [DIALOG_APPID])
            changed = True
        except Exception:
            continue
    if changed:
        d.flush()

def steam_client_env(mode, direct=False):
    # Gamescope runs without --steam, so external STEAM_OVERLAY compositing and
    # GAMESCOPE_FOCUSED_APP screenshot coordination are inactive. Hide Gamescope
    # session markers from Steam so Plat_IsGamescope() is false and Steam uses its
    # standard in-process Vulkan/GL swapchain overlay (gameoverlayui) and screenshots.
    env = os.environ.copy()
    env['SUNSHINE_GAMESCOPE'] = '1'
    env['SUNSHINE_GAMESCOPE_MODE'] = mode
    env['SDL_VIDEODRIVER'] = 'x11'
    env['QT_QPA_PLATFORM'] = 'xcb'
    for key in (
        'DBUS_SESSION_BUS_ADDRESS',
        'DBUS_SESSION_BUS_PID',
        'DBUS_SESSION_BUS_WINDOWID',
        'GAMESCOPE_WAYLAND_DISPLAY',
        'GAMESCOPE_LIMITER_FILE',
        'WAYLAND_DISPLAY',
        'MANGOHUD_CONFIG',
        'MANGOHUD_CONFIGFILE',
        'ENABLE_GAMESCOPE_WSI',
        'LD_PRELOAD',
        'XMODIFIERS',
        'GTK_IM_MODULE',
        'QT_IM_MODULE',
        'SDL_IM_MODULE',
    ):
        env.pop(key, None)
    for key in list(env):
        if key.startswith('STEAM_GAMESCOPE_') or key.startswith('STEAM_GAME_DISPLAY_'):
            env.pop(key, None)
    desktop = base_env.get('XDG_CURRENT_DESKTOP')
    if desktop and desktop != 'gamescope':
        env['XDG_CURRENT_DESKTOP'] = desktop
    elif env.get('XDG_CURRENT_DESKTOP') == 'gamescope':
        env.pop('XDG_CURRENT_DESKTOP', None)
    env['DISABLE_GAMESCOPE_WSI'] = '1'
    if direct:
        for key in ('SteamTenfoot', 'SteamDeck', 'STEAM_GAMEPADUI'):
            env.pop(key, None)
    return env

def start_steam(appid=None):
    global steam_child, steam_mode, restore_desktop
    mode = 'direct' if appid is not None else 'bigpicture'
    processes = steam_processes()
    master_now = active_steam_pid()
    live_pids = {pid for pid, inside in processes if inside}
    if processes and all(inside for _, inside in processes) and steam_mode == mode and master_now is not None and master_now in live_pids:
        if appid is None:
            subprocess.Popen(['/usr/bin/steam', 'steam://open/bigpicture'], env=steam_client_env(mode), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            return 'Steam is already running in Gamescope.'
        active = running_game_appids()
        if active == {appid}:
            return f'Resuming game {appid} in Gamescope, without Big Picture.'
        if active:
            raise RuntimeError('A Steam game is running. Exit it before launching another game.')
        focus_direct_game(appid)
        subprocess.Popen(['/usr/bin/steam', '-silent', '-applaunch', str(appid)], env=steam_client_env(mode, direct=True), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return f'Steam requested game {appid} directly, without Big Picture.'
    restore_desktop |= any(not inside for _, inside in processes) or desktop_unit_active()
    shutdown_steam()
    steam_mode = None
    env = steam_client_env(mode, direct=(appid is not None))
    if appid is not None:
        focus_direct_game(appid)
        arguments = ['-silent', '-applaunch', str(appid)]
    else:
        show_idle()
        arguments = ['-gamepadui']
    reap_steam_child()
    for attempt in range(2):
        with (ROOT/'steam.log').open('a') as log:
            # Isolate headless Steam and games on a private session D-Bus so
            # Steam/SDL/Proton ScreenSaver Inhibit & SimulateUserActivity calls
            # cannot wake or keep the host KDE laptop display on.
            steam_child = subprocess.Popen(
                ['/usr/bin/dbus-run-session', '--', str(Path.home()/'.local/bin/steam-gaming'), *arguments],
                env=env, stdout=log, stderr=subprocess.STDOUT,
            )
        deadline = time.monotonic() + 25
        stable_master = None
        stable_since = 0.0
        while time.monotonic() < deadline:
            live = {pid for pid, inside in steam_processes() if inside and not is_steam_update_ui(pid)}
            master = active_steam_pid()
            has_container, has_webhelper = gamescope_runtime_state()
            now = time.monotonic()
            if master is not None and master in live and (has_container or has_webhelper):
                if master != stable_master:
                    stable_master = master
                    stable_since = now
                if has_webhelper or (now - stable_since) >= 1.5:
                    steam_mode = mode
                    if appid is not None:
                        return f'Steam requested game {appid} directly at 2560x1440, {CURRENT_HZ} Hz, without Big Picture.'
                    window.unmap(); d.flush()
                    return f'Steam started in Gamescope at {screen.width_in_pixels}x{screen.height_in_pixels}, {CURRENT_HZ} Hz; capture output is native 2560x1440.'
            else:
                stable_master = None
            if steam_child.poll() is not None and not live and not has_container:
                break
            time.sleep(.2)
        reap_steam_child()
        if attempt == 0:
            print('Steam exited during SteamRT bootstrap; draining helpers before retry.', flush=True)
            drain_deadline = time.monotonic() + 6
            while (steam_processes() or steam_runtime_processes() or steam_launcher_processes()) and time.monotonic() < drain_deadline:
                time.sleep(.2)
            continue
    if restore_desktop and not steam_processes(): launch_desktop()
    raise RuntimeError('Steam failed to start in Gamescope. See gamescope/steam.log.')

def tag_standalone_windows():
    """Promote non-Steam standalone app windows inside headless Gamescope."""
    if steam_mode != 'standalone':
        return
    atom_steam_game = d.intern_atom('STEAM_GAME')
    changed = False
    try:
        children = screen.root.query_tree().children
    except Exception:
        return
    for w in children:
        if w.id == window.id:
            continue
        try:
            attr = w.get_attributes()
            if attr.map_state != X.IsViewable or attr.override_redirect:
                continue
            prop = w.get_full_property(atom_steam_game, Xatom.CARDINAL)
            if prop and prop.value and prop.value[0] == STANDALONE_APPID:
                continue
            geom = w.get_geometry()
            if geom.width <= 200 or geom.height <= 150:
                continue
            w.change_property(atom_steam_game, Xatom.CARDINAL, 32, [STANDALONE_APPID])
            changed = True
        except Exception:
            continue
    if changed:
        d.flush()

def start_standalone():
    global steam_mode
    if running_game_appids():
        raise RuntimeError('A Steam game is running. Exit it before launching a standalone game.')
    # Close idle headless Gamescope Steam if present, without touching desktop Steam.
    if any(inside for _, inside in steam_processes()):
        shutdown_steam()
    steam_mode = 'standalone'
    show_idle()
    screen.root.change_property(
        d.intern_atom('GAMESCOPECTRL_BASELAYER_APPID'),
        Xatom.CARDINAL,
        32,
        [STANDALONE_APPID, 769],
    )
    d.flush()
    tag_standalone_windows()
    return f'Gamescope standalone mode ready at {screen.width_in_pixels}x{screen.height_in_pixels}, {CURRENT_HZ} Hz.'

def stop_standalone(force_games=False):
    global steam_mode
    if force_games:
        count = terminate_streaming_games()
        if count:
            print(f'Moonlight ended standalone app: terminated {count} game processes.', flush=True)
    if steam_mode == 'standalone':
        steam_mode = None
    show_idle()
    return 'Gamescope standalone session ended.'

def stop_steam(force_games=False):
    global restore_desktop, steam_mode
    if force_games:
        count = terminate_streaming_games()
        print(f'Moonlight ended the app: terminated {count} streaming game processes.', flush=True)
    if any(inside for _, inside in steam_processes()): shutdown_steam()
    show_idle()
    if restore_desktop and not steam_processes(): launch_desktop()
    restore_desktop = False
    steam_mode = None
    return 'Streaming Steam closed; local Steam restored when needed.'

def prepare_respawn():
    global restore_desktop, steam_mode
    if running_games():
        raise RuntimeError('A Steam game is running; skipping Gamescope respawn.')
    saved_restore = bool(
        restore_desktop
        or any(not inside for _, inside in steam_processes())
        or desktop_unit_active()
    )
    if any(inside for _, inside in steam_processes()):
        shutdown_steam()
    restore_desktop = False
    steam_mode = None
    return json.dumps({'restore_desktop': saved_restore})

def show_idle():
    # Steam integration chooses apps by Steam ID, not by X11 window ID.
    # Seed a valid base layer until Steam takes ownership of these properties.
    screen.root.change_property(d.intern_atom('GAMESCOPECTRL_BASELAYER_APPID'), Xatom.CARDINAL, 32, [769])
    screen.root.change_property(d.intern_atom('GAMESCOPECTRL_BASELAYER_WINDOW'), Xatom.CARDINAL, 32, [0])
    window.map(); d.flush()

def stop(*_):
    global stopping
    stopping = True

signal.signal(signal.SIGTERM, stop)
signal.signal(signal.SIGINT, stop)
d = display.Display()
screen = d.screen()
window = screen.root.create_window(0, 0, screen.width_in_pixels, screen.height_in_pixels, 0, screen.root_depth, X.InputOutput, X.CopyFromParent,
                                   background_pixel=0x182028, event_mask=X.ExposureMask)
window.set_wm_name('Sunshine Gamescope')
window.set_wm_class('sunshine-idle', 'SunshineGamescope')
window.change_property(d.intern_atom('STEAM_GAME'), Xatom.CARDINAL, 32, [769])
screen.root.change_attributes(event_mask=X.SubstructureNotifyMask)
gc = window.create_gc(foreground=0xdddddd, background=0x182028)
show_idle()

path = RUNTIME/'control.sock'; path.unlink(missing_ok=True)
server = socket.socket(socket.AF_UNIX); server.bind(str(path)); path.chmod(0o600); server.listen(3)
(RUNTIME/'display.json').write_text(json.dumps({'DISPLAY': os.environ['DISPLAY'], 'WAYLAND_DISPLAY': os.environ.get('WAYLAND_DISPLAY') or os.environ['LIBEI_SOCKET'].removesuffix('-ei')}))
try:
    while not stopping:
        reap_steam_child()
        ready, _, _ = select.select([server, d], [], [], 1)
        if d in ready:
            saw_map = False
            while d.pending_events():
                ev = d.next_event()
                if ev.type == X.Expose:
                    window.draw_text(gc, 40, 80, f'Steam streaming - {screen.width_in_pixels}x{screen.height_in_pixels} / {CURRENT_HZ} Hz')
                    window.draw_text(gc, 40, 115, 'Choose a game in Moonlight to start playing.')
                    d.flush()
                elif ev.type == X.MapNotify:
                    saw_map = True
            if saw_map:
                tag_direct_dialogs()
                tag_standalone_windows()
        elif steam_mode == 'direct':
            tag_direct_dialogs()
        elif steam_mode == 'standalone':
            tag_standalone_windows()
        if server in ready:
            conn, _ = server.accept()
            with conn:
                conn.settimeout(2)
                command = None
                try:
                    request = json.loads(conn.makefile('rb').readline())
                    command = request['command']
                    if command == 'start': message = start_steam()
                    elif command == 'start-app': message = start_steam(validate_appid(request.get('appid')))
                    elif command == 'start-standalone': message = start_standalone()
                    elif command == 'stop-standalone': message = stop_standalone(force_games=True)
                    elif command == 'stop': message = stop_steam()
                    elif command == 'end-stream': message = stop_steam(force_games=True)
                    elif command == 'prepare-respawn': message = prepare_respawn()
                    elif command == 'seed-state':
                        restore_desktop = bool(request.get('restore_desktop'))
                        message = f'Seeded restore_desktop={restore_desktop}'
                    elif command == 'status': message = json.dumps({'steam':steam_processes(), 'game_running':running_games(), 'display':os.environ['DISPLAY'], 'mode':steam_mode, 'game_appids':sorted(running_game_appids()), 'hz':CURRENT_HZ, 'restore_desktop':restore_desktop})
                    else: raise ValueError('Unknown command')
                    result = {'ok':True, 'message':message}
                except Exception as e: result = {'ok':False, 'message':str(e)}
                if result['ok'] is False or command != 'status':
                    print('Steam session control:', result, flush=True)
                conn.sendall(json.dumps(result).encode()+b'\n')
finally:
    server.close(); path.unlink(missing_ok=True)
    d.close()
