#!/usr/bin/python3
"""Send a command to the Gamescope Steam session, over a user-only socket."""
import argparse, json, os, socket
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('command', nargs='?', default='status', choices=('status', 'start', 'start-app', 'stop', 'end-stream'))
parser.add_argument('appid', nargs='?')
args = parser.parse_args()
if (args.command == 'start-app') != (args.appid is not None):
    parser.error('start-app requires a Steam App ID; other commands take no App ID')
request = {'command': args.command}
if args.appid is not None:
    if not args.appid.isascii() or not args.appid.isdecimal() or not 0 < int(args.appid) <= 0xffffffff:
        parser.error('Steam App ID must be a positive 32-bit integer')
    request['appid'] = str(int(args.appid))

path = Path(os.environ.get('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')) / 'sunshine-gamescope/control.sock'
with socket.socket(socket.AF_UNIX) as client:
    # Covers bounded DPMS preparation/restoration as well as Steam shutdown/start.
    client.settimeout(85)
    client.connect(str(path))
    client.sendall(json.dumps(request).encode() + b'\n')
    response = json.loads(client.makefile('rb').readline())
print(response['message'])
raise SystemExit(0 if response.get('ok') else 1)
