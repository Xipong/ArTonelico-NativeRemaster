"""Source-bound main-menu selection. No game/window/input/save changes.
Private exact-retail slices exist ONLY in agent-storage's owned temporary output.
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

PROJECT = Path(__file__).resolve().parents[2]
RUNTIME = PROJECT / 'upstream/runtime'
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
GENERATED = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

HARNESS = r'''
#include "at1_crafting_pointer.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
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
std::uint64_t slow_ld64(std::uint32_t) {throw std::runtime_error("slow ld64");}
void slow_st8(std::uint32_t,std::uint8_t) {throw std::runtime_error("slow st8");}
void slow_st16(std::uint32_t,std::uint16_t) {throw std::runtime_error("slow st16");}
void slow_st32(std::uint32_t,std::uint32_t) {throw std::runtime_error("slow st32");}
void slow_st64(std::uint32_t,std::uint64_t) {throw std::runtime_error("slow st64");}
bool preempt(Cpu&) {throw std::runtime_error("preempt");}
}
void native_confirm(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_result(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_geometry(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_entry(ps2::Cpu&,std::uint32_t,std::uint32_t);
extern int dispatched_id,drawn_x,drawn_y,fixture_ui_result,freed_count,crafted_id;
extern std::vector<int> native_calls;
#endif
using namespace ps2::at1_crafting_pointer;
void check(bool v,const char *why) {if(!v) throw std::runtime_error(why);}
constexpr unsigned N=0x1800000,DS=N-96,IS=N-16,T=0x417c30;
[[maybe_unused]] constexpr unsigned SP=0x1e00000;
std::vector<std::uint8_t> ram(32u*1024u*1024u);
void w16(unsigned a,unsigned v) {ram.at(a)=v;ram.at(a+1)=v>>8;}
void w32(unsigned a,unsigned v) {w16(a,v);w16(a+2,v>>16);}
unsigned r16(unsigned a) {return ram.at(a)|(unsigned(ram.at(a+1))<<8);}
Binding binding{N,7,1,Consumer::main_menu,true};
DrawCapture draw{0x2bee10,N,DS,10};
SelectorCall call{0x11e830,N+28,IS,0x2bec6c};
Viewport view{240,0,1440,1080,1};
constexpr unsigned titles[]{0xa293e0,0xa79428,0xa79430,0xa79438,0xa293f0,0xa79440,0xa79448,
 0xa29400,0xa79450,0xa79458,0xa29410,0xa29420,0xa29430,0xa79460};
void fixture(int mode=1,bool craft=true,bool extra=true) {
 std::fill(ram.begin(),ram.end(),0);binding.mode=mode;ram[0xd06070]=craft?1:0;
 std::vector<int> ids;
 if(mode==0) ids={4,5,6,8,9,7,10,11};
 else {if(mode==1) ids.push_back(17);if(craft) ids.push_back(14);if(extra) ids.push_back(15);
       for(int id:{16,12,13}) ids.push_back(id);}
 w32(N,T);w32(N+4,34);w32(N+8,50);w32(N+12,ids.size());w32(N+16,1);w32(N+24,N+1120);
 w16(N+1052,ids.size());w16(N+1054,1);w16(N+1064,0x700);w32(N+1116,ids.size());
 ram[N+1070]=128;w32(N+1076,0x3f800000);
 w16(DS+4,190);w16(DS+6,25);w32(DS+88,0x2bf688);w32(IS,0x2bf5b0);
 for(unsigned i=0;i<14;++i) w32(0x890b40+(i+4)*8-32,titles[i]);
 for(unsigned i=0;i<ids.size();++i) {
  unsigned a=N+1120+i*8;w16(a,3);w16(a+2,3);w32(a+4,titles[ids[i]-4]);
  w16(N+1080+i*2,ids[i]);ram[N+28+i]=3;
 }
 constexpr unsigned sprites[]{0x412270,0x4122c0,0x412220};
 for(unsigned i=0;i<3;++i) {w32(T+i*48,sprites[i]);w16(T+i*48+12,25);
  w32(T+i*48+16,190);w32(T+i*48+20,i==2?23:25);}
 w32(T+144,0x411100);w16(T+148,10);w16(T+150,2);w16(T+156,15);
}
Event event(EventKind k,int row=1) {
 return {k,view.left+40.0/640*view.width,(50+row*26+5.0)/448*view.height,10,1};
}
Snapshot capture(Bridge &b) {Snapshot s;check(b.capture(ram,binding,draw,view,s),"capture");return s;}
int main() {try {
 Bridge b(retail_sha256);fixture();auto s=capture(b);
 check(s.count==6&&s.selected==0&&s.items[1].action_id==14&&s.items[1].source==0xa29410,"native ID14 not ordinal14");
 check(s.items[1].rect.top==76&&s.items[1].rect.right==225,"source-derived postrender bounds");
 auto before=ram;auto a=b.handle(event(EventKind::move),s,binding,ram,call);
 check(a.kind==ActionKind::focus&&a.ordinal==1&&a.action_id==14&&r16(N+1058)==1&&!a.pressed_mask,"hover focuses clicked native row");
 before[N+1058]=1;check(ram==before,"hover changed non-focus state");
 b.handle(event(EventKind::primary_down),s,binding,ram,call);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,call);
 check(a.kind==ActionKind::confirm&&a.pressed_mask==0x2000&&a.selector==N+28,"original-selector intent");
 check(b.handle(event(EventKind::primary_up),s,binding,ram,call).kind==ActionKind::none,"duplicate confirm");
 auto refuse=[&](Event e,Binding live,SelectorCall c) {
  auto old=ram;check(b.handle(e,s,live,ram,c).kind==ActionKind::none,"expected refusal");
  check(ram==old,"refusal mutated RAM");
 };
 auto e=event(EventKind::move);e.x=20;refuse(e,binding,call);
 e=event(EventKind::move);e.x=view.left+225.0/640*view.width;refuse(e,binding,call);
 e=event(EventKind::move);e.y=(50+s.count*26.0)/448*view.height;refuse(e,binding,call);
 e=event(EventKind::move);e.x=std::numeric_limits<double>::quiet_NaN();refuse(e,binding,call);
 e=event(EventKind::move);e.frame=9;refuse(e,binding,call);
 e=event(EventKind::move);e.viewport_revision=2;refuse(e,binding,call);
 auto expired=binding;++expired.generation;refuse(event(EventKind::move),expired,call);
 expired=binding;expired.active=false;refuse(event(EventKind::move),expired,call);
 auto other=call;other.selector+=2;refuse(event(EventKind::move),binding,other);
 other=call;other.return_pc=0;refuse(event(EventKind::move),binding,other);
 other=call;other.stack-=16;refuse(event(EventKind::move),binding,other);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);b.cancel();refuse(event(EventKind::primary_up),binding,call);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);refuse(event(EventKind::primary_up,2),binding,call);
 b.handle(event(EventKind::primary_down),s,binding,ram,call);refuse(event(EventKind::primary_down),binding,call);
 refuse(event(EventKind::primary_up),binding,call);
 // A source-proven list can survive frame changes, not geometry or item remapping.
 b.handle(event(EventKind::primary_down),s,binding,ram,call);s.frame=11;
 e=event(EventKind::primary_up);e.frame=11;
 check(b.handle(e,s,binding,ram,call).kind==ActionKind::confirm,"cross-frame native lifetime");s.frame=10;
 b.handle(event(EventKind::primary_down),s,binding,ram,call);ram[0xd06070]=0;
 refuse(event(EventKind::primary_up),binding,call);fixture();s=capture(b);
 // Press on recipe-entry row1, rebuild the same owner with row1 now Install: never confirm it.
 b.handle(event(EventKind::primary_down),s,binding,ram,call);fixture(1,false);s=capture(b);
 refuse(event(EventKind::primary_up),binding,call);
 fixture();s=capture(b);ram[N+29]=0;refuse(event(EventKind::move),binding,call);
 s=capture(b);refuse(event(EventKind::move),binding,call);
 fixture();ram[N+29]=1;s=capture(b);b.handle(event(EventKind::primary_down),s,binding,ram,call);
 refuse(event(EventKind::primary_up),binding,call); // selectable != confirmable
 fixture();s=capture(b);w16(N+1082,15);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(N+1120+8+4,0xa29420);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(N+1076,0x3f000000);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(T+16,200);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);w32(IS,0x313424);refuse(event(EventKind::move),binding,call);
 fixture();s=capture(b);Bridge wrong("other ELF");before=ram;
 check(wrong.handle(event(EventKind::move),s,binding,ram,call).kind==ActionKind::none&&ram==before,"ELF refusal");
 auto rejected=[&](Binding bb,DrawCapture dd,Viewport vv) {
  Snapshot out=s;check(!b.capture(ram,bb,dd,vv,out)&&out.count==0,"bad capture kept stale snapshot");
 };
 auto bb=binding;bb.consumer=Consumer::recipe;rejected(bb,draw,view);
 bb=binding;bb.consumer=Consumer::unsupported;rejected(bb,draw,view);
 bb=binding;bb.generation=0;rejected(bb,draw,view);
 bb=binding;bb.mode=3;rejected(bb,draw,view);
 bb=binding;bb.menu=0xfffffff0;rejected(bb,draw,view);
 auto dd=draw;dd.pc=0;rejected(binding,dd,view);
 dd=draw;dd.stack=0xfffffff0;rejected(binding,dd,view);
 auto vv=view;vv.width=0;rejected(binding,draw,vv);
 w32(DS+88,0x313d44);rejected(binding,draw,view);fixture();
 w16(DS+6,24);rejected(binding,draw,view);fixture();
 w16(N+1058,6);rejected(binding,draw,view);fixture();
 w32(N+12,9);rejected(binding,draw,view);fixture();
 w16(N+1052,7);rejected(binding,draw,view);fixture();
 w32(N+24,0xffffffff);rejected(binding,draw,view);fixture();
 w32(N+4,35);rejected(binding,draw,view);fixture();
 ram[N+1070]=127;rejected(binding,draw,view);fixture();
 Snapshot out;check(!b.capture(std::span<const std::uint8_t>(ram.data(),100),binding,draw,view,out),"short RAM");
 for(int mode:{0,1,2}) for(bool craft:{false,true}) for(bool extra:{false,true}) {
  fixture(mode,craft,extra);s=capture(b);
  bool found=false;for(int i=0;i<s.count;++i) if(s.items[i].action_id==14) found=true;
  check(found==(mode!=0&&craft),"builder guard variants");
 }
 fixture(2,true,false);s=capture(b);
 check(s.items[0].action_id==14&&s.items[0].rect.top==50,"filtered native ID14 moves to row0");
 // Cancel has its own validation API and never changes focus/arms a click.
 fixture();s=capture(b);auto before_cancel=ram;
 check(b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"source cancel admitted");
 check(ram==before_cancel,"cancel changed RAM");
 w16(N+1064,0x300);check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"cancel permission removed");
 fixture();s=capture(b);w16(N+1058,1);check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,call),"cancel stale focus");
 fixture();s=capture(b);auto bad=call;bad.return_pc+=4;check(!b.cancel_input(event(EventKind::cancel),s,binding,ram,bad),"cancel wrong caller");
 auto generation=binding;generation.generation++;check(!b.cancel_input(event(EventKind::cancel),s,generation,ram,call),"cancel reused owner");
 auto revision=event(EventKind::cancel);revision.viewport_revision++;check(!b.cancel_input(revision,s,binding,ram,call),"cancel stale viewport");
#ifdef AT1_NATIVE
 fixture();s=capture(b);b.cancel();b.handle(event(EventKind::primary_down),s,binding,ram,call);
 a=b.handle(event(EventKind::primary_up),s,binding,ram,call);
 std::memcpy(ps2::g_ram,ram.data(),ram.size());
 ps2::Cpu c{};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 ps2::st32(0xadea30,a.pressed_mask);native_confirm(c,0,0);
 check(c.r[2].w[0]==1&&c.pc==0x11111110,"original native accepted selected cell");
 c.r[18].w[0]=N;c.r[29].w[0]=N;native_result(c,0,0);
 check(dispatched_id==14&&c.pc==0x2bf5dc,"ORIGINAL main consumer dispatched ID14, not previous17");
 // Native disabled bit rejects independently, even if a caller supplied confirm.
 ps2::st8(N+29,1);c={};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 native_confirm(c,0,0);check(c.r[2].w[0]==3,"native disabled confirm guard preserved");
 // Original Cross path returns2, then exact main consumer executes original cleanup.
 ps2::st32(0xadea30,0x4000);c={};c.budget=1000000;c.r[4].w[0]=N+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 native_confirm(c,0,0);check(c.r[2].w[0]==2,"original native cancel");
 dispatched_id=-1;native_calls.clear();c.r[29].w[0]=N;c.r[22].w[0]=1;
 ps2::st64(N+44848-8,0x22222220);native_result(c,0,0);
 check(dispatched_id==-1&&c.pc==0x22222220&&c.r[29].w[0]==N+44848&&c.r[2].w[0]==1,"original main cancel unwind");
 check(native_calls==std::vector<int>({108588,12,13}),"main native cleanup sequence");
 ps2::Cpu g{};g.budget=1000000;g.r[16].w[0]=N;g.r[17].w[0]=1;g.r[19].w[0]=26;
 native_geometry(g,0,0);check(drawn_x==s.items[1].rect.left&&drawn_y==s.items[1].rect.top,"actual row arithmetic");
 // Actual action14 entry -> allocation/register -> UI external endpoint -> free ->
 // original result wrapper. UI return is a CONTROLLED BOUNDARY, not a crafted recipe.
 for(int result:{-1,37}) {
  fixture_ui_result=result;freed_count=0;crafted_id=-1;native_calls.clear();
  c={};c.budget=1000000;c.r[29].w[0]=SP;c.r[31].w[0]=0x33333330;
  native_entry(c,0,0);
  check(freed_count==1&&c.pc==0x2bf414,"actual crafting allocation freed before handoff");
  check(c.r[2].w[0]==unsigned(result==-1?0:1),"actual crafting wrapper outcome");
  check(crafted_id==(result==-1?-1:37),"native result passed to original196030 only when not-1");
  check(native_calls==(result==-1?std::vector<int>{1,2,3,4,5,6}:std::vector<int>{1,2,3,4,5,7}),"craft native cleanup/prep/consumer order");
 }
 std::cout<<"exact AOT main selection + native disabled/cancel/cleanup + crafting entry/result boundary PASS\n";
#endif
 std::cout<<"main-menu pointer contract; recipe consumer refused PASS\n";return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
'''


def checked(args):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
    if p.returncode:
        raise AssertionError(f'exit={p.returncode}\n{p.stdout}\n{p.stderr}')
    return p.stdout


class CraftingPointerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage; AGENT_OUT_DIR required')
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        cls.cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cls.cxx:
            raise unittest.SkipTest('existing C++20 compiler unavailable')
        cls.harness = cls.out / 'crafting-pointer-contract.cpp'
        cls.harness.write_text(HARNESS)

    def compile_run(self, name, extra=()):
        binary = self.out / name
        checked([self.cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                 '-I'+str(PROJECT/'native'), PROJECT/'native/at1_crafting_pointer.cpp',
                 self.harness, *extra, '-o', binary])
        print(checked([binary]), end='')

    def test_public_contract(self):
        self.compile_run('crafting-pointer-contract')

    def test_exact_native_consumers(self):
        elf = PRIVATE/'retail-files/SLPS_256.04'
        if not elf.exists() or not GENERATED.exists():
            self.skipTest('private exact-retail ELF/AOT unavailable')
        data = elf.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), SHA)
        words = {0x2bf13c:0x3c0f00d0, 0x2bf144:0x11e00003, 0x2bf1d0:0x01af7818,
                 0x2bf5b0:0x240f0001, 0x2bf5bc:0x864f0422, 0x2bf5c8:0x85f00438,
                 0x2bee10:0xdfb00010, 0x2bf40c:0x0c0c5d2d, 0x3174c8:0x240fffff,
                 0x890b90:0xa29410, 0xa294cc+10*4:0x2bf40c}
        for pc, word in words.items():
            self.assertEqual(struct.unpack_from('<I', data, pc-0xff000)[0], word, hex(pc))
        titles = [0xa293e0,0xa79428,0xa79430,0xa79438,0xa293f0,0xa79440,0xa79448,
                  0xa29400,0xa79450,0xa79458,0xa29410,0xa29420,0xa29430,0xa79460]
        for i, title in enumerate(titles):
            self.assertEqual(struct.unpack_from('<I', data, 0x890b40+i*8-0xff000)[0], title)
        for i, sprite in enumerate((0x412270,0x4122c0,0x412220)):
            addr = 0x417c30+i*48-0xff000
            self.assertEqual(struct.unpack_from('<I',data,addr)[0],sprite)
            self.assertEqual(struct.unpack_from('<hh',data,addr+4),(0,0))
            self.assertEqual(struct.unpack_from('<III',data,addr+12), (25,190,23 if i==2 else 25))
        self.assertEqual(data[0xa29410-0xff000:].split(b'\0',1)[0].decode('cp932'), 'グラスメルク')
        a = (GENERATED/'unit_0007.cpp').read_text()
        menu = (GENERATED/'unit_006F.cpp').read_text()
        craft = (GENERATED/'unit_0085.cpp').read_text()
        def part(text, lo, hi):
            return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
        def wrap(name, body, endpoint=''):
            labels = set(re.findall(r'^(L_[A-F0-9]+):', body+endpoint, re.M))
            missing = set(re.findall(r'goto (L_[A-F0-9]+);', body)) - labels
            traps = ''.join(f'{label}:throw std::runtime_error("unselected native edge {label}");\n' for label in sorted(missing))
            return f'void {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\n{body}{endpoint}{traps}}}\n'
        confirm = part(a,0x11e830,0x11e934)+part(a,0x11efac,0x11efbc)
        result = (part(menu,0x2bf5b0,0x2bf5dc)+'L_002BF5DC:c.pc=0x2bf5dc;return;\n'
                  +part(menu,0x2bf608,0x2bf610)+part(menu,0x2bf6ac,0x2bf6f8))
        source = self.out/'crafting-pointer-private-slices.cpp'
        source.write_text(r'''
#include "ps2/generated.hpp"
#include <stdexcept>
#include <vector>
using namespace ps2;
int dispatched_id=-1,drawn_x=0,drawn_y=0,fixture_ui_result=-1,freed_count=0,crafted_id=-1;
std::vector<int> native_calls;
constexpr unsigned OWNER=0x1900000;
void native_outer(Cpu&,std::uint32_t,std::uint32_t);
void native_inner(Cpu&,std::uint32_t,std::uint32_t);
void unit_0011(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry!=309) throw std::runtime_error("unexpected sound");c.pc=c.r[31].w[0];
}
void unit_006F(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry!=399) throw std::runtime_error("unexpected recursive consumer");
 dispatched_id=c.r[4].w[0];c.pc=c.r[31].w[0];
}
void unit_0002(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry!=49) throw std::runtime_error("unexpected cleanup");native_calls.push_back(108588);c.pc=c.r[31].w[0];
}
void unit_000A(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry==189) native_calls.push_back(12);else if(entry==240) native_calls.push_back(13);
 else throw std::runtime_error("unexpected main cleanup");c.pc=c.r[31].w[0];
}
void unit_0006(Cpu &c,std::uint32_t,std::uint32_t) {drawn_x=c.r[6].w[0];drawn_y=c.r[7].w[0];c.pc=c.r[31].w[0];}
void unit_0085(Cpu &c,std::uint32_t entry,std::uint32_t depth) {
 if(entry==416) native_outer(c,0,depth);
 else if(entry==411) native_inner(c,0,depth);
 else if(entry==396) {native_calls.push_back(3);set32(c.r[2],fixture_ui_result);c.pc=c.r[31].w[0];}
 else throw std::runtime_error("unexpected crafting consumer");
}
void unit_0000(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry==69) {
  if(c.r[4].w[0]!=16||c.r[5].w[0]!=0x2f630) throw std::runtime_error("allocation contract");
  native_calls.push_back(1);set32(c.r[2],OWNER);
 } else if(entry==73) {
  if(c.r[4].w[0]!=OWNER) throw std::runtime_error("free owner");++freed_count;native_calls.push_back(4);
 } else throw std::runtime_error("unexpected allocation edge");c.pc=c.r[31].w[0];
}
void unit_000F(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry!=118||c.r[4].w[0]!=OWNER||c.r[5].w[0]!=OWNER||c.r[6].w[0]!=12||
 c.r[7].w[0]!=0x312904||c.r[8].w[0]!=0x312b90||c.r[9].w[0]!=0x312c28||c.r[10].w[0]!=0x312c48)
 { throw std::runtime_error("real kind12 callbacks"); }
 native_calls.push_back(2);c.pc=c.r[31].w[0];
}
void unit_0012(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry==123) native_calls.push_back(5);else if(entry==146) native_calls.push_back(6);
 else throw std::runtime_error("unexpected craft cleanup");c.pc=c.r[31].w[0];
}
void unit_0025(Cpu &c,std::uint32_t entry,std::uint32_t) {
 if(entry!=281) throw std::runtime_error("not original196030");
 native_calls.push_back(7);crafted_id=c.r[4].w[0];c.pc=c.r[31].w[0];
}
'''+wrap('native_confirm',confirm)+wrap('native_result',result)
        +wrap('native_geometry',part(menu,0x2bedc0,0x2bedf4))
        +wrap('native_inner',part(craft,0x31741c,0x3174b4))
        +wrap('native_outer',part(craft,0x3174b4,0x317510))
        +wrap('native_entry',part(menu,0x2bf40c,0x2bf414),'c.pc=0x2bf414;return;\n'))
        self.compile_run('crafting-pointer-native', ['-DAT1_NATIVE','-Wno-unused-label','-Wno-unused-parameter',
                         '-I'+str(RUNTIME/'runtime/include'),source])


if __name__ == '__main__':
    unittest.main(verbosity=2)

