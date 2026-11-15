// Controlled guest RAM, actual v9 AOT instructions. No core/runtime edits,
// native success stubs, game launch, font substitution or GS acceptance.
#include "at1_story_controls.hpp"
#include "at1_text_overlay.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
using namespace ps2;
namespace story = ps2::at1_story_controls;
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("unexpected memory watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("unexpected MMIO ld8");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("unexpected MMIO ld16");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("unexpected MMIO ld32");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("unexpected MMIO ld64");}
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("unexpected MMIO ld128");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("unexpected MMIO st8");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("unexpected MMIO st16");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected MMIO st32");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("unexpected MMIO st64");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("unexpected MMIO st128");}
bool preempt(Cpu&){throw std::runtime_error("unexpected scheduler");}
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("unexpected native breakpoint");}
std::uint32_t cfc2(Cpu&,std::uint32_t){throw std::runtime_error("unexecuted VU boundary");}
}
// Observer instrumentation is intentionally inactive. All native behavior under
// assertion runs in the original instruction bodies, not the new helper.
namespace ps2::at1_text { bool observe(Cpu&,std::uint32_t){return false;} }
void check(bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);}
constexpr unsigned object=0x1700000,context=0x1740000,text=0x1750000,consumed=0x1760000;
void baseline(Cpu &c){c={};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=0x1800000;c.budget=5000000;}
void call(Cpu &c,unsigned pc){c.pc=pc;c.r[31].w[0]=0x1fff000;c.budget=5000000;dispatch(c,0,0);check(c.pc==0x1fff000,"native return");}
void fresh(Cpu &c){
    baseline(c);std::fill(g_ram+object,g_ram+object+180,0);
    c.r[4].w[0]=object;call(c,0x131a8c);
    st32(object,text);st16(object+22,352);st16(object+24,352);st8(object+30,255);
    std::fill(g_ram+context,g_ram+context+2200,0);
    st32(context+36,text);st16(context+60,100);st16(context+62,100);
    st32(context+48,7);st32(context+52,2);st32(context+16,10);
}
void token(std::string s){std::fill(g_ram+text,g_ram+text+128,0);std::memcpy(g_ram+text,s.data(),s.size());}
void classify(Cpu &c,std::string s,unsigned ordinal,unsigned length){
    token(s);baseline(c);c.r[4].w[0]=consumed;c.r[5].w[0]=text;call(c,0x132fec);
    check(c.r[2].w[0]==ordinal&&ld32(consumed)==length,"actual native classifier");
}
void control(Cpu &c){baseline(c);c.r[4].w[0]=0;c.r[5].w[0]=context;c.r[6].w[0]=object;c.r[7].w[0]=consumed;c.r[8].w[0]=1;call(c,0x133128);}
story::Token parse(const std::string &s,unsigned version=3){return story::parse(std::span(reinterpret_cast<const std::uint8_t*>(s.data()),s.size()),0,version);}
int main(int argc,char **argv){try{
    check(argc==2,"ELF path");std::ifstream in(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(in)),{});
    auto word=[&](unsigned at){check(at+4<=elf.size(),"ELF bound");return unsigned(elf[at])|(unsigned(elf[at+1])<<8)|(unsigned(elf[at+2])<<16)|(unsigned(elf[at+3])<<24);};
    for(unsigned i=0;i<(elf[44]|(unsigned(elf[45])<<8));++i){auto ph=word(28)+i*32;if(word(ph)!=1)continue;auto off=word(ph+4),va=word(ph+8),n=word(ph+16);check(va+n<=kRamSize&&off+n<=elf.size(),"PT_LOAD bounds");std::copy(elf.begin()+off,elf.begin()+off+n,g_ram+va);}
    // Public helper boundaries, all prefixes/truncations and V2 refusal.
    for(const std::string s:{"IM00","IM03","VB15","CS30","1X"}){
        auto t=parse(s);check(bool(t)&&t.consumed==s.size(),"helper decode");check(!parse(s,2),"V2 admission widened");
        for(unsigned n=0;n<s.size();++n)check(!parse(s.substr(0,n)),"truncated helper token");
    }
    for(const std::string s:{"F0","#0abc#","IM01","IM07","CS31","SC30","VB16","2X","HX","30","CS","ABC"})check(!parse(s),"unsupported helper token");
    check(parse("CR").kind==story::Kind::newline&&parse("CLRE",2).kind==story::Kind::color,"legacy controls");
    check(parse("1X").kind==story::Kind::scale&&parse("1X").parameter==100,"1X is scale not CR");
    check(parse("CS30").kind==story::Kind::legacy_ascii&&parse("CS30").ordinary_pairs==2,"CS30 pair count");
    check(!story::parse({},0,3)&&!story::parse({},~std::size_t{},3)&&!parse("CR",5),"helper bounds/version");
    Cpu c{};
    classify(c,"IM00",12,4);classify(c,"IM03",12,4);classify(c,"VB15",19,4);classify(c,"1X",17,2);
    classify(c,"CS30",0xffffffff,2);classify(c,"30",0xffffffff,2);classify(c,"SC30",14,4);
    // Internal UI grammar remains separate from the unchanged V3 story wire.
    for(const std::string s:{"IM00","IM03","IM04","IM07","IM08","IM09"}){
        auto t=parse(s,4);check(t.kind==story::Kind::image&&t.consumed==4,"UI image token");
        auto descriptor=ld32(0x58dfc8+t.parameter*4);
        check(descriptor==t.descriptor&&(ld16(descriptor+10)<<4)==t.width_fixed&&(ld16(descriptor+12)<<4)==t.height_fixed,"actual UI image source descriptor");
        classify(c,s,12,4);
        fresh(c);token(s);control(c);
        check(ld32(context+16)==10+t.width_fixed&&ld32(context+48)==7&&ld32(context+52)==2+t.width_fixed/352,"actual UI image geometry/counts");
    }
    for(const std::string s:{"SP00","SP02","SP04","SP20","SP80","SPFF"}){
        const auto t=parse(s,4);check(t.kind==story::Kind::spacing&&t.consumed==4&&!parse(s,3),"UI-only SP token");
        for(unsigned n=0;n<4;++n)check(!parse(s.substr(0,n),4),"truncated UI SP");
        classify(c,s,11,4);
        for(unsigned scale:{50u,100u,175u}){
            fresh(c);token(s);st16(context+60,scale);st16(context+62,scale);control(c);
            check(ld32(context+16)==10+t.parameter&&ld32(context+48)==7&&ld32(context+52)==2,"SP fixed advance only");
            check(ld16(context+60)==scale&&ld16(context+62)==scale&&ld32(consumed)==4,"SP must not change scale");
        }
    }
    for(const std::string s:{"IM01","IM02","IM05","IM06","IM0A","SP0G","SPff","VB15","CS30","1X","SC30"})check(!parse(s,4),"UI grammar widened");
    for(unsigned id:{0u,3u})for(unsigned scale:{50u,100u,175u}){
        fresh(c);token(id?"IM03":"IM00");st16(context+60,scale);st16(context+62,scale);
        st16(object+26,16);st16(object+28,8);control(c);
        auto t=parse(id?"IM03":"IM00");auto desc=ld32(0x58dfc8+id*4);
        check((ld16(desc+10)<<4)==t.width_fixed&&(ld16(desc+12)<<4)==t.height_fixed,"bound image descriptor");
        auto width=t.width_fixed*scale/100,height=t.height_fixed*scale/100;
        check(c.r[2].w[0]==1&&ld32(consumed)==4,"IM handled/consumed");
        check(ld32(context+16)==10+16+width&&ld16(object+130)==8+height,"IM fixed geometry");
        check(ld32(context+48)==7&&ld32(context+52)==2+width/352,"IM ordinary/column counts");
    }
    fresh(c);token("VB15");control(c);
    check(ld8(object+38)==1&&ld8(object+39)==0x15&&ld8(object+40)==5,"VB persistent animation fields");
    check(ld32(context+16)==10&&ld32(context+48)==7&&ld32(context+52)==2,"VB no geometry");
    st8(object+39,99);st8(object+40,88);control(c);check(ld8(object+39)==99&&ld8(object+40)==88,"VB already-active gate");
    fresh(c);token("1X");st16(context+60,200);st16(context+62,50);control(c);
    check(ld16(context+60)==100&&ld16(context+62)==100,"1X both local scales");
    check(ld32(consumed)==2&&ld32(context+16)==10&&ld32(context+48)==7&&ld32(context+52)==2,"1X no advance");
    // CS30 reaches normal fallback, not an SC handler, and does not change scale.
    for(const std::string s:{"CS","30"}){
        fresh(c);token(s);st16(context+60,75);control(c);
        check(c.r[2].w[0]==0&&ld32(consumed)==2&&ld16(context+60)==75,"legacy ASCII dispatcher fallback");
        baseline(c);c.r[4].w[0]=text;c.r[5].w[0]=0;call(c,0x13153c);
        check(c.r[2].w[0]==0xffffffff,"legacy ASCII absent from bound main FontList");
        // Preserve even the retail missing-glyph quirk: fill uses ordinal -1,
        // reading 288 bytes immediately before bank0. No new font claims.
        baseline(c);c.r[4].w[0]=text;c.r[5].w[0]=0;c.r[6].w[0]=0;call(c,0x131440);
        auto source=ld32(0x58dea8)-288;
        for(unsigned row=0;row<24;++row)for(unsigned col=0;col<12;++col)
            check(ld8(0xc2ee20+256+row*256+col)==ld8(source+row*12+col),"legacy fallback glyph bytes changed");
    }
    // Real measured extents: CS30 contributes exactly 2 D-width ordinary slots.
    // 'А' CP932 8440 is an ordinary Russian pair; no metric observer intervenes.
    fresh(c);token(std::string("VB15CS30")+char(0x84)+char(0x40)+"1X");
    baseline(c);c.r[4].w[0]=object;call(c,0x132af0);
    check(ld16(object+90)==3*352&&ld16(object+130)==352,"CS30 real measured extent");
    check(ld8(object+38)==1&&ld8(object+39)==0x15,"VB retained through whole measurement");
    baseline(c);c.r[4].w[0]=text;call(c,0x1326a0);
    check(c.r[2].w[0]==1,"signed-lead count must not count CS/30");
    std::cout<<"PASS helper closed/versioned/bounded; actual AOT classify IM00 IM03 VB15 CS/30 SC30 1X; IM measure=6; VB persistent/already-active; 1X both scales; CS30 ordinary extent=1056 and original fallback fill; signed-lead count=1. No game/draw/GS acceptance.\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"STORY FAIL: "<<e.what()<<"\n";return 1;}}
