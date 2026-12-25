// Controlled guest RAM, actual v9 AOT measure/CPU draw and native planner.
// The draw starts with a cached glyph; no game launch, font service or GS.
#include "ee_ram_only.hpp"
#include "../../native/at1_text_overlay.cpp"
#include "native_text_events.hpp"
#include "at1_story_controls.hpp"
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
bool preempt(Cpu&){throw std::runtime_error("unexpected scheduler");}
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("unexpected native breakpoint");}
std::uint32_t cfc2(Cpu&,std::uint32_t){throw std::runtime_error("unexecuted VU boundary");}
}
namespace ps2::kernel {
bool allocate_text_blob(Cpu &,std::uint32_t,std::uint32_t,std::span<const TextProtectedSpan>,std::uint32_t &,std::string &){
    throw std::runtime_error("unexpected text allocator");
}
}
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
story::Token parse(const std::string &s,story::Grammar grammar=story::Grammar::dialogue){return story::parse(std::span(reinterpret_cast<const std::uint8_t*>(s.data()),s.size()),0,grammar);}

void proportional_scale(Cpu &c){
    using namespace ps2::at1_text;
    constexpr unsigned t=0xc3fbd8, ot=0x1770000, packets=0x1780000, cache=0xc2ead0;
    const std::string a="\x84\x40";
    const auto bytes=[](std::string s){Bytes b(s.begin(),s.end());b.push_back(0);return b;};
    Target target;
    target.replacement=bytes("SC25"+a+"SC30"+a+"SC50"+a+a+a+"1X"+a);
    fresh(c);std::copy(g_ram+object,g_ram+object+180,g_ram+t);
    st16(t-64,0);st16(t+28,16);st8(t+30,3);
    for(auto &m:config.metrics)m={19,24};  // non-integral scale, full-cell ink
    auto plan=plan_layout(target,t);
    check(plan.layout==bytes("SC25"+a+"SC30"+a+"SC50CR"+a+"CR"+a+"CR"+a+"1X"+a),"scaled ink/layout wrapping and whole controls");
    // SC25 cell 404 → floor(404*19/24)=319, not floor(404.8*19/24)=320.
    check(plan.advances==std::vector<std::uint32_t>{319,418,696,696,696,278},"scaled proportional advance/rounding");
    check(preflight(bytes("SC50CRIM00"+a),3)==2&&preflight(bytes("SC50CR1XIM00"+a),3)==1,"fixed preflight scaled image columns");
    auto rejected=[&](const Target &x,const char *error){
        try{plan_layout(x,t);}catch(const std::runtime_error &e){check(std::string_view(e.what()).find(error)!=std::string_view::npos,"unexpected planner refusal");return;}
        throw std::runtime_error("invalid scaled layout admitted");
    };
    auto image=target;image.replacement=bytes("SC50IM00"+a);st8(t+30,2);
    rejected(image,"width"); // the admitted image is 800 > available 704, not 320
    st8(t+30,3);st16(t+24,27000);
    rejected(target,"row exceeds the common balloon safe area");
    // A non-common style bypasses the screen aperture but must still reject
    // overflowing the original 16-bit layout height.
    st8(t-64+18,1);rejected(target,"height overflow");st8(t-64+18,0);st16(t+24,352);
    st16(t+174,150);rejected(target,"object scale");st16(t+174,100);

    // Publish the actual planner result; native measure and draw retain the
    // original SC/1X/CR handlers. Only the two production advance hooks act.
    plan.pointer=text;plan.generation=1;slots[0]=plan;config.targets.emplace_back();
    std::copy(plan.layout.begin(),plan.layout.end(),g_ram+text);st32(t,text);st8(t+30,255);st8(t+31,255);
    baseline(c);c.r[4].w[0]=t;call(c,0x132af0);
    check(ld16(t+48)==4&&ld16(t+170)==974&&ld16(t+172)==3232,"native measure consumes scaled plan");
    check(ld16(t+90)==737&&ld16(t+92)==696&&ld16(t+94)==696&&ld16(t+96)==974,"native proportional line advances");
    check(ld16(t+130)==544&&ld16(t+132)==896&&ld16(t+134)==896&&ld16(t+136)==896,"native line height with SC persistence and reset");

    // The outer draw wrapper establishes this state, then dispatches these
    // same control/ordinary calls. Stop at the CPU packet buffer, before GS.
    st8(cache,1);st8(cache+1,0);st16(cache+2,0x8440);
    std::fill(g_ram+context,g_ram+context+2200,0);
    st32(ot,packets);st32(ot+48,0);
    st32(context+40,16);st32(context+16,16);st16(context+60,100);st16(context+62,100);
    for(std::uint32_t ptr=text;ld8(ptr);ptr+=ld32(consumed)){
        st32(context+36,ptr);
        baseline(c);c.r[4].w[0]=ot;c.r[5].w[0]=context;c.r[6].w[0]=t;c.r[7].w[0]=consumed;
        call(c,0x133128);
        check(ld32(consumed)==2||ld32(consumed)==4,"native draw token consumption");
        if(c.r[2].w[0])continue;
        baseline(c);c.r[4].w[0]=ot;c.r[5].w[0]=t;c.r[6].w[0]=context;call(c,0x1320dc);
        check(c.r[2].w[0]==0,"unexpected native draw wrap/typewriter stop");
    }
    baseline(c);c.r[4].w[0]=ot;c.r[5].w[0]=t;c.r[6].w[0]=context;call(c,0x131c2c);
    constexpr unsigned cell_widths[]={404,528,880,880,880,352};
    constexpr unsigned x[]={16,335,16,16,16,712};
    // SC/1X flush the previous original batch; CR itself doesn't flush it.
    constexpr unsigned first_xyz[]={72,168,264,296,328,424};
    check(ld32(ot)==packets+448,"CPU draw original scale-run batches");
    check(ld32(context+16)==990,"CPU draw final pen agrees with measure");
    for(unsigned i=0;i<6;++i){
        const auto p=packets+first_xyz[i];
        check(ld16(p)==x[i]&&ld16(p+16)-ld16(p)==cell_widths[i]&&
              ld16(p+18)-ld16(p+2)==cell_widths[i],"native CPU glyph packet scale/advance");
    }
    // The published run determines scale, not whatever the guest supplies.
    st32(context+36,text+plan.offsets[0]);st16(context+60,115);st16(context+62,100);
    baseline(c);c.r[17].w[0]=t;c.r[16].w[0]=context;c.r[15].w[0]=404;
    try{ps2::text_fixture::text_event(c,0x1321d4);}catch(const std::runtime_error &e){
        check(std::string_view(e.what()).find("local scale")!=std::string_view::npos,"unrelated scale drift refusal");return;
    }
    throw std::runtime_error("published wrong local Y scale admitted");
}
int main(int argc,char **argv){try{
    check(argc==2,"ELF path");std::ifstream in(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(in)),{});
    auto word=[&](unsigned at){check(at+4<=elf.size(),"ELF bound");return unsigned(elf[at])|(unsigned(elf[at+1])<<8)|(unsigned(elf[at+2])<<16)|(unsigned(elf[at+3])<<24);};
    for(unsigned i=0;i<(elf[44]|(unsigned(elf[45])<<8));++i){auto ph=word(28)+i*32;if(word(ph)!=1)continue;auto off=word(ph+4),va=word(ph+8),n=word(ph+16);check(va+n<=kRamSize&&off+n<=elf.size(),"PT_LOAD bounds");std::copy(elf.begin()+off,elf.begin()+off+n,g_ram+va);}
    // Check complete tokens and every truncated prefix.
    for(const std::string s:{"IM00","IM02","IM03","IM22","IM23","VB15","CS30","1X"}){
        auto t=parse(s);check(bool(t)&&t.consumed==s.size(),"helper decode");
        for(unsigned n=0;n<s.size();++n)check(!parse(s.substr(0,n)),"truncated helper token");
    }
    for(const std::string s:{"F0","#0abc#","IM01","IM07","IM21","IM24","CS31","SC00","SC26","SC3a","VB16","2X","HX","30","CS","ABC"})check(!parse(s),"unsupported helper token");
    check(parse("CR").kind==story::Kind::newline&&parse("CLRE").kind==story::Kind::color,"newline and color controls");
    check(parse("1X").kind==story::Kind::scale&&parse("1X").parameter==100,"1X is scale not CR");
    check(parse("CS30").kind==story::Kind::legacy_ascii&&parse("CS30").ordinary_pairs==2,"CS30 pair count");
    check(!story::parse({},0)&&!story::parse({},~std::size_t{}),"empty or out-of-bounds token");
    for(unsigned id=10;id<=33;++id) {
        const std::string hex="0123456789ABCDEF";
        const auto code=std::string("IM")+hex[id/16]+hex[id%16];
        const auto badge=parse(code,story::Grammar::field_pickup);
        check(badge.kind==story::Kind::image && badge.consumed==4 && badge.parameter==id &&
              badge.descriptor==ld32(0x58dfc8+4*id) && badge.width_fixed==16u*ld16(badge.descriptor+10) &&
              badge.height_fixed==16u*ld16(badge.descriptor+12),"pickup badge descriptor");
        check(!parse(code) && !parse(code,story::Grammar::interface_text),"pickup grammar escaped");
    }
    for(const std::string code:{"IM09","IM0a","IM1","IM1G","IM22"})
        check(!parse(code,story::Grammar::field_pickup),"foreign pickup badge");
    const auto pickup=parse("IM1A",story::Grammar::field_pickup);
    check(pickup.kind==story::Kind::image&&pickup.consumed==4&&pickup.parameter==0x1a,
          "field pickup badge not admitted by its internal grammar");
    for(auto grammar:{story::Grammar::dialogue, story::Grammar::interface_text})
        check(!parse("IM1A",grammar),"field pickup badge leaked into the story or direct UI grammar");
    Cpu c{};
    classify(c,"IM00",12,4);classify(c,"IM03",12,4);classify(c,"VB15",19,4);classify(c,"1X",17,2);
    classify(c,"CS30",0xffffffff,2);classify(c,"30",0xffffffff,2);
    for(const auto &[s,scale]:{std::pair{"SC15",65u},std::pair{"SC25",115u},std::pair{"SC30",150u},std::pair{"SC50",250u}}){
        classify(c,s,14,4);
        fresh(c);token(s);st16(context+60,200);st16(context+62,50);control(c);
        check(c.r[2].w[0]==1&&ld32(consumed)==4&&ld16(context+60)==scale&&ld16(context+62)==scale,"actual SC scale/consumption");
        check(ld32(context+16)==10&&ld32(context+48)==7&&ld32(context+52)==2,"SC no advance/count");
        const std::string pair="\x84\x40";
        fresh(c);token(s+pair+"CR"+pair+"1X"+pair);
        baseline(c);c.r[4].w[0]=object;call(c,0x132af0);
        const auto scaled=352*scale/100;
        if(!(ld16(object+48)==2&&ld16(object+90)==scaled&&ld16(object+92)==scaled+352&&
             ld16(object+130)==scaled&&ld16(object+132)==std::max(352u,scaled))) {
            std::cerr<<s<<" lines="<<ld16(object+48)<<" widths="<<ld16(object+90)<<','<<ld16(object+92)
                     <<" heights="<<ld16(object+130)<<','<<ld16(object+132)<<'\n';
            check(false,"actual SC extent, CR persistence and 1X reset");
        }
        baseline(c);c.r[4].w[0]=text;call(c,0x1326a0);
        check(c.r[2].w[0]==3,"actual SC signed-lead count");
        const auto t=parse(s);
        check(t.kind==story::Kind::scale&&t.consumed==4&&t.parameter==scale,"helper SC contract");
        check(!parse(s,story::Grammar::interface_text),"interface admitted a dialogue scale control");
        for(unsigned n=0;n<4;++n)check(!parse(std::string(s,n)),"truncated story SC");
    }
    // Verify the image descriptors used by interface items.
    for(const std::string s:{"IM00","IM03","IM04","IM07","IM08","IM09"}){
        auto t=parse(s,story::Grammar::interface_text);check(t.kind==story::Kind::image&&t.consumed==4,"UI image token");
        auto descriptor=ld32(0x58dfc8+t.parameter*4);
        check(descriptor==t.descriptor&&(ld16(descriptor+10)<<4)==t.width_fixed&&(ld16(descriptor+12)<<4)==t.height_fixed,"actual UI image source descriptor");
        classify(c,s,12,4);
        fresh(c);token(s);control(c);
        check(ld32(context+16)==10+t.width_fixed&&ld32(context+48)==7&&ld32(context+52)==2+t.width_fixed/352,"actual UI image geometry/counts");
    }
    for(const std::string s:{"SP00","SP02","SP04","SP20","SP80","SPFF"}){
        const auto t=parse(s,story::Grammar::interface_text);check(t.kind==story::Kind::spacing&&t.consumed==4&&!parse(s),"UI-only SP token");
        for(unsigned n=0;n<4;++n)check(!parse(s.substr(0,n),story::Grammar::interface_text),"truncated UI SP");
        classify(c,s,11,4);
        for(unsigned scale:{50u,100u,175u}){
            fresh(c);token(s);st16(context+60,scale);st16(context+62,scale);control(c);
            check(ld32(context+16)==10+t.parameter&&ld32(context+48)==7&&ld32(context+52)==2,"SP fixed advance only");
            check(ld16(context+60)==scale&&ld16(context+62)==scale&&ld32(consumed)==4,"SP must not change scale");
        }
    }
    for(const std::string s:{"IM01","IM02","IM05","IM06","IM0A","SP0G","SPff","VB15","CS30","1X","SC30"})check(!parse(s,story::Grammar::interface_text),"UI grammar widened");
    for(const std::string s:{"IM00","IM02","IM03","IM22","IM23"})for(unsigned scale:{50u,100u,175u}){
        classify(c,s,12,4);
        fresh(c);token(s);st16(context+60,scale);st16(context+62,scale);
        st16(object+26,16);st16(object+28,8);control(c);
        auto t=parse(s);auto desc=ld32(0x58dfc8+t.parameter*4);
        check(desc==t.descriptor&&(ld16(desc+10)<<4)==t.width_fixed&&(ld16(desc+12)<<4)==t.height_fixed,"bound image descriptor");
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
    proportional_scale(c);
    std::cout<<"PASS closed/versioned controls; original AOT classify, measure and scaled CPU draw packets through native proportional plan. No game/GS acceptance.\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"STORY FAIL: "<<e.what()<<"\n";return 1;}}
