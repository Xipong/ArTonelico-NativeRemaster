#include "../../fixtures/retail_ee_image.hpp"
#include "at1_display_source.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_capture_source.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {
void check(bool value,const char *why) { if (!value) throw std::runtime_error(why); }
constexpr unsigned display=0xade9c0,env=0xade670,stack=0x1f00000,gp=0x1e00000;
constexpr unsigned sdk=0x8be8b0,returned=0x12345678;
bool native_mode{},change_counter_between_descriptors{};
std::map<unsigned,std::uint64_t> hardware;
std::vector<std::pair<unsigned,std::uint64_t>> hardware_writes;
std::vector<std::vector<ps2::Reg128>> submissions;
std::vector<at1::display_resources::Turn> turns;
std::vector<std::pair<unsigned,unsigned>> calls;
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(unsigned at) {
    if (at==0x12001000) return 3ull<<16;
    if (at==0x1000a000) return 0;
    return hardware[at];
}
std::uint32_t slow_ld32(unsigned at) { return slow_ld64(at); }
std::uint16_t slow_ld16(unsigned at) { return slow_ld64(at); }
std::uint8_t slow_ld8(unsigned at) { return slow_ld64(at); }
void slow_st64(unsigned at,std::uint64_t value) {
    hardware[at]=value;hardware_writes.emplace_back(at,value);
    if (at==0x1000a000 && (value&256)) {
        const auto start=unsigned(hardware[0x1000a010]),count=unsigned(hardware[0x1000a020]);
        check(count && count<=23 && start<kRamSize-count*16,"original display DMA bounds");
        std::vector<Reg128> packet(count);
        std::memcpy(packet.data(),g_ram+start,count*16);submissions.push_back(std::move(packet));
    }
}
void slow_st32(unsigned at,std::uint32_t value) { slow_st64(at,value); }
void slow_st16(unsigned at,std::uint16_t value) { slow_st64(at,value); }
void slow_st8(unsigned at,std::uint8_t value) { slow_st64(at,value); }
void slow_ld128(unsigned,Reg128&) { throw std::runtime_error("unexpected MMIO vector read"); }
void slow_st128(unsigned,const Reg128&) { throw std::runtime_error("unexpected MMIO vector write"); }
}
namespace ps2 {
bool preempt(Cpu&) { throw std::runtime_error("unexpected source preemption"); }
void breakpoint(Cpu&,unsigned) { throw std::runtime_error("unexpected source arithmetic trap"); }
}
namespace proof { using namespace ps2; }
#include "native_display_source_oracle.inc"
namespace proof {
void leaf(Cpu &c,unsigned unit,unsigned entry) {
    calls.emplace_back(unit,entry);c.r[2].d[0]=0;c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned entry,unsigned) {
    if (entry==207 && native_mode) return oracle::native_run(c,0x33ef60);
    if (const auto pc=sdk_pc(entry)) return oracle::sdk_run(c,pc);
    if (entry==128) { c.r[2].d[0]=1;c.pc=c.r[31].w[0];return; }
    leaf(c,0x8f,entry);
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    check(entry==249,"source main internal call");oracle::main_run(c,0x10681c);
}
void unit_0002(Cpu &c,unsigned entry,unsigned) {
    if(entry==220 || entry==222) return oracle::dimensions_run(c,entry==220 ? 0x109f70 : 0x109fac);
    leaf(c,2,entry);
}
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    if(entry==135 || entry==138) {
        const auto pc=entry==135 ? 0x10d1ec : 0x10d288;
        if(native_mode)oracle::native_descriptor_run(c,pc);else oracle::descriptor_run(c,pc);
        if(entry==138 && change_counter_between_descriptors && c.r[16].w[0]==2)
            st32(display+32,ld32(display+32)^1u);
        return;
    }
    leaf(c,3,entry);
}
#define LEAF(UNIT,VALUE) void unit_##UNIT(Cpu&c,unsigned entry,unsigned){leaf(c,VALUE,entry);}
LEAF(000C,0xc) LEAF(0013,0x13) LEAF(008B,0x8b)
LEAF(008C,0x8c) LEAF(008D,0x8d) LEAF(0090,0x90) LEAF(0091,0x91) LEAF(00B5,0xb5)
#undef LEAF
}
namespace {
using namespace ps2;
using model=at1_display_source::model::Owner;
bool receive(const ::at1::display_resources::Turn &turn) { turns.push_back(turn);return true; }
void clear_observations() { hardware.clear();hardware_writes.clear();submissions.clear();turns.clear();calls.clear(); }
Cpu registers() {
    Cpu cpu{};
    for (unsigned i=1;i<32;++i) {
        cpu.r[i].d[0]=0x1234567800000000ull+i;cpu.r[i].d[1]=0x8765432100000000ull+i;
    }
    cpu.hi.d[0]=17;cpu.hi.d[1]=19;cpu.lo.d[0]=23;cpu.lo.d[1]=29;
    cpu.r[29].d[0]=stack;cpu.r[28].d[0]=gp;cpu.r[31].d[0]=returned;cpu.budget=1000000;
    return cpu;
}
void source_fields() {
    st16(display+52,640);st16(display+54,448);st16(display+56,1);
    st16(display+58,1);st16(display+60,1);st16(display+62,58);
    st32(display+32,0);st32(display+64,0);st32(display+80,1);st32(display+100,0);
    st32(gp-32408,0x1800000);st32(gp-32404,0x1804000);
}
void initialize() {
    source_fields();native_mode=true;
    auto c=registers();c.r[18].d[0]=display;c.r[19].d[0]=env;
    c.r[5].d[0]=1;c.r[31].d[0]=returned;
    // The pinned init's admitted body follows unrelated device setup. Its
    // actual SDK constructors, mode reset, two clears and epilogue all run.
    for (unsigned i=0;i<5;++i) st64(stack+32+i*8,c.r[16+i].d[0]);
    st64(stack+64,returned);
    oracle::main_run(c,0x106554);
    check(turns.size()==2 && turns[0].draw_bank==0 && turns[1].draw_bank==1,"initial source banks");
    check(turns[0].resources==turns[1].resources,"initial banks have one source lifetime");
    check(turns[0].clear.enabled && turns[1].clear.enabled && turns[1].clear.rgba==0x80000000u,"initial clear policy");
    check((ld64(env+96)&511)==140 && (ld64(env+464)&511)==0 &&
          (ld64(env+112)&511)==280 && (ld64(env+480)&511)==280,"retail main surface aliases");
    check(ld64(env+208)==0x50000 && ld64(env+336)==0x50000 &&
          ld64(env+432)==0x30000 && ld64(env+800)==0x30000,"original clear test tail");
    check(ld64(env+192)==0 && ld64(env+176)==1 && ld64(env+160)==1,"original main dither/clamp/primitive control");
    check(c.pc==returned,"source init returns");clear_observations();
}
void cpu_equal(const Cpu &a,const Cpu &b) {
    if (std::memcmp(&a,&b,sizeof a)) {
        for (unsigned i=0;i<32;++i) if(std::memcmp(&a.r[i],&b.r[i],sizeof a.r[i]))
            std::fprintf(stderr,"GPR %u expected=%llx/%llx actual=%llx/%llx\n",i,
                (unsigned long long)a.r[i].d[0],(unsigned long long)a.r[i].d[1],
                (unsigned long long)b.r[i].d[0],(unsigned long long)b.r[i].d[1]);
        std::fprintf(stderr,"pc=%x/%x budget=%d/%d\n",a.pc,b.pc,a.budget,b.budget);
        throw std::runtime_error("native publisher CPU effects differ from original AOT");
    }
}
struct Result { Cpu cpu;std::vector<std::uint8_t> ram;std::vector<std::vector<Reg128>> packets; };
Result differential(Cpu input,unsigned entry,bool main) {
    const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
    clear_observations();native_mode=false;auto reference=input;
    if (main) oracle::main_run(reference,entry);else oracle::sdk_run(reference,entry);
    Result expected{reference,{g_ram,g_ram+kRamSize},submissions};const auto expected_calls=calls;
    std::memcpy(g_ram,before.data(),kRamSize);source_memory_revision::replace_ram(g_ram);
    clear_observations();native_mode=true;auto actual=input;
    if (main) oracle::main_run(actual,entry);else oracle::native_run(actual,entry);
    cpu_equal(reference,actual);
    check(!std::memcmp(g_ram,expected.ram.data(),kRamSize),"native publication changed caller RAM/stack effects");
    check(calls==expected_calls,"native source caller housekeeping changed");
    check(submissions.empty(),"native publication still submitted GIF DMA");
    check(std::none_of(hardware_writes.begin(),hardware_writes.end(),[](auto w){return w.first>=0x12000000;}),
          "native publication still wrote display MMIO");
    return expected;
}
void publisher() {
    initialize();
    for (unsigned revision: {1u,3u}) for (unsigned counter:{0u,1u,2u,0xffffffffu}) {
        st16(sdk+6,revision);st32(display+32,counter);
        auto c=registers();c.r[16].d[0]=display;c.r[4].d[0]=env;c.r[5].d[0]=counter;c.r[31].d[0]=0x1068bc;
        const auto original=differential(c,0x33ef60,false);
        check(original.packets.size()==1 && turns.size()==1,"one source bank publication");
        check(turns[0].source_counter==counter && turns[0].draw_bank==(counter&1u) &&
              turns[0].present_bank==((counter&1u)^1u),"counter parity owns display selection");
    }
}
void frame() {
    initialize();
    auto resources=at1_display_source::owner.current();
    for (unsigned counter: {0u,1u,2u,0xffffffffu}) for (bool enabled:{true,false}) {
        st32(display+32,counter);st32(display+64,counter&1u);st32(display+48,77);st32(display+80,enabled);
        st32(display+84,31+counter);st32(display+88,61+counter);st32(display+92,97+counter);
        auto c=registers();c.r[4].d[0]=display;
        const auto original=differential(c,0x10682c,true);
        check(turns.size()==1 && original.packets.size()==1,"frame source publication count");
        check(at1_display_source::texture_descriptor(2)==turns[0].draw_color() &&
              at1_display_source::texture_descriptor(3)==turns[0].present_color(),
              "frame texture selections differ from original post-increment counter");
        const auto &turn=turns[0];const auto &packet=original.packets[0];
        check(turn.resources==resources && turn.resources->spec.width==640 && turn.resources->spec.height==448,"surface lifetime across frames");
        check(turn.clear.enabled==enabled && turn.clear.rgba==std::uint32_t(packet[19].d[0]),"native clear color equals authored RGBAQ");
        check((packet[1].d[0]&511)==(turn.draw_bank==0 ? 140u : 0u),"native draw bank equals original FRAME");
        check((packet[2].d[0]&511)==280 && turn.resources->depth,"one shared depth surface");
        check(ld32(display+32)==counter+1u && !ld32(display+48) &&
              ld32(display)==(counter&1 ? 0x1804000u : 0x1800000u) && ld32(display)==ld32(display+4),
              "original source counter and scratch selection");
    }
    st32(display+100,0xffffffffu);auto c=registers();c.r[4].d[0]=display;
    differential(c,0x10682c,true);check(turns.empty(),"disabled source frame published a turn");
}
void descriptors() {
    initialize();
    const auto resources=at1_display_source::owner.current();
    check(!at1_display_source::texture_descriptor(2) && !at1_display_source::texture_descriptor(3),
          "new lifetime inherited display texture selections");
    // Change the old layout independently. Authored bank identity must not be
    // rediscovered from these descriptor bits or from the final counter value.
    st64(env+96,(ld64(env+96)&~511ull)|13u);
    st64(env+464,(ld64(env+464)&~511ull)|27u);
    for(bool intervening:{false,true})for(unsigned counter:{0u,1u,2u,0xffffffffu}) {
        st32(display+32,counter);change_counter_between_descriptors=intervening;
        auto input=registers();input.r[4].d[0]=display;input.r[31].d[0]=0x1068f4;
        const auto saved=at1_display_source::snapshot();
        const std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
        native_mode=false;auto reference=input;oracle::descriptor_run(reference,0x10d1ec);
        const std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize);
        std::memcpy(g_ram,before.data(),kRamSize);source_memory_revision::replace_ram(g_ram);
        at1_display_source::restore(saved);
        native_mode=true;auto actual=input;oracle::native_descriptor_run(actual,0x10d1ec);
        cpu_equal(reference,actual);
        check(!std::memcmp(g_ram,expected.data(),kRamSize),"native surface selection changed source descriptor or stack writes");
        const auto bank2=(counter&1u)^1u,bank3=(counter&1u)^unsigned(intervening);
        check(at1_display_source::texture_descriptor(2)==resources->colors[bank2] &&
              at1_display_source::texture_descriptor(3)==resources->colors[bank3],
              "display descriptors did not retain their separate source selection points");
        const auto descriptor=[](unsigned index){return 0xadeae0u+320u*index;};
        check((ld64(descriptor(2)+32)&0x3fffu)==(bank2 ? 27u : 13u)*32u &&
              (ld64(descriptor(3)+32)&0x3fffu)==(bank3 ? 27u : 13u)*32u,
              "original descriptor oracle selected the wrong physical bank");
        for(const auto index:{2u,3u}) {
            const auto d=descriptor(index);
            const auto image=ld32(d+96),palette=ld32(d+100);
            // A live display surface has no EE payload. A stale/invalid
            // source pointer must not send the shared writer into TIM upload.
            st32(d+96,~0u);st32(d+100,~0u);
            check(at1_texture_manager::image_ready(d) &&
                  at1_texture_manager::image_ready(d|0x80000000u) &&
                  at1_texture_manager::palette_ready(d),
                  "display surface was treated as an unpublished RAM texture");
            at1_texture_manager::ensure(actual,d,false,0);
            at1_texture_manager::ensure(actual,d,true,0);
            check(!at1_tim2_transfer::published({d,0,0}) &&
                  !at1_tim2_transfer::published({d,1,0}) &&
                  ld32(d+96)==~0u && ld32(d+100)==~0u,
                  "surface readiness allocated a TIM image or rewrote its source");
            st32(d+96,image);st32(d+100,palette);
            const auto tex0=ld64(d+32);
            check(at1_display_source::texture_policy()==(tex0&scene_source::material_texture_fields),
                  "native display policy differs from the original sizing and descriptor author");
            const auto selected=at1_ui_texture_source::capture(index,tex0);
            check(selected && selected.surface==resources->colors[index==2 ? bank2 : bank3].value &&
                  !selected.image && !selected.palette,
                  "source sprite selected a packed image instead of the authored display surface");
            check(!at1_ui_texture_source::capture(index,tex0^1u),
                  "changed descriptor witness borrowed an authored display surface");
            for(unsigned context:{0u,1u}) {
                scene_source::WorldDraw world;world.tex0=~0ull;world.image_source={13,0,0};
                at1_capture_source::texture(world,index,context);
                const auto &material=world.material;
                check(material && material->surface_source==selected.surface &&
                      material->surface_lease==at1_display_source::owner.current() &&
                      material->values.contexts[context].texture_value==(tex0&scene_source::material_texture_fields) &&
                      !world.tex0 && !world.image_source && !world.palette_source,
                      "world display alias lost its original policy or exact native bank");
            }
        }
    }
    change_counter_between_descriptors=false;
    const std::array selected{at1_display_source::texture_descriptor(2),at1_display_source::texture_descriptor(3)};
    state::Writer saved;at1_display_source::state(saved);
    at1_display_source::owner.reset();scene_source::world_epoch.fetch_add(1);
    source_memory_revision::replace_ram(g_ram);st32(display+32,0x13572468u);
    state::Reader reader(saved.out.data(),saved.out.size());at1_display_source::state(reader);
    check(at1_display_source::texture_descriptor(2)==selected[0] &&
          at1_display_source::texture_descriptor(3)==selected[1],
          "loaded mid-frame material recomputed its surface from a later counter");
    check(at1_texture_manager::image_ready(at1_texture_manager::indexed_descriptor(2)) &&
          at1_texture_manager::image_ready(at1_texture_manager::indexed_descriptor(3)),
          "restored display surface lost native texture readiness");
    const auto word=ld32(0x10d21c);st32(0x10d21c,word^1u);
    check(!at1_display_source::texture_descriptor(2),"changed surface source code reused a cached proof");
    st32(0x10d21c,word);
    check(at1_display_source::texture_descriptor(2)==selected[0],"repaired surface source remained invalid");
    const auto sizing=ld32(0x109f70);st32(0x109f70,sizing^1u);
    check(!at1_display_source::texture_descriptor(2),"changed source sizing reused a cached display policy");
    st32(0x109f70,sizing);
    check(at1_display_source::texture_descriptor(2)==selected[0],"restored sizing source remained invalid");
    auto foreign=at1_display_source::snapshot();foreign.texture_colors[0]={~0ull};
    bool refused=false;try {at1_display_source::restore(foreign);}catch(const std::invalid_argument&){refused=true;}
    check(refused,"loaded surface material accepted another resource lifetime");
    at1_display_source::owner.initialize(display,scene_source::world_epoch.load(),resources->spec,resources->scanout);
    check(!at1_display_source::texture_descriptor(2) && !at1_display_source::texture_descriptor(3),
          "new display lifetime retained earlier texture identities");
    refused=false;
    try {(void)at1_texture_manager::image_ready(at1_texture_manager::indexed_descriptor(2));}
    catch(const std::runtime_error&){refused=true;}
    check(refused,"unbound display slot would fall back to a RAM image upload");
}
void restore_case() {
    initialize();st32(display+84,13);st32(display+88,27);st32(display+92,51);
    auto c=registers();c.r[4].d[0]=display;oracle::main_run(c,0x10682c);
    const auto old=at1_display_source::owner.current();const auto old_color=turns.back().clear.rgba;
    state::Writer saved;at1_display_source::state(saved);
    at1_display_source::owner.reset();scene_source::world_epoch.fetch_add(1);
    source_memory_revision::replace_ram(g_ram);
    state::Reader reader(saved.out.data(),saved.out.size());at1_display_source::state(reader);
    const auto restored=at1_display_source::owner.current();
    check(restored->colors==old->colors && restored->depth==old->depth && restored->lifetime==old->lifetime &&
          restored->epoch==scene_source::world_epoch.load() && restored->epoch!=old->epoch,"restored source resource identities");
    st32(display+80,0);st32(display+84,255);st32(display+88,255);st32(display+92,255);
    c=registers();c.r[4].d[0]=display;differential(c,0x10682c,true);
    check(turns.size()==1 && !turns[0].initializing && turns[0].clear.rgba==old_color,"ordinary source frame after restored owner");
}
void guards() {
    initialize();
    auto invoke=[] {auto c=registers();c.r[16].d[0]=display;c.r[4].d[0]=env;c.r[5].d[0]=ld32(display+32);c.r[31].d[0]=0x1068bc;oracle::native_run(c,0x33ef60);};
    invoke();
    const auto reject=[&](auto mutate,auto repair) {
        mutate();const auto count=turns.size();bool refused=false;
        try {invoke();} catch (const std::runtime_error &) {refused=true;}
        check(refused && turns.size()==count,"changed display source was published");repair();
    };
    const auto word=ld32(0x1068b4);
    reject([&]{st32(0x1068b4,word^1u);},[&]{st32(0x1068b4,word);});
    invoke(); // An exact repair must release the cold proof failure.
    reject([&]{st16(display+52,641);},[&]{st16(display+52,640);});
    reject([&]{st16(display+62,50);},[&]{st16(display+62,58);});
    reject([&]{st32(display+100,0xffffffff);},[&]{st32(display+100,0);});
    auto c=registers();c.r[4].d[0]=env;c.r[16].d[0]=display;c.r[5].d[0]=0;c.r[31].d[0]=returned;
    bool refused=false;try {oracle::native_run(c,0x33ef60);} catch(const std::runtime_error&){refused=true;}
    check(refused,"unknown indirect source caller reached native publication");
}
void lifetime() {
    initialize();const auto old=at1_display_source::owner.current();
    const auto old_ids=old->colors;
    // Two source objects can use the same dimensions and still own distinct
    // resources. A retained submission must keep its old colors/depth alive.
    model independent;const auto other=independent.initialize(7,3,old->spec,old->scanout);
    check(other->colors!=old->colors && other->depth!=old->depth,"independent resource identities");
    at1_display_source::owner.initialize(display,scene_source::world_epoch.load(),old->spec,old->scanout);
    const auto newer=at1_display_source::owner.current();
    check(newer->colors!=old_ids && newer->lifetime!=old->lifetime && old->colors==old_ids,"reinitialized display retains old leases");
    at1_display_source::owner.reset();check(old->colors==old_ids,"source retirement destroyed retained resource identity");
}
}
int main(int argc,char **argv) { try {
    check(argc==3,"ELF and case required");
    ee_fixture::load_retail_payload(argv[1], ps2::g_ram);
    ps2::source_memory_revision::replace_ram(ps2::g_ram);
    at1::display_resources::consumer.store(receive);
    const std::string mode=argv[2];
    if(mode=="publisher")publisher();else if(mode=="frame")frame();else if(mode=="restore")restore_case();
    else if(mode=="guards")guards();else if(mode=="lifetime")lifetime();else if(mode=="descriptors")descriptors();else throw std::runtime_error("unknown case");
    std::printf("PASS %s\n",mode.c_str());return 0;
} catch (const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;} }
