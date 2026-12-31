// Private full-opening payload gate: actual Windows GDI/backend and canonical
// production translation/UI/control code, without a game, HWND, SDL, GPU or GS.
// Reuse the established controlled RAM/heap boundary; unknown ABI edges throw.
#define main original_overlay_fixture_main
#include "native_text_overlay_test.cpp"
#undef main
#include "at1_name_text.hpp"
#include "at1_retail_elf.hpp"
#include "at1_resource_selection.hpp"
#include <map>
#include <chrono>

namespace {
constexpr std::uint32_t layout_text=0x1700000, ui_object=0x1701000;
struct LoadSegment {std::uint32_t off,va,size,mem;};
std::vector<LoadSegment> load_elf(const Bytes &elf) {
    check(elf.size()>=52&&elf[0]==0x7f&&elf[1]=='E'&&elf[2]=='L'&&elf[3]=='F'&&elf[4]==1&&elf[5]==1,"ELF32 LE");
    auto ph=word(elf,28);auto size=unsigned(elf[42])|(unsigned(elf[43])<<8);
    auto count=unsigned(elf[44])|(unsigned(elf[45])<<8);
    check(size==32&&count>0&&count<=64,"ELF program headers");
    std::fill(g_ram,g_ram+kRamSize,0);std::vector<LoadSegment> segments;
    for(unsigned i=0;i<count;++i){auto at=ph+i*size;if(word(elf,at)!=1)continue;
        LoadSegment s{word(elf,at+4),word(elf,at+8),word(elf,at+16),word(elf,at+20)};
        check(s.size<=s.mem&&std::uint64_t(s.off)+s.size<=elf.size()&&span(s.va,s.mem),"ELF PT_LOAD bounds");
        std::copy(elf.begin()+s.off,elf.begin()+s.off+s.size,g_ram+s.va);segments.push_back(s);
    }
    check(segments.size()==1,"SLPS program load count");
    const auto &load=segments.front();
    const ps2::RetailElf source(elf);
    const auto bytes=source.initialized();
    check(word(elf,24)==ps2::RetailElf::entry_point && load.va==ps2::RetailElf::guest_base &&
          load.mem==ps2::RetailElf::memory_size && bytes.size()==load.size &&
          bytes.data()==elf.data()+load.off && std::equal(bytes.begin(),bytes.end(),g_ram+load.va),
          "prelinked entry, initializers and zero tail match original program headers");
    return segments;
}
auto japanese_crystal_case(const Bytes &elf,const std::filesystem::path &manifest) {
    namespace selection=at1::resource_selection;
    const auto pack=selection::Pack::load(manifest);
    const auto source=pack.source(selection::Slot::crystal_help).path;
    check(!source.empty() && !pack.source(selection::Slot::text).replaced(),"standalone Japanese help");
    // The test executable has no AOT registration. Use the actual FontList and
    // an independent CP932 decoder for its pair-to-scalar table.
    std::vector<at1_ui_text::MenuCodepoint> pairs;
    for(unsigned at=0x545ef0;at<0x545ef0+4558;at+=2) {
        wchar_t ch{};
        if(MultiByteToWideChar(932,MB_ERR_INVALID_CHARS,reinterpret_cast<const char*>(elf.data()+at),2,&ch,1)==1)
            pairs.push_back({std::uint16_t(elf[at]*256+elf[at+1]),char32_t(ch)});
    }
    at1_ui_text::system_labels.pairs=pairs;
    const RetailElf retail(elf);
    const auto help=at1_ui_text::load_crystal_help(source,retail);
    check(help.size()==2,"Japanese pack coverage");
    const auto sample=std::filesystem::path("sample.lang");
    const auto edit=[&](const std::string &rows) {
        std::ofstream(sample)<<"AT1-CRYSTAL-HELP 1\n"<<rows;
        return at1_ui_text::load_crystal_help(sample,retail);
    };
    const auto alternate=edit("319 青\n");
    check(alternate.size()==1 && alternate[0].replacement!=help[0].replacement,"pack owns the wording");
    for(const auto bad:{"340 青\n","319 青\n319 赤\n","319 青|青|青|青\n","319 #\n","319青\n","70 青\n"}) {
        bool refused=false;
        try { edit(bad); } catch(const std::runtime_error &) { refused=true; }
        check(refused,"invalid crystal help accepted");
    }
    at1_ui_text::system_labels.pairs={};
    constexpr unsigned base=0x7056c8;
    auto description=[](unsigned index){return ld32(base+68*index+64);};
    const auto diamond=description(319),sphere=description(339);
    const auto stock=[&]{return std::equal(elf.begin()+0x1000,elf.begin()+0x1000+RetailElf::initialized_size,g_ram+0x100000);};
    at1_ui_text::present_crystal_help(at1_ui_text::load_crystal_help({},retail),elf,true);
    check(stock(),"original without pack");
    // Do not redirect a changed descriptor or overwrite a non-stock string.
    st16(base+68*319+12,3);
    st8(sphere,0);
    at1_ui_text::present_crystal_help(help,elf,true);
    check(!ld8(sphere)&&ld8(diamond+2)==elf[diamond+2-0xff000],"crystal source drift");
    load_elf(elf);
    at1_ui_text::present_crystal_help(help,elf,true);
    at1_ui_text::present_crystal_help(help,elf,false);
    check(stock(),"checkpoint keeps original crystal help");
    at1_ui_text::present_crystal_help(help,elf,true);
    for(auto i:{319u,339u}) {
        const auto p=description(i);
        std::printf("{\"case\":\"japanese_crystal\",\"index\":%u,\"hex\":\"",i);
        for(unsigned j=0;j<64 && ld8(p+j);++j)std::printf("%02x",unsigned(ld8(p+j)));
        std::puts("\"}");
    }
    return help;
}
std::uint32_t va_for(const std::vector<LoadSegment> &segments,std::uint32_t off,std::uint32_t size){
    unsigned hits=0;std::uint32_t va=0;
    for(const auto &s:segments)if(off>=s.off&&std::uint64_t(off)+size<=std::uint64_t(s.off)+s.size){++hits;va=s.va+off-s.off;}
    check(hits==1,"file offset must map to exactly one PT_LOAD");return va;
}
void geometry(std::uint32_t text){
    check(span(text,180),"geometry span");std::fill(g_ram+text,g_ram+text+180,0);
    st16(text+22,352);st16(text+24,368);st16(text+28,16);
    st16(text+174,100);st16(text+176,100);st8(text+30,13);
}
Bytes without_breaks(const Bytes &b,Grammar grammar){
    Bytes result;
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){result.insert(result.end(),b.begin()+i,b.begin()+i+2);i+=2;continue;}
        if(auto token=story_alternate(b,i,grammar)) {
            result.insert(result.end(),token.raw.begin(),token.raw.end());i+=token.raw.size();continue;
        }
        const auto token=at1_story_controls::parse(b,i,grammar);check(bool(token),"layout token admission");
        if(token.kind!=at1_story_controls::Kind::newline)result.insert(result.end(),b.begin()+i,b.begin()+i+token.consumed);
        i+=token.consumed;
    }
    result.push_back(0);return result;
}
struct LayoutResult {unsigned passed{},failed{},max_bytes{},max_lines{},cs_pairs{};std::map<std::string,unsigned> controls;};
LayoutResult all_layouts(){
    LayoutResult result;geometry(layout_text);
    for(const auto &t:config.targets){if(t.is_choice())continue;
        try{
            auto s=plan_layout(t,layout_text);
            check(s.metric&&s.d==352&&s.h==368&&s.v==16,"planner geometry drift");
            check(s.layout.back()==0&&s.layout.size()<=4096&&s.offsets.size()==s.advances.size(),"layout capacity/NUL/metric vectors");
            check(without_breaks(s.layout,t.grammar)==without_breaks(t.replacement,t.grammar),"planner changed retained editorial/control bytes beyond CR insertion");
            unsigned operations=0;
            for(std::size_t i=0;i+1<t.replacement.size();){
                if(t.replacement[i]>=128){++operations;i+=2;continue;}
                if(auto token=story_alternate(t.replacement,i,t.grammar)) {
                    ++result.controls[std::string(token.raw.begin(),token.raw.end())];i+=token.raw.size();continue;
                }
                auto token=at1_story_controls::parse(t.replacement,i,t.grammar);check(bool(token),"actual target control parse");
                std::string key(reinterpret_cast<const char*>(t.replacement.data()+i),token.consumed);++result.controls[key];
                if(token.kind==at1_story_controls::Kind::legacy_ascii){operations+=token.ordinary_pairs;result.cs_pairs+=token.ordinary_pairs;}
                i+=token.consumed;
            }
            check(s.offsets.size()==operations,"CS30/ordinary metric positions disagree");
            for(std::size_t i=0;i<s.offsets.size();++i){auto at=s.offsets[i];check(at+1<s.layout.size()&&(!i||at>s.offsets[i-1]),"layout metric position");
                const auto pair=unsigned(s.layout[at])*256+s.layout[at+1];
                // The flow preserves a trailing blank's source bytes but may
                // give it zero advance where it would exceed the right edge.
                check(s.advances[i]>0||pair==ascii_pair(0)||pair==0x8140,"visible layout glyph has zero advance");
                if(s.layout[at]<128)check((s.layout[at]=='C'&&s.layout[at+1]=='S')||(s.layout[at]=='3'&&s.layout[at+1]=='0'),"unexpected ordinary ASCII position");
                if(s.layout[at]<128)check(s.advances[i]==352,"CS30 must keep two native fallback advances");
            }
            result.max_bytes=std::max(result.max_bytes,unsigned(s.layout.size()));
            auto lines=preflight(s.layout,255,t.grammar,s.d)+1;result.max_lines=std::max(result.max_lines,lines);++result.passed;
        }catch(const std::exception &e){if(result.failed<10)std::cerr<<"LAYOUT_FAIL "<<t.id()<<" D=352 H=368 N=13 V=16 left gap=0 scale=100: "<<e.what()<<"\n";++result.failed;}
    }
    std::cout<<"{\"case\":\"all_dialogue_layouts\",\"passed\":"<<result.passed<<",\"failed\":"<<result.failed<<",\"D\":352,\"H\":368,\"N\":13,\"V\":16,\"max_layout_bytes\":"<<result.max_bytes<<",\"max_line_count\":"<<result.max_lines<<",\"CS30_native_fallback_positions\":"<<result.cs_pairs<<",\"controls\":{";
    bool first=true;for(auto &[name,n]:result.controls){std::cout<<(first?"":",")<<"\""<<name<<"\":"<<n;first=false;}std::cout<<"}}\n";return result;
}
void admit(Cpu &c,std::size_t index){
    fixture_target=index;
    // This is a fresh live controller/descriptor, not executable ELF bytes used
    // as its runtime owner flag. Original parser copy helpers retain VM/NULLs.
    std::fill(g_ram+desc,g_ram+desc+1111,0);
    entry(c,target().event);copy_parse(c);auto saved=c;
    check(!text_event(c,0x196014),"parser completion must fall through");
    check(!std::memcmp(&saved,&c,sizeof c),"parser completion CPU drift");
    check(std::any_of(active.begin(),active.end(),[&](const auto &a){return a.used&&a.event==target().event&&a.desc==desc;}),"actual EVD/descriptor admission failed");
}
bool ui_bound(Cpu &c,const Target &t){
    geometry(ui_object);st32(ui_object,raw+t.offset);baseline(c);c.r[4].w[0]=ui_object;
    return at1_ui_text::wants_buffer(c,0x132af0);
}
void shared_ui_case(Cpu &c,const Bytes &package,const std::vector<LoadSegment> &segments,unsigned expected_rows){
    check(word(package,40)==expected_rows,"UI row count");auto off=word(package,44),ns=word(package,48),nt=word(package,52);
    check(word(package,56)==0,"first direct UI fixture");auto source=va_for(segments,off,ns);
    geometry(ui_object);st32(ui_object,source);baseline(c);c.r[4].w[0]=ui_object;
    auto before=Bytes(g_ram+ui_object,g_ram+ui_object+180);auto regs=c;
    check(at1_ui_text::wants_buffer(c,0x132af0),"actual UI source not identified");
    check(!ps2::at1_ui_text::observe(c,0x132af0),"UI measure entry fallthrough");
    check(!std::memcmp(&regs,&c,sizeof c),"UI measure entry CPU drift");auto translated=ld32(ui_object);
    check(translated>=config.guest_blob&&translated+nt<=config.guest_blob+config.blob.size(),"UI allocated outside shared pool");
    check(equal_guest(translated,Bytes(package.begin()+60+ns,package.begin()+60+ns+nt)),"actual retained UI bytes not published");
    st32(ui_object,source);check(std::equal(before.begin(),before.end(),g_ram+ui_object),"UI changed native style/count fields");st32(ui_object,translated);
    const auto published_allocations=kernel::allocations;
    c.r[29].w[0]-=2176;c.r[16].w[0]=ui_object;check(!ps2::at1_ui_text::observe(c,0x132e34),"UI measure exit fallthrough");
    check(ld32(ui_object)==source&&kernel::allocations==published_allocations,"UI scope exit changed source or allocated storage");
    std::cout<<"{\"case\":\"actual_ui_shared_pool_scope\",\"direct_rows_exercised\":1,\"admitted_rows\":"<<expected_rows
             <<",\"deferred_templates\":"<<at1_ui_text::counters().deferred_templates<<",\"allocations\":"<<kernel::allocations<<",\"source_va\":"<<source<<"}\n";
}
// Current campaign admission, independent of the historical opening's layout
// and choice coverage. Count the bytes actually passed to the guest allocator,
// including the proportional Help, flow and dialogue scratch ranges.
void campaign_pool_case(Cpu &c,const Bytes &wire,const std::vector<LoadSegment> &segments,
                        unsigned expected_rows,std::size_t story_bytes,std::size_t name_bytes){
    namespace u=ps2::at1_ui_text;
    namespace d=ps2::at1_ui_text::detail;
    const auto &s=d::state;
    check(word(wire,40)==expected_rows && s.targets.size()==expected_rows &&
          s.static_sources.size()==expected_rows,"complete campaign static row admission");
    check(config.external_ranges.size()==1,"campaign UI reservation");
    const auto [ui_offset,ui_size]=config.external_ranges[0];
    check(ui_offset==story_bytes && ui_size==s.blob.size() && config.blob.size()>=ui_offset+ui_size,
          "campaign pool ranges overlap or omit a reservation");
    constexpr auto budget=4u<<20;
    const auto derived=5*kLayoutStride;
    const auto total=config.blob.size()+derived;
    check(total<=budget && !(total&15),"combined pool must fit before publication");
    const auto remaining=budget-total;
    // The append contract adds at least 16 bytes of aligned trailing space.
    // Probe the first nonempty request that cannot fit, using the real story
    // and UI consumption, before the one-shot allocation seals the pool.
    const Bytes refused(remaining>=16?remaining-15:1,0);
    const auto before=config.blob;
    const auto ranges_before=config.external_ranges;
    std::uint32_t refused_offset=1;
    std::string refusal;
    check(!reserve_external_text_blob(refused,refused_offset,refusal) &&
          refusal=="shared immutable text pool capacity exceeded" && !refused_offset &&
          config.blob==before && config.external_ranges==ranges_before && !config.guest_blob,
          "combined pool overflow must refuse before any mutation");
    fixture_target=std::size_t(std::find_if(config.targets.begin(),config.targets.end(),
        [](const auto &t){return !t.is_choice();})-config.targets.begin());
    check(fixture_target<config.targets.size(),"campaign requires a real dialogue source");
    admit(c,fixture_target);
    std::string why;
    if(!ensure_external_text_blob(c,0x13f2e8,why))throw std::runtime_error(why);
    check(kernel::allocations==1 && config.guest_blob && equal_guest(config.guest_blob,config.blob),
          "combined immutable pool was not copied in one allocation");
    const auto base=config.guest_blob+ui_offset;
    check(external_text_address(ui_offset,ui_size)==base,"UI range not in shared pool");
    if(!u::publish(base,why))throw std::runtime_error(why);
    std::size_t pos=44,static_bytes=0,direct=0,templates=0;
    for(unsigned i=0;i<expected_rows;++i){
        const auto off=word(wire,pos),ns=word(wire,pos+4),nt=word(wire,pos+8),flags=word(wire,pos+12);
        pos+=16;
        check(pos+ns+nt<=wire.size(),"UI wire row bounds");
        const auto source=va_for(segments,off,ns);
        const auto original=std::span(wire).subspan(pos,ns);
        const auto target=std::span(wire).subspan(pos+ns,nt);
        pos+=ns+nt;
        const auto &t=s.targets[i];
        Bytes expected(target.begin(),target.end());
        // Interpret the wire-only join hint at glyph boundaries.
        for(std::size_t j=0;j+1<expected.size();j+=expected[j]>=128?2:1)
            if(expected[j]==0xf0 && expected[j+1]==0xa2)expected[j+1]=0x40;
        if(at1_text::save_console_wordmark_source(source)){
            const auto art=at1_text::save_console_wordmark;
            const auto at=std::search(expected.begin(),expected.end(),art.begin(),art.end());
            check(at!=expected.end(),"source-bound save status lacks its wire wordmark");
            expected.erase(at,at+art.size());
        }
        check(t.source==source && t.format==flags && std::ranges::equal(t.original,original) &&
              t.target==expected && d::find_source(source)==i,"campaign row identity, bytes or index drift");
        if(flags){check(!t.pointer,"template entered static guest pointer index");++templates;continue;}
        check(t.blob_offset==static_bytes && t.pointer==base+static_bytes &&
              equal_guest(t.pointer,expected),"campaign direct row guest readback");
        ++direct;
        static_bytes=(static_bytes+expected.size()+31)&~std::size_t(15);
    }
    check(pos==wire.size() && direct==s.static_blob_offsets.size() &&
          templates==u::counters().deferred_templates,"campaign row EOF or template accounting");
    const auto flow_bytes=d::flow_slots*d::flow_stride;
    check(s.flow_offset && s.flow_offset>=static_bytes && s.flow_offset+flow_bytes==ui_size,
          "campaign silently lost proportional flow scratch");
    const auto help_bytes=s.flow_offset-static_bytes;
    for(const auto &page:s.help_pages)
        check(page.blob_offset>=static_bytes && page.blob_offset+page.layout.bytes.size()<=s.flow_offset &&
              page.pointer==base+page.blob_offset && equal_guest(page.pointer,page.layout.bytes),
              "campaign Help layout escaped its immutable range");
    const auto padding=config.blob.size()-story_bytes-ui_size-name_bytes;
    check(config.blob.size()+derived==total && kernel::last_allocation_size==total,
          "guest text budget or allocator request drift");
    std::cout<<"{\"case\":\"campaign_shared_pool\",\"ui_rows\":"<<expected_rows
             <<",\"direct_rows\":"<<direct<<",\"templates\":"<<templates
             <<",\"story_bytes\":"<<story_bytes<<",\"static_ui_bytes\":"<<static_bytes
             <<",\"help_bytes\":"<<help_bytes<<",\"flow_bytes\":"<<flow_bytes
             <<",\"name_bytes\":"<<name_bytes<<",\"alignment_bytes\":"<<padding
             <<",\"dialogue_scratch_bytes\":"<<derived<<",\"allocated_bytes\":"<<total
             <<",\"remaining_bytes\":"<<budget-total<<",\"heap_allocations\":"<<kernel::allocations
             <<",\"all_ui_rows_read_back\":true,\"budget_refusal_without_mutation\":true,\"controlled_heap\":true}\n";
}
void choice_cases(Cpu &c,unsigned expected_choices){
    std::map<unsigned,std::vector<std::size_t>> events;
    for(std::size_t i=0;i<config.targets.size();++i)if(config.targets[i].is_choice())events[config.targets[i].event].push_back(i);
    unsigned labels=0,groups=0,scopes=0,reloads=0;std::set<std::string> unique;
    for(auto &[event,indices]:events){
        auto dialogue=std::find_if(config.targets.begin(),config.targets.end(),[&](const auto &t){return t.event==event&&!t.is_choice();});
        // Some retained events contain only choices; their authenticated EVD
        // still supplies the real parser/VM/choice descriptor. The pool was
        // already allocated through a separate admitted dialogue seam.
        auto di=dialogue==config.targets.end()?indices.front():std::size_t(dialogue-config.targets.begin());
        unsigned warmed_allocations=0;
        for(unsigned pass=0;pass<2;++pass){
            admit(c,di);auto current=std::find_if(active.begin(),active.end(),[](const auto &a){return a.used&&a.desc==desc;});auto gen=current->generation;
            std::set<unsigned> seen_groups;
            // Wrong selection group and the live native owner flag must not
            // expose pointers. The fixture heap has already been allocated at
            // the admitted dialogue seam; 18bdd0 never requests another block.
            baseline(c);c.r[4].w[0]=desc;c.r[5].w[0]=20;nochange(c,0x18bdd0);
            c.r[5].w[0]=config.targets[indices.front()].group();st8(desc+1110,1);nochange(c,0x18bdd0);st8(desc+1110,0);
            auto before=Bytes(g_ram,g_ram+kRamSize);auto expected=before;auto regs=c;auto bindings=at1_ui_text::counters().external_bindings;
            for(auto index:indices){const auto &t=config.targets[index];auto at=desc+16+t.group()*40+t.option()*4;auto pointer=config.guest_blob+t.blob_offset;
                check(ld32(at)==raw+t.offset,"source choice table order/provenance");
                for(unsigned b=0;b<4;++b)expected[at+b]=std::uint8_t(pointer>>(b*8));seen_groups.insert(t.group());
            }
            check(!text_event(c,0x18bdd0),"choice hook must preserve native execution");
            check(!std::memcmp(&regs,&c,sizeof c),"choice hook changed native registers/results");
            check(std::equal(expected.begin(),expected.end(),g_ram),"choice publication changed source EVD/VM/counts/NULLs/other RAM beyond proven pointers");
            check(at1_ui_text::counters().external_bindings-bindings==indices.size(),"choice bridge binding count");
            check(descriptor(*current,config.events.at(event)),"source/translated descriptor validation");
            for(auto index:indices){const auto &t=config.targets[index];auto pointer=config.guest_blob+t.blob_offset;
                check(ld32(desc+16+t.group()*40+t.option()*4)==pointer&&equal_guest(pointer,t.replacement),"choice label wrong owned pointer/bytes");
                check(ui_bound(c,t),"source-generation UI choice binding missing");unique.insert(t.id());
            }
            // The optional UI bridge actually resolves one source-bound choice
            // at each event, then restores the original pointer on scope exit.
            const auto &sample=config.targets[indices.front()];check(ui_bound(c,sample),"choice source binding");
            check(!ps2::at1_ui_text::observe(c,0x132af0),"choice measure entry fallthrough");
            check(ld32(ui_object)==config.guest_blob+sample.blob_offset,"choice source scope did not publish owned label");
            c.r[29].w[0]-=2176;c.r[16].w[0]=ui_object;check(!ps2::at1_ui_text::observe(c,0x132e34),"choice measure return fallthrough");
            check(ld32(ui_object)==raw+sample.offset,"choice scope did not restore source pointer");++scopes;
            // Repeated native selector entry is idempotent and keeps NULLs,
            // order, ordinal and outcome registers completely native-owned.
            baseline(c);c.r[4].w[0]=desc;c.r[5].w[0]=sample.group();nochange(c,0x18bdd0);
            fixture_target=di;entry(c,event); // source reload revokes BEFORE reuse
            check(!std::any_of(active.begin(),active.end(),[&](const auto &a){return a.used&&a.generation==gen;}),"old source generation survived reload");
            for(auto index:indices)check(!ui_bound(c,config.targets[index]),"revoked source generation retained UI binding");
            baseline(c);c.r[4].w[0]=desc;c.r[5].w[0]=sample.group();nochange(c,0x18bdd0);++reloads;
            if(pass==0){labels+=unsigned(indices.size());groups+=unsigned(seen_groups.size());warmed_allocations=kernel::allocations;}
            else check(kernel::allocations==warmed_allocations,"repeated choice publication keeps allocating guest storage");
        }
    }
    check(labels==expected_choices&&unique.size()==expected_choices,"full choice coverage");
    std::cout<<"{\"case\":\"source_bound_choice_publication\",\"unique_labels\":"<<unique.size()<<",\"events\":"<<events.size()<<",\"groups\":"<<groups<<",\"publication_passes\":"<<events.size()*2<<",\"ui_scopes\":"<<scopes<<",\"reload_revocations\":"<<reloads<<",\"wrong_group_and_owner_flag_refused\":true,\"source_vm_counts_null_order_unchanged\":true,\"native_result_registers_unchanged\":true,\"native_outcomes_executed\":false,\"heap_allocations\":"<<kernel::allocations<<"}\n";
}
}
int main(int argc,char **argv){try{
    check(argc>=7,"MODE PACKAGE UI ELF RPK TTF [DIALOGUES CHOICES UI_ROWS [UI_TEMPLATES [JP_PACK]]]");std::string mode=argv[1],why;
    const bool campaign=mode=="campaign"||mode=="campaign-pool";
    check(mode=="campaign-pool"?argc==12:campaign?(argc==10||argc==11):argc==7,"campaign mode requires the expected row counts");
    const unsigned dialogues=campaign?std::stoul(argv[7]):1256;
    const unsigned choices=campaign?std::stoul(argv[8]):148;
    const unsigned ui_rows=campaign?std::stoul(argv[9]):264;
    const unsigned ui_templates=argc>=11?std::stoul(argv[10]):1;
    NativeFontConfig font{std::filesystem::u8path(argv[6]),"Rounded Mplus 1c Medium",500,20,19};font.proportional=true;
    const auto configure_start=std::chrono::steady_clock::now();
    const bool admitted=retail_story_fixture::configure(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[4]),
                                                       std::filesystem::u8path(argv[5]),Mode::present,font,why);
    const double configure_seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-configure_start).count();
    if(mode=="reject-checksum"){
        check(!admitted&&why=="package checksum drift"&&config.targets.empty()&&kernel::allocations==0,"checksum refusal contract");
        std::cout<<"{\"case\":\"checksum_refused\",\"pass\":true}\n";return 0;
    }
    check(mode=="full"||campaign, "unknown mode");check(admitted,why.c_str());
    auto elf=read_file(std::filesystem::u8path(argv[4]),16u<<20);
    std::vector<at1_ui_text::CrystalHelp> help;
    if(mode=="campaign-pool") {load_elf(elf);help=japanese_crystal_case(elf,std::filesystem::u8path(argv[11]));}
    auto segments=load_elf(elf);Cpu c{};baseline(c);
    check(guest_binding(c)&&equal_guest(0x644ef0,config.font),"actual ELF guest binding");
    check(config.targets.size()==std::size_t(dialogues)+choices&&config.proportional&&config.virtual_ascii,"full story target/provider admission");
    auto ui=read_file(std::filesystem::u8path(argv[3]),32u<<20);auto story_bytes=config.blob.size();
    if(!at1_ui_text::configure(std::filesystem::u8path(argv[3]),elf,Mode::present,font,why))throw std::runtime_error(why);
    check(config.external_ranges.size()==1&&config.external_ranges[0].first==story_bytes,"UI did not reserve the shared pool");
    const auto before_names=config.blob.size();
    if (campaign) {
        if (!at1_name_text::configure(std::filesystem::u8path(argv[3]),elf,Mode::present,font,why,true))
            throw std::runtime_error("name bootstrap: "+why);
        check(at1_name_text::state_requires_cold_boot() && config.external_ranges.size()==1 &&
              config.blob.size()==before_names,"campaign names must reuse admitted UI rows");
        std::cout<<"{\"case\":\"campaign_name_bootstrap\",\"ui_rows\":"<<ui_rows
                 <<",\"shared_ui_ranges\":1}\n";
    }
    const auto glyphs=at1_ui_text::required_glyphs();
    // Printable ASCII, 66 Cyrillic letters, plus the two private punctuation glyphs.
    check(glyphs.size()==163&&std::find(glyphs.begin(),glyphs.end(),U'…')!=glyphs.end()&&
          std::find(glyphs.begin(),glyphs.end(),U'№')!=glyphs.end(),"UI prewarm glyph domain drift");
    check(at1_ui_text::counters().deferred_templates==ui_templates&&state_requires_cold_boot(),"UI deferred template/cold gate");
    if(mode=="campaign-pool"){
        // All admitted rows must still match their original Japanese sources.
        at1_ui_text::present_crystal_help(help,elf,true);
        campaign_pool_case(c,ui,segments,ui_rows,story_bytes,config.blob.size()-before_names);
        return 0;
    }
    auto layouts=all_layouts();
    // Source-bound image guard is observed on an ACTUAL IM target after the
    // canonical table/descriptors were loaded from ELF PT_LOAD, never invented.
    auto im=std::find_if(config.targets.begin(),config.targets.end(),[](const auto &t){return !t.is_choice()&&std::search(t.replacement.begin(),t.replacement.end(),std::begin("IM00"),std::end("IM00")-1)!=t.replacement.end();});
    check(im!=config.targets.end(),"actual IM00 target absent");auto saved=ld32(0x58dfc8);st32(0x58dfc8,saved^4);bool refused=false;
    try{plan_layout(*im,layout_text);}catch(...){refused=true;}st32(0x58dfc8,saved);check(refused,"image descriptor drift admitted");
    fixture_target=std::size_t(std::find_if(config.targets.begin(),config.targets.end(),[](const auto &t){return !t.is_choice();})-config.targets.begin());
    admit(c,fixture_target);choose(c,0,target().ordinal);geometry(c.r[17].w[0]+64);auto source_before=Bytes(g_ram+raw,g_ram+raw+fixture_source().evd.size());
    check(!text_event(c,0x13f2e8)&&config.guest_blob&&slots[0].metric,"actual dialogue allocation/publication refused");
    check(c.r[16].w[0]==slots[0].pointer&&equal_guest(slots[0].pointer,slots[0].layout),"translated dialogue bytes and ownership");
    check(std::equal(source_before.begin(),source_before.end(),g_ram+raw),"dialogue publication altered source");
    check(equal_guest(config.guest_blob,config.blob),"canonical immutable combined blob");
    auto [offset,size]=config.external_ranges[0];check(external_text_address(offset,size)==config.guest_blob+offset,"shared UI range resolution");
    shared_ui_case(c,ui,segments,ui_rows);choice_cases(c,choices);
    // CS30 is not an owned glyph: the original native fallback remains active.
    constexpr unsigned input=0x1702000;st8(input,'C');st8(input+1,'S');st8(input+2,'3');st8(input+3,'0');
    baseline(c);c.r[4].w[0]=input;nochange(c,0x131440);c.r[4].w[0]=input+2;nochange(c,0x131440);
    std::cout<<"{\"case\":\"full_package_admission\",\"targets\":"<<config.targets.size()<<",\"dialogues\":"<<dialogues<<",\"choices\":"<<choices<<",\"ui_rows\":"<<ui_rows<<",\"owned_font_glyphs\":"<<glyphs.size()<<",\"ELF_PT_LOAD_segments\":"<<segments.size()<<",\"pool_bytes\":"<<config.blob.size()<<",\"heap_allocations\":"<<kernel::allocations<<",\"core_configure_seconds\":"<<configure_seconds<<",\"CS30_not_rasterized\":true,\"layouts_pass\":"<<(layouts.failed==0?"true":"false")<<",\"no_window\":true,\"game_booted\":false,\"dynamic_game_geometry_or_GS_verified\":false}\n";
    check(layouts.passed==dialogues&&layouts.failed==0,"full story standard narrow layout gate failed; see LAYOUT_FAIL IDs above");
    check(!ps2::at1_text::configure({},std::span<const std::uint8_t>(elf),{},Mode::present,font,why),"hot core reconfigure admitted");
    check(why=="configure is cold-boot/process-once; hot toggle refused","hot core refusal reason");
    check(!at1_ui_text::configure({},elf,Mode::present,font,why),"hot UI reconfigure admitted");
    std::cout<<(campaign?"CAMPAIGN_NATIVE_WINDOWS_GATE":"FULL_OPENING_NATIVE_WINDOWS_GATE")<<" PASS; actual canonical core/font/UI/story controls; controlled RAM/heap/parser boundary, not game or native outcome execution\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
