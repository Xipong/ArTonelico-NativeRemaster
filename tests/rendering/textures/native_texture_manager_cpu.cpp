#include "../../fixtures/ram_probe.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include "at1_texture_manager.hpp"
#include "at1_native_effect_assets.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {

bool preempt(Cpu &){return false;}

void bad_entry(Cpu&,unsigned){std::abort();}
void breakpoint(Cpu&,unsigned){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned display=0x1800000,packet=0x1810000,pixels=0x1820000,palettes=0x1830000,stack=0x1f00000;
constexpr unsigned returned=0x12345678,paused=0x87654321;
unsigned texture=7,allocated_block=0x2000,palette_block=0x2807;
bool yielding{},native_execution{};
unsigned graphics_calls{},source_pending{},source_cursor{};
struct Image {
    scene_source::ImageSource source;
    unsigned width,height,format;
    std::vector<std::uint8_t> pixels;
    bool operator==(const Image &) const = default;
};
std::vector<Image> images;
enum class Event {load,allocate,flush,publish,residency,retire};
std::vector<Event> events;
std::vector<std::uint64_t> retired;
void callee(Cpu&,unsigned,unsigned,unsigned);
void retail_residency(Cpu&,unsigned,unsigned);
bool publish(Cpu&,unsigned owner,const at1_tim2_transfer::Upload &value) {
    assert(value.valid() && owner==display && ld32(display+48)==source_pending && ld32(display)==source_cursor);
    images.push_back({value.source,value.width,value.height,value.format,
        {value.pixels.begin(),value.pixels.end()}});
    events.push_back(Event::publish);return true;
}
void retire(Cpu&,std::uint64_t object) {retired.push_back(object);events.push_back(Event::retire);}
}
namespace ps2 {
void dispatch(Cpu&,unsigned,unsigned){std::abort();}
void call(Cpu&,unsigned,unsigned){std::abort();}
}
namespace {
#include "texture_manager_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    const auto descriptor=at1_texture_manager::descriptors+320*texture;
    if(unit==3 && entry==61) {
        assert(!native_execution);
        events.push_back(Event::residency);retail_residency(c,0x10c808,depth);return;
    }
    if(unit==3 && entry==86) {events.push_back(Event::load);st16(c.r[4].w[0]+82,1);}
    else if(unit==3 && entry==120) {
        assert(!native_execution);
        events.push_back(Event::allocate);st32(c.r[4].w[0],allocated_block);set32(c.r[2],allocated_block);
    } else if(unit==0 && entry==156) {assert(!native_execution);events.push_back(Event::allocate);set32(c.r[2],palette_block);}
    else if(unit==1 && entry==259) {
        assert(!native_execution);events.push_back(Event::flush);st32(display,packet);st32(display+48,0);
    } else if(unit==3 && entry==199) {
        assert(!native_execution);++graphics_calls;st32(display+48,ld32(display+48)+2);st32(display,ld32(display)+32);
    } else if((unit==0x8f && (entry==253 || entry==132)) || (unit==0x90 && entry==314)) {
        assert(!native_execution);++graphics_calls;set32(c.r[2],0);
    } else if(unit==0x8f && entry==158) {
        assert(!native_execution);++graphics_calls;
        const auto buf=ld64(c.r[4].w[0]+16),rect=ld64(c.r[4].w[0]+48);
        const auto width=unsigned(rect&0xfff),height=unsigned((rect>>32)&0xfff),format=unsigned(buf>>56);
        const bool palette=c.r[4].w[0]==descriptor+208;
        const auto count=(std::uint64_t(width)*height*at1_tim2_transfer::transfer_bits(format)+7)/8;
        images.push_back({{descriptor,unsigned(palette),palette ? unsigned(ld16(descriptor+304)) : 0u},
            width,height,format,
            {PS2_RAM+c.r[5].w[0],PS2_RAM+c.r[5].w[0]+count}});
        events.push_back(Event::publish);set32(c.r[2],0);
    } else if(unit==3 && entry==65) {
        if(native_execution) {native_retire(c,0x10c8d4,depth);return;}
        st32(descriptor,~0u);st32(descriptor+4,~0u);
    }
    else if(unit==0 && entry==73) {set32(c.r[2],0);}
    else if(unit==0xb5 && entry==250) {set32(c.r[2],0);}
    else if(unit==0xb5 && entry==158) {std::memset(PS2_RAM+c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]);}
    else std::abort();
    const bool source_callback=(unit==3 && (entry==86 || entry==120)) || (unit==0 && entry==156);
    if(source_callback && std::exchange(yielding,false)) {c.pc=paused;return;}
    c.pc=c.r[31].w[0];
}
struct Case {unsigned format,width,height,palette_format,palette_count,bank;bool csm2;};
Cpu seed(const Case &test,bool palette,bool pending,bool unloaded=false) {
    at1_tim2_transfer::invalidate(0);
    const auto d=at1_texture_manager::descriptors+320*texture;
    std::fill(PS2_RAM+d,PS2_RAM+d+320,0);
    st32(d,allocated_block);st32(d+4,palette_block);st16(d+8,test.format);st16(d+10,test.palette_format);
    st16(d+14,(test.width+63)/64);st16(d+16,test.palette_count);st16(d+22,test.width);st16(d+24,test.height);
    st16(d+26,32);st16(d+28,4);st16(d+80,1);st16(d+82,!unloaded);st16(d+304,test.bank);st16(d+306,0xffff);
    st64(d+32,0x200000040000c000ull|(std::uint64_t(test.csm2)<<55));
    st32(d+96,pixels);st32(d+100,palettes);
    for(unsigned i=0;i<16384;++i) {PS2_RAM[pixels+i]=std::uint8_t(i*17+texture);PS2_RAM[palettes+i]=std::uint8_t(i*29+texture);}
    const auto build=[&](bool clut) {
        Cpu c{};set32(c.r[29],stack-1024);set32(c.r[31],returned);c.budget=100000;
        set32(c.r[4],d+(clut ? 208 : 112));set32(c.r[5],clut ? palette_block : allocated_block);
        set32(c.r[6],clut ? 1 : (test.width+63)/64);set32(c.r[7],clut ? test.palette_format : test.format);
        const bool eight=test.format==0x13 || test.format==0x1b;
        set32(c.r[10],clut ? (test.csm2 ? 16 : eight ? 16 : 8) : test.width);
        set32(c.r[11],clut ? (test.csm2 ? test.palette_count : eight ? 16 : 2) : test.height);
        retail_setup(c,0x33e018);assert(c.pc==returned);
    };
    build(false);build(true);
    source_pending=pending;source_cursor=packet+(pending ? 16 : 0);
    st32(display,source_cursor);st32(display+4,packet);st32(display+48,pending);
    st32(0xa7a748,0x2800);st32(0xa7a738,0); // palette pool base and image residency threshold
    std::fill(PS2_RAM+0xc25520,PS2_RAM+0xc26120,0xff);
    Cpu cpu{};
    for(unsigned i=1;i<32;++i)cpu.r[i].d[0]=0x1234000000000000ull+i;
    set32(cpu.r[29],stack);set32(cpu.r[31],returned);set32(cpu.r[4],display);set32(cpu.r[5],texture);
    cpu.budget=1000000;
    images.clear();events.clear();retired.clear();graphics_calls=0;
    (void)palette;return cpu;
}
void run(Cpu &cpu,bool palette,bool native,bool pause,unsigned result=1) {
    native_execution=native;yielding=pause;
    const auto owner=native ? native_manager : retail_manager;
    owner(cpu,palette ? 0x10cd80 : 0x10cbd4,0);
    if(cpu.pc==paused) {
        assert(images.empty());
        if(native) {
            const auto saved=cpu;
            const std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
            std::memset(PS2_RAM,0,kRamSize);cpu={};
            std::memcpy(PS2_RAM,ram.data(),ram.size());cpu=saved;
            source_memory_revision::replace_ram(PS2_RAM);
        }
        owner(cpu,cpu.r[31].w[0],0);
    }
    if(cpu.pc!=returned || cpu.r[29].w[0]!=stack || cpu.r[2].w[0]!=result) {
        std::fprintf(stderr,"texture manager ABI: slot=%u palette=%d native=%d pc=%08x sp=%08x v0=%u expected=%u\n",
            texture,palette,native,cpu.pc,cpu.r[29].w[0],cpu.r[2].w[0],result);
        std::abort();
    }
}
void exercise(const Case &test,bool palette,bool pending,bool pause,bool unloaded) {
    const auto d=at1_texture_manager::descriptors+320*texture;
    auto old=seed(test,palette,pending,unloaded);run(old,palette,false,pause);
    const auto expected=images;
    auto expected_events=events;std::erase(expected_events,Event::flush);
    std::erase(expected_events,Event::allocate);std::erase(expected_events,Event::residency);
    assert(graphics_calls==5 && expected.size()==1);
    std::array<std::uint8_t,320> descriptor;std::memcpy(descriptor.data(),PS2_RAM+d,320);
    auto next=seed(test,palette,pending,unloaded);
    std::array<std::uint8_t,3072> residency;std::memcpy(residency.data(),PS2_RAM+0xc25520,residency.size());
    st32(d,0xdeadbeef);st32(d+4,0x5badcafe);
    std::memcpy(descriptor.data(),PS2_RAM+d,8);
    const auto transfer_word=ld64(d+(palette ? 224 : 128));
    run(next,palette,true,pause);
    assert(graphics_calls==0 && images==expected && events==expected_events);
    assert(!std::memcmp(residency.data(),PS2_RAM+0xc25520,residency.size()));
    // Neither the old placement slots/tables nor transfer envelopes are read
    // or written. Material policy retains only its semantic source fields.
    const unsigned transfer=palette ? 224 : 128;
    assert(ld64(d+transfer)==transfer_word);
    std::memcpy(descriptor.data()+transfer,&transfer_word,8);
    std::uint64_t policy{};std::memcpy(&policy,descriptor.data()+32,8);
    policy&=scene_source::material_texture_fields;std::memcpy(descriptor.data()+32,&policy,8);
    assert(!std::memcmp(descriptor.data(),PS2_RAM+d,descriptor.size()));
    for(unsigned i=16;i<=23;++i)assert(next.r[i].d[0]==old.r[i].d[0]);
    const auto retained=images.front();
    PS2_RAM[palette ? palettes : pixels]^=0xff;
    assert(images.front()==retained);
}
// A receipt is per bank, not a highest-published watermark. Image-only
// invalidation must preserve both nearby and far apart, nonconsecutive banks.
void sparse_bank_receipts() {
    namespace tx=at1_tim2_transfer;
    const auto d=at1_texture_manager::descriptors+320*texture;
    const auto other=d+320;
    auto &receipts=tx::publications();
    receipts.remember({d,0,0},{});
    for(const unsigned bank:{0u,3u,31u,32u,63u,64u,65535u,64u})
        receipts.remember({d,1,bank},{});
    receipts.remember({other,1,63},{});
    tx::invalidate(d,0);
    assert(!tx::published({d,0,0}));
    for(const unsigned bank:{0u,3u,31u,32u,63u,64u,65535u})assert(tx::published({d,1,bank}));
    for(const unsigned bank:{1u,30u,33u,62u,65u,65534u})assert(!tx::published({d,1,bank}));
    tx::invalidate(d,1);
    for(const unsigned bank:{0u,3u,31u,32u,63u,64u,65535u})assert(!tx::published({d,1,bank}));
    assert(tx::published({other,1,63}));
    receipts.remember({d,1,65535},{});
    assert(tx::published({d,1,65535}) && !tx::published({d,1,63}));
    tx::invalidate(0);
}
void lifetimes() {
    const Case test{0x13,64,16,0,1,0,false};
    const auto d=at1_texture_manager::descriptors+320*texture;
    for(unsigned which=0;which<3;++which) {
        const unsigned pc=which==0 ? 0x10a7c8 : which==1 ? 0x10d0b0 : 0x10c5d8;
        const auto old=which==0 ? retail_reinitialize : which==1 ? retail_release : retail_reset;
        const auto next=which==0 ? native_reinitialize : which==1 ? native_release : native_reset;
        auto cpu=seed(test,false,false);set32(cpu.r[4],which==0 ? d : texture);old(cpu,pc,0);
        std::vector<std::uint8_t> expected(PS2_RAM+at1_texture_manager::descriptors,
            PS2_RAM+at1_texture_manager::descriptors+320*4181);
        const auto result=cpu;
        cpu=seed(test,false,false);set32(cpu.r[4],which==0 ? d : texture);next(cpu,pc,0);
        assert(retired==(which==2 ? std::vector<std::uint64_t>{at1_glyph_cache::object,0} :
            std::vector<std::uint64_t>{d}));
        // Resource fields +0/+4 have no native reader. Global reset now clears
        // only the authored table; release preserves the unused bytes.
        for(unsigned i=0;i<at1_texture_manager::count;++i)
            std::memcpy(expected.data()+i*320,PS2_RAM+at1_texture_manager::descriptors+i*320,8);
        assert(!std::memcmp(expected.data(),PS2_RAM+at1_texture_manager::descriptors,expected.size()));
        assert(cpu.pc==result.pc && cpu.r[29].d[0]==result.r[29].d[0]);
    }
}
// Exercise the real deferred-RAM contract through the retail AOT upload
// entry. A capture elsewhere in RAM must not become an upload dependency.
void deferred_upload(bool palette) {
    constexpr unsigned before=0x1840000,after=0x1850000;
    const Case test{0x13,64,16,0,4,2,false};
    const auto read=palette ? palettes+test.bank*1024 : pixels;
    constexpr unsigned size=1024;
    auto c=seed(test,palette,false);

    // Reauthenticate the lifecycle instructions while writes are pending.
    source_memory_revision::replace_ram(ram_identity());
    std::vector<unsigned> completed;
    const auto defer=[&](unsigned at,unsigned bytes,std::uint8_t value) {
        publish_ram_probe(at,bytes,[&,at,bytes,value](std::uint8_t *dest) {
            completed.push_back(at);
            std::fill_n(dest,bytes,value);
        });
    };
    defer(before,1,1);
    // Overlap just the final byte; adjacency alone must not trigger a join.
    defer(read+size-1,1,0x6a);
    defer(read+size,1,0xa5);
    defer(after,1,2);
    run(c,palette,true,false);

    assert((completed==std::vector<unsigned>{read+size-1}));
    assert(images.size()==1 && images.front().pixels.size()==size &&
           images.front().pixels.back()==0x6a);
    assert(ld8(after)==2);
    assert((completed==std::vector<unsigned>{read+size-1,after}));
    assert(ld8(before)==1 && ld8(read+size)==0xa5 && completed.size()==4);

    c=seed(test,palette,false);
    completed.clear();
    defer(before,1,1);
    run(c,palette,true,false);
    assert(images.size()==1 && completed.empty());
    assert(ld8(before)==1 && completed==std::vector<unsigned>{before});
}

// The retail image entry returns zero for indices below seven, before its
// upload tail. Preserve that ABI; separately exercise the native image upload
// owner with the exact post-prologue registers, and the decoded palette entry
// (which has no such index guard). Neither may read a surface's former RAM.
void surface_uploads() {
    const auto previous_texture=texture;
    namespace model=at1::display_resources;
    const auto epoch=scene_source::world_epoch.load();
    for(unsigned index:{2u,3u,4u}) {
        texture=index;
        const auto d=at1_texture_manager::indexed_descriptor(index);
        auto c=seed({0,32,8,0,0,0,false},false,false);
        if(index==4) {
            const auto lease=at1::surface_resources::create(display,epoch,
                {256,256,model::ColorFormat::rgba5551,model::DepthFormat::unsigned32});
            at1_surface_source::select_texture(lease);
        } else {
            at1_display_source::owner.initialize(display,epoch,
                {640,448,model::ColorFormat::rgb8,model::DepthFormat::unsigned16},{640,448});
            at1_display_source::owner.bind_texture_color(index-2,index-2);
        }
        st32(d+96,~0u);st32(d+100,~0u);
        const auto policy=ld64(d+32);
        // 10CC08: SLTI index,7; 10CC0C: branch to the epilogue,
        // with v0=0 in the delay slot. Both decoded entries must agree.
        auto retail=c;
        run(retail,false,false,false,0);
        run(c,false,true,false,0);
        assert(images.empty() && events.empty() && !graphics_calls);
        // Exercise the owner independently of the retail entry guard.
        // These are the registers authored by the image prologue.
        auto tail=c;
        set32(tail.r[16],d);set32(tail.r[17],index);set32(tail.r[18],display);
        const auto budget=tail.budget;
        at1_texture_manager::upload(tail,false);
        assert(tail.r[2].w[0]==1 && tail.budget==budget-16);
        // The palette entry reaches its real AOT upload tail for these slots.
        set32(c.r[4],display);set32(c.r[5],index);
        run(c,true,true,false);
        assert(images.empty() && events.empty() && !graphics_calls);
        assert(!at1_tim2_transfer::published({d,0,0}) &&
               !at1_tim2_transfer::published({d,1,0}));
        assert(ld16(d+306)==0);
        assert(ld32(d+96)==~0u && ld32(d+100)==~0u && ld64(d+32)==policy);
        at1_surface_source::clear();at1::surface_resources::retire(display);
        at1_display_source::owner.reset();
    }
    texture=previous_texture;
}

void payload_bounds() {
    const Case test{0x13,64,16,0,4,2,false};
    const auto d=at1_texture_manager::indexed_descriptor(texture);
    // Bank 2 adds 2048 bytes. A null/aliased-null base previously passed the
    // final-span check and silently read unrelated low RAM.
    for(unsigned pointer:{0u,0x80000000u,0x70000000u,kRamSize-1024u}) {
        auto c=seed(test,true,false);
        st32(d+100,pointer);
        bool refused=false;
        try {run(c,true,true,false);}
        catch(const std::runtime_error &error) {
            const std::string message=error.what();
            refused=message.find("Source texture-manager payload exceeds RAM")!=std::string::npos &&
                message.find("pointer="+std::to_string(pointer)+" ")!=std::string::npos &&
                message.find("source_pc="+std::to_string(0x10cdc0u)+" ")!=std::string::npos;
        }
        assert(refused && images.empty() && ld16(d+306)==0xffff);
        assert(!at1_tim2_transfer::published({d,1,test.bank}));
    }
    // A real last-bank interval ending exactly at the RAM boundary remains valid.
    auto c=seed(test,true,false);
    st32(d+100,kRamSize-3072u);
    std::fill_n(PS2_RAM+kRamSize-1024u,1024,0x6a);
    run(c,true,true,false);
    assert(images.size()==1 && images.front().pixels==std::vector<std::uint8_t>(1024,0x6a));
    assert(ld16(d+306)==test.bank);
}

void reuse() {
    const Case test{0x13,64,16,0,4,2,false};
    const auto d=at1_texture_manager::descriptors+320*texture;
    auto c=seed(test,false,false);
    run(c,false,true,false);
    set32(c.r[4],display);set32(c.r[5],texture);run(c,true,true,false);
    assert(at1_texture_manager::image_ready(d) && at1_texture_manager::palette_ready(d));
    const auto previous=images;
    const auto pointer=ld32(d+96);st32(d+96,~0u);
    set32(c.r[4],display);set32(c.r[5],texture);run(c,false,true,false);
    assert(images==previous); // a ready image never rescans or copies its source pixels
    st32(d+96,pointer);
    set32(c.r[4],texture);native_retire(c,0x10c8d4);
    assert(!at1_texture_manager::image_ready(d) && !at1_texture_manager::palette_ready(d));
    assert(retired==std::vector<std::uint64_t>{d});
    PS2_RAM[pixels]^=0xff;PS2_RAM[palettes+2*1024]^=0xff;
    set32(c.r[4],display);set32(c.r[5],texture);run(c,false,true,false);
    set32(c.r[4],display);set32(c.r[5],texture);run(c,true,true,false);
    assert(images.size()==4 && images[0]==previous[0] && images[1]==previous[1]);
    assert(images[2].pixels[0]!=(images[0].pixels[0]) && images[3].pixels[0]!=(images[1].pixels[0]));
    assert(ld16(d+306)==2);
    source_memory_revision::replace_ram(PS2_RAM);
    assert(!at1_texture_manager::image_ready(d));
    set32(c.r[4],display);set32(c.r[5],texture);run(c,false,true,false);
    assert(images.size()==5 && images[4]==images[2]);
    const auto instruction=ld8(0x10cbd4);st8(0x10cbd4,instruction^1);
    bool rejected=false;
    try {set32(c.r[4],display);set32(c.r[5],texture);run(c,false,true,false);}
    catch(const std::runtime_error&){rejected=true;}
    assert(rejected);st8(0x10cbd4,instruction);
}
}
int main(int argc,char **argv) {
    assert(argc==2);ee_fixture::load_retail_payload(argv[1], PS2_RAM);
    source_memory_revision::replace_ram(PS2_RAM);
    at1_tim2_transfer::submit.store(publish);at1_tim2_transfer::retire.store(retire);
    const std::array cases{
        Case{0,32,8,0,1,0,false},Case{1,16,7,0,1,0,false},Case{2,32,8,0,1,0,false},
        Case{0x13,64,16,0,4,2,false},Case{0x1b,32,16,2,1,0,false},
        Case{0x14,32,16,0,4,3,false},Case{0x24,64,16,2,1,0,false},
        Case{0x2c,64,16,2,4,0,true},Case{0x13,64,16,2,8,0,true}};
    for(const auto &test:cases)for(bool pending:{false,true})for(bool pause:{false,true})
        for(bool unloaded:{false,true}) {
            texture=texture==7 ? 63 : texture==63 ? 785 : 7;
            exercise(test,false,pending,pause,unloaded);
            if(test.format>=0x13)exercise(test,true,pending,pause,unloaded);
        }
    lifetimes();reuse();sparse_bank_receipts();deferred_upload(false);deferred_upload(true);
    surface_uploads();payload_bounds();
    auto invalid=seed({1,17,7,0,1,0,false},false,false);
    bool refused=false;
    try {run(invalid,false,true,false);}catch(const std::runtime_error&){refused=true;}
    assert(refused && images.empty());
    std::puts("source texture manager: exact retail payloads, yielding CPU loaders, callee ABI, selected banks and native lifetime retirement passed");
}
