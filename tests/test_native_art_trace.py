"""Bounded read-only inspection uses accepted native geometry and source parts."""
from pathlib import Path
import json
import os
import shlex
import subprocess
import sys

P=Path(__file__).resolve().parents[1]


def test_native_art_trace(tmp_path):
    source=tmp_path/'trace.cpp';binary=tmp_path/'trace'
    source.write_text(r'''
#include "at1_art_trace.hpp"
#include <cstring>
#include <iostream>
namespace ps2 {alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};}
int main(int argc,char **argv){
    if(argc!=2)return 1;
    using namespace ps2;Cpu c{};
    c.r[29].w[0]=0x100000;c.r[19].w[0]=0x110000;c.r[20].w[0]=0x120000;
    const auto put=[](unsigned at,unsigned value){std::memcpy(g_ram+at,&value,4);};
    put(0x100000+208,2);put(0x100000+196,3);put(0x110000+12,64|(96u<<16));
    screen_source::Draw draw;draw.textured=true;draw.count=2;draw.texture.image={81,2,7};
    draw.vertices[0]={1728*16+300*16,1824*16+100*16,9,0x80563412,0,0};
    draw.vertices[1]={1728*16+364*16,1824*16+196*16,9,0x80563412,64*16,96*16};
    const auto before=c;const auto first=at1_art_trace::row(c,draw,{g_ram,kRamSize},42,1);
    const std::string mode=argv[1];
    if(mode=="limit")for(unsigned i=0;i<4100;++i)at1_art_trace::write(c,draw,42);
    else{at1_art_trace::write(c,draw,41);at1_art_trace::write(c,draw,42);at1_art_trace::write(c,draw,43);}
    if(std::memcmp(&before,&c,sizeof c))return 2;
    c.r[29].w[0]=0xfffffff0;c.r[19].w[0]=0xfffffff0;
    std::cout<<first<<'\n'<<at1_art_trace::row(c,draw,{g_ram,kRamSize},42,2)<<'\n';
    at1_art_trace::finish();return 0;
}
''')
    command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
        '-I'+str(P/'native'),'-I'+str(P/'upstream/runtime/runtime/include'),str(source),'-o',str(binary)]
    built=subprocess.run(command,capture_output=True,text=True,timeout=120)
    assert built.returncode==0,built.stdout+built.stderr
    for mode in ('disabled','invalid','exists','range','limit'):
        target=tmp_path/(mode+'.jsonl')
        if mode=='exists':target.write_text('PROTECTED\n')
        env={k:v for k,v in os.environ.items() if not k.startswith('PS2_AT1_ART_TRACE')}
        if mode!='disabled':env.update(PS2_AT1_ART_TRACE=str(target),PS2_AT1_ART_TRACE_FRAMES='42:41' if mode=='invalid' else '42:42')
        result=subprocess.run([str(binary),mode],env=env,capture_output=True,text=True,timeout=30)
        assert result.returncode==0,result.stdout+result.stderr
        rows=[json.loads(line) for line in result.stdout.splitlines()]
        assert rows[0]['image']==[81,2,7] and rows[0]['vertices'][1]['xyz']==[33472,32320,9]
        assert rows[1]['part_ordinal'] is None and rows[1]['part_wh']==[None,None]
        if mode in ('disabled','invalid'):assert not target.exists()
        elif mode=='exists':assert target.read_text()=='PROTECTED\n'
        else:
            cli = subprocess.run([sys.executable, P / 'tools/inspect_art_trace.py', target],
                                 capture_output=True, text=True, check=True, timeout=30)
            report = json.loads(cli.stdout)
            assert report['summary']['records']==(4096 if mode=='limit' else 1)
            assert report['sprites'][0]['source_bounds']==[300,100,364,196]
            assert report['sprites'][0]['uv_texel_bounds']==[0,0,64,96]
            assert report['input']['footer']['reason']==('record_limit' if mode=='limit' else 'frame_interval_end')
