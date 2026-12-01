// Actual retail TIM converter slices + immutable image/palette HD selection.
// Allocator/free and packet-constructor are explicit controlled boundaries.
// No real game caller, GPU execution, help-page coverage or authored DDS claim.
#include "native_hd_fixture.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include "units.hpp"
#include <iostream>
using namespace ps2;
using namespace hdtest;
namespace ps2 {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
#define SLOW(T,N) T slow_ld##N(std::uint32_t){throw std::runtime_error("slow read");} void slow_st##N(std::uint32_t,T){throw std::runtime_error("slow write");}
SLOW(std::uint8_t,8) SLOW(std::uint16_t,16) SLOW(std::uint32_t,32) SLOW(std::uint64_t,64)
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("slow128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("slow128");}
bool preempt(Cpu&){throw std::runtime_error("unexpected preempt");}
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("unexpected breakpoint");}
}
struct PacketArgs {unsigned bp,bw,psm,x,y,w,h;};
static std::vector<PacketArgs> packets;
static unsigned heap=0x1400000,allocations=0,frees=0;
#include "help_tim_slices.hpp"
namespace gen {
void unit_0000(Cpu &c,std::uint32_t entry,std::uint32_t) {
    if(entry==69) { // _memalign, controlled guest allocator, NOT allocator proof
        hdtest::check(c.r[4].w[0]==16 && c.r[5].w[0] && heap+c.r[5].w[0]<0x1700000,"bounded allocation");
        set32(c.r[2],heap);heap=(heap+c.r[5].w[0]+15)&~15u;++allocations;
    } else if(entry==73) { ++frees; }
    else throw std::runtime_error("unknown original allocator edge "+std::to_string(entry));
    c.pc=c.r[31].w[0];
}
void unit_00B5(Cpu &c,std::uint32_t entry,std::uint32_t) {
    hdtest::check(entry==154 && c.r[4].w[0]+c.r[6].w[0]<kRamSize && c.r[5].w[0]+c.r[6].w[0]<kRamSize,"bounded memcpy edge");
    std::memmove(g_ram+c.r[4].w[0],g_ram+c.r[5].w[0],c.r[6].w[0]);c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,std::uint32_t entry,std::uint32_t) {
    hdtest::check(entry==149,"unknown original packet edge");
    packets.push_back({c.r[5].w[0],c.r[6].w[0],c.r[7].w[0],c.r[8].w[0],c.r[9].w[0],c.r[10].w[0],c.r[11].w[0]});
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected uploader/allocation edge");}
void unit_0090(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected DMA edge");}
}
namespace ps2 { void call(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected palette callback");} }
static hdtest::Bytes input(const char *name) {
    std::ifstream f(name,std::ios::binary);hdtest::check(bool(f),"input open");
    return hdtest::Bytes((std::istreambuf_iterator<char>(f)),{});
}
static void invoke(unsigned pc,std::initializer_list<unsigned> args) {
    Cpu c{};c.pc=pc;c.budget=20000000;c.r[29].w[0]=0x1800000;c.r[31].w[0]=0xface000;
    unsigned reg=4;for(auto a:args)c.r[reg++].w[0]=a;
    gen::unit_0002(c,gen::entries_0002[(pc-0x108000)>>2],0);
    hdtest::check(c.pc==0xface000 && c.r[29].w[0]==0x1800000,"original leaf return ABI");
    g_cpu=c;
}
static hdtest::Bytes bytes_at(unsigned at,unsigned n){return hdtest::Bytes(g_ram+at,g_ram+at+n);}
static std::uint32_t rgb555(unsigned v,unsigned ta0=128,unsigned ta1=128,bool aem=true) {
    const auto a=(v&0x8000)?ta1:(aem && !(v&0x7fff))?0:ta0;
    return ((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
}
int main(int argc,char **argv) {
    using hdtest::check;
    try {
        check(argc==4,"ELF, real help TIM and owned output directory required");
        const auto elf=input(argv[1]),tim=input(argv[2]);
        auto le16=[&](unsigned p){return unsigned(elf[p])|(unsigned(elf[p+1])<<8);};
        auto le32=[&](unsigned p){return unsigned(elf[p])|(unsigned(elf[p+1])<<8)|(unsigned(elf[p+2])<<16)|(unsigned(elf[p+3])<<24);};
        for(unsigned i=0;i<le16(44);++i){auto p=le32(28)+i*le16(42);if(le32(p)==1){auto n=le32(p+16),va=le32(p+8),o=le32(p+4);check(va+n<kRamSize && o+n<=elf.size(),"ELF segment bounds");std::memcpy(g_ram+va,elf.data()+o,n);}}
        // Correct registry record, not flags/name/NEXT-id shifted by four bytes.
        check(ld32(0x40f74c)==0x7e && ld32(0x40f750)==0x636301 && std::string(reinterpret_cast<char*>(g_ram+ld32(0x40f754)))=="res/HELP/HELP_TIM_encount_01.tim","source descriptor identity");
        constexpr unsigned src=0x1100000,desc=0x1200000;
        std::copy(tim.begin(),tim.end(),g_ram+src);st32(desc,~0u);st32(desc+4,~0u);
        check(ld32(0x58eba8)==0,"fixture needs ELF-default null palette callback");
        invoke(0x10a3a8,{src,desc,3});
        check(ld16(desc+8)==PSMT8 && ld16(desc+10)==PSMCT16 && ld16(desc+14)==4 && ld16(desc+18)==8 && ld16(desc+20)==8,"original TIM producer PSM/TBW/TW/TH");
        check(packets.size()==2 && packets[0].psm==PSMCT16 && packets[0].w==16 && packets[0].h==16 && packets[1].psm==PSMT8 && packets[1].w==256 && packets[1].h==256,"original constructor arguments");
        const auto indices=bytes_at(ld32(desc+96),65536),palette=bytes_at(ld32(desc+100),512);
        const unsigned image=src+8+ld32(src+8)+12;
        check(indices==bytes_at(image,65536),"original TIM image conversion changed indices");
        invoke(0x10aabc,{image,256,256,ld32(desc+100)}); // Original leaf consumes native compound CLUT, not raw TIM order.
        const auto direct=bytes_at(g_cpu.r[2].w[0],256*256*4);
        for(unsigned i=0;i<65536;++i){auto v=ld16(src+20+indices[i]*2);auto want=rgb555(v,0,128,false);check(hdtest::Bytes(direct.begin()+i*4,direct.begin()+i*4+4)==hdtest::Bytes{std::uint8_t(want),std::uint8_t(want>>8),std::uint8_t(want>>16),std::uint8_t(want>>24)},"original PEXT5/direct conversion differs");}
        std::filesystem::path root(argv[3]);std::filesystem::create_directories(root);hdtest::save(root/"1-2-00000893.dds",hdtest::dds(16,16));
        at1::hd::Consumer consumer;owned::Registry registry;consumer.configure("",root.string());
        at1::hd::Request r;r.tex0=2048ull|(4ull<<14)|(19ull<<20)|(8ull<<26)|(8ull<<30)|(4096ull<<37)|(2ull<<51);r.texa=0x8000008080ull;
        auto indexed=hdtest::image(registry,r,indices);
        const auto palette_source=registry.upload({1,1,0},{16,16,PSMCT16},palette);
        indexed.palette_format=PSMCT16;
        indexed.palette=registry.load_palette({},*palette_source,{0,256,0,0,owned::PaletteOrder::csm1_8});
        check(bool(indexed.palette),"original converter produced an invalid native palette");
        for (unsigned i=0;i<256;++i)
            check(rgb555(indexed.palette->entries[i])==rgb555(ld16(src+20+i*2)),"native palette reorder differs from original TIM RGB555");
        std::string key;consumer.lookup_native(r,indexed,&key);
        check(key=="7a3c5b93298b9b3d-24391f87fedbe778-00002213","retail indexed help key changed");
        std::cout<<"HELP_INDEXED_KEY "<<key<<" producer=0010A3A8 flags=3 PSM=19 CPSM=2 TBW=4 TW=8 TH=8 callback=ELF-null clamp=fixture0 texa=fixture8000008080\n";
        const auto original_indexed=consumer.snapshot_native(r,indexed);
        check(original_indexed && original_indexed->pixels.size()==65536,"retail indexed snapshot missing");
        for (unsigned i=0;i<65536;++i)
            check(original_indexed->pixels[i]==rgb555(ld16(src+20+indices[i]*2)),"retail indexed colors differ from TIM palette");
        hdtest::save(root/(key+".dds"),hdtest::dds(1024,1024));consumer.configure("",root.string());
        const auto localized=consumer.lookup_native(r,indexed);
        check(localized && localized->source.layer==at1::hd::OverrideLayer::localization,"retail help source missed exact-key locale with HD off");
        auto no_aem=indexed;no_aem.aem=false;std::string alternate;
        consumer.lookup_native(r,no_aem,&alternate);check(!alternate.empty() && alternate!=key,"AEM zero entry lost from palette key");
        auto no_palette=indexed;no_palette.palette.reset();
        consumer.lookup_native(r,no_palette,&alternate);check(alternate.empty(),"missing source palette borrowed unrelated colors");
        at1::hd::Request d;d.tex0=2048ull|(4ull<<14)|(8ull<<26)|(8ull<<30);
        const auto rgba=hdtest::image(registry,d,direct,2);
        consumer.configure("");
        const auto decoded=consumer.snapshot_native(d,rgba);
        check(decoded && decoded->pixels.size()==65536,"original direct conversion snapshot missing");
        for (unsigned i=0;i<65536;++i) {
            const auto offset=i*4;
            const auto want=std::uint32_t(direct[offset])|(std::uint32_t(direct[offset+1])<<8)|
                (std::uint32_t(direct[offset+2])<<16)|(std::uint32_t(direct[offset+3])<<24);
            check(decoded->pixels[i]==want,"immutable CT32 publication changed original converter bytes");
        }
        consumer.configure("",root.string());consumer.lookup_native(d,rgba,&key);
        check(!key.empty(),"retail direct conversion produced no DDS key");
        std::cout<<"HELP_DIRECT_LEAF_KEY "<<key<<" producer=0010AABC/0010AB24 PEXT5 alpha=STP-bit128,not-TEXA help_draw_route=NOT_OBSERVED\n";
        hdtest::save(root/(key+".dds"),hdtest::dds(1024,1024));consumer.configure("",root.string());
        const auto direct_replacement=consumer.lookup_native(d,rgba);
        check(bool(direct_replacement),"retail CT32 DDS selection missing");
        auto moved=d;moved.tex0=(moved.tex0&~16383ull)|6144ull;moved.texa=~0ull;
        check(consumer.lookup_native(moved,rgba)==direct_replacement,"CT32 retained owner depended on discarded placement/alpha");
        registry.clear();consumer.reset();
        check(consumer.lookup_native(r,indexed)==localized && consumer.lookup_native(d,rgba)==direct_replacement,
              "retail source owners expired with source registry/reset");
        consumer.configure("");
        check(!consumer.enabled() && decoded->pixels.size()==65536,"disable altered retained original snapshot");
        std::cout<<"HELP_TEXTURE_NATIVE PASS checks="<<hdtest::checks<<" allocations="<<allocations<<" frees="<<frees<<" real_gpu=NOT_RUN caller_UV=NOT_OBSERVED\n";
        return 0;
    } catch(const std::exception &e){std::cerr<<"HELP_TEXTURE_NATIVE FAIL "<<e.what()<<'\n';return 1;}
}
