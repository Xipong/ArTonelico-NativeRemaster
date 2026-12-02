// Actual Core; controlled Cpu/RAM/allocator boundary. No game/window/renderer.
#include "../native/at1_text_overlay.cpp"
#include <iostream>
#include <functional>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
std::uint64_t slow_ld64(std::uint32_t){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
bool preempt(Cpu &){return false;}
}
using namespace ps2;
using namespace ps2::at1_text;
void check(bool yes,const char *why){if(!yes)throw std::runtime_error(why);}
namespace ps2::kernel {
unsigned allocations{};int result_mode{};
bool allocate_text_blob(Cpu &,std::uint32_t pc,std::uint32_t size,
    std::span<const TextProtectedSpan>,std::uint32_t &base,std::string &error){
    check(pc==0x13f2e8&&size&&!(size&15),"controlled allocator ABI");++allocations;
    if(result_mode==1){error="controlled safe refusal";return false;}
    if(result_mode==2){st8(0xe00000,0xa5);throw std::runtime_error("controlled partial allocator failure");}
    base=0xe00000;return true;
}
}
namespace {
constexpr std::uint32_t copy_base=0xc3fb98,context=0x1600000;
struct Row {unsigned source{},number{};Bytes original,target;};
std::vector<Row> rows;
Bytes initial_ram;Config initial_config;
void load_elf(const Bytes &elf){
    check(elf.size()>=52&&elf[0]==0x7f&&elf[4]==1&&elf[5]==1,"actual ELF32 LE");
    auto ph=word(elf,28);auto size=elf[42]|(unsigned(elf[43])<<8),n=elf[44]|(unsigned(elf[45])<<8);
    check(size==32&&n&&n<=64,"actual ELF program headers");
    for(unsigned i=0;i<n;++i){auto p=ph+i*size;if(word(elf,p)!=1)continue;
        auto off=word(elf,p+4),va=word(elf,p+8),ns=word(elf,p+16),nm=word(elf,p+20);
        check(ns<=nm&&std::uint64_t(off)+ns<=elf.size()&&span(va,nm),"actual ELF PT_LOAD bounds");
        std::copy_n(elf.begin()+off,ns,g_ram+va);
    }
}
void load_rows(const Bytes &pkg,const Bytes &elf){
    check(pkg.size()>=44&&!std::memcmp(pkg.data(),"AT1UI01\0",8),"actual UI magic");
    const auto count=word(pkg,40);check(count==264,"actual UI row count");auto pos=44u;
    for(unsigned i=0;i<count;++i){auto off=word(pkg,pos),ns=word(pkg,pos+4),nt=word(pkg,pos+8);pos+=16;
        check(std::uint64_t(pos)+ns+nt<=pkg.size()&&std::uint64_t(off)+ns<=elf.size(),"actual UI row bounds");
        unsigned source=0,hits=0,ph=word(elf,28),n=elf[44]|(unsigned(elf[45])<<8);
        for(unsigned j=0;j<n;++j){auto at=ph+j*32;if(word(elf,at)!=1)continue;
            auto so=word(elf,at+4),nv=word(elf,at+16);
            if(off>=so&&std::uint64_t(off)+ns<=std::uint64_t(so)+nv){source=word(elf,at+8)+off-so;++hits;}}
        check(hits==1,"actual UI source PT_LOAD identity");
        if(source==0xa40a58||source==0xa40f40){
            Row row{source,i,Bytes(pkg.begin()+pos,pkg.begin()+pos+ns),Bytes(pkg.begin()+pos+ns,pkg.begin()+pos+ns+nt)};
            check(equal_guest(source,row.original),"actual ELF/UI original mismatch");rows.push_back(std::move(row));}
        pos+=ns+nt;
    }
    check(pos==pkg.size()&&rows.size()==2,"actual copied UI rows missing");
}
const Row &plain(){return *std::find_if(rows.begin(),rows.end(),[](auto &r){return r.source==0xa40f40;});}
const Row &icons(){return *std::find_if(rows.begin(),rows.end(),[](auto &r){return r.source==0xa40a58;});}
void reset(){
    std::copy(initial_ram.begin(),initial_ram.end(),g_ram);config=initial_config;
    selected={};pending={};active={};slots={};generation=0;stats={};
    kernel::allocations=0;kernel::result_mode=0;
}
Cpu prepare(const Row &row,unsigned rank=0){
    Cpu c{};c.r[28].sd[0]=0xa7ea70;c.r[29].sd[0]=0x1800000;c.r[31].sd[0]=0x13f2e8;
    c.r[17].sd[0]=copy_base+rank*480;c.r[16].sd[0]=c.r[17].w[0]+244;c.r[30].sd[0]=row.source;
    c.budget=9000;c.cop0[12]=0x70010c01;
    auto text=c.r[17].w[0]+64;std::fill(g_ram+text,g_ram+text+180,0);st16(text-64,1);
    st16(text+22,352);st16(text+24,368);st16(text+28,16);st8(text+30,13);
    st16(text+174,100);st16(text+176,100);
    std::copy(row.original.begin(),row.original.end(),g_ram+c.r[16].w[0]);return c;
}
bool present(Cpu &c,const Row &r,unsigned &pointer,std::string &why){return present_external_dialogue(c,r.source,r.original,r.target,pointer,why);}
void positive(){
    reset();auto canonical=config.blob;auto source=Bytes(g_ram+plain().source,g_ram+plain().source+plain().original.size());
    for(unsigned i=0;i<5;++i){auto c=prepare(plain(),i);auto before=c;Bytes ram(g_ram,g_ram+kRamSize);unsigned pointer=0;std::string why;
        check(present(c,plain(),pointer,why),why.c_str());
        auto wanted=config.guest_blob+unsigned(config.blob.size())+i*kLayoutStride;
        check(pointer==wanted&&slots[i].pointer==wanted&&slots[i].metric,"derived slice identity/metric");
        before.r[16].sd[0]=wanted;check(!std::memcmp(&before,&c,sizeof c),"publication changed non-S0 Cpu ABI");
        if(i==0)std::copy(canonical.begin(),canonical.end(),ram.begin()+config.guest_blob);
        std::copy(g_ram+wanted,g_ram+wanted+kLayoutStride,ram.begin()+wanted);ram[c.r[17].w[0]+0x5e]=255;
        check(std::equal(ram.begin(),ram.end(),g_ram),"write escaped canonical/own derived slice/N255");
        check(equal_guest(wanted,slots[i].layout),"published bytes differ from actual planner");
        st32(c.r[17].w[0]+64,wanted); // original next instruction, not helper
    }
    check(kernel::allocations==1&&config.blob==canonical&&equal_guest(config.guest_blob,canonical),"second allocation/canonical pool mutation");
    auto retained=Bytes(g_ram+slots[1].pointer,g_ram+slots[1].pointer+4*kLayoutStride);auto c=prepare(plain(),0);unsigned pointer;std::string why;
    check(present(c,plain(),pointer,why),why.c_str());st32(copy_base+64,pointer);
    check(std::equal(retained.begin(),retained.end(),g_ram+slots[1].pointer)&&kernel::allocations==1,"slot reuse rewrote live siblings");
    // Exact production measurement + drawing advance observers; no renderer.
    for(unsigned pc:{0x1321d4u,0x132cd8u}){
        Cpu metric{};metric.r[15].sd[0]=352;
        if(pc==0x1321d4){metric.r[17].w[0]=copy_base+64;metric.r[16].w[0]=context;}
        else{metric.r[16].w[0]=copy_base+64;metric.r[29].w[0]=context;}
        st32(context+36,pointer+slots[0].offsets[0]);st16(context+60,100);auto before=metric;
        check(!observe(metric,pc),"metric seam must fall through");before.r[15].sd[0]=slots[0].advances[0];
        check(!std::memcmp(&before,&metric,sizeof metric),"metric advance/other ABI mismatch");
    }
    check(std::equal(source.begin(),source.end(),g_ram+plain().source),"ELF source changed");
    std::cout<<"PASS five derived slices/shared allocation/reuse/canonical bytes/dual metric ABI source=0x00a40f40\n";
}
void negatives(){
    unsigned count=0;
    auto refuse=[&](const char *name,const std::function<void(Cpu &,Row &)> &mutate){
        reset();auto row=plain();auto c=prepare(row);mutate(c,row);auto before=c;Bytes ram(g_ram,g_ram+kRamSize);
        unsigned pointer=0x12345678;std::string why;check(!present(c,row,pointer,why),name);
        check(!pointer&&!why.empty()&&!kernel::allocations&&!config.guest_blob,"safe preflight reached allocator/published");
        check(!std::memcmp(&before,&c,sizeof c)&&std::equal(ram.begin(),ram.end(),g_ram),"safe preflight changed guest state");++count;
    };
    refuse("wrong GP",[](auto &c,auto &){c.r[28].w[0]^=16;});
    refuse("wrong opcode",[](auto &,auto &){st32(0x13f2e8,0);});
    refuse("unaligned slot",[](auto &c,auto &){++c.r[17].w[0];});
    refuse("sixth slot",[](auto &c,auto &){c.r[17].w[0]=copy_base+5*480;});
    refuse("wrong S0",[](auto &c,auto &){c.r[16].w[0]+=4;});
    refuse("wrong FP",[](auto &c,auto &){c.r[30].w[0]+=4;});
    refuse("unreadable SP",[](auto &c,auto &){c.r[29].w[0]=kRamSize-64;});
    refuse("source drift",[](auto &,auto &r){st8(r.source,ld8(r.source)^1);});
    refuse("copy drift",[](auto &c,auto &){st8(c.r[16].w[0],ld8(c.r[16].w[0])^1);});
    refuse("235 copied bytes",[](auto &,auto &r){r.original.resize(235,0x81);r.original.back()=0;});
    refuse("missing target NUL",[](auto &,auto &r){r.target.pop_back();});
    refuse("embedded target NUL",[](auto &,auto &r){r.target[2]=0;});
    refuse("unknown target glyph",[](auto &,auto &r){r.target[0]=0xfc;r.target[1]=0xfc;});
    refuse("protected CR missing",[](auto &,auto &r){auto p=std::search(r.target.begin(),r.target.end(),std::begin("CR"),std::end("CR")-1);check(p!=r.target.end(),"CR fixture");r.target.erase(p,p+2);});
    refuse("unsupported alignment",[](auto &c,auto &){st32(c.r[17].w[0]+68,1);});
    refuse("zero D",[](auto &c,auto &){st16(c.r[17].w[0]+86,0);});
    refuse("nonzero gap",[](auto &c,auto &){st16(c.r[17].w[0]+90,1);});
    refuse("scale drift",[](auto &c,auto &){st16(c.r[17].w[0]+238,99);});
    refuse("observe only",[](auto &,auto &){config.mode=Mode::observe_only;});
    refuse("fixed mode",[](auto &,auto &){config.proportional=false;});
    reset();auto c=prepare(plain());kernel::result_mode=1;auto before=c;Bytes ram(g_ram,g_ram+kRamSize);unsigned pointer=9;std::string why;
    check(!present(c,plain(),pointer,why)&&!pointer&&!config.guest_blob&&kernel::allocations==1,"allocator safe refusal swallowed/misreported");
    check(!std::memcmp(&before,&c,sizeof c)&&std::equal(ram.begin(),ram.end(),g_ram),"safe allocator refusal mutated guest");
    reset();c=prepare(plain());kernel::result_mode=2;bool fatal=false;
    try{(void)present(c,plain(),pointer,why);}catch(const std::runtime_error &e){fatal=std::string(e.what())=="controlled partial allocator failure";}
    check(fatal&&!pointer&&!config.guest_blob&&ld8(0xe00000)==0xa5,"partial allocator exception converted to safe fallthrough");
    reset();c=prepare(plain());check(present(c,plain(),pointer,why),why.c_str());c=prepare(plain());
    st8(config.guest_blob,ld8(config.guest_blob)^1);ram.assign(g_ram,g_ram+kRamSize);before=c;fatal=false;
    try{(void)present(c,plain(),pointer,why);}catch(const std::runtime_error &){fatal=true;}
    check(fatal&&!pointer&&!std::memcmp(&before,&c,sizeof c)&&std::equal(ram.begin(),ram.end(),g_ram),"canonical byte drift wasn't fatal before publication");
    std::cout<<"PASS "<<count<<" preflight refusals/no guest writes; safe allocator refusal; fatal partial allocator and canonical drift\n";
}
void icon_witness(){
    reset();auto c=prepare(icons());auto before=c;Bytes ram(g_ram,g_ram+kRamSize);unsigned pointer;std::string why;
    const bool ok=present(c,icons(),pointer,why);
    std::cout<<"REAL_ICON_ROW source=0x00a40a58 row="<<icons().number<<" original_bytes="<<icons().original.size()<<" target_bytes="<<icons().target.size()<<" accepted="<<ok<<" allocations="<<kernel::allocations<<" error="<<why<<"\n";
    if(!ok)check(!pointer&&!kernel::allocations&&!std::memcmp(&before,&c,sizeof c)&&std::equal(ram.begin(),ram.end(),g_ram),"icon refusal was unsafe");
    check(ok,"confirmed regression: actual source-bound copied UI IM08/SP20/IM07/SP80/IM09/SP02/IM08/SP04 row refused by story-only grammar");
}
void pc_save_status(const std::filesystem::path &pkg,const Bytes &elf) {
    reset();
    NativeFontConfig ui_font;
    ui_font.proportional=false; // Core still plans copied UI using the fixture's proportional metrics.
    std::string why;
    check(at1_ui_text::configure(pkg,elf,Mode::present,ui_font,why),why.c_str());
    constexpr std::string_view wordmark="IM08SP20IM07SP80IM09SP02IM08SP04";
    const auto has_wordmark=[&](std::span<const std::uint8_t> bytes) {
        return std::search(bytes.begin(),bytes.end(),wordmark.begin(),wordmark.end())!=bytes.end();
    };
    constexpr std::array sources{0xa40a58u,0xa40bb0u,0xa40c38u,0xa40cc0u,0xa41258u};
    for (unsigned i=0;i<sources.size();++i) {
        const auto row=at1_ui_text::cold_name_row(sources[i]);
        check(row.has_value() && has_wordmark(row->original) && !has_wordmark(row->target),
              "PC UI static source/token selection");
        Row status{sources[i],0,Bytes(row->original.begin(),row->original.end()),Bytes(row->target.begin(),row->target.end())};
        if(i==0) {
            auto foreign=status;foreign.source=0x1750000;
            std::copy(foreign.original.begin(),foreign.original.end(),g_ram+foreign.source);
            auto copy=prepare(foreign);st32(copy.r[29].w[0]+104,0x13f3d8);
            check(!observe(copy,0x13f2e8) && copy.r[16].w[0]==copy_base+244 && !kernel::allocations,
                  "foreign source with matching bytes was published");
            unsigned pointer=0;
            check(!present_external_dialogue(copy,foreign.source,foreign.original,foreign.target,pointer,why,CopyOrigin::save_status)
                  && why=="UI save status source identity refused" && !pointer && !kernel::allocations,
                  "core trusted a foreign save-status source");
            auto damaged=status;
            constexpr std::string_view cr="CR";
            const auto line=std::search(damaged.target.begin(),damaged.target.end(),cr.begin(),cr.end());
            check(line!=damaged.target.end(),"PC save status has no protected CR");
            damaged.target.erase(line,line+cr.size());
            copy=prepare(damaged);
            check(!present_external_dialogue(copy,damaged.source,damaged.original,damaged.target,pointer,why,CopyOrigin::save_status)
                  && why=="protected source controls missing" && !pointer && !kernel::allocations,
                  "core lost protection for non-decorative controls");
        }
        auto c=prepare(status,i);st32(c.r[29].w[0]+104,0x13f3d8);
        const auto original_copy=c.r[16].w[0];
        check(!observe(c,0x13f2e8) && c.r[16].w[0]!=original_copy && slots[i].pointer==c.r[16].w[0] && slots[i].metric,
              "native copied PC status did not publish the planned layout");
        check(equal_guest(status.source,status.original) && equal_guest(original_copy,status.original) &&
              equal_guest(slots[i].pointer,slots[i].layout) && !has_wordmark(slots[i].layout),
              "native PC status altered the source or published the wordmark");
    }
    check(kernel::allocations==1,"PC save statuses did not reuse the shared text pool");
    std::cout<<"SAVE_STATUS_COPIED rows=5 protected_CR=PASS foreign_source=PASS source_intact=PASS\n";
}
}
int main(int argc,char **argv){try{
    check(argc==5||argc==6,"CASE ELF UI controlled|gdi [TTF]");
    auto elf=read_file(std::filesystem::u8path(argv[2]),16u<<20);check(supports_elf(elf),"actual ELF hash");load_elf(elf);
    config.mode=Mode::present;config.proportional=true;config.virtual_ascii=true;config.font=Bytes(g_ram+0x644ef0,g_ram+0x644ef0+4558);
    config.blob={0x84,0x50,0};config.blob.resize(32);config.targets.emplace_back();attempted=true;
    const std::string mode=argv[1];
    if(mode!="save-status") {
        load_rows(read_file(std::filesystem::u8path(argv[3]),32u<<20),elf);
        for(const auto &r:rows){unsigned offset;std::string why;check(reserve_external_text_blob(r.target,offset,why),why.c_str());}
    }
    if(std::string(argv[4])=="gdi"){
        check(argc==6,"GDI requires TTF");NativeFontConfig font{std::filesystem::u8path(argv[5]),"Rounded Mplus 1c Medium",500,20,19};font.proportional=true;
        for(int i=0;i<kGlyphCount;++i){std::string why;check(rasterize_translated_glyph(glyph_scalar(i),font,config.tiles[i],why,&config.metrics[i]),why.c_str());}
        Tile ignored;std::string why;check(rasterize_russian(U' ',font,ignored,why,&config.blank),why.c_str());
    }else{for(auto &m:config.metrics)m={10,11};config.metrics[66]={5,0};config.blank={5,0};}
    Cpu binding{};binding.r[28].w[0]=0xa7ea70;check(guest_binding(binding),"actual ELF binding");
    initial_ram.assign(g_ram,g_ram+kRamSize);initial_config=config;
    if(mode=="positive")positive();else if(mode=="negative")negatives();else if(mode=="icons")icon_witness();
    else if(mode=="save-status")pc_save_status(std::filesystem::u8path(argv[3]),elf);
    else check(false,"unknown case");
    std::cout<<"METRICS "<<argv[4]<<"; no game/renderer, controlled heap boundary\n";return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
