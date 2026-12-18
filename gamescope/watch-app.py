#!/usr/bin/python3
"""Monitor a direct Steam game in Gamescope and exit when the game closes.

Sunshine tracks this process as the app's foreground `cmd` (with `auto-detach`
disabled). When the watched Steam game exits and stays exited for the grace
period, this script exits 0 so Sunshine runs the app's `undo` hooks and cleanly
closes the active Moonlight streaming session.
"""
import argparse
import os
from pathlib import Path
import re
import signal
import sys
import time

try:
    if os.getpriority(os.PRIO_PROCESS, 0) < 0:
        os.setpriority(os.PRIO_PROCESS, 0, 0)
except OSError:
    pass

# Processes that may carry SteamAppId/SUNSHINE_GAMESCOPE=1 outside actual gameplay
# (Steam client, SteamRT helpers, shader pre-cache workers, install scripts).
IGNORED_FALLBACK_COMMS = frozenset({
    'steam',
    'steamwebhelper',
    'reaper',
    'srt-client-cont',
    'srt-client-container',
    'srt-bwrap',
    'pv-adverb',
    'pressure-vessel',
    'fossilize_replay',
    'steam-launch-wr',
    'steam-runtime-l',
    'steam-runtime-s',
    'iscriptevaluato',
    'wineserver',
})


class _StopRequested(BaseException):
    pass


def _handle_signal(signum, _frame):
    raise _StopRequested(signum)


def validate_appid(value):
    if not isinstance(value, str) or not re.fullmatch(r'[1-9][0-9]{0,9}', value) or int(value) > 0xffffffff:
        raise argparse.ArgumentTypeError('Steam App ID must be a positive 32-bit integer.')
    return int(value)


def _is_zombie(pid_dir):
    try:
        stat_text = (pid_dir / 'stat').read_text()
        state = stat_text.rsplit(')', 1)[1].split()[0]
        return state == 'Z'
    except (OSError, IndexError, ValueError):
        return False


def _read_env(pid_dir):
    try:
        raw = (pid_dir / 'environ').read_bytes()
    except OSError:
        return None
    env = {}
    for item in raw.split(b'\0'):
        if b'=' in item:
            k, v = item.split(b'=', 1)
            env[k] = v
    return env


def inspect_state(target_appid, proc_root=Path('/proc'), uid=None, check_fallback=False):
    """Return process snapshot relevant to target_appid and Gamescope Steam."""
    reaper_appids = set()
    install_active = False
    gamescope_steam = False
    fallback_game = False
    target_bytes = str(target_appid).encode()
    self_pid = os.getpid()

    try:
        entries = list(proc_root.iterdir())
    except OSError:
        entries = []

    for pid_dir in entries:
        if not pid_dir.name.isdigit():
            continue
        pid = int(pid_dir.name)
        if pid == self_pid:
            continue
        try:
            if uid is not None and pid_dir.stat().st_uid != uid:
                continue
            if _is_zombie(pid_dir):
                continue
            comm = (pid_dir / 'comm').read_text().strip()
            raw_cmd = (pid_dir / 'cmdline').read_bytes()
        except OSError:
            continue

        argv = [arg for arg in raw_cmd.split(b'\0') if arg]

        if comm == 'reaper' and b'SteamLaunch' in argv:
            if b'Install=1' in argv:
                install_active = True
                continue
            appid = 0
            for arg in argv:
                if arg.startswith(b'AppId=') and arg[6:].isdigit():
                    appid = int(arg[6:])
                    break
            reaper_appids.add(appid)
            continue

        if comm == 'steam':
            if b'-child-update-ui' in argv:
                continue
            env = _read_env(pid_dir)
            if env and env.get(b'SUNSHINE_GAMESCOPE') == b'1':
                gamescope_steam = True
            continue

        if check_fallback and not fallback_game and comm not in IGNORED_FALLBACK_COMMS:
            # Skip install-script evaluator processes under Wine/Proton.
            if b'iscriptevaluator.exe' in raw_cmd.lower():
                continue
            env = _read_env(pid_dir)
            if env and env.get(b'SUNSHINE_GAMESCOPE') == b'1':
                if env.get(b'SteamAppId') == target_bytes or env.get(b'SteamGameId') == target_bytes:
                    fallback_game = True

    return {
        'reaper_appids': reaper_appids,
        'install_active': install_active,
        'gamescope_steam': gamescope_steam,
        'fallback_game': fallback_game,
    }


def monitor_game(target_appid, poll_interval=0.5, exit_grace=3.0, steam_exit_grace=6.0,
                 proc_root=Path('/proc'), uid=None):
    game_started = False
    steam_seen = False
    game_gone_since = None
    steam_gone_since = None

    print(f'[app-monitor] Watching Steam AppID {target_appid} (exit_grace={exit_grace:.1f}s)', flush=True)
    while True:
        now = time.monotonic()
        state = inspect_state(
            target_appid,
            proc_root=proc_root,
            uid=uid,
            check_fallback=game_started,
        )
        reapers = state['reaper_appids']
        has_target_reaper = target_appid in reapers
        has_any_reaper = any(aid > 0 for aid in reapers)

        if state['gamescope_steam']:
            steam_seen = True
            steam_gone_since = None

        if not game_started:
            if has_target_reaper or has_any_reaper:
                game_started = True
                game_gone_since = None
                steam_gone_since = None
                print(
                    f'[app-monitor] Detected Steam game running (target={target_appid}, active={sorted(reapers)})',
                    flush=True,
                )
            elif steam_seen and not state['gamescope_steam'] and not state['install_active']:
                if steam_gone_since is None:
                    steam_gone_since = now
                elif now - steam_gone_since >= steam_exit_grace:
                    print(
                        f'[app-monitor] Gamescope Steam exited before AppID {target_appid} started; ending session.',
                        flush=True,
                    )
                    return 0
            else:
                steam_gone_since = None
        else:
            still_running = has_target_reaper or has_any_reaper or state['fallback_game'] or state['install_active']
            if still_running:
                game_gone_since = None
            else:
                if game_gone_since is None:
                    game_gone_since = now
                elif now - game_gone_since >= exit_grace:
                    print(
                        f'[app-monitor] Steam AppID {target_appid} exited; ending Sunshine session.',
                        flush=True,
                    )
                    return 0

        time.sleep(poll_interval)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('appid', type=validate_appid, help='Steam App ID to watch')
    parser.add_argument('--poll-interval', type=float, default=0.5)
    parser.add_argument('--exit-grace', type=float, default=3.0)
    parser.add_argument('--steam-exit-grace', type=float, default=6.0)
    parser.add_argument('--proc-root', type=Path, default=Path('/proc'))
    parser.add_argument('--ignore-uid', action='store_true', help='Skip UID filter (for tests)')
    args = parser.parse_args()

    signal.signal(signal.SIGTERM, _handle_signal)
    signal.signal(signal.SIGINT, _handle_signal)

    uid = None if args.ignore_uid else os.getuid()
    try:
        return monitor_game(
            args.appid,
            poll_interval=max(0.05, args.poll_interval),
            exit_grace=max(0.0, args.exit_grace),
            steam_exit_grace=max(0.0, args.steam_exit_grace),
            proc_root=args.proc_root,
            uid=uid,
        )
    except _StopRequested:
        print(f'[app-monitor] Received stop signal for AppID {args.appid}; exiting.', flush=True)
        return 0


if __name__ == '__main__':
    raise SystemExit(main())
