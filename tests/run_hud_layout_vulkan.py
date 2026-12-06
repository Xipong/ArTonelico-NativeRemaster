#!/usr/bin/env python3
"""Read back shipping HUD SPIR-V anchors, image flags and final-aperture clipping.

Uses the real C++ encoder and fitted-instance ABI. The oracle projects original
source cells into the fitted rectangle without decoding GPU records. Software
backend validation does not imply Windows, hardware GPU or live-game acceptance.
Missing dependencies/backend fail this standalone command.
"""
from __future__ import annotations
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess

from run_window_ui_vulkan import BACKENDS, PROBE_SOURCES, SHADER_SOURCES, reference, WindowReadback

ROOT=Path(__file__).resolve().parents[1]


def fitted_reference(canvas,width,height,fit):
    """Original source coordinates -> physical fitted picture, then scissor."""
    x,y,w,h=fit
    projected=copy.deepcopy(canvas)
    projected['logical']=[width,height]
    for draw in projected['draws']:
        anchor={'left':0,'center':.5,'right':1}[draw['anchor']]
        ox,oy=draw['offset'];left,top,right,bottom=draw['source_bounds']
        origin=x+anchor*(w-1440*h/1080)
        draw['bounds']=[origin+(left*2.25+ox)*h/1080,y+top*h/448+oy*h/1080,
                        origin+(right*2.25+ox)*h/1080,y+bottom*h/448+oy*h/1080]
    result=reference(projected,width,height)
    result[:y]=0;result[y+h:]=0;result[:,:x]=0;result[:,x+w:]=0
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir',type=Path,required=True)
    parser.add_argument('--backend', choices=BACKENDS, default='vulkan')
    args=parser.parse_args();work=args.work_dir.resolve();work.mkdir(parents=True,exist_ok=True)
    paths=[*SHADER_SOURCES,ROOT/'native/at1_window_ui.hpp',ROOT/'native/at1_hud_layout.hpp',
           ROOT/'native/at1_ui_layout_data.hpp',ROOT/'native/at1_ui_coordinates.hpp',
           ROOT/'tests/hud_layout_gpu_fixture.cpp',ROOT/'tests/run_window_ui_vulkan.py',
           *PROBE_SOURCES,Path(__file__)]
    def hashes():return {str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    sources=hashes()
    fixture=work/('hud-layout-fixture.exe' if os.name == 'nt' else 'hud-layout-fixture')
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'native'),str(ROOT/'tests/hud_layout_gpu_fixture.cpp'),'-o',str(fixture)],check=True)
    render = WindowReadback(work, args.backend)
    try:
        report = check_pixels(render, fixture, work, sources)
    finally:
        render.close()
    if hashes()!=sources:raise RuntimeError('source changed during acceptance')
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(dict(cases_passed=report['cases_passed'],pixels_checked=report['pixels_checked'],
                          adapter=report['adapter'],report=str(work/'report.json')),indent=2))


def check_pixels(render, fixture, work, sources):
    import numpy as np

    def prepare(width,height,fit,mode):
        subprocess.run([str(fixture),str(work),str(width),str(height),*(str(v) for v in fit),mode],check=True,capture_output=True,text=True)
        return json.loads((work/'reference.json').read_text())
    def difference(got,want):
        error=np.abs(got.astype(np.int16)-want.astype(np.int16))
        return error,np.max(error,axis=2)>2
    report={'scope':'full shipping SPIR-V + actual C++ HUD encoding/fitted instances; independent original-cell oracle',
            'adapter':render.adapter,'graphics':'native-vulkan',
            'source_sha256':sources,'cases':[],'negative_controls':[]}
    cases=[(320,240,(0,30,320,180),'anchors'),(480,300,(0,15,480,270),'anchors'),
           (640,360,(0,0,640,360),'anchors'),(481,301,(0,15,481,270),'anchors'),
           (640,360,(80,0,479,360),'anchors'),
           (320,240,(0,30,320,180),'prefit-negative'),(480,300,(0,15,480,270),'prefit-negative'),
           (320,240,(0,30,320,180),'offscreen'),(640,360,(0,0,640,360),'offscreen')]
    for width,height,fit,mode in cases:
        canvas=prepare(width,height,fit,mode);want=fitted_reference(canvas,width,height,fit)
        if mode=='offscreen':assert not np.any(want),'offscreen fixture is visible'
        else:assert np.any(want),'visible fixture is empty'
        if mode=='prefit-negative':assert all(d['bounds'][0]<0 for d in canvas['draws'])
        for fmt in ('rgba8unorm','bgra8unorm'):
            got=render(fmt,width,height,canvas,fit=fit);error,bad=difference(got,want)
            if np.any(bad):
                yy,xx=np.nonzero(bad)
                details=[{'xy':[int(x),int(y)],'actual':got[y,x].tolist(),'expected':want[y,x].tolist()} for x,y in zip(xx[:12],yy[:12])]
                raise AssertionError((width,height,fit,mode,fmt,int(error.max()),int(bad.sum()),details))
            report['cases'].append(dict(drawable=[width,height],fit=list(fit),mode=mode,format=fmt,
                                       pixels=width*height,max_rgba_error=int(error.max()),mismatch_pixels=int(bad.sum())))
            print(f'PASS {width}x{height} {mode} {fmt}: max error {error.max()}',flush=True)
    width,height,fit=480,300,(0,15,480,270)
    canvas=prepare(width,height,fit,'anchors');want=fitted_reference(canvas,width,height,fit)
    original=(work/'draws.bin').read_bytes()
    ignored_anchor=bytearray(original)
    wrong_width=bytearray(original)
    for offset in range(0,len(original),48):
        side=struct.unpack_from('<I',original,offset+20)[0]
        struct.pack_into('<I',ignored_anchor,offset+20,side&~(3<<28))
        # A safely narrowed width exercises the independent source-cell
        # oracle without the out-of-range atlas accesses of the legacy mask.
        struct.pack_into('<I',wrong_width,offset+20,(side&0xf0000000)|((side&0x0fffffff)-1))
    mutations={'ignored-anchor':ignored_anchor,'wrong-image-width':wrong_width}
    for name,packet in mutations.items():
        got=render('rgba8unorm',width,height,canvas,fit=fit,draws=packet);_,bad=difference(got,want)
        count=int(bad.sum())
        if count==0:raise AssertionError('undetected regression: '+name)
        report['negative_controls'].append(dict(mutation=name,mismatch_pixels=count))
        print(f'PASS rejected {name}: {count} pixels',flush=True)
    # Reproduce the old early full-window clip, including its UV crop, using
    # isolated encoded bytes. Original C++ packets and shipping shader stay intact.
    canvas=prepare(width,height,fit,'prefit-negative');want=fitted_reference(canvas,width,height,fit)
    early=bytearray((work/'draws.bin').read_bytes())
    for start in range(0,len(early),48):
        left,_,right,_=struct.unpack_from('<4f',early,start)
        u0,_,u1,_=struct.unpack_from('<4f',early,start+32)
        struct.pack_into('<f',early,start,0)
        struct.pack_into('<f',early,start+32,u0+(u1-u0)*(-left)/(right-left))
    _,bad=difference(render('rgba8unorm',width,height,canvas,fit=fit,draws=early),want)
    if not np.any(bad):raise AssertionError('undetected regression: early-window-clip')
    report['negative_controls'].append(dict(mutation='early-window-clip',mismatch_pixels=int(bad.sum())))
    print(f'PASS rejected early-window-clip: {bad.sum()} pixels',flush=True)
    report['cases_passed']=len(report['cases']);report['pixels_checked']=sum(c['pixels'] for c in report['cases'])
    return report


if __name__=='__main__':main()
