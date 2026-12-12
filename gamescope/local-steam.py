#!/usr/bin/python3
"""Move an idle streaming Steam back to the desktop before a local launch."""
import os,subprocess
from pathlib import Path
for p in Path('/proc').iterdir():
    if not p.name.isdigit():continue
    try:
        if p.stat().st_uid!=os.getuid() or (p/'comm').read_text().strip()!='steam':continue
        if b'SUNSHINE_GAMESCOPE=1' not in (p/'environ').read_bytes().split(b'\0'):continue
    except OSError:continue
    result=subprocess.run(['/usr/bin/python3',str(Path(__file__).parent/'control.py'),'stop'],capture_output=True,text=True)
    if result.returncode:
        subprocess.run(['notify-send','Steam','请先退出串流会话中的游戏，再从桌面打开 Steam。'],check=False)
        print(result.stdout or result.stderr)
    raise SystemExit(result.returncode)
