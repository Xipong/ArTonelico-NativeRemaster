"""Execute live HiP source initialization and reject every retired SDK entry."""
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT=Path(__file__).resolve().parents[3]


RETIRED = {
    'unit_0001.cpp': ((0x10694c, 0x106a0c),),
    'unit_0013.cpp': ((0x14ee60, 0x14ee84), (0x14fd2c, 0x14fda8),),
    'unit_0018.cpp': ((0x161bc0, 0x161da8),),
    'unit_008B.cpp': ((0x32d100, 0x32e770), (0x32fae0, 0x32fc18),),
    'unit_008C.cpp': ((0x330100, None),),
    'unit_008D.cpp': ((0x3340b8, 0x335e78),),
    'unit_008F.cpp': ((0x33dd00, 0x33e018), (0x33e018, 0x33e200), (0x33e340, 0x33e4c0),),
    'unit_0090.cpp': ((0x3405d0, 0x3409e8),),
}


def extract(raw,elf,out):
    from native_compilation_fixture import planned_sources
    from aot_stage import source_block as block
    import instrument_authored_effect_units as effects
    from aot_slices import unit_file
    from native_screen_plan import TEXTURE_EVICTION_RANGE, TEXTURE_TOUCH_SITES
    # Keep movie and menu callbacks independent of optional fastboot/input.
    sources = {name: (raw / name).read_text() for name in (*RETIRED, 'unit_0083.cpp')}
    changed = planned_sources(raw, elf, ('resource', 'screen'))
    changed['unit_008D.cpp'] = effects.graph_unit('unit_008D.cpp', changed['unit_008D.cpp'])
    parts={
        'original_init':block(sources['unit_0013.cpp'],0x14ef5c,0x14efe4),
        'native_init':block(changed['unit_0013.cpp'],0x14ef5c,0x14efe4),
        'original_common':block(sources['unit_008D.cpp'],0x335fb8,0x3360d0),
        'native_common':block(changed['unit_008D.cpp'],0x335fb8,0x3360d0),
        'original_wait':block(sources['unit_008F.cpp'],0x33dd00,0x33e018),
        'original_movie':block(sources['unit_0013.cpp'],0x14ce04,0x14cf30),
        'native_movie':block(changed['unit_0013.cpp'],0x14ce04,0x14cf30),
        'original_menu_exit':block(sources['unit_0083.cpp'],0x30c34c,0x30c378),
        'native_menu_exit':block(changed['unit_0083.cpp'],0x30c34c,0x30c378),
    }
    retired={}
    for name,spans in RETIRED.items():
        body=''.join(block(changed[name],lo,hi) for lo,hi in spans)
        if body:
            key='retired_'+name[5:9]
            parts[key]=body;retired[key]=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
    body=block(changed['unit_0003.cpp'],*TEXTURE_EVICTION_RANGE)
    parts['retired_texture_eviction']=body
    retired['retired_texture_eviction']=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
    # A resumed retail call may land at its original return PC. That is
    # not a second ingress into the native readiness path.
    resumes = {}
    for call, _ in TEXTURE_TOUCH_SITES:
        pc = call + 8
        source = changed[unit_file(pc)]
        label = f'{pc:08X}'
        suffix = source[source.index(f'L_{label}:\n'):]
        resumes[label] = re.split(r'^L_[0-9A-F]{8}:', suffix[1:], maxsplit=1, flags=re.M)[0]
    parts['retired_texture_resume'] = ''.join('L' + span for span in resumes.values())
    retired['retired_texture_resume'] = list(resumes)
    calls=sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,',''.join(parts.values()))))
    lines=['namespace proof {']+[f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in calls]+['}',
           'namespace extracted {using namespace ps2;using namespace proof;']
    for name,body in parts.items():
        labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
        lines += [f'void {name}(Cpu &c,unsigned pc){{[[maybe_unused]]constexpr unsigned depth=0;',
                  'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected SDK source entry");}',body,'}']
    lines += ['struct Retired {void (*run)(Cpu&,unsigned);unsigned pc;};','constexpr Retired retired[]{']
    for name,labels in retired.items():lines.extend(f'{{{name},0x{pc}u}},' for pc in labels)
    lines += ['};','}']
    out.write_text('\n'.join(lines)+'\n')
    # These are focused source excerpts. The screen stage separately verifies
    # every generated unit after all its source owners have composed.


def test_native_sdk_source_lifecycle(tmp_path):
    raw,elf=os.environ.get('AT1_GENERATED'),os.environ.get('AT1_ELF')
    if not raw or not elf:pytest.skip('requires pinned retail AT1_ELF and raw AT1_GENERATED')
    extract(Path(raw),Path(elf),tmp_path/'native_sdk_oracle.inc')
    binary=tmp_path/'native-sdk'
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
             '-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-unused-parameter','-Wno-attributes',
             '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
             '-I'+str(tmp_path),'-I'+str(ROOT/'native'),
             '-I'+str(ROOT/'upstream/runtime/runtime/include'),
             str(Path(__file__).with_name('native_sdk_retirement_cpu.cpp')),'-o',str(binary)]
    build=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([binary,elf],capture_output=True,text=True,timeout=30,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode==0 and 'PASS native SDK source lifecycle' in run.stdout,run.stdout+run.stderr
    print(run.stdout,end='')
