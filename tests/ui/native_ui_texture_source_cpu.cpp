// Complete retail standard, stretched and mirrored sprite arms execute twice.
// Only their called material/residency
// leaves and packet-bank flush are controlled boundaries; the author, CPU
// continuation, packet stores and metadata transport are production code.
#include "at1_widescreen.hpp"
#include "at1_battle_hud.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_native_packets.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("unexpected watch");}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("unexpected source division breakpoint");}
bool preempt(Cpu&) {throw std::runtime_error("unexpected source timeslice");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected slow load");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected slow store");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&) {throw std::runtime_error("unexpected slow quad load");}
void slow_st128(std::uint32_t,const Reg128&) {throw std::runtime_error("unexpected slow quad store");}
#undef LOAD
#undef STORE
}
namespace {
using namespace ps2;
namespace hud=at1::hud_packets;
namespace packets=at1::native_packets;
using Writer=at1_ui_texture_source::Writer;
constexpr unsigned sprite=0x480000,context=0x150000,stack=0x180000;
unsigned index=25,descriptor=0xadeae0+320*index;
unsigned checks{};
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
std::uint64_t frame() {return 42;}
struct Call {unsigned unit,entry;std::uint64_t a,b,ra;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
bool defer{},suspended{};
void rotate_x(Cpu &,unsigned);
void rotate_y(Cpu &,unsigned);
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    calls.push_back({3,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    if (entry==92) st32(descriptor,0x240);
    else if (entry==108) {st16(descriptor+306,ld16(descriptor+304));st32(descriptor+4,0x270);}
    else check(entry==175 || entry==251 || entry==225,"unexpected material/scissor leaf");
    c.pc=c.r[31].w[0];
    if (entry==108 && defer && !suspended) {suspended=true;c.pc=0x10cd80;}
}
void unit_0004(Cpu &c,unsigned entry,unsigned depth) {
    if(entry==248){rotate_x(c,depth);return;}
    if(entry==249){rotate_y(c,depth);return;}
    check(entry==290,"unexpected palette selector");
    calls.push_back({4,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    st16(descriptor+304,3);c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    check(entry==259 && ld32(context+48)>=512,"unexpected packet reservation flush");
    calls.push_back({1,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});
    st32(context,kScratchpadBase+8192);st32(context+4,kScratchpadBase+8192);st32(context+48,0);
    c.pc=c.r[31].w[0];
}
void unit_0005(Cpu &c,unsigned entry,unsigned) {
    check(entry==30 || entry==88,"unexpected tile corner leaf");
    calls.push_back({5,entry,c.r[4].d[0],c.r[5].d[0],c.r[31].d[0]});c.pc=c.r[31].w[0];
}
/* RETAIL_AUTHORS */

std::array<std::uint8_t,0x120f24-0x113e98> source_code{};
std::array<std::uint8_t,0x10d3b4-0x10d1ec> display_code{};
std::array<std::uint8_t,24> quad_constants{};
std::uint64_t tex0(unsigned relocation=0) {
    return (0x123u+relocation)|(1ull<<14)|(0x13ull<<20)|(5ull<<26)|(5ull<<30)|
        (1ull<<34)|(std::uint64_t(0x700+relocation)<<37)|(1ull<<55)|(2ull<<56)|(1ull<<61);
}
Cpu prepare(unsigned variant,unsigned relocation=0,Writer writer=Writer::sprite,unsigned mirror=0,unsigned selected_index=25) {
    std::memset(g_ram,0,kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
    std::memcpy(g_ram+0x113e98,source_code.data(),source_code.size());
    std::memcpy(g_ram+0x10d1ec,display_code.data(),display_code.size());
    std::memcpy(g_ram+0x968090,quad_constants.data(),quad_constants.size());
    source_memory_revision::replace_ram(g_ram);scratch_revision::invalidate();
    at1::texture_packets::reset();
    at1_display_source::owner.reset();index=selected_index;descriptor=0xadeae0+320*index;
    hud::reset();hud::enabled=true;hud::frame_provider=frame;
    at1::window_ui::publish_display({1280,720,2560,1440,7});
    st16(sprite,index);st16(sprite+2,3);st16(sprite+4,5);st16(sprite+6,10);st16(sprite+8,12);
    st16(sprite+10,8);st16(sprite+12,9);
    st32(context,kScratchpadBase);st32(context+4,kScratchpadBase);st32(context+48,variant==3?507:0);
    st32(descriptor,variant==1?~0u:0x240);st32(descriptor+4,variant==1?~0u:0x270);
    st16(descriptor+16,variant==2?0:variant==1?4:1);
    st16(descriptor+26,7);st16(descriptor+304,1);st16(descriptor+306,1);
    st64(descriptor+32,variant==2 ? (tex0(relocation)&~(63ull<<20)) : tex0(relocation));
    st32(0xc26534,12);st64(0xa7a778,0x3f80000080402010ull);st32(0xa7a798,0x10203040);
    st32(0xa7a784,mirror);st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    calls.clear();defer=variant==1;suspended=false;
    Cpu c{};c.budget=100000;c.pc=writer==Writer::sprite?0x1147e8:writer==Writer::stretched?0x114ccc:
        writer==Writer::mirrored || writer==Writer::quad?0x113e98:writer==Writer::burst?0x115a28:0x11fdd0;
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
    return c;
}
using Author=void(*)(Cpu&,unsigned);
constexpr std::array originals{original_sprite,original_stretched,original_mirrored,original_tiled,original_burst,original_quad};
constexpr std::array observers{observed_sprite,observed_stretched,observed_mirrored,observed_tiled,observed_burst,observed_quad};
void execute(Author author,Cpu &c) {
    author(c,0);
    if (c.pc==0x10cd80) {
        check(suspended && hud::pending[0].empty() && hud::pending[1].empty(),"suspended author published an incomplete source sprite");
        c.pc=c.r[31].w[0];author(c,0);
    }
    check(c.pc==0x180024 && c.r[29].d[0]==stack,"author changed return continuation or stack");
}
struct Result {
    Cpu cpu;
    std::vector<std::uint8_t> ram;
    std::array<std::uint8_t,kScratchpadSize> scratch;
    std::vector<Call> sequence;
    explicit Result(const Cpu &c):cpu(c),ram(g_ram,g_ram+kRamSize),sequence(calls) {
        std::memcpy(scratch.data(),g_spr,scratch.size());
    }
    void same(const Cpu &c) const {
        check(!std::memcmp(&cpu,&c,sizeof c),"source metadata changed CPU register/budget/continuation effects");
        check(!std::memcmp(ram.data(),g_ram,kRamSize),"source metadata changed guest RAM stores");
        check(!std::memcmp(scratch.data(),g_spr,scratch.size()),"source metadata changed packet bytes or padding");
        check(sequence==calls,"source metadata reordered material calls or packet reservation");
    }
};
struct Captured {hud::Claims claims;hud::SpritePacket bytes;};
Captured seal(unsigned variant) {
    const unsigned offset=variant==3?8192:0;
    Captured result{};std::memcpy(result.bytes.data(),g_spr+offset,80);
    result.claims=hud::seal(offset,result.bytes);
    return result;
}
void source_case(Writer writer,unsigned variant,unsigned mirror=0) {
    const auto original=originals[static_cast<unsigned>(writer)],observed=observers[static_cast<unsigned>(writer)];
    auto c=prepare(variant,0,writer,mirror);execute(original,c);const Result control(c);
    c=prepare(variant,0,writer,mirror);execute(observed,c);control.same(c);
    auto issued=seal(variant);
    check(issued.claims.count==2,"complete native source author did not publish both endpoints");
    const auto selected=issued.claims.vertices[0].texture;
    check(selected.tex0==ld64(descriptor+32) && selected.image==scene_source::ImageSource{descriptor,0,0},
          "native source was identified by a destination address instead of its descriptor");
    if (variant==2) check(!selected.palette,"direct colour sprite acquired an indexed palette");
    else check(selected.palette.image==scene_source::ImageSource{descriptor,1,variant==1?3u:1u} &&
               selected.palette.row==12 && selected.palette.first==32 && selected.palette.count==256 &&
               selected.palette.order==scene_source::PaletteSource::Order::linear,
               "sprite did not capture the authored committed palette bank/row");
    packets::Message message{};message.qwc=5;message.hud=issued.claims;
    packets::TrailerBuffer encoded{};const auto wire=packets::encode_metadata(message,encoded);
    st64(descriptor+32,tex0(0x100));st16(descriptor+306,7);st32(0xc26534,30);
    std::memset(g_spr,0x5a,kScratchpadSize);scratch_revision::invalidate();
    packets::Message received{};
    check(packets::decode_metadata(5,wire,received) && hud::accept(received.hud,80),"owned source metadata did not survive transport");
    hud::Walker walker(issued.bytes.data(),received.hud);
    walker.begin_tag(issued.bytes.data(),5,hud::burst_fill_tag,hud::burst_fill_regs);
    std::uint64_t first{},last{};std::memcpy(&first,issued.bytes.data()+48,8);std::memcpy(&last,issued.bytes.data()+64,8);
    check(!walker.endpoint(issued.bytes.data()+48,first,true),"source sprite completed at its first endpoint");
    const auto pair=walker.endpoint(issued.bytes.data()+64,last,false);
    check(pair && pair->first.texture==selected && pair->second.texture==selected,
          "queued source sprite consulted a later palette/descriptor/scratch value");
    {hud::Scope scope(&*pair);check(hud::active_source && !hud::active,"source-only sprite changed window-HUD ownership");}
    check(!hud::active_source,"source material escaped its primitive scope");
    auto mismatched=*pair;mismatched.second.texture.palette.row^=1;
    {hud::Scope scope(&mismatched);check(!hud::active_source,"different selected source palettes formed one sprite");}
    const auto previous=selected;
    c=prepare(variant,0x100,writer,mirror);execute(observed,c);const auto relocated=seal(variant).claims;
    check(relocated.count==2 && relocated.vertices[0].texture.image==previous.image &&
          relocated.vertices[0].texture.tex0!=previous.tex0,
          "source texture identity depended on image/palette placement");
}
struct TileCapture {std::vector<std::uint8_t> bytes;hud::Claims claims;};
TileCapture seal_tiles(unsigned variant,unsigned edit=0) {
    const unsigned offset=variant==3?8192:0;
    const unsigned size=ld32(context)-kScratchpadBase-offset;
    check(size && size<=8192 && !(size&15),"tile author emitted an invalid byte range");
    if(edit==1)st64(kScratchpadBase+offset+24,ld64(kScratchpadBase+offset+24));
    if(edit==2)st64(kScratchpadBase+offset+96,ld64(kScratchpadBase+offset+96));
    TileCapture result{{g_spr+offset,g_spr+offset+size},{}};
    if(edit==3)result.bytes[24]^=1;
    result.claims=hud::seal(offset,result.bytes);return result;
}
void tiled_case(unsigned variant,unsigned selected_index=25,unsigned bank=0) {
    const bool surface=selected_index==2 || selected_index==3;
    const auto initialize=[&] {
        auto c=prepare(variant,0,Writer::tiled,0,selected_index);
        if(surface) {
            auto &owner=at1_display_source::owner;
            owner.initialize(0xade9c0,scene_source::world_epoch.load(),{640,448},{640,448,true,false});
            owner.bind_texture_color(selected_index-2,bank);
        }
        return c;
    };
    auto c=initialize();execute(original_tiled,c);const Result control(c);
    c=initialize();execute(observed_tiled,c);control.same(c);
    hud::on_kernel_yield();
    auto sent=seal_tiles(variant);
    check(sent.claims.count==42,"nine fill and twelve edge tiles did not retain both source endpoints");
    const auto selected=sent.claims.vertices[0].texture;
    check(surface ? selected.surface==at1_display_source::texture_descriptor(selected_index).value && !selected.image && !selected.palette :
          selected.image==scene_source::ImageSource{descriptor,0,0},"tiled material selected another source owner");
    for(unsigned i=0;i<sent.claims.count;++i)
        check(sent.claims.vertices[i].texture==selected,
              "fill or horizontal/vertical strip selected a width/ordinal as its texture identity");
    packets::Message message{};message.qwc=unsigned(sent.bytes.size()/16);message.hud=sent.claims;
    packets::TrailerBuffer encoded{};const auto wire=packets::encode_metadata(message,encoded);
    st64(descriptor+32,tex0(0x100));st16(descriptor+306,7);st32(0xc26534,30);
    at1_display_source::owner.reset();
    std::memset(g_spr,0x5a,kScratchpadSize);scratch_revision::invalidate();
    packets::Message received{};
    check(packets::decode_metadata(message.qwc,wire,received) && hud::accept(received.hud,sent.bytes.size()),
          "tiled image selectors did not survive the owned queue payload");
    const auto word=[&](unsigned at){std::uint64_t value;std::memcpy(&value,sent.bytes.data()+at,8);return value;};
    hud::Walker walker(sent.bytes.data(),received.hud);
    unsigned pairs=0;
    for(unsigned header=0;header<sent.bytes.size();) {
        check(word(header)==hud::tile_material_tag,"unexpected source material packet");
        walker.begin_tag(sent.bytes.data()+header,unsigned((sent.bytes.size()-header)/16),word(header),word(header+8));
        const auto count=unsigned(word(header+48)&0x7fff);
        walker.begin_tag(sent.bytes.data()+header+48,unsigned((sent.bytes.size()-header-48)/16),word(header+48),word(header+56));
        for(unsigned i=0;i<count;++i) {
            const auto first=header+72+i*32,last=first+16;
            check(!walker.endpoint(sent.bytes.data()+first,word(first),true),"tile completed at first XYZ");
            const auto pair=walker.endpoint(sent.bytes.data()+last,word(last),false);
            check(pair && pair->first.texture==selected,"tiled pair escaped its original material header");
            const hud::Scope scope(&*pair);
            check(hud::active_source && !hud::active,"source tile altered window HUD ownership");++pairs;
        }
        header+=64+count*32;
    }
    check(pairs==21,"tiled transport lost a fill or edge strip");
    for(unsigned edit=1;edit<=3;++edit) {
        c=initialize();execute(observed_tiled,c);
        const auto changed=seal_tiles(variant,edit);
        check(changed.claims.count==(edit==2?40u:24u),
              "rewritten material/UV lane retained a tile claim or revoked an unrelated material");
    }
    c=initialize();st32(0x1204cc,ld32(0x1204cc)^1);execute(observed_tiled,c);
    check(!seal_tiles(variant).claims.count,"tiled source code mutation retained its cold proof");
}
void surface_case(Writer writer,unsigned selected_index,unsigned bank) {
    const auto i=static_cast<unsigned>(writer);
    auto c=prepare(2,0,writer,0,selected_index);execute(originals[i],c);const Result control(c);
    c=prepare(2,0,writer,0,selected_index);
    // The independently checked display author supplies the selected object.
    // Here the real sprite author must carry it through its packet and queue.
    auto &owner=at1_display_source::owner;
    const auto resources=owner.initialize(0xade9c0,scene_source::world_epoch.load(),{640,448},{640,448,true,false});
    owner.bind_texture_color(selected_index-2,bank);
    execute(observers[i],c);control.same(c);
    const auto issued=seal(2);
    check(issued.claims.count==2,"surface-only source sprite lost its authored endpoints");
    const auto selected=issued.claims.vertices[0].texture;
    check(selected && selected.surface==resources->colors[bank].value && !selected.image && !selected.palette,
          "sprite acquired image or palette ownership for a selected display surface");
    packets::Message message{};message.qwc=5;message.hud=issued.claims;
    packets::TrailerBuffer encoded{};const auto wire=packets::encode_metadata(message,encoded);
    owner.bind_texture_color(selected_index-2,bank^1u);
    owner.initialize(0xade9c0,scene_source::world_epoch.load(),{640,448},{640,448,true,false});
    st64(descriptor+32,tex0(0x100));
    std::memset(g_spr,0x5a,kScratchpadSize);scratch_revision::invalidate();
    packets::Message received{};
    check(packets::decode_metadata(5,wire,received) && hud::accept(received.hud,80),
          "queued surface material was refused after source reuse");
    hud::Walker walker(issued.bytes.data(),received.hud);
    walker.begin_tag(issued.bytes.data(),5,hud::burst_fill_tag,hud::burst_fill_regs);
    std::uint64_t first{},last{};std::memcpy(&first,issued.bytes.data()+48,8);std::memcpy(&last,issued.bytes.data()+64,8);
    check(!walker.endpoint(issued.bytes.data()+48,first,true),"surface sprite completed at its first endpoint");
    const auto pair=walker.endpoint(issued.bytes.data()+64,last,false);
    check(pair && pair->first.texture==selected && pair->second.texture==selected,
          "queued sprite selected another surface after descriptor/lifetime reuse");
    {hud::Scope scope(&*pair);check(hud::active_source && hud::active_source->first.texture.surface==selected.surface,
                                  "surface-only source did not reach the primitive consumer");}
}
struct QuadCapture {
    std::array<std::uint8_t,176> bytes;
    at1::texture_packets::Claims materials;
};
QuadCapture seal_quad(unsigned variant,unsigned edit=0) {
    const unsigned offset=variant==3?8192:0;
    check(ld32(context)==kScratchpadBase+offset+176,"quad author did not finish its eleven-qword strip");
    if(edit) {
        const auto lane=offset+(edit==1?0u:edit==2?16u:64u);
        st64(kScratchpadBase+lane,ld64(kScratchpadBase+lane));
    }
    QuadCapture out{};std::memcpy(out.bytes.data(),g_spr+offset,out.bytes.size());
    packets::Message message;packets::seal(offset,out.bytes,message);out.materials=message.textures;return out;
}
void quad_case(unsigned variant,bool rotated,unsigned selected_index=25) {
    const auto initialize=[&](unsigned relocation=0) {
        auto c=prepare(variant,relocation,Writer::quad,0,selected_index);
        if(rotated) {
            st32(0xa7a78c,0x3f800000);st32(0xa7a780,std::bit_cast<unsigned>(.6f));
            st32(0xa7a790,std::bit_cast<unsigned>(.8f));st32(0xa7a794,std::bit_cast<unsigned>(-1.25f));
            st32(0xa7a79c,std::bit_cast<unsigned>(.75f));
        }
        if(selected_index==2 || selected_index==3) {
            auto &owner=at1_display_source::owner;
            owner.initialize(0xade9c0,scene_source::world_epoch.load(),{640,448},{640,448,true,false});
            owner.bind_texture_color(selected_index-2,1);
        }
        return c;
    };
    auto c=initialize();execute(original_quad,c);const Result original(c);
    c=initialize();execute(observed_quad,c);original.same(c);
    auto issued=seal_quad(variant);
    check(issued.materials.count==1 && issued.materials.bindings[0].offset==16,
          "quad source material was not attached to its actual TEX0 write");
    const auto selected=issued.materials.bindings[0].source;
    if(selected_index==2 || selected_index==3)
        check(selected.surface==at1_display_source::texture_descriptor(selected_index).value && !selected.image,
              "quad feedback was identified through image or framebuffer address");
    else {
        check(selected.image==scene_source::ImageSource{descriptor,0,0},"quad lost its selected source descriptor");
        check(variant==2?!selected.palette:selected.palette.image==scene_source::ImageSource{descriptor,1,variant==1?3u:1u},
              "quad lost its completed palette bank");
    }
    packets::Message sent;sent.qwc=11;sent.packet=issued.bytes;sent.textures=issued.materials;
    packets::TrailerBuffer encoded{};const auto wire=packets::encode_metadata(sent,encoded);
    st64(descriptor+32,tex0(0x100));st16(descriptor+306,7);st32(0xc26534,30);
    at1_display_source::owner.reset();std::memset(g_spr,0x5a,kScratchpadSize);scratch_revision::invalidate();
    packets::Message received;check(packets::decode_metadata(11,wire,received),"quad lost its material in the owned queue");
    at1::texture_packets::Walker walker(issued.bytes.data(),received.textures);
    std::uint64_t value{};std::memcpy(&value,issued.bytes.data()+16,8);
    const auto *material=walker.at(issued.bytes.data()+16,value);
    check(material && *material==selected,"queued quad selected mutable descriptor/palette/display state");
    if(selected_index==25) {
        c=initialize(0x100);execute(observed_quad,c);const auto relocated=seal_quad(variant);
        check(relocated.materials.count==1 && relocated.materials.bindings[0].source.image==selected.image &&
              relocated.materials.bindings[0].source.tex0!=selected.tex0,"quad source identity depended on TEX0 placement");
    }
    for(unsigned edit=1;edit<=3;++edit) {
        c=initialize();execute(observed_quad,c);
        check(seal_quad(variant,edit).materials.count==unsigned(edit==3),
              "quad material rewrite failed to revoke its source or unrelated XYZ revoked the material");
    }
    for(const auto address:{0x113f54u,0x11404cu,0x968090u}) {
        c=initialize();st32(address,ld32(address)^1u);execute(observed_quad,c);
        check(!seal_quad(variant).materials.count,"quad code/tag mutation borrowed a cached source material");
    }
}
// Export the same retail-emitted packets and production transport metadata
// to the real GIF/GS/GPU witness. No fixture reconstructs their four vertices.
void export_quads(const char *path) {
    std::ofstream output(path,std::ios::binary);
    const std::uint32_t count=8;
    output.write(reinterpret_cast<const char*>(&count),sizeof count);
    for(bool indexed:{true,false})for(bool rotated:{false,true})for(unsigned owner:{25u,26u}) {
        const auto initialize=[&] {
            auto c=prepare(indexed?0:2,0,Writer::quad,0,owner);
            auto value=tex0()&~((1ull<<55)|(31ull<<56)|(63ull<<20));
            value|=std::uint64_t(indexed?0x13:0)<<20;
            st64(descriptor+32,value);
            for(unsigned lane=0;lane<4;++lane)st32(0xc265d0+4*lane,128);
            if(rotated) {
                st32(0xa7a78c,0x3f800000);st32(0xa7a780,std::bit_cast<unsigned>(.6f));
                st32(0xa7a790,std::bit_cast<unsigned>(.8f));st32(0xa7a794,std::bit_cast<unsigned>(-1.25f));
                st32(0xa7a79c,std::bit_cast<unsigned>(.75f));
            }
            return c;
        };
        auto c=initialize();execute(original_quad,c);const Result original(c);
        c=initialize();execute(observed_quad,c);original.same(c);
        const auto issued=seal_quad(0);
        check(issued.materials.count==1,"exported quad lacks an authored material");
        packets::Message message;message.qwc=11;message.packet=issued.bytes;message.textures=issued.materials;
        packets::TrailerBuffer storage{};const auto trailer=packets::encode_metadata(message,storage);
        const std::uint32_t header[]{message.qwc,std::uint32_t(message.packet.size()+trailer.size())};
        output.write(reinterpret_cast<const char*>(header),sizeof header);
        output.write(reinterpret_cast<const char*>(message.packet.data()),message.packet.size());
        output.write(reinterpret_cast<const char*>(trailer.data()),trailer.size());
    }
    check(output.good(),"retail quad pixel input export failed");
}
void invalidation() {
    for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst}) {
        const auto i=static_cast<unsigned>(writer),pc=at1_ui_texture_source::sources[i].first+4;
        auto c=prepare(0,0,writer);execute(observers[i],c);check(seal(0).claims.count==2,"cold source proof failed");
        c=prepare(0,0,writer);st32(pc,ld32(pc)^1);execute(observers[i],c);
        check(!seal(0).claims.count,"mutated source code borrowed a cached texture identity");
        c=prepare(0,0,writer);execute(observers[i],c);check(seal(0).claims.count==2,"new RAM source proof did not recover");
    }
    check(!at1_ui_texture_source::capture(index,tex0(1)).image &&
          !at1_ui_texture_source::capture(~0u,tex0()).image,"unmatched descriptor/material was accepted");
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2 || argc==3,"retail ELF path required");std::ifstream input(argv[1],std::ios::binary);
        input.seekg(0x113e98-0xff000);input.read(reinterpret_cast<char*>(source_code.data()),source_code.size());
        check(input.good(),"retail code read failed");
        input.seekg(0x10d1ec-0xff000);input.read(reinterpret_cast<char*>(display_code.data()),display_code.size());
        check(input.good(),"display texture author read failed");
        input.seekg(0x968090-0xff000);input.read(reinterpret_cast<char*>(quad_constants.data()),quad_constants.size());
        check(input.good(),"quad source tag and projection constants read failed");
        for (const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst})
            for (unsigned variant=0;variant<4;++variant) source_case(writer,variant);
        for (unsigned mirror=1;mirror<4;++mirror) source_case(Writer::mirrored,0,mirror);
        for(unsigned variant=0;variant<4;++variant)tiled_case(variant);
        for(const auto writer:{Writer::sprite,Writer::stretched,Writer::mirrored,Writer::burst})
            for(const auto selected_index:{2u,3u})for(const auto bank:{0u,1u})surface_case(writer,selected_index,bank);
        for(unsigned selected_index:{2u,3u})for(unsigned bank:{0u,1u})tiled_case(2,selected_index,bank);
        for(unsigned variant=0;variant<4;++variant)for(bool rotated:{false,true})quad_case(variant,rotated);
        for(unsigned selected_index:{2u,3u})for(bool rotated:{false,true})quad_case(2,rotated,selected_index);
        invalidation();
        if(argc==3)export_quads(argv[2]);
        std::printf("NATIVE_UI_TEXTURE_SOURCE PASS retail_authors=1147e8,114ccc,113e98,11449c,11fdd0,115a28 variants=55 cpu_ram_packet=identical owned_palette=1 checks=%u\n",checks);
        return 0;
    } catch (const std::exception &error) {std::fprintf(stderr,"NATIVE_UI_TEXTURE_SOURCE FAIL %s\n",error.what());return 1;}
}
