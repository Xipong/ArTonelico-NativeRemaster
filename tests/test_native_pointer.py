"""No window/game/input. Public pointer contract plus optional exact-retail AOT witnesses.
Run through agent-storage; proprietary slices are created ONLY in AGENT_OUT_DIR.
"""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = PROJECT / 'upstream/runtime'
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
GENERATED = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
ELF = PRIVATE / 'retail-files/SLPS_256.04'
SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

HARNESS = r'''
#include "at1_pointer.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#ifdef AT1_DESKTOP
#include "at1_pointer_desktop.hpp"
#include "desktop_pointer.hpp"
#endif
#ifdef AT1_NATIVE
#include "ps2/generated.hpp"
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t) {throw std::runtime_error("slow ld8");}
std::uint16_t slow_ld16(std::uint32_t) {throw std::runtime_error("slow ld16");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::runtime_error("slow ld32");}
void slow_st8(std::uint32_t,std::uint8_t) {throw std::runtime_error("slow st8");}
void slow_st16(std::uint32_t,std::uint16_t) {throw std::runtime_error("slow st16");}
std::uint64_t slow_ld64(std::uint32_t) {throw std::runtime_error("slow ld64");}
void slow_st32(std::uint32_t,std::uint32_t) {throw std::runtime_error("slow st32");}
void slow_st64(std::uint32_t,std::uint64_t) {throw std::runtime_error("slow st64");}
bool preempt(Cpu&) {throw std::runtime_error("preempt");}
}
void native_confirm(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_result(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_geometry(ps2::Cpu&,std::uint32_t,std::uint32_t);
extern int drawn_x,drawn_y;
#endif
using namespace ps2::at1_pointer;
void check(bool v,const char *why) {if(!v) throw std::runtime_error(why);}
std::vector<std::uint8_t> ram(32u*1024u*1024u);
constexpr unsigned D=0x1200000,M=D+0x53f0,SP=0x1e00000,T=0x73b2e0;
void w16(unsigned a,unsigned v) {ram.at(a)=v;ram.at(a+1)=v>>8;}
void w32(unsigned a,unsigned v) {w16(a,v);w16(a+2,v>>16);}
unsigned r16(unsigned a) {return ram.at(a)|(unsigned(ram.at(a+1))<<8);}
Binding binding{D,7,0};
Viewport view{240,0,1440,1080,1}; // explicit 4:3 letterbox, native 640x448
DrawCapture draw{0x2bee10,M,SP,10};
void fixture() {
 std::fill(ram.begin(),ram.end(),0);w16(D+0x330,1);ram[D+1110]=1;
 w32(M,T);w32(M+4,100);w32(M+8,240);w32(M+12,3);w32(M+16,4);w32(M+24,D+0x5828);
 w16(M+1052,3);w16(M+1054,1);w16(M+1064,0x700);
 ram[M+1070]=128;w32(M+1076,0x3f800000);
 w16(SP,0);w16(SP+2,0);w16(SP+4,190);w16(SP+6,25);
 for(unsigned i=0;i<3;++i) {
  constexpr unsigned sprites[]{0x412270,0x4122c0,0x412220};w32(T+i*48,sprites[i]);
  w16(T+i*48+12,25);w32(T+i*48+16,190);w32(T+i*48+20,i==2?23:25);
  unsigned source=D+0x10000+i*32;w32(D+16+i*4,source);w16(source,0x4081);
  unsigned a=D+0x5828+i*32;w16(a,3);w16(a+2,3);w32(a+4,source);
  for(unsigned k=1;k<=3;++k) {w16(a+k*8,k-1);w16(a+k*8+2,1);w32(a+k*8+4,190);}
  w16(D+0x5aa8+i*2,i);ram[M+28+i]=3;
 }
 w32(T+3*48,0x411100);w16(T+3*48+4,10);w16(T+3*48+6,2);w16(T+3*48+12,15);
}
Event event(EventKind kind,int row=2) {
 return {kind,view.left+110.0/640*view.width,(240+row*26+5.0)/448*view.height,10,1};
}
Snapshot capture(Bridge &b) {Snapshot s;check(b.capture(ram,binding,draw,view,s),"capture");return s;}
int main() {try {
 fixture();Bridge b(retail_sha256);auto s=capture(b);
 check(s.count==3&&s.selected==0&&s.items[2].rect.top==292,"native row geometry");
 auto before=ram;auto a=b.handle(event(EventKind::move),s,binding,ram,M+28);
 check(a.kind==ActionKind::focus&&a.item==2&&a.pressed_mask==0&&r16(M+1058)==2,"coordinate hover focus");
 before[M+1058]=2;check(ram==before,"hover changed non-focus state");
 a=b.handle(event(EventKind::primary_down),s,binding,ram,M+28);check(a.kind==ActionKind::focus,"down");
 a=b.handle(event(EventKind::primary_up),s,binding,ram,M+28);
 check(a.kind==ActionKind::confirm&&a.item==2&&a.pressed_mask==0x2000,"clicked exact option");
 check(b.handle(event(EventKind::primary_up),s,binding,ram,M+28).kind==ActionKind::none,"duplicate release");
 // Press/release may cross presented frames without crossing object/viewport lifetime.
 b.handle(event(EventKind::primary_down,1),s,binding,ram,M+28);s.frame=11;
 auto up=event(EventKind::primary_up,1);up.frame=11;
 check(b.handle(up,s,binding,ram,M+28).kind==ActionKind::confirm,"cross-frame click");
 s.frame=10;
 auto refuse=[&](Event e,Binding live,unsigned selector) {
  auto old=ram;check(b.handle(e,s,live,ram,selector).kind==ActionKind::none,"expected refusal");
  check(old==ram,"refused input mutated RAM");
 };
 auto e=event(EventKind::move);e.x=20;refuse(e,binding,M+28); // black bar
 b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 e=event(EventKind::primary_up);e.x=view.left+500.0/640*view.width;
 refuse(e,binding,M+28); // inside viewport, OUTSIDE native menu: no global confirm
 e=event(EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refuse(e,binding,M+28);
 e=event(EventKind::move);e.frame=9;refuse(e,binding,M+28);
 e=event(EventKind::move);e.viewport_revision=2;refuse(e,binding,M+28);
 auto expired=binding;++expired.generation;refuse(event(EventKind::move),expired,M+28);
 refuse(event(EventKind::move),binding,M+30);
 b.handle(event(EventKind::primary_down,0),s,binding,ram,M+28);
 refuse(event(EventKind::primary_up,1),binding,M+28);
 b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 b.cancel();refuse(event(EventKind::primary_up),binding,M+28);
 // Same numerical widget address, changed source item: no stale choice confirmation.
 w32(D+0x5828+2*32+4,D+0x1234);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);ram[M+30]=0;refuse(event(EventKind::move),binding,M+28);
 s=capture(b);refuse(event(EventKind::move),binding,M+28); // disabled row
 fixture();ram[M+30]=1;s=capture(b);
 check(b.handle(event(EventKind::primary_down),s,binding,ram,M+28).kind==ActionKind::focus,"selectable but unconfirmable focus");
 refuse(event(EventKind::primary_up),binding,M+28); // native bit 1 is independent
 fixture();s=capture(b);w32(M+1076,0x3f000000);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);ram[D+1110]=0;refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);w32(M+4,101);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);w32(M+24,0xffffffff);refuse(event(EventKind::move),binding,M+28);
 fixture();s=capture(b);Bridge wrong("wrong");auto old=ram;
 check(wrong.handle(event(EventKind::move),s,binding,ram,M+28).kind==ActionKind::none&&ram==old,"ELF gate");
 Snapshot out=s;auto invalid=draw;invalid.pc=0;
 check(!b.capture(ram,binding,invalid,view,out)&&out.count==0,"old snapshot escaped refusal");
 auto non_evd=binding;non_evd.group=-2;check(!b.capture(ram,non_evd,draw,view,out),"non-EVD admitted");
 auto over=binding;over.descriptor=0xfffffff0;check(!b.capture(ram,over,draw,view,out),"address wrap");
 check(!b.capture(std::span<const std::uint8_t>(ram.data(),100),binding,draw,view,out),"short RAM");
 w32(M+12,10);check(!b.capture(ram,binding,draw,view,out),"unterminated ten-slot group");
 fixture();w32(M+8,400);check(!b.capture(ram,binding,draw,view,out),"offscreen list admitted");
 fixture();w32(T+16,200);check(!b.capture(ram,binding,draw,view,out),"stale template bounds");
#ifdef AT1_DESKTOP
 fixture();desktop_input::PointerBridge transport;transport.publish_environment({true,true,false,1});DesktopAdapter adapter(retail_sha256,transport);
 adapter.begin_frame();check(adapter.observe_choice_draw(ram,binding,draw),"desktop draw capture");
 check(adapter.publish_presented(10),"desktop publication");
 const int nx=110*65536/640,ny=297*65536/448;
 auto result=transport.click(11,nx,ny,false);
 check(result.owned&&result.buttons==0,"menu click escaped as global controller confirm");
 a=adapter.drain_selector(11,binding,ram,M+28);
 check(a.kind==ActionKind::confirm&&a.item==2&&r16(M+1058)==2,"actual host queue did not select clicked native row");
 check(adapter.drain_selector(11,binding,ram,M+28).kind==ActionKind::none,"duplicate queue drain");
 transport.click(11,500*65536/640,ny,false);old=ram;
 check(adapter.drain_selector(11,binding,ram,M+28).kind==ActionKind::none&&ram==old,"inside-viewport outside-menu click confirmed");
 result=transport.click(11,nx,ny,true);
 check(result.buttons==0&&adapter.drain_selector(11,binding,ram,M+28).kind==ActionKind::none,"unsupported RMB globally confirmed/cancelled");
 // Geometry changed while a click was queued: publication MUST rotate transport epoch.
 transport.click(11,nx,ny,false);w32(M+4,101);auto next=draw;next.frame=12;
 adapter.begin_frame();check(adapter.observe_choice_draw(ram,binding,next)&&adapter.publish_presented(12),"changed layout publication");
 old=ram;check(adapter.drain_selector(12,binding,ram,M+28).kind==ActionKind::none&&ram==old,"old layout queue survived new epoch");
 transport.click(12,nx,ny,false);auto gone=binding;++gone.generation;old=ram;
 check(adapter.drain_selector(12,gone,ram,M+28).kind==ActionKind::none&&ram==old,"expired native lifetime accepted");
 result=transport.click(12,nx,ny,false);check(!result.owned&&result.buttons==0,"expired surface not cleared");
 adapter.begin_frame();check(!adapter.publish_presented(13),"no draw retained clickable surface");
 std::cout<<"actual desktop_pointer.hpp publication + normalized queue contract PASS\n";
#endif
#ifdef AT1_NATIVE
 // Real translated confirm and EVD-result consumers; no game/window/audio run.
 fixture();s=capture(b);b.handle(event(EventKind::primary_down),s,binding,ram,M+28);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,M+28);
 std::memcpy(ps2::g_ram,ram.data(),ram.size());
 ps2::Cpu c{};c.budget=1000000;c.r[4].w[0]=M+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 ps2::st32(0xadea30,a.pressed_mask); // exact native pressed-edge word
 native_confirm(c,0,0);check(c.r[2].w[0]==1&&c.pc==0x11111110,"real native confirm route");
 c.r[17].w[0]=D;c.r[29].w[0]=SP;ps2::st64(SP+64,0x22222220);
 native_result(c,0,0);check(c.r[2].w[0]==2&&c.pc==0x22222220,"native returned clicked ordinal, not old zero");
 check(r16(M+1058)==2,"fixture current item");
 ps2::Cpu geometry{};geometry.budget=1000000;geometry.r[16].w[0]=M;
 geometry.r[17].w[0]=2;geometry.r[19].w[0]=26;
 native_geometry(geometry,0,0);
 check(drawn_x==s.items[2].rect.left&&drawn_y==s.items[2].rect.top,"real row origin matches hit rectangle");
 std::cout<<"native row geometry + confirm + original EVD result consumer PASS\n";
#endif
 std::cout<<"pointer contract PASS\n";return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
'''


def checked(args):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
    if p.returncode:
        raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
    return p.stdout


class PointerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage; AGENT_OUT_DIR required')
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        cls.cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx:
            raise unittest.SkipTest('existing C++20 compiler unavailable')
        cls.harness = cls.out / 'pointer-contract.cpp'
        cls.harness.write_text(HARNESS)

    def compile_run(self, name, extra=()):
        binary = self.out / name
        checked([self.cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                 '-I'+str(PROJECT/'native'), PROJECT/'native/at1_pointer.cpp',
                 self.harness, *extra, '-o', binary])
        print(checked([binary]), end='')

    def test_public_contract(self):
        self.compile_run('pointer-contract')

    def test_actual_desktop_transport(self):
        self.compile_run('pointer-desktop', ['-DAT1_DESKTOP', '-I'+str(RUNTIME/'host'),
                         PROJECT/'native/at1_pointer_desktop.cpp'])

    def test_choice_runtime_timeline_rewind(self):
        source = self.out / 'pointer-timeline.cpp'
        exe = self.out / 'pointer-timeline'
        source.write_text(HARNESS.split('int main()',1)[0] + r'''
#include "at1_pointer_runtime.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
namespace ps2 { std::uint64_t clock{}; std::uint64_t frame_count(){return clock;} }
int main() { try {
 desktop_input::PointerBridge transport;
 transport.publish_environment({true,true,false,1});
 Runtime runtime(transport);
 check(runtime.bind_cold_boot(retail_sha256),"exact cold binding");
 ps2::Cpu cpu{};
 auto draw_at=[&](std::uint64_t frame) {
  ps2::clock=frame;
  fixture();
  ram[D+1110]=0;
  cpu.r[4].w[0]=D;cpu.r[5].w[0]=0;
  runtime.before_instruction(cpu,0x18bdd0,ram);
  ram[D+1110]=1;
  runtime.set_modal_owner(true);
  cpu.r[16].w[0]=M;cpu.r[29].w[0]=SP;
  runtime.before_instruction(cpu,0x2bee10,ram);
  runtime.on_frame_submitted(frame);
 };
 auto click=[&](std::uint64_t frame) {
  return transport.click(frame,110*65536/640,297*65536/448,false);
 };
 auto selector=[&] {
  cpu.r[4].w[0]=M+28;
  return runtime.selector_pressed(cpu,ram,0);
 };
 draw_at(40);
 check(runtime.on_frame_presented(40,true),"pre-rewind pointer publication");
 check(click(40).owned,"pre-rewind click");
 draw_at(41); // leave an in-flight completion and a queued action in the old generation
 const auto lifetime=runtime.binding().generation;
 runtime.reset_timeline(1);
 draw_at(3);
 check(runtime.binding().generation>lifetime,"rewind reused source lifetime");
 check(!runtime.on_frame_presented(41,true,0),"old future ACK admitted");
 check(!runtime.on_frame_presented(3,true,0),"old same-ID ACK admitted");
 check(!click(3).owned && selector()==0,"abandoned click or unpresented geometry survived");
 check(runtime.on_frame_presented(3,true,1),"rewind failed to publish fresh frame");
 check(click(3).owned && selector()==0x2000,"rewound native choice failed");
 runtime.reset_timeline(2); // rollback/repeated load can use this exact frame again
 draw_at(3);
 check(!runtime.on_frame_presented(3,false,1),"old failure retired current source");
 check(runtime.on_frame_presented(3,true,2),"repeated load could not redraw");
 runtime.cancel();
 runtime.reset_timeline(3);
 draw_at(3);
 check(!runtime.on_frame_presented(3,true,3) && !click(3).owned,"reset bypassed permanent refusal");
 std::cout<<"pointer lifetime, rewind, repeated load and stale ACK PASS\n";
 return 0;
 } catch(const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
 }
''')
        checked([self.cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-pthread',
                 '-I'+str(PROJECT/'native'), '-I'+str(RUNTIME/'host'),
                 '-I'+str(RUNTIME/'runtime/include'), PROJECT/'native/at1_pointer.cpp',
                 PROJECT/'native/at1_pointer_runtime.cpp', source, '-o', exe])
        print(checked([exe]), end='')

    def test_exact_native_consumers(self):
        if not ELF.exists() or not GENERATED.exists():
            self.skipTest('private exact-retail ELF/AOT unavailable')
        data = ELF.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), SHA)
        words = {0x11e830:0x27bdfff0, 0x11e84c:0x948f040c, 0x11e860:0x31ef0200,
                 0x18bf90:0xadcf0004, 0x18c060:0xa62f5818,
                 0x2bedc0:0x02337818, 0x2bedd4:0xc6010434, 0x2bede4:0x0280202d,
                 0x2bf40c:0x0c0c5d2d, 0x890b90:0x00a29410,
                 0xa294cc+(14-4)*4:0x002bf40c}
        for pc, word in words.items():
            self.assertEqual(struct.unpack_from('<I', data, pc-0xff000)[0], word, hex(pc))
        a = (GENERATED/'unit_0007.cpp').read_text()
        b = (GENERATED/'unit_0023.cpp').read_text()
        menu = (GENERATED/'unit_006F.cpp').read_text()
        def part(text, lo, hi):
            return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
        confirm = part(a, 0x11e830, 0x11e934) + part(a, 0x11efac, 0x11efbc)
        result = part(b, 0x18c03c, 0x18c0d4)
        def wrap(name, body):
            labels = set(re.findall(r'^(L_[A-F0-9]+):', body, re.M))
            missing = set(re.findall(r'goto (L_[A-F0-9]+);', body)) - labels
            traps = ''.join(f'{label}:throw std::runtime_error("unselected native edge");\n' for label in sorted(missing))
            body = body.replace('unit_0011(', 'sound_trap(')
            return f'void {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\n{body}{traps}}}\n'
        source = self.out/'pointer-private-slices.cpp'
        source.write_text('#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
                          'void sound_trap(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexecuted sound edge");}\n'
                          'int drawn_x=0,drawn_y=0;\n'
                          'void unit_0006(Cpu &c,std::uint32_t,std::uint32_t){drawn_x=c.r[6].w[0];drawn_y=c.r[7].w[0];c.pc=c.r[31].w[0];}\n'
                          + wrap('native_confirm', confirm) + wrap('native_result', result)
                          + wrap('native_geometry', part(menu, 0x2bedc0, 0x2bedf4)))
        self.compile_run('pointer-native', ['-DAT1_NATIVE', '-Wno-unused-label', '-Wno-unused-parameter',
                         '-I'+str(RUNTIME/'runtime/include'), source])


if __name__ == '__main__':
    unittest.main(verbosity=2)
