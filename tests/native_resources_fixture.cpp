// CPU-only original AOT loader/allocator/free. HW interrupt bits and cache/IO
// are controlled boundaries; unknown edges trap. No kernel/game/GPU is launched.
#include "at1_native_resources.hpp"
#include "at1_native_lzr.hpp"
#include "at1_native_strings.hpp"
#include "archive_metadata_fixture.hpp"
#include "ps2/generated.hpp"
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
#define SLOW(T,N) T slow_ld##N(std::uint32_t){throw std::runtime_error("slow memory read");} void slow_st##N(std::uint32_t,T){throw std::runtime_error("slow memory write");}
SLOW(std::uint8_t,8) SLOW(std::uint16_t,16) SLOW(std::uint32_t,32) SLOW(std::uint64_t,64)
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("slow128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("slow128");}
std::uint32_t mfc0(Cpu &c,std::uint32_t reg,std::uint32_t){return c.cop0[reg];}
void set_interrupts(Cpu &c,bool b){if(b)c.cop0[12]|=0x10000;else c.cop0[12]&=~0x10000;}
bool preempt(Cpu &c){c.budget+=20000000;return false;}
}
static unsigned io_reads{},allocations{},frees{},captures{};
static bool forbid_io{},capture_caller{};
static std::vector<std::uint8_t> font_pack,expected_capture;
static unsigned captured_pointer{},captured_size{},alloc_size{};
static void witness(Cpu &c,unsigned pc){
    if(pc==0x100388){++allocations;check(c.r[4].w[0]==16,"allocator alignment");alloc_size=c.r[5].w[0];}
    if(pc==0x1003c0)++frees;
    if(pc==0x103784 && capture_caller){
        captured_pointer=c.r[2].w[0];captured_size=ld32(c.r[29].w[0]);++captures;
        check(captured_size==expected_capture.size(),"actual caller out-size");
        check(!std::memcmp(g_ram+captured_pointer,expected_capture.data(),captured_size),"actual caller bytes");
    }
}
#include "native_resources_slices.hpp"
namespace gen {
void unit_0001(Cpu &c,std::uint32_t entry,std::uint32_t){
    // Only the cache allocation is supplied by the fixture. The generated
    // resource entry, LZR, allocation and free execute in the CPU slice.
    if(entry!=104u)throw std::runtime_error("unexecuted cache/IO entry");
    ++io_reads;check(!forbid_io,"handled path attempted original disc/cache IO");
    check(std::string(reinterpret_cast<char*>(g_ram+c.r[4].w[0]))=="fpack/font.fp","unexpected FP IO");
    std::copy(font_pack.begin(),font_pack.end(),g_ram+0x1100000);
    st32(c.r[5].w[0],0);st32(c.r[6].w[0],font_pack.size());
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
    io_reads=allocations=frees=captures=0;alloc_size=0;capture_caller=false;
}
static void begin(Cpu &c,unsigned pc,const std::string &name,unsigned out=0x180100){
    std::memcpy(g_ram+0x180000,name.c_str(),name.size()+1);st32(out,0xcafebabe);
    c.r[4].sd[0]=0x180000;c.r[5].sd[0]=out;c.r[29].sd[0]=0x1800000;c.r[31].sd[0]=0xface000;
    for(unsigned i=16;i<=23;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0xaabb000000000000ull+i;}
    c.pc=pc;c.budget=20000000;
}
static void resume(Cpu &c){for(unsigned n=0;c.pc!=0xface000;++n){check(n<20000,"AOT fixture loop");c.pc&=~kUnwind;sliced_dispatch(c,0);}}
static void invoke(Cpu &c,unsigned pc,const std::string &name){begin(c,pc,name);resume(c);}
static void check_restored(const Cpu &before,const Cpu &after){
    check(after.pc==0xface000 && after.r[29].w[0]==before.r[29].w[0] && after.r[31].d[0]==before.r[31].d[0],"return/stack/RA ABI");
    for(unsigned i=16;i<=23;++i)check(!std::memcmp(&before.r[i],&after.r[i],sizeof(Reg128)),"callee-save128 ABI");
    check(after.budget<before.budget,"allocator/native copy budget lost");
    check(ld32(0x8fbc58)==0 && ld32(0x8fbc5c)==0 && after.cop0[12]==before.cop0[12],"original lock/interrupt lifetime");
    check(session().pending_count()==0,"pending frame leaked");
}
static void release(Cpu &c,unsigned pointer){
    c.r[4].sd[0]=pointer;c.pc=0x1003c0;c.r[31].sd[0]=0xface000;resume(c);
    if(frees==allocations)check(ld32(0x8fb808)==0xe00008 && ld32(0xe0000c)==0x100001,"original free did not restore top chunk");
}
int main(int argc,char **argv){try{
    check(argc==5,"MODE ELF BLOB FP");const std::string mode=argv[1];
    auto elf=read(std::filesystem::u8path(argv[2]),16<<20);auto blobpath=std::filesystem::u8path(argv[3]);
    auto bytes=read(blobpath,1<<20);font_pack=read(std::filesystem::u8path(argv[4]),65536);std::string error;
    Package package;check(package.load(bytes,error),error.c_str());check(package.payload(9).empty(),"ordinal bound");
    if(mode=="reader"){
        for(std::size_t size:{0u,7u,127u,2143u,159007u}){Package p;check(!p.load(std::vector<std::uint8_t>(bytes.begin(),bytes.begin()+size),error)&&!p.ready(),"truncated blob accepted");}
        for(std::size_t pos:{0u,8u,48u,80u,128u,256u,272u,2144u,159007u}){auto corrupt=bytes;corrupt[pos]^=1;Package p;check(!p.load(corrupt,error)&&!p.ready(),"corrupt metadata/payload accepted");}
        auto extra=bytes;extra.push_back(0);Package p;check(!p.load(extra,error),"trailing byte accepted");
        check(!session().configure(blobpath,"wrong",error)&&!session().ready(),"wrong boot binding accepted");
        check(!session().configure(blobpath.string()+".missing",kElfSha256,error),"missing blob accepted");
        std::cout<<"bounded indexed reader/corrupt/truncation/wrong-binding/missing guards PASS\n";return 0;
    }
    if(mode=="catalog") {
        setup(elf);
        const auto &asset = package.assets()[0];
        std::array<std::uint8_t, 21> stream{'L', 'Z', 'R', 0, 8,0,0,0, 4,0,0,0, 4,0,0,0, 0, 0,2,123,255};
        font_pack.assign(43008, 0);
        const auto offset = asset.sector * 2048;
        std::copy(stream.begin(), stream.end(), font_pack.begin() + offset);
        for (const bool unwind : {false, true}) {
            begin(g_cpu, 0x102298, asset.logical_name);
            if (unwind) {
                gen::unit_0000(g_cpu, 299u, kMaxDepth);
                check(g_cpu.pc == 0x10257c && g_cpu.r[31].w[0] == 0x102388, "logical read lost its cache continuation");
            }
            resume(g_cpu);
            const auto decoded = g_cpu.r[2].w[0];
            check(decoded && ld32(0x180100) == 4 && !std::memcmp(g_ram+decoded,stream.data()+17,4),
                  "logical FP member decode bytes or length");
            release(g_cpu, decoded);
        }
        invoke(g_cpu, 0x102298, asset.source_name);
        check(g_cpu.r[2].w[0] == 0x1100000 + offset && ld32(0x180100) == font_pack.size(),
              "raw FP did not borrow the original cache range");
        invoke(g_cpu, 0x102298, "res/missing");
        check(!g_cpu.r[2].w[0] && !ld32(0x180100), "missing logical resource changed result");
        check(allocations == 2 && frees == 2 && io_reads == 3, "logical resource ownership imbalance");
        std::cout << "indexed logical resource ownership PASS\n";
        return 0;
    }
    const bool disabled=mode=="fallback" || mode=="wrong-binding" || mode=="missing" || mode=="corrupt";
    if(!disabled)check(session().configure(blobpath,kElfSha256,error),error.c_str());
    if(mode=="wrong-binding")check(!session().configure(blobpath,"wrong",error),"wrong binding fallback");
    if(mode=="missing")check(!session().configure(blobpath.string()+".missing",kElfSha256,error),"missing fallback");
    if(mode=="corrupt")check(!session().configure(blobpath.string()+".corrupt",kElfSha256,error),"corrupt fallback");
    if(disabled)check(!session().ready(),"disabled fallback remained ready");
    if(mode=="guards"){
        setup(elf);for(unsigned test=0;test<9;++test){
            begin(g_cpu,0x102298,package.assets()[0].logical_name);
            switch(test){case 0:g_cpu.r[4].w[0]=kRamSize-2;break;case 1:g_cpu.r[5].w[0]=kRamSize-2;break;
            case 2:g_cpu.r[29].w[0]=128;break;case 3:g_cpu.r[5].w[0]=0;break;case 4:g_cpu.r[5].w[0]=0x17fff00;break;
            case 5:st32(0x100388,0);break;case 6:st32(0x102298,0);break;case 7:g_cpu.r[4].w[0]=0x180100;break;
            case 8:g_cpu.r[29].w[0]+=1;break;}
            const auto before=g_cpu;check(!session().prepare(g_cpu),"unsafe preflight accepted");
            check(!std::memcmp(&before,&g_cpu,sizeof(Cpu))&&!session().pending_count(),"preflight changed ABI");setup(elf);
        }
        begin(g_cpu,0x102298,"res/TIM/font/AT_FONT.tm2.lzr");const auto before=g_cpu;
        check(!session().prepare(g_cpu)&&!std::memcmp(&before,&g_cpu,sizeof(Cpu)),"raw LZR interception");
        std::cout<<"pre-allocation span/opcode/name/raw-lzr guards state-preserving PASS\n";return 0;
    }
    if(mode=="state"){
        setup(elf);forbid_io=true;begin(g_cpu,0x102298,package.assets()[0].logical_name);const auto before=g_cpu;
        gen::unit_0000(g_cpu,299u,kMaxDepth);
        Cpu second=g_cpu;second.r[29].w[0]=0x17e0000;second.r[4].w[0]=0x180000;second.r[5].w[0]=0x180200;
        second.r[31].w[0]=0xface000;second.pc=0x102298;second.budget=20000000;
        gen::unit_0000(second,299u,kMaxDepth);
        check(session().pending_count()==2 && !allocations,"two suspended allocator threads");
        state::Writer saved;session().state(saved);
        // The machine's following EE + kernel thread + heap bytes use the SAME
        // stream. Restore the resource prefix first, just as machine_state does.
        saved.pod(g_cpu);saved.pod(second);saved.bytes(g_ram,kRamSize);
        const auto restore=[&]{state::Reader r(saved.out.data(),saved.out.size());session().state(r);r.pod(g_cpu);r.pod(second);r.bytes(g_ram,kRamSize);};
        for(unsigned pass=0;pass<2;++pass){
            session().reset();setup(elf);check(!session().pending_count(),"reset did not abandon pending frames");
            restore();check(session().pending_count()==2,"quick-load lost pending threads");
            resume(second);check(session().pending_count()==1,"loaded second frame owner");const auto ptr=second.r[2].w[0];
            resume(g_cpu);check_restored(before,g_cpu);check(allocations==2&&!io_reads,"restored allocation repeated/fell through");
            check(!std::memcmp(g_ram+g_cpu.r[2].w[0],package.payload(0).data(),package.payload(0).size()),"loaded payload");
            release(g_cpu,g_cpu.r[2].w[0]);release(g_cpu,ptr);
        }
        // Missing package is rejected before caller consumes following CPU/RAM.
        Session missing;bool refused=false;try{state::Reader r(saved.out.data(),saved.out.size());missing.state(r);}catch(...){refused=true;}
        check(refused&&!missing.ready()&&!missing.pending_count(),"missing package state accepted");
        for(unsigned kind=0;kind<4;++kind){auto bad=saved.out;
            if(kind==0)bad.resize(10);if(kind==1)bad[12]^=1;
            if(kind==2)bad[76]=1; // frame misalignment in first slot
            if(kind==3)std::copy(bad.begin()+76+63*24,bad.begin()+76+64*24,bad.begin()+76+62*24); // duplicate owner
            refused=false;try{state::Reader r(bad.data(),bad.size());session().state(r);}catch(...){refused=true;}
            check(refused&&!session().pending_count(),"malformed state committed partial host state");
        }
        Session inactive;
        state::Writer disabled;
        inactive.state(disabled);
        state::Reader off(disabled.out.data(),disabled.out.size());session().state(off);
        check(!session().ready(),"inactive state reactivated resource path");session().reset();check(session().ready(),"reset did not rearm package");
        std::cout<<"Two pending AOT threads/heap repeated quick-load/reset/original free; missing/corrupt/inactive state guards PASS\n";return 0;
    }
    if(mode=="yield" || mode=="fatal"){
        setup(elf);forbid_io=true;begin(g_cpu,0x102298,package.assets()[0].logical_name);const auto before=g_cpu;
        gen::unit_0000(g_cpu,299u,kMaxDepth);
        check(g_cpu.pc==0x100388 && session().pending_count()==1 && allocations==0,"depth-limit continuation did not suspend before allocator");
        bool blocked=false;try{session().configure(blobpath,kElfSha256,error);}catch(...){blocked=true;}check(blocked,"pending configure allowed");
        if(mode=="fatal"){
            g_cpu.r[2].w[0]=0x180100;g_cpu.pc=0x10243c;
            bool refused=false;try{gen::unit_0000(g_cpu,319u,0);}catch(...){refused=true;}
            check(refused && ld32(0x180100)==0xcafebabe && session().pending_count()==1,"postalloc alias silently fell back");
            std::cout<<"post-allocation fatal alias guard (no retry/fallback) PASS\n";return 0;
        }
        // Scheduler can run another loader on a distinct guest stack while one
        // allocation is pending, then return to the original continuation.
        Cpu second=g_cpu;second.r[29].w[0]=0x17e0000;second.r[4].w[0]=0x180000;second.r[5].w[0]=0x180200;second.r[31].w[0]=0xface000;second.pc=0x102298;second.budget=20000000;
        resume(second);check(session().pending_count()==1,"independent frame confused pending owner");
        const auto secondptr=second.r[2].w[0];
        resume(g_cpu);check_restored(before,g_cpu);check(allocations==2&&!io_reads,"resumed allocator/read counts");
        check(!std::memcmp(g_ram+g_cpu.r[2].w[0],package.payload(0).data(),package.payload(0).size()),"yielded payload");
        release(g_cpu,g_cpu.r[2].w[0]);release(g_cpu,secondptr);
        std::cout<<"actual AOT depth-limit unwind + concurrent frame + resume + original free PASS\n";return 0;
    }
    check(mode=="handled" || disabled,"unknown fixture mode");
    for(unsigned i=0;i<9;++i){
        setup(elf);forbid_io=!disabled;const auto &asset=package.assets()[i];const auto expected=package.payload(i);
        begin(g_cpu,0x102298,asset.logical_name);const auto before=g_cpu;resume(g_cpu);check_restored(before,g_cpu);
        check(g_cpu.r[2].w[0]==0xe00010 && ld32(0x180100)==expected.size() && allocations==1 && alloc_size==expected.size(),"allocator pointer/size/out-size mismatch");
        check(io_reads==(disabled?1u:0u),"resource IO count");check(!std::memcmp(g_ram+g_cpu.r[2].w[0],expected.data(),expected.size()),"TIM2 byte identity");
        auto pointer=g_cpu.r[2].w[0];g_ram[pointer+100]^=0x7f; // guest owns a mutable, non-shared allocation
        check(package.payload(i)[100]==expected[100],"guest mutated host package");
        release(g_cpu,pointer);check(frees==1,"original free wrapper not executed");
        // Reallocation and the actual original load-and-release caller.
        setup(elf);capture_caller=true;expected_capture.assign(expected.begin(),expected.end());
        begin(g_cpu,0x103774,asset.logical_name);const auto cbefore=g_cpu;resume(g_cpu);check_restored(cbefore,g_cpu);
        check(captures==1 && captured_pointer==0xe00010 && allocations==1 && frees==1,"actual caller->loader->allocator->free not executed");
        check(ld32(0x8fb808)==0xe00008 && ld32(0xe0000c)==0x100001,"caller lifetime free");
    }
    if(!disabled){
        // Explicit compressed member stays borrowed from the original FP source.
        setup(elf);forbid_io=false;invoke(g_cpu,0x102298,package.assets()[1].source_name);
        check(io_reads==1 && !allocations && g_cpu.r[2].w[0]==0x1100000+package.assets()[1].sector*2048 && ld32(0x180100)==43008,"raw original member lifetime/size changed");
        setup(elf);forbid_io=true;invoke(g_cpu,0x102298,"res/TIM/font/NO_SUCH_FONT.tm2");
        check(!g_cpu.r[2].w[0]&&!ld32(0x180100)&&!allocations&&!io_reads,"unknown original fallback return");
    }
    std::cout<<(disabled?"original resource fallthrough with source-bound LZR decode":"handled native nine-font TIM2 copy")
             <<" + actual 103774 caller/100388 allocator/1003c0 free + byte identity PASS; handled IO=0, fallback controlled cache/IO boundary\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
