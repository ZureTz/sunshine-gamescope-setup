#!/usr/bin/python3
"""Shared helpers for normalizing Sunshine client FPS and managing streaming MangoHud config."""
import os
from pathlib import Path
import re
import tempfile

DEFAULT_FPS = 90
MIN_FPS = 24
MAX_FPS = 240
ROOT = Path(__file__).resolve().parent
STREAM_MANGOHUD_CONF = ROOT / 'mangohud-stream.conf'
BLACKLIST = 'zenity,protonplus,lsfg-vk-ui,bazzar,gnome-calculator,pamac-manager,lact,ghb,bitwig-studio,ptyxis,yumex,steam,steamwebhelper'

_NTSC_MAP = {29: 30, 59: 60, 119: 120, 143: 144}
_PACING_RE = re.compile(r'Sunshine (?:frame )?pacing(?:: enabled| required:) \(?([0-9]+(?:\.[0-9]+)?)ms\)?')


def normalize_fps(value, default=None):
    """Parse and clamp/normalize a requested FPS value to an integer in [24, 240]."""
    if value is None or value == '' or isinstance(value, bool):
        return default
    try:
        fps = int(round(float(value)))
    except (TypeError, ValueError):
        return default
    fps = _NTSC_MAP.get(fps, fps)
    if MIN_FPS <= fps <= MAX_FPS:
        return fps
    return default


def fps_from_pacing_line(line):
    """Extract normalized target FPS from a Sunshine PipeWire frame pacing log line."""
    match = _PACING_RE.search(line)
    if not match:
        return None
    try:
        ms = float(match.group(1))
    except ValueError:
        return None
    if ms <= 0:
        return None
    return normalize_fps(1000.0 / ms)


def write_stream_mangohud_conf(fps):
    """Atomically write the streaming-only MangoHud config if content changed."""
    fps = normalize_fps(fps)
    if fps is None:
        raise ValueError('Invalid FPS value; must be between 24 and 240.')
    content = (
        'no_display\n'
        f'fps_limit={fps}\n'
        'fps_limit_method=late\n'
        f'blacklist={BLACKLIST}\n'
    )
    if STREAM_MANGOHUD_CONF.exists():
        try:
            if STREAM_MANGOHUD_CONF.read_text() == content:
                return False
        except OSError:
            pass
    fd, temp = tempfile.mkstemp(prefix='.mangohud-stream-', dir=ROOT)
    try:
        with os.fdopen(fd, 'w') as out:
            out.write(content)
            out.flush()
            os.fsync(out.fileno())
        os.chmod(temp, 0o600)
        os.replace(temp, STREAM_MANGOHUD_CONF)
    finally:
        if os.path.exists(temp):
            os.unlink(temp)
    return True
