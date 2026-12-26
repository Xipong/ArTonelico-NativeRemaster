// Compare the executed retail source with the executed final native source.
// Original packet output exists only inside this independent generated oracle.
#include "at1_font_source.hpp"
#include "ps2/generated.hpp"
#include <bit>
#include "../../fixtures/retail_ee_image.hpp"
#include <iostream>
#include <random>
#include <vector>

#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {

bool preempt(Cpu &){throw std::runtime_error("unexpected font preemption");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected font breakpoint");}

}
using namespace ps2;
namespace {
constexpr unsigned queue=0x1700000,packet=0x1710000,source=0x1720000,font=0x1730000,stack=0x1e00000;
constexpr unsigned returned=0x12345678;
std::vector<screen_source::Draw> draws;
unsigned checks{},rng_calls{},cases{},parts_finished{},remaining_parts{};
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
void test_callee(Cpu &,unsigned);
#include "font_aot.inc"
void test_callee(Cpu &c,unsigned target) {
    switch(target) {
    case 0x10694c:st32(queue,packet);st32(queue+48,0);c.pc=c.r[31].w[0];return;
    case 0x3d25e8:oracle_unsigned_float(c);return;
    case 0x3d4950:oracle_classify_float(c);return;
    case 0x3d5f00:set32(c.r[2],0x10203467u*(++rng_calls));c.pc=c.r[31].w[0];return;
    default:throw std::runtime_error("unexpected font source callee "+std::to_string(target));
    }
}
Cpu cpu() {
    st32(queue,packet);st32(queue+4,packet);st32(queue+48,0);
    Cpu c{};c.budget=1000000;c.r[29].w[0]=stack;c.r[31].w[0]=returned;
    c.r[4].w[0]=queue;c.r[5].w[0]=font;c.r[6].w[0]=source;
    rng_calls=0;draws.clear();return c;
}
void vertex(const screen_source::Vertex &v,unsigned at,unsigned rgba,bool uv) {
    const auto xy=ld64(at+(uv?8:0));
    check(v.x==(xy&65535) && v.y==((xy>>16)&65535) && v.z==unsigned(xy>>32),"font source position differs from retail");
    check(v.rgba==rgba,"font source color differs from retail");
    if(uv){const auto coord=ld64(at);check(v.u==(coord&16383) && v.v==((coord>>16)&16383),"font source texture coordinates differ from retail");}
}
void textured(unsigned count) {
    check(draws.size()==count,"font source rectangle count");
    for(unsigned i=0;i<count;++i) {
        const auto &draw=draws[i];
        check(draw.count==2 && draw.textured && draw.blend && draw.fixed_uv,"font source style");
        check(draw.texture.tex0==ld64(packet+24),"font source texture material");
        vertex(draw.vertices[0],packet+64+32*i,ld32(packet+32),true);
        vertex(draw.vertices[1],packet+80+32*i,ld32(packet+32),true);
        check(draw.material.second_context==false,"font material context");
    }
}
}
int main(int argc,char **argv){try{
    check(argc==2,"retail ELF required");
    ee_fixture::load_retail_payload(argv[1],g_ram);
    screen_source::submit.store(+[](Cpu&,const screen_source::Draw &draw){draws.push_back(draw);return true;});
    st64(at1_glyph_cache::descriptor+32,(20ull<<20)|(9ull<<26)|(9ull<<30));
    st32(0xa7a798,0x89abcdef);
    for(unsigned count:{0u,1u,2u,3u,7u,127u})for(unsigned scale:{37u,100u,163u})for(bool lines:{false,true}) {
        std::fill(g_ram+source,g_ram+source+2100,0);
        st32(source,32);st32(source+4,91);st32(source+8,177);st32(source+12,63);
        st16(source+60,scale);st16(source+62,scale+13);
        st16(font+22,384);st16(font+24,352);st16(font+174,97);st16(font+176,113);st16(font+48,lines);
        for(unsigned i=0;i<count;++i) {
            st32(source+64+16*i,1728*16+15+i*29);st32(source+68+16*i,1824*16+i*19);
            st32(source+72+16*i,i*23%441);st8(source+76+16*i,i%10);st16(font+130+2*(i%10),430+i%10*352);
        }
        auto old=cpu();st32(source+2096,count);oracle_glyphs(old);
        auto value=cpu();st32(source+2096,count);native_glyphs(value);
        check(value.pc==old.pc && value.r[29].d[0]==old.r[29].d[0] && value.r[2].d[0]==old.r[2].d[0] && ld32(source+2096)==0,"glyph continuation/count");
        textured(count);++cases;
        for(unsigned i=0;i<count;++i) {
            const auto slot=i*23%441,x=slot%21*24,y=slot/21*24+1;
            check(draws[i].sample_u[0]==x && draws[i].sample_u[1]==x+24 &&
                  draws[i].sample_v[0]==y && draws[i].sample_v[1]==y+24,
                  "scaled glyph samples a neighbouring cache cell");
        }
        // The optional ordered sink sees the same retail rectangles at each
        // source position, with a decrementing continuation and final seal.
        static const screen_source::RectangleParts parts{
            +[](Cpu&,const screen_source::Draw &draw,unsigned remaining) {
                check(remaining && remaining==remaining_parts--,"glyph part order");
                draws.push_back(draw);return true;
            },
            +[]() noexcept {++parts_finished;}
        };
        screen_source::rectangle_parts.store(&parts);
        remaining_parts=count>2 ? count : 0u;
        const auto sealed=parts_finished;
        value=cpu();st32(source+2096,count);native_glyphs(value);
        check(!remaining_parts && parts_finished==sealed+(count>2 ? 1u : 0u),"glyph part seal");
        check(value.pc==old.pc && value.r[29].d[0]==old.r[29].d[0] &&
              value.r[2].d[0]==old.r[2].d[0] && ld32(source+2096)==0,"grouped glyph continuation/count");
        textured(count);++cases;
        screen_source::rectangle_parts.store(nullptr);
    }
    // Both positive non-integer scales and signed/large inputs execute the
    // retail conversion oracle; no host floating-point cast defines it.
    for(unsigned bits:{0u,0x80000000u,0x3eaaaaabu,0x3f800000u,0x4effffffu,0x4f000000u,0x4f800000u,0xbf800000u}) {
        auto c=cpu();c.f[12]=bits;oracle_unsigned_float(c);
        check(c.r[2].w[0]==at1_font_source::detail::unsigned_float(bits),"retail unsigned conversion differs");
    }
    constexpr unsigned descriptor=at1_texture_manager::descriptors+320;
    st64(descriptor+32,0);st16(descriptor+16,0);
    for(unsigned count:{1u,5u,254u})for(float scale:{0.25f,0.75f,1.0f,1.333333f,1.9f}) {
        st32(0xa7a764,81);st32(0xa7a768,113);st32(0xa7a774,151);
        st32(0xa76d54,std::bit_cast<unsigned>(scale));st32(0xa76d58,std::bit_cast<unsigned>(scale+0.125f));
        for(unsigned i=0;i<count;++i) {
            const auto glyph=source+20*i,record=stack+16*i;
            st16(glyph,1);st16(glyph+2,i%23);st16(glyph+4,i%17);st16(glyph+6,i%23+12);st16(glyph+8,i%17+13);
            st16(glyph+10,13);st16(glyph+12,14);st32(record,glyph);st16(record+8,i%640);st16(record+10,i%448);st8(record+12,103);
        }
        st64(stack+4128,81|(113u<<8)|(151u<<16));
        auto initial=cpu();initial.r[17].w[0]=1;initial.r[18].w[0]=count;initial.r[19].w[0]=count;initial.r[21].w[0]=count;initial.r[22].w[0]=queue;initial.r[15].w[0]=2*count;
        auto old=initial;oracle_numbers(old);auto value=initial;draws.clear();native_numbers(value);
        check(value.r[23].w[0]==old.r[23].w[0] && value.r[20].w[0]==old.r[20].w[0],"number source cursor");
        textured(count);++cases;
    }
    for(unsigned variant=0;variant<32;++variant) {
        st32(source,0x80000000u|variant*0x00010203u);
        for(unsigned i=0;i<6;++i)st16(source+4+2*i,(i%3==2)?65535u-variant:variant*7+i*19);
        auto old=cpu();old.r[5].w[0]=source;oracle_bar(old);
        auto value=cpu();value.r[5].w[0]=source;native_bar(value);
        check(draws.size()==1 && draws[0].blend && !draws[0].textured,"bar native style");
        vertex(draws[0].vertices[0],packet+32,ld32(packet+24),false);vertex(draws[0].vertices[1],packet+40,ld32(packet+24),false);
        check(value.pc==returned && value.r[29].w[0]==stack,"bar return");++cases;
        for(unsigned i=0;i<2;++i){st32(source+16*i,1728*16+variant*3+i*201);st32(source+16*i+4,1824*16+variant*5+i*319);st32(source+16*i+8,0xff123456u+i);}
        old=cpu();old.r[5].w[0]=source;old.r[6].w[0]=source+16;oracle_rectangle(old);
        check(rng_calls==4,"retail rectangle RNG calls");
        value=cpu();value.r[5].w[0]=source;value.r[6].w[0]=source+16;native_rectangle(value);
        check(rng_calls==4 && draws.size()==1 && !draws[0].blend && !draws[0].textured,"native rectangle RNG/style");
        const auto rgba=(ld32(packet+16)&255u)|((ld32(packet+20)&255u)<<8)|((ld32(packet+24)&255u)<<16)|((ld32(packet+28)&255u)<<24);
        for(unsigned i=0;i<2;++i){const auto &v=draws[0].vertices[i];const auto at=packet+32+16*i;
            check(v.x==(ld32(at)&65535) && v.y==(ld32(at+4)&65535) && v.z==ld32(at+8) && v.rgba==rgba,"native rectangle values");}
        check(value.pc==returned && value.r[29].w[0]==stack,"rectangle return");++cases;
    }
    // Cold proofs are invalidated only when a subscribed source changes.
    auto c=cpu();st32(source+2096,1);st32(0x131c2c,ld32(0x131c2c)^1);bool refused=false;
    try{native_glyphs(c);}catch(const std::runtime_error&){refused=true;}
    check(refused && draws.empty(),"changed source emitted a native glyph");
    std::cout<<"PASS source font cases="<<cases<<" checks="<<checks<<" retail geometry/material/RNG/continuation exact\n";
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
