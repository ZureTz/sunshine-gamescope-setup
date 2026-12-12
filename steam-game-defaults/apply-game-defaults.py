#!/usr/bin/python3
"""Set game-only wrappers before Steam starts; no resident process."""
import copy
import datetime
import os
from pathlib import Path
import re
import tempfile
import vdf

ROOT = Path.home() / '.local/share/Steam'
STATE = Path.home() / '.local/share/steam-game-defaults'
WRAPPER = str(Path.home() / '.local/bin/steam-game-run')
APPS = ('UserLocalConfigStore', 'Software', 'Valve', 'Steam', 'apps')
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|[{}]|//[^\n]*')
SHELL_TOKEN = re.compile(r'''(?:[^\s"'\\]|\\.|"(?:\\.|[^"\\])*"|'[^']*')+''')

def running():
    for proc in Path('/proc').iterdir():
        if proc.name.isdigit():
            try:
                if proc.stat().st_uid == os.getuid() and (proc/'comm').read_text().strip() == 'steam':
                    return True
            except OSError:
                pass
    return False

def spans(text):
    tokens = [m for m in TOKEN.finditer(text) if not m.group().startswith('//')]
    values, ends = {}, {}
    def parse(index, path):
        while index < len(tokens):
            if tokens[index].group() == '}':
                ends[path] = tokens[index].start()
                return index + 1
            key = vdf.loads('"x" ' + tokens[index].group())['x']
            val = tokens[index + 1]
            if val.group() == '{':
                index = parse(index + 2, path + (key,))
            else:
                values[path + (key,)] = (val.start(), val.end())
                index += 2
        return index
    parse(0, ())
    return values, ends

def launch_option(old):
    tokens = list(SHELL_TOKEN.finditer(old))
    if any(t.group() == WRAPPER for t in tokens):
        return old
    command = next((t for t in tokens if t.group() == '%command%'), None)
    if command is None:
        return (WRAPPER + ' %command% ' + old).rstrip()
    result = old
    for t in reversed(tokens):
        if t.start() < command.start() and t.group() in ('gamemoderun', 'mangohud'):
            end=t.end()
            while end < len(old) and old[end].isspace(): end += 1
            result=result[:t.start()]+result[end:]
    # Re-tokenize so a quoted occurrence of %command% is never replaced.
    target=next(t for t in SHELL_TOKEN.finditer(result) if t.group() == '%command%')
    return result[:target.start()]+WRAPPER+' '+result[target.start():]

def main():
    if running():
        return
    libraries=vdf.loads((ROOT/'steamapps/libraryfolders.vdf').read_text())['libraryfolders']
    games=set()
    excluded=set()
    for library in libraries.values():
        if not isinstance(library,dict): continue
        for manifest in (Path(library['path'])/'steamapps').glob('appmanifest_*.acf'):
            app=vdf.loads(manifest.read_text())['AppState']
            name=app.get('name','')
            if re.search(r'^(Proton|Steam Linux Runtime|Steamworks Common Redistributables)|Soundtrack',name,re.I):
                excluded.add(app['appid'])
            else:
                games.add(app['appid'])
    # Preserve coverage for the 12 games whose redundant wrappers were removed.
    games.update('12210 753640 1167630 1174180 1328660 2668510 3240220 33230 1313140 3808860 2483190 1546990'.split())
    games -= excluded
    count=0
    for path in sorted((ROOT/'userdata').glob('*/config/localconfig.vdf')):
        raw=path.read_bytes()
        text=raw.decode('utf-8')
        original=vdf.loads(text)
        expected=copy.deepcopy(original)
        apps=expected
        try:
            for key in APPS: apps=apps[key]
        except KeyError:
            continue
        values,ends=spans(text)
        edits=[]
        new_apps={}
        for appid in sorted(games,key=int):
            app=apps.setdefault(appid,{})
            key=next((k for k in app if k.lower()=='launchoptions'),'LaunchOptions')
            old=app.get(key,'')
            new=launch_option(old)
            if new == old: continue
            app[key]=new
            location=APPS+(appid,key)
            encoded=vdf.dumps({'x':new}).rstrip('\n')[4:]
            if location in values:
                start,end=values[location]
                edits.append((start,end,encoded))
            elif APPS+(appid,) in ends:
                at=ends[APPS+(appid,)]
                edits.append((at,at,'"LaunchOptions"\t\t'+encoded+'\n\t\t\t\t\t'))
            else:
                new_apps[appid]=app
            count+=1
        if new_apps:
            at=ends[APPS]
            edits.append((at,at,vdf.dumps(new_apps,pretty=True)))
        if not edits: continue
        updated=text
        for start,end,replacement in sorted(edits,reverse=True):
            updated=updated[:start]+replacement+updated[end:]
        if vdf.loads(updated) != expected:
            raise RuntimeError('VDF validation failed; no changes saved')
        if running() or path.read_bytes()!=raw:
            raise RuntimeError('Steam started or configuration changed; no changes saved')
        backup=STATE/('game-only-backup-'+datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f'))
        backup.mkdir(mode=0o700)
        saved=backup/(path.parents[1].name+'-localconfig.vdf')
        saved.write_bytes(raw)
        saved.chmod(0o600)
        fd,temp=tempfile.mkstemp(prefix='.game-defaults-',dir=path.parent)
        try:
            with os.fdopen(fd,'w') as out:
                out.write(updated)
                out.flush()
                os.fsync(out.fileno())
            os.chmod(temp,path.stat().st_mode & 0o777)
            if running() or path.read_bytes()!=raw:
                raise RuntimeError('Steam started or configuration changed before save')
            os.replace(temp,path)
        finally:
            if os.path.exists(temp): os.unlink(temp)
    print(f'Game-only defaults updated: {count}')

if __name__=='__main__':
    main()
