#!/usr/bin/python3
"""Build direct Moonlight entries from installed Steam games and watch for library changes."""
import argparse
import collections
import errno
import fcntl
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
import vdf
from PIL import Image

ROOT = Path(__file__).resolve().parent
STEAM = Path.home() / '.local/share/Steam'
APPS = Path.home() / '.config/sunshine/apps.json'
MIRROR_APPS = Path.home() / '.config/vibeshine/apps.json'
STANDALONE_GAMES_FILE = ROOT / 'standalone-games.json'
LOCK_FILE = ROOT / '.sync-games.lock'
BUSY_EXIT_CODE = 75
# Installed utilities are not games. Runtimes and soundtrack packages are
# excluded by name below; their manifests otherwise resemble game installs.
UTILITIES = {'431960', '993090'}  # Wallpaper Engine, Lossless Scaling
DESKTOP_NAME = '98 Desktop (KDE)'
BIG_PICTURE_NAME = '99 Steam Big Picture'
UTILITY_NAMES = {
    'Desktop (KDE)', 'Steam Big Picture',
    '00 Desktop (KDE)', '01 Steam Big Picture',
    DESKTOP_NAME, BIG_PICTURE_NAME,
}


def _library_steamapps_dirs(steam_root=STEAM):
    libraries = vdf.loads((steam_root / 'steamapps/libraryfolders.vdf').read_text())['libraryfolders']
    dirs = []
    seen = set()
    for library in libraries.values():
        if not isinstance(library, dict) or 'path' not in library:
            continue
        steamapps = Path(library['path']) / 'steamapps'
        key = str(steamapps)
        if key not in seen:
            seen.add(key)
            dirs.append(steamapps)
    return sorted(dirs, key=str)


def _localconfig_paths(steam_root=STEAM):
    userdata = steam_root / 'userdata'
    if not userdata.is_dir():
        return []
    paths = []
    for entry in sorted(userdata.iterdir(), key=lambda p: p.name):
        cfg = entry / 'config/localconfig.vdf'
        if cfg.is_file():
            paths.append(cfg)
    return paths


def _localconfig_last_played(steam_root=STEAM):
    latest = {}
    for cfg in _localconfig_paths(steam_root):
        try:
            data = vdf.loads(cfg.read_text(errors='replace'))
        except Exception:
            continue
        apps = (
            data.get('UserLocalConfigStore', {})
            .get('Software', {})
            .get('Valve', {})
            .get('Steam', {})
            .get('apps', {})
        )
        if not isinstance(apps, dict):
            continue
        for appid, info in apps.items():
            if not isinstance(info, dict):
                continue
            try:
                lp = max(0, int(info.get('LastPlayed', '0') or 0))
            except (TypeError, ValueError):
                continue
            if lp > latest.get(appid, 0):
                latest[appid] = lp
    return latest


def _prism_last_played(cfg_path):
    try:
        for line in Path(cfg_path).read_text(errors='replace').splitlines():
            if line.startswith('lastLaunchTime='):
                raw = int(line.split('=', 1)[1].strip() or 0)
                return max(0, raw // 1000 if raw > 10_000_000_000 else raw)
    except (OSError, ValueError):
        pass
    return 0


def standalone_games(config_file=STANDALONE_GAMES_FILE):
    path = Path(config_file)
    if not path.is_file():
        return {}
    try:
        items = json.loads(path.read_text())
    except (OSError, ValueError):
        return {}
    if not isinstance(items, list):
        return {}
    games = {}
    for item in items:
        if not isinstance(item, dict):
            continue
        gid = str(item.get('id', '')).strip()
        name = str(item.get('name', '')).strip()
        cmd = item.get('cmd')
        if isinstance(cmd, str):
            cmd = [cmd]
        if not gid or not name or not isinstance(cmd, list) or not cmd or not all(isinstance(x, str) and x for x in cmd):
            continue
        if not Path(cmd[0]).is_file():
            continue
        cfg = item.get('prism_instance_cfg')
        if cfg and not Path(cfg).is_file():
            continue
        last_played = _prism_last_played(cfg) if cfg else 0
        image_path = str(item.get('image_path', '')).strip()
        if not image_path or not Path(image_path).is_file():
            image_path = 'desktop.png'
        games[f'standalone:{gid}'] = {
            'kind': 'standalone',
            'id': gid,
            'name': name,
            'cmd': cmd,
            'last_played': last_played,
            'image_path': image_path,
        }
    return games


def library_stat_signature(steam_root=STEAM, cache=None, standalone_file=STANDALONE_GAMES_FILE):
    """Cheap stat-only snapshot of libraryfolders.vdf, appmanifest_*.acf, and localconfig.vdf."""
    vdf_path = steam_root / 'steamapps/libraryfolders.vdf'
    vdf_st = vdf_path.stat()
    vdf_sig = (vdf_st.st_mtime_ns, vdf_st.st_size)
    if cache is not None and cache.get('vdf_sig') == vdf_sig and 'dirs' in cache:
        dirs = cache['dirs']
    else:
        dirs = _library_steamapps_dirs(steam_root)
        if cache is not None:
            cache['vdf_sig'] = vdf_sig
            cache['dirs'] = dirs
    entries = []
    for steamapps in dirs:
        try:
            dir_st = steamapps.stat()
        except OSError:
            entries.append((str(steamapps), False, 0, ()))
            continue
        manifests = []
        try:
            with os.scandir(steamapps) as it:
                for entry in it:
                    name = entry.name
                    if not (name.startswith('appmanifest_') and name.endswith('.acf')):
                        continue
                    try:
                        st = entry.stat(follow_symlinks=True)
                    except OSError:
                        continue
                    manifests.append((name, st.st_mtime_ns, st.st_size))
        except OSError:
            entries.append((str(steamapps), False, 0, ()))
            continue
        manifests.sort()
        entries.append((str(steamapps), True, dir_st.st_mtime_ns, tuple(manifests)))
    localconfigs = []
    for cfg in _localconfig_paths(steam_root):
        try:
            st = cfg.stat()
        except OSError:
            continue
        localconfigs.append((str(cfg), st.st_mtime_ns, st.st_size))
    standalone_stats = []
    sf = Path(standalone_file)
    try:
        st = sf.stat()
        standalone_stats.append((str(sf), st.st_mtime_ns, st.st_size))
        items = json.loads(sf.read_text())
        if isinstance(items, list):
            for item in items:
                cfg = item.get('prism_instance_cfg') if isinstance(item, dict) else None
                if cfg:
                    try:
                        cst = Path(cfg).stat()
                        standalone_stats.append((str(cfg), cst.st_mtime_ns, cst.st_size))
                    except OSError:
                        standalone_stats.append((str(cfg), -1, -1))
    except (OSError, ValueError):
        pass
    return (vdf_sig, tuple(entries), tuple(localconfigs), tuple(standalone_stats))


def installed_games(steam_root=STEAM):
    lc_last_played = _localconfig_last_played(steam_root)
    games = {}
    for steamapps in _library_steamapps_dirs(steam_root):
        if not steamapps.is_dir():
            continue
        for manifest in steamapps.glob('appmanifest_*.acf'):
            app = vdf.loads(manifest.read_text())['AppState']
            appid, name = app['appid'], app['name']
            if not re.fullmatch(r'[1-9][0-9]{0,9}', appid) or int(appid) > 0xffffffff:
                continue
            if appid in UTILITIES or re.search(r'^(Proton|Steam Linux Runtime|Steamworks Common Redistributables)|Soundtrack', name, re.I):
                continue
            if not int(app.get('StateFlags', '0')) & 4:
                continue
            if not (steamapps / 'common' / app['installdir']).is_dir():
                continue
            acf_lp = max(0, int(app.get('LastPlayed', '0') or 0))
            games[appid] = {'name': name, 'last_played': max(acf_lp, lc_last_played.get(appid, 0))}
    return games


def installed_games_signature(steam_root=STEAM, standalone_file=STANDALONE_GAMES_FILE):
    games = installed_games(steam_root=steam_root)
    extra = standalone_games(config_file=standalone_file)
    all_items = [(appid, game['name'], game['last_played']) for appid, game in games.items()]
    all_items.extend((key, game['name'], game['last_played'], tuple(game['cmd'])) for key, game in extra.items())
    return tuple(sorted(all_items))


class OnDemandLibrarySync:
    """On-demand Steam library check triggered when Moonlight requests /applist."""

    def __init__(self, sync_cmd, steam_root=STEAM, sync_timeout=20.0, initial_synced=False):
        self.sync_cmd = list(sync_cmd)
        self.steam_root = Path(steam_root)
        self.sync_timeout = float(sync_timeout)
        self._stat_cache = {}
        self._last_stat_sig = None
        self._last_synced_semantic = None
        if initial_synced:
            try:
                self._last_stat_sig = library_stat_signature(self.steam_root, cache=self._stat_cache)
                self._last_synced_semantic = installed_games_signature(self.steam_root)
            except Exception:
                self._last_stat_sig = None
                self._last_synced_semantic = None

    def sync_if_changed(self):
        try:
            stat_sig = library_stat_signature(self.steam_root, cache=self._stat_cache)
        except Exception as error:
            return {'ok': True, 'synced': False, 'reason': f'stat-failed:{type(error).__name__}'}

        if self._last_synced_semantic is not None and stat_sig == self._last_stat_sig:
            return {'ok': True, 'synced': False, 'reason': 'unchanged'}

        try:
            semantic = installed_games_signature(self.steam_root)
        except Exception as error:
            return {'ok': True, 'synced': False, 'reason': f'parse-failed:{type(error).__name__}'}

        if self._last_synced_semantic is not None and semantic == self._last_synced_semantic:
            self._last_stat_sig = stat_sig
            return {'ok': True, 'synced': False, 'reason': 'no-installed-change'}

        try:
            res = subprocess.run(self.sync_cmd, timeout=self.sync_timeout)
        except (OSError, subprocess.SubprocessError) as error:
            print(f'[library-sync] sync-games failed: {type(error).__name__}', flush=True)
            return {'ok': False, 'synced': False, 'reason': type(error).__name__}

        if res.returncode == 0:
            self._last_stat_sig = stat_sig
            self._last_synced_semantic = semantic
            return {'ok': True, 'synced': True, 'reason': 'updated'}
        if res.returncode == BUSY_EXIT_CODE:
            return {'ok': True, 'synced': False, 'reason': 'session-busy'}
        print(f'[library-sync] sync-games exited with code {res.returncode}', flush=True)
        return {'ok': False, 'synced': False, 'reason': f'exit-{res.returncode}'}


def session_busy():
    # The default local GameStream HTTP port. Never send this check via a proxy.
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open('http://127.0.0.1:47989/serverinfo', timeout=3) as response:
            current = ET.fromstring(response.read()).findtext('currentgame')
        if current is None:
            raise RuntimeError('Sunshine did not report its current app; leaving names unchanged.')
        return int(current) > 0
    except urllib.error.URLError as error:
        # run.py also invokes us before Sunshine starts listening.
        if isinstance(error.reason, OSError) and error.reason.errno == errno.ECONNREFUSED:
            return False
        raise


def refresh_on_exit(app):
    # Prep commands unwind in reverse order. Run this last, after Steam exits
    # and persists LastPlayed. A simple disconnect does not run undo commands.
    hook = {'do': '/usr/bin/true',
            'undo': f'/usr/bin/python3 {ROOT}/sync-games.py --after-session'}
    app['prep-cmd'] = [hook] + [cmd for cmd in app.get('prep-cmd', []) if cmd != hook]
    return app


def cover(appid):
    cache = STEAM / 'appcache/librarycache'
    candidates = []
    for pattern in ('library_600x900*', 'library_capsule*'):
        candidates.extend(p for p in (cache / appid).rglob(pattern) if p.is_file())
    candidates.extend(p for p in cache.glob(f'{appid}_library_600x900*') if p.is_file())
    candidates = sorted(set(candidates), key=lambda p: ('schinese' not in p.stem, '600x900' not in p.stem, str(p)))
    if not candidates:
        return 'steam.png'
    dest = ROOT / 'game-covers' / f'{appid}.png'
    dest.parent.mkdir(mode=0o700, exist_ok=True)
    signature = dest.with_suffix('.source-sha256')
    for source in candidates:
        try:
            data = source.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            if dest.exists() and signature.exists() and signature.read_text() == digest:
                with dest.open('rb') as existing:
                    if existing.read(8) == b'\x89PNG\r\n\x1a\n':
                        return str(dest)
            # Sunshine validates both the extension and the actual PNG signature.
            # Steam caches JPEG/WebP covers in several different directory layouts.
            with Image.open(io.BytesIO(data)) as image:
                output = io.BytesIO()
                image.convert('RGB').save(output, format='PNG')
            fd, temp = tempfile.mkstemp(prefix=f'.{appid}-', dir=dest.parent)
            try:
                with os.fdopen(fd, 'wb') as out:
                    out.write(output.getvalue())
                os.replace(temp, dest)
            finally:
                if os.path.exists(temp):
                    os.unlink(temp)
            signature.write_text(digest)
            return str(dest)
        except OSError as error:
            print(f'Could not use cover for {appid}: {type(error).__name__}', flush=True)
    return 'steam.png'


def managed(app):
    if app.get('name') in UTILITY_NAMES:
        return True
    steam_pattern = re.escape(f'/usr/bin/python3 {ROOT}/control.py start-app ') + r'[0-9]+'
    standalone_cmd = f'/usr/bin/python3 {ROOT}/control.py start-standalone'
    return any(
        re.fullmatch(steam_pattern, command.get('do', '')) or command.get('do', '') == standalone_cmd
        for command in app.get('prep-cmd', [])
    )


def utility_entries(apps):
    # Moonlight Qt / Xbox sort client-side by name, irrespective of JSON list order.
    # High numeric prefixes keep Desktop and Steam Big Picture at the end of the list.
    desktop = next((dict(app) for app in apps if app.get('name') in ('Desktop (KDE)', '00 Desktop (KDE)', DESKTOP_NAME)), {
        'prep-cmd': [{'do': f'/usr/bin/python3 {ROOT}/capture-select.py desktop',
                      'undo': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope'}],
        'image-path': 'desktop.png',
    })
    desktop['name'] = DESKTOP_NAME
    steam = next((dict(app) for app in apps if app.get('name') in ('Steam Big Picture', '01 Steam Big Picture', BIG_PICTURE_NAME)), {
        'prep-cmd': [
            {'do': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope', 'undo': ''},
            {'do': f'/usr/bin/python3 {ROOT}/control.py start',
             'undo': f'/usr/bin/python3 {ROOT}/control.py end-stream'},
        ],
        'image-path': 'steam.png',
    })
    steam['name'] = BIG_PICTURE_NAME
    steam['prep-cmd'] = [dict(cmd, undo=f'/usr/bin/python3 {ROOT}/control.py end-stream')
                         if cmd.get('do') == f'/usr/bin/python3 {ROOT}/control.py start' else cmd
                         for cmd in steam['prep-cmd']]
    return [desktop, steam]


def main(after_session=False, fail_if_busy=False, assume_idle=False):
    # Serialize concurrent runs (e.g. background library watcher vs --after-session).
    lock_fd = os.open(LOCK_FILE, os.O_CREAT | os.O_RDWR, 0o600)
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        return _sync_locked(after_session=after_session, fail_if_busy=fail_if_busy, assume_idle=assume_idle)
    finally:
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
        finally:
            os.close(lock_fd)


def _sync_locked(after_session=False, fail_if_busy=False, assume_idle=False):
    # Names are part of Sunshine's app IDs. Never change them during a live or
    # resumable session. The undo hook runs inside terminate(), after placebo
    # becomes false; an HTTP query from that hook (or from inside /applist)
    # would deadlock the server.
    skip_busy_check = after_session or assume_idle
    if not skip_busy_check and session_busy():
        if not fail_if_busy:
            print('Recent sorting deferred until the current Moonlight app ends.', flush=True)
        return BUSY_EXIT_CODE if fail_if_busy else 0
    games = installed_games()
    extra = standalone_games()
    all_games = {key: dict(val, kind='steam', sort_id=int(key)) for key, val in games.items()}
    for key, val in extra.items():
        all_games[key] = dict(val, sort_id=0)
    original = APPS.read_bytes()
    config = json.loads(original)
    names = collections.Counter(game['name'] for game in all_games.values())
    entries = []
    ordered = sorted(all_games.items(), key=lambda item: (-item[1]['last_played'], item[1]['name'].casefold(), item[1]['sort_id'], item[0]))
    # All games sort under 01, ahead of utilities 98 and 99, even with 100+ games.
    width = max(2, len(str(len(all_games))))
    for rank, (key, game) in enumerate(ordered, 1):
        name = game['name']
        if game['kind'] == 'standalone':
            title = name if names[name] == 1 else f"{name} ({game['id']})"
            entries.append(refresh_on_exit({
                'name': f'01.{rank:0{width}d} {title}',
                'cmd': f'/usr/bin/python3 {ROOT}/launch-standalone.py ' + shlex.join(game['cmd']),
                'auto-detach': False,
                'wait-all': False,
                'exit-timeout': 0,
                'prep-cmd': [
                    {'do': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope', 'undo': ''},
                    {'do': f'/usr/bin/python3 {ROOT}/control.py start-standalone',
                     'undo': f'/usr/bin/python3 {ROOT}/control.py stop-standalone'},
                ],
                'image-path': game['image_path'],
            }))
        else:
            appid = key
            title = name if names[name] == 1 else f'{name} ({appid})'
            entries.append(refresh_on_exit({
                'name': f'01.{rank:0{width}d} {title}',
                'cmd': f'/usr/bin/python3 {ROOT}/watch-app.py {appid}',
                'auto-detach': False,
                'wait-all': False,
                'exit-timeout': 0,
                'prep-cmd': [
                    {'do': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope', 'undo': ''},
                    {'do': f'/usr/bin/python3 {ROOT}/control.py start-app {appid}',
                     'undo': f'/usr/bin/python3 {ROOT}/control.py end-stream'},
                ],
                'image-path': cover(appid),
            }))
    utilities = [refresh_on_exit(app) for app in utility_entries(config['apps'])]
    config['apps'] = entries + [app for app in config['apps'] if not managed(app)] + utilities
    if config != json.loads(original):
        fd, temp = tempfile.mkstemp(prefix='.direct-games-', dir=APPS.parent)
        try:
            with os.fdopen(fd, 'w') as out:
                json.dump(config, out, ensure_ascii=False, indent=2)
                out.write('\n')
                out.flush()
                os.fsync(out.fileno())
            os.chmod(temp, APPS.stat().st_mode & 0o777)
            if APPS.read_bytes() != original:
                raise RuntimeError('Sunshine apps changed during synchronization; retry without overwriting them.')
            if not skip_busy_check and session_busy():
                if not fail_if_busy:
                    print('Recent sorting deferred: a Moonlight app started during synchronization.', flush=True)
                return BUSY_EXIT_CODE if fail_if_busy else 0
            os.replace(temp, APPS)
        finally:
            if os.path.exists(temp):
                os.unlink(temp)
    if MIRROR_APPS.parent.is_dir():
        desired = APPS.read_bytes()
        try:
            current_mirror = MIRROR_APPS.read_bytes()
        except OSError:
            current_mirror = None
        if current_mirror != desired:
            fd, temp = tempfile.mkstemp(prefix='.direct-games-', dir=MIRROR_APPS.parent)
            try:
                with os.fdopen(fd, 'wb') as out:
                    out.write(desired)
                    out.flush()
                    os.fsync(out.fileno())
                os.chmod(temp, APPS.stat().st_mode & 0o777)
                os.replace(temp, MIRROR_APPS)
            finally:
                if os.path.exists(temp):
                    os.unlink(temp)
    print(f'Moonlight direct game entries sorted by last played: {len(entries)}', flush=True)
    return 0


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--after-session', action='store_true',
                        help='Internal Sunshine undo hook; the app is being terminated.')
    parser.add_argument('--fail-if-busy', action='store_true',
                        help='Exit with code 75 when deferred by an active Moonlight session.')
    parser.add_argument('--assume-idle', action='store_true',
                        help='Skip HTTP /serverinfo busy check when caller already verified idle state.')
    args = parser.parse_args()
    if args.after_session and not os.environ.get('SUNSHINE_APP_ID'):
        parser.error('--after-session is reserved for Sunshine undo commands')
    raise SystemExit(main(after_session=args.after_session, fail_if_busy=args.fail_if_busy, assume_idle=args.assume_idle))
