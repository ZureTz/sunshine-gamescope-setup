#!/usr/bin/python3
"""Build direct Moonlight entries from installed Steam games; no resident watcher."""
import argparse
import collections
import errno
import hashlib
import io
import json
import os
from pathlib import Path
import re
import tempfile
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
import vdf
from PIL import Image

ROOT = Path(__file__).resolve().parent
STEAM = Path.home() / '.local/share/Steam'
APPS = Path.home() / '.config/sunshine/apps.json'
# Installed utilities are not games. Runtimes and soundtrack packages are
# excluded by name below; their manifests otherwise resemble game installs.
UTILITIES = {'431960', '993090'}  # Wallpaper Engine, Lossless Scaling
DESKTOP_NAME = '00 Desktop (KDE)'
BIG_PICTURE_NAME = '01 Steam Big Picture'
UTILITY_NAMES = {'Desktop (KDE)', 'Steam Big Picture', DESKTOP_NAME, BIG_PICTURE_NAME}


def installed_games():
    libraries = vdf.loads((STEAM / 'steamapps/libraryfolders.vdf').read_text())['libraryfolders']
    games = {}
    for library in libraries.values():
        if not isinstance(library, dict) or 'path' not in library:
            continue
        steamapps = Path(library['path']) / 'steamapps'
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
            games[appid] = {'name': name, 'last_played': max(0, int(app.get('LastPlayed', '0')))}
    return games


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
    pattern = re.escape(f'/usr/bin/python3 {ROOT}/control.py start-app ') + r'[0-9]+'
    return any(re.fullmatch(pattern, command.get('do', '')) for command in app.get('prep-cmd', []))


def utility_entries(apps):
    # Moonlight Qt sorts client-side by name, irrespective of JSON list order.
    # Stable prefixes keep these two utility entries above the game library.
    desktop = next((dict(app) for app in apps if app.get('name') in ('Desktop (KDE)', DESKTOP_NAME)), {
        'prep-cmd': [{'do': f'/usr/bin/python3 {ROOT}/capture-select.py desktop',
                      'undo': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope'}],
        'image-path': 'desktop.png',
    })
    desktop['name'] = DESKTOP_NAME
    steam = next((dict(app) for app in apps if app.get('name') in ('Steam Big Picture', BIG_PICTURE_NAME)), {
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


def main(after_session=False):
    # Names are part of Sunshine's app IDs. Never change them during a live or
    # resumable session. The undo hook runs inside terminate(), after placebo
    # becomes false; an HTTP query from that hook would deadlock the server.
    if not after_session and session_busy():
        print('Recent sorting deferred until the current Moonlight app ends.', flush=True)
        return
    games = installed_games()
    original = APPS.read_bytes()
    config = json.loads(original)
    names = collections.Counter(game['name'] for game in games.values())
    entries = []
    ordered = sorted(games.items(), key=lambda item: (-item[1]['last_played'], item[1]['name'].casefold(), int(item[0])))
    # All games sort under 02, below utilities 00 and 01, even with 100+ games.
    width = max(2, len(str(len(games))))
    for rank, (appid, game) in enumerate(ordered, 1):
        name = game['name']
        title = name if names[name] == 1 else f'{name} ({appid})'
        entries.append(refresh_on_exit({
            'name': f'02.{rank:0{width}d} {title}',
            'prep-cmd': [
                {'do': f'/usr/bin/python3 {ROOT}/capture-select.py gamescope', 'undo': ''},
                {'do': f'/usr/bin/python3 {ROOT}/control.py start-app {appid}',
                 'undo': f'/usr/bin/python3 {ROOT}/control.py end-stream'},
            ],
            'image-path': cover(appid),
        }))
    utilities = [refresh_on_exit(app) for app in utility_entries(config['apps'])]
    config['apps'] = utilities + entries + [app for app in config['apps'] if not managed(app)]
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
            if not after_session and session_busy():
                print('Recent sorting deferred: a Moonlight app started during synchronization.', flush=True)
                return
            os.replace(temp, APPS)
        finally:
            if os.path.exists(temp):
                os.unlink(temp)
    print(f'Moonlight direct game entries sorted by last played: {len(entries)}', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--after-session', action='store_true',
                        help='Internal Sunshine undo hook; the app is being terminated.')
    args = parser.parse_args()
    if args.after_session and not os.environ.get('SUNSHINE_APP_ID'):
        parser.error('--after-session is reserved for Sunshine undo commands')
    main(after_session=args.after_session)
