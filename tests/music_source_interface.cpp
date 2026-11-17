#include "at1_extra_source.hpp"
#include <cassert>
#include <iostream>
#include <vector>
namespace src=at1::source_ui;
using src::ExtraChild;
static bool range(std::span<const std::uint8_t> r,std::uint64_t a,unsigned n){return a&&a+n<=r.size()&&a+n<=32u*1024u*1024u;}
static std::uint32_t u32(std::span<const std::uint8_t> r,std::uint32_t a){if(!range(r,a,4))return 0xffffffffu;return r[a]|(std::uint32_t(r[a+1])<<8)|(std::uint32_t(r[a+2])<<16)|(std::uint32_t(r[a+3])<<24);}
static unsigned u16(std::span<const std::uint8_t> r,std::uint32_t a){return range(r,a,2)?r[a]|(unsigned(r[a+1])<<8):0xffffu;}
struct Binding {std::uint32_t object{};std::uint64_t generation{},scope{};std::uint32_t phase{};};
struct Legacy {
    std::uint32_t music_object_,music_entry_stack_;bool music_ready_,music_mapped_;
    std::uint64_t music_parent_scope_,music_generation_=37;unsigned framework_depth_;
    src::ExtraSourceObservation parent_;std::array<src::TitleFrameworkWitness,3> framework_{};
    src::MusicRows music_rows_;
    Legacy(const src::MusicSourceContext&c,const src::MusicRows&r):music_object_(c.object),music_entry_stack_(c.entry),music_ready_(c.ready),music_mapped_(c.mapped),music_parent_scope_(c.parent_scope),framework_depth_(c.framework_depth),parent_(c.parent),music_rows_(r){framework_[2]=c.framework;}
    src::ExtraSourceObservation extra_binding(std::span<const std::uint8_t>,ExtraChild)const{return parent_;}
    bool music_map_matches(std::span<const std::uint8_t> ram)const{auto r=src::observe_music_rows(ram,music_object_);return r&&*r==music_rows_;}
    Binding observe(std::span<const std::uint8_t> ram,bool require_map)const{
#include "music_source_legacy.inc"
    }
};
int main(){
    constexpr unsigned O=0x200000,G=O+1040,W=G+58;
    std::vector<std::uint8_t> ram(16*1024*1024);
    auto w16=[&](unsigned p,unsigned v){ram[p]=v;ram[p+1]=v>>8;};
    auto w32=[&](unsigned p,unsigned v){for(unsigned i=0;i<4;++i)ram[p+i]=v>>(8*i);};
    src::MusicSourceContext base{O,O+4768,true,true,41,3,{O+4768+64,41,7},{O,O,53,0x2d6c4c,0}};
    w32(O+4768+8,0x13cd18);w32(O+4752,0x2d435c);w32(O-16,0x2d6c4c);w32(O+8,O);w32(O+28,1);w32(O+1032,1);
    constexpr unsigned cb[]={0x2d68e0,0x2d6978,0,0x2d699c};for(unsigned i=0;i<4;++i)w32(O+12+4*i,cb[i]);
    w32(O+32,0x2d6a04);w32(O+432,0x2d6b54);
    w32(O+4740,2);constexpr unsigned ords[]={1,98};
    for(unsigned r=0;r<2;++r){unsigned i=ords[r],label=0x400000+4*r;ram[0xc3f8a8+i]=1;w16(O+4540+2*r,i);w16(O+3330+8*r,3);w32(O+3332+8*r,label);w32(0x8963d0+16*i,label);w32(0x8963d4+16*i,100+r);}
    w32(G,0x434ca0);w32(G+12,10);w32(G+24,2);w32(G+28,1);w32(G+36,O+3328);w16(W+1024,2);w16(W+1026,1);w16(W+1036,0x700);
    auto captured=src::observe_music_rows(ram,O);assert(captured);auto rows=*captured;
    unsigned cases=0;
    auto check=[&](const src::MusicSourceContext&ctx,const src::MusicRows&r,std::span<const std::uint8_t> memory){
        for(bool required:{false,true}){auto a=Legacy(ctx,r).observe(memory,required);auto b=src::observe_music_source(memory,ctx,r,required);assert(bool(b)==bool(a.object));if(b){assert(b->object==a.object&&b->scope==a.scope&&b->phase==a.phase);assert(a.generation==37);}++cases;}
    };
    assert(src::observe_music_source(ram,base,rows));check(base,rows,ram);
    // Every object byte, stack return, row table, availability and label/track drift.
    auto mutate=[&](unsigned p){auto old=ram[p];for(unsigned bit=0;bit<8;++bit){ram[p]=old^(1u<<bit);check(base,rows,ram);}ram[p]=old;};
    for(unsigned p=O-16;p<O+4780;++p)mutate(p);
    for(unsigned p=0xc3f8a8;p<0xc3f8a8+99;++p)mutate(p);
    for(unsigned p=0x8963d0;p<0x8963d0+99*16;++p)mutate(p);
    for(unsigned field=0;field<17;++field)for(unsigned v:{0u,1u,2u,3u,0xffffffffu}){
        auto c=base;
        switch(field){case 0:c.object=v;break;case 1:c.entry=v;break;case 2:c.ready=v;break;case 3:c.mapped=v;break;case 4:c.parent_scope=v;break;case 5:c.framework_depth=v;break;case 6:c.parent.object=v;break;case 7:c.parent.scope=v;break;case 8:c.parent.phase=v;break;case 9:c.framework.object=v;break;case 10:c.framework.stack=v;break;case 11:c.framework.scope=v;break;case 12:c.framework.caller=v;break;case 13:c.framework.initial_stage=v;break;case 14:c.object=O+v;break;case 15:c.entry=O+v;break;case 16:c.framework.scope=std::uint64_t(v)<<32;break;}
        check(c,rows,ram);
    }
    for(unsigned i=0;i<99;++i){auto r=rows;r.entries[i].track^=1;check(base,r,ram);r=rows;r.entries[i].label^=1;check(base,r,ram);r=rows;r.entries[i].ordinal^=1;check(base,r,ram);}
    for(unsigned n:{0u,1u,99u,100u,0xffffffffu}){auto r=rows;r.count=n;check(base,r,ram);}
    for(unsigned n:{0u,1u,O,O+4767,O+4780,0xc3f8a8u,0xc3f8a8u+99})check(base,rows,std::span(ram).first(n));
    auto c=base;c.mapped=false;assert(src::observe_music_source(ram,c,{},false));assert(!src::observe_music_source(ram,c,{},true));
    std::cout<<"Music source parity PASS "<<cases<<"\n";
}
