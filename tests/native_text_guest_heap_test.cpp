// Production kernel.cpp + source-bound original generated allocator/layout slices.
// Controlled clock/dispatch/HW boundaries; no game boot, renderer, window or mocks
// replacing the tested kernel wrapper / selected allocator / native text functions.
#include AT1_KERNEL_CPP
#include "../native/at1_text_overlay.cpp"
#include "ps2/generated.hpp"
#include <iostream>
namespace ps2 {
Cpu g_cpu{}; Options g_options{};
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
std::uint8_t slow_ld8(std::uint32_t){std::abort();}std::uint16_t slow_ld16(std::uint32_t){std::abort();}std::uint32_t slow_ld32(std::uint32_t){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}void slow_st16(std::uint32_t,std::uint16_t){std::abort();}void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
void slow_ld128(std::uint32_t,Reg128 &){std::abort();}void slow_st128(std::uint32_t,const Reg128 &){std::abort();}
static std::uint64_t clock_base{};static std::int64_t given{};static bool stopped{};
std::uint64_t now(){return clock_base+std::uint64_t(given-g_cpu.budget);}
void set_budget(Cpu &c,std::int64_t n){clock_base=now();given=n;c.budget=std::int32_t(n);}
bool halted(){return stopped;}void halt(const std::string &){stopped=true;}
bool has_code(std::uint32_t){return true;}
bool preempt(Cpu &c){set_budget(c,20000);return stopped||kernel::must_unwind();}
void breakpoint(Cpu &,std::uint32_t){throw std::runtime_error("unexpected breakpoint");}
void bad_entry(Cpu &,std::uint32_t){throw std::runtime_error("bad sliced entry");}
namespace hw {std::uint32_t intc_pending(){return 0;}std::uint32_t dmac_pending(){return 0;}}
namespace ipu {std::uint64_t decode_commands(){std::abort();}}
static int dispatch_mode{};
}
#include "generated_text_slices.hpp"
using namespace ps2;
using namespace ps2::kernel;
void check(bool b,const char *s){if(!b)throw std::runtime_error(s);}
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){
    if(dispatch_mode==1){c.budget-=20000;c.pc=0x100388|kUnwind;return;}
    if(dispatch_mode>=2){c.r[2].w[0]=dispatch_mode==2?0x2000000u:dispatch_mode==3?0x1800000u:dispatch_mode==4||dispatch_mode==6?0xe00010u:dispatch_mode==7?0xe00011u:dispatch_mode==8?0xc3fb98u:0u;
        if(dispatch_mode==4)++kernel::current()->wait_id;
        c.budget-=777;c.pc=c.r[31].w[0];return;}
    sliced_dispatch(c,depth);
}
void call(Cpu &c,std::uint32_t target,std::uint32_t depth){c.pc=target;sliced_dispatch(c,depth);}
}
void setup(){
    stopped=false;g_text_call=g_text_attempted=g_text_owned=g_in_handler=g_reschedule=false;g_guest_calls.clear();g_pending_alarms.clear();g_threads.clear();
    g_ee_thread=std::this_thread::get_id();Thread t;t.id=1;t.status=kRun;g_threads[1]=t;g_current=1;
    std::memset(&g_cpu,0x5a,sizeof g_cpu);g_cpu.r[28].sd[0]=0xa7ea70;g_cpu.r[29].sd[0]=0x1800000;g_cpu.cop0[12]=0x70010c01;g_cpu.pc=0xdeadbeec;g_cpu.budget=9000;clock_base=0;given=9000;
    st32(0x13f2e8,0xae300040);st32(0x100388,0x27bdfff0);st32(0x8fb7f8,0x8fb7f0);st32(0x8fbc58,0);st32(0x8fbc5c,0);
    for(unsigned i=0;i<128;++i){auto p=0x8fb800+i*8;st32(p+8,p);st32(p+12,p);}
    // Actual allocator's exact-bin path for padded bytes256 -> chunk272.
    const unsigned bin=0x8fb800+272,chunk=0xe00008;
    st32(bin+8,chunk);st32(bin+12,chunk);st32(chunk+4,273);st32(chunk+8,bin);st32(chunk+12,bin);st32(chunk+272+4,1);
}
void invoke(Cpu &c,std::uint32_t pc){c.pc=pc;c.r[31].sd[0]=kHandlerReturn;c.r[29].sd[0]=0x17f0000;c.budget=1000000;
    for(unsigned n=0;(c.pc&~kUnwind)!=kHandlerReturn;++n){check(n<10000,"native slice loop");c.pc&=~kUnwind;sliced_dispatch(c,0);}}
int main(){try{
    const TextProtectedSpan protect[]{ {0x180000,0x1000} };std::uint32_t base;std::string error;
    setup();dispatch_mode=0;auto before=g_cpu;auto time=now();
    check(allocate_text_blob(g_cpu,0x13f2e8,256,protect,base,error),error.c_str());check(base==0xe00010,"actual native allocator pointer");
    check(now()>time&&ld32(0x8fbc58)==0&&ld32(0x8fbc5c)==0,"allocator actual clock/interrupt lock balance");
    check(ld32(0xe00008+272+4)==1&&ld32(0x8fb800+272+12)==0x8fb800+272,"actual allocator bin unlink");
    before.pc=0x13f2e8;before.budget=g_cpu.budget;check(!std::memcmp(&before,&g_cpu,sizeof before),"full EE ABI restoration");
    auto frozen=g_cpu;check(!allocate_text_blob(g_cpu,0x13f2e8,256,protect,base,error),"second allocation");check(!std::memcmp(&frozen,&g_cpu,sizeof frozen),"second allocation changed CPU");
    bool threw=false;try{reset();}catch(...){threw=true;}check(threw,"owned heap warm reset allowed");
    for(int guard=0;guard<10;++guard){setup();Cpu copy=g_cpu;Cpu *c=&g_cpu;unsigned cont=0x13f2e8,bytes=256;switch(guard){case 0:c=&copy;break;case 1:cont+=4;break;case 2:g_in_handler=true;break;case 3:g_text_call=true;break;case 4:current()->wait=kWaitSleep;break;case 5:st32(0x8fbc58,1);break;case 6:st32(0x8fb7f8,0);break;case 7:bytes=0xfffffff0;break;case 8:g_ee_thread={};break;case 9:g_cpu.cop0[12]|=2;break;}
        auto saved=*c;check(!allocate_text_blob(*c,cont,bytes,protect,base,error),"kernel guard admitted");check(!std::memcmp(&saved,c,sizeof saved)&&!g_text_attempted,"guard changed state");}
    for(int mode=1;mode<=4;++mode){setup();dispatch_mode=mode;bool fatal=false;try{allocate_text_blob(g_cpu,0x13f2e8,256,protect,base,error);}catch(...){fatal=true;}check(fatal&&stopped&&g_text_call,"partial/timeout/alias/identity was not fatal");}
    for(int mode:{6,7,8}){setup();dispatch_mode=mode;const TextProtectedSpan alias[]{{0xe00010,256}};bool fatal=false;try{allocate_text_blob(g_cpu,0x13f2e8,256,mode==6?std::span<const TextProtectedSpan>(alias):std::span<const TextProtectedSpan>(protect),base,error);}catch(...){fatal=true;}check(fatal&&stopped,"source alias/alignment/ELF alias was not fatal");}
    setup();dispatch_mode=5;check(!allocate_text_blob(g_cpu,0x13f2e8,256,protect,base,error)&&!stopped&&!g_text_call&&g_text_attempted,"completed NULL allocation policy");
    // Real original measurement/typewriter/count; renderer packet boundary isn't invoked.
    setup();dispatch_mode=0;Cpu c{};c.r[28].sd[0]=0xa7ea70;
    constexpr unsigned text=0xc3fbd8,str=0xe10000;
    init_native_tables();
    for(unsigned count:{254u,255u}){std::memset(g_ram+text,0,180);st32(text,str);st8(text+30,13);st16(text+22,24);st16(text+24,24);st16(text+174,100);st16(text+176,100);
        for(unsigned i=0;i<count;++i){st8(str+i*2,0x84);st8(str+i*2+1,0x50);}st8(str+count*2,0);
        st32(text+180,0xaabbccdd);c.r[4].sd[0]=text;invoke(c,0x132af0);check(ld16(text+48)<=20&&ld32(text+180)==0xaabbccdd,"native line arrays guard");
        c.r[4].sd[0]=str;invoke(c,0x1326a0);check(c.r[2].w[0]==count,"actual native count");
        c.r[4].sd[0]=text;invoke(c,0x132510);check(ld8(text+31)==count,"native fast-forward uint8");
        c.r[4].sd[0]=text;invoke(c,0x132584);check(c.r[2].w[0]!=0,"native completion at 254/255");}
    // Real ordinary step 1320dc: fullwidth blank takes the original no-packet
    // branch, preserving geometry/typewriter logic without a renderer stub.
    constexpr unsigned context=0xe20000;
    std::memset(g_ram+context,0,80);st32(text,str);st16(text+48,1);st8(text+30,13);st8(text+31,255);
    st8(str,0x81);st8(str+1,0x40);st8(str+2,0);st8(str+3,0);st32(context+36,str);st32(context+52,12);st16(context+60,100);st16(context+62,100);
    c.r[5].sd[0]=text;c.r[6].sd[0]=context;invoke(c,0x1320dc);check(ld8(context+28)==1&&ld32(context+52)==0,"actual draw wraps at final NUL");
    st8(context+28,0);st32(context+52,12);st8(str+2,'C');st8(str+3,'R');st8(str+4,0);
    c.r[5].sd[0]=text;c.r[6].sd[0]=context;invoke(c,0x1320dc);check(ld8(context+28)==0&&ld32(context+52)==13,"actual draw suppresses before CR");
    st32(context+52,12);st8(str+2,0x81);st8(str+3,0x49);st8(str+4,0);
    c.r[5].sd[0]=text;c.r[6].sd[0]=context;invoke(c,0x1320dc);check(ld8(context+28)==0&&ld32(context+52)==13,"actual draw kinsoku suppression");
    // Original 132af0 CR, kinsoku suppression and final-NUL measure distinction.
    for(unsigned variant=0;variant<4;++variant){std::memset(g_ram+text,0,180);st32(text,str);st8(text+30,13);st16(text+22,24);st16(text+24,24);st16(text+174,100);st16(text+176,100);
        for(unsigned i=0;i<13;++i){st8(str+i*2,0x84);st8(str+i*2+1,0x50);}unsigned end=str+26;
        if(variant==1){st8(end++,'C');st8(end++,'R');}if(variant==2){st8(end++,0x81);st8(end++,0x49);}if(variant==3){for(int i=0;i<19;++i){st8(str+i*2,'C');st8(str+i*2+1,'R');}end=str+38;}st8(end,0);
        c.r[4].sd[0]=text;invoke(c,0x132af0);check(ld16(text+48)==(variant==3?20:variant==1?2:1),"native CR/kinsoku/measure line count");}
    // Production proportional planner + BOTH actual native advance seams.
    {
        using namespace ps2::at1_text;
        // Even with a trimmed terminal blank the third word cannot fit here.
        config.targets.emplace_back();config.proportional=true;for(auto &m:config.metrics)m={11,11};config.blank={5,0};
        Target target;target.replacement={0x84,0x50,0x84,0x50,0x81,0x40,0x84,0x50,0x84,0x50,0x81,0x40,0x84,0x50,0x84,0x50,0x81,0x40,0};
        std::memset(g_ram+text,0,180);st8(text+30,3);st16(text+22,352);st16(text+24,352);st16(text+28,16);st16(text+174,100);st16(text+176,100);
        auto planned=plan_layout(target,text);check(std::count(planned.layout.begin(),planned.layout.end(),'C')==1,"pixel wordwrap did not insert CR");
        planned.pointer=str;planned.generation=1;std::copy(planned.layout.begin(),planned.layout.end(),g_ram+str);slots[0]=planned;st32(text,str);st8(text+30,255);
        c.r[4].sd[0]=text;invoke(c,0x132af0);check(ld16(text+170)==790&&ld16(text+48)==2,"native measure differs from proportional plan / D352 normalization");
        st8(text+31,255);std::memset(g_ram+context,0,80);st32(context+36,str+4);st16(context+60,100);st16(context+62,100);c.r[5].sd[0]=text;c.r[6].sd[0]=context;
        invoke(c,0x1320dc);check(ld32(context+16)==73,"actual native draw did not use same blank metric as measure");
        slots[0].metric=false;st32(context+16,0);c.r[5].sd[0]=text;c.r[6].sd[0]=context;invoke(c,0x1320dc);check(ld32(context+16)==352,"unowned/original blank lost native advance");
        slots[0].metric=true;st16(text+174,99);c.r[17].w[0]=text;c.r[16].w[0]=context;c.r[15].w[0]=352;
        bool fatal=false;try{observe(c,0x1321d4);}catch(...){fatal=true;}check(fatal,"published geometry drift silently fell back");
        st16(text+174,100);st8(text+30,186);
        auto ordinary=[](unsigned n){Bytes b;for(unsigned i=0;i<n;++i)b.insert(b.end(),{0x84,0x50});return b;};
        Target boundary;boundary.replacement=ordinary(254);boundary.replacement.push_back(0);check(plan_layout(boundary,text).offsets.size()==254,"proportional 254-line boundary");
        boundary.replacement=ordinary(255);boundary.replacement.push_back(0);
        auto split_at_pair_limit=plan_layout(boundary,text);
        check(split_at_pair_limit.offsets.size()==255 && std::count(split_at_pair_limit.layout.begin(),split_at_pair_limit.layout.end(),'C')==1,
              "proportional 255 pairs must split before overflowing the 254-pair line");
        bool rejected=false;
        boundary.replacement=ordinary(127);boundary.replacement.insert(boundary.replacement.end(),{'C','R'});auto rest=ordinary(128);boundary.replacement.insert(boundary.replacement.end(),rest.begin(),rest.end());boundary.replacement.push_back(0);check(plan_layout(boundary,text).offsets.size()==255,"proportional 255 split CR");
        boundary.replacement.insert(boundary.replacement.end()-1,{0x84,0x50});rejected=false;try{plan_layout(boundary,text);}catch(...){rejected=true;}check(rejected,"proportional 256 total admitted");
        boundary.replacement.clear();for(int i=0;i<19;++i)boundary.replacement.insert(boundary.replacement.end(),{'C','R'});boundary.replacement.push_back(0);check(plan_layout(boundary,text).layout==boundary.replacement,"proportional trailing CR 19");boundary.replacement.insert(boundary.replacement.end()-1,{'C','R'});rejected=false;try{plan_layout(boundary,text);}catch(...){rejected=true;}check(rejected,"proportional line index20 admitted");
    }
    std::cout<<"production kernel ABI/guards/bounds PASS; original generated allocator exact-bin + lock/interrupt success PASS; original measure/count/fast-forward/completion PASS; controlled clock/dispatch, NOT game-boot heap proof\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
