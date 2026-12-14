#!/usr/bin/python3
"""Private ScreenCast adapter for owned Gamescope and local KDE desktop sources.
Never replaces the desktop session portal. Source changes are explicit app actions.
"""
import os,sys,socket,signal,subprocess,json,select,mmap,struct
from pathlib import Path
import dbus,dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

SC='org.freedesktop.portal.ScreenCast'
BASE='/org/freedesktop/portal/desktop'
ROOT=Path(__file__).parent
RUNTIME=Path(os.environ['XDG_RUNTIME_DIR'])/'sunshine-gamescope'
node,serial,pid=map(int,sys.argv[1:4])
assert os.environ.get('GAMESCOPE_PRIVATE_PORTAL')=='1'
assert os.environ['DBUS_SESSION_BUS_ADDRESS'] != os.environ['GAMESCOPE_ORIGINAL_BUS']
DBusGMainLoop(set_as_default=True)
bus=dbus.SessionBus()
name=dbus.service.BusName('org.freedesktop.portal.Desktop',bus,do_not_queue=True)
loop=GLib.MainLoop()
objects=[]
selected='gamescope'
desktop_child=None
desktop_source=None
gamescope_source=dict(node=node,serial=serial,pid=pid,name='gamescope',width=2560,height=1440,x=0,y=0)
generation=1
mode_path=RUNTIME/'capture-mode'
mode_path.write_bytes(bytes(64));mode_path.chmod(0o600)
mode_file=mode_path.open('r+b')
mode=mmap.mmap(mode_file.fileno(),64)

def write_mode_display(dpy_str,gen):
    raw=(dpy_str or '').encode('utf-8',errors='ignore')[:55].ljust(56,b'\0')
    mode[8:64]=raw
    mode[4:8]=struct.pack('<I',gen)

init_display=''
if (RUNTIME/'display.json').exists():
    try:init_display=json.loads((RUNTIME/'display.json').read_text()).get('DISPLAY','')
    except Exception:pass
mode[0]=0
write_mode_display(init_display,generation)

def pipewire_items():
    return json.loads(subprocess.run(['pw-dump'],capture_output=True,text=True,check=True,timeout=3).stdout)

def verify_source(source):
    entries=pipewire_items()
    for obj in entries:
        p=obj.get('info',{}).get('props',{})
        if obj['id']==source['node'] and p.get('node.name')==source['name'] and int(p.get('object.serial',0))==source['serial']:
            client=p.get('client.id')
            if any(x['id']==client and int(x.get('info',{}).get('props',{}).get('application.process.id',0))==source['pid'] for x in entries): return
    raise dbus.exceptions.DBusException('Selected capture source disappeared',name='org.freedesktop.portal.Error.Failed')

def stop_desktop():
    global desktop_child,desktop_source
    if desktop_child is not None and desktop_child.poll() is None:
        desktop_child.terminate()
        try:desktop_child.wait(timeout=3)
        except subprocess.TimeoutExpired:desktop_child.kill();desktop_child.wait()
    desktop_child=None;desktop_source=None

def ensure_desktop():
    global desktop_child,desktop_source
    if desktop_child is not None and desktop_child.poll() is None:
        verify_source(desktop_source);return desktop_source
    stop_desktop()
    env=json.loads((RUNTIME/'desktop-env.json').read_text())
    # This machine's internal panel. Explicit selection avoids accidental capture
    # of another monitor if one is attached later.
    with (ROOT/'desktop-capture.log').open('a') as log:
        desktop_child=subprocess.Popen([str(ROOT/'desktop-capture/desktop-capture'),'eDP-2'],env=env,stdout=subprocess.PIPE,stderr=log,text=True)
    try:
        if not select.select([desktop_child.stdout],[],[],8)[0]:raise RuntimeError('KDE capture startup timed out')
        line=desktop_child.stdout.readline()
        if not line:raise RuntimeError('KDE capture failed; see desktop-capture.log')
        source=json.loads(line)
        entries=pipewire_items()
        obj=next(x for x in entries if x['id']==source['node'])
        p=obj['info']['props']
        client=next(x for x in entries if x['id']==p['client.id'])
        owner=int(client['info']['props']['application.process.id'])
        proc=Path('/proc')/str(owner)
        if p.get('node.name')!='kwin_wayland' or proc.stat().st_uid!=os.getuid() or (proc/'comm').read_text().strip()!='kwin_wayland':
            raise RuntimeError('Capture node does not belong to this user’s KWin')
        source.update(serial=int(p['object.serial']),pid=owner,name='kwin_wayland')
        desktop_source=source
        return source
    except Exception:
        stop_desktop();raise

def choose(source):
    global selected
    if source=='desktop':
        ensure_desktop();mode[0]=1
    elif source=='gamescope':
        verify_source(gamescope_source);mode[0]=0
    else:raise ValueError('Unknown capture source')
    selected=source
    if source=='gamescope':stop_desktop()
    print('Capture/input source:',source,flush=True)
    return 'Selected '+source+' capture and input.'

class Props(dbus.service.Object):
    @dbus.service.method('org.freedesktop.DBus.Properties',in_signature='ss',out_signature='v')
    def Get(self,interface,key):return self.GetAll(interface)[key]
    @dbus.service.method('org.freedesktop.DBus.Properties',in_signature='s',out_signature='a{sv}')
    def GetAll(self,interface):
        return {'version':dbus.UInt32(5),'AvailableSourceTypes':dbus.UInt32(1),'AvailableCursorModes':dbus.UInt32(2)}
    @dbus.service.method('org.freedesktop.DBus.Peer',in_signature='',out_signature='')
    def Ping(self):pass

class Request(Props):
    @dbus.service.signal('org.freedesktop.portal.Request',signature='ua{sv}')
    def Response(self,result,details):pass
    @dbus.service.method('org.freedesktop.portal.Request',in_signature='',out_signature='')
    def Close(self):self.remove_from_connection()

class Session(Props):
    def __init__(self,bus,path,source):
        super().__init__(bus,path);self.source=source;self.path=path
    @dbus.service.method('org.freedesktop.portal.Session',in_signature='',out_signature='')
    def Close(self):
        sessions.pop(self.path,None);self.remove_from_connection()

sessions={}
class Portal(Props):
    def reply(self,opts,sender,details):
        request=BASE+'/request/'+sender[1:].replace('.','_')+'/'+str(opts['handle_token'])
        obj=Request(bus,request);objects.append(obj)
        GLib.timeout_add(60,lambda:(obj.Response(dbus.UInt32(0),details),False)[1])
        return dbus.ObjectPath(request)
    @dbus.service.method(SC,in_signature='a{sv}',out_signature='o',sender_keyword='sender')
    def CreateSession(self,opts,sender=None):
        source=ensure_desktop() if selected=='desktop' else gamescope_source
        verify_source(source)
        path=BASE+'/session/'+sender[1:].replace('.','_')+'/'+str(opts['session_handle_token'])
        obj=Session(bus,path,source.copy());sessions[path]=obj
        return self.reply(opts,sender,{'session_handle':dbus.String(path)})
    @dbus.service.method(SC,in_signature='oa{sv}',out_signature='o',sender_keyword='sender')
    def SelectSources(self,session,opts,sender=None):return self.reply(opts,sender,{})
    @dbus.service.method(SC,in_signature='osa{sv}',out_signature='o',sender_keyword='sender')
    def Start(self,session,parent,opts,sender=None):
        source=sessions[str(session)].source;verify_source(source)
        props=dbus.Dictionary({'size':dbus.Struct((dbus.Int32(source['width']),dbus.Int32(source['height'])),signature='ii'),'position':dbus.Struct((dbus.Int32(source['x']),dbus.Int32(source['y'])),signature='ii'),'source_type':dbus.UInt32(1),'pipewire-serial':dbus.UInt64(source['serial'])},signature='sv')
        streams=dbus.Array([dbus.Struct((dbus.UInt32(source['node']),props),signature='ua{sv}')],signature='(ua{sv})')
        print('Providing capture source:',source['name'],source['node'],source['serial'],flush=True)
        return self.reply(opts,sender,{'streams':streams,'restore_token':dbus.String('sunshine-local-source'),'persist_mode':dbus.UInt32(2)})
    @dbus.service.method(SC,in_signature='oa{sv}',out_signature='h')
    def OpenPipeWireRemote(self,session,opts):
        verify_source(sessions[str(session)].source)
        sock=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM)
        sock.connect(str(Path(os.environ['XDG_RUNTIME_DIR'])/'pipewire-0'))
        result=dbus.types.UnixFd(sock.fileno());sock.close();return result

path=RUNTIME/'capture.sock';path.unlink(missing_ok=True)
server=socket.socket(socket.AF_UNIX);server.bind(str(path));path.chmod(0o600);server.listen(3)
def control(fd,condition):
    global generation
    conn,_=server.accept()
    with conn:
        conn.settimeout(2)
        try:
            req=json.loads(conn.makefile('rb').readline())
            target=req['source']
            if target=='status':message=json.dumps({'source':selected,'desktop':desktop_source,'gamescope':gamescope_source,'generation':generation})
            elif target=='update-gamescope':
                updated=dict(gamescope_source,node=int(req['node']),serial=int(req['serial']),pid=int(req['pid']))
                verify_source(updated)
                gamescope_source.update(updated)
                generation+=1
                write_mode_display(str(req.get('display','')),generation)
                print('Updated Gamescope capture source:',gamescope_source['node'],gamescope_source['serial'],'pid:',gamescope_source['pid'],'display:',req.get('display'),flush=True)
                message='Updated Gamescope capture source.'
            else:message=choose(target)
            result={'ok':True,'message':message}
        except Exception as e:result={'ok':False,'message':str(e)}
        conn.sendall(json.dumps(result).encode()+b'\n')
    return True
GLib.io_add_watch(server.fileno(),GLib.IO_IN,control)
portal=Portal(bus,BASE)
Path(sys.argv[4]).write_text('ready')
GLib.unix_signal_add(GLib.PRIORITY_DEFAULT,signal.SIGTERM,lambda:(loop.quit(),False)[1])
print('Private Gamescope/KDE capture adapter ready',flush=True)
try:loop.run()
finally:
    mode[0]=0;stop_desktop();server.close();path.unlink(missing_ok=True);mode.close();mode_file.close()
