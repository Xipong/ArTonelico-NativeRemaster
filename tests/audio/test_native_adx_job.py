"""Production ADX decode-job acceptance using real generated caller/callee code."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import shlex
import subprocess
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_audio_units as hooks
sys.path.insert(0,str(ROOT/'tests'))
from audio_adapter_source import adapter_source, mutate_adapter
HASHES=['79fecc004e1c4b385d176e5b2f1ba26589247ef109995851a88c6fa78b41fe9d', 'b853a982ecabcb523ac0b6f258a682c79680a988b1e2ef2be89ec451abe9ff97', '91f0ec674c18c713ee239de931108250728eabe74cc8aa06f49c4e2cd73fcd4d']


def test_actual_decode_job_with_native_blocks(tmp_path):
    raw=os.environ.get('AT1_GENERATED')
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not raw or not elf.is_file():
        import pytest
        pytest.skip('actual generated code and retail ELF required')
    raw=Path(raw);out=tmp_path/'native'
    hooks.instrument(raw,out,elf,hooks.snapshot(raw,elf))
    def slice(source,start,end):
        return source[source.index(start):source.index(end,source.index(start))]
    job=slice((raw/'unit_00AB.cpp').read_text(),'L_003AC170:\n','L_003AC278:\n')
    mono=slice((raw/'unit_00AF.cpp').read_text(),'L_003BFDE8:\n','L_003BFFC8:\n')
    stereo=slice((raw/'unit_00B0.cpp').read_text(),'L_003C0390:\n','L_003C0748:\n')
    assert [hashlib.sha256(x.encode()).hexdigest() for x in (job,mono,stereo)]==HASHES
    inc=''
    for ns,folder in [('original',raw),('native',out)]:
        inc+='namespace '+ns+' {using namespace ps2;constexpr unsigned kMaxDepth=8;\n'
        inc+='void unit_00AB(Cpu&,unsigned,unsigned);void unit_00AF(Cpu&,unsigned,unsigned);void unit_00B0(Cpu&,unsigned,unsigned);\n'
        for name,entry,body in [
            ('unit_00AF','if(entry!=322)throw std::runtime_error("downmix outside this acceptance");',slice((folder/'unit_00AF.cpp').read_text(),'L_003BFDE8:\n','L_003BFFC8:\n')),
            ('unit_00B0','if(entry!=33)throw std::runtime_error("bad stereo entry");goto L_003C06D8;',slice((folder/'unit_00B0.cpp').read_text(),'L_003C0390:\n','L_003C0748:\n')),
            ('unit_00AB','if(entry==12)goto L_003AC170;if(entry!=13)throw std::runtime_error("bad job entry");goto L_003AC180;',job)]:
            body=body.replace('[[clang::musttail]]','').replace('ps2::at1_native_music::decode_adx_mono_block(c)','ps2::mono_block(c)').replace('ps2::at1_native_music::decode_adx_stereo_block(c)','ps2::stereo_block(c)')
            inc+='void '+name+'(Cpu &c,unsigned entry,[[maybe_unused]] unsigned depth){'+entry+body+'}\n'
        inc+='}\n'
    (tmp_path/'native_adx_job_aot.inc').write_text(inc)
    binary=tmp_path/'job'
    cmd=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label',
         '-I'+str(tmp_path),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
         str(ROOT/'tests/audio/native_adx_job_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(binary)]
    if os.environ.get('AT1_ADX_SANITIZE')=='1':cmd+=['-fsanitize=undefined','-fno-sanitize-recover=all']
    build=subprocess.run(cmd,capture_output=True,text=True,timeout=90)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=180)
    assert run.returncode==0,run.stdout+run.stderr
    import json
    result=json.loads(run.stdout)
    assert result['cases']==232 and result['native_mono_blocks']>0 and result['native_stereo_blocks']>0 and result['preemptions']>0
    assert result['strict_blocks']>0 and result['strict_pairs']>0
    # A plausible but wrong shared-seed handoff must fail at the real job boundary.
    source=adapter_source(ROOT)
    assert source.count('&rh.next_seed,2')==1
    mutant=tmp_path/'wrong-seed.cpp'
    mutant.write_text(source.replace('&rh.next_seed,2','&lh.next_seed,2'))
    wrong=[str(mutant) if x==str(ROOT/'native/at1_native_music.cpp') else str(tmp_path/'wrong') if x==str(binary) else x for x in cmd]
    built=subprocess.run(wrong,capture_output=True,text=True,timeout=90)
    assert built.returncode==0,built.stdout+built.stderr
    red=subprocess.run([str(tmp_path/'wrong'),str(elf)],capture_output=True,text=True,timeout=60)
    assert red.returncode==1 and 'decode job check' in red.stderr,red.stdout+red.stderr
    result['red_wrong_seed_exit']=red.returncode
    if os.environ.get('AGENT_OUT_DIR'):
        Path(os.environ['AGENT_OUT_DIR'],'native-adx-job.json').write_text(json.dumps(result)+'\n')
