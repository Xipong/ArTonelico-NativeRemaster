#!/usr/bin/env python3
"""Owned offline observer + exact-HWND private-desktop steps; NEVER launches a game.

Windows step only queues real Win32 messages. It does not certify SDL acceptance,
original battle commit, attack execution, animation, damage, or a mouse hit.
Linux state inspection reads the current production checkpoint and battle diagnostics.
Resource-prefix preflight is NOT verified-package/native-load validation.
No process-memory access, global input, focus changes, state loads or RAM writes.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import io
import json
import math
import os
from pathlib import Path
import re
import struct
import time

# Exact sibling import also supports callers loading this script by file path.
_layout_spec = importlib.util.spec_from_file_location('_at1_battle_layout', Path(__file__).with_name('native_state_layout.py'))
state_layout = importlib.util.module_from_spec(_layout_spec)
_layout_spec.loader.exec_module(state_layout)
RAM_SIZE = state_layout.RAM_SIZE
INITIATIVE_HEADER = struct.Struct('<8sIIii')
INITIATIVE_ROW = struct.Struct('<9i')
INITIATIVE_CAPACITY = 23


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def inspect_state(path, game_data=None):
    raw = path.read_bytes()
    stream = io.BytesIO(raw)
    layout = state_layout.read_layout(stream)
    def read(fmt, address):
        size = struct.calcsize(fmt)
        require(0 <= address <= RAM_SIZE - size, 'out of bounds state RAM read')
        return struct.unpack(fmt, layout.ram.read(stream, address, size, game_data=game_data))[0]
    u32 = lambda addr: read('<I', addr)
    s32 = lambda addr: read('<i', addr)
    s16 = lambda addr: read('<h', addr)
    u8 = lambda addr: read('<B', addr)
    result = dict(scope='read-only production-state observation; NOT acceptance verdict',
                  path=str(path.resolve()), sha256=hashlib.sha256(raw).hexdigest(),
                  frame=layout.frame, cpu_pc=hex(layout.cpu_pc), **layout.metadata())
    b = u32(0x863dd0)
    result['battle_owner'] = hex(b)
    if not b or b & 15 or b + 0x1b2ba0 > RAM_SIZE:
        result['battle_allocation_valid'] = False
        return result
    result['battle_allocation_valid'] = True
    position = len(raw) - 8 - INITIATIVE_CAPACITY * INITIATIVE_ROW.size - INITIATIVE_HEADER.size
    require(position >= layout.frame_offset, 'missing battle initiative section')
    tag, owner, queued, acting, gauge = INITIATIVE_HEADER.unpack_from(raw, position)
    require(tag == b'batorder' and owner in (0, b) and queued <= INITIATIVE_CAPACITY and
            -1 <= gauge <= 40 and (owner or (queued == 0 and acting == -1)),
            'invalid battle initiative section')
    result['turn_id'] = acting
    result['initiative'] = [
        dict(actor=row[2], remaining=row[0], actions=row[1])
        for row in INITIATIVE_ROW.iter_unpack(
            raw[position + INITIATIVE_HEADER.size:position + INITIATIVE_HEADER.size + queued * INITIATIVE_ROW.size])
    ]
    actors = []
    for slot in range(23):
        a = b + 0xdfee0 + slot * 35904
        if not u8(a + 35817):
            continue
        # 1d7390 writes stat[0] at +44; 1d74fc reads +44/+132/+308/+396.
        # Expose the source fields rather than silently claiming full effective-HP rules.
        actors.append(dict(slot=slot, actor=hex(a), id=s32(a + 36), side=s32(a + 32),
                           visible=u8(a + 8), hp_base_44=s32(a + 44),
                           hp_contributors=[s32(a + off) for off in (44, 132, 308, 396)],
                           living_35792=u8(a + 35792), living_35793=u8(a + 35793),
                           excluded_35815=u8(a + 35815),
                           command_598=s16(a + 598), resource_600=s16(a + 600),
                           mode_604=s16(a + 604), command_mode_606=s16(a + 606)))
    result['actors'] = actors
    w, t = b + 0xc4e80, b + 0xcce70
    n, hn, cn = s16(t + 84), s16(t + 86), s16(t + 104)
    result['ring'] = dict(count=s32(w + 1440), selected=s16(w + 1068),
                          countdown=s16(w), phase=s16(w + 2))
    result['target'] = dict(kind=s16(b + 0x1a8000 + 6340), mode=s16(b + 0x1a8000 + 6342),
                            count=n, horizontal_count=hn, selected=s16(t), horizontal_selected=s16(t + 2),
                            ids=[s16(t + 4 + 2*i) for i in range(n)] if 0 <= n <= 8 else None,
                            horizontal_ids=[s16(t + 44 + 2*i) for i in range(hn)] if 0 <= hn <= 8 else None,
                            committed_count=cn,
                            committed_ids=[s16(t + 88 + 2*i) for i in range(cn)] if 0 <= cn <= 8 else None)
    return result


def window_step(a):
    require(os.name == 'nt', 'step requires native Windows Python, not Linux/Wine')
    require(re.fullmatch(r'[0-9a-fA-F]{64}', a.sha256) is not None, 'expected exact SHA256')
    require(a.pid > 0 and (a.hwnd > 0 or a.action == 'discover'), 'explicit positive PID/HWND required')
    require(a.desktop.startswith(('ArTonelico_', 'AT1')), 'expected an explicitly owned QA desktop name')
    if a.action == 'click':
        require((a.xy is None) != (a.client_xy is None), 'click needs exactly one coordinate domain')
        if a.xy is not None:
            require(all(math.isfinite(v) for v in a.xy), 'click needs finite --xy game coordinates')
            require(0 <= a.xy[0] < 640 and 0 <= a.xy[1] < 448, 'game --xy must be inside 640x448')
    import ctypes as C
    from ctypes import wintypes as T
    u, k = C.WinDLL('user32', use_last_error=True), C.WinDLL('kernel32', use_last_error=True)
    defs = {
        'OpenInputDesktop': ([T.DWORD,T.BOOL,T.DWORD],T.HANDLE),
        'OpenDesktopW': ([T.LPCWSTR,T.DWORD,T.BOOL,T.DWORD],T.HANDLE),
        'CloseDesktop': ([T.HANDLE],T.BOOL), 'SetThreadDesktop': ([T.HANDLE],T.BOOL),
        'GetThreadDesktop': ([T.DWORD],T.HANDLE),
        'GetUserObjectInformationW': ([T.HANDLE,C.c_int,C.c_void_p,T.DWORD,C.POINTER(T.DWORD)],T.BOOL),
        'GetWindowThreadProcessId': ([T.HWND,C.POINTER(T.DWORD)],T.DWORD),
        'GetClassNameW': ([T.HWND,T.LPWSTR,C.c_int],C.c_int),
        'GetClientRect': ([T.HWND,C.POINTER(T.RECT)],T.BOOL),
        'PostMessageW': ([T.HWND,T.UINT,T.WPARAM,T.LPARAM],T.BOOL),
        'SetThreadDpiAwarenessContext': ([C.c_void_p],C.c_void_p),
        'GetForegroundWindow': ([],T.HWND),
    }
    for name,(args,restype) in defs.items():
        getattr(u,name).argtypes, getattr(u,name).restype = args,restype
    k.OpenProcess.argtypes,k.OpenProcess.restype = [T.DWORD,T.BOOL,T.DWORD],T.HANDLE
    k.QueryFullProcessImageNameW.argtypes,k.QueryFullProcessImageNameW.restype = [T.HANDLE,T.DWORD,T.LPWSTR,C.POINTER(T.DWORD)],T.BOOL
    k.CloseHandle.argtypes = [T.HANDLE]
    def desktop_name(handle):
        name,needed = C.create_unicode_buffer(256),T.DWORD()
        require(handle and u.GetUserObjectInformationW(handle,2,name,C.sizeof(name),C.byref(needed)), 'desktop name unavailable')
        return name.value
    def input_name():
        handle=u.OpenInputDesktop(0,False,1)
        try: return desktop_name(handle)
        finally:
            if handle: u.CloseDesktop(handle)
    human = input_name()
    require(human.casefold() != a.desktop.casefold(), 'REFUSE input desktop')
    desktop = u.OpenDesktopW(a.desktop,0,False,0x1ff)
    require(desktop, 'private desktop unavailable')
    require(desktop_name(desktop).casefold()==a.desktop.casefold(), 'opened desktop mismatch')
    # Only this otherwise windowless helper thread changes its desktop. No SwitchDesktop.
    require(u.SetThreadDesktop(desktop), 'cannot join private desktop')
    u.SetThreadDpiAwarenessContext(C.c_void_p(-4))
    k.GetCurrentThreadId.argtypes,k.GetCurrentThreadId.restype=[],T.DWORD
    require(desktop_name(u.GetThreadDesktop(k.GetCurrentThreadId())).casefold()==a.desktop.casefold(), 'helper did not join the verified private desktop')
    # Same current-desktop EnumWindows route as the proven frontend worker.
    # Do not ask GetThreadDesktop for another process's thread handle.
    enum = C.WINFUNCTYPE(T.BOOL,T.HWND,T.LPARAM)
    u.EnumWindows.argtypes,u.EnumWindows.restype=[enum,T.LPARAM],T.BOOL
    found=[]
    @enum
    def visit(hwnd, unused):
        pid=T.DWORD();u.GetWindowThreadProcessId(hwnd,C.byref(pid))
        cls=C.create_unicode_buffer(128);u.GetClassNameW(hwnd,cls,len(cls))
        if pid.value == a.pid and cls.value == 'SDL_app':found.append(hwnd)
        return True
    C.set_last_error(0);enumerated=u.EnumWindows(visit,0);error=C.get_last_error()
    require(enumerated or (not found and not error), 'private HWND enumeration failed, Win32 error '+str(error))
    require(len(found)==1, 'expected one exact native SDL HWND, found '+str(len(found)))
    if a.action == 'discover':a.hwnd=found[0]
    require(a.hwnd==found[0], 'HWND is not on the verified private desktop')
    pid=T.DWORD()
    tid=u.GetWindowThreadProcessId(a.hwnd,C.byref(pid))
    require(tid and pid.value == a.pid, 'HWND/PID mismatch')

    name=C.create_unicode_buffer(128)
    require(u.GetClassNameW(a.hwnd,name,len(name)) and name.value == 'SDL_app', 'not exact native SDL HWND')
    process=k.OpenProcess(0x1000,False,a.pid)
    require(process, 'cannot verify process image')
    try:
        image,length=C.create_unicode_buffer(32768),T.DWORD(32768)
        require(k.QueryFullProcessImageNameW(process,0,image,C.byref(length)), 'cannot resolve exact image')
        actual=Path(image.value).resolve(strict=True)
        require(actual == a.exe.resolve(strict=True), 'process image path mismatch')
        require(hashlib.sha256(actual.read_bytes()).hexdigest() == a.sha256.lower(), 'process image file SHA mismatch')
    finally: k.CloseHandle(process)
    class GUI(C.Structure):
        _fields_=[('cbSize',T.DWORD),('flags',T.DWORD),('hwndActive',T.HWND),('hwndFocus',T.HWND),
                  ('hwndCapture',T.HWND),('hwndMenuOwner',T.HWND),('hwndMoveSize',T.HWND),
                  ('hwndCaret',T.HWND),('rcCaret',T.RECT)]
    u.GetGUIThreadInfo.argtypes,u.GetGUIThreadInfo.restype=[T.DWORD,C.POINTER(GUI)],T.BOOL
    g=GUI(); g.cbSize=C.sizeof(g)
    require(u.GetGUIThreadInfo(tid,C.byref(g)), 'actual GUI focus unavailable')
    rect=T.RECT(); require(u.GetClientRect(a.hwnd,C.byref(rect)), 'client geometry unavailable')
    width,height=rect.right,rect.bottom
    result: dict[str, object] = dict(scope='exact owned HWND Win32 message queue only; not battle acceptance',pid=a.pid,
                hwnd=hex(a.hwnd),desktop=a.desktop,input_desktop=human,client=[width,height],
                focused=g.hwndFocus == a.hwnd,action=a.action,exe=str(actual),sha256=a.sha256.lower())
    result.update(active_hwnd=hex(g.hwndActive or 0),foreground_hwnd=hex(u.GetForegroundWindow() or 0))
    result['focus_domain']='Win32 GUI thread only; not SDL keyboard focus or input acceptance'
    if a.action not in ('inspect','discover'):
        if a.action != 'close':
            require(g.hwndFocus == a.hwnd, 'game lacks actual private-desktop focus; no fake focus/input fallback')
        def post(message,wparam,lparam):
            require(input_name().casefold() == human.casefold(), 'input desktop changed')
            current=T.DWORD()
            require(u.GetWindowThreadProcessId(a.hwnd,C.byref(current)) == tid and current.value == a.pid, 'window identity changed')
            require(u.PostMessageW(a.hwnd,message,wparam,lparam), 'message rejected')
        if a.action == 'click':
            if a.client_xy is not None:
                x,y = a.client_xy  # exact drawable pixels, not GS coordinates
            else:
                # Exact non-wide native_video::fit contract, never internal-4x pixels.
                assert a.xy is not None
                fw,fh=width,height
                if width*3 > height*4: fw=height*4//3
                else: fh=width*3//4
                require(fw > 0 and fh > 0, 'invalid fitted viewport')
                x=(width-fw)//2 + int(a.xy[0]*fw/640)
                y=(height-fh)//2 + int(a.xy[1]*fh/448)
            require(0 <= x < min(width,32768) and 0 <= y < min(height,32768), 'click outside the verified client')
            xy=(y<<16)|x
            post(0x0201,1,xy); post(0x0202,0,xy)
            result.update(game_xy=a.xy,client_xy=[x,y],queued=['WM_LBUTTONDOWN','WM_LBUTTONUP'])
        elif a.action == 'close':
            post(0x0010,0,0);result['queued']=['WM_CLOSE']
        else:
            vk,scan,label = {'report':(0x78,0x43,'F9'), 'escape':(0x1b,0x01,'Escape'),
                             'enter':(0x0d,0x1c,'Enter'), 'space':(0x20,0x39,'Space'),
                             'p':(0x50,0x19,'P'), 'f1':(0x70,0x3b,'F1')}[a.action]
            post(0x0100,vk,1|(scan<<16))
            # Preserve a real held interval across SDL polls.
            time.sleep(0.12)
            post(0x0101,vk,1|(scan<<16)|(1<<30)|(1<<31))
            result.update(queued=[label])
    # The OS closes this helper's thread/desktop handle at process exit.
    return result


def main():
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(dest='mode',required=True)
    state=sub.add_parser('state');state.add_argument('path',type=Path)
    state.add_argument('--game-data',type=Path,help='installed game data for unchanged program pages')
    step=sub.add_parser('step')
    step.add_argument('--pid',type=int,required=True);step.add_argument('--hwnd',type=lambda s:int(s,0),default=0)
    step.add_argument('--desktop',required=True);step.add_argument('--exe',type=Path,required=True)
    step.add_argument('--sha256',required=True)
    step.add_argument('action',choices=['discover','inspect','click','report','escape','enter','space','p','f1','close'])
    points = step.add_mutually_exclusive_group()
    points.add_argument('--xy',nargs=2,type=float,metavar=('GAME_X','GAME_Y'),help='canonical 4:3 coordinate')
    points.add_argument('--client-xy',nargs=2,type=int,metavar=('CLIENT_X','CLIENT_Y'),help='exact client pixels from a matching-size render capture')
    a=p.parse_args()
    result=inspect_state(a.path,a.game_data) if a.mode == 'state' else window_step(a)
    print(json.dumps(result,ensure_ascii=False,indent=2))


if __name__ == '__main__':
    main()
