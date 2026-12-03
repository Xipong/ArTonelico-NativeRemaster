#!/usr/bin/env python3
"""CPU-only original bounded ADX/ABI/tracer acceptance with explicit retail inputs.

No SDL, game, GPU, audio device, desktop, user config/save or soundtrack export.
Set AGENT_OUT_DIR to an empty work directory. Supply AT1_GENERATED, AT1_ELF and
AT1_INPUT_MANIFEST, or AT1_PRIVATE_ROOT with generated/retail-2f0a3fe2-text-ascii
and retail-files. The manifest identifies the source disc image to read.
The host oracle requires clang++, g++, FFmpeg and NumPy. Windows additionally
requires AT1_WINDOWS_CXX/AT1_SDK_ROOT and AT1_WINDOWS_PYTHON or python.exe on PATH.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
P = Path(__file__).resolve().parents[1]
R = P/'upstream/runtime'
from retail_test_inputs import private_path
G = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
MANIFEST = private_path('retail-files/input-manifest.json', 'AT1_INPUT_MANIFEST')
sys.path.insert(0, str(P/'tools'))
import instrument_audio_units as hooks
from windows_toolchain import require_compiler, windows_env, winpath as wp


def sha(b):
    return hashlib.sha256(b).hexdigest()


def run(argv, evidence, *, env=None):
    p = subprocess.run([str(x) for x in argv], env=env, capture_output=True, text=True, timeout=180)
    evidence.append({'argv': [str(x) for x in argv], 'exit': p.returncode,
                     'stdout': p.stdout[-10000:], 'stderr': p.stderr[-10000:]})
    if p.returncode:
        raise AssertionError(str(argv)+'\n'+p.stdout+p.stderr)
    return p.stdout


def original_member():
    manifest = json.loads(MANIFEST.read_text())
    image = Path(manifest['source']['path'])
    before = (image.stat().st_size, image.stat().st_mtime_ns)
    ent = next(x for x in manifest['inventory'] if x['path']=='SOUND/STREAM/STREAM.AFS')
    base = ent['sector']*2048
    with image.open('rb') as f:
        f.seek(base); h=f.read(8)
        assert h==b'AFS\0'+struct.pack('<I',121)
        table=f.read(121*8+8)
        no,ns=struct.unpack_from('<II',table,121*8)
        assert ns==121*48 and no+ns<=ent['size']
        f.seek(base+no); names=f.read(ns)
        # The smallest looping original track, retaining the whole authored
        # intro/end, so a real loop boundary is tested without synthetic seek.
        ordinal=17
        offset,length=struct.unpack_from('<II',table,ordinal*8)
        assert offset+length<=ent['size'] and length<=8<<20
        f.seek(base+offset); data=f.read(length)
    assert before==(image.stat().st_size,image.stat().st_mtime_ns)
    return data, {'archive': ent['path'], 'archive_id': 0, 'ordinal': ordinal,
                  'name': names[ordinal*48:ordinal*48+32].split(b'\0')[0].decode(),
                  'member_offset': offset, 'bytes': length, 'sha256': sha(data),
                  'source_size_mtime_unchanged': True,
                  'whole_iso_sha_not_rehashed': manifest['source']['sha256']}


def reference(data, scale_bias, rounded, history):
    import numpy as np
    start=struct.unpack_from('>H',data,2)[0]+4
    samples=struct.unpack_from('>I',data,12)[0]
    cutoff=struct.unpack_from('>H',data,16)[0]
    a=math.sqrt(2)-math.cos(2*math.pi*cutoff/48000)
    b=math.sqrt(2)-1
    c=(a-math.sqrt((a+b)*(a-b)))/b
    q=round if rounded else int
    coeff=(q(c*8192),q(-c*c*4096))
    out=np.empty(((samples+31)//32*32,2),dtype='<i2')
    for ch in range(2):
        h1,h2=struct.unpack_from('>hh',data,24+ch*4) if history else (0,0)
        at=0
        for off in range(start+ch*18,start+((samples+31)//32)*36,36):
            scale=struct.unpack_from('>H',data,off)[0]+scale_bias
            assert scale<32769
            for packed in data[off+2:off+18]:
                for code in (packed>>4,packed&15):
                    delta=code if code<8 else code-16
                    v=max(-32768,min(32767,delta*scale+(coeff[0]*h1+coeff[1]*h2)//4096))
                    out[at,ch]=v; h2,h1=h1,v; at+=1
    return out[:samples], coeff


def instrumentation(out, evidence):
    binding=hooks.snapshot(G, ELF)
    dest=out/'generated'
    receipt=hooks.instrument(G,dest,ELF,binding)
    assert len(receipt['hooks'])==38
    assert hooks.inventory(G)==binding['files']
    changed={n for n in binding['files'] if receipt['files'][n]!=binding['files'][n]}
    assert changed=={'unit_0012.cpp','unit_00A6.cpp','unit_00A8.cpp','unit_00A9.cpp','unit_00AA.cpp','unit_00AF.cpp','unit_00B0.cpp'}
    for n in changed:
        before=(G/n).read_text(); after=(dest/n).read_text()
        if n == hooks.MONO_OWNER:
            assert after == hooks.instrument_mono('#include "at1_native_music.hpp"\n' + before)
            continue
        restored=re.sub(r'^    ps2::at1_native_music::(?:observe|replacement_observe)\(c, 0x[0-9A-F]{8}u\);\n','',after,flags=re.M)
        restored=re.sub(r'^    if \(ps2::at1_native_music::loop_capture_enabled\) ps2::at1_native_music::loop_capture_observe\(c, 0x[0-9A-F]{8}u\);\n','',restored,flags=re.M)
        restored=restored.replace('    if (ps2::at1_native_music::decode_adx_pair(c)) goto L_003BFF68;\n','')
        restored=restored.replace('    if (ps2::at1_native_music::decode_adx_stereo_pair(c)) goto L_003C0658;\n','')
        restored=restored.replace('    if (ps2::at1_native_music::decode_adx_mono_block(c)) goto AT1_ADX_MONO_BLOCK_DONE;\n','').replace('AT1_ADX_MONO_BLOCK_DONE:\n','')
        restored=restored.replace('    if (ps2::at1_native_music::decode_adx_stereo_block(c)) goto AT1_ADX_STEREO_BLOCK_DONE;\n','').replace('AT1_ADX_STEREO_BLOCK_DONE:\n','')
        restored=restored.replace('#include "at1_native_music.hpp"\n','',1)
        assert restored==before
    try:
        hooks.instrument(G,dest,ELF,binding)
        raise AssertionError('existing output accepted')
    except ValueError:
        pass
    bad=dict(binding); bad['elf_sha256']='0'*64
    try:
        hooks.instrument(G,out/'bad-generated',ELF,bad)
        raise AssertionError('drift accepted')
    except ValueError:
        pass
    # Compile every actually transformed unit with its real production includes;
    # never compile a fake replacement of the producer just to get GREEN.
    for n in sorted(changed):
        run(['clang++','-std=c++20','-Wno-unknown-attributes','-fsyntax-only','-I'+str(R/'runtime/include'),
             '-I'+str(P/'native'),'-I'+str(dest),dest/n],evidence)
    return {'hooks': receipt['hooks'], 'input_elf_sha256': binding['elf_sha256'],
            'input_changed_units': {n: binding['files'][n] for n in sorted(changed)},
            'output_changed_units': {n: receipt['files'][n] for n in sorted(changed)},
            'original_instruction_restoration_exact': True}, dest


def aot_execution(out, dest, evidence):
    results=[]
    for label, folder in [('original', G), ('instrumented', dest)]:
        work=out/('aot-'+label); work.mkdir()
        snippets=['#pragma once\n']
        for unit, start, end, entry_pc, macro in [
            ('unit_0012',0x14822C,0x148348,0x1482D0,'PLAY'),
            ('unit_00A9',0x3A7A58,0x3A7AC0,0x3A7A58,'STAT')]:
            if macro == 'PLAY' and label == 'instrumented':
                # The retail controller remains the reference for the tracer.
                # The production archive owner has a separate PCM differential.
                text=(G/(unit+'.cpp')).read_text().replace('L_001482D0:\n',
                    'L_001482D0:\n    ps2::at1_native_music::observe(c, 0x001482D0u);\n',1)
            else:
                text=(folder/(unit+'.cpp')).read_text()
            cases=[(int(n),int(pc,16)) for n,pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});',text)
                   if start<=int(pc,16)<end]
            entry=next(n for n,pc in cases if pc==entry_pc)
            body=text.split(f'L_{start:08X}:\n',1)[1].split(f'L_{end:08X}:\n',1)[0]
            snippets += [f'#define NATIVE_MUSIC_{macro}_ENTRY {entry}u\n',
                f'namespace gen {{ void {unit}(ps2::Cpu &c,std::uint32_t entry,std::uint32_t depth) {{ using namespace ps2; switch(entry) {{\n',
                ''.join(f'case {n}u: goto L_{pc:08X};\n' for n,pc in cases),
                'default: throw std::runtime_error("slice bad entry"); }\n',f'L_{start:08X}:\n',body,'} }\n']
        (work/'native_music_aot_slices.hpp').write_text(''.join(snippets))
        run(['clang++','-std=c++20','-O2','-I'+str(R/'runtime/include'),'-I'+str(P/'native'),
             '-I'+str(G),'-I'+str(work),P/'tests/native_music_aot.cpp',P/'native/at1_native_music.cpp',
             '-o',work/'aot'],evidence)
        results.append(json.loads(run([work/'aot',ELF],evidence)))
    a,b=results
    assert a['starts']==b['starts']==3 and a['events']==0 and b['events']==11 and b['dropped']==0
    assert a['cpu_digest']==b['cpu_digest'] and a['ram_digest']==b['ram_digest']
    return {'original':a,'instrumented':b,'exact_cpu_ram_invariance':True,
            'scope':'retail play/slot-selection tracer reference and shared CRI GetStat; external ADXT_StartAfs/server/lock spies'}


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--skip-windows', action='store_true',
                        help='run the host oracles and explicitly skip the Windows PCM comparison')
    args=parser.parse_args(argv)
    for name,path,directory in [('AT1_GENERATED',G,True),('AT1_ELF',ELF,False),
                               ('AT1_INPUT_MANIFEST',MANIFEST,False)]:
        if path is None or not (path.is_dir() if directory else path.is_file()):
            parser.error(f'{name} is unavailable; set it explicitly or configure AT1_PRIVATE_ROOT')
    output=os.environ.get('AGENT_OUT_DIR')
    if not output or not Path(output).is_dir():
        parser.error('AGENT_OUT_DIR must name an existing empty work directory')
    out=Path(output).resolve()
    if any(out.iterdir()):
        parser.error('AGENT_OUT_DIR must be empty; this gate writes private fixture and PCM data')
    for name in ('clang++','g++','ffmpeg'):
        if not shutil.which(name):
            parser.error(f'{name} must be available on PATH')
    win=None
    windows_python=None
    if not args.skip_windows:
        try:
            win=require_compiler()
        except RuntimeError as error:
            parser.error(str(error))
        windows_python=os.environ.get('AT1_WINDOWS_PYTHON') or shutil.which('python.exe')
        if not windows_python or not (Path(windows_python).is_file() or shutil.which(windows_python)):
            parser.error('Windows Python is unavailable; set AT1_WINDOWS_PYTHON or put python.exe on PATH')
    report={'scope':'CPU only; no live game/device or active music routing', 'commands':[]}
    bound=[P/'tests/native_music_cpu.cpp',P/'tests/native_music_aot.cpp',R/'runtime/src/iop/native_adx.cpp',
           R/'runtime/src/iop/native_adx.hpp',P/'native/at1_native_music.cpp',P/'native/at1_native_music.hpp',
           P/'tools/instrument_audio_units.py',P/'tools/instrument_text_units.py',Path(__file__).resolve()]
    report['bound_sources']={str(p.relative_to(P)):sha(p.read_bytes()) for p in bound}
    try:
        data,report['fixture']=original_member()
        fixture=out/'original.adx'; fixture.write_bytes(data)
        sources=[P/'tests/native_music_cpu.cpp',R/'runtime/src/iop/native_adx.cpp',P/'native/at1_native_music.cpp']
        flags=['-std=c++20','-O2','-Wall','-Wextra','-Werror','-I'+str(R/'runtime/include'),
               '-I'+str(R/'runtime/src/iop'),'-I'+str(P/'native')]
        for compiler,extra,name in [('clang++',[],'clang'),('g++',['-fsanitize=undefined','-fno-sanitize-recover=all'],'ubsan')]:
            exe=out/name
            run([compiler,*flags,*extra,*sources,'-o',exe],report['commands'])
            text=run([exe,fixture,out/(name+'.pcm')],report['commands'])
            report[name]=json.loads(text)
            trace=json.loads((out/(name+'.pcm.trace.json')).read_text())
            assert trace['observed']==1 and trace['dropped']==0 and trace['capacity']==2048
            event=trace['events'][0]
            assert event['pc']==0x3A7E0C and event['time_outputs']==[12345,48000]
            assert len(event['game_handles'][0]['raw_hex'])==400
            assert event['argument_handle']['address']==0x20000
        report['trace_json_roundtrip']='passed on clang/UBSan; exact handle/time fields and bounded metadata'
        assert (out/'clang.pcm').read_bytes()==(out/'ubsan.pcm').read_bytes()
        import numpy as np
        native=np.frombuffer((out/'clang.pcm').read_bytes(),dtype='<i2').reshape(-1,2)
        cri,coefs=reference(data,1,False,True)
        assert np.array_equal(native,cri), 'CRI-format integer reference mismatch'
        report['cri_integer_reference']={'exact':True,'coefficients':coefs,'frames':len(native)}
        run(['ffmpeg','-version'],report['commands'])
        run(['ffmpeg','-v','error','-nostdin','-i',fixture,'-c:a','pcm_s16le','-f','s16le',out/'ffmpeg.pcm'],report['commands'])
        ff_all=np.frombuffer((out/'ffmpeg.pcm').read_bytes(),dtype='<i2').reshape(-1,2)
        ff=ff_all[:len(native)]
        ffref,ffcoef=reference(data,0,True,False)
        assert len(ff)==len(native) and np.array_equal(ff,ffref), 'ffmpeg arithmetic reference mismatch'
        diff=native.astype(np.float64)-ff.astype(np.float64)
        rms=float(np.sqrt(np.mean(diff*diff)))
        report['ffmpeg_original_comparison']={'frames':len(ff),'raw_ffmpeg_frames':len(ff_all),
            'ffmpeg_block_padding_trimmed_frames':len(ff_all)-len(ff), 'reference_arithmetic_exact':True,
            'native_bit_exact':bool(np.array_equal(ff,native)),'max_abs_delta':float(np.max(np.abs(diff))),
            'rms_delta_s16':rms, 'snr_db':float(20*math.log10(np.sqrt(np.mean(ff.astype(float)**2))/rms)),
            'ffmpeg_coefficients':ffcoef,'reason':'validated FFmpeg scale versus CRI scale+1, rounded vs truncated coefficient; no source asset modified'}
        report['instrumentation'],dest=instrumentation(out,report['commands'])
        report['aot_execution']=aot_execution(out,dest,report['commands'])
        if args.skip_windows:
            report['windows']={'status':'skipped','reason':'--skip-windows requested'}
        else:
            exe=out/'music-cpu.exe'
            winflags=['-std=c++20','-O2','-static','-Wall','-Wextra','-Werror',
                      '-I'+wp(R/'runtime/include'),'-I'+wp(R/'runtime/src/iop'),'-I'+wp(P/'native')]
            env=windows_env(out)
            run([win,*winflags,*[wp(p) for p in sources],'-o',wp(exe)],report['commands'],env=env)
            code='import subprocess,sys; p=subprocess.run(sys.argv[1:],capture_output=True,text=True,creationflags=0x08000000); print(p.stdout,end=""); print(p.stderr,end="",file=sys.stderr); sys.exit(p.returncode)'
            text=run([windows_python,'-B','-c',code,
                      wp(exe),wp(fixture),wp(out/'windows.pcm')],report['commands'],env=env)
            report['windows']=json.loads(text)
            assert (out/'windows.pcm').read_bytes()==(out/'clang.pcm').read_bytes()
        assert report['bound_sources']=={str(p.relative_to(P)):sha(p.read_bytes()) for p in bound}, 'source drift during acceptance'
        report['source_drift_checked']=True
        report['status']='passed'
    except BaseException as e:
        report['status']='failed'; report['error']=repr(e)
        raise
    finally:
        (out/'evidence.json').write_text(json.dumps(report,indent=2)+'\n')
        print(json.dumps({k:v for k,v in report.items() if k not in ('commands','bound_sources','instrumentation')},indent=2))


if __name__=='__main__':
    main()

