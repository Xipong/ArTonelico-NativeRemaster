"""Windows-only: production GUI Save/restart/Play -> actual bundled-data game.

Run with native Windows Python, --root <owned extracted PLAYER>, --output <fresh
owned QA directory>. Output must exist; new-player is created exclusively. The
worker creates a private non-input desktop, never switches desktop or injects
global input, and closes only the verified owned game's HWND after ten seconds.
"""
import argparse,ctypes as C,importlib.util,json,os,re,subprocess,sys,time
from ctypes import wintypes as T
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',type=Path,required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--helper',type=Path,default=Path(__file__).resolve().parents[1]/'tests/test_launcher_frontend.py');p.add_argument('--desktop');a=p.parse_args()
s=importlib.util.spec_from_file_location('frontend_helpers',a.helper);h=importlib.util.module_from_spec(s);s.loader.exec_module(h)
u=h.winapi();a.root=a.root.resolve(strict=True);a.output=a.output.resolve(strict=True)
if not a.desktop:
    input_handle=u.OpenInputDesktop(0,False,1);assert input_handle
    input_name=h.desktop_name(u,input_handle);u.CloseDesktop(input_handle)
    name='AT1ActualPlayerQA-'+str(os.getpid());desktop=u.CreateDesktopW(name,None,None,0,0x1ff,None)
    assert desktop,C.get_last_error()
    child=None
    try:
        child=h.spawn_desktop([sys.executable,'-B',str(Path(__file__).resolve()),'--root',str(a.root),'--output',str(a.output),'--helper',str(a.helper),'--desktop',name],name,a.output)
        code=child.wait(180)
        current=u.OpenInputDesktop(0,False,1);assert current
        try:assert h.desktop_name(u,current)==input_name,'input desktop changed'
        finally:u.CloseDesktop(current)
        raise SystemExit(code)
    finally:
        if child:
            if child.poll() is None:child.kill();child.wait(10)
            child.close()
        u.CloseDesktop(desktop)
k=C.WinDLL('kernel32');k.GetCurrentThreadId.restype=T.DWORD
assert h.desktop_name(u,u.GetThreadDesktop(k.GetCurrentThreadId()))==a.desktop
input_handle=u.OpenInputDesktop(0,False,1);assert input_handle
try:assert a.desktop.startswith('AT1ActualPlayerQA-') and h.desktop_name(u,input_handle)!=a.desktop,'refuse input desktop worker'
finally:u.CloseDesktop(input_handle)
u.SetThreadDpiAwarenessContext.argtypes=[C.c_void_p];u.SetThreadDpiAwarenessContext.restype=C.c_void_p;u.SetThreadDpiAwarenessContext(C.c_void_p(-4))
exe=a.root/'ArTonelicoLauncher.exe';data=a.output/'new-player';data.mkdir();config=a.root/'config/launcher-defaults.ini';before=config.read_bytes();proc=None
ENUM=C.WINFUNCTYPE(T.BOOL,T.HWND,T.LPARAM);u.EnumWindows.argtypes=[ENUM,T.LPARAM];u.EnumWindows.restype=T.BOOL
receipt={'scope':'exact production launcher GUI save/restart/play -> actual bundled-data game','desktop':a.desktop,'global_input':False,'input_desktop_switched':False,'captures':{}}
def find_window(class_name):
    found=[]
    @ENUM
    def visit(hwnd,unused):
        pid=T.DWORD();u.GetWindowThreadProcessId(hwnd,C.byref(pid));name=C.create_unicode_buffer(128);u.GetClassNameW(hwnd,name,128)
        if pid.value==proc.pid and name.value==class_name:found.append(hwnd)
        return True
    u.EnumWindows(visit,0);return found[0] if found else None
def window(name):
    w=h.wait_for(lambda:find_window(name),'missing '+name)
    h.wait_for(lambda:u.GetDlgItem(w,2 if name=='AT1RemasterSettings' else 102),'controls not ready');u.SendMessageW(w,0,0,0);return w
def ctl(w,id):
    c=u.GetDlgItem(w,id);assert c,('missing control',id);pid=T.DWORD();u.GetWindowThreadProcessId(c,C.byref(pid));assert pid.value==proc.pid;return c
def read(w,id):
    c=ctl(w,id);n=u.SendMessageW(c,0xe,0,0);b=C.create_unicode_buffer(n+1);u.SendMessageW(c,0xd,len(b),C.addressof(b));return b.value
def edit(w,id,value):
    b=C.create_unicode_buffer(str(value));assert u.SendMessageW(ctl(w,id),0xc,0,C.addressof(b))
def select(w,id,index):
    assert u.SendMessageW(ctl(w,id),0x14e,index,0)>=0;u.SendMessageW(w,0x111,id|(1<<16),ctl(w,id))
def click(w,id):u.SendMessageW(ctl(w,id),0xf5,0,0)
def start():
    global proc
    if proc:proc.close()
    # The public GUI deliberately rejects diagnostic options. Exercise ordinary
    # Play, then close only the verified owned game's HWND, like a normal player.
    proc=h.spawn_desktop([str(exe),'--frontend','--user-data',str(data)],a.desktop,a.output)
    return window('AT1RemasterMain')
def game_window():
    k.OpenProcess.argtypes=[T.DWORD,T.BOOL,T.DWORD];k.OpenProcess.restype=T.HANDLE
    k.QueryFullProcessImageNameW.argtypes=[T.HANDLE,T.DWORD,T.LPWSTR,C.POINTER(T.DWORD)];k.QueryFullProcessImageNameW.restype=T.BOOL
    k.CloseHandle.argtypes=[T.HANDLE]
    found=[]
    @ENUM
    def visit(hwnd,unused):
        pid=T.DWORD();u.GetWindowThreadProcessId(hwnd,C.byref(pid));name=C.create_unicode_buffer(128);u.GetClassNameW(hwnd,name,128)
        if name.value!='SDL_app':return True
        handle=k.OpenProcess(0x1000,False,pid.value)
        if handle:
            try:
                path=C.create_unicode_buffer(32768);size=T.DWORD(len(path))
                if k.QueryFullProcessImageNameW(handle,0,path,C.byref(size)) and Path(path.value).resolve()==(a.root/'ArTonelico.exe').resolve():found.append((hwnd,pid.value))
            finally:k.CloseHandle(handle)
        return True
    u.EnumWindows(visit,0);return found[0] if found else None
def native_log():
    files=list((data/'logs').glob('launcher-*.log'))
    return max(files,key=lambda f:f.stat().st_mtime_ns).read_text(encoding='utf-8',errors='replace') if files else ''
try:
    main=start();click(main,101);settings=window('AT1RemasterSettings')
    assert read(settings,205).startswith('日本語')
    edit(settings,201,'1600');edit(settings,202,'900');select(settings,203,3);select(settings,204,0)
    edit(settings,206,'30');select(settings,207,0);select(settings,208,0)
    # Do not select an external data source: source must be autodetected root/game-data.
    receipt['captures']['settings']=h.capture(u,settings,a.output/'actual-settings.bmp')
    click(settings,1);h.wait_for(lambda:not u.IsWindow(settings),'save did not commit/close')
    preferences=data/'player-settings.ini';assert preferences.is_file();receipt['saved_preferences']=preferences.read_text(encoding='utf-8-sig')
    assert config.read_bytes()==before
    click(main,102);assert proc.wait(10)==0
    main=start();click(main,101);settings=window('AT1RemasterSettings')
    for id,value in ((201,'1600'),(202,'900'),(206,'30')):assert read(settings,id)==value,(id,read(settings,id))
    assert read(settings,203)=='125%'
    assert u.SendMessageW(ctl(settings,207),0x147,0,0)==0
    click(settings,2);h.wait_for(lambda:not u.IsWindow(settings),'cancel did not close')
    receipt['captures']['main']=h.capture(u,main,a.output/'actual-main.bmp')
    # Diagnostic consumes saved settings, not CLI display/FPS overrides.
    q=subprocess.run([str(exe),'--non-interactive','--user-data',str(data),'--dry-run'],capture_output=True,text=True,encoding='utf-8',timeout=15)
    assert q.returncode==0,q.stdout+q.stderr
    plan=json.loads(q.stdout);assert plan['source_kind']=='game-data' and plan['renderer']=='native';receipt['saved_plan']=plan
    assert plan['environment']['PS2_RENDER_PERCENT']=='125' and 'PS2_SCALE' not in plan['environment']
    click(main,100)
    h.wait_for(lambda:not u.IsWindowEnabled(ctl(main,101)),'Play did not start child',timeout=15)
    game_hwnd,game_pid=h.wait_for(game_window,'missing exact owned native SDL HWND',timeout=25)
    h.wait_for(lambda:'[window] presenting through WebGPU' in native_log(),'actual WGPU startup failed',timeout=80)
    time.sleep(10)  # bounded real gameplay without any physical/global input
    assert u.PostMessageW(game_hwnd,0x10,0,0),'owned game WM_CLOSE failed'
    receipt['actual_game_pid']=game_pid;receipt['game_close']='WM_CLOSE to image-verified owned HWND after 10 seconds of native presentation'
    h.wait_for(lambda:u.IsWindowEnabled(ctl(main,101)),'actual game did not finish',timeout=35)
    text=native_log()
    (a.output/'actual-native.log').write_text(text,encoding='utf-8')
    for marker in ('[window] presenting through WebGPU','[ee] stopped after ','actual client 1600x900','raster request 125% of fitted output','[video] render 125%','[window-stats]'):
        assert marker in text,marker+' absent'
    stopped=re.findall(r'\[ee\] stopped after ([0-9]+) frames',text);assert stopped and int(stopped[-1])>=300
    receipt['observed_frames']=int(stopped[-1])
    assert '[sys] unhandled' not in text
    assert '[pace] PS2_NO_LIMIT is set:' not in text
    assert '[at1-text] configured' not in text
    assert config.read_bytes()==before
    ps=importlib.util.spec_from_file_location('actual_presentation_reader',a.helper.parents[1]/'tools/probe_portable.py')
    telemetry=importlib.util.module_from_spec(ps);ps.loader.exec_module(telemetry)
    stats=telemetry.presentation_statistics(text);seconds=stats['interval_total_ms']/1000
    receipt['presentation_statistics']=stats
    receipt['observed_present_fps']=stats['intervals']/seconds
    receipt['observed_game_refresh_hz']=stats['ee']/seconds
    # Same short, normally paced cold-boot scene as the measured control. Detect
    # the reproduced acquire-without-present ~1s/2EEHz regression, not a claim
    # that an arbitrary busy game scene must always reach its selected ceiling.
    assert 24<=receipt['observed_present_fps']<=34,receipt['observed_present_fps']
    assert 45<=receipt['observed_game_refresh_hz']<=75,receipt['observed_game_refresh_hz']
    receipt['native_summary']=[line for line in text.splitlines() if any(x in line for x in ('[window]','[window-stats]','[video]','[disc]','[ee] stopped'))]
    receipt['status']='passed';click(main,102);assert proc.wait(10)==0
except Exception as error:
    import traceback
    receipt.update(status='failed',error=repr(error),traceback=traceback.format_exc())
    raise
finally:
    if proc:
        if proc.poll() is None:
            # Exact owned launcher tree only, never a name/wildcard kill.
            subprocess.run(['taskkill.exe','/PID',str(proc.pid),'/T','/F'],capture_output=True,timeout=15)
        proc.close()
    (a.output/'actual-settings-game.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
