#include "at1_glyph_cache.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"
#include "native_image_resources.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

bool preempt(Cpu&){return false;}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
void bad_entry(Cpu&,unsigned){std::abort();}
void breakpoint(Cpu&,unsigned){std::abort();}
void dispatch(Cpu&,unsigned,unsigned){std::abort();}
void call(Cpu&,unsigned,unsigned){std::abort();}
}
#include "glyph_cop.inc"
using namespace ps2;
namespace cache=ps2::at1_glyph_cache;
namespace resources=ps2::renderer::gpu::hw::native_image;
namespace {
constexpr auto descriptor=cache::descriptor,pixels=cache::pixels;
constexpr unsigned palettes=0x58de00,stack=0x1f00000,display=0x1800000;
constexpr unsigned text_object=display+512,glyph_batch=display+1024,record=display+4096,style=display+4608;
constexpr unsigned returned=0x12345678,paused=0x87654321,gp=0xa7ea70;
constexpr unsigned image_block=0x2000,palette_block=0x2807;
constexpr unsigned dead_image=0xdeadbeef,dead_palette=0xbadc0ffe;
struct Image {
    bool palette;
    unsigned width,height,format;
    std::vector<std::uint8_t> bytes;
    bool operator==(const Image&)const=default;
};
resources::Registry registry;
std::vector<Image> images;
std::vector<std::string> events;
std::vector<std::uint64_t> retired;
unsigned graphics_calls{},pause_call{},calls{},current_bank{};
bool native_execution{},image_failed{},palette_failed{},reject_publication{};
void callee(Cpu&,unsigned,unsigned,unsigned);
bool publish(Cpu&,unsigned owner,const at1_tim2_transfer::Upload &value) {
    assert((!owner || owner==display) && value.valid());
    assert(value.source.object==cache::object && !value.source.bank);
    if(reject_publication)return false;
    images.push_back({bool(value.source.part),value.width,value.height,value.format,
        {value.pixels.begin(),value.pixels.end()}});
    const auto image=registry.upload({value.source.object,value.source.part,value.source.bank},
        {value.width,value.height,value.format},value.pixels);
    assert(image);events.push_back(value.source.part?"palette":"image");return true;
}
void retire(Cpu&,std::uint64_t object) {
    retired.push_back(object);
    if(object)registry.release_object(object);
    else registry.release_if([](const auto &key){return !(key.object&at1_tim2_transfer::kNativeSourceBit);});
}
#include "glyph_oracle.inc"

void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    bool can_pause=true;
    if(unit==0 && entry==156) {
        assert(!native_execution);
        events.push_back("palette allocate");set32(c.r[2],palette_failed?~0u:palette_block);
    } else if(unit==3 && entry==120) {
        assert(!native_execution);
        events.push_back("image allocate");const auto value=image_failed?~0u:image_block;
        st32(descriptor,value);set32(c.r[2],value);
    } else if(unit==0xb2 && entry==297) {
        c.r[2].d[0]=std::bit_cast<std::uint64_t>(std::log(std::bit_cast<double>(c.r[4].d[0])));
    } else if(unit==0xb4 && entry==164) {
        c.r[2].d[0]=std::bit_cast<std::uint64_t>(std::bit_cast<double>(c.r[4].d[0])/std::bit_cast<double>(c.r[5].d[0]));
    } else if(unit==0xb4 && entry==188) {
        set32(c.r[2],static_cast<unsigned>(std::bit_cast<double>(c.r[4].d[0])));
    } else if(unit==0x8f && entry==149) {
        assert(!native_execution);++graphics_calls;can_pause=false;retail_setup(c,0x33e018,depth);
    } else if(unit==0x8f && entry==158) {
        assert(!native_execution);++graphics_calls;can_pause=false;
        const auto header=c.r[4].w[0];
        const auto buf=ld64(header+16),rect=ld64(header+48);
        const auto count=std::size_t(ld64(header+80)&0x7fff)*16;
        const bool palette=header==descriptor+208;
        images.push_back({palette,unsigned(rect&0xfff),unsigned((rect>>32)&0xfff),unsigned(buf>>56)&63u,
            {PS2_RAM+c.r[5].w[0],PS2_RAM+c.r[5].w[0]+count}});
        events.push_back(palette?"palette":"image");set32(c.r[2],0);
    } else if((unit==3 && (entry==72 || entry==199)) || (unit==0x90 && entry==314) ||
              (unit==0x8f && (entry==132 || entry==253))) {
        assert(!native_execution);++graphics_calls;can_pause=false;set32(c.r[2],0);
    } else if(unit==1 && entry==259) {
        assert(!native_execution);
        assert(c.r[4].w[0]==display);events.push_back("flush");
        current_bank^=8192;st32(display,kScratchpadBase+current_bank);st32(display+48,0);set32(c.r[2],0);
    } else if(unit==0xc && (entry==125 || entry==132 || entry==146 || entry==153)) {
        const unsigned pc=entry==125?0x131748:entry==132?0x1317f0:entry==146?0x131990:0x131a0c;
        (native_execution?native_uploads:retail_uploads)(c,pc,depth);return;
    } else if(unit==0xc && entry==163) {
        (native_execution?native_text:retail_text)(c,0x131c2c,depth);return;
    } else if(unit==0xb && entry==44) {
        (native_execution?native_record:retail_record)(c,0x12cd90,depth);return;
    } else if(unit==3 && (entry==175 || entry==205 || entry==247 || entry==249)) {
        // Existing CPU residency/state writers are outside the changed owner.
        set32(c.r[2],0);
    } else if(unit==0xc && entry==103) {
        events.push_back("prepare glyphs");
    } else if(unit==0xc && entry==200) {
        st32(c.r[5].w[0],ld32(c.r[4].w[0]+8));st32(c.r[6].w[0],ld32(c.r[4].w[0]+12));
    } else if(unit==0xc && entry==246) {
        // The text parser's glyph lookup boundary supplies one cached glyph.
        // Both retail/native callers and the complete terminal writer execute.
        const auto context=c.r[5].w[0],at=context+64;
        st32(at,0x6d00);st32(at+4,0x7300);st32(at+8,37);st32(at+12,0);
        st32(context+2096,1);st32(c.r[7].w[0],1);set32(c.r[2],1);
    } else {std::fprintf(stderr,"unexpected callee %x/%u\n",unit,entry);std::abort();}
    c.pc=can_pause && ++calls==pause_call?paused:c.r[31].w[0];
}
Cpu cpu() {
    Cpu c{};set32(c.r[29],stack);set32(c.r[31],returned);set32(c.r[28],gp);c.budget=1000000;
    for(unsigned i=16;i<=23;++i)c.r[i].d[0]=0x12340000u+i;
    c.r[2].d[0]=0x55;
    c.vu0.vf[0].f[3]=1;
    for(unsigned i=0;i<4;++i)c.vu0.vf[16+i].f[i]=1;
    return c;
}
void run(Cpu &c,unsigned pc) {
    c.pc=pc;
    for(unsigned i=0;i<100 && c.pc!=returned;++i) {
        if(c.pc==paused)c.pc=c.r[31].w[0];
        if(c.pc>=0x131708 && c.pc<0x131a8c)(native_execution?native_uploads:retail_uploads)(c,c.pc,0);
        else if(c.pc>=0x131c2c && c.pc<0x131f14)(native_execution?native_text:retail_text)(c,c.pc,0);
        else if(c.pc>=0x12cd90 && c.pc<0x12d158)(native_execution?native_record:retail_record)(c,c.pc,0);
        else if(c.pc>=0x12de10 && c.pc<0x12de80)(native_execution?native_record_draw:retail_record_draw)(c,c.pc,0);
        else if(c.pc>=0x13233c && c.pc<0x132510)(native_execution?native_text_draw:retail_text_draw)(c,c.pc,0);
        else {std::fprintf(stderr,"unexpected PC %x\n",c.pc);std::abort();}
    }
    assert(c.pc==returned && c.r[29].w[0]==stack);
}
void seed(bool native,unsigned bank=0) {
    native_execution=native;calls=graphics_calls=0;images.clear();events.clear();retired.clear();registry.clear();
    std::fill_n(g_spr,kScratchpadSize,0xcc);
    std::fill_n(PS2_RAM+descriptor,320,0);std::fill_n(PS2_RAM+display,8192,0);
    st32(descriptor,~0u);st32(descriptor+4,~0u);st16(descriptor+82,1);
    at1_tim2_transfer::invalidate(cache::object);
    if(native) {st32(descriptor,dead_image);st32(descriptor+4,dead_palette);}
    for(unsigned i=0;i<131072;++i)PS2_RAM[pixels+i]=std::uint8_t(i*17+3);
    for(unsigned i=0;i<64;++i)st32(palettes+i*4,0x80000000u+i*0x010101u);
    current_bank=bank;st32(display,kScratchpadBase+bank);st32(display+48,0);
    st8(gp-31422,0);st8(gp-31421,0);
}
Cpu initialize() {auto c=cpu();set32(c.r[4],descriptor);run(c,0x131708);return c;}
void clear_events(){images.clear();events.clear();calls=graphics_calls=0;}
void preserved(const Cpu &old,const Cpu &next) {
    assert(old.r[2].d[0]==next.r[2].d[0]);
    for(unsigned i=16;i<=23;++i)assert(old.r[i].d[0]==next.r[i].d[0]);
    assert(next.r[28].w[0]==gp);
}
void constructors() {
    for(bool failed_image:{false,true}) {
        image_failed=false;
        seed(false);const auto old=initialize();const auto expected=images;const auto expected_events=events;
        std::array<std::uint8_t,320> desc;std::memcpy(desc.data(),PS2_RAM+descriptor,320);
        image_failed=failed_image;
        seed(true);const auto next=initialize();
        assert(!graphics_calls && images==expected);preserved(old,next);
        assert(expected_events==std::vector<std::string>({"palette allocate","palette","image allocate","image"}));
        assert(events==std::vector<std::string>({"palette","image"}));
        assert(!std::memcmp(desc.data()+8,PS2_RAM+descriptor+8,24));
        assert(!std::memcmp(desc.data()+40,PS2_RAM+descriptor+40,72));
        assert(!std::memcmp(desc.data()+304,PS2_RAM+descriptor+304,16));
        std::uint64_t policy{};std::memcpy(&policy,desc.data()+32,8);
        assert(ld64(descriptor+32)==(policy&scene_source::material_texture_fields));
        assert(ld32(descriptor)==dead_image && ld32(descriptor+4)==dead_palette);
        assert(images.size()==2 && images.back().bytes.size()==131072);
        assert(at1_tim2_transfer::published({cache::object,0,0}) &&
               at1_tim2_transfer::published({cache::object,1,0}));
    }
    image_failed=palette_failed=false;
}
void update(bool palette,bool dirty,unsigned pause=0) {
    const auto execute=[&](bool native) {
        seed(native);initialize();clear_events();pause_call=pause;
        if(palette) {
            st32(descriptor+100,palettes+512);
            for(unsigned i=0;i<64;++i)st32(palettes+512+i*4,0x40001200u+i);
        } else PS2_RAM[pixels+131071]^=0x31;
        st8(gp-(palette?31421:31422),dirty);
        auto c=cpu();set32(c.r[4],display);run(c,palette?0x131a0c:0x131990);
        assert(!ld8(gp-(palette?31421:31422)));
        if(native)assert(current_bank==0 && ld32(display)==kScratchpadBase && !ld32(display+48));
        return c;
    };
    pause_call=0;const auto old=execute(false);const auto expected=images;const auto expected_events=events;
    pause_call=0;const auto next=execute(true);preserved(old,next);
    assert(!graphics_calls && images==expected);
    assert(expected_events==(dirty?std::vector<std::string>{"flush",palette?"palette":"image"}:std::vector<std::string>{}));
    assert(events==(dirty?std::vector<std::string>{palette?"palette":"image"}:std::vector<std::string>{}));
    pause_call=0;
}

template<class F> void refuses(F &&f) {bool refused=false;try {f();}catch(const std::runtime_error&){refused=true;}assert(refused);}
void guards() {
    palette_failed=true;seed(false);initialize();assert(images.front().format==63);
    seed(true);initialize();assert(images.size()==2 && images.front().format==0 && !graphics_calls);
    palette_failed=false;
    seed(true);initialize();clear_events();
    const auto live=cache::image(true);
    auto copy=std::vector<std::uint8_t>(live.pixels.begin(),live.pixels.end());
    at1_tim2_transfer::Upload saved{live.source,live.width,live.height,live.format,copy};
    assert(cache::matches_saved_image(saved));
    copy[3]^=0x11;
    assert(!cache::matches_saved_image(saved));
    copy[3]^=0x11;
    auto other=saved;other.source.object=descriptor;
    assert(!cache::matches_saved_image(other));
    st32(descriptor+100,palettes+16);
    assert(!cache::matches_saved_image(saved));st32(descriptor+100,palettes);
    auto old_font=cache::image(false);
    std::vector<std::uint8_t> snapshot(old_font.pixels.begin(),old_font.pixels.end());
    old_font.pixels=snapshot;
    assert(cache::matches_saved_image(old_font));
    st8(pixels+33,ld8(pixels+33)^0x7f);
    assert(!cache::matches_saved_image(old_font) && cache::matches_saved_image(saved));
    for(const auto &source:cache::sources) {
        const auto original=ld8(source.first);st8(source.first,original^1);
        refuses([&]{cache::require_source(static_cast<cache::Author>(&source-cache::sources));});
        st8(source.first,original);
    }
    cache::require_source(cache::Author::record);const auto tag=ld64(0xa76eb0);
    st64(0xa76eb0,tag^1);refuses([&]{cache::require_source(cache::Author::record);});st64(0xa76eb0,tag);
    cache::require_source();source_memory_revision::replace_ram(PS2_RAM);
    PS2_RAM[0x131748]^=1;refuses([&]{cache::require_source();});st8(0x131748,ld8(0x131748)^1);
    auto c=cpu();set32(c.r[16],display);set32(c.r[17],descriptor);st32(descriptor+100,kRamSize-32);
    refuses([&]{cache::refresh(c,true);});assert(images.empty());st32(descriptor+100,palettes);
    reject_publication=true;refuses([&]{cache::refresh(c,false);});reject_publication=false;
    assert(images.empty());

}
void lifetime() {
    seed(true);initialize();clear_events();
    const auto old_image=registry.find({cache::object,0,0});
    const auto old_source=registry.find({cache::object,1,0});
    const auto old_palette=registry.load_palette({},*old_source,{0,16,0,0,resources::PaletteOrder::csm1_4});
    assert(old_palette && old_palette->entries[8]==ld32(palettes+16*4));
    const auto before=resources::decode(*old_image,old_palette.get(),0,false,32,1,0,0);assert(before);
    PS2_RAM[pixels]^=0xff;st32(palettes+4,0x40102030);
    auto c=cpu();set32(c.r[16],display);set32(c.r[17],descriptor);
    cache::refresh(c,false);cache::refresh(c,true);
    const auto next=registry.find({cache::object,0,0});
    assert(next->id==old_image->id && next->revision!=old_image->revision);
    assert(resources::decode(*old_image,old_palette.get(),0,false,32,1,0,0)==before);
    at1_texture_manager::retire(c,descriptor);
    assert(retired==std::vector<std::uint64_t>{cache::object} && !registry.find({cache::object,0,0}));
    assert(resources::decode(*old_image,old_palette.get(),0,false,32,1,0,0)==before);
    cache::refresh(c,false);assert(registry.find({cache::object,0,0})->id!=old_image->id);
    const std::array<std::uint8_t,4> sample{1,2,3,4};
    const resources::SourceKey hip{0xc800000000000001ull},managed{descriptor+320};
    const auto independent=registry.upload(hip,{1,1,0},sample);
    assert(registry.upload(managed,{1,1,0},sample));
    retired.clear();at1_texture_manager::retire(c,0);
    assert(retired==std::vector<std::uint64_t>({cache::object,0}));
    assert(!registry.find({cache::object,0,0}) && !registry.find(managed) && registry.find(hip)==independent);
    assert(resources::decode(*old_image,old_palette.get(),0,false,32,1,0,0)==before);
}
}
int main(int argc,char **argv) {
    assert(argc==3);std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(0x1000);elf.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);assert(elf);
    source_memory_revision::replace_ram(PS2_RAM);at1_tim2_transfer::submit.store(publish);at1_tim2_transfer::retire.store(retire);
    const std::string mode=argv[2];
    if(mode=="constructors")constructors();
    else if(mode=="updates")for(bool palette:{false,true})for(bool dirty:{false,true})update(palette,dirty);
    else if(mode=="yield") {for(unsigned pause=1;pause<=8;++pause){pause_call=pause;constructors();}pause_call=0;
        for(bool palette:{false,true})update(palette,true,1);}
    else if(mode=="guards")guards();
    else if(mode=="lifetime")lifetime();else std::abort();
    std::printf("PASS %s: glyph cache source bytes, ordered publication and real draw materials\n",argv[2]);
}
