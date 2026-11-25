#!/usr/bin/env python3
"""NO GAME: inspect actual SDL/Win32 cursor resources.

The default requires the historical v15 SOURCE and v16.3 SOURCE/PLAYER
archives to match. Use --current to run the checkout-built harness without
claiming archive parity. AT1_RUNTIME_ROOT overrides the checkout's runtime tree.
"""
import argparse
from pathlib import Path
import hashlib,json,os,shutil,struct,subprocess,zipfile
from PIL import Image,ImageChops,ImageDraw,ImageFont
W=Path('/home/xipong/agent-work-main');P=Path(__file__).resolve().parents[1]
def sha(data):return hashlib.sha256(data).hexdigest()
def win(p):return subprocess.check_output(['wslpath','-w',str(p.resolve())],text=True).strip()
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--current',action='store_true',help='exercise the current source harness, not historical archive parity')
    args=parser.parse_args()
    out=Path(os.environ['AGENT_OUT_DIR']);obj=Path(os.environ['AGENT_OBJ_DIR'])
    runtime=Path(os.environ.get('AT1_RUNTIME_ROOT',P/'upstream/runtime')).resolve()
    sdk=W/'toolchains/ps2-native-deps/windows-x64/sdl2';compiler=W/'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
    old=W/'builds/ArTonelicoNative/releases/desktop-ru-native-ux-v15/ArTonelico-DESKTOP-RU-NATIVE-UX-v15-SOURCE.zip'
    release=W/'builds/ArTonelicoNative/releases/native-remaster-v16.3'
    report={'scope':'NO GAME; real native cursor resources from selected sources, not physical cursor/input-desktop capture','status':'started','assets':{},'input_desktop_switched':False,'production_changes':False}
    report['mode']='current_sources' if args.current else 'legacy_v15_v16_3_archives'
    report['archive_binding']='not_requested' if args.current else 'unverified'
    report['runtime_root']=str(runtime)
    sources=[P/'tests/native_cursor_resource_win32.cpp',Path(__file__),runtime/'host/at1_cursor.hpp',sdk/'bin/SDL2.dll']
    report['source_hashes']={str(p):sha(p.read_bytes()) for p in sources}
    status=1
    try:
        assets={name:(P/'assets/cursors'/name).read_bytes() for name in
                ('at1-crystal.svg','at1-crystal-32.rgba','at1-crystal-48.rgba','at1-crystal-64.rgba')}
        for name,b in assets.items():report['assets'][name]={'sha256':sha(b),'bytes':len(b)}
        if not args.current:
            with zipfile.ZipFile(old) as baseline,zipfile.ZipFile(release/'ArTonelico-NativeRemaster-v16.3-SOURCE.zip') as source,zipfile.ZipFile(release/'ArTonelico-NativeRemaster-v16.3-PLAYER.zip') as player:
                if source.read('upstream/runtime/host/at1_cursor.hpp')!=sources[2].read_bytes():
                    raise ValueError('runtime cursor header is not shipped SOURCE')
                if player.read('SDL2.dll')!=sources[3].read_bytes():
                    raise ValueError('SDK SDL DLL is not shipped DLL')
                for name,b in assets.items():
                    path='assets/cursors/'+name
                    if baseline.read(path)!=b or source.read(path)!=b:raise ValueError('original artwork drift')
                    item=report['assets'][name];item.update(v15_source_byte_equal=True,v16_3_source_byte_equal=True)
                    if name.endswith('.rgba'):
                        if player.read(path)!=b:raise ValueError('shipped PLAYER cursor drift')
                        item['v16_3_player_byte_equal']=True
            report['archive_binding']='passed'
        shutil.copytree(P/'assets/cursors',out/'assets/cursors');shutil.copy2(sdk/'bin/SDL2.dll',obj/'SDL2.dll')
        exe=obj/'cursor-resource.exe';env=os.environ.copy();env['TEMP']=env['TMP']=win(obj)
        env['WSLENV']=':'.join([v for v in env.get('WSLENV','').split(':') if v and v.split('/')[0] not in ('TEMP','TMP')]+['TEMP','TMP'])
        command=[str(compiler),'-std=c++20','-O2','-static','-municode','-DSDL_MAIN_HANDLED','-Wall','-Wextra','-Werror','-I'+win(runtime/'host'),'-I'+win(runtime/'runtime/include'),'-I'+win(sdk/'include/SDL2'),win(P/'tests/native_cursor_resource_win32.cpp'),'-L'+win(sdk/'lib'),'-lSDL2.dll','-luser32','-lgdi32','-o',win(exe)]
        q=subprocess.run(command,env=env,capture_output=True,text=True,timeout=180);(out/'compile.log').write_text(q.stdout+q.stderr);assert q.returncode==0,'native compiler failed; see compile.log'
        exe.chmod(0o755);q=subprocess.run([str(exe),win(out)],env=env,capture_output=True,text=True,timeout=45);(out/'native-driver.log').write_text(q.stdout+q.stderr)
        native=out/'native-cursor.json'
        if native.is_file():report['native']=json.loads(native.read_text())
        assert q.returncode==0 and report.get('native',{}).get('status')=='passed','actual native resource probe failed'
        report['pixel_comparison']={}
        for n in (32,48,64):
            raw=(P/f'assets/cursors/at1-crystal-{n}.rgba').read_bytes();assert raw[:8]==b'AT1CUR01';size,hx,hy=struct.unpack_from('<III',raw,8);assert size==n
            art=Image.frombytes('RGBA',(n,n),raw[20:])
            for label,bg in [('dark','#192331'),('light','#e9edf2')]:
                image=Image.open(out/f'native-{n}-{label}.bmp').convert('RGB');assert image.size==(n,n)
                expected=Image.alpha_composite(Image.new('RGBA',(n,n),bg),art).convert('RGB')
                difference=ImageChops.difference(image,expected);delta=max(high for low,high in difference.getextrema())
                report['pixel_comparison'][f'{n}-{label}']={'max_channel_delta':delta,'size':[n,n],'native_png_sha256':None}
                assert delta<=2,'native cursor differs from original artwork beyond alpha rounding'
                image.save(out/f'native-{n}-{label}.png');report['pixel_comparison'][f'{n}-{label}']['native_png_sha256']=sha((out/f'native-{n}-{label}.png').read_bytes())
        font=ImageFont.truetype('DejaVuSans.ttf',15);small=ImageFont.truetype('DejaVuSans.ttf',12)
        sheet=Image.new('RGB',(960,500),'#131b27');d=ImageDraw.Draw(sheet)
        d.text((16,12),'Original artwork: actual SDL -> Win32 HCURSOR resources',font=font,fill='white')
        for col,n in enumerate((32,48,64)):
            x=col*320;d.text((x+16,47),f'{n} x {n} px / hotspot {round(3*n/48)}',font=font,fill='#c5d8ef')
            d.text((x+16,75),'Native 1x, dark + light background',font=small,fill='#aebcd0')
            for i,label in enumerate(('dark','light')):sheet.paste(Image.open(out/f'native-{n}-{label}.png'),(x+24+i*112,104))
            d.text((x+16,180),'Same native pixels, 4x nearest zoom',font=small,fill='#aebcd0')
            image=Image.open(out/f'native-{n}-dark.png');sheet.paste(image.resize((n*4,n*4),Image.Resampling.NEAREST),(x+16,207))
        d.text((16,478),'Resource capture only: no game launch, no human desktop switch, no artwork redraw.',font=small,fill='#aebcd0');sheet.save(out/'cursor-native-proof.png')
        report['observed_low_resolution_at_96dpi']=[row for row in report['native']['windows'] if row['effective_dpi']==96 and row['logical_height']<=900]
        assert report['observed_low_resolution_at_96dpi'],'no real low-resolution96DPI window observed'
        assert all(row['native_size']==[48,48] for row in report['observed_low_resolution_at_96dpi'])
        report['linear_factor_vs_32']=48/32
        assert all(sha(p.read_bytes())==report['source_hashes'][str(p)] for p in sources),'source drift during probe'
        report['status']='passed';status=0
    except Exception as exc:report['status']='failed';report['error']=str(exc)
    (out/'cursor-proof.json').write_text(json.dumps(report,indent=2)+'\n')
    with zipfile.ZipFile(out/'cursor-proof.zip','w',zipfile.ZIP_DEFLATED) as z:
        for name in ('cursor-proof.json','native-cursor.json','compile.log','native-driver.log','cursor-native-proof.png'):
            if (out/name).is_file():z.write(out/name,name)
        for image in sorted(out.glob('native-*.png')):z.write(image,image.name)
        for source in sources[:3]:z.write(source,'source/'+source.name)
    print(json.dumps({'status':report['status'],'mode':report['mode'],'archive_binding':report['archive_binding'],'error':report.get('error'),'native':report.get('native'),'pixel_comparison':report.get('pixel_comparison'),'all_original_assets_equal':None if args.current else report['archive_binding']=='passed'},indent=2))
    return status
if __name__=='__main__':raise SystemExit(main())
