#include "at1_widescreen.hpp"
#include "at1_title_captions.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected I/O read"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected I/O write"); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&) { throw std::runtime_error("unexpected I/O read"); }
void slow_st128(std::uint32_t,const Reg128&) { throw std::runtime_error("unexpected I/O write"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption in bounded draw"); }
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected EE breakpoint"); }
}

using namespace ps2;
using namespace ps2::at1_widescreen;
using Bytes=std::vector<std::uint8_t>;
void check(bool pass,const char* why) { if(!pass)throw std::runtime_error(why); }

// Explicit offscreen boundaries: no live animation tick, texture/cache, DMA,
// idle timer or child wait. Every visible sprite's placement and packet writer
// are original AOT; unexpected external entries are not no-ops.
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected DMA flush"); }
void unit_0003(Cpu& c,unsigned e,unsigned) {
    check(e==92||e==108||e==175||e==247||e==249||e==251,"unexpected GS state/cache entry");
    c.pc=c.r[31].w[0];
}
void unit_000D(Cpu& c,unsigned e,unsigned) {
    check(e==91,"unexpected title wait entry");
    c.pc=c.r[31].w[0];
}
void unit_000E(Cpu& c,unsigned e,unsigned) {
    check(e==15,"unexpected title blend-state entry");
    c.pc=c.r[31].w[0];
}
void unit_000F(Cpu& c,unsigned e,unsigned) {
    check(e==139||e==158,"unexpected title widget entry");
    c.pc=c.r[31].w[0];
}

namespace {
constexpr unsigned SP=0x1e00000, OBJECT=0x1600000, Q=0x1700000, BUFFER=0x1800000;
constexpr unsigned RETURN=0x11111110;
constexpr unsigned PACKET=80, X0=48, X1=64, BIAS=1728*16;
Bytes retail;
bool probe_title{},foreign_probe{};
std::array<unsigned,9> sampled{},uploaded{};
namespace title_ink=at1_title_captions;
bool test_outline(char32_t scalar,title_ink::ui::LabelGlyph &out) {
    static const auto glyph=[] {
        auto tile=std::make_shared<title_ink::ui::HighGlyph>();
        for(unsigned y=16;y<72;++y)for(unsigned x=5;x<27;++x)(*tile)[y*48+x]=0xff;
        return tile;
    }();
    out={glyph,scalar==U' '?title_ink::ui::HighInkBounds{}:title_ink::ui::HighInkBounds{10,16,54,72},59,72};
    return true;
}
unsigned native_index(std::uint64_t object) {
    const auto index=object-0xca00000000000001ull;
    check(index<title_ink::captions.size(),"unowned title image slot");
    return unsigned(index);
}
bool upload_title(Cpu &,unsigned context,const at1_tim2_transfer::Upload &image) {
    check(context==0 && image.valid() && image.source.native() && image.format==0,"invalid title resource");
    ++uploaded[native_index(image.source.object)];
    bool opaque=false,soft=false;unsigned max_red=0;
    for(size_t n=0;n<image.pixels.size();n+=4) {
        const auto alpha=image.pixels[n+3];
        check(alpha<=128,"title alpha is not GS straight alpha");
        opaque|=alpha==128;soft|=alpha>0 && alpha<128;
        max_red=std::max(max_red,unsigned(image.pixels[n]));
    }
    check(opaque && soft,"title outline lost its fill or its halo");
    check((max_red>230)==title_ink::captions[native_index(image.source.object)].luminous,"title highlight is not distinct");
    return true;
}
bool submit_title(Cpu &c,const screen_source::Draw &draw) {
    const auto packet=c.r[13].w[0],sprite=c.r[17].w[0];
    const auto xyz=[](const screen_source::Vertex &v) {
        return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);
    };
    check(draw.vertices[0].rgba==ld32(packet+32) && draw.vertices[1].rgba==ld32(packet+32) &&
          xyz(draw.vertices[0])==ld64(packet+48) && xyz(draw.vertices[1])==ld64(packet+64) &&
          (draw.vertices[1].u|(std::uint64_t(draw.vertices[1].v)<<16))==ld64(packet+56),"title source paint changed animation geometry or color");
    const bool caption=sprite>=title_ink::first_sprite && sprite<title_ink::first_sprite+9*title_ink::sprite_stride;
    check(bool(draw.paint)==(title_ink::enabled() && caption && !foreign_probe),"title art or caption received the wrong ink");
    if(draw.paint) {
        const auto id=native_index(draw.paint->texture.image.object);
        check(id==(sprite-title_ink::first_sprite)/title_ink::sprite_stride && uploaded[id],
              "title image draw submitted ahead of its resource");
        ++sampled[id];
    }
    return true;
}
Cpu cpu(unsigned a0=Q,unsigned a1=OBJECT) {
    Cpu c{};
    c.budget=1000000; c.r[29].w[0]=SP; c.r[31].w[0]=RETURN;
    c.r[4].w[0]=a0; c.r[5].w[0]=a1;
    return c;
}
unsigned half(const Bytes& b,unsigned off) { return b.at(off)|(unsigned(b.at(off+1))<<8); }
struct Picture { Cpu final; Bytes packets, title, rows; };
void restore() {
    std::copy(retail.begin(),retail.end(),g_ram+0x100000);
    std::memset(g_ram+OBJECT,0,2464);
    st32(Q,BUFFER); st32(Q+48,0);
}
Picture capture(const Cpu& c) {
    check(c.pc==RETURN&&c.r[29].w[0]==SP,"title return ABI");
    const auto end=ld32(Q);
    check(end>=BUFFER && end<BUFFER+4096,"offscreen packet bounds");
    return {c,{g_ram+BUFFER,g_ram+end},{g_ram+OBJECT,g_ram+OBJECT+2464},
              {g_ram+0x42d8f0,g_ram+0x42d8f0+12*48}};
}
// Use the original widget record setup; initialize only its active animation
// flags because the fixture starts at a settled frame, not the fade scheduler.
void widget(unsigned offset,unsigned list,unsigned x,unsigned y,bool visible) {
    auto c=cpu(OBJECT+offset,list);
    c.r[6].w[0]=x; c.r[7].w[0]=y;
    unit_0007(c,104,0);
    st8(OBJECT+offset+17,visible); st8(OBJECT+offset+44,128);
}
Picture title(int selected,unsigned availability,bool child) {
    restore();
    st32(OBJECT+1044,128); st32(OBJECT+1040,64);
    st32(OBJECT+1036,1); // ordinary frame between idle audio/timer callbacks
    const auto root=selected>=0;
    widget(1048,0x42d830,198,336,!root);
    widget(1148,0x42d8f0,263,303,root);
    widget(1248,0x42db60,0,0,true);
    if(root) {
        st8(0xa7720c,availability&1); st8(0xc3f917,(availability>>1)&1);
        st32(OBJECT+2408,2+((availability&1)!=0)+((availability&2)!=0));
        st32(OBJECT+2396,(availability&1)?1:(availability&2)?2:3);
        st32(OBJECT+2400,(availability&1)?((availability&2)?2:3):3);
        st32(OBJECT+2404,3);
        st16(OBJECT+2378,selected);
        auto init=cpu(OBJECT);
        unit_0074(init,335,0); // original 2d3a48 selector map + row visual selection
        check(ld16(OBJECT+2378)==selected,"native selector changed fixture row");
    }
    auto c=child?cpu(Q):cpu();
    if(child) {
        // This second title-art route looks up the parent from the guest GP.
        c.r[28].w[0]=0x1500000; st32(0x1500000-21488,OBJECT);
        unit_0074(c,302,0); // 2d36f4, backdrop while a native child owns input
    } else {
        unit_0074(c,281,0); // 2d3504, original title draw callback
    }
    return capture(c);
}
Picture unrelated_title_template(unsigned list=0x42d710) {
    restore();
    auto c=cpu(Q,list); c.r[6].w[0]=55; c.r[7].w[0]=21;
    unit_0006(c,77,0); // same template, no title caller
    return capture(c);
}
void equal_state(const Picture& a,const Picture& b) {
    check(std::memcmp(&a.final,&b.final,sizeof(Cpu))==0,"title CPU changed");
    check(a.title==b.title && a.rows==b.rows,"title animation/selection/row map changed");
}
void verify_composition(const Bytes& base,const Bytes& fixed,unsigned expected) {
    check(base.size()==expected*PACKET && fixed.size()==base.size(),"title primitive count");
    // The native scene owns the display affine. Source stores keep authored
    // width, UV, position and tags even when wide ownership is observed.
    check(fixed==base,"title source packet changed during native observation");
    for(unsigned i=0;i<base.size();i+=PACKET) {
        for(unsigned field:{X0,X1}) {
            const auto original=half(base,i+field);
            check(original>=BIAS && original<=BIAS+640*16,"retail endpoints inside authored canvas");
        }
    }
    for(unsigned plane:{0u,5u}) {
        const auto origin=plane*PACKET;
        check(half(fixed,origin+X1)==half(fixed,origin+PACKET+X0),"gap at title artwork tile seam");
        check(half(fixed,origin+2*PACKET+X1)==half(fixed,origin+3*PACKET+X0),"gap at title artwork lower tile seam");
    }
    check(half(fixed,X0)==BIAS+55*16,"left edge authored anchor");
    check(half(fixed,4*PACKET+X1)==BIAS+585*16,"right edge authored anchor");
}
}

void observe_title_paint(Cpu &c) {
    if(!probe_title)return;
    const auto packet=c.r[13].w[0];
    screen_source::Draw draw;
    draw.textured=true;draw.blend=true;draw.count=2;
    draw.texture={ld64(packet+24),{0x10000,0,0},{},0};
    for(unsigned i=0;i<2;++i) {
        const auto xy=ld64(packet+48+16*i),uv=ld64(packet+40+16*i),rgbaq=ld64(packet+32);
        draw.vertices[i]={unsigned(xy&0xffff),unsigned(xy>>16&0xffff),unsigned(xy>>32),unsigned(rgbaq),
            unsigned(uv&0x3fff),unsigned(uv>>16&0x3fff),0,0,std::bit_cast<float>(std::uint32_t(rgbaq>>32))};
    }
    session().screen_draw(c,c.r[17].w[0],0,draw);
    session().submit_screen(c,draw);
}

int main(int argc,char** argv) { try {
    check(argc==2,"ELF required");
    std::ifstream in(argv[1],std::ios::binary);
    Bytes elf((std::istreambuf_iterator<char>(in)),{});
    check(elf.size()==9974324,"retail ELF size");
    retail.assign(elf.begin()+0x1000,elf.begin()+0x1000+9938616);
    restore();
    auto& patch=session(); std::string error;
    const auto disabled=title(-1,0,false);
    check(patch.bind_cold_boot(elf,error),error.c_str());
    retail.assign(g_ram+0x100000,g_ram+0x100000+retail.size());
    const auto inactive=title(-1,0,false);
    check(disabled.packets==inactive.packets,"native 4:3 packets changed");
    equal_state(disabled,inactive);
    unsigned frame=0;
    auto verify=[&](int row,unsigned availability,bool child,unsigned count) {
        auto base=title(row,availability,child);
        check(patch.begin_frame(++frame),"wide frame begin");
        auto fixed=title(row,availability,child);
        verify_composition(base.packets,fixed.packets,count);
        equal_state(base,fixed);
        auto stamp=patch.finish_frame(frame);
        if(stamp.aspect!=DisplayAspect::hor_plus_16_9 || stamp.ui_vertices!=2*count)
            throw std::runtime_error("title frame coverage: row "+std::to_string(row)+
                ", child "+std::to_string(child)+", vertices "+std::to_string(stamp.ui_vertices)+"/"+std::to_string(2*count));
    };
    verify(-1,0,false,14);
    verify(-1,0,true,14);
    for(unsigned availability=0;availability<4;++availability) {
        const unsigned count=2+((availability&1)!=0)+((availability&2)!=0);
        for(unsigned row=0;row<count;++row)
            verify(static_cast<int>(row),availability,false,13+count);
    }
    verify(3,3,true,17); // child backdrop path with root labels still visible
    const auto foreign=unrelated_title_template();
    check(patch.begin_frame(++frame),"foreign frame begin");
    check(unrelated_title_template().packets==foreign.packets,"foreign draw using title assets moved");
    check(patch.finish_frame(frame).ui_vertices==0,"foreign witness recorded");
    check(patch.begin_frame(++frame),"movie frame begin");
    patch.movie_packet();
    const auto movie=title(-1,0,false);
    check(movie.packets==inactive.packets,"movie-tagged frame double corrected");
    equal_state(movie,inactive);
    const auto stamp=patch.finish_frame(frame);
    check(stamp.aspect==DisplayAspect::native_4_3&&stamp.movie_draws==1&&!stamp.ui_vertices,"FMV classification changed");
    check(patch.begin_frame(++frame),"mixed frame begin");
    verify_composition(inactive.packets,title(-1,0,false).packets,14);
    patch.movie_packet();
    check(patch.finish_frame(frame).aspect==DisplayAspect::unsupported_mixed,"late movie must not authenticate wide title");
    verify(-1,0,false,14); // no movie/foreign state carried into the next title draw
    probe_title=true;
    at1_tim2_transfer::submit.store(upload_title);
    screen_source::submit.store(submit_title);
    title_ink::raster=test_outline;
    check(unsetenv("PS2_AT1_NATIVE_LABELS")==0,"clear optional caption selection");
    equal_state(title(-1,0,false),inactive);
    for(unsigned availability=0;availability<4;++availability) {
        const unsigned count=2+((availability&1)!=0)+((availability&2)!=0);
        patch.begin_title_rows(OBJECT);
        title(1,availability,false);
        const auto rows=patch.finish_title_rows(OBJECT);
        for(unsigned i=0;i<rows.size();++i) {
            const auto &r=rows[i];
            check((r.right>r.left && r.bottom>r.top)==(i<count),"root hit rows disagree with emitted labels");
            if(i && i<count)check(r.top>rows[i-1].top,"title row order");
        }
        patch.begin_title_rows(OBJECT);
        title(1,availability,true);
        check(patch.finish_title_rows(OBJECT)==Patch::TitleRows{},"child backdrop exposed root labels");
    }
    patch.begin_title_rows(OBJECT,true);
    title(-1,0,false);
    const auto start=patch.finish_title_rows(OBJECT);
    check(start[0].right>start[0].left && start[1]==::at1::ui_coordinates::RectD{},"Press Start hit bounds");
    check(setenv("PS2_AT1_NATIVE_LABELS","fixture.at1labels",1)==0,"select native captions");
    check(title(-1,0,false).packets==inactive.packets,"Press Start changed source packets");
    title(-1,0,true);
    for(unsigned row=0;row<4;++row) {
        title(int(row),3,false);
        title(int(row),3,true);
    }
    foreign_probe=true;
    unrelated_title_template(0x42d830); // exact Press Start record without the title widget/root stack
    foreign_probe=false;
    for(unsigned index=0;index<sampled.size();++index)
        check(sampled[index]>=2 && uploaded[index]==1,"native title slot not shared by the root and child");
    using namespace ps2::at1_input_prompts;
    const auto enter=title_key("ENTER");
    check(title_ink::keyboard_hint(enter)==U"Нажмите Enter" &&
          title_ink::keyboard_hint(title_key("F10"))==U"Нажмите F10" &&
          title_ink::keyboard_hint(title_key("M3"))==U"Нажмите СКМ",
          "title does not identify the active binding");
    title_keyboard.store(enter);
    title(-1,0,true);
    title(-1,0,true);
    check(uploaded[0]==2,"binding changes must replace the title caption once");
    at1_tim2_transfer::reset_publications();
    title(-1,0,true);
    check(uploaded[0]==3,"title resource unavailable after renderer reset");
    std::cout << "PASS: title source packets, root/child and 12 selector variants, nine ordered native captions, art exclusion and reset\n";
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; } }
