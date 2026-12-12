#!/usr/bin/python3
"""Select the capture/input target through the existing private adapter."""
import json, os, socket, sys
from pathlib import Path

path = Path(os.environ.get('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')) / 'sunshine-gamescope/capture.sock'
with socket.socket(socket.AF_UNIX) as client:
    client.settimeout(15)
    client.connect(str(path))
    client.sendall(json.dumps({'source': sys.argv[1] if len(sys.argv) > 1 else 'status'}).encode() + b'\n')
    reply = json.loads(client.makefile('rb').readline())
print(reply['message'])
raise SystemExit(0 if reply.get('ok') else 1)
