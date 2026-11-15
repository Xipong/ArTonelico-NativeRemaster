// Actual retail TIM converter slices + production upload/shadow/CLUT/HD planner.
// Allocator/free and packet-constructor are explicit controlled boundaries.
// No real game caller, GPU execution, help-page coverage or authored DDS claim.
#include "help_hd_helpers.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include "units.hpp"
#include <iostream>
using namespace ps2;
using namespace ps2::gs;
using fake::feed;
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
        fake::check(c.r[4].w[0]==16 && c.r[5].w[0] && heap+c.r[5].w[0]<0x1700000,"bounded allocation");
        set32(c.r[2],heap);heap=(heap+c.r[5].w[0]+15)&~15u;++allocations;
    } else if(entry==73) { ++frees; }
    else throw std::runtime_error("unknown original allocator edge "+std::to_string(entry));
    c.pc=c.r[31].w[0];
}
void unit_00B5(Cpu &c,std::uint32_t entry,std::uint32_t) {
    fake::check(entry==154 && c.r[4].w[0]+c.r[6].w[0]<kRamSize && c.r[5].w[0]+c.r[6].w[0]<kRamSize,"bounded memcpy edge");
    std::memmove(g_ram+c.r[4].w[0],g_ram+c.r[5].w[0],c.r[6].w[0]);c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,std::uint32_t entry,std::uint32_t) {
    fake::check(entry==149,"unknown original packet edge");
    packets.push_back({c.r[5].w[0],c.r[6].w[0],c.r[7].w[0],c.r[8].w[0],c.r[9].w[0],c.r[10].w[0],c.r[11].w[0]});
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected uploader/allocation edge");}
void unit_0090(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected DMA edge");}
}
namespace ps2 { void call(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected palette callback");} }
static hdtest::Bytes input(const char *name) {
    std::ifstream f(name,std::ios::binary);fake::check(bool(f),"input open");
    return hdtest::Bytes((std::istreambuf_iterator<char>(f)),{});
}
static void invoke(unsigned pc,std::initializer_list<unsigned> args) {
    Cpu c{};c.pc=pc;c.budget=20000000;c.r[29].w[0]=0x1800000;c.r[31].w[0]=0xface000;
    unsigned reg=4;for(auto a:args)c.r[reg++].w[0]=a;
    gen::unit_0002(c,gen::entries_0002[(pc-0x108000)>>2],0);
    fake::check(c.pc==0xface000 && c.r[29].w[0]==0x1800000,"original leaf return ABI");
    g_cpu=c;
}
static hdtest::Bytes bytes_at(unsigned at,unsigned n){return hdtest::Bytes(g_ram+at,g_ram+at+n);}
static std::uint32_t rgb555(unsigned v,unsigned ta0=128,unsigned ta1=128,bool aem=true) {
    const auto a=(v&0x8000)?ta1:(aem && !(v&0x7fff))?0:ta0;
    return ((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
}
static std::string color_oracle(const at1::hd::Request &r) {
    using namespace ps2::gs::gpu;
    const auto region=replacement::source_region(r.tex0,r.clamp);
    unsigned w=region.width?region.width:1u<<((r.tex0>>26)&15),h=region.height?region.height:1u<<((r.tex0>>30)&15);
    unsigned bp=r.tex0&16383,bw=(r.tex0>>14)&63;
    hdtest::Bytes stream;
    if(w<8 || h<8 || region.width || region.y) {
        // Independent rtx32 rectangle + pinned HashTextureLevel pointer arithmetic.
        const unsigned left=region.x&~7u,top=region.y&~7u;
        const unsigned right=(region.x+w+7)&~7u,bottom=(region.y+h+7)&~7u;
        const unsigned pitch=(right*4+31)&~31u;
        hdtest::Bytes temp(pitch*(bottom-top));
        for(unsigned y=top;y<bottom;++y)for(unsigned x=left;x<right;++x)
            hdtest::put32(temp,(y-top)*pitch+(x-left)*4,read_pixel(PSMCT32,bp,bw,x,y));
        for(unsigned y=0;y<h;++y){auto at=(y+region.y-top)*pitch+region.x-left;stream.insert(stream.end(),temp.begin()+at,temp.begin()+at+w*4);}
    } else {
        for(unsigned y=0;y<h;y+=8)for(unsigned x=0;x<w;x+=8){auto a=hd_locate(PSMCT32,bp,bw,x,y).word&~63u;auto p=memory()+a*4;stream.insert(stream.end(),p,p+256);}
    }
    return artonelico::hd::ReplacementKey::from_compatible_hashes(XXH3_64bits(stream.data(),stream.size()),0,r.tex0,r.texa,region.width,region.height).lookup_name();
}
static void planner(const at1::hd::Request &r,unsigned w,unsigned h) {
    using namespace ps2::gs::gpu;using fake::check;
    reset_batch();State st{};st.ctx[0].tex0=r.tex0;st.texa=r.texa;st.ctx[0].clamp=r.clamp;
    std::uint32_t setup[kSetupWords];make_setup(st,0x110,setup);
    g_batch.setups.assign(setup,setup+kSetupWords);g_batch.hd={r};
    g_batch.fbp=0;g_batch.fbw=1;g_batch.fpsm=0;g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
    std::uint32_t prim[kPrimWords]={};g_batch.prims.append(prim,kPrimWords);
    auto at=plan_hd(1);check(at!=~0u,"actual planner did not select DDS");
    check(g_arena.data()[at+1]==w && g_arena.data()[at+2]==h && g_hd.stats().draw>0,"planner metadata/draw missing");
    auto payload=g_arena.data()[at];auto first=g_arena.data()[payload];
    g_batch.fbp=r.tex0&16383u;check(plan_hd(1)==~0u,"same-batch source/framebuffer feedback admitted");
    g_hd.reset();check(g_arena.data()[payload]==first,"in-flight payload changed after reset");reset_batch();
}
int main(int argc,char **argv) {
    using namespace ps2::gs::gpu;using fake::check;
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
        fake::init();g_hd.configure("",root.string());
        at1::hd::Request r;r.tex0=2048ull|(4ull<<14)|(19ull<<20)|(8ull<<26)|(8ull<<30)|(4096ull<<37)|(2ull<<51);r.texa=0x8000008080ull;
        auto upload_indexed=[&]{feed(fake::state(PSMT8,2048,4,0,0,256,256),indices,true);feed(fake::state(PSMCT16,4096,1,0,0,16,16),palette,true);load_clut(r.tex0,0);r.slot=g_clut_slot;fake::finish();};
        upload_indexed();std::string key;g_hd.lookup(r,&key);check(!key.empty(),"real help indexed native key empty");
        hdtest::Source independent;independent.request=r;independent.cpsm=2;
        check(key==hdtest::expected(independent),"real help native indexed key differs from executed native memory/CLUT");
        // Independently compare expanded native historical CLUT to original TIM RGB555.
        for(unsigned i=0;i<256;++i){auto v=fake::word(g_clut,r.slot*512+i);check(rgb555(v)==rgb555(ld16(src+20+i*2)),"original CLUT reorder/active-slot expansion mismatch");}
        std::cout<<"HELP_INDEXED_KEY "<<key<<" producer=0010A3A8 flags=3 PSM=19 CPSM=2 TBW=4 TW=8 TH=8 callback=ELF-null clamp=fixture0 texa=fixture8000008080\n";
        hdtest::save(root/(key+".dds"),hdtest::dds(1024,1024));g_hd.configure("",root.string());upload_indexed();
        check(bool(g_hd.lookup(r)),"real help source did not load exact-key locale with HD off");planner(r,1024,1024);
        // Both AEM/TEXA alternatives matter to this original all-STP-zero palette.
        upload_indexed();auto no_aem=r;no_aem.texa&=~0x8000ull;std::string k2;g_hd.lookup(no_aem,&k2);check(!k2.empty() && k2!=key,"AEM zero entry lost from palette key");
        auto no_clut=r;no_clut.slot=2047;g_hd.lookup(no_clut,&k2);check(k2.empty(),"unknown historical CLUT was admitted");
        at1::hd::Request d;d.tex0=2048ull|(4ull<<14)|(8ull<<26)|(8ull<<30);
        auto upload_direct=[&]{feed(fake::state(PSMCT32,2048,4,0,0,256,256),direct,true);fake::finish();};
        g_hd.configure("",root.string());upload_direct();g_hd.lookup(d,&key);
        check(!key.empty() && key==color_oracle(d),"CT32 truecolor lookup missing or wrong byte stream");
        std::cout<<"HELP_DIRECT_LEAF_KEY "<<key<<" producer=0010AABC/0010AB24 PEXT5 alpha=STP-bit128,not-TEXA help_draw_route=NOT_OBSERVED\n";
        hdtest::save(root/(key+".dds"),hdtest::dds(1024,1024));g_hd.configure("",root.string());upload_direct();check(bool(g_hd.lookup(d)),"actual CT32 DDS lookup missing");planner(d,1024,1024);
        upload_direct();State copy{};copy.bitbltbuf=2048ull|(4ull<<16)|(6144ull<<32)|(4ull<<48);copy.trxreg=256ull|(256ull<<32);
        local_copy(copy);fake::finish();auto moved=d;moved.tex0=(d.tex0&~16383ull)|6144ull;
        g_hd.lookup(moved,&k2);check(k2==key,"coherent CT32 copy changed content key");
        g_hd.invalidate(2048ull*256,2048ull*256+8192);local_copy(copy);fake::finish();g_hd.lookup(moved,&k2);check(k2.empty(),"unknown CT32 copy regained coherence");
        for(unsigned variant=0;variant<7;++variant){
            const unsigned exp=variant==1?2:5;
            const std::uint64_t clamp=variant==2?2ull|(3ull<<4)|(11ull<<14):variant==3?2ull|(8ull<<4)|(15ull<<14):variant==4?(2ull<<2)|(5ull<<24)|(11ull<<34):variant==5?(2ull<<2)|(15ull<<34):variant==6?3ull|(7ull<<4)|(16ull<<14):0ull;
            auto s=hdtest::source(PSMCT32,exp,exp,clamp,0,0,0,2048,2);g_hd.configure("",root.string());feed(s.upload,s.bytes,true);fake::finish();
            g_hd.lookup(s.request,&key);check(!key.empty() && key==color_oracle(s.request),"CT32 raw/small/current-region key mismatch");
            auto ignored=s.request;ignored.slot=2047;ignored.texa^=0xffffffffffffffffull;ignored.tex0|=(15ull<<51);g_hd.lookup(ignored,&k2);check(k2==key,"CT32 incorrectly consumed CLUT/CPSM/TEXA");
            auto mip=s.request;mip.mipmapped=true;g_hd.lookup(mip,&k2);check(k2.empty(),"CT32 mip chain used base hash");
            g_hd.invalidate(2048ull*256,2048ull*256+8192);g_hd.lookup(s.request,&k2);check(k2.empty(),"CT32 GPU-written texture admitted");
        }
        g_hd.configure("",root.string());feed(fake::state(PSMCT24,2048,4,0,0,256,256),fake::bytes(256*256*3,1),true);fake::finish();g_hd.lookup(d,&key);check(key.empty(),"CT24 partial words certified CT32");
        for(unsigned psm:{1u,2u,10u,48u}){auto unsupported=d;unsupported.tex0|=std::uint64_t(psm)<<20;g_hd.lookup(unsupported,&key);check(key.empty(),"unsupported truecolor/depth aliased to CT32");}
        g_hd.configure("");check(!g_hd.enabled(),"noHD/no-locale disabled path changed");
        std::cout<<"HELP_TEXTURE_NATIVE PASS checks="<<fake::checks<<" allocations="<<allocations<<" frees="<<frees<<" real_gpu=NOT_RUN caller_UV=NOT_OBSERVED\n";
        return 0;
    } catch(const std::exception &e){std::cerr<<"HELP_TEXTURE_NATIVE FAIL "<<e.what()<<'\n';return 1;}
}
