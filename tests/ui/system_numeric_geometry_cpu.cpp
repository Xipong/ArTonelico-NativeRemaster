// Original type-20 alignment/glyph stores against the native page preparation
// and screen submitter. Only printf and resident texture allocation are stubs.
#include "../../native/at1_system_menu.cpp"
#include "../fixtures/system_value_font_boundary.hpp"
#include "native_image_source_fixture.hpp"
#include "at1_pc_settings_render.hpp"
#include "../fixtures/ee_ram_only.hpp"
#include <fstream>
#include <iostream>
#include <source_location>

namespace ps2 {
std::uint64_t frame_count() { return 10; }
std::uint64_t frames_run() { return 10; }
bool preempt(Cpu &) { throw std::runtime_error("unexpected numeric scheduling boundary"); }
void breakpoint(Cpu &, std::uint32_t) { throw std::runtime_error("numeric division trap"); }
void dispatch(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected numeric dispatch"); }
}
namespace ps2::at1_texture_labels {
bool draw_system_source(Cpu &,std::uint32_t,screen_source::Draw &) {
    throw std::runtime_error("numeric glyph entered the caption replacement boundary");
}
}
#include "system_numeric_original.hpp"

namespace {
using namespace ps2;
namespace page = ps2::at1_system_menu;
namespace pc = at1::pc_settings;
constexpr unsigned context=0x1700000, widget=0x1710000, packet=0x1720000,
                   stack=0x16f0000, returned=0xf00000;
unsigned checks=0, cases=0, original_glyphs=0;
std::string scenario;
void check(bool ok, std::source_location at=std::source_location::current()) {
    ++checks;
    if (!ok) throw std::runtime_error(scenario+" numeric check at line "+std::to_string(at.line()));
}

struct Quad {
    std::array<screen_source::Vertex,2> vertices;
    std::uint64_t blend{}, tex0{};
};
std::vector<screen_source::Draw> native_draws;

// Decode the actual GIF output, independently of the native screen writer.
// These source functions emit packed A+D state followed by reglist sprites.
std::vector<Quad> source_packets(unsigned end) {
    std::vector<Quad> out;
    std::uint64_t blend=0, tex0=0, rgbaq=0, uv=0, prim=0;
    std::array<screen_source::Vertex,2> pair{};
    unsigned vertices=0;
    const auto reg=[&](unsigned id,std::uint64_t value) {
        switch(id) {
        case 0: prim=value; break;
        case 1: rgbaq=value; break;
        case 3: uv=value; break;
        case 6: tex0=value; break;
        case 0x42: blend=value; break;
        case 5: {
            check(prim==342 && vertices<2);
            auto &v=pair[vertices++];
            v.x=value&65535;v.y=(value>>16)&65535;v.z=unsigned(value>>32);
            v.u=uv&0x3fff;v.v=(uv>>16)&0x3fff;
            v.rgba=unsigned(rgbaq);v.q=std::bit_cast<float>(unsigned(rgbaq>>32));
            if(vertices==2) { out.push_back({pair,blend,tex0});vertices=0; }
            break;
        }
        case 15: break;
        default: throw std::runtime_error("unexpected numeric GS register "+std::to_string(id));
        }
    };
    for(unsigned cursor=packet;cursor<end;) {
        check(end-cursor>=16);
        const auto tag=ld64(cursor), registers=ld64(cursor+8);
        const unsigned loops=tag&0x7fff, mode=(tag>>58)&3;
        unsigned count=(tag>>60)&15;if(!count)count=16;
        cursor+=16;
        check(loops && mode<=1);
        const unsigned bytes=loops*count*(mode?8:16);
        check(bytes<=end-cursor);
        for(unsigned i=0;i<loops*count;++i) {
            const unsigned id=(registers>>(4*(i%count)))&15;
            const auto value=ld64(cursor+i*(mode?8:16));
            if(!mode) { check(id==14);reg(unsigned(ld64(cursor+i*16+8)&255),value); }
            else reg(id,value);
        }
        cursor+=(bytes+15)&~15u;
        check(cursor<=end);
    }
    check(!vertices && !out.empty());
    return out;
}

constexpr std::array state_words{0xa76d50u,0xa76d54u,0xa76d58u,
    0xa7a760u,0xa7a764u,0xa7a768u,0xa7a76cu,0xa7a770u,0xa7a774u,
    0xc2654cu,0xc26550u,0x56e288u,0x56e28cu,0xa7a798u};
struct State {
    std::array<std::uint8_t,48> font;
    std::array<std::uint32_t,state_words.size()> words;
    std::uint64_t tint;
    bool operator==(const State &) const = default;
};
State state() {
    State out{};
    std::copy_n(g_ram+at1_system_page_binding.root_skin.numeric_font,out.font.size(),out.font.begin());
    for(unsigned i=0;i<state_words.size();++i)out.words[i]=ld32(state_words[i]);
    out.tint=ld64(0xa7a778);return out;
}
void restore(const State &saved) {
    std::copy(saved.font.begin(),saved.font.end(),g_ram+at1_system_page_binding.root_skin.numeric_font);
    for(unsigned i=0;i<state_words.size();++i)st32(state_words[i],saved.words[i]);
    st64(0xa7a778,saved.tint);
}

void compare(const screen_source::Draw &actual,const Quad &expected) {
    check(!actual.material_only && actual.count==2 && actual.textured && actual.blend && actual.fixed_uv);
    check(actual.material.contexts[0].fields==scene_source::WorldMaterialContext::blend);
    check(actual.material.contexts[0].blend_value==expected.blend);
    check(actual.texture.tex0==expected.tex0);
    for(unsigned i=0;i<2;++i) {
        const auto &a=actual.vertices[i], &e=expected.vertices[i];
        check(a.x==e.x && a.y==e.y && a.z==e.z);
        check(a.u==e.u && a.v==e.v && a.rgba==e.rgba);
        // PRIM 342 fixes UV (FST=1). Source sign extension of alpha into the
        // Q lane does not affect these fixed-UV primitives.
    }
}

void exercise(unsigned index,int value,float sx,float sy,int residue,unsigned tint) {
    const auto &b=at1_system_page_binding;
    const auto &element=b.root_skin.elements[index];
    scenario="widget="+std::to_string(index)+" value="+std::to_string(value)+
        " scale="+std::to_string(sx)+","+std::to_string(sy)+" residue="+std::to_string(residue)+
        " tint="+std::to_string(tint);
    const auto font=b.root_skin.numeric_font;
    for(unsigned address:state_words)st32(address,0x39517283u);
    st32(font+28,777);st32(font+32,888);st32(font+36,999);
    st32(font+40,0x77112233);st32(font+44,0x11443322);
    st32(0x56e288,std::bit_cast<unsigned>(sx));st32(0x56e28c,std::bit_cast<unsigned>(sy));
    st64(0xa7a778,(0x3f800000ull<<32)|tint);st32(0xa7a798,0x123456);
    st8(b.fade,128);
    std::copy_n(g_ram+b.widgets+index*48,48,g_ram+widget);
    check(ld16(widget+12)==20 && ld32(widget+24) && !ld8(ld32(widget+24)) && !ld32(widget+28));
    st32(widget+16,unsigned(value));
    std::fill_n(g_ram+packet,4096,0xcd);
    std::fill_n(g_ram+context,128,0);
    st32(context,packet);st32(context+4,packet+4096);
    const int x=(1728+179)*16+residue, y=(1824+52)*16+(residue?11:0);
    Cpu source{};source.budget=1000000;source.r[29].d[0]=stack;
    source.r[28].d[0]=b.global_pointer;source.r[31].d[0]=returned;
    source.r[4].d[0]=context;source.r[5].d[0]=widget;
    source.r[6].d[0]=x;source.r[7].d[0]=y;
    const auto before=state();
    gen::unit_0005(source,gen::entries_0005[(0x116588-0x114000)/4],0);
    check(source.pc==returned && source.r[29].w[0]==stack);
    const auto expected=source_packets(ld32(context));
    const auto after=state();
    original_glyphs+=expected.size();

    restore(before);native_draws.clear();
    page::PreparedPage prepared{};prepared.model.root=true;
    prepared.root_skin=b.root_skin;prepared.root_skin.elements={&element,1};
    prepared.settings[unsigned(element.value_setting)]=std::int8_t(value);
    page::PointerSnapshot pointer;page::PageScene scene;Cpu native{};
    page::SceneScale scale{native.fcr31};
    page::prepare_root_scene(scale,b,prepared,&pointer,x,y,scene);
    check(state()==before);
    check(scene.events.size()==1 && scene.events[0].before==0 && scene.events[0].number==&element);
    page::prepare_root_number(prepared.root_skin,*scene.events[0].number);
    page::submit_chrome(native,scene.sprites);
    check(state()==after);
    check(native_draws.size()==expected.size());
    for(unsigned i=0;i<expected.size();++i)compare(native_draws[i],expected[i]);
    ++cases;
}
}

namespace gen {
void fixture_external(Cpu &c,unsigned unit,unsigned entry,unsigned) {
    if(unit==0xb5 && entry==225) {
        // Formatting is a controlled libc boundary, not a geometry oracle.
        const auto *format=reinterpret_cast<const char *>(ps2::g_ram+c.r[5].w[0]);
        check(std::string_view(format)=="%d");
        const int count=std::snprintf(reinterpret_cast<char *>(ps2::g_ram+c.r[4].w[0]),32,
                                      "%d",std::int32_t(c.r[6].w[0]));
        check(count>0 && count<32);ps2::set32(c.r[2],unsigned(count));
    } else if(unit==3 && entry==175) {
        // The original texture allocator observes an already resident image.
        // The packet's TEX0 and every numeric store still execute verbatim.
    } else throw std::runtime_error("unexpected original endpoint "+std::to_string(unit)+":"+std::to_string(entry));
    c.pc=c.r[31].w[0];
}
}

int main(int argc,char **argv) try {
    check(argc==2);
    std::ifstream input(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()>52 && std::memcmp(elf.data(),"\x7f" "ELF\1\1",6)==0);
    const auto word=[&](unsigned at){check(at+4<=elf.size());return ps2::load<std::uint32_t>(elf.data()+at);};
    const auto half=[&](unsigned at){check(at+2<=elf.size());return ps2::load<std::uint16_t>(elf.data()+at);};
    for(unsigned i=0;i<half(44);++i) {
        const auto ph=word(28)+i*half(42);
        if(word(ph)!=1)continue;
        const auto from=word(ph+4),to=word(ph+8),bytes=word(ph+16);
        check(from+bytes<=elf.size() && to+word(ph+20)<=ps2::kRamSize);
        std::copy_n(elf.data()+from,bytes,ps2::g_ram+to);
    }
    ps2::source_memory_revision::replace_ram(ps2::g_ram);
    ps2::screen_source::submit=+[](ps2::Cpu &,const ps2::screen_source::Draw &draw) {
        native_draws.push_back(draw);return true;
    };
    unsigned numbers=0;
    const auto &skin=at1_system_page_binding.root_skin;
    for(unsigned i=0;i<skin.elements.size();++i) {
        const auto &element=skin.elements[i];
        if(element.kind!=at1::system_menu::PaintKind::number)continue;
        ++numbers;
        const auto &sprite=skin.sprites[element.first_sprite];
        const auto descriptor=ps2::at1_texture_manager::indexed_descriptor(unsigned(sprite.texture));
        ps2::st32(descriptor,0);ps2::st32(descriptor+4,0);
        ps2::st16(descriptor+8,0);ps2::st16(descriptor+16,0);
        ps2::st16(descriptor+22,256);ps2::st16(descriptor+24,256);
        ps2::st64(descriptor+32,(8ull<<26)|(8ull<<30));
        native_image_fixture::publish(descriptor,0);
        for(int value:{0,1,9,10,50,99,100})for(float sx:{1.f,.6f})for(float sy:{1.f,.6f})
            for(int residue:{0,7})for(unsigned tint:{0u,0x80808080u,0x50302010u})
                exercise(i,value,sx,sy,residue,tint);
    }
    check(numbers==2);
    std::cout << "{\"cases\":" << cases << ",\"checks\":" << checks
        << ",\"original_glyphs\":" << original_glyphs
        << ",\"original_packets_equal\":true,\"persistent_state_equal\":true,"
           "\"preparation_preserves_state\":true,\"gpu_executed\":false}\n";
    return 0;
} catch(const std::exception &error) {
    std::cerr << error.what() << '\n';return 1;
}
