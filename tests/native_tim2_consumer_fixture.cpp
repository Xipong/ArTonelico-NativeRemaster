// CPU-only original AOT loader/allocator/free. HW interrupt bits and cache/IO
// are controlled boundaries; unknown edges trap. No kernel/game/GPU is launched.
#include "at1_native_resources.hpp"
#include "at1_native_lzr.hpp"
#include "tim2_generated_boundary.hpp"
#include "at1_native_strings.hpp"
#include "at1_native_memory.hpp"
#include "at1_model_resource_hooks.hpp"
#include "ps2/state.hpp"
#include "units.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace ps2;
using namespace ps2::at1_native_resources;
void check(bool b,const char *what){if(!b)throw std::runtime_error(what);}
namespace ps2 {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
#define SLOW(T,N) T slow_ld##N(std::uint32_t){throw std::runtime_error("slow memory read");} void slow_st##N(std::uint32_t,T){throw std::runtime_error("slow memory write");}
SLOW(std::uint8_t,8) SLOW(std::uint16_t,16) SLOW(std::uint32_t,32) SLOW(std::uint64_t,64)
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("slow128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("slow128");}
std::uint32_t mfc0(Cpu &c,std::uint32_t reg,std::uint32_t){return c.cop0[reg];}
void set_interrupts(Cpu &c,bool b){if(b)c.cop0[12]|=0x10000;else c.cop0[12]&=~0x10000;}
void call(Cpu &,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected indirect call");}
void dispatch(Cpu &,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected indirect dispatch");}
void breakpoint(Cpu &,std::uint32_t){throw std::runtime_error("unexpected source breakpoint");}
bool preempt(Cpu &c){c.budget+=20000000;return false;}
}
static unsigned io_reads{},allocations{},frees{},captures{};
static bool forbid_io{},capture_caller{};
static std::vector<std::uint8_t> original_pack,expected_capture;
static std::string root_name="fpack/battle.fp";
static unsigned captured_pointer{},captured_size{},alloc_size{},consumer_entries{},consumer_completed{};
static constexpr unsigned descriptor=0xADEAE0+785*320;
static void witness(Cpu &c,unsigned pc){
    if(pc==0x100388){++allocations;check(c.r[4].w[0]==16,"allocator alignment");alloc_size=c.r[5].w[0];}
    if(pc==0x1003c0)++frees;
    if(pc==0x10CAD0){captured_pointer=c.r[2].w[0];captured_size=ld32(c.r[29].w[0]);++captures;}
    if(pc==0x10D520){
        ++consumer_entries;
        check(c.r[4].w[0]==captured_pointer && c.r[5].w[0]==descriptor && c.r[6].w[0]==3,"actual TIM2 arguments");
        check(captured_size==expected_capture.size() && !std::memcmp(g_ram+captured_pointer,expected_capture.data(),captured_size),"consumer payload identity");
    }
    if(pc==0x10D7D0)++consumer_completed;
}
#include "tim2_consumer_slices.hpp"
namespace gen {
void unit_0001(Cpu &c,std::uint32_t entry,std::uint32_t){
    // Controlled file/cache boundary ONLY. Original 102298/102684/102610/
    // 10257c/102a1c/1039c4/1037bc and allocation/free execute unchanged AOT.
    if(entry!=104u)throw std::runtime_error("unexecuted cache/IO entry");
    ++io_reads;check(!forbid_io,"handled path attempted original disc/cache IO");
    check(std::string(reinterpret_cast<char*>(g_ram+c.r[4].w[0]))==root_name,"unexpected FP IO");
    std::copy(original_pack.begin(),original_pack.end(),g_ram+0x1100000);
    st32(c.r[5].w[0],0);st32(c.r[6].w[0],original_pack.size());
    set32(c.r[2],0x1100000);c.budget-=7;c.pc=c.r[31].w[0];
}
}
static std::vector<std::uint8_t> read(const std::filesystem::path &p,std::size_t limit){
    std::ifstream f(p,std::ios::binary|std::ios::ate);check(bool(f),"file open");
    const auto n=f.tellg();check(n>=0&&std::uint64_t(n)<=limit,"file bound");
    std::vector<std::uint8_t>b(static_cast<std::size_t>(n));f.seekg(0);check(bool(f.read(reinterpret_cast<char*>(b.data()),b.size())),"file short");return b;
}
static void setup(const std::vector<std::uint8_t> &elf){
    std::memset(g_ram,0,kRamSize);std::copy(elf.begin()+0x1000,elf.begin()+0x1000+9938616,g_ram+0x100000);
    g_cpu={};g_cpu.cop0[12]=0x70010c01;g_cpu.r[28].sd[0]=0xa7ea70;
    for(unsigned i=0;i<128;++i){auto p=0x8fb800+i*8;st32(p+8,p);st32(p+12,p);}
    st32(0x8fb7f8,0x8fb7f0);st32(0x8fb804,0);st32(0x8fb808,0xe00008);
    st32(0xe0000c,0x100001);st64(0x8fbc08,0xfffffff0ull);
    st32(0x8fbc58,0);st32(0x8fbc5c,0);
    st32(0xacd660,0);st32(0xacd664,0);st32(0xacd668,0);
    io_reads=allocations=frees=captures=consumer_entries=consumer_completed=0;alloc_size=0;capture_caller=false;
}
static void resume(Cpu &c){for(unsigned n=0;c.pc!=0xface000;++n){check(n<20000,"AOT fixture loop");c.pc&=~kUnwind;sliced_dispatch(c,0);}}
static void check_restored(const Cpu &before,const Cpu &after){
    check(after.pc==0xface000 && after.r[29].w[0]==before.r[29].w[0] && after.r[31].d[0]==before.r[31].d[0],"return/stack/RA ABI");
    for(unsigned i=16;i<=23;++i)check(!std::memcmp(&before.r[i],&after.r[i],sizeof(Reg128)),"callee-save128 ABI");
    check(after.budget<before.budget,"allocator/native copy budget lost");
    check(ld32(0x8fbc58)==0 && ld32(0x8fbc5c)==0 && after.cop0[12]==before.cop0[12],"original lock/interrupt lifetime");
    check(session().pending_count()==0,"pending frame leaked");
}

int main(int argc,char **argv){try{
    check(argc==6 || argc==8,"MODE ELF BLOB FP EXPECTED [ROOT NAME]");const std::string mode=argv[1];
    const std::string name=argc==8?argv[7]:"res/TIM/battle/AT_BATTLE.tm2";
    if(argc==8)root_name=argv[6];
    auto elf=read(std::filesystem::u8path(argv[2]),16<<20);
    auto blobpath=std::filesystem::u8path(argv[3]);
    original_pack=read(std::filesystem::u8path(argv[4]),128<<20);
    expected_capture=read(std::filesystem::u8path(argv[5]),16<<20);
    setup(elf);std::string error;
    const bool handled=mode=="handled" || mode=="unwind" || mode=="loose" || mode=="loose-unwind";
    if(handled || mode=="loose-fallback" || mode=="loose-reference")check(session().configure(blobpath,kElfSha256,error),error.c_str());
    else if(mode=="old-binding" || mode=="corrupt") check(!session().configure(blobpath,kElfSha256,error),"invalid binding admitted");
    else check(!session().configure(blobpath.string()+".missing",kElfSha256,error),"missing admission");
    forbid_io=handled;
    // Empty watch interval: observe no writes but force the original LZR AOT
    // token path for the independent payload reference.
    g_watch_on=mode=="loose-reference";
    // Controlled descriptor storage/heap fixture. The actual wrapper sets flags=3;
    // actual TIM2 handlers create deferred image/CLUT descriptors, no fake success.
    std::memset(g_ram+descriptor,0,320);
    std::memcpy(g_ram+descriptor+40,name.c_str(),name.size()+1);
    st32(descriptor,0xffffffffu);st32(descriptor+4,0xffffffffu);
    auto &c=g_cpu;c.r[4].sd[0]=descriptor;c.r[29].sd[0]=0x1800000;
    c.r[31].sd[0]=0xface000;c.pc=0x10CAA8;c.budget=20000000;
    for(unsigned i=16;i<=23;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0xaabb000000000000ull+i;}
    const auto before=c;
    if(mode=="loose" || mode=="loose-unwind") {
        Cpu probe{};probe.r[4].w[0]=descriptor+40;probe.r[17].w[0]=descriptor;
        probe.r[5].w[0]=probe.r[29].w[0]=0x1800000;
        check(!session().prepare(probe),"loose resource accepted non-owning caller");
        probe.r[31].w[0]=0x10cad0;
        const auto original=ld32(0x10cac8);st32(0x10cac8,0);
        check(!session().prepare(probe),"loose resource accepted changed wrapper");
        st32(0x10cac8,original);
        std::memcpy(g_ram+descriptor+40+name.size(),".lzr",5);
        check(!session().prepare(probe),"loose resource accepted borrowed .lzr");
        std::memcpy(g_ram+descriptor+40,name.c_str(),name.size()+1);
    }
    if(mode=="unwind" || mode=="loose-unwind") {
        sliced_dispatch(c,kMaxDepth-1);
        check(c.pc==0x100388 && !allocations && session().pending_count()==1,"actual pending allocation unwind");
        bool rejected=false;
        try {session().configure(blobpath,kElfSha256,error);}catch(const std::runtime_error&){rejected=true;}
        check(rejected && session().pending_count()==1,"pending reconfigure not refused");
        if(mode=="loose-unwind") {
            state::Writer w;w.set_version(12);session().state(w);
            Session unavailable;
            bool refused=false;
            try {state::Reader r(w.out.data(),w.out.size());r.set_version(12);unavailable.state(r);}
            catch (const std::runtime_error &) {refused=true;}
            check(refused,"loose pending state accepted without exact installed roots");
            session().reset();
            state::Reader r(w.out.data(),w.out.size());r.set_version(12);session().state(r);
            check(session().pending_count()==1,"loose pending frame not restored");
        }
    }
    resume(c);check_restored(before,c);
    check(consumer_entries==1 && consumer_completed==1,"actual TIM2 consumer not completed");
    check(ld16(descriptor+82)==1 && ld32(descriptor+84)==captured_pointer,"TIM2 ownership/ready output");
    check(ld16(descriptor+8)==19 && ld16(descriptor+10)==0,"source PSMT8/PSMCT32 interpretation");
    check(ld16(descriptor+22)==256 && ld16(descriptor+24)==128,"TIM2 dimensions");
    check(ld32(descriptor+96)==captured_pointer+64,"TIM2 image pointer");
    check(ld32(descriptor+100)==captured_pointer+64+32768,"TIM2 CLUT pointer");
    for(unsigned packet:{descriptor+112,descriptor+208}) {
        check((ld64(packet)&0x7fff)==4 && ld64(packet+8)==14,"original GIF AD tag");
        check(ld64(packet+24)==0x50 && ld64(packet+40)==0x51 && ld64(packet+56)==0x52 && ld64(packet+72)==0x53,"original transfer register descriptors");
    }
    const auto rect=ld64(descriptor+112+48);
    check((rect&0xffffffffull)==256 && (rect>>32)==128,"original image TRXREG dimensions");
    check(!std::memcmp(g_ram+ld32(descriptor+96),expected_capture.data()+64,32768),"deferred image source range");
    check(!std::memcmp(g_ram+ld32(descriptor+100),expected_capture.data()+64+32768,1024),"deferred palette source range");
    check(allocations==1 && !frees && session().pending_count()==0,"allocation/pending ownership");
    check((handled && io_reads==0)||(!handled && io_reads>0),"fallback IO boundary");
    // Source owner destructor releases the same guest allocation.
    c.r[4].sd[0]=785;c.r[31].sd[0]=0xface000;c.pc=0x10D0B0;const auto before_free=c;resume(c);check_restored(before_free,c);
    check(frees==1 && ld32(descriptor+84)==0 && ld16(descriptor+82)==0,"source owner destructor/free");
    check(ld32(0x8fb808)==0xe00008 && ld32(0xe0000c)==0x100001,"heap restoration");
    std::cout<<"ACTUAL_TIM2_CONSUMER PASS mode="<<mode<<" name="<<name<<" fp_reads="<<io_reads
             <<" size="<<expected_capture.size()<<" alloc/free="<<allocations<<'/'<<frees<<" GPU=NOT_RUN scene=NOT_RUN\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
