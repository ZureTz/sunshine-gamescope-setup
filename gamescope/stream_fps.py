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
_NTSC_EXACT_MAP = {
    29: 30000.0 / 1001.0,
    59: 60000.0 / 1001.0,
    119: 120000.0 / 1001.0,
    143: 144000.0 / 1001.0,
}
_PACING_RE = re.compile(r'Sunshine (?:frame )?pacing(?:: enabled| required:) \(?([0-9]+(?:\.[0-9]+)?)ms\)?')
_PW_RAT_FPS_RE = re.compile(r'\[pipewire\] Requested frame rate \[([0-9]+)/([0-9]+),')
_PW_INT_FPS_RE = re.compile(r'\[pipewire\] Requested frame rate \[([0-9]+(?:\.[0-9]+)?)fps\]')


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


def normalize_fps_limit(value, default=None):
    """Format a requested or measured FPS limit string, preserving exact NTSC rates for MangoHud."""
    if value is None or value == '' or isinstance(value, bool):
        return default
    try:
        raw = float(value)
    except (TypeError, ValueError):
        return default
    if abs(raw - round(raw)) < 1e-6 and int(round(raw)) in _NTSC_EXACT_MAP:
        raw = _NTSC_EXACT_MAP[int(round(raw))]
    if not (23.9 <= raw <= 240.5):
        return default
    nearest = int(round(raw))
    if abs(raw - nearest) < 1e-4 and MIN_FPS <= nearest <= MAX_FPS:
        return str(nearest)
    return f'{raw:.5f}'.rstrip('0').rstrip('.')


def fps_from_pacing_line(line):
    """Extract normalized MangoHud target FPS string from Sunshine/Vibeshine frame pacing logs."""
    rat_match = _PW_RAT_FPS_RE.search(line)
    if rat_match:
        try:
            num = float(rat_match.group(1))
            den = float(rat_match.group(2))
            if num > 0 and den > 0:
                return normalize_fps_limit(num / den)
        except ValueError:
            pass
    int_match = _PW_INT_FPS_RE.search(line)
    if int_match:
        return normalize_fps_limit(int_match.group(1))
    match = _PACING_RE.search(line)
    if not match:
        return None
    try:
        ms = float(match.group(1))
    except ValueError:
        return None
    if ms <= 0:
        return None
    raw = 1000.0 / ms
    nearest = int(round(raw))
    if MIN_FPS <= nearest <= MAX_FPS:
        if abs(ms - (1000.0 / nearest)) <= 0.0005:
            return str(nearest)
        if abs(ms - (1001.0 / nearest)) <= 0.0005:
            return normalize_fps_limit(nearest * 1000.0 / 1001.0)
    return normalize_fps_limit(raw)


def write_stream_mangohud_conf(fps):
    """Atomically write the streaming-only MangoHud config if content changed."""
    fps_limit = normalize_fps_limit(fps)
    if fps_limit is None:
        raise ValueError('Invalid FPS value; must be between 24 and 240.')
    content = (
        'no_display\n'
        f'fps_limit={fps_limit}\n'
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
