#!/usr/bin/env python3
"""NO GAME: Win32/SDL native input/cursor -> original AOT menu/prompt packets."""
from pathlib import Path
import argparse
import os,sys,json,hashlib,shutil,struct,subprocess,re
from PIL import Image,ImageDraw
WS=Path('/home/xipong/agent-work-main')
P=Path(__file__).resolve().parents[1]
R=P/'upstream/runtime'
def win(p):return subprocess.check_output(['wslpath','-w',str(p.resolve())],text=True).strip()
def run(args,**kwargs):
    result=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=240,**kwargs)
    if result.returncode:raise RuntimeError(f'{result.returncode}: {result.stdout} {result.stderr}')
    return result

def preview(folder):
    names=['enter','ps-cross','ps-circle','xbox-a','xbox-b','custom-q']
    out=Image.new('RGB',(600,160),'#192331');d=ImageDraw.Draw(out)
    for i,name in enumerate(names):
        data=(folder/(name+'.gif-packet')).read_bytes();words=struct.unpack('<'+'Q'*(len(data)//8),data)
        loops=words[0]&0x7fff
        assert (words[0]>>58)&3==1 and words[1]==0x5510
        d.text((i*100+6,12),name,fill='white')
        for n in range(loops):
            prim,color,xy0,xy1=words[2+4*n:6+4*n]
            assert prim==0x146
            x0=(xy0&0xffff)/16;y0=((xy0>>16)&0xffff)/16
            x1=(xy1&0xffff)/16;y1=((xy1>>16)&0xffff)/16
            d.rectangle((i*100+10+x0*4,35+y0*4,i*100+10+x1*4-1,35+y1*4-1),fill='white')
    out.save(folder.parent/'prompt-preview.png')

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--presentation-only',action='store_true',help='rerun changed host boundary/parser without repeating unchanged cursor/AOT lanes')
    options=parser.parse_args()
    out=Path(os.environ['AGENT_OUT_DIR']);packets=out/'prompt-packets';packets.mkdir()
    receipt={'scope':'NO GAME SDL private desktop + real AOT slices, NOT actual GS/game acceptance','status':'started'}
    if options.presentation_only:receipt['scope']='NO GAME presentation boundary/parser and complete window syntax only; cursor/AOT not rerun'
    files=[R/'host/window.cpp',R/'host/presentation.hpp',R/'host/desktop_input.hpp',R/'host/desktop_pointer.hpp',
           R/'host/native_snapshot.hpp',R/'host/keymap.hpp',R/'host/keymap.cpp',R/'host/quickmenu.hpp',R/'host/stretch.hpp',
           R/'runtime/include/ps2/system.hpp',R/'runtime/include/ps2/native_video.hpp',R/'runtime/include/ps2/native_pointer.hpp',
           P/'tests/host_presentation_win32.cpp',P/'tests/desktop_input_win32.cpp',Path(__file__)]
    if not options.presentation_only:
        files += [P/'native/at1_input_prompts.cpp',P/'native/at1_input_prompts.hpp',P/'native/at1_ui_text.cpp',P/'native/at1_ui_text.hpp',
                  P/'tools/instrument_ui_text_units.py',R/'host/at1_host_input.hpp',R/'host/at1_cursor.hpp',
                  P/'tests/pc_input_prompts_win32.cpp',P/'tests/native_input_prompt_checks.hpp']
        files += sorted((P/'assets/cursors').glob('*'))
    if '#include "at1_window_ui.hpp"' in (R/'host/desktop_input.hpp').read_text():
        for header in ('at1_window_ui.hpp','at1_native_ui.hpp','at1_ui_coordinates.hpp'):
            files += [P/'native'/header,R/'runtime/include'/header]
    receipt['source_hashes']={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
    try:
        sdk=WS/'toolchains/ps2-native-deps/windows-x64/sdl2';compiler=WS/'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        shutil.copytree(P/'assets/cursors',out/'assets/cursors');shutil.copy2(sdk/'bin/SDL2.dll',out/'SDL2.dll')
        env=os.environ.copy();env['TEMP']=env['TMP']=win(Path(os.environ['AGENT_RUN_DIR']))
        env['PS2_FRAME_LOG']=''  # production window.cpp has an opt-in static logger; fixture must never inherit a user path
        env['WSLENV']=':'.join([s for s in env.get('WSLENV','').split(':') if s and s.split('/')[0] not in ('TEMP','TMP','PS2_FRAME_LOG')]+['TEMP','TMP','PS2_FRAME_LOG'])
        flags=['-std=c++20','-O2','-static','-municode','-DSDL_MAIN_HANDLED','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
               '-I'+win(P/'native'),'-I'+win(R/'host'),'-I'+win(R/'runtime/include'),'-I'+win(sdk/'include/SDL2')]
        if not options.presentation_only:
            exe=out/'pc-input.exe'
            run([compiler,*flags,win(P/'tests/pc_input_prompts_win32.cpp'),win(R/'host/keymap.cpp'),win(P/'native/at1_input_prompts.cpp'),'-L'+win(sdk/'lib'),'-lSDL2.dll','-luser32','-Wl,--gc-sections','-o',win(exe)],env=env)
            exe.chmod(0o755);run([exe,win(out/'pc-native.json')],env=env)
            receipt['native']=json.loads((out/'pc-native.json').read_text())
        present=out/'host-presentation.exe'
        source=(R/'host/window.cpp').read_text()
        from test_host_presentation import motion_slice
        slices=[motion_slice(source)]
        for name in ['refresh_title','menu_show_again','service_gpu_presentation','capture_holds_source','presentation_wait_timeout','queued_ms','process_cpu_seconds','resident_mb','show_speed']:
            match=re.search(r'^(?:void|bool|double|int) '+name+r'\([^\n]*\) \{',source,re.M)
            if not match:raise RuntimeError('missing exact window boundary function: '+name)
            start=match.start();opening=match.end()-1;depth=0
            # Ignore braces in comments/literals; preserve every source byte.
            for token in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\x27(?:\\.|[^\x27\\])*\x27|[{}]',source[opening:],re.S):
                if token[0]=='{':depth+=1
                elif token[0]=='}':
                    depth-=1
                    if not depth:
                        slices.append(source[start:opening+token.end()]);break
            else:raise RuntimeError('unclosed function slice: '+name)
        generated='\n\n'.join(slices)+'\n'
        (out/'window_boundary_slice.hpp').write_text(generated)
        receipt['window_boundary_slice_sha256']=hashlib.sha256(generated.encode()).hexdigest()
        run([compiler,*flags,'-DPS2_GPU','-I'+win(out),'-I'+win(R/'runtime/src'),win(P/'tests/host_presentation_win32.cpp'),win(R/'host/keymap.cpp'),'-L'+win(sdk/'lib'),'-lSDL2.dll','-luser32','-lpsapi','-Wl,--gc-sections','-o',win(present)],env=env)
        present.chmod(0o755);run([present,win(out/'host-presentation.json')],env=env)
        receipt['presentation']=json.loads((out/'host-presentation.json').read_text())
        # The shipping window has a single WGPU presentation owner.
        run([compiler,*flags,'-DPS2_GPU','-fsyntax-only',win(R/'host/window.cpp')],env=env)
        receipt['window_gpu_syntax']='passed'
        if not options.presentation_only:
            env=os.environ.copy();env['AT1_INPUT_MASKS']=str(out/'consequence-masks.bin');env['AT1_PROMPT_PACKETS']=str(packets)
            result=run([sys.executable,'-m','unittest','discover','-s','tests','-p','test_native_ui_text.py','-v'],cwd=P,env=env)
            (out/'aot-result.txt').write_text(result.stdout+result.stderr);receipt['aot']='passed'
            preview(packets)
        else:receipt['aot']='not-run'
        if any(hashlib.sha256(p.read_bytes()).hexdigest()!=receipt['source_hashes'][str(p)] for p in files):raise RuntimeError('owned source drift during acceptance')
        receipt['status']='passed'
    except Exception as e:
        receipt['status']='failed';receipt['error']=str(e)
        if (out/'pc-native.json').exists():receipt['native']=json.loads((out/'pc-native.json').read_text())
        if (out/'host-presentation.json').exists():receipt['presentation']=json.loads((out/'host-presentation.json').read_text())
    (out/'pc-input-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps({'status':receipt['status'],'native_checks':receipt.get('native',{}).get('checks'),
        'presentation_checks':receipt.get('presentation',{}).get('checks'),'measurements':receipt.get('presentation',{}).get('measurements'),
        'window_gpu_syntax':receipt.get('window_gpu_syntax'),'aot':receipt.get('aot'),'error':receipt.get('error')}))
    return receipt['status']!='passed'
if __name__=='__main__':raise SystemExit(main())
