from pathlib import Path
import os,subprocess
ROOT=Path(__file__).resolve().parents[3]
def test_pending(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_provisional_ranges.hpp"
#include <cassert>
using namespace at1::hse_provisional_ranges;
int main(){Identity id{{0x13000,1},0x12ff0,1};std::array<std::uint8_t,112> sprite{};std::uint64_t tag=0x60bb400000008001ull,regs=0xffffffffff434316ull;std::memcpy(sprite.data(),&tag,8);std::memcpy(sprite.data()+8,&regs,8);
 Pending p;std::uint64_t submission=0;auto submit=[&](SourceKind kind,unsigned at,std::span<const std::uint8_t> data){return p.submit(kind,at,data,++submission);};Batch out;out.count=55;assert(!p.take(id.actor,out)&&out.count==55);
 auto fill=[&](bool early){assert(p.begin(id));for(unsigned i=0;i<13;++i){assert(p.append(0x1800000+i*112,sprite));if(early)assert(submit(SourceKind::hse_path3_packet,0x1800000+i*112,sprite));}assert(!p.take(id.actor,out));};
 fill(true);assert(p.confirm(id)&&p.take(id.actor,out)&&out.count==13);assert(!p.take(id.actor,out));assert(!p.begin(id));
 for(unsigned i=0;i<13;++i){assert(out.sprites[i].submission_sequence>0&&out.sprites[i].submission_offset==0&&out.sprites[i].submission_bytes==112);if(i)assert(out.sprites[i].submission_sequence>out.sprites[i-1].submission_sequence);}
 ++id.draw_sequence;fill(false);assert(p.confirm(id)&&!p.take(id.actor,out));for(unsigned i=0;i<13;++i)assert(submit(SourceKind::hse_path3_packet,0x1800000+i*112,sprite));assert(p.take(id.actor,out));
 ++id.draw_sequence;fill(true);auto wrong=id;++wrong.actor.epoch;assert(!p.confirm(wrong)&&!p.take(id.actor,out));
 ++id.draw_sequence;fill(true);assert(p.confirm(id));auto stale=id.actor;++stale.epoch;assert(!p.take(stale,out));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));assert(!submit(SourceKind::hse_path3_packet,0x1800010,std::span(sprite).first(96)));assert(!p.confirm(id));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));auto changed=sprite;changed[32]=1;assert(!submit(SourceKind::hse_path3_packet,0x1800000,changed));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite)&&submit(SourceKind::hse_path3_packet,0x1800000,sprite));assert(!submit(SourceKind::hse_path3_packet,0x1800000,sprite));
 ++id.draw_sequence;assert(p.begin(id));for(unsigned i=0;i<13;++i)assert(p.append(0x1800000,sprite)&&submit(SourceKind::hse_path3_packet,0x1800000,sprite));assert(p.confirm(id)&&p.take(id.actor,out));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));assert(!p.append(0x1800010,sprite));
 ++id.draw_sequence;assert(p.begin(id));for(unsigned i=0;i<64;++i)assert(p.append(0x1800000+i*112,sprite));assert(!p.append(0x1800000+64*112,sprite));
 for(auto kind:{SourceKind::other,SourceKind::path1_model,SourceKind::hse_path3_palette}){++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));assert(!submit(kind,0x1800000,sprite));}
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite)&&p.append(0x1800070,sprite));assert(!p.submit(SourceKind::hse_path3_packet,0x1800070,sprite,++submission));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite)&&p.append(0x1800070,sprite));assert(p.submit(SourceKind::hse_path3_packet,0x1800000,sprite,++submission));assert(!p.submit(SourceKind::hse_path3_packet,0x1800070,sprite,submission));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));assert(!p.submit(SourceKind::hse_path3_packet,0x1800000,sprite,0));
 ++id.draw_sequence;fill(true);p.cancel();assert(!p.confirm(id));
 ++id.draw_sequence;assert(p.begin(id));assert(!p.begin(id));assert(!p.confirm(id));
 ++id.draw_sequence;assert(p.begin(id)&&p.append(0x1800000,sprite));assert(!p.confirm(id));
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})
