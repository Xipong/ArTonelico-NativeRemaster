// No game, SDL, graphics device, HWND or user configuration.
// Include implementation to exercise internal fail-closed boundaries without a
// test-only production API. Synthetic Cpu/RAM drives source-derived contracts;
// only the Windows "configured" lane proves actual GDI + package admission.
#include "../native/at1_text_overlay.cpp"
#include "../native/ui/text/internal.hpp"
#include "fixtures/native_text_events.hpp"
#include "retail_story_source.hpp"
#include <cstdio>
#include <iostream>
#include <set>
#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {
static int scheduler_calls{};static bool scheduler_unwind{};
bool preempt(Cpu &c){++scheduler_calls;if(c.pc!=c.r[31].w[0])std::abort();return scheduler_unwind;}
}
using namespace ps2;
using namespace ps2::at1_text;
using ps2::text_fixture::text_event;
void check(bool b,const char *s){if(!b)throw std::runtime_error(s);}
void baseline(Cpu &c){c={};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=0x1800000;c.r[31].w[0]=0x1313c4;c.budget=9000;c.cop0[12]=0x70010c01;}

namespace ps2::kernel {
static unsigned allocations{}; static bool decline{};
static std::uint32_t last_allocation_size{};
bool allocate_text_blob(Cpu &,std::uint32_t pc,std::uint32_t size,std::span<const TextProtectedSpan> spans,std::uint32_t &base,std::string &error){
    check((pc==0x13f2e8||pc==0x18bdd0)&&size&&size<=(4u<<20)&&!(size&15)&&!spans.empty(),"controlled heap boundary ABI");++allocations;
    if(decline){error="controlled refusal";return false;}
    last_allocation_size=size;base=0xe00000;return true;
}
}
// Writable EVD data must not alias the loaded ELF or the 4 MiB text heap above.
constexpr std::uint32_t raw=0x1200000,desc=0x1300000,array=0x1310000;
void bind_guest(){st32(0x195d74,0x27bdfed0);st32(0x196014,0x24020001);st32(0x13f444,0x27bdffe0);st32(0x13f2e8,0xae300040);st32(0x131440,0x27bdffe0);st32(0x58de80,0x644ef0);st32(0x58dea8,0x6460c0);
    for(unsigned i=0;i<15;++i){auto p=0xa77000+i*8;st32(0x58ddb0+i*4,p);st8(p,kKinsoku[i]>>8);st8(p+1,kKinsoku[i]);}st32(0x58ddb0+60,0);
    std::copy(config.font.begin(),config.font.end(),g_ram+0x644ef0);}
std::size_t fixture_target{};
Target &target(){return config.targets[fixture_target];}
const EventSource &fixture_source(){return config.events.at(target().event);}
void load_fixture_source(Target &t,const char *path){
    auto &source=config.events[t.event];source.evd=read_file(std::filesystem::u8path(path),1<<20);
    parse_source(source);bind_source_span(t,source)=static_cast<std::uint16_t>(config.targets.size());
}
void entry(Cpu &c,std::uint32_t event=1){baseline(c);c.r[4].w[0]=event;c.r[5].w[0]=desc;c.r[6].w[0]=raw;check(!text_event(c,0x195d74),"parser fallthrough");}
void copy_parse(Cpu &c){const auto &t=fixture_source();
    std::copy(t.evd.begin(),t.evd.end(),g_ram+raw);st32(desc,std::uint32_t(t.records.size()));st32(desc+4,array);
    for(std::size_t i=0;i<t.records.size();++i){auto a=array+std::uint32_t(i)*24;auto &r=t.records[i];
        st16(a,std::uint16_t(r.h[0]));st32(a+4,r.h[1]);st32(a+8,r.h[2]);st32(a+12,r.h[3]);st16(a+16,std::uint16_t(r.h[4]));st8(a+18,std::uint8_t(r.h[4]>>16));st32(a+20,raw+r.offset);}
    st32(desc+8,raw+t.vm[0]);st32(desc+12,raw+t.vm[1]);st16(desc+0x330,std::uint16_t(t.choice_counts.size()));
    for(auto &v:t.choices)st32(desc+16+v.group*40+v.option*4,raw+v.offset);
    for(std::size_t g=0;g<t.choice_counts.size();++g)st32(desc+16+std::uint32_t(g)*40+t.choice_counts[g]*4,0);
    c.r[29].w[0]-=304;c.r[18].w[0]=desc;c.r[16].w[0]=raw;
}
void nochange(Cpu &c,std::uint32_t pc){auto before=c;Bytes memory(g_ram,g_ram+kRamSize);check(!text_event(c,pc),"unhandled false");check(std::memcmp(&c,&before,sizeof c)==0,"unexpected Cpu mutation");check(std::equal(memory.begin(),memory.end(),g_ram),"unexpected guest write");}
void choose(Cpu &c,unsigned slot,unsigned ordinal=28){baseline(c);c.r[4].w[0]=array+ordinal*24;nochange(c,0x13f444);c.r[29].w[0]-=144;c.r[17].w[0]=0xc3fb98+slot*480;c.r[16].w[0]=c.r[17].w[0]+244;c.r[30].w[0]=raw+target().offset;
    std::copy(target().original.begin(),target().original.end(),g_ram+c.r[16].w[0]);st8(c.r[17].w[0]+0x5e,13);}
void layout_contracts(){
    auto pairs=[](unsigned n){Bytes b;for(unsigned i=0;i<n;++i){b.push_back(0x84);b.push_back(0x50);}b.push_back(0);return b;};
    check(preflight(pairs(254),13)==19&&preflight(pairs(255),13)==19,"254/255 admitted");
    auto rejects=[&](Bytes b,unsigned w){bool threw=false;try{preflight(b,w);}catch(...){threw=true;}check(threw,"overflow/control admitted");};
    rejects(pairs(256),26); rejects(pairs(20),1);check(preflight(pairs(19),1)==19,"draw last glyph wrap boundary");
    Bytes lines;for(int i=0;i<19;++i){lines.push_back('C');lines.push_back('R');}lines.push_back(0);check(preflight(lines,13)==19,"19 trailing CR");lines.insert(lines.end()-1,{'C','R'});rejects(lines,13);
    for(auto tag:{"SC01","IM01","RG000000","ALff","4X","VB00","WF00","#0","F1","TG","SP00"}){Bytes b(tag,tag+std::strlen(tag));b.push_back(0);rejects(b,13);}
    auto b=pairs(13);b.insert(b.end()-1,{'C','R'});check(preflight(b,13)==1,"CR suppresses preceding auto wrap");
    b=pairs(13);b.insert(b.end()-1,{0x81,0x49});check(preflight(b,13)==1,"kinsoku ! deferred wrap");
    b=pairs(13);b.insert(b.end()-1,{'C','L','R','E'});check(preflight(b,13)==1,"color does not suppress wrap");
}
void source_contracts(bool actual_gdi){
    Cpu c{};baseline(c);auto targets=std::move(config.targets);for(auto pc:{0x195d74u,0x196014u,0x13f444u,0x13f2e8u,0x131440u})nochange(c,pc);config.targets=std::move(targets);
    bind_guest();config.mode=Mode::observe_only;entry(c);copy_parse(c);nochange(c,0x196014);check(stats.source_matches==1,"observe source identity");
    choose(c,0);nochange(c,0x13f2e8);check(stats.dialogues==1&&kernel::allocations==0,"observe only allocation");
    for(int fail=0;fail<6;++fail){entry(c);copy_parse(c);switch(fail){case 0:st8(raw+8,ld8(raw+8)^1);break;case 1:st32(array+20,ld32(array+20)+4);break;case 2:st32(array+4,ld32(array+4)^1);break;case 3:c.r[29].w[0]+=16;break;case 4:st32(desc+8,ld32(desc+8)+4);break;case 5:st32(desc+16,ld32(desc+16)+4);break;}nochange(c,0x196014);check(stats.source_matches==1,"corrupted descriptor/source admitted");}
    entry(c);copy_parse(c);nochange(c,0x196014);auto gen=active[0].generation;entry(c,999);check(!active[0].used,"stack descriptor reuse invalidation");
    entry(c);copy_parse(c);nochange(c,0x196014);check(active[0].generation>gen,"identical source reused old generation");
    config.mode=Mode::present;if(!actual_gdi)for(int i=0;i<66;++i)for(unsigned j=0;j<288;++j)config.tiles[i][j]=std::uint8_t((i+j)%255+1);
    Bytes evd_before(g_ram+raw,g_ram+raw+fixture_source().evd.size()),desc_before(g_ram+desc,g_ram+desc+0x332),records_before(g_ram+array,g_ram+array+fixture_source().records.size()*24);
    // Wrong original fp/slot/SP and geometry refuse before allocation/publication.
    choose(c,0);c.r[30].w[0]+=4;nochange(c,0x13f2e8);choose(c,0);c.r[17].w[0]+=1;nochange(c,0x13f2e8);
    choose(c,0);c.r[29].w[0]+=16;nochange(c,0x13f2e8);choose(c,0);st8(c.r[17].w[0]+0x5e,0);nochange(c,0x13f2e8);check(kernel::allocations==0,"invalid target reached allocator");
    for(unsigned i=0;i<5;++i){choose(c,i);auto regs=c;Bytes before(g_ram,g_ram+kRamSize);check(!text_event(c,0x13f2e8),"presentation must fall through");regs.r[16].sd[0]=config.guest_blob+target().blob_offset;check(std::memcmp(&regs,&c,sizeof c)==0,"repoint touched other registers");
        if(i==0)std::copy(config.blob.begin(),config.blob.end(),before.begin()+config.guest_blob);
        check(std::equal(before.begin(),before.end(),g_ram),"presentation wrote slots/source instead of owned blob");
        // Exact original next instruction, then original native consumers tested separately.
        st32(c.r[17].w[0]+64,c.r[16].w[0]);check(ld32(c.r[17].w[0]+64)==config.guest_blob+target().blob_offset,"original pointer store");
    }
    check(stats.substitutions==5,"missing slot publication");
    const auto warmed_allocations=kernel::allocations;
    for(unsigned i=0;i<5;++i){choose(c,i);check(!text_event(c,0x13f2e8),"repeat publication must fall through");
        check(equal_guest(c.r[16].w[0],target().replacement),"repeat publication changed translated bytes");}
    check(kernel::allocations==warmed_allocations,"repeated frame publication keeps allocating guest storage");
    check(std::equal(evd_before.begin(),evd_before.end(),g_ram+raw)&&std::equal(desc_before.begin(),desc_before.end(),g_ram+desc)&&std::equal(records_before.begin(),records_before.end(),g_ram+array),"EVD/VM/choices/records mutated");
    entry(c,999);std::fill(g_ram+raw,g_ram+raw+fixture_source().evd.size(),0x55);check(equal_guest(config.guest_blob,config.blob),"source expiration freed translation");
    for(unsigned i=0;i<5;++i)check(slots[i].pointer==config.guest_blob+target().blob_offset&&ld32(0xc3fb98+i*480+64)==slots[i].pointer,"five simultaneous slot lifetime");
    for(unsigned letter=0;letter<66;++letter)for(unsigned slot:{0u,20u,21u,209u}){
        baseline(c);c.r[4].w[0]=0x170000;auto pair=russian_cp932(scalar(letter));st8(0x170000,pair>>8);st8(0x170001,pair);c.r[5].w[0]=slot;
        std::fill(g_ram+kCache,g_ram+kCache+0x100+240*256,0xcc);st8(kDirty,0);Bytes before(g_ram,g_ram+kRamSize);auto regs=c;
        check(text_event(c,0x131440),"Russian glyph not handled");auto dst=kCache+0x100+(slot/21)*24*256+(slot%21)*12;
        for(unsigned y=0;y<24;++y)for(unsigned x=0;x<12;++x)before[dst+y*256+x]=config.tiles[letter][y*12+x];before[kDirty]=1;
        check(std::equal(before.begin(),before.end(),g_ram),"cache geometry/dirty/key escaped");regs.pc=regs.r[31].w[0];regs.budget-=2601;check(std::memcmp(&regs,&c,sizeof c)==0,"glyph ABI mismatch");
    }
    baseline(c);c.r[4].w[0]=0x170000;c.r[5].w[0]=1;c.r[6].w[0]=1;nochange(c,0x131440);c.r[6].w[0]=0;c.r[5].w[0]=210;nochange(c,0x131440);
    c.r[5].w[0]=0;st8(0x170000,0x90);st8(0x170001,0x65);nochange(c,0x131440);st8(0x170000,0x84);st8(0x170001,0x50);c.r[31].w[0]=0x13f400;nochange(c,0x131440);
    c.r[31].w[0]=0x1313c4;st8(0x644ef0,ld8(0x644ef0)^1);nochange(c,0x131440);st8(0x644ef0,config.font[0]);
    c.budget=1;auto sched=scheduler_calls;scheduler_unwind=true;check(text_event(c,0x131440),"low budget glyph");check(c.budget==-2600&&c.pc==(0x1313c4|kUnwind)&&scheduler_calls==sched+1,"glyph budget/unwind");scheduler_unwind=false;
    std::cout<<"source/cache/ABI contracts PASS; real_gdi="<<actual_gdi<<" glyphs="<<stats.glyphs<<"; controlled heap boundary, NOT actual guest allocator\n";
}
void proportional_contracts(bool actual_gdi){
    config.proportional=true;config.mode=Mode::present;
    if(!actual_gdi){
        for(auto &m:config.metrics)m={10,10};
        config.blank={5,0};
        // The story and UI share one guest allocation. Reserve the UI
        // before the first dialogue, but don't draw a static UI row yet.
        auto &ui=at1_ui_text::detail::state;
        ui.mode=Mode::present;
        ui.configured=ui.proportional=cold_only=attempted=true;
        ui.targets.resize(1);ui.static_sources.emplace_back(0x700000,0);
        ui.static_blob_offsets.emplace_back(0,0);
        ui.blob=ui.targets[0].target={0x84,0x50,0};
        ui.blob.resize(32,0);
        std::string why;
        check(reserve_external_text_blob(ui.blob,ui.pool_offset,why),"UI reservation failed");
    }
    bind_guest();Cpu c{};entry(c);copy_parse(c);nochange(c,0x196014);
    auto geometry=[&](unsigned i){choose(c,i,target().ordinal);auto text=c.r[17].w[0]+64;st16(text+22,352);st16(text+24,352);st16(text+28,16);st16(text+174,100);st16(text+176,100);st32(text+4,0);st16(text+26,0);};
    for(unsigned i=0;i<5;++i){geometry(i);check(!text_event(c,0x13f2e8),"prop publication fallthrough");auto &s=slots[i];
        check(s.metric&&s.pointer==config.guest_blob+config.blob.size()+i*kLayoutStride&&ld8(c.r[17].w[0]+0x5e)==255,"prop owned slot publication");
        st32(c.r[17].w[0]+64,s.pointer);check(equal_guest(s.pointer,s.layout),"prop derived immutable generation bytes");}
    const auto warmed_allocations=kernel::allocations;
    auto others=Bytes(g_ram+slots[1].pointer,g_ram+slots[1].pointer+4*kLayoutStride);geometry(0);check(!text_event(c,0x13f2e8),"slot reuse");st32(c.r[17].w[0]+64,slots[0].pointer);
    check(std::equal(others.begin(),others.end(),g_ram+slots[1].pointer),"prop reuse rewrote other live ranks");
    check(kernel::allocations==warmed_allocations,"warm layout reuse keeps allocating guest storage");
    auto &s=slots[0];constexpr unsigned context=0x1600000;std::fill(g_ram+context,g_ram+context+64,0);st32(context+36,s.pointer+s.offsets[0]);st16(context+60,100);
    for(auto pc:{0x1321d4u,0x132cd8u}){baseline(c);c.r[15].sd[0]=352;if(pc==0x1321d4){c.r[17].w[0]=0xc3fbd8;c.r[16].w[0]=context;}else{c.r[16].w[0]=0xc3fbd8;c.r[29].w[0]=context;}
        auto saved=c;check(!text_event(c,pc),"prop metric seam fallthrough");saved.r[15].sd[0]=s.advances[0];check(!std::memcmp(&saved,&c,sizeof c),"prop metric callback altered other ABI");}
    geometry(0);st32(c.r[17].w[0]+64+4,1);nochange(c,0x13f2e8);check(!slots[0].metric,"unsupported alignment retained metric binding");
    choose(c,0,0);nochange(c,0x13f2e8);check(!slots[0].metric&&ld8(0xc3fb98+0x5e)==13,"unmatched original inherited proportional mode");
    if(!actual_gdi){
        // The EVD descriptor is live, with no pending slot or parser.
        auto &ui=at1_ui_text::detail::state;
        Hash digest;
        check(!checkpoint_identity(digest),"active dialogue admitted to a field quick save");
        for(unsigned i=0;i<5;++i)st16(0xc3fb98+480*i,0xffff);
        const auto address=config.guest_blob+ui.pool_offset;
        check(idle_pool(config.guest_blob) && equal_guest(address,ui.blob),"story did not copy the UI reservation");
        check(checkpoint_identity(digest),"idle translated field rejected before the first UI draw");
        check(!ui.base && !ui.targets[0].pointer,"capture published UI pointers");
        Hash probe;
        st8(address,ld8(address)^1);
        check(!checkpoint_identity(probe),"corrupt reserved UI bytes admitted");
        st8(address,ld8(address)^1);
        ui.blob.back()^=1;
        check(!checkpoint_identity(probe),"UI and story reservations disagree");
        ui.blob.back()^=1;
        ui.base=address+16;
        check(!checkpoint_identity(probe),"wrong published UI owner admitted");
        ui.base=0;
        ui.scopes.emplace_back();
        check(!checkpoint_identity(probe),"active UI scope admitted");
        ui.scopes.clear();
        const auto gen=active[0].generation;
        state::Writer image;checkpoint_state(image);
        const auto restore=[&]{
            state::Reader r(image.out.data(),image.out.size());
            checkpoint_state(r);r.require_end();
        };
        active={};config.guest_blob=0;ui.targets[0].pointer=0;
        const auto before=Bytes(g_ram,g_ram+kRamSize);
        restore();
        check(std::equal(before.begin(),before.end(),g_ram),"text adoption wrote guest bytes");
        check(active[0].used && active[0].generation>gen && ui.targets[0].pointer==address &&
              !slots[1].pointer,"restore lost EVD or retained stale layout");
        check(ui.base==address && checkpoint_identity(probe) && probe==digest,
              "publishing the restored UI changed the translation identity");
        geometry(0);
        check(!text_event(c,0x13f2e8) && slots[0].metric && kernel::allocations==warmed_allocations,
              "restored EVD did not republish a translated line in the retained heap");
        st32(array+20,ld32(array+20)+4);
        bool refused=false;
        try{restore();}catch(const std::runtime_error &){refused=true;}
        check(refused,"drifted restored descriptor admitted");
    }
    std::cout<<"proportional planner + dual advance ABI + five derived buffers/reuse PASS; real_gdi="<<actual_gdi<<"\n";
}
void runtime_record_remap(const char *elf_path,const char *evd_path){
    const auto elf=read_file(std::filesystem::u8path(elf_path),16<<20);
    config.font=Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558);
    Target t;t.event=893;t.ordinal=24;
    auto &source=config.events[t.event];
    source.evd=read_file(std::filesystem::u8path(evd_path),1<<20);
    parse_source(source);
    t.offset=source.records.at(t.ordinal).offset;t.source_length=source.records[t.ordinal].length;
    bind_source_span(t,source)=0;config.targets.push_back(t);
    const auto &remapped=source.records.at(1);
    check(remapped.h==std::array<std::uint32_t,5>{3,3,157,1,2},"retail remap witness changed");
    constexpr auto addr=array+24;
    bind_guest();config.mode=Mode::observe_only;
    st16(0x5745da,150);st16(0x5745de,248);
    Cpu c{};entry(c,t.event);copy_parse(c);
    // Initial parser publication must still match every operand exactly.
    st32(addr+8,255);st32(addr+12,0);nochange(c,0x196014);
    check(stats.source_matches==0,"remapped metadata accepted as original parser output");
    const auto parse=[&]{entry(c,t.event);copy_parse(c);nochange(c,0x196014);};
    const auto select=[&]{
        baseline(c);c.r[4].w[0]=array+t.ordinal*24;nochange(c,0x13f444);
        return selected.used;
    };
    parse();check(select(),"original descriptor not admitted");
    st32(addr+8,255);st32(addr+12,0);
    check(select() && stats.dialogues==2,"authored runtime remap discarded unaffected dialogue");
    st32(addr+8,59);st32(addr+12,2);
    check(select(),"authored inverse runtime remap discarded unaffected dialogue");
    st32(addr+8,255);st32(addr+12,0);
    check(select(),"live remap was not republished");
    st16(0x5745de,249);
    check(!select(),"stale actor-table proof accepted previous remap");
    st16(0x5745de,248);
    parse();st32(addr+8,254);
    check(!select(),"unrelated live actor value admitted");
    parse();st32(addr+12,3);
    check(!select(),"unrelated live portrait value admitted");
    parse();st32(addr+8,255);st32(addr+12,0);st32(addr+20,ld32(addr+20)+4);
    check(!select(),"unrelated text pointer admitted under authored remap");
    parse();st32(addr+8,255);st32(addr+12,0);st8(raw+8,ld8(raw+8)^1);
    check(!select(),"rewritten EVD bytes admitted under authored remap");
    std::cout<<"runtime EVD actor/portrait remap PASS; parser, text and mutable-form drift rejected\n";
}
int main(int argc,char **argv){try{
    check(argc>=2,"mode required");std::string mode=argv[1];
    if(mode=="record-remap"){
        check(argc==4,"record-remap ELF EVD");runtime_record_remap(argv[2],argv[3]);return 0;
    }
    if(mode=="glyph"){
        check(argc==8||argc==9,"glyph OUTDIR TTF FACE WEIGHT EM BASELINE [proportional]");std::array<Tile,66> tiles;std::set<Hash> hashes;
        NativeFontConfig font{std::filesystem::u8path(argv[3]),argv[4],std::stoi(argv[5]),std::stoi(argv[6]),std::stoi(argv[7])};
        font.proportional=argc==9;
        for(int i=0;i<66;++i){std::string error;if(!rasterize_russian(scalar(i),font,tiles[i],error))throw std::runtime_error(error);check(hashes.insert(hash(tiles[i].data(),tiles[i].size())).second,"distinct glyph tiles required");}
        Tile rejected;std::string error;check(!rasterize_russian(U'Ж'+0x1000,font,rejected,error),"unsupported scalar admitted");
        std::filesystem::path out(reinterpret_cast<const char8_t*>(argv[2]));std::ofstream rawtiles(out/"russian-66.tiles",std::ios::binary);
        for(auto &tile:tiles)rawtiles.write(reinterpret_cast<char*>(tile.data()),tile.size());
        constexpr unsigned w=11*28,h=6*28;Bytes pixels(w*h);
        for(unsigned i=0;i<66;++i)for(unsigned y=0;y<24;++y)for(unsigned x=0;x<24;++x){unsigned n=(tiles[i][y*12+x/2]>>((x%2)*4))&15;pixels[((i/11)*28+y+2)*w+(i%11)*28+x+2]=std::uint8_t(n*17);}
        std::ofstream pgm(out/"russian-66.pgm",std::ios::binary);pgm<<"P5\n"<<w<<" "<<h<<"\n255\n";pgm.write(reinterpret_cast<char*>(pixels.data()),pixels.size());
        for(int i=0;i<66;++i)std::cout<<std::hex<<unsigned(scalar(i))<<":"<<russian_cp932(scalar(i))<<"\n";
        std::cout<<"actual Windows GDI 66 nonzero distinct tiles PASS (no window)\n";return 0;
    }

    if(mode=="font-reject"){
        check(argc==7,"font-reject TTF FACE WEIGHT EM BASELINE");NativeFontConfig font{std::filesystem::u8path(argv[2]),argv[3],std::stoi(argv[4]),std::stoi(argv[5]),std::stoi(argv[6])};
        Tile tile;std::string why;check(!rasterize_russian(U'Й',font,tile,why),"invalid font metrics/face/weight admitted");std::cout<<"font refused: "<<why<<"\n";return 0;
    }
    if(mode=="contracts"||mode=="contracts-prop"){
        check(argc==4,"contracts ELF EVD");auto elf=read_file(std::filesystem::u8path(argv[2]),16<<20);config.font=Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558);
        Target t;t.event=1;t.ordinal=28;t.offset=2100;t.source_length=11;
        for(int i=0;i<30;++i){t.replacement.push_back(0x84);t.replacement.push_back(0x50);}t.replacement.push_back(0);load_fixture_source(t,argv[3]);validate_target(t,config.font);
        config.blob=t.replacement;config.blob.resize((config.blob.size()+31)&~15u);config.targets.push_back(std::move(t));layout_contracts();if(mode=="contracts-prop")proportional_contracts(false);else source_contracts(false);return 0;
    }
    if(mode=="multi"){
        check(argc==5,"multi PACKAGE ELF RPK");std::string error;
        check(retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),std::filesystem::u8path(argv[4]),Mode::observe_only,{},error),error.c_str());
        check(config.targets.size()==3,"multi target count");config.mode=Mode::present;bind_guest();Cpu c{};
        unsigned warmed_allocations=0;
        for(unsigned repeat=0;repeat<10;++repeat){const unsigned i=repeat%5;fixture_target=i%3;entry(c,target().event);copy_parse(c);nochange(c,0x196014);choose(c,i,target().ordinal);
            auto raw_before=Bytes(g_ram+raw,g_ram+raw+fixture_source().evd.size());check(!text_event(c,0x13f2e8),"multi hook must fall through");
            check(c.r[16].w[0]==config.guest_blob+target().blob_offset,"multi target pointer offset association");st32(c.r[17].w[0]+64,c.r[16].w[0]);
            check(std::equal(raw_before.begin(),raw_before.end(),g_ram+raw),"multi source mutated");
            if(repeat==4)warmed_allocations=kernel::allocations;}
        check(kernel::allocations==warmed_allocations,"warm source/slot reuse keeps allocating guest storage");entry(c,999);
        for(unsigned i=0;i<5;++i)check(ld32(0xc3fb98+i*480+64)==slots[i].pointer&&equal_guest(slots[i].pointer,config.targets[i%3].replacement),"multi generation/stack reuse invalidated old slot");
        std::cout<<"multi resources/targets + five slot immutable generation lifetime PASS; controlled heap boundary\n";return 0;
    }
    if(mode=="large-v4"){
        check(argc==5,"large-v4 PACKAGE ELF RPK");std::string error;
        const bool ok=retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),
                                std::filesystem::u8path(argv[4]),Mode::observe_only,{},error);
        check(ok,error.c_str());
        const auto count=config.targets.size();
        check(count>4097&&!config.targets[count-2].is_choice()&&config.targets.back().is_choice(),"expected late dialogue and choice fixtures");
        bind_guest();st32(0x18bdd0,0x27bdffb0);Cpu c{};
        fixture_target=count-2;entry(c,target().event);copy_parse(c);nochange(c,0x196014);
        choose(c,0,target().ordinal);nochange(c,0x13f2e8);
        check(stats.source_matches==1&&stats.dialogues==1&&kernel::allocations==0,"observe-only late dialogue must not allocate");

        config.mode=Mode::present; // controlled heap only; font/draw not exercised
        std::uint32_t offset{};const Bytes external{0x84,0x40,0};
        check(reserve_external_text_blob(external,offset,error),"pre-allocation UI range reservation");
        const auto pool_size=config.blob.size();const Bytes too_large(4u<<20,0);
        std::uint32_t refused{};
        check(!reserve_external_text_blob(too_large,refused,error)&&error=="shared immutable text pool capacity exceeded"&&
              config.blob.size()==pool_size,"oversized shared pool must refuse without mutation");

        choose(c,0,target().ordinal);const auto dialogue_pointer_offset=target().blob_offset;
        check(!text_event(c,0x13f2e8)&&c.r[16].w[0]==config.guest_blob+dialogue_pointer_offset&&equal_guest(c.r[16].w[0],target().replacement),"late dialogue lookup/publication");
        const auto dialogue_pointer=c.r[16].w[0];st32(0xc3fbd8,dialogue_pointer);
        check(external_text_address(offset,external.size())!=0,"published shared UI range unreadable");
        fixture_target=count-1;entry(c,target().event);copy_parse(c);nochange(c,0x196014);
        c.r[4].w[0]=desc;c.r[5].w[0]=target().group();
        check(!text_event(c,0x18bdd0),"choice hook must fall through");
        const auto p=ld32(desc+16+target().group()*40+target().option()*4);
        check(p==config.guest_blob+target().blob_offset&&equal_guest(p,target().replacement),"late choice lookup/publication");
        const auto published_allocations=kernel::allocations;
        entry(c,999);std::fill(g_ram+raw,g_ram+raw+fixture_source().evd.size(),0x55);
        check(kernel::allocations==published_allocations&&stats.substitutions==2&&ld32(0xc3fbd8)==dialogue_pointer&&
              equal_guest(config.guest_blob,config.blob),"event retirement changed allocation or published pool bytes");
        check(!reserve_external_text_blob(external,refused,error),"published pool accepted a new reservation");
        std::cout<<"large V4 dialogue/choice and immutable pool PASS; controlled heap boundary\n";return 0;
    }
    if(mode=="configured"||mode=="configured-prop"||mode=="reject"||mode=="empty"||mode=="font-missing"){
        check(argc==5||argc==10,"configured/reject PACKAGE ELF RPK [TTF FACE WEIGHT EM BASELINE]");std::string error;NativeFontConfig font;
        if(argc==10)font={std::filesystem::u8path(argv[5]),argv[6],std::stoi(argv[7]),std::stoi(argv[8]),std::stoi(argv[9])};
        font.proportional=mode=="configured-prop";
        bool ok=retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),std::filesystem::u8path(argv[4]),Mode::present,font,error);
        if(mode=="reject"||mode=="font-missing"){check(!ok,"bad config admitted");Cpu c{};nochange(c,0x131440);std::cout<<"config refused: "<<error<<"\n";return 0;}
        check(ok,error.c_str());
        if(mode=="empty"){check(config.targets.empty(),"empty target");Cpu c{};for(auto pc:{0x195d74u,0x196014u,0x13f444u,0x13f2e8u,0x131440u})nochange(c,pc);check(!state_requires_cold_boot(),"empty cold gate");std::cout<<"empty configured no-op PASS\n";return 0;}
        check(state_requires_cold_boot(),"startup/save/reset cold gate");if(mode=="configured-prop")proportional_contracts(true);else source_contracts(true);check(!configure({},std::span<const std::uint8_t>{},{},Mode::observe_only,{},error),"hot reconfigure admitted");return 0;
    }
    if(mode=="nemo-arrival"){
        check(argc==5,"nemo-arrival PACKAGE ELF RPK");std::string error;
        check(retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),
                        std::filesystem::u8path(argv[4]),Mode::observe_only,{},error),error.c_str());
        auto it=std::find_if(config.targets.begin(),config.targets.end(),[](const auto &t){return t.event==44&&t.ordinal==0;});
        check(it!=config.targets.end(),"canonical opening pack must contain Nemo arrival");
        fixture_target=it-config.targets.begin(); bind_guest(); Cpu c{};
        entry(c,44);copy_parse(c);nochange(c,0x196014);
        choose(c,0,0);nochange(c,0x13f2e8);
        config.mode=Mode::present;
        choose(c,0,0);c.r[30].w[0]+=4;nochange(c,0x13f2e8);
        check(stats.substitutions==0,"observe/wrong pointer unexpectedly substituted");
        for(unsigned i=0;i<2;++i){choose(c,i,0);check(!text_event(c,0x13f2e8),"retail writer must still run");}
        check(stats.substitutions==2,"expected two valid publications");std::cout<<"Nemo publication PASS\n";return 0;
    }
    if(mode=="story-edits"){
        check(argc==6,"story-edits PACKAGE ELF RPK EDITS");
        std::string error;
        const bool ready=retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),
                                   std::filesystem::u8path(argv[4]),Mode::observe_only,NativeFontConfig{},error,
                                   std::filesystem::u8path(argv[5]));
        if(!ready) {
            check(config.targets.empty()&&config.blob.empty(),"failed edit published partial text");
            std::cerr<<error<<'\n';
            return 2;
        }
        for(const auto &t:config.targets) {
            check(std::equal(t.replacement.begin(),t.replacement.end(),config.blob.begin()+t.blob_offset),
                  "editable target differs from immutable arena bytes");
            constexpr char hex[]="0123456789abcdef";
            std::cout<<t.id()<<'\t';
            for(const auto byte:t.replacement)std::cout<<hex[byte>>4]<<hex[byte&15];
            std::cout<<'\n';
        }
        return 0;
    }
    throw std::runtime_error("unknown mode");
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
