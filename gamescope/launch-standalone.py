#!/usr/bin/python3
"""Run a non-Steam game inside headless Gamescope as Sunshine's foreground cmd."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys

try:
    if os.getpriority(os.PRIO_PROCESS, 0) < 0:
        os.setpriority(os.PRIO_PROCESS, 0, 0)
except OSError:
    pass


def build_gamescope_env(runtime_dir):
    display_info = json.loads((runtime_dir / 'display.json').read_text())
    desktop_env_path = runtime_dir / 'desktop-env.json'
    if desktop_env_path.is_file():
        env = json.loads(desktop_env_path.read_text())
    else:
        env = os.environ.copy()

    for key in (
        'DBUS_SESSION_BUS_ADDRESS',
        'DBUS_SESSION_BUS_PID',
        'DBUS_SESSION_BUS_WINDOWID',
        'WAYLAND_DISPLAY',
        'GAMESCOPE_WAYLAND_DISPLAY',
        'GAMESCOPE_LIMITER_FILE',
        'XAUTHORITY',
        'LD_PRELOAD',
        'VK_DRIVER_FILES',
        '__EGL_VENDOR_LIBRARY_FILENAMES',
        'MANGOHUD',
        'MANGOHUD_CONFIG',
        'MANGOHUD_CONFIGFILE',
        'ENABLE_GAMESCOPE_WSI',
        'GAMESCOPE_INPUT_REDIRECT',
        'GAMESCOPE_INPUT_GEOMETRY',
        'SUNSHINE_PIPEWIRE_FORCE_SHM',
        'XMODIFIERS',
        'GTK_IM_MODULE',
        'QT_IM_MODULE',
        'SDL_IM_MODULE',
    ):
        env.pop(key, None)

    env['DISPLAY'] = display_info['DISPLAY']
    env['SUNSHINE_GAMESCOPE'] = '1'
    env['SUNSHINE_GAMESCOPE_STANDALONE'] = '1'
    env['SDL_VIDEODRIVER'] = 'x11'
    env['QT_QPA_PLATFORM'] = 'xcb'
    env['DISABLE_GAMESCOPE_WSI'] = '1'
    env['GAME_PERFORMANCE_SCREENSAVER_ON'] = '1'
    return env


def terminate_group(proc, grace=10.0):
    if proc is None or proc.poll() is not None:
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except ProcessLookupError:
        return
    try:
        proc.wait(timeout=grace)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait()


class _StopRequested(BaseException):
    pass


def main():
    if len(sys.argv) < 2:
        print('Usage: launch-standalone.py <command> [args...]', file=sys.stderr)
        return 2

    runtime_dir = Path(os.environ.get('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')) / 'sunshine-gamescope'
    env = build_gamescope_env(runtime_dir)

    cmd = sys.argv[1:]
    if Path('/usr/bin/game-performance').is_file():
        cmd = ['/usr/bin/game-performance', *cmd]
    if Path('/usr/bin/dbus-run-session').is_file():
        cmd = ['/usr/bin/dbus-run-session', '--', *cmd]

    def handle_stop(signum, _frame):
        raise _StopRequested(signum)

    signal.signal(signal.SIGTERM, handle_stop)
    signal.signal(signal.SIGINT, handle_stop)

    proc = subprocess.Popen(cmd, env=env, start_new_session=True)
    try:
        return proc.wait()
    except (_StopRequested, KeyboardInterrupt):
        terminate_group(proc, grace=8.0)
        return 0


if __name__ == '__main__':
    raise SystemExit(main())
