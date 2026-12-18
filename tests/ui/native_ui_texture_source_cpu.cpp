// Execute the complete retail authors and their production native translations.
// Resource calls are controlled boundaries. Retail output
// is only the oracle; native draws must carry immutable source values and leave
// the old transport storage untouched.
#include "at1_widescreen.hpp"
#include "at1_battle_hud.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_system_menu.hpp"
#include "at1_text_overlay.hpp"
#include "retail_screen_draw_wire.hpp"
#include "native_image_source_fixture.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t frame_count() {return 41;}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("unexpected source division breakpoint");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected source timeslice");}

}
namespace {
using namespace ps2;
namespace hud=at1::hud_source;
using Writer=at1_ui_texture_source::Writer;
constexpr unsigned sprite=0x480000,context=0x150000,stack=0x180000;
unsigned index=25,descriptor=0xadeae0+320*index;
unsigned checks{},retired_cursor{},retired_count{};
bool native_execution{};
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
std::uint64_t frame() {return 42;}
struct Call {unsigned unit,entry;std::uint64_t a,b,ra;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
std::vector<screen_source::Draw> draws;
const at1_texture_labels::Binding at1_texture_label_binding{};
bool capture(Cpu &,const screen_source::Draw &draw) {
    check(ld32(context)==retired_cursor && ld32(context+48)==retired_count,
          "native draw consulted or changed a retired transport cursor");
    draws.push_back(draw);return true;
}
bool defer{},suspended{},cold_linear_palette{};
void rotate_x(Cpu &,unsigned);
void rotate_y(Cpu &,unsigned);
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(!(native_execution && index-2u<3u && (entry==92 || entry==108 || entry==175)),
          "captured UI requested image residency");
    calls.push_back({3,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    check(!native_execution || entry!=175,"native UI retained placement touch");
    if (entry==92) {
        if(cold_linear_palette) {
            // The late source loader admits a three-row CSM2 TIM only
            // after the writer's opening palette selection has been skipped.
            st16(descriptor+10,2);st16(descriptor+16,3);st16(descriptor+304,0);
            st64(descriptor+32,0x90000621400000ull);
        }
        if(native_execution)native_image_fixture::complete(0x10cbd4,descriptor);else st32(descriptor,0x240);
    }
    else if (entry==108) {
        st16(descriptor+306,ld16(descriptor+304));
        if(native_execution && cold_linear_palette) {
            constexpr std::array<std::uint8_t,96> pixels{};
            native_image_fixture::publish({{descriptor,1,0},16,3,2,pixels});
        } else if(native_execution)native_image_fixture::complete(0x10cd80,descriptor);
        else st32(descriptor+4,0x270);
    }
    else check(entry==175 || entry==251 || entry==225,"unexpected material/scissor leaf");
    c.pc=c.r[31].w[0];
    if (entry==108 && defer && !suspended) {suspended=true;c.pc=0x10cd80;}
}
void unit_0004(Cpu &c,unsigned entry,unsigned depth) {
    if(entry==248){rotate_x(c,depth);return;}
    if(entry==249){rotate_y(c,depth);return;}
    check(entry==290,"unexpected palette selector");
    check(!(native_execution && index-2u<3u),"captured UI requested palette selection");
    calls.push_back({4,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    st16(descriptor+304,3);c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    check(!native_execution && entry==259 && (ld32(context+48)>=512 || ld32(context)!=ld32(context+4)),
          "native source still entered retired transport");
    calls.push_back({1,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    st32(context,kScratchpadBase+8192);st32(context+4,kScratchpadBase+8192);st32(context+48,0);
    c.pc=c.r[31].w[0];
}
void unit_0005(Cpu &c,unsigned entry,unsigned) {
    check(entry==30 || entry==88,"unexpected tile corner leaf");
    calls.push_back({5,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});c.pc=c.r[31].w[0];
}
/* RETAIL_AUTHORS */

std::array<std::uint8_t,0x120f24-0x111844> source_code{};
std::array<std::uint8_t,16> record_tag{};
std::array<std::uint8_t,0x10d3b4-0x10d1ec> display_code{};
std::array<std::uint8_t,0x10a064-0x109f70> display_sampler_code{};
std::array<std::uint8_t,24> quad_constants{};
std::uint64_t tex0(unsigned relocation=0) {
    return (0x123u+relocation)|(1ull<<14)|(0x13ull<<20)|(5ull<<26)|(5ull<<30)|
        (1ull<<34)|(std::uint64_t(0x700+relocation)<<37)|(1ull<<55)|(2ull<<56)|(1ull<<61);
}
Cpu prepare(unsigned variant,unsigned relocation=0,Writer writer=Writer::sprite,unsigned mirror=0,unsigned selected_index=25) {
    std::memset(g_ram,0,kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
    std::memcpy(g_ram+0x111844,source_code.data(),source_code.size());
    std::memcpy(g_ram+0x94b530,record_tag.data(),record_tag.size());
    std::memcpy(g_ram+0x10d1ec,display_code.data(),display_code.size());
    std::memcpy(g_ram+0x109f70,display_sampler_code.data(),display_sampler_code.size());
    std::memcpy(g_ram+0x968090,quad_constants.data(),quad_constants.size());
    source_memory_revision::replace_ram(g_ram);
    at1_display_source::owner.reset();index=selected_index;descriptor=0xadeae0+320*index;
    hud::reset();hud::enabled=true;hud::frame_provider=frame;
    at1::window_ui::publish_display({1280,720,2560,1440,7});
    st16(sprite,index);st16(sprite+2,3);st16(sprite+4,5);st16(sprite+6,10);st16(sprite+8,12);
    st16(sprite+10,8);st16(sprite+12,9);
    st32(context,kScratchpadBase+(variant==3?507*16:0));st32(context+4,kScratchpadBase);st32(context+48,variant==3?507:0);
    st32(descriptor,variant==1?~0u:0x240);st32(descriptor+4,variant==1?~0u:0x270);
    st16(descriptor+16,variant==2?0:variant==1?4:1);
    st16(descriptor+26,7);st16(descriptor+304,1);st16(descriptor+306,1);
    st64(descriptor+32,variant==2 ? (tex0(relocation)&~(63ull<<20)) : tex0(relocation));
    st32(0xc26534,12);st64(0xa7a778,0x3f80000080402010ull);st32(0xa7a798,0x10203040);
    st32(0xa7a784,mirror);st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    retired_cursor=ld32(context);retired_count=ld32(context+48);
    calls.clear();draws.clear();screen_source::submit=capture;defer=variant==1;suspended=false;cold_linear_palette=false;
    Cpu c{};c.budget=100000;c.pc=writer==Writer::sprite?0x1147e8:writer==Writer::stretched?0x114ccc:
        writer==Writer::mirrored || writer==Writer::quad?0x113e98:writer==Writer::burst?0x115a28:writer==Writer::record_sprite?0x111844:0x11fdd0;
    for (unsigned i=1;i<32;++i) {c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0x9876543200000000ull+i;}
    c.r[4].d[0]=context;c.r[5].d[0]=sprite;c.r[6].d[0]=0x6d20;c.r[7].d[0]=0x7330;
    c.r[29].d[0]=stack;c.r[31].d[0]=0x180024;
    c.r[8].d[0]=8*16;c.r[9].d[0]=9*16;
    if(writer==Writer::mirrored){c.r[6].d[0]=100;c.r[7].d[0]=90;c.r[8].d[0]=c.r[9].d[0]=0x10203040;}
    if(writer==Writer::quad){c.r[6].d[0]=100;c.r[7].d[0]=90;c.r[8].d[0]=0x10203040;c.r[9].d[0]=0x10203090;}
    if(writer==Writer::burst){c.r[7].d[0]=0x6d20;c.r[8].d[0]=0x7330;c.r[9].d[0]=8;c.r[10].d[0]=9;}
    if(writer==Writer::tiled) {
        constexpr unsigned object=sprite+0x200;
        for(unsigned i=0;i<9;++i) {
            const auto part=sprite+20*i;
            st16(part,index);st16(part+2,3);st16(part+4,5);st16(part+6,9);st16(part+8,13);
            st16(part+10,7);st16(part+12,9);
        }
        st32(object,sprite);st32(object+4,0x6d20);st32(object+8,0x7330);
        st32(object+12,35*16);st32(object+16,45*16);c.r[5].d[0]=object;
    }
    if(writer==Writer::record_sprite) {
        std::memset(g_ram+sprite,0,96);st32(sprite+80,index);
        for(unsigned i=0;i<4;++i)st32(sprite+4*i,16u<<i);
        for(unsigned i=0;i<2;++i) {
            st32(sprite+16+32*i,56+128*i);st32(sprite+20+32*i,88+144*i);
            st32(sprite+32+32*i,0x6d20+128*i);st32(sprite+36+32*i,0x7330+144*i);
            st32(sprite+40+32*i,0x10203040+i);
        }
    }
    for(unsigned i=0;i<4;++i)st32(0xc265d0+4*i,16u<<i);
    return c;
}
using Author=void(*)(Cpu&,unsigned);
constexpr std::array originals{original_sprite,original_stretched,original_mirrored,original_tiled,original_burst,original_quad,original_record};
constexpr std::array observers{observed_sprite,observed_stretched,observed_mirrored,observed_tiled,observed_burst,observed_quad,observed_record};
void execute(Author author,Cpu &c) {
    native_execution=std::find(observers.begin(),observers.end(),author)!=observers.end();
    if(native_execution && index-2u>=3u)native_image_fixture::seed(descriptor);
    author(c,0);
    if (c.pc==0x10cd80) {
        check(suspended && draws.empty(),"suspended author published an incomplete native draw");
        c.pc=c.r[31].w[0];author(c,0);
    }
    check(c.pc==0x180024 && c.r[29].d[0]==stack,"author changed return continuation or stack");
}

struct Result {
    Cpu cpu;
    std::vector<std::uint8_t> ram;
    std::array<std::uint8_t,kScratchpadSize> scratch;
    std::vector<Call> sequence;
    unsigned offset{},bytes{};
    explicit Result(const Cpu &c):cpu(c),ram(g_ram,g_ram+kRamSize),sequence(calls) {
        std::memcpy(scratch.data(),g_spr,scratch.size());
        offset=ld32(context+4)-kScratchpadBase;bytes=ld32(context)-ld32(context+4);
    }
    void same(const Cpu &c,unsigned variant) const {
        for(const auto r:{16u,17u,18u,19u,20u,21u,22u,23u,28u,29u,30u,31u})
            check(!std::memcmp(&cpu.r[r],&c.r[r],sizeof(Reg128)),"native writer changed its caller's saved registers");
        check(cpu.pc==c.pc && cpu.fcr31==c.fcr31,"native writer changed return/floating status");
        if(variant!=3 && cpu.budget!=c.budget) {
            std::fprintf(stderr,"budget original=%lld native=%lld\n",static_cast<long long>(cpu.budget),static_cast<long long>(c.budget));
            check(false,"native writer changed nominal source cost");
        }
        // Stack slots below SP and the retired transport cursor/count have no
        // remaining caller. All game state, resource data and globals agree.
        for(const auto &[first,last]:{std::pair{0u,context},std::pair{context+52,stack-320},std::pair{stack,kRamSize}}) {
            const auto before=std::min(last,descriptor);
            if(before>first)check(!std::memcmp(ram.data()+first,g_ram+first,before-first),"native writer changed source state before its retired placement fields");
            const auto after=std::max(first,descriptor+8);
            if(after<last)check(!std::memcmp(ram.data()+after,g_ram+after,last-after),"native writer changed source state after its retired placement fields");
        }
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"native author still wrote a GS packet");
        auto source=sequence,actual=calls;
        std::erase_if(source,[](const auto &call){return call.unit==1 || (call.unit==3 && call.entry==175) || (index-2u<3u &&
            ((call.unit==3 && (call.entry==92 || call.entry==108 || call.entry==175)) ||
             (call.unit==4 && call.entry==290)));});
        check(source==actual,"native author reordered a resource call");
        check(ld32(context)==retired_cursor && ld32(context+48)==retired_count,
              "native author retained packet accounting");
    }
    std::uint64_t word(unsigned at) const {std::uint64_t v;std::memcpy(&v,scratch.data()+offset+at,8);return v;}
    std::uint32_t lane(unsigned at) const {std::uint32_t v;std::memcpy(&v,scratch.data()+offset+at,4);return v;}
};
struct Oracle {
    unsigned topology=6;
    std::uint64_t tex0{},rgbaq{};
    std::vector<std::array<std::uint32_t,7>> vertices;
};
std::array<std::uint32_t,7> unpack(std::uint64_t position,std::uint64_t uv,std::uint64_t color) {
    return {unsigned(position&65535),unsigned(position>>16&65535),unsigned(position>>32),
            unsigned(uv&16383),unsigned(uv>>16&16383),unsigned(color),unsigned(color>>32)};
}
std::vector<Oracle> oracle(const Result &r,Writer writer) {
    std::vector<Oracle> out;
    if(writer==Writer::tiled) {
        for(unsigned at=0;at<r.bytes;) {
            const auto count=unsigned(r.word(at+48)&0x7fff);
            check(count && at+64+count*32<=r.bytes,"retail tiled oracle has incomplete material");
            for(unsigned i=0;i<count;++i) {
                Oracle draw;draw.tex0=r.word(at+24);draw.rgbaq=r.word(at+32);
                draw.vertices={unpack(r.word(at+72+32*i),r.word(at+64+32*i),draw.rgbaq),
                               unpack(r.word(at+88+32*i),r.word(at+80+32*i),draw.rgbaq)};
                out.push_back(draw);
            }
            at+=64+count*32;
        }
    } else if(writer==Writer::quad || writer==Writer::record_sprite) {
        Oracle draw;const bool quad=writer==Writer::quad;draw.topology=quad?4:6;
        draw.tex0=r.word(quad?16:32);draw.rgbaq=0x3f80000000000000ull;
        for(unsigned i=0;i<4;++i)draw.rgbaq|=std::uint64_t(r.lane((quad?32:16)+4*i)&255)<<(8*i);
        for(unsigned i=0;i<(quad?4u:2u);++i) {
            const auto uv=48+32*i,xyz=uv+16;
            draw.vertices.push_back({r.lane(xyz)&65535,r.lane(xyz+4)&65535,r.lane(xyz+8),
                                     r.lane(uv)&16383,r.lane(uv+4)&16383,unsigned(draw.rgbaq),unsigned(draw.rgbaq>>32)});
        }
        out.push_back(draw);
    } else {
        Oracle draw;draw.tex0=r.word(24);draw.rgbaq=r.word(32);
        draw.vertices={unpack(r.word(48),r.word(40),draw.rgbaq),unpack(r.word(64),r.word(56),draw.rgbaq)};
        out.push_back(draw);
    }
    return out;
}
void compare(const std::vector<Oracle> &expected) {
    check(expected.size()==draws.size(),"native writer lost a source primitive");
    for(unsigned i=0;i<draws.size();++i) {
        const auto &wanted=expected[i];const auto &draw=draws[i];
        check(unsigned(draw.topology)==wanted.topology && draw.count==wanted.vertices.size(),"source topology changed");
        check(draw.textured && draw.blend && draw.fixed_uv && !draw.smooth && !draw.fog && !draw.antialias,
              "native writer changed source primitive style");
        check(draw.texture.tex0==wanted.tex0,"native writer selected another source sampler");
        for(unsigned v=0;v<draw.count;++v) {
            const auto &a=draw.vertices[v];const auto &b=wanted.vertices[v];
            const std::array actual{a.x,a.y,a.z,a.u,a.v,a.rgba,std::bit_cast<unsigned>(a.q)};
            if(actual!=b) {
                std::fprintf(stderr,"vertex draw=%u lane=%u expected=%x,%x,%x,%x,%x,%x,%x actual=%x,%x,%x,%x,%x,%x,%x\n",i,v,
                    b[0],b[1],b[2],b[3],b[4],b[5],b[6],actual[0],actual[1],actual[2],actual[3],actual[4],actual[5],actual[6]);
                check(false,"native geometry differs from complete retail author");
            }
        }

    }
}
void select_surface(unsigned selected_index,unsigned bank) {
    if(selected_index!=2 && selected_index!=3)return;
    auto &owner=at1_display_source::owner;
    owner.initialize(0xade9c0,scene_source::world_epoch.load(),{640,448},{640,448,true,false});
    owner.bind_texture_color(selected_index-2,bank);
}
unsigned cases{};
void source_case(Writer writer,unsigned variant,unsigned mirror=0,bool rotated=false,unsigned selected_index=25,unsigned bank=0) {
    ++cases;
    const auto initialize=[&](unsigned relocation=0) {
        auto c=prepare(variant,relocation,writer,mirror,selected_index);
        if(rotated) {
            st32(0xa7a78c,0x3f800000);st32(0xa7a780,std::bit_cast<unsigned>(.6f));
            st32(0xa7a790,std::bit_cast<unsigned>(.8f));st32(0xa7a794,std::bit_cast<unsigned>(-1.25f));
            st32(0xa7a79c,std::bit_cast<unsigned>(.75f));
        }
        select_surface(selected_index,bank);return c;
    };
    const auto i=unsigned(writer);
    auto c=initialize();execute(originals[i],c);const Result original(c);const auto expected=oracle(original,writer);
    c=initialize();execute(observers[i],c);original.same(c,variant);compare(expected);
    check(!draws.empty(),"native writer emitted no work");
    const auto selected=draws.front().texture;
    if(selected_index==2 || selected_index==3)
        check(selected.surface==at1_display_source::texture_descriptor(selected_index).value && draws.front().surface_lease && !selected.image && !selected.palette,
              "source feedback lost its native surface owner");
    else {
        check(selected.image==scene_source::ImageSource{descriptor,0,0},"native image identity depends on placement");
        if(variant==2)check(!selected.palette,"direct colour source acquired an indexed palette");
        else check(selected.palette.image==scene_source::ImageSource{descriptor,1,variant==1 && writer!=Writer::record_sprite?3u:1u} &&
                   selected.palette.row==12 && selected.palette.first==32 && selected.palette.count==256 &&
                   selected.palette.order==scene_source::PaletteSource::Order::linear,"source committed palette/row changed");
    }
    for(const auto &draw:draws)check(draw.texture==selected,"tiles selected different source identities");
    st64(descriptor+32,tex0(0x100));st16(descriptor+306,7);st32(0xc26534,30);
    at1_display_source::owner.reset();std::memset(g_spr,0x5a,kScratchpadSize);
    compare(expected);
    for(const auto &draw:draws)check(draw.texture==selected,"queued native draw consulted reused source state");
    if(selected_index==25) {
        c=initialize(0x100);execute(observers[i],c);
        check(draws.front().texture.image==selected.image && draws.front().texture.tex0!=selected.tex0,
              "source relocation changed native identity");
    }
}
void cold_sprite_palette() {
    for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst,Writer::quad})
        for(const unsigned row:{0u,2u}) {
            ++cases;
            auto c=prepare(0,0,writer);
            cold_linear_palette=true;
            st32(descriptor,~0u);st32(descriptor+4,~0u);
            st16(descriptor+16,0);
            st16(sprite+14,0x0100u|row); // high flags must not enter the row
            st32(0xc26534,8); // preceding sprite's legitimate row on another TIM
            execute(observers[unsigned(writer)],c);
            check(draws.size()==1 && draws.front().texture.palette.image==scene_source::ImageSource{descriptor,1,0} &&
                  draws.front().texture.palette.row==row && ld32(0xc26534)==8,
                  "first sprite took another atlas's completed palette window");
            check(std::none_of(calls.begin(),calls.end(),[](auto &call){return call.unit==4 && call.entry==290;}),
                  "cold fixture must bypass the original pre-residency selection");
            st16(sprite+14,0);st32(0xc26534,3);
            check(draws.front().texture.palette.row==row,"published sprite re-read its palette selector");
        }
}
void captured_cases() {
    for(unsigned width:{256u,512u})for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,
            Writer::burst,Writer::tiled,Writer::record_sprite,Writer::quad}) {
        const auto lease=at1::surface_resources::create(0xcafe,scene_source::world_epoch.load(),
            {width,256,at1::display_resources::ColorFormat::rgba8,at1::display_resources::DepthFormat::unsigned16});
        const auto sampler=(std::uint64_t(std::countr_zero(width))<<26)|(8ull<<30)|(1ull<<34);
        for(unsigned mirror:{0u,3u})for(bool rotated:{false,true}) {
            if((writer!=Writer::quad && rotated) || (writer!=Writer::mirrored && writer!=Writer::quad && mirror))continue;
            ++cases;
            const auto initialize=[&](bool native) {
                auto c=prepare(2,0,writer,mirror,4);
                st64(descriptor+32,sampler);st16(descriptor+22,width);st16(descriptor+24,256);
                if(rotated) {
                    st32(0xa7a78c,0x3f800000);st32(0xa7a780,std::bit_cast<unsigned>(.6f));
                    st32(0xa7a790,std::bit_cast<unsigned>(.8f));st32(0xa7a794,std::bit_cast<unsigned>(-1.25f));
                    st32(0xa7a79c,std::bit_cast<unsigned>(.75f));
                }
                at1_surface_source::select_texture(lease);
                if(native)std::memset(g_ram+descriptor,0xa5,at1_texture_manager::stride);
                return c;
            };
            const auto kind=unsigned(writer);auto c=initialize(false);execute(originals[kind],c);
            const Result original(c);const auto expected=oracle(original,writer);
            c=initialize(true);execute(observers[kind],c);compare(expected);
            for(const auto r:{16u,17u,18u,19u,20u,21u,22u,23u,28u,29u,30u,31u})
                check(!std::memcmp(&original.cpu.r[r],&c.r[r],sizeof(Reg128)),"captured UI changed saved caller registers");
            check(c.budget==original.cpu.budget,"captured UI changed nominal source cost");
            auto expected_calls=original.sequence;
            std::erase_if(expected_calls,[](const auto &call){return call.unit==1 ||
                (call.unit==3 && (call.entry==92 || call.entry==108 || call.entry==175)) ||
                (call.unit==4 && call.entry==290);});
            check(expected_calls==calls,"captured UI lost a source material or child callback");
            check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"captured UI wrote old output");
            for(const auto &draw:draws)check(draw.texture.surface==lease->color.value && draw.surface_lease==lease &&
                !draw.texture.image && !draw.texture.palette,"captured UI lost its immutable surface");
            at1_surface_source::clear();at1::surface_resources::reset();compare(expected);
            for(const auto &draw:draws)check(draw.surface_lease==lease,"queued UI outlived its captured lease");
        }
    }
}
void invalidation() {
    for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst,Writer::tiled,Writer::quad,Writer::record_sprite}) {
        const auto i=unsigned(writer),pc=source_witness::catalogue[unsigned(at1_ui_texture_source::sources[i])].front().address+4;
        auto c=prepare(0,0,writer);execute(observers[i],c);check(!draws.empty(),"cold source proof failed");
        c=prepare(0,0,writer);st32(pc,ld32(pc)^1);
        bool failed=false;try{execute(observers[i],c);}catch(const std::runtime_error&){failed=true;}
        check(failed && draws.empty(),"changed source continued with a native or fallback draw");
        c=prepare(0,0,writer);execute(observers[i],c);check(!draws.empty(),"replaced RAM retained a stale proof");
    }
    for(unsigned address:{0x113784u,0x968090u,0x9680a0u,0x9680a4u}) {
        auto c=prepare(0,0,Writer::quad);st32(address,ld32(address)^1);
        bool failed=false;try{execute(observed_quad,c);}catch(const std::runtime_error&){failed=true;}
        check(failed && draws.empty(),"changed quad helper/constants retained a cached source proof");
    }
    check(!at1_ui_texture_source::capture(index,tex0(1)).image && !at1_ui_texture_source::capture(~0u,tex0()).image,
          "unmatched descriptor/material was accepted");
    auto c=prepare(0);screen_source::submit=nullptr;
    bool failed=false;try{execute(observed_sprite,c);}catch(const std::runtime_error&){failed=true;}
    check(failed && draws.empty() && std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),
          "missing native consumer resumed the old writer");
}
void export_quads(const char *path) {
    std::ofstream output(path,std::ios::binary);
    const retail_screen_wire::FileHeader header{1,8};output.write(reinterpret_cast<const char*>(&header),sizeof header);
    for(bool indexed:{true,false})for(bool rotated:{false,true})for(unsigned owner:{25u,26u}) {
        const auto initialize=[&] {
            auto c=prepare(indexed?0:2,0,Writer::quad,0,owner);
            auto value=tex0()&~((1ull<<55)|(31ull<<56)|(63ull<<20));
            value|=std::uint64_t(indexed?0x13:0)<<20;st64(descriptor+32,value);
            for(unsigned lane=0;lane<4;++lane)st32(0xc265d0+4*lane,128);
            if(rotated) {
                st32(0xa7a78c,0x3f800000);st32(0xa7a780,std::bit_cast<unsigned>(.6f));
                st32(0xa7a790,std::bit_cast<unsigned>(.8f));st32(0xa7a794,std::bit_cast<unsigned>(-1.25f));
                st32(0xa7a79c,std::bit_cast<unsigned>(.75f));
            }
            return c;
        };
        auto c=initialize();execute(original_quad,c);const Result original(c);const auto expected=oracle(original,Writer::quad);
        c=initialize();execute(observed_quad,c);original.same(c,0);compare(expected);
        const auto record=retail_screen_wire::encode(draws.front());
        output.write(reinterpret_cast<const char*>(&record),sizeof record);
    }
    check(output.good(),"retail native quad pixel input export failed");
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2 || argc==3,"retail ELF path required");std::ifstream input(argv[1],std::ios::binary);
        input.seekg(0x111844-0xff000);input.read(reinterpret_cast<char*>(source_code.data()),source_code.size());
        check(input.good(),"retail source code read failed");
        input.seekg(0x10d1ec-0xff000);input.read(reinterpret_cast<char*>(display_code.data()),display_code.size());
        check(input.good(),"display texture author read failed");
        input.seekg(0x109f70-0xff000);input.read(reinterpret_cast<char*>(display_sampler_code.data()),display_sampler_code.size());
        check(input.good(),"display sampler author read failed");
        input.seekg(0x968090-0xff000);input.read(reinterpret_cast<char*>(quad_constants.data()),quad_constants.size());
        check(input.good(),"quad source tag and projection constants read failed");
        input.seekg(0x94b530-0xff000);input.read(reinterpret_cast<char*>(record_tag.data()),record_tag.size());
        check(input.good(),"record source tag read failed");
        for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst,Writer::tiled,Writer::record_sprite})
            for(unsigned variant=0;variant<4;++variant)source_case(writer,variant);
        for(unsigned mirror=1;mirror<4;++mirror)source_case(Writer::mirrored,0,mirror);
        for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst,Writer::tiled,Writer::record_sprite})
            for(unsigned selected:{2u,3u})for(unsigned bank:{0u,1u})source_case(writer,2,0,false,selected,bank);
        for(unsigned variant=0;variant<4;++variant)for(bool rotated:{false,true})
            for(unsigned mirror=0;mirror<4;++mirror)source_case(Writer::quad,variant,mirror,rotated);
        for(unsigned selected:{2u,3u})for(bool rotated:{false,true})source_case(Writer::quad,2,0,rotated,selected);
        cold_sprite_palette();captured_cases();invalidation();if(argc==3)export_quads(argv[2]);
        std::printf("NATIVE_UI_TEXTURE_SOURCE PASS retail_authors=111844,1147e8,114ccc,113e98,11449c,11fdd0,115a28 cases=%u native_geometry=identical retired_packet_writes=0 checks=%u\n",cases,checks);
        return 0;
    } catch (const std::exception &error) {std::fprintf(stderr,"NATIVE_UI_TEXTURE_SOURCE FAIL case=%u %s\n",cases,error.what());return 1;}
}
