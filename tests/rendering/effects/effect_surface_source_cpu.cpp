#include "at1_effect_surface_source.hpp"
#include "at1_surface_geometry_source.hpp"
#include <cmath>
#include "../../fixtures/retail_ee_image.hpp"
#include "../../native_image_source_fixture.hpp"
#include <iostream>
#include <random>
#include <vector>

#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {

bool preempt(Cpu&){throw std::runtime_error("unexpected surface preemption");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected surface breakpoint");}

}
using namespace ps2;
namespace {
namespace surfaces=at1::surface_resources;namespace display=at1::display_resources;
constexpr unsigned writer=0x1700000,packet=0x1710000,record=0x1720000,actor=0x1730000,stack=0x1e00000,gp=0x100000;
constexpr unsigned effect_writer=0xade9c0;
constexpr unsigned returned=0x12345678;
unsigned checks{},cases{};bool candidate{};
std::vector<screen_source::Draw> draws,expected_draws;
std::vector<screen_source::TriangleRun> runs;
std::vector<surfaces::Turn> turns;
std::vector<scene_source::WorldMaterial> materials;
std::vector<unsigned> calls;
struct SourceCall {
    unsigned target{};
    std::array<std::uint64_t,7> arguments{};
    std::array<std::uint8_t,320> actors{};
    std::array<std::uint8_t,80> source{};
    bool operator==(const SourceCall&) const=default;
};
std::vector<SourceCall> source_calls;
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
void callee(Cpu&,unsigned);
#include "effect_surface_aot.inc"

screen_source::Draw unpacked(bool strip,unsigned base=packet) {
    screen_source::Draw result;result.count=strip?4:2;
    const auto prim=unsigned(ld64(base)>>47)&2047u;
    result.topology=scene_source::WorldTopology(prim&7);result.textured=prim&16;
    result.fixed_uv=prim&256;result.blend=prim&64;
    result.texture.tex0=ld64(base+32)&scene_source::material_texture_fields;
    const auto rgba=(ld32(base+16)&255u)|((ld32(base+20)&255u)<<8)|
        ((ld32(base+24)&255u)<<16)|((ld32(base+28)&255u)<<24);
    for(unsigned i=0;i<result.count;++i) {
        const auto uv=base+48+32*i,xyz=uv+16;
        result.vertices[i]={ld32(xyz)&65535u,ld32(xyz+4)&65535u,ld32(xyz+8),rgba,
            ld32(uv)&16383u,ld32(uv+4)&16383u};
    }
    return result;
}
screen_source::Draw indexed_output() {
    screen_source::Draw result;result.count=4;result.topology=scene_source::WorldTopology::strip;
    result.textured=true;result.blend=true;result.fixed_uv=true;
    result.texture.tex0=ld64(packet+32)&scene_source::material_texture_fields;
    for(unsigned i=0;i<4;++i) {
        const auto uv=ld64(packet+40+16*i),xyz=ld64(packet+48+16*i);
        result.vertices[i]={unsigned(xyz)&65535u,unsigned(xyz>>16)&65535u,unsigned(xyz>>32),ld32(packet+24),
            unsigned(uv)&16383u,unsigned(uv>>16)&16383u};
        result.vertices[i].q=std::bit_cast<float>(ld32(packet+28));
    }
    return result;
}
void callee(Cpu &c,unsigned target) {
    calls.push_back(target);
    if(target==0x1119f0 || target==0x111f58) {
        const auto output=c.r[4].w[0],base=ld32(output);
        if(candidate) {if(target==0x1119f0)native_rectangle(c);else native_strip(c);}
        else {
            if(target==0x1119f0)oracle_rectangle(c);else oracle_strip(c);
            expected_draws.push_back(unpacked(target==0x111f58,base));st32(output,packet);st32(output+48,0);
        }
        return;
    }
    if(target==0x17b454){if(candidate)native_plain(c);else oracle_plain(c);return;}
    if(target==0x17b6cc){if(candidate)native_rotated(c);else oracle_rotated(c);return;}
    if(target==0x17bb2c){if(candidate)native_vertical(c);else oracle_vertical(c);return;}
    if(target==0x17bf44){if(candidate)native_horizontal(c);else oracle_horizontal(c);return;}
    if(target==0x17b1dc){if(candidate)native_clear(c);else oracle_clear(c);return;}
    if(target==0x17b348){if(candidate)native_restore(c);else oracle_restore(c);return;}
    if(target==0x33d6e0){oracle_setup(c);return;}
    if(target==0x33d8c8){oracle_fill(c);return;}
    // The setup's independent size helper selects only a retired address;
    // the test compares semantic policy after masking that address away.
    if(target==0x33efc0)c.r[2].d[0]=16;
    else if(target==0x3caf60 || target==0x3cae98) {
        const auto angle=std::bit_cast<float>(c.f[12]);
        c.f[0]=std::bit_cast<unsigned>(target==0x3caf60?std::sin(angle):std::cos(angle));
    } else if(target==0x10694c){
        if(candidate)throw std::runtime_error("native surface used retired packet transport");
        st32(c.r[4].w[0],packet);st32(c.r[4].w[0]+48,0);
    } else if(target==0x100cf4 || target==0x10d980 || target==0x100ffc || target==0x33fa78 || target==0x33dd00) {
        if(candidate)throw std::runtime_error("native surface used retired allocation/synchronization");
        if(target==0x100cf4)set32(c.r[2],0x1234);
    } else if(target==0x126328 || target==0x127a0c || target==0x306630 || target==0x111844 ||
              target==0x10df5c || target==0x10e79c || target==0x10e8f8 || target==0x10ecdc ||
              target==0x10ed04 || target==0x10ddf0 || target==0x10de1c) {
        SourceCall call;call.target=target;
        for(unsigned i=0;i<7;++i)call.arguments[i]=c.r[4+i].d[0];
        // Only actual arguments are part of each source ABI; remaining
        // caller-saved registers legitimately differ after retired setup.
        const unsigned count=target==0x111844 || target==0x127a0c || target==0x306630 ? 2 :
            target==0x126328 || target==0x10ddf0 || target==0x10de1c ? 1 : target==0x10df5c ? 4 : target==0x10ed04 ? 5 : 3;
        std::fill(call.arguments.begin()+count,call.arguments.end(),0);
        std::copy_n(g_ram+actor,call.actors.size(),call.actors.begin());
        if(target==0x111844)std::copy_n(g_ram+c.r[5].w[0],call.source.size(),call.source.begin());
        source_calls.push_back(call);
    }
    else if(target!=0x10d954 && target!=0x10cbd4 && target!=0x10cd80)
        throw std::runtime_error("unexpected surface callee "+std::to_string(target));
    c.pc=c.r[31].w[0];
}
Cpu cpu(unsigned source=record) {
    st32(writer,packet);st32(writer+4,packet);st32(writer+48,0);
    st32(effect_writer,packet);st32(effect_writer+4,packet);st32(effect_writer+48,0);
    Cpu c{};c.budget=1000000;set32(c.r[29],stack);set32(c.r[31],returned);
    set32(c.r[4],writer);set32(c.r[5],source);set32(c.r[28],gp);c.r[6].d[0]=0x620200000ull;
    for(unsigned i=16;i<24;++i)c.r[i].d[0]=0x1000000ull+i;
    draws.clear();runs.clear();expected_draws.clear();turns.clear();materials.clear();calls.clear();source_calls.clear();return c;
}
void equal(const screen_source::Draw &a,const screen_source::Draw &b) {
    check(a.count==b.count && a.topology==b.topology,"surface topology differs from retail");
    check(a.textured==b.textured && a.blend==b.blend && a.fixed_uv==b.fixed_uv,"surface style differs from retail");
    check(a.texture.tex0==b.texture.tex0,"surface sampling policy differs from retail");
    for(unsigned i=0;i<a.count;++i) {
        const auto &x=a.vertices[i],&y=b.vertices[i];
        check(x.x==y.x && x.y==y.y && x.z==y.z,"surface source position differs from retail");
        check(x.u==y.u && x.v==y.v && x.rgba==y.rgba && std::bit_cast<unsigned>(x.q)==std::bit_cast<unsigned>(y.q),
            "surface source UV/color differs from retail");
    }
}
void unchanged(const Cpu &old,const Cpu &now) {
    check(old.pc==now.pc && old.r[29].d[0]==now.r[29].d[0],"surface return ABI changed");
    for(unsigned i=16;i<24;++i)check(old.r[i].d[0]==now.r[i].d[0],"surface callee register changed");
}
void dimensions(unsigned w,unsigned h){st16(gp-26614,w);st16(gp-26612,h);}
}

int main(int argc,char **argv){try {
    check(argc==2,"retail ELF required");
    ee_fixture::load_retail_payload(argv[1],g_ram);
    source_memory_revision::replace_ram(g_ram);
    const std::vector<std::uint8_t> retail(g_ram,g_ram+kRamSize);
    screen_source::submit_run=+[](Cpu&,screen_source::TriangleRun run){runs.push_back(std::move(run));return true;};
    screen_source::submit=+[](Cpu&,const screen_source::Draw &draw){draws.push_back(draw);return true;};
    surfaces::consumer=+[](const surfaces::Turn &turn){turns.push_back(turn);return true;};
    at1_geometry::world_material=+[](Cpu&,unsigned,const scene_source::WorldMaterial &material){materials.push_back(material);return true;};
    at1_display_source::owner.initialize(writer,1,{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},{640,448,true,false});

    for(auto shape:std::array<std::array<unsigned,2>,5>{{{32,16},{255,127},{256,256},{512,256},{2048,2048}}}) {
        dimensions(shape[0],shape[1]);auto old=cpu();set32(old.r[5],0x1234);oracle_clear(old);
        std::array<std::uint64_t,8> policy{};
        for(unsigned i=0;i<8;++i)policy[i]=ld64(packet+16+16*i);
        auto native=cpu();set32(native.r[5],0x1234);std::fill(g_spr,g_spr+kScratchpadSize,0xa5);native_clear(native);
        unchanged(old,native);check(turns.size()==1 && materials.size()==1,"source clear ordering");
        const auto &turn=turns[0];const auto lease=turn.resources;
        check(turn.context_mask==1 && turn.clear.enabled && !turn.clear.rgba && turn.initializing &&
            lease->spec.width==shape[0] && lease->spec.height==shape[1] && lease->spec.color==display::ColorFormat::rgb8_alpha1 &&
            lease->spec.depth==display::DepthFormat::unsigned32,"source clear resource policy");
        const auto &value=materials[0].values;const auto &context=value.contexts[0];
        check(context.origin_value==policy[2] && context.scissor_value==policy[3] && context.test_value==policy[7],"source clear origin/scissor/test differs");
        check((context.color_value&0xff000000ull)==(policy[0]&0xff000000ull) &&
              (context.depth_value&0x10f000000ull)==(policy[1]&0x10f000000ull),"source clear color/depth policy differs");
        check((policy[4]&1)==1,"source clear unexpectedly overrides explicit primitive attributes");
        check(value.color_clamp_value==(policy[5]&1) && value.dither_value==(policy[6]&1),"source clear clamp/dither differs");
        check(ld32(writer)==packet && !ld32(writer+48),"source clear touched the old writer");
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xa5;}),"source clear emitted old scratch output");
        for(unsigned bank:{0u,1u}) {
            auto environment=cpu();set32(environment.r[4],0xade670+(bank?96:464));
            set32(environment.r[5],1);set32(environment.r[6],640);set32(environment.r[7],448);
            set32(environment.r[8],2);set32(environment.r[9],58);oracle_setup(environment);
        }
        auto restored_old=cpu();oracle_restore(restored_old);
        for(unsigned i=0;i<8;++i)policy[i]=ld64(packet+16+16*i);
        native=cpu();native_restore(native);unchanged(restored_old,native);
        check(turns.size()==1 && turns[0].restore_display && turns[0].context_mask==1 &&
              at1_surface_source::selection().surface==lease->color.value,"restore did not select the painted lease");
        const auto &restored=materials[0].values;
        check(restored.contexts[0].test_value==policy[7] &&
              (restored.contexts[0].depth_value&0x10f000000ull)==(policy[1]&0x10f000000ull) &&
              restored.contexts[0].origin_value==policy[2] && restored.contexts[0].scissor_value==policy[3] &&
              (policy[4]&1)==1 &&
              restored.dither_value==(policy[6]&1) && restored.color_clamp_value==(policy[5]&1),
              "display restore inherited policy differs from retail");
        ++cases;
    }
    dimensions(256,256);auto setup=cpu();native_clear(setup);setup=cpu();native_restore(setup);
    const auto surface=at1_surface_source::selection();std::mt19937 random(10717);
    for(bool strip:{false,true})for(unsigned variant=0;variant<64;++variant) {
        for(unsigned i=0;i<36;++i)st32(record+4*i,random());
        for(unsigned i=0;i<(strip?4u:2u);++i)st32(record+(strip?80+16*i:32+32*i)+12,0);
        auto old=cpu();if(strip)oracle_strip(old);else oracle_rectangle(old);const auto expected=unpacked(strip);
        auto native=cpu();std::fill(g_spr,g_spr+kScratchpadSize,0xa5);if(strip)native_strip(native);else native_rectangle(native);
        check(draws.size()==1,"native surface draw count");equal(expected,draws[0]);unchanged(old,native);
        check(draws[0].texture.surface==surface.surface && draws[0].surface_lease==surface.lease,"surface texture lifetime changed");
        check(ld32(writer)==packet && !ld32(writer+48),"native surface touched the old writer");++cases;
    }
    // The rotated sprite has already applied its bias before calling
    // 1122A8, which preserves s1 while the resource callback may yield.
    for(const unsigned ra:{0x115ff0u,returned}) {
        constexpr unsigned index=25,descriptor=0xadeae0+320*index;
        st16(record+4,index);st16(actor,index);st16(actor+14,0x0102);
        st64(descriptor+32,0x900005dd400000ull);
        st16(descriptor+16,6);st16(descriptor+304,0);st16(descriptor+306,0);
        st32(0xc26534,7);
        native_image_fixture::publish(descriptor,0);
        constexpr std::array<std::uint8_t,16*6*2> colors{};
        native_image_fixture::publish({{descriptor,1,0},16,6,2,colors});
        auto input=cpu();set32(input.r[29],record);set32(input.r[31],ra);set32(input.r[17],actor);
        native_indexed(input);
        check(draws.size()==1 && draws[0].texture.palette.image==scene_source::ImageSource{descriptor,1,0} &&
              draws[0].texture.palette.row==(ra==0x115ff0 ? 2u : 7u) && ld32(0xc26534)==7,
              "indexed quad lost explicit biased row or changed inherited unrelated row");
        check(input.r[29].w[0]==record && input.r[17].w[0]==actor && input.pc==ra,"indexed quad changed its authored stack");
        ++cases;
    }
    for(unsigned index:{4u,8u})for(unsigned width:{256u,512u})for(unsigned variant=0;variant<24;++variant) {
        for(unsigned i=0;i<23;++i)st16(record+2*i,random());st16(record+4,index);
        const auto descriptor=0xadeae0+320*index;
        const auto policy=(10ull<<20)|(std::uint64_t(width==256?8:9)<<26)|(8ull<<30)|(1ull<<34);
        st32(descriptor,variant&1?0xffffffffu:0);st16(descriptor+16,0);st64(descriptor+32,policy);
        st64(0xa7a778,random()|(std::uint64_t(std::bit_cast<unsigned>(0.5f+variant*0.1f))<<32));
        auto capture=surfaces::create(0x182cb80000ull+width,1,{width,256,display::ColorFormat::rgba5551,display::DepthFormat::unsigned16});
        at1_surface_source::select_texture(capture);
        auto old=cpu();oracle_indexed(old);const auto expected=indexed_output();
        auto callbacks=calls;
        if(index!=4) {
            // Residency is now a TIM2 publication. The placement callback is
            // gone, while a cold image must still request the source upload.
            native_image_fixture::seed(descriptor);
            std::erase(callbacks,0x10d954u);
        }
        auto native=cpu();native_indexed(native);unchanged(old,native);
        check(draws.size()==1,"indexed surface did not publish one strip");equal(expected,draws[0]);
        if(index==4) {
            check(calls.empty(),"captured surface entered removed residency callbacks");
            check(draws[0].texture.surface==capture->color.value && draws[0].surface_lease==capture,"captured surface owner differs");
        } else {
            check(calls==callbacks,"indexed image changed resource callback order");
            check(draws[0].texture.image.object==descriptor && !draws[0].texture.surface,"indexed image lost its native owner");
        }
        check(ld32(writer)==packet && !ld32(writer+48),"indexed surface touched retired output");++cases;
        if(index==4 && !variant) {
            // A rotated and shrinking 183670 capture. No change to its
            // interior; even the distant corners must blend exactly once.
            for(int i=0;i<4;++i) {
                const int u=(i&1)?1:-1,v=(i&2)?1:-1;
                st16(record+6+10*i,(i&1)*width*16+8);st16(record+8+10*i,(i>>1)*256*16+8);
                st16(record+10+10*i,32768+(291*u+68*v)*16);
                st16(record+12+10*i,32768+(-97*u+204*v)*16);
            }
            auto original=cpu();oracle_indexed(original);const auto baseline=indexed_output();
            st8(actor+34,1);
            for(auto preset:{6u,7u})for(auto scale:{1.f,.75f,.5f})
            for(auto ra:{0x183798u,0x115ff0u})for(auto offset:{0u,96u}) {
                ::at1::camera::publish_x_scale(scale);
                auto overlay=cpu();set32(overlay.r[31],ra);set32(overlay.r[29],record-offset);
                set32(overlay.r[18],actor);st8(actor+35,preset);
                native_indexed(overlay);
                if(preset!=7 || ra!=0x183798 || offset!=96) {
                    check(draws.size()==1 && runs.empty(),"vortex treatment escaped the battle capture");
                    equal(baseline,draws[0]);continue;
                }
                check(draws.empty() && runs.size()==1,"vortex split its surface publication");
                const auto &run=runs[0];
                check(run.draw.surface_lease==capture && run.draw.blend && run.draw.projection==screen_source::Projection::scene &&
                      run.topology==screen_source::TriangleRun::Topology::indexed,"vortex capture policy");
                for(const auto &v:baseline.vertices)
                    check(std::ranges::find(run.vertices,v)!=run.vertices.end(),"vortex stretched a source corner");
                for(const auto &v:run.vertices)
                    check(v.u>=8 && v.u<=width*16+8 && v.v>=8 && v.v<=256*16+8 &&
                          v.rgba==baseline.vertices[0].rgba,"vortex exceeded capture or changed tint");
                for(int x:{-319,3,319})for(int y:{-223,5,223}) {
                    unsigned covers=0;
                    for(const auto &face:run.indices) {
                        const auto edge=[&](int i,int j) {
                            const auto &a=run.vertices.at(face[i]),&b=run.vertices.at(face[j]);
                            const double dx=32768+x*16/scale-a.x,dy=32768+y*16.-a.y;
                            return (int(b.x)-int(a.x))*dy-(int(b.y)-int(a.y))*dx;
                        };
                        const auto a=edge(0,1),b=edge(1,2),c=edge(2,0);
                        covers+=(a>0 && b>0 && c>0) || (a<0 && b<0 && c<0);
                    }
                    check(covers==1,"vortex left a gap or overlapped at the aperture");
                }
                st16(record+6,9); // nonrectangular UVs are not this effect
                auto other=cpu();set32(other.r[31],ra);set32(other.r[29],record-offset);
                set32(other.r[18],actor);native_indexed(other);
                check(draws.size()==1 && runs.empty(),"vortex extended an unfamiliar UV layout");
                st16(record+6,8);
                ++cases;
            }
            ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
        }
    }
    at1_surface_source::select_texture(surface.surface,surface.lease);
    for(bool strip:{false,true})for(unsigned mask=0;mask<(strip?4u:2u);++mask) {
        for(unsigned i=0;i<(strip?4u:2u);++i)
            st32(record+(strip?80+16*i:32+32*i)+12,i+2>=(strip?4u:2u) && (mask&(1u<<(strip?i-2:0)))?0x8000:0);
        auto old=cpu();if(strip)oracle_strip(old);else oracle_rectangle(old);const auto expected=unpacked(strip);
        auto native=cpu();if(strip)native_strip(native);else native_rectangle(native);
        unsigned triangles=0;
        for(const auto &draw:draws)if(!draw.material_only)triangles+=draw.count==4?2:1;
        check(triangles==(strip?2u-std::popcount(mask):1u-mask),"source ADC suppression changed");
        for(const auto &draw:draws)if(!draw.material_only && strip && draw.count==3) {
            const auto first=mask==1?1u:0u;
            for(unsigned i=0;i<3;++i)check(draw.vertices[i].x==expected.vertices[first+i].x &&
                draw.vertices[i].y==expected.vertices[first+i].y,"source ADC strip retained the wrong vertices");
        }
        ++cases;
    }
    for(unsigned offset=31960;offset<=32040;offset+=4)st32(0xa80000-offset,std::bit_cast<unsigned>(1.f));
    st32(0xa80000-32028,std::bit_cast<unsigned>(0.017453292f));
    for(unsigned kind=0;kind<4;++kind)for(unsigned mode=0;mode<2;++mode)for(unsigned variant=0;variant<6;++variant) {
        dimensions(32,16);st8(gp-26615,mode);st16(actor+12,320+variant);st16(actor+14,224-variant);
        st16(actor+16,31);st32(actor+116,0x80804020);st32(actor+140,std::bit_cast<unsigned>(0.5f+variant*0.1f));
        st32(actor+144,std::bit_cast<unsigned>(0.7f+variant*0.1f));st32(actor+148,0);
        auto c=cpu();native_clear(c);c=cpu();native_restore(c);
        const auto run=[&](bool native) {
            candidate=native;auto c=cpu(actor);c.r[7].d[0]=variant?19:0;c.r[8].d[0]=11;c.r[9].d[0]=7;
            switch(kind) {
            case 0:if(native)native_plain(c);else oracle_plain(c);break;
            case 1:if(native)native_rotated(c);else oracle_rotated(c);break;
            case 2:if(native)native_vertical(c);else oracle_vertical(c);break;
            default:if(native)native_horizontal(c);else oracle_horizontal(c);break;
            }
            return c;
        };
        const auto old=run(false);const auto expected=expected_draws;
        const auto native=run(true);unchanged(old,native);check(expected.size()==draws.size(),"effect surface strip count differs");
        for(unsigned i=0;i<draws.size();++i)equal(expected[i],draws[i]);++cases;
    }
    // Execute all four complete surface owners, including modes 36 and 37.
    // Their external painters/material helpers expose real source arguments;
    // clear, restore, corner math and every final shape run in both versions.
    for(unsigned family=0;family<4;++family)for(unsigned variant=0;variant<5;++variant) {
        const auto run=[&](bool native) {
            candidate=native;std::copy(retail.begin(),retail.end(),g_ram);source_memory_revision::replace_ram(g_ram);
            dimensions(32,16);st8(gp-26615,variant&1);st8(gp-26610,5);st8(gp-26609,4);
            st16(gp-26608,variant&1);st8(gp-26616,(variant>>1)&1);
            for(unsigned i=0;i<4;++i)st16(gp-26606+2*i,10+i*20);
            for(unsigned n=0;n<2;++n) {
                const auto p=actor+160*n;
                st16(p+12,301+n*7);st16(p+14,211-n*5);st32(p+16,31+n);
                st32(p+116,0x60704120u+n);st8(p+131,3);st32(p+140,std::bit_cast<unsigned>(0.75f));
                st32(p+144,std::bit_cast<unsigned>(0.875f));st32(p+148,0);
                st32(record+4*n,variant<4?variant:0);
            }
            for(unsigned bank:{0u,1u}) {
                auto e=cpu();set32(e.r[4],0xade670+(bank?96:464));set32(e.r[5],1);set32(e.r[6],640);
                set32(e.r[7],448);set32(e.r[8],2);set32(e.r[9],58);oracle_setup(e);
            }
            auto c=cpu();set32(c.r[4],actor);set32(c.r[5],variant<4?variant:0);set32(c.r[6],variant==4?0xffffffffu:1);
            set32(c.r[7],13);set32(c.r[8],7);set32(c.r[9],11);set32(c.r[10],17);
            if(family==2){set32(c.r[5],record);set32(c.r[7],variant==4?0xffffffffu:1);}
            if(family==3){set32(c.r[5],2);set32(c.r[6],record);set32(c.r[7],variant==4?0xffffffffu:1);}
            switch(family) {
            case 0:if(native)native_single_owner(c);else oracle_single_owner(c);break;
            case 1:if(native)native_offset_owner(c);else oracle_offset_owner(c);break;
            case 2:if(native)native_external_owner(c);else oracle_external_owner(c);break;
            default:if(native)native_layer_owner(c);else oracle_layer_owner(c);break;
            }
            return c;
        };
        const auto old=run(false);const auto expected=expected_draws;const auto expected_calls=source_calls;
        const std::vector<std::uint8_t> actors(g_ram+actor,g_ram+actor+320);
        const auto native=run(true);unchanged(old,native);
        check(source_calls==expected_calls,"complete effect owner changed source callbacks or actor state");
        check(std::equal(actors.begin(),actors.end(),g_ram+actor),"complete effect owner changed final actor state");
        check(turns.size()==2 && turns[0].resources && turns[0].clear.enabled && turns[1].restore_display,
              "complete effect owner lost its target lifetime");
        check(draws.size()==expected.size(),"complete effect owner lost surface geometry");
        for(unsigned i=0;i<draws.size();++i) {
            equal(expected[i],draws[i]);check(draws[i].texture.surface==turns[0].resources->color.value,
                "complete effect owner sampled a different attachment");
        }
        check(ld32(effect_writer)==packet && !ld32(effect_writer+48),"complete native owner touched old writer");++cases;
    }
    dimensions(32,16);auto source=cpu();native_clear(source);source=cpu();native_restore(source);
    const auto saved_surfaces=surfaces::snapshot();const auto saved_selection=at1_surface_source::snapshot();
    scene_source::world_epoch=2;surfaces::restore(saved_surfaces,2);at1_surface_source::restore(saved_selection);
    auto c=cpu(actor);const auto pc=c.pc;at1_effect_surface_source::begin(c);
    check(c.pc==pc,"restored native surface skipped its writer");
    check(at1_surface_source::selection().epoch==2,"surface restore retained old RAM epoch");
    dimensions(2049,16);bool bad_extent=false;
    try {auto invalid=cpu();native_clear(invalid);}catch(const std::runtime_error&){bad_extent=true;}
    check(bad_extent && turns.empty(),"effect surface exceeded the source scissor domain");dimensions(32,16);
    for(unsigned address:{0x1799b0u,0x9a0b58u}) {
        const auto saved=g_ram[address];st8(address,saved^1);bool stopped=false;
        try {auto changed=cpu();native_clear(changed);}catch(const std::runtime_error&){stopped=true;}
        check(stopped && turns.empty(),"mutated effect source or policy was accepted");st8(address,saved);
    }
    const auto byte=g_ram[0x1119f0];st8(0x1119f0,byte^1);bool refused=false;
    try {c=cpu();native_rectangle(c);}catch(const std::runtime_error&){refused=true;}
    check(refused && draws.empty(),"mutated surface source was accepted");st8(0x1119f0,byte);
    std::cout<<"PASS source surfaces "<<cases<<" cases "<<checks<<" checks\n";
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
