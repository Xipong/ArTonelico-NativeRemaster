"""Real Win32 frontend smoke, on a private NON-INPUT desktop, synthetic child only.

Use agent-storage run --keep out/frontend-smoke.json --keep out/frontend-main.bmp
--keep out/frontend-settings.bmp -- agent-python -B tests/test_launcher_frontend.py
--launcher <current production launcher EXE>. Never launches a real game or calls
SwitchDesktop/SendInput/SetForegroundWindow. No external Python packages required.
"""
from __future__ import annotations
import argparse
import ctypes as C
from ctypes import wintypes as T
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

PROJECT = Path(__file__).resolve().parents[1]
WINDOWS_PYTHON = Path('/mnt/c/Users/Cosmi/AppData/Local/Programs/Python/Python313/python.exe')


def wait_for(fn, message, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = fn()
        if result:
            return result
        time.sleep(.05)
    raise AssertionError(message)


def winapi():
    u = C.WinDLL('user32', use_last_error=True)
    signatures = {
        'CreateDesktopW': ([T.LPCWSTR, T.LPCWSTR, C.c_void_p, T.DWORD, T.DWORD, C.c_void_p], T.HANDLE),
        'CloseDesktop': ([T.HANDLE], T.BOOL), 'OpenInputDesktop': ([T.DWORD, T.BOOL, T.DWORD], T.HANDLE),
        'GetThreadDesktop': ([T.DWORD], T.HANDLE), 'GetUserObjectInformationW': ([T.HANDLE, C.c_int, C.c_void_p, T.DWORD, C.POINTER(T.DWORD)], T.BOOL),
        'GetWindowThreadProcessId': ([T.HWND, C.POINTER(T.DWORD)], T.DWORD),
        'GetClassNameW': ([T.HWND, T.LPWSTR, C.c_int], C.c_int),
        'GetDlgItem': ([T.HWND, C.c_int], T.HWND), 'IsWindow': ([T.HWND], T.BOOL),
        'IsWindowEnabled': ([T.HWND], T.BOOL), 'GetWindowTextLengthW': ([T.HWND], C.c_int),
        'GetWindowTextW': ([T.HWND, T.LPWSTR, C.c_int], C.c_int), 'SetWindowTextW': ([T.HWND, T.LPCWSTR], T.BOOL),
        'SendMessageW': ([T.HWND, T.UINT, T.WPARAM, T.LPARAM], T.LPARAM),
        'PostMessageW': ([T.HWND, T.UINT, T.WPARAM, T.LPARAM], T.BOOL),
        'GetWindowRect': ([T.HWND, C.POINTER(T.RECT)], T.BOOL),
        'GetWindowDC': ([T.HWND], T.HDC), 'ReleaseDC': ([T.HWND, T.HDC], C.c_int),
        'PrintWindow': ([T.HWND, T.HDC, T.UINT], T.BOOL),
    }
    for name, (args, result) in signatures.items():
        f = getattr(u, name); f.argtypes = args; f.restype = result
    return u


def spawn_desktop(command, name, cwd=None):
    """CPython STARTUPINFO does not marshal arbitrary lpDesktop attributes.

    Pass the actual Win32 structure; never launch and then move a visible app.
    """
    class STARTUPINFO(C.Structure):
        _fields_ = [('cb', T.DWORD), ('lpReserved', T.LPWSTR), ('lpDesktop', T.LPWSTR), ('lpTitle', T.LPWSTR),
                    ('dwX', T.DWORD), ('dwY', T.DWORD), ('dwXSize', T.DWORD), ('dwYSize', T.DWORD),
                    ('dwXCountChars', T.DWORD), ('dwYCountChars', T.DWORD), ('dwFillAttribute', T.DWORD),
                    ('dwFlags', T.DWORD), ('wShowWindow', T.WORD), ('cbReserved2', T.WORD),
                    ('lpReserved2', C.POINTER(T.BYTE)), ('hStdInput', T.HANDLE), ('hStdOutput', T.HANDLE), ('hStdError', T.HANDLE)]
    class PROCESSINFO(C.Structure):
        _fields_ = [('hProcess', T.HANDLE), ('hThread', T.HANDLE), ('dwProcessId', T.DWORD), ('dwThreadId', T.DWORD)]
    k=C.WinDLL('kernel32', use_last_error=True)
    k.CreateProcessW.argtypes=[T.LPCWSTR,T.LPWSTR,C.c_void_p,C.c_void_p,T.BOOL,T.DWORD,C.c_void_p,T.LPCWSTR,C.POINTER(STARTUPINFO),C.POINTER(PROCESSINFO)]
    k.CreateProcessW.restype=T.BOOL
    k.CloseHandle.argtypes=[T.HANDLE]; k.WaitForSingleObject.argtypes=[T.HANDLE,T.DWORD]; k.WaitForSingleObject.restype=T.DWORD
    k.GetExitCodeProcess.argtypes=[T.HANDLE,C.POINTER(T.DWORD)]; k.TerminateProcess.argtypes=[T.HANDLE,T.UINT]
    si=STARTUPINFO(); si.cb=C.sizeof(si); si.lpDesktop='WinSta0\\'+name
    pi=PROCESSINFO(); cmd=C.create_unicode_buffer(subprocess.list2cmdline([str(s) for s in command]))
    assert k.CreateProcessW(None,cmd,None,None,False,0x08000000,None,str(cwd) if cwd else None,C.byref(si),C.byref(pi)), C.get_last_error()
    k.CloseHandle(pi.hThread)
    class Process:
        pid=pi.dwProcessId
        def poll(self):
            code=T.DWORD(); assert k.GetExitCodeProcess(pi.hProcess,C.byref(code))
            return None if code.value==259 else code.value
        def wait(self,timeout):
            if k.WaitForSingleObject(pi.hProcess,int(timeout*1000))!=0:
                raise subprocess.TimeoutExpired(command,timeout)
            return self.poll()
        def kill(self): assert k.TerminateProcess(pi.hProcess,99)
        def close(self): k.CloseHandle(pi.hProcess)
    return Process()


def desktop_name(u, handle):
    buffer = C.create_unicode_buffer(256); needed = T.DWORD()
    assert u.GetUserObjectInformationW(handle, 2, buffer, C.sizeof(buffer), C.byref(needed))
    return buffer.value


def capture(u, hwnd, target):
    """Print the exact owned HWND to a compact uncompressed BMP, no desktop capture."""
    g = C.WinDLL('gdi32', use_last_error=True)
    for name, args, result in [
        ('CreateCompatibleDC', [T.HDC], T.HDC), ('CreateCompatibleBitmap', [T.HDC, C.c_int, C.c_int], T.HBITMAP),
        ('SelectObject', [T.HDC, T.HANDLE], T.HANDLE), ('DeleteObject', [T.HANDLE], T.BOOL),
        ('DeleteDC', [T.HDC], T.BOOL),
        ('GetDIBits', [T.HDC, T.HBITMAP, T.UINT, T.UINT, C.c_void_p, C.c_void_p, T.UINT], C.c_int),
    ]:
        f = getattr(g, name); f.argtypes = args; f.restype = result
    u.RedrawWindow.argtypes = [T.HWND,C.c_void_p,T.HANDLE,T.UINT]; u.RedrawWindow.restype = T.BOOL
    u.RedrawWindow(hwnd,None,None,0x185)
    r = T.RECT(); assert u.GetWindowRect(hwnd, C.byref(r))
    width, height = r.right-r.left, r.bottom-r.top
    dc = u.GetWindowDC(hwnd); memory = g.CreateCompatibleDC(dc); bitmap = g.CreateCompatibleBitmap(dc, width, height)
    old = g.SelectObject(memory, bitmap)
    try:
        info = struct.pack('<IiiHHIIiiII', 40, width, -height, 1, 32, 0, width*height*4, 0, 0, 0, 0)
        raw = C.create_string_buffer(width*height*4); header = C.create_string_buffer(info)
        # DWM cannot always supply hidden-desktop client pixels. Plain
        # PrintWindow asks Win32 to paint the controls into the provided DC.
        for flags in (0, 2):
            if not u.PrintWindow(hwnd, memory, flags):
                continue
            assert g.GetDIBits(memory, bitmap, 0, height, raw, header, 0) == height
            data = raw.raw
            client_samples = data[width * 4 * 55:width * 4 * min(300, height):4]
            if len(set(client_samples)) > 16:
                break
        else:
            raise AssertionError('blank window client capture')
        target.write_bytes(struct.pack('<2sIHHI', b'BM', 54+len(data), 0, 0, 54) + info + data)
        return {'width': width, 'height': height, 'sha256': hashlib.sha256(target.read_bytes()).hexdigest()}
    finally:
        g.SelectObject(memory, old); g.DeleteObject(bitmap); g.DeleteDC(memory); u.ReleaseDC(hwnd, dc)


def worker(args):
    u = winapi()
    u.SetThreadDpiAwarenessContext.argtypes = [C.c_void_p]; u.SetThreadDpiAwarenessContext.restype = C.c_void_p
    u.SetThreadDpiAwarenessContext(C.c_void_p(-4))
    k = C.WinDLL('kernel32'); k.GetCurrentThreadId.restype = T.DWORD
    actual_desktop = desktop_name(u, u.GetThreadDesktop(k.GetCurrentThreadId()))
    assert actual_desktop == args.desktop, (actual_desktop, args.desktop)
    fixture = args.fixture.resolve(strict=True)
    manifest = json.loads((fixture / 'frontend-fixture-owned.json').read_text(encoding='utf-8'))
    exe, child = fixture / 'ArTonelicoLauncher.exe', fixture / 'ArTonelico.exe'
    production = fixture / 'ArTonelicoLauncher-production.exe'
    assert {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in (exe, child, production)} == manifest['executables']
    assert manifest['synthetic_child_only'] is True
    output = args.output.resolve(strict=True)
    settings_file = fixture / 'chosen player 空/player-settings.ini'
    card = settings_file.parent / 'card.ps2'
    config = fixture / 'config/launcher-defaults.ini'
    before = config.read_bytes()
    source_hashes = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (fixture/'game-data').iterdir()}
    receipt = {'schema': 1, 'private_desktop': args.desktop, 'game_launched': False,
               'input_desktop_switched': False, 'global_focus_or_input': False, 'checks': [], 'captures': {}}
    proc = None
    ENUM = C.WINFUNCTYPE(T.BOOL, T.HWND, T.LPARAM)
    u.EnumWindows.argtypes = [ENUM, T.LPARAM]; u.EnumWindows.restype = T.BOOL

    def window(class_name):
        found = []
        @ENUM
        def visit(hwnd, unused):
            pid = T.DWORD(); u.GetWindowThreadProcessId(hwnd, C.byref(pid))
            name = C.create_unicode_buffer(128); u.GetClassNameW(hwnd, name, 128)
            if pid.value == proc.pid and name.value == class_name:
                found.append(hwnd)
            return True
        u.EnumWindows(visit, 0)
        return found[0] if found else None

    def await_window(name):
        w = wait_for(lambda: window(name), 'missing ' + name)
        last_control = 2 if name == 'AT1RemasterSettings' else 102
        wait_for(lambda: u.GetDlgItem(w,last_control), 'window controls not constructed: ' + name)
        u.SendMessageW(w,0,0,0)  # synchronize after WM_CREATE, not merely early HWND enumeration
        return w
    def ctl(w, id):
        result = u.GetDlgItem(w, id); assert result, f'missing control {id}'
        pid = T.DWORD(); u.GetWindowThreadProcessId(result, C.byref(pid)); assert pid.value == proc.pid
        return result
    def read(w, id):
        c = ctl(w, id); n = u.SendMessageW(c,0xe,0,0)
        b = C.create_unicode_buffer(n+1); u.SendMessageW(c,0xd,len(b),C.addressof(b)); return b.value
    def edit(w, id, s):
        b = C.create_unicode_buffer(str(s)); assert u.SendMessageW(ctl(w,id),0xc,0,C.addressof(b)), ('WM_SETTEXT failed', id)
    def choices(w, id):
        c = ctl(w, id)
        items = []
        for index in range(u.SendMessageW(c, 0x146, 0, 0)):  # CB_GETCOUNT
            length = u.SendMessageW(c, 0x149, index, 0)
            value = C.create_unicode_buffer(length + 1)
            assert u.SendMessageW(c, 0x148, index, C.addressof(value)) == length
            items.append(value.value)
        return items
    def select(w, id, index):
        assert u.SendMessageW(ctl(w,id), 0x14e, index, 0) >= 0  # CB_SETCURSEL
        u.SendMessageW(w, 0x111, id | (1 << 16), ctl(w,id))  # CBN_SELCHANGE
    def click(w, id): u.SendMessageW(ctl(w,id), 0xf5, 0, 0)  # BM_CLICK, exact HWND/PID
    def settings(main): click(main,101); return await_window('AT1RemasterSettings')
    def saved(s): click(s,1); wait_for(lambda: not u.IsWindow(s), 'save did not close settings')
    def start(executable=None):
        nonlocal proc
        if proc: proc.close()
        proc = spawn_desktop([str(executable or exe), '--frontend'], args.desktop, fixture)
        return await_window('AT1RemasterMain')
    try:
        main = start(production)
        receipt['captures']['main'] = capture(u, main, output/'frontend-main.bmp')
        assert not settings_file.exists(), 'startup must not persist settings'
        s = settings(main)
        receipt['captures']['settings'] = capture(u, s, output/'frontend-settings.bmp')
        receipt['initial_controls'] = {str(id): read(s,id) for id in (201,202,205,206,207,208,212,214,216,1,2)}
        resolutions = choices(s, 200)
        assert len(resolutions) == 6 and resolutions[0].startswith('Авто')
        assert all(value in resolutions[0] for value in (read(s, 201), read(s, 202)))
        assert resolutions[4] == 'Steam Deck · 1280 × 800' and resolutions[5] == 'Своё разрешение'
        assert choices(s, 203) == ['50%', '75%', '100%', '125%', '150%', '200%']
        assert read(s, 200) == resolutions[0] and read(s, 203) == '100%'
        receipt['initial_resolution_choices'] = resolutions
        receipt['initial_render_choices'] = choices(s, 203)
        assert read(s,205).startswith('日本語'), repr(read(s,205))
        assert read(s,206) == '60', repr(read(s,206))
        assert u.SendMessageW(ctl(s,207),0x147,0,0) == 0  # auto cursor
        u.PostMessageW(s,0x100,0x1b,0); wait_for(lambda:not u.IsWindow(s),'production settings Escape failed')
        click(main,102); assert proc.wait(timeout=10)==0
        receipt['checks'].append('exact-production-EXE-noargs-main-settings-cancel-exit-on-private-desktop')
        main=start(); s=settings(main)  # same source, test-only ELF pin for the synthetic child chain
        edit(s,201,'1600'); edit(s,202,'900'); select(s,203,3); select(s,204,1)
        select(s,205,1); edit(s,206,'144'); select(s,207,2); select(s,208,0)
        assert not any(u.GetDlgItem(s,id) for id in (209,210,211)), 'retired source picker controls present'
        edit(s,212,settings_file.parent); edit(s,214,fixture/'HD pack/SLUS-21445/replacements')
        receipt['controls_before_save'] = {str(id):read(s,id) for id in (201,202,203,204,205,206,207,208,212,214)}
        saved(s)
        assert settings_file.is_file()
        assert config.read_bytes() == before
        receipt['checks'].append('real-controls-save-atomic-player-overlay-and-location')
        committed = settings_file.read_bytes()
        receipt['committed_settings'] = committed.decode('utf-8')
        assert b'fps_limit=144' in committed and b'cursor_scale=150' in committed and b'no_limit=0' in committed
        assert b'iso=' not in committed and b'game_data=' not in committed
        assert b'profile=custom' in committed and b'render_percent=125' in committed
        assert not any(line.startswith(b'scale=') for line in committed.splitlines())
        assert not list(settings_file.parent.glob('*.new-*'))
        s = settings(main)
        assert read(s,201) == '1600' and read(s,202) == '900' and read(s,206) == '144'
        edit(s,206,'-1'); click(s,1)
        assert u.IsWindow(s), 'invalid save must remain editable'
        assert 'fps_limit' in read(s,216)
        assert settings_file.read_bytes() == committed
        assert u.PostMessageW(s,0x100,0x1b,0)  # Esc through the real message loop
        wait_for(lambda:not u.IsWindow(s),'Escape did not cancel')
        s = settings(main); edit(s,206,'240'); u.SendMessageW(s,0x10,0,0)  # close = cancel
        assert settings_file.read_bytes() == committed
        receipt['checks'].append('invalid-save-preserves-bytes-escape-and-close-cancel')
        card.write_bytes(b'owned-card-sentinel')
        click(main,100)
        wait_for(lambda: u.IsWindowEnabled(ctl(main,100)), 'fake child never completed')
        logs = list((settings_file.parent/'logs').glob('launcher-*.log')); assert len(logs)==1
        observed = json.loads(logs[0].read_text(encoding='utf-8'))
        env = observed['environment']
        assert (env['PS2_WINDOW_WIDTH'],env['PS2_WINDOW_HEIGHT'],env['PS2_RENDER_PERCENT'],env['PS2_FULLSCREEN']) == ('1600','900','125','1')
        assert env['PS2_SCALE'] == ''
        assert (env['PS2_PRESENT_FPS'],env['PS2_CURSOR_SCALE'],env['PS2_NO_LIMIT']) == ('144','150','0')
        assert env['PS2_AT1_TEXT_MODE'] == 'present' and env['PS2_AT1_UI_PACKAGE'].endswith('basic-ui.at1ui')
        assert env['PS2_NATIVE_TEXTURES'].endswith('SLUS-21445\\replacements')
        assert observed['argv'][1:4] == [str(fixture/'game-data/boot.elf'),'--disc',str(fixture/'game-data/disc.at1layout')]
        assert card.read_bytes() == b'owned-card-sentinel'
        receipt['checks'].append('play-through-component-layout-RU-HD-and-real-child-environment')
        u.PostMessageW(main,0x100,0x1b,0); assert proc.wait(timeout=10)==0
        main = start(); s = settings(main)
        assert read(s,201)=='1600' and read(s,206)=='144' and read(s,212)==str(settings_file.parent) and read(s,203)=='125%'
        assert u.SendMessageW(ctl(s,205),0x147,0,0)==1
        receipt['checks'].append('double-click-restart-reloads-chosen-user-data-and-settings')
        select(s,200,4); select(s,203,1); select(s,205,0); edit(s,206,'0'); select(s,207,3); select(s,208,1); edit(s,214,'')
        saved(s)
        (settings_file.parent/'fake-child-marker.txt').unlink()
        click(main,100); wait_for(lambda:u.IsWindowEnabled(ctl(main,100)),'second fake child did not complete')
        logs = sorted((settings_file.parent/'logs').glob('launcher-*.log'),key=lambda p:p.stat().st_mtime_ns)
        observed2 = json.loads(logs[-1].read_text(encoding='utf-8'))['environment']
        assert (observed2['PS2_PRESENT_FPS'],observed2['PS2_CURSOR_SCALE'],observed2['PS2_NO_LIMIT']) == ('0','200','1')
        assert (observed2['PS2_WINDOW_WIDTH'],observed2['PS2_WINDOW_HEIGHT'],observed2['PS2_RENDER_PERCENT']) == ('1280','800','75')
        assert observed2['PS2_AT1_TEXT_PACKAGE'] == '' and observed2['PS2_NATIVE_TEXTURES'] == ''
        assert card.read_bytes() == b'owned-card-sentinel'
        receipt['checks'].append('preset-Japanese-unlimited-output-and-separate-game-speedup-consumers')
        s = settings(main)
        select(s,200,0)
        assert read(s, 200) == resolutions[0] and read(s, 203) == '75%'
        assert all(value in resolutions[0] for value in (read(s, 201), read(s, 202)))
        saved(s)
        automatic = settings_file.read_bytes()
        assert b'profile=auto' in automatic and b'render_percent=75' in automatic
        assert b'width=' not in automatic and b'height=' not in automatic
        click(main,102); assert proc.wait(timeout=10)==0
        receipt['checks'].append('desktop-resolution-selection-persists-auto-without-hard-coded-dimensions')

        # Existing player files can keep the currently selected multiplier on
        # Save, and only an explicit percentage selection migrates the value.
        settings_file.write_bytes(automatic.replace(b'render_percent=75', b'scale=3'))
        main = start()
        s = settings(main)
        assert read(s, 203) == '3× (старый)'
        assert choices(s, 203) == ['50%', '75%', '100%', '125%', '150%', '200%', '3× (старый)']
        saved(s)
        legacy = settings_file.read_bytes()
        assert b'profile=auto' in legacy and b'scale=3' in legacy and b'render_percent=' not in legacy
        assert proc.poll() is None, 'legacy Save unexpectedly closed the launcher'
        main = await_window('AT1RemasterMain')
        s = settings(main)
        select(s, 203, 2)
        saved(s)
        migrated = settings_file.read_bytes()
        assert b'render_percent=100' in migrated
        assert not any(line.startswith(b'scale=') for line in migrated.splitlines())
        click(main,102); assert proc.wait(timeout=10)==0
        receipt['checks'].append('legacy-scale-kept-on-save-and-migrates-only-on-explicit-percentage')
        assert config.read_bytes()==before
        assert {p:hashlib.sha256(p.read_bytes()).hexdigest() for p in source_hashes}==source_hashes
        receipt['checks'].append('source-config-card-preserved-no-temp-files')
        receipt['ok']=True; receipt['observed_child_environment']=env; receipt['second_child_environment']=observed2
    except Exception as error:
        import traceback
        receipt['ok']=False; receipt['error']=repr(error); receipt['traceback']=traceback.format_exc()
        if proc and proc.poll() is None:
            for name in ('AT1RemasterSettings','AT1RemasterMain'):
                w=window(name)
                if w:
                    try: capture(u,w,output/('frontend-failure-'+name+'.bmp'))
                    except Exception: pass
        raise
    finally:
        if proc and proc.poll() is None:
            w=window('AT1RemasterMain')
            if w: u.PostMessageW(w,0x10,0,0)
            try: proc.wait(timeout=5)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait(timeout=5)
        if proc: proc.close()
        (output/'frontend-smoke.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')


def broker(args):
    u=winapi(); name='AT1FrontendQA-'+str(os.getpid())
    input_desktop=u.OpenInputDesktop(0,False,1); assert input_desktop
    input_name=desktop_name(u,input_desktop); u.CloseDesktop(input_desktop)
    desktop=u.CreateDesktopW(name,None,None,0,0x1ff,None); assert desktop, C.get_last_error()
    try:
        command=[sys.executable,'-B',str(Path(__file__).resolve()),'--worker','--desktop',name,'--fixture',str(args.fixture),'--output',str(args.output)]
        process=spawn_desktop(command,name)
        try:
            code=process.wait(timeout=150)
            assert code==0, 'private UI worker failed: '+str(code)
        finally:
            if process.poll() is None: process.kill(); process.wait(timeout=5)
            process.close()
        current=u.OpenInputDesktop(0,False,1); assert current
        try: assert desktop_name(u,current)==input_name, 'input desktop changed'
        finally: u.CloseDesktop(current)
    finally: assert u.CloseDesktop(desktop)


def orchestrate(args):
    if not os.environ.get('AGENT_OUT_DIR'):
        raise RuntimeError('use agent-storage run')
    sys.path.insert(0,str(PROJECT/'tests'))
    import test_port_launcher as tests
    tests.OPTIONS=argparse.Namespace(launcher=args.launcher,cxx=tests.builder.DEFAULT_CXX)
    tests.LauncherTests.setUpClass()
    fixture=tests.LauncherTests.fixture
    try:
        config=fixture/'config/launcher-defaults.ini'
        config.write_text(config.read_text(encoding='utf-8').replace('renderer=pcsx2','renderer=native'),encoding='utf-8')

        (fixture/'HD pack/SLUS-21445/replacements').mkdir(parents=True)
        production=fixture/'ArTonelicoLauncher-production.exe'
        shutil.copy2(tests.LauncherTests.production,production)
        (fixture/'frontend-fixture-owned.json').write_text(json.dumps({'synthetic_child_only':True,'executables':{p.name:tests.builder.digest(p) for p in (tests.LauncherTests.exe,tests.LauncherTests.child,production)}}),encoding='utf-8')
        out=Path(os.environ['AGENT_OUT_DIR'])
        command=[str(WINDOWS_PYTHON),'-B',tests.builder.winpath(Path(__file__)), '--broker', '--fixture',tests.builder.winpath(fixture),'--output',tests.builder.winpath(out)]
        result=subprocess.run(command,env=tests.builder.windows_env(out),timeout=180)
        report_path=out/'frontend-smoke.json'
        if report_path.exists():
            report=json.loads(report_path.read_text(encoding='utf-8'))
            assert tests.LauncherTests.source_hashes == {name:tests.builder.digest(PROJECT/name) for name in tests.builder.SOURCE_BINDINGS}, 'source drift during UI smoke'
            report['source_files']={name:tests.builder.digest(PROJECT/name) for name in [*tests.builder.SOURCE_BINDINGS,'tests/test_launcher_frontend.py','tests/test_port_launcher.py']}
            report['production_launcher_sha256']=tests.builder.digest(args.launcher)
            report['synthetic_launcher_sha256']=tests.builder.digest(tests.LauncherTests.exe)
            report_path.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        if result.returncode:
            raise RuntimeError('frontend smoke exit '+str(result.returncode))
        print(json.dumps({'ok':True,'checks':report['checks'],'captures':report['captures']},ensure_ascii=False))
    finally:
        import zipfile
        out=Path(os.environ['AGENT_OUT_DIR'])
        with zipfile.ZipFile(out/'frontend-evidence.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
            for path in sorted(out.glob('frontend-*')):
                if path.suffix in ('.bmp','.json'): archive.write(path,path.name)
        tests.LauncherTests.tearDownClass()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--launcher',type=Path)
    p.add_argument('--broker',action='store_true'); p.add_argument('--worker',action='store_true')
    p.add_argument('--desktop'); p.add_argument('--fixture',type=Path); p.add_argument('--output',type=Path)
    args=p.parse_args()
    if args.worker:
        try: worker(args)
        except Exception as error:
            report=args.output/'frontend-smoke.json'
            if not report.exists(): report.write_text(json.dumps({'ok':False,'startup_error':repr(error)})+'\n',encoding='utf-8')
            raise
    elif args.broker: broker(args)
    else:
        if not args.launcher: p.error('--launcher required')
        orchestrate(args)
