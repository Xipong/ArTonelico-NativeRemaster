#!/usr/bin/env python3
"""NO GAME: Win32/SDL native input/cursor -> original AOT menu/prompt source draws."""
from pathlib import Path
import os,sys,json,shutil,struct,subprocess
from PIL import Image,ImageDraw
P=Path(__file__).resolve().parents[1]
R=P/'upstream/runtime'
sys.path.insert(0,str(P/'tools'))
from windows_toolchain import SDK_ROOT, require_compiler
def win(p):return subprocess.check_output(['wslpath','-w',str(p.resolve())],text=True).strip()
def run(args,**kwargs):
    result=subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=240,**kwargs)
    if result.returncode:raise RuntimeError(f'{result.returncode}: {result.stdout} {result.stderr}')
    return result

def preview(folder):
    names=['enter','ps-cross','ps-circle','xbox-a','xbox-b','custom-q']
    out=Image.new('RGB',(600,160),'#192331');d=ImageDraw.Draw(out)
    for i,name in enumerate(names):
        data=(folder/(name+'.screen-spans')).read_bytes()
        d.text((i*100+6,12),name,fill='white')
        for x0,y0,z0,color0,x1,y1,z1,color1 in struct.iter_unpack('<8I',data):
            assert z0==z1 and color0==color1
            x0/=16;y0/=16;x1/=16;y1/=16
            d.rectangle((i*100+10+x0*4,35+y0*4,i*100+10+x1*4-1,35+y1*4-1),fill='white')
    out.save(folder.parent/'prompt-preview.png')

def main():
    out=Path(os.environ['AGENT_OUT_DIR']);packets=out/'prompt-spans';packets.mkdir()
    receipt={'scope':'NO GAME SDL private desktop + real AOT slices, NOT actual GS/game acceptance','status':'started'}
    try:
        sdk=SDK_ROOT/'ps2-native-deps/windows-x64/sdl2';compiler=require_compiler()
        subprocess.run(['cmake', f'-DAT1_CURSOR_ASSETS={P / "assets/cursors"}',
                        f'-DAT1_CURSOR_HEADER={out / "at1_cursor_art.hpp"}', '-P',
                        R/'cmake/embed-cursors.cmake'], check=True)
        shutil.copy2(sdk/'bin/SDL2.dll',out/'SDL2.dll')
        env=os.environ.copy();env['TEMP']=env['TMP']=win(Path(os.environ['AGENT_RUN_DIR']))
        env['WSLENV']=':'.join([s for s in env.get('WSLENV','').split(':') if s and s.split('/')[0] not in ('TEMP','TMP')]+['TEMP','TMP'])
        flags=['-std=c++20','-O2','-static','-municode','-DSDL_MAIN_HANDLED','-Wall','-Wextra','-Werror','-ffunction-sections','-fdata-sections',
               '-I'+win(P/'native'),'-I'+win(R/'host'),'-I'+win(out),'-I'+win(R/'runtime/include'),
               '-I'+win(R/'engine/include'),'-I'+win(sdk/'include/SDL2')]
        exe=out/'pc-input.exe'
        run([compiler,*flags,win(P/'tests/pc_input_prompts_win32.cpp'),win(R/'host/keymap.cpp'),win(P/'native/at1_input_prompts.cpp'),'-L'+win(sdk/'lib'),'-lSDL2.dll','-luser32','-Wl,--gc-sections','-o',win(exe)],env=env)
        exe.chmod(0o755);run([exe,win(out/'pc-native.json')],env=env)
        receipt['native']=json.loads((out/'pc-native.json').read_text())
        env=os.environ.copy();env['AT1_INPUT_MASKS']=str(out/'consequence-masks.bin');env['AT1_PROMPT_SPANS']=str(packets)
        result=run([sys.executable,'-m','unittest','discover','-s','tests','-p','test_native_ui_text.py','-v'],cwd=P,env=env)
        (out/'aot-result.txt').write_text(result.stdout+result.stderr);receipt['aot']='passed'
        preview(packets)
        receipt['status']='passed'
    except Exception as e:
        receipt['status']='failed';receipt['error']=str(e)
        if (out/'pc-native.json').exists():receipt['native']=json.loads((out/'pc-native.json').read_text())
    (out/'pc-input-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps({'status':receipt['status'],'native_checks':receipt.get('native',{}).get('checks'),
        'aot':receipt.get('aot'),'error':receipt.get('error')}))
    return receipt['status']!='passed'
if __name__=='__main__':raise SystemExit(main())
