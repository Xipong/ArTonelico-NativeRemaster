#include "gs/at1_fmv_transaction.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace ps2::gs;
using namespace at1_fmv;

int main() {
    constexpr unsigned loop = 0x1e10000, source = 0x1400000;
    constexpr unsigned object = loop + 208, ready = object+56, descriptor = loop - 40 * 96;
    constexpr unsigned tbp = 0x3020, x = 1728 * 16, y = 1824 * 16;
    std::vector<std::uint8_t> ram(0x2000000);
    const auto put = [&](unsigned addr, std::uint32_t value) { std::memcpy(ram.data()+addr, &value, 4); };
    const StripSite site{loop, object, descriptor, 0};
    put(loop+20,tbp); put(loop+32,source | 0x20000000); put(loop+40,descriptor);
    put(loop+152,0x14d5f8); put(loop+160,0x14cec0); put(loop+192,0x14d034);
    put(object+200,31); put(object+412,0x3f800000); put(object+416,0x3f800000);
    put(object+88,24000); put(object+112,90000); // CRI local time, not the draw counter
    put(ready,source); put(ready+12,640); put(ready+16,448);
    put(0x592ac0,94);
    put(0x5922a0+94*20,0x990f58); put(0x5922a0+94*20+8,0x3f800000); put(0x5922a0+94*20+12,0x3f800000);
    std::memcpy(ram.data()+0x990f58,"movie/ed/ending20.sfd",22);
    const auto expected = [](unsigned px, unsigned py) { return (px*19+py*523) ^ 0x81000023u; };
    for (unsigned strip=0;strip<40;++strip) for (unsigned py=0;py<448;++py) for (unsigned col=0;col<16;++col)
        put(source+((strip*448+py)*16+col)*4,expected(strip*16+col,py));
    constexpr std::uint32_t rgba = 0x405c7b80; // keep non-neutral packet state; not PNG alpha
    for (unsigned i=0;i<4;++i) put(descriptor+4*i,(rgba>>(i*8))&255);
    put(descriptor+16,8); put(descriptor+20,8); put(descriptor+32,x); put(descriptor+36,y);
    put(descriptor+48,264); put(descriptor+52,448*16+8); put(descriptor+64,x+256); put(descriptor+68,y+448*16);
    put(descriptor+80,6);

    auto frame = capture(ram, site);
    assert(frame && frame->picture == 31 && frame->source_picture == 90 && frame->source_rate == 24000 &&
           frame->pixels.size() == 640*448);
    put(object+112,0xffffffffu);
    assert(capture(ram,site)->source_picture == subtitles::no_picture);
    put(object+112,90001);
    assert(capture(ram,site)->source_picture == subtitles::no_picture);
    put(object+112,0); // next decoded pass may restart without changing the guest draw counter
    assert(capture(ram,site)->source_picture == 0 && capture(ram,site)->picture == 31);
    for (unsigned py=0;py<448;++py) for (unsigned px=0;px<640;++px)
        assert(frame->pixels[py*640+px] == expected(px,py));
    for (const auto bad : {StripSite{loop,object,descriptor,1}, StripSite{loop+16,object,descriptor,0},
                           StripSite{loop,object,descriptor+96,0}, StripSite{loop,object+16,descriptor,0}})
        assert(!capture(ram,bad));
    const auto refuse = [&](unsigned addr, unsigned old, unsigned bad) {
        put(addr,bad); assert(!capture(ram,site)); put(addr,old);
    };
    refuse(0x592ac0,94,85);
    refuse(ready+12,640,320); refuse(ready+16,448,224);
    refuse(ready,source,0); refuse(object+208,0,1); refuse(object+412,0x3f800000,0x40000000);
    refuse(loop+152,0x14d5f8,0x14d5ec); refuse(loop+192,0x14d034,0x14ced8);
    refuse(ready,source,0x1fffff0); refuse(descriptor+80,6,5); refuse(descriptor+48,264,256);
    assert(!capture(std::span(ram).first(object+205),site));
    put(source,0);
    assert(frame->pixels.front() == expected(0,0));
    const auto next = capture(ram,site);
    assert(next && next->pixels.front() == 0 && next->picture == frame->picture);

    State state{};
    state.prim=0x156; state.prmodecont=1; state.colclamp=1;
    auto &ctx=state.ctx[0];
    ctx.frame=(10ull<<16)|(1ull<<24)|140; ctx.xyoffset=(std::uint64_t(y)<<32)|x;
    ctx.scissor=(447ull<<48)|(639ull<<16); ctx.tex1=0x60; ctx.clamp=5; ctx.alpha=0x44;
    ctx.test=0x30001; ctx.zbuf=1ull<<32;
    ctx.tex0=tbp|(1ull<<14)|(6ull<<26)|(9ull<<30)|(1ull<<34);
    const auto rgbaq = [&](Vertex &v) {
        v.r=std::uint8_t(rgba); v.g=std::uint8_t(rgba>>8); v.b=std::uint8_t(rgba>>16); v.a=std::uint8_t(rgba>>24);
    };
    Vertex verts[2]{};
    verts[0].x=x; verts[1].x=x+256; verts[0].y=y; verts[1].y=y+448*16;
    verts[0].u=verts[0].v=8; verts[1].u=264; verts[1].v=448*16+8;
    verts[0].z=verts[1].z=99; rgbaq(verts[0]); rgbaq(verts[1]);
    const auto quad = expand(*frame,state,verts);
    assert(quad && quad->vertices[1].x==x+640*16 && quad->vertices[1].u==640*16+8);
    assert(quad->state.ctx[0].tex0==((ctx.tex0&~(15ull<<26))|(10ull<<26)));
    assert(quad->state.ctx[0].alpha==ctx.alpha && quad->state.ctx[0].test==ctx.test);
    assert(quad->state.ctx[0].zbuf==ctx.zbuf && quad->state.ctx[0].scissor==ctx.scissor);
    assert(quad->vertices[1].y==verts[1].y && quad->vertices[1].z==99 && quad->vertices[1].a==64);
    const auto refuse_state = [&](auto change) { auto bad=state; change(bad); assert(!expand(*frame,bad,verts)); };
    refuse_state([](auto &p){p.prim=0x116;});
    refuse_state([](auto &p){p.ctx[0].clamp=2;});
    refuse_state([](auto &p){p.ctx[0].tex1|=4;});
    refuse_state([](auto &p){p.ctx[0].tex0^=1;});
    refuse_state([](auto &p){p.ctx[0].xyoffset^=1;});
    refuse_state([](auto &p){p.ctx[0].scissor^=1;});
    refuse_state([](auto &p){p.ctx[0].zbuf=0;});
    refuse_state([](auto &p){p.ctx[0].test=0x70000;});
    refuse_state([](auto &p){p.ctx[0].frame=(p.ctx[0].frame&~511u)|350;});
    // Exact state observed through the Windows AT_OP01 GIF replay. This is
    // a different admit branch from the offscreen ENDING20 masked-depth case.
    auto opening = *frame;
    opening.record=35;
    opening.tbp=0x2cc0;
    auto opening_state=state;
    auto &oc=opening_state.ctx[0];
    oc.tex0=0x2000000658006cc0ull;
    oc.zbuf=0x0a000118;
    oc.test=0x30000;
    oc.clamp=oc.tex1=0;
    for (const unsigned bank : {0u,140u}) {
        oc.frame=0x10a0000|bank;
        const auto draw=expand(opening,opening_state,verts);
        assert(draw && draw->state.ctx[0].zbuf==oc.zbuf && draw->state.ctx[0].test==oc.test);
    }
    // The same proven color/CLUT/Z footprint also works for an ending and
    // for a 2x producer whose first strip covers 32 logical columns.
    opening.record=96;
    assert(expand(opening,opening_state,verts));
    opening.record=92;
    opening.pixels.resize(320*224);
    auto roll_state=opening_state;
    roll_state.ctx[0].tex0=(oc.tex0 & ~(15ull<<30)) | (8ull<<30);
    Vertex half[]{verts[0],verts[1]};
    half[0].u=half[0].v=4;
    half[1].u=16*16+4;
    half[1].v=224*16+4;
    half[1].x=x+32*16;
    assert(expand(opening,roll_state,half));
    roll_state.ctx[0].tex1=0x60;
    assert(!expand(opening,roll_state,half));
    opening.pixels.resize(width*height);
    opening.record=35;
    for (const auto bad : {0x0a000140ull,0x0a00008cull,0x00000118ull,0x0a0001e0ull}) {
        auto changed=opening_state; changed.ctx[0].zbuf=bad;
        assert(!expand(opening,changed,verts));
    }
    { auto changed=opening_state; changed.ctx[0].tex0|=1ull<<37; assert(!expand(opening,changed,verts)); }
    { auto changed=opening_state; changed.ctx[0].test=0x50000; assert(!expand(opening,changed,verts)); }
    unsigned emitted=0;
    const auto sink = [&](const State &,const Vertex (&v)[2],std::shared_ptr<const at1::hd::Image> im) {
        assert(v[1].x==x+640*16 && im->width==640 && im->height==448 && im->format==4);
        assert(im->blocks.front()==expected(0,0) && im->blocks.back()==expected(639,447));
        ++emitted;
    };
    ++verts[0].a; assert(!expand(*frame,state,verts));
    --verts[0].a; assert(expand(*frame,state,verts));
    auto duplicate = *frame;
    duplicate.picture++;
    FrameMaterial materials;
    auto image = materials.take(*frame);
    assert(image && materials.take(duplicate)==image);
    assert(!expand(*frame,state,verts) && duplicate.pixels.empty());
    FrameReplay replay{image};
    for (unsigned i=0;i<strip_count;++i) replay.kick(state,verts,sink);
    assert(replay.consumed==strip_count && emitted==1);
    std::puts("PASS FMV: retail source gate, 286720 CT32 texels, immutable ownership, authenticated packet expansion and refusals");

    std::vector<std::uint8_t> wire{'A','T','1','F','M','V','0','1'};
    wire.insert(wire.end(),subtitles::retail_elf.begin(),subtitles::retail_elf.end());
    const auto append = [&](std::initializer_list<unsigned> words) {
        for (unsigned word : words) for (unsigned char lane=0; lane<4; ++lane)
            wire.push_back(static_cast<std::uint8_t>(word>>(lane*8)));
    };
    append({1,97,30000,1800,1000,640,448});
    wire.resize(wire.size()+32,0x73); // SFD source binding is checked by the disc consumer
    append({1,29,107,12,13,2,1});
    wire.insert(wire.end(),{110,255,255,0});
    auto tracks=subtitles::parse(wire);
    assert(tracks && tracks->size()==1);
    const auto &track=tracks->front();
    std::vector<std::uint32_t> written(640*448,0x82102030u);
    for (unsigned n : {28u,107u,subtitles::no_picture})
        assert(!subtitles::apply(track,97,n,30000,640,448,written));
    assert(!subtitles::apply(track,92,29,30000,640,448,written));
    assert(!subtitles::apply(track,97,29,24000,640,448,written));
    assert(subtitles::apply(track,97,29,30000,640,448,written));
    for (unsigned i=0; i<written.size(); ++i)
        assert(written[i]==(i==13*640+12 ? 0x826e6e6eu : 0x82102030u));
    assert(!subtitles::parse(std::span(wire).first(wire.size()-1)));
    { auto bad=wire; bad[8]^=1; assert(!subtitles::parse(bad)); }
    { auto bad=wire; bad[44]=92; assert(!subtitles::parse(bad)); }
    { auto bad=wire; bad.push_back(0); assert(!subtitles::parse(bad)); }
}
