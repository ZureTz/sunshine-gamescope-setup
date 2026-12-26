#!/usr/bin/python3
"""Send a command to the Gamescope Steam session, over a user-only socket."""
import argparse, json, os, socket
from pathlib import Path
from stream_fps import normalize_fps, normalize_fps_limit

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('command', nargs='?', default='status', choices=('status', 'start', 'start-app', 'start-standalone', 'stop-standalone', 'stop', 'end-stream', 'set-fps'))
parser.add_argument('target', nargs='?')
parser.add_argument('--fps', default=None)
args = parser.parse_args()

runtime = Path(os.environ.get('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')) / 'sunshine-gamescope'


def rpc(sock_path, payload, timeout):
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(timeout)
        client.connect(str(sock_path))
        client.sendall(json.dumps(payload).encode() + b'\n')
        return json.loads(client.makefile('rb').readline())


if args.command == 'set-fps':
    raw_fps = args.fps if args.fps is not None else args.target
    fps = normalize_fps(raw_fps)
    fps_limit = normalize_fps_limit(raw_fps)
    if fps is None:
        parser.error('set-fps requires an integer FPS between 24 and 240')
    response = rpc(runtime / 'supervisor.sock', {'command': 'ensure-fps', 'fps': fps, 'fps_limit': fps_limit}, 75)
    print(response['message'])
    raise SystemExit(0 if response.get('ok') else 1)

request = {'command': args.command}
if args.command == 'start-app':
    if args.target is None:
        parser.error('start-app requires a Steam App ID; other commands take no App ID')
    if not args.target.isascii() or not args.target.isdecimal() or not 0 < int(args.target) <= 0xffffffff:
        parser.error('Steam App ID must be a positive 32-bit integer')
    request['appid'] = str(int(args.target))
elif args.target is not None:
    parser.error(f'{args.command} takes no positional argument')

if args.command in ('start', 'start-app', 'start-standalone'):
    raw_fps = args.fps if args.fps is not None else os.environ.get('SUNSHINE_CLIENT_FPS')
    requested_fps = normalize_fps(raw_fps)
    requested_limit = normalize_fps_limit(raw_fps)
    sup_path = runtime / 'supervisor.sock'
    if requested_fps is not None and sup_path.exists():
        sup_reply = rpc(sup_path, {'command': 'ensure-fps', 'fps': requested_fps, 'fps_limit': requested_limit}, 75)
        if not sup_reply.get('ok'):
            print(sup_reply.get('message', 'Failed to set streaming FPS.'))
            raise SystemExit(1)

# Covers bounded DPMS preparation/restoration as well as Steam shutdown/start.
response = rpc(runtime / 'control.sock', request, 85)
print(response['message'])
raise SystemExit(0 if response.get('ok') else 1)
