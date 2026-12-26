"""Bounded game termination for the Moonlight end-app hook; no resident worker."""
import os
from pathlib import Path
import select
import signal
import time


def cgroup(pid):
    for line in (Path('/proc') / str(pid) / 'cgroup').read_text().splitlines():
        if line.startswith('0::'):
            return line[3:]
    raise RuntimeError('Cannot identify the streaming cgroup; refusing to terminate games.')


def process_stat(pid):
    fields = (Path('/proc') / str(pid) / 'stat').read_text().rsplit(')', 1)[1].split()
    return fields[0], int(fields[1]), int(fields[19])  # state, parent, start time


def snapshot(scope):
    processes = {}
    for path in Path('/proc').iterdir():
        if not path.name.isdigit():
            continue
        pid = int(path.name)
        try:
            if pid == os.getpid() or path.stat().st_uid != os.getuid():
                continue
            group = cgroup(pid)
            if group != scope and not group.startswith(scope.rstrip('/') + '/'):
                continue
            state, parent, started = process_stat(pid)
            if state == 'Z':
                continue
            env = dict(item.split(b'=', 1) for item in (path / 'environ').read_bytes().split(b'\0') if b'=' in item)
            marked = env.get(b'SUNSHINE_GAMESCOPE') == b'1'
            appids = [env.get(key, b'0') for key in (b'SteamAppId', b'SteamGameId')]
            argv = (path / 'cmdline').read_bytes().split(b'\0')
            if (path / 'comm').read_text().strip() == 'reaper' and b'SteamLaunch' in argv:
                appids.extend(arg[6:] for arg in argv if arg.startswith(b'AppId='))
            standalone = env.get(b'SUNSHINE_GAMESCOPE_STANDALONE') == b'1'
            game = marked and (standalone or any(value.isdigit() and int(value) > 0 for value in appids))
            # Never include the shared Steam client itself as a game root.
            if (path / 'comm').read_text().strip() in ('steam', 'steamwebhelper'):
                game = False
            processes[pid] = {'parent': parent, 'started': started, 'game': game}
        except (OSError, ValueError):
            continue
    return processes


def game_processes(processes, known=None):
    selected = {pid for pid, item in processes.items() if item['game']}
    # Preserve known descendants even if the game reparented them or cleared
    # its environment. Start times prevent matching a reused numeric PID.
    selected.update(pid for pid, started in (known or {}).items()
                    if pid in processes and processes[pid]['started'] == started)
    while True:
        children = {pid for pid, item in processes.items() if item['parent'] in selected}
        expanded = selected | children
        if expanded == selected:
            return selected
        selected = expanded


def terminate_streaming_games(grace=2.0):
    scope = cgroup(os.getpid())
    if scope == '/':
        raise RuntimeError('No isolated streaming cgroup; refusing to terminate games.')
    handles = {}

    def capture():
        processes = snapshot(scope)
        known = {pid: started for pid, (fd, started) in handles.items()}
        for pid in game_processes(processes, known):
            if pid in handles:
                continue
            fd = None
            try:
                fd = os.pidfd_open(pid)
                if process_stat(pid)[2] != processes[pid]['started']:
                    continue
                handles[pid] = (fd, processes[pid]['started'])
                fd = None
            except (ProcessLookupError, FileNotFoundError):
                pass
            finally:
                if fd is not None:
                    os.close(fd)

    def send(sig):
        for fd, _ in handles.values():
            try:
                signal.pidfd_send_signal(fd, sig)
            except ProcessLookupError:
                pass

    def wait(seconds):
        poll = select.poll()
        pending = {fd for fd, _ in handles.values()}
        for fd in pending:
            poll.register(fd, select.POLLIN)
        deadline = time.monotonic() + seconds
        while pending:
            for fd, _ in poll.poll(max(0, int((deadline - time.monotonic()) * 1000))):
                pending.discard(fd)
                poll.unregister(fd)
            if time.monotonic() >= deadline:
                break
        return pending

    try:
        capture()
        send(signal.SIGTERM)
        wait(grace)
        # Catch game workers created during the bounded graceful exit period.
        capture()
        send(signal.SIGKILL)
        if wait(3):
            raise RuntimeError('Some streaming game processes did not exit after SIGKILL.')
        return len(handles)
    finally:
        for fd, _ in handles.values():
            os.close(fd)
