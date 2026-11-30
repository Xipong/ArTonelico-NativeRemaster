#include "at1_hd_textures.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
using A=at1::resources::SourceAsset;
using C=at1::resources::SourceCatalog;
using Status=at1::hd::SourceMatch::Status;
using Bytes=std::vector<std::uint8_t>;
void put(Bytes& b,unsigned at,std::uint64_t n,unsigned len=4) {for(unsigned j=0;j<len;++j)b[at+j]=std::uint8_t(n>>(8*j));}
A tim(std::string id,unsigned psm,const Bytes& image,const Bytes& clut,unsigned align=16) {
    A a;a.asset_id=std::move(id);auto &b=a.tim2;b.resize(align+48+image.size()+clut.size());
    std::memcpy(b.data(),"TIM2",4); b[4]=4;b[5]=align==128;b[6]=1;
    put(b,align,b.size()-align);put(b,align+4,clut.size());put(b,align+8,image.size());
    put(b,align+12,48,2);put(b,align+14,clut.size()/4,2);
    b[align+17]=1;b[align+18]=clut.empty()?0:3;b[align+19]=psm==0?3:4;
    b[align+20]=4;b[align+22]=4;
    put(b,align+24,(std::uint64_t(psm)<<20)|(2ull<<26)|(2ull<<30),8);
    std::copy(image.begin(),image.end(),b.begin()+align+48);
    std::copy(clut.begin(),clut.end(),b.begin()+align+48+image.size());
    return a;
}
int main() {
    std::size_t located=0;
    at1::hd::Consumer c([&](auto psm,auto bp,auto,auto x,auto y) {
        ++located;
        return at1::hd::Location{bp*1024+y*64+x,0u,psm==0?~0u:15u};
    });
    Bytes rgba(64), clut(64), idx{0x12,0x34,0x56,0x78,0x9a,0xbc,0xde,0xf0};
    for (unsigned i=0;i<64;++i) {rgba[i]=std::uint8_t(13*i);clut[i]=std::uint8_t(71*i);}
    auto conflict=rgba; conflict[7*4]^=1; // same four sampled texels, different exact contents
    auto catalog=std::make_shared<C>();
    catalog->assets={tim("almost",0,conflict,{}),tim("original",0,rgba,{},128),tim("indexed",0x14,idx,clut)};
    c.bind_sources(catalog);
    const unsigned r[11]={4,1,0,0,0,4,0,16,0,0,32}, irec[11]={8,1,0x14,0,0,4,0,16,0,0,4};
    const unsigned crec[11]={16,1,0,0,0,8,0,16,0,0,32}, pal[10]={0,2,16,0,0,0,0,0,0,0};
    const at1::hd::Request orig{4ull|(1ull<<14)|(2ull<<26)|(2ull<<30)}, ind{8ull|(1ull<<14)|(0x14ull<<20)|(2ull<<26)|(2ull<<30),0,0,2};
    assert(c.source_match(orig).status==Status::unresolved);
    c.upload(r,rgba);c.upload(irec,idx);c.upload(crec,clut);c.palette_load(pal);
    assert(c.source_match(orig).asset==&catalog->assets[1]);
    assert(c.source_match(ind).asset==&catalog->assets[2]);
    // An unrelated page update changes the global shadow revision but not
    // either asset's evidence. No per-texel locator may run on these hits.
    const unsigned unrelated[11]={32,1,0,0,0,4,0,16,0,0,32};
    c.upload(unrelated,rgba); located=0;
    assert(c.source_match(orig).asset==&catalog->assets[1]);
    assert(c.source_match(ind).asset==&catalog->assets[2]);
    assert(located==0);
    // Repeating the exact latched palette also leaves both proofs valid.
    c.palette_load(pal); located=0;
    assert(c.source_match(ind).asset==&catalog->assets[2] && located==0);
    auto dup=std::make_shared<C>(*catalog);dup->assets.push_back(tim("duplicate",0,rgba,{}));
    c.bind_sources(dup);
    assert(c.source_match(orig).status==Status::ambiguous);
    c.bind_sources(catalog);
    assert(c.source_match(orig).asset==&catalog->assets[1]);
    c.invalidate((4*1024+64+3)*4,(4*1024+64+4)*4); // invalidates non-probed index 7
    assert(c.source_match(orig).status==Status::unresolved);
    auto unrelated_data=rgba; unrelated_data[0]^=1;
    c.upload(unrelated,unrelated_data); located=0;
    assert(c.source_match(orig).status==Status::unresolved && located==0);
    c.upload(r,conflict);
    assert(c.source_match(orig).asset==&catalog->assets[0]);
    clut[37]^=1;c.upload(crec,clut); located=0;
    assert(c.source_match(ind).asset==&catalog->assets[2] && located==0); // latched, not live VRAM
    c.palette_load(pal); located=0;
    assert(c.source_match(ind).status==Status::unresolved && located>0);
    c.bind_sources({});assert(c.source_match(orig).status==Status::unresolved);
    std::puts("TIM2 exact CPU: alignment, shortlist collision, unknown texel, duplicated content, latched palette, rebind");
}
