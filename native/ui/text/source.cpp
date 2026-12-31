#include "internal.hpp"
#include "help_art.hpp"
#include "../../at1_retail_elf.hpp"
#include "../../at1_story_controls.hpp"
#include "../../at1_text_heap.hpp"
#include "../../at1_utf8.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace ps2::at1_ui_text::detail {
constexpr unsigned max_external_slots=4096;
void require(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
bool span(std::uint32_t p, std::size_t n) { return p >= 0x100000 && n <= kRamSize && p <= kRamSize-n; }
bool equal(std::uint32_t p, std::span<const std::uint8_t> b) {
    return span(p,b.size()) && std::equal(b.begin(),b.end(),ram_access_range(p,b.size()));
}
bool equal_owned(ram_revision::Proof &proof,std::uint32_t p,std::span<const std::uint8_t> b) {
    return span(p,b.size()) && proof.check(p,b.size(),[&]{return equal(p,b);});
}
bool equal_token(std::uint32_t start,std::uint32_t current,std::span<const std::uint8_t> b) {
    return current>=start && std::uint64_t(current-start)+2<=b.size() &&
        span(current,2) && ld8(current)==b[current-start] && ld8(current+1)==b[current-start+1];
}
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t p) {
    require(p<=b.size() && b.size()-p>=4,"truncated UI/ELF word");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
Bytes read(const std::filesystem::path &p, std::size_t limit) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open UI/ELF");
    auto n=f.tellg();require(n>=0 && std::uint64_t(n)<=limit,"UI/ELF file size bound");
    Bytes b(static_cast<std::size_t>(n));f.seekg(0);f.read(reinterpret_cast<char*>(b.data()),n);
    require(bool(f),"truncated UI/ELF file");return b;
}
bool original_pair(std::uint16_t p) {
    return state.original_glyphs.test(p);
}
std::uint32_t object(const Cpu &c,std::uint32_t pc) {return c.r[pc==0x132af0?4:5].w[0];}
std::size_t indexed_row(const std::vector<IndexedRow> &index,std::uint32_t key) {
    const auto it=std::lower_bound(index.begin(),index.end(),key,
        [](const auto &entry,std::uint32_t value){return entry.first<value;});
    return it!=index.end() && it->first==key?it->second:state.targets.size();
}
std::size_t find_source(std::uint32_t p) {
    const auto row=indexed_row(state.static_sources,p);
    if(row!=state.targets.size()) {
        const auto &t=state.targets[row];
        if(t.live && equal(p,t.original))return row;
    }
    if(const auto it=state.external_ranges.find(p);it!=state.external_ranges.end()) {
        const auto &t=state.targets[it->second];
        if(t.live && t.source==p && equal(p,t.original))return it->second;
    }
    return state.targets.size();
}
bool admission(const Target &t,std::uint32_t o) {
    const auto n=ld8(o+30);const auto d=ld16(o+22);if(!n||!d)return false;
    std::uint64_t columns=t.ordinary.size(),width=columns*(std::uint64_t(d)+ld16(o+26));
    unsigned breaks=0;
    constexpr std::uint32_t icons[]={0x413430,0x413458,0x413480,0x4134a8,0x4134d0,0x4134f8,0x413520,0x4144b0,0x4144c4,0x4144d8};
    auto digit=[](char c)->unsigned {return c<='9'?c-'0':(c>='a'?c-'a'+10:c-'A'+10);};
    for(auto &tag:t.controls) {
        if(tag=="CR"){++breaks;continue;}
        if(tag.starts_with('#')) {
            const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(tag.c_str()),tag.size()+1);
            const auto token=at1_story_controls::parse_alternate_font(bytes,0);
            const auto metric=at1_story_controls::measure_alternate_font(token,ld16(o+174),d);
            if(!metric || token.raw.size()!=tag.size())return false;
            columns+=metric->columns;width+=metric->advance_fixed;continue;
        }
        if(tag.size()!=4)return false;
        const auto value=digit(tag[2])*16+digit(tag[3]);
        if(tag.starts_with("SP")){width+=value;continue;}
        // The direct Help/Green Magic page uses the same 20×22 glyph-sized
        // controllers as the original story tutorial (IM22/IM23).
        const auto desc=value<std::size(icons)?icons[value]:value==0x22?0x413548u:value==0x23?0x413570u:0;
        if(!tag.starts_with("IM") || !desc || ld32(0x58dfc8+value*4)!=desc)return false;
        auto w=static_cast<std::int16_t>(ld16(desc+10));
        auto h=static_cast<std::int16_t>(ld16(desc+12));
        if(w<=0||h<=0||w>4096||h>4096)return false;
        if(value>=std::size(icons)&&(w!=20||h!=22))return false;
        auto fixed=std::uint32_t(w)*16;columns+=fixed/d;width+=fixed+ld16(o+26);
    }
    // IM contributes floor(iconWidth/D) columns, NOT one ordinary glyph. SP
    // contributes fixed pen units only; native dispatch owns both operations.
    return columns/n+breaks<20 && width<=65535;
}
bool binding() {
    return ld32(0x132af0)==0x27bdf780 && ld32(0x13233c)==0x27bdf790 &&
           ld32(0x58de80)==0x644ef0 && equal_owned(state.font_proof,0x644ef0,state.font);
}
bool ensure_published(Cpu &c,std::uint32_t pc) {
    std::string why;
    if(!at1_text::ensure_external_text_blob(c,pc,why)){++stats.refusals;return false;}
    const auto base=at1_text::external_text_address(state.pool_offset,state.blob.size());
    require(publish(base,why),why.c_str());
    return true;
}

// Save/Load share one two-field row in each of the retail carousel lists.
// Measure in card-local coordinates: the selected slot is drawn flat by
// 119060 while its neighbours go through the perspective/fog transform.
namespace {
constexpr unsigned save_call=0x12d638, save_glyph_call=0x12c320;
constexpr unsigned descriptor_size=48, time_source=0x94d2d8, area_table=0x844418, area_count=770;
constexpr unsigned row_height=18, field_gap=12, two_line_cell=row_height/2;
struct SaveField { unsigned width{}, source{}; };
SaveField save_field(unsigned widget) {
    const bool location=widget==0x42b190 || widget==0x42b760;
    const bool time=widget==0x42b1c0 || widget==0x42b790;
    if ((!location&&!time) || ld16(widget+12)!=15 || ld16(widget+8)!=0 ||
        ld32(save_call)!=0x0c04b0a9 || ld32(0x985834)!=0x12d4d8) return {};
    const auto next=widget+descriptor_size, source=ld32(widget+24);
    if (location ? ld16(next+12)!=15 || ld32(next+24)!=time_source
                 : source!=time_source || ld16(next+12)!=20 || ld16(next+8)!=0) return {};
    const int left=static_cast<int>(static_cast<std::int16_t>(ld16(widget+4)));
    int right=static_cast<int>(static_cast<std::int16_t>(ld16(next+4)));
    if(time) {
        // The widget table sends type 20 to 12d67c. The delay slot at
        // 12d708 subtracts the FULL width returned by 11955c. Only type
        // 21 (12d70c) halves it. Leave the actual timer sprites untouched.
        const auto atlas=ld32(next);
        if(atlas!=0x40ce90 || ld32(0xa76ec8)!=0x00006425 ||
           ld32(0x985848)!=0x12d67c || ld32(0x12d708)!=0x02028023) return {};
        auto value=ld32(next+16);
        if(value>0x7fffffffu)return {};
        unsigned pixels=0;
        do {
            const auto digit=ld16(atlas+20*(value%10)+10);
            if(!digit || digit>24)return {};
            pixels+=digit;value/=10;
        } while(value);
        right-=int(pixels);
    }
    const int width=right-left-int(field_gap);
    if(width<=0 || width>202)return {};
    return {unsigned(width),source};
}
bool stock_save_source(unsigned source) {
    if(source==time_source || source==0x94d3c0)return true;
    for(unsigned i=0;i<area_count;++i)if(ld32(area_table+i*4)==source)return true;
    return false;
}
unsigned stock_save_glyphs(unsigned source) {
    // The pinned area lookup admits only 770 entries. Never read arbitrary
    // strings or modify other Type-15 consumers, including on a JP boot.
    if(source!=time_source && source!=0x94d3c0 && (source<0xa1a788 || source>0xa1bd48 || (source&7)))return 0;
    for(unsigned n=0;n<64;++n) {
        if(!RetailElf::contains_initialized(source+n*2,2))return 0;
        const auto lead=ld8(source+n*2), trail=ld8(source+n*2+1);
        if(!lead)return n;
        if(!((lead>=0x81&&lead<=0x9f)||(lead>=0xe0&&lead<=0xfc)) ||
           !((trail>=0x40&&trail<=0x7e)||(trail>=0x80&&trail<=0xfc)))return 0;
    }
    return 0;
}
struct SaveFit {
    unsigned cell{},split{};
    // Native advances are in 24ths of the square cell. Keep a prefix for
    // absolute positioning across preemption and fractional pen movement.
    std::array<std::uint16_t,256> pen{};
    unsigned source{},requested{},width{},count{};
};
// Only the last immutable translated run is reusable. The fitting decisions
// depend on the cold font, caption bytes, field aperture and requested size.
SaveFit save_fit;
const SaveFit &fit_save_field(unsigned source,unsigned glyphs,unsigned cell,unsigned width,bool translated) {
    auto &fit=save_fit;
    const bool proportional=translated && state.proportional;
    if(proportional && fit.source==source && fit.count==glyphs &&
       fit.requested==cell && fit.width==width)return fit;
    fit.source=0;fit.cell=fit.split=0;
    if(!glyphs || glyphs>=fit.pen.size() || !cell || cell>24 || !span(source,2*glyphs+1))return fit;
    const auto *bytes=ram_access_range(source,2*glyphs+1);
    const auto pair=[&](unsigned i){return std::uint16_t(bytes[2*i]*256u+bytes[2*i+1]);};
    for(unsigned i=0;i<glyphs;++i) {
        const auto metric=proportional?glyph_metric(pair(i)):state.metrics.end();
        const unsigned advance=metric!=state.metrics.end()?unsigned(metric->second.advance):24u;
        fit.pen[i+1]=std::uint16_t(fit.pen[i]+advance);
    }
    // Reserve the entire last quad of each line, including its side bearing.
    const auto extent=[&](unsigned start,unsigned end){return fit.pen[end-1]-fit.pen[start]+24u;};
    fit.cell=std::min({cell,row_height,24*width/extent(0,glyphs)});
    if(fit.cell<two_line_cell && glyphs>1) {
        // Prefer complete words and then the most balanced lines at the best
        // size. A tie with a single line never justifies a second line.
        const auto single=fit.cell;
        bool word=false;
        unsigned best=~0u;
        for(unsigned i=1;i<glyphs;++i) {
            const unsigned longer=std::max(extent(0,i),extent(i,glyphs));
            const unsigned size=std::min({cell,two_line_cell,24*width/longer});
            if(size<=single || size<fit.cell)continue;
            const bool space=pair(i-1)==0x8140 || pair(i-1)==at1_text::translated_glyph_cp932(U' ');
            if(size==fit.cell && (space<word || (space==word && longer>=best)))continue;
            fit.cell=size;fit.split=i;word=space;best=longer;
        }
    }
    if(proportional) {
        fit.source=source;fit.count=glyphs;fit.requested=cell;fit.width=width;
    }
    return fit;
}
}
unsigned selected_save_width(unsigned widget) {
    return save_field(widget).width;
}

void save_slot_text(Cpu &c) {
    if(c.r[28].w[0]!=0xa7ea70 || (state.configured&&state.mode!=at1_text::Mode::present))return;
    const auto widget=c.r[18].w[0],source=c.r[5].w[0];
    const auto field=save_field(widget);
    if(!field.width || field.source!=source)return;
    const auto requested=c.r[6].w[0];
    if(!requested || requested>24 || (state.configured&&!binding()))return;
    auto pointer=source;
    unsigned glyphs=0;
    if(state.configured) {
        const auto row=find_source(source);
        if(row!=state.targets.size()) {
            auto &target=state.targets[row];
            // No controls, external buffers or dynamic formats in this consumer.
            if(target.external || target.format || !target.controls.empty() || target.ordinary.empty() ||
               2*target.ordinary.size()+1!=target.target.size())return;
            if(!target.pointer && !ensure_published(c,save_call))return;
            require(equal(target.pointer,target.target),"published save slot translation drift; terminate session");
            pointer=target.pointer;glyphs=unsigned(target.ordinary.size());
            ++stats.matched;++stats.draws;target.seen=true;
        }
    }
    if(!glyphs)glyphs=stock_save_glyphs(source);
    const auto &fit=fit_save_field(pointer,glyphs,requested,field.width,pointer!=source);
    if(!fit.cell || (pointer==source && ((fit.cell==requested&&!fit.split) || !stock_save_source(source))))return;
    c.r[5].d[0]=pointer;c.r[6].d[0]=fit.cell;
}

// Position the existing glyphs at the verified leaf. Keep record count,
// pointer progression, depth, fade and numeric widgets with the retail loop.
void save_slot_glyph(Cpu &c) {
    const auto sp=c.r[29].w[0];
    if(c.r[28].w[0]!=0xa7ea70 || !span(sp,64) || ld64(sp+40)!=0x12d640 ||
       ld32(save_glyph_call)!=0x0c04b025 || (state.configured&&state.mode!=at1_text::Mode::present))return;
    const auto index=c.r[17].w[0], glyphs=c.r[19].w[0], cell=c.r[20].w[0];
    if(!index || glyphs>255 || index>=glyphs || !cell || cell>row_height ||
       c.r[16].w[0]<2*index)return;
    const auto widget=ld32(sp+16);
    const auto field=save_field(widget);
    if(!field.width)return;
    const auto source=c.r[16].w[0]-2*index;
    const bool translated=source!=field.source;
    if((!translated || !state.proportional) && (cell>two_line_cell || glyphs*two_line_cell<=field.width))return;
    if(translated) {
        if(!state.configured || !binding())return;
        const auto row=find_source(field.source);
        if(row==state.targets.size() || state.targets[row].pointer!=source ||
           state.targets[row].ordinary.size()!=glyphs)return;
    } else if(stock_save_glyphs(source)!=glyphs || !stock_save_source(source))return;
    // Recover the original cell to make the same choice at every glyph,
    // including after EE preemption/resume. Do not retain a host-side cursor.
    auto requested=ld32(widget+20);
    if(static_cast<std::int32_t>(requested)<=0)requested=18;
    const auto &fit=fit_save_field(source,glyphs,requested,field.width,translated);
    if(fit.cell!=cell)return;
    const auto start=index>=fit.split?fit.split:0u;
    const auto offset=float((fit.pen[index]-fit.pen[start])*cell)/24.f;
    c.f[12]=std::bit_cast<std::uint32_t>(std::bit_cast<float>(c.f[22])+offset);
    if(start)c.f[13]=std::bit_cast<std::uint32_t>(std::bit_cast<float>(c.f[21])+float(cell));
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

static constexpr auto elf_bias=RetailElf::guest_base-RetailElf::file_offset;

std::vector<CrystalHelp> load_crystal_help(const std::filesystem::path &path,const RetailElf &retail) {
    if(path.empty())return {};
    const auto elf=retail.bytes();
    require(!elf.empty(),"crystal help requires the retail ELF");
    const auto bytes=read(path,64*1024);
    std::istringstream input(std::string(bytes.begin(),bytes.end()));
    std::string line;
    const auto next=[&] {
        if(!std::getline(input,line))return false;
        if(!line.empty() && line.back()=='\r')line.pop_back();
        return true;
    };
    require(next() && line=="AT1-CRYSTAL-HELP 1","crystal help header");
    std::vector<CrystalHelp> result;
    const db::View database{elf,elf_bias};
    std::bitset<db::crystals.count> seen;
    while(next()) {
        unsigned index{};
        const auto end_text=line.data()+line.size();
        const auto [separator,ec]=std::from_chars(line.data(),end_text,index);
        require(ec==std::errc{} && separator!=end_text && *separator==' ' &&
                index<db::crystals.count && !seen.test(index),"crystal help row or duplicate ID");
        const std::string_view text(separator+1,end_text);
        seen.set(index);
        std::u32string decoded;
        require(at1::utf8::decode(text,23,decoded)==at1::utf8::Error::none,"crystal help UTF-8/length");
        Bytes target;
        unsigned lines=1,cells=0;
        for(auto scalar:decoded) {
            if(scalar==U'|') {
                require(cells!=0,"empty crystal help line");
                target.insert(target.end(),{'C','R'});++lines;cells=0;continue;
            }
            // Reverse the same retail FontList map the native painter uses.
            const auto glyph=std::ranges::find(system_labels.pairs,scalar,&MenuCodepoint::scalar);
            require(glyph!=system_labels.pairs.end(),"crystal help glyph absent from FontList");
            target.push_back(std::uint8_t(glyph->pair>>8));target.push_back(std::uint8_t(glyph->pair));
            if(cells==7){++lines;cells=0;}
            ++cells;
        }
        require(cells && lines<=3,"crystal help card overflow");
        target.push_back(0);
        const auto source=db::crystals.row(database,index).value().description();
        // Some unrelated crystals share one description. A per-ID edit must
        // not silently change the other card through that pointer.
        for(unsigned i=0;i<db::crystals.count;++i)
            require(i==index || db::crystals.row(database,i).value().description()!=source,
                    "shared crystal help slot");
        require(RetailElf::contains_initialized(source,target.size()),"crystal help address");
        const auto slot=elf.subspan(source-elf_bias,RetailElf::initialized_size-(source-RetailElf::guest_base));
        const auto end=std::ranges::find(slot,0);
        require(end!=slot.end() && target.size()<=std::size_t(end-slot.begin())+1,"crystal help exceeds original slot");
        // Retain the full tail so both directions compare the entire slot.
        target.insert(target.end(),slot.begin()+target.size(),end+1);
        result.push_back({index,std::move(target)});
    }
    require(!result.empty(),"empty crystal help catalog");
    return result;
}

void present_crystal_help(std::span<const CrystalHelp> help,std::span<const std::uint8_t> elf,bool present) {
    if(elf.size()!=RetailElf::file_size || (state.configured && state.mode!=at1_text::Mode::present))return;
    for(const auto &[index,replacement]:help) {
        const auto row=db::crystals.row({elf,elf_bias},index);
        if(!row)continue;
        const auto source=row->description();
        if(!equal(row->address,elf.subspan(row->address-elf_bias,db::crystals.stride)) ||
           indexed_row(state.static_sources,source)!=state.targets.size())continue;
        const auto original=elf.subspan(source-elf_bias,replacement.size());
        const std::span<const std::uint8_t> localized=replacement;
        if(!equal(source,present?original:localized))continue;
        const auto text=present?localized:original;
        copy_to_ram(source,text.data(),text.size());
    }
}

// Disjoint half-open spans including the terminator. Only the predecessor
// and successor can overlap, even when the new span contains a whole row.
static bool overlaps_external(std::uint32_t begin,std::size_t size) {
    const auto next=state.external_ranges.lower_bound(begin);
    if(next!=state.external_ranges.end() && next->first<begin+size)return true;
    if(next==state.external_ranges.begin())return false;
    const auto [start,row]=*std::prev(next);
    const auto &t=state.targets[row];
    return begin<start+(start==t.source?t.original.size():t.target.size());
}
static bool choice_span(std::uint32_t begin,std::size_t size) {
    // Choice buffers are writable event data and heap allocations. They
    // cannot borrow bytes from the loaded program or the published UI pool.
    return begin>=RetailElf::guest_base+RetailElf::initialized_size &&
        (!state.base || begin+size<=state.base || begin>=state.base+state.blob.size()) &&
        !overlaps_external(begin,size);
}

static bool valid_publication(std::uint32_t base) {
    return state.configured && state.mode==at1_text::Mode::present && !(base&15) &&
        base>=RetailElf::guest_base+RetailElf::memory_size && equal(base,state.blob) &&
        !overlaps_external(base,state.blob.size());
}

bool publish(std::uint32_t base,std::string &error) {
    error.clear();
    if(state.base || !valid_publication(base)) {
        error="UI publication requires copied immutable legal heap subspan, alignment, cold process";return false;
    }
    state.base=base;
    for(const auto &[offset,row]:state.static_blob_offsets)state.targets[row].pointer=base+offset;
    for(auto &page:state.help_pages)page.pointer=base+page.blob_offset;
    // Keep cold package validation independent of guest RAM and display hooks.
    if(help_art::bound)at1_save_phase_art::illustrated_help=help_art::localize;
    return true;
}
bool checkpoint_identity(std::array<std::uint8_t,32> &digest) {
    // Flow scratch is only ever borrowed inside a scope. A live scope
    // also owns temporarily rewritten object fields in guest RAM.
    if(!state.proportional || state.static_blob_offsets.empty() ||
       !state.scopes.empty() || !state.composed_saved.empty())return false;
    // A story line can allocate and copy the shared pool before the first
    // static UI draw. Check the same bytes and owners as restore_checkpoint
    // without publishing pointers or allocating memory during capture.
    const auto base=at1_text::external_text_address(state.pool_offset,state.blob.size());
    if((state.base && state.base!=base) || !valid_publication(base))return false;
    digest=state.package_digest;
    return true;
}
void retire_replaced_heap() {
    // Keep cold data, discard the outgoing timeline's pointers and proofs.
    // The EVD owner republishes only choices proved against restored RAM.
    save_fit={};
    state.external_ranges.clear();
    state.external_slots.clear();
    state.targets.resize(state.static_sources.size());
    for(auto &t:state.targets){t.pointer=0;t.target_proof={};}
    for(auto &page:state.help_pages){page.pointer=0;page.layout_proof={};}
    state.font_proof={};
    state.scopes.clear();
    state.copies={};
    state.salon_price={};
    state.recipe=state.heading=state.crafting_heading={};
    state.pickup={};state.receipt={};
    state.heading_ready=false;
    state.composed_draw={};
    state.composed_saved.clear();
    state.flow_cache.clear();
    state.skill_flow_profiles.clear();
    state.base=0;
}
void restore_checkpoint() {
    retire_replaced_heap();
    std::string why;
    if(!publish(at1_text::external_text_address(state.pool_offset,state.blob.size()),why))
        throw std::runtime_error(why);
}
bool wants_buffer(const Cpu &c,std::uint32_t pc) {
    if(!state.configured || (pc!=0x132af0 && pc!=0x13233c))return false;
    auto o=object(c,pc);if(!span(o,180))return false;auto i=find_source(ld32(o));
    return i<state.targets.size() && !state.targets[i].format;
}
std::span<const std::uint8_t> direct_layout_target(std::uint32_t source) {
    if(!state.configured || state.mode!=at1_text::Mode::present || !binding())return {};
    const auto i=find_source(source);
    if(i==state.targets.size())return {};
    const auto &t=state.targets[i];
    return !t.format && !t.external?std::span<const std::uint8_t>(t.target):std::span<const std::uint8_t>{};
}
bool bind_external(std::uint64_t generation,std::uint32_t source,std::span<const std::uint8_t> original,
                   std::uint32_t translated,std::span<const std::uint8_t> target,std::string &error) {
    error.clear();try {
        const auto reusable=state.external_slots.find(0);
        require(state.configured && generation &&
                (reusable!=state.external_slots.end() || state.external_slots.size()<max_external_slots),
                "UI external generation/binding capacity");
        require(equal(source,original) && equal(translated,target),"UI external source/translation readback");
        require((source+original.size()<=translated || translated+target.size()<=source) &&
                choice_span(source,original.size()) && choice_span(translated,target.size()),
                "duplicate UI external alias");
        Target t;t.source=source;t.pointer=translated;t.original.assign(original.begin(),original.end());t.target.assign(target.begin(),target.end());t.external=true;t.generation=generation;
        const auto literal=at1_text::choice_literal(original);
        parse(t,false,literal);t.format=std::find(t.controls.begin(),t.controls.end(),"%s")!=t.controls.end();parse(t,true,literal);
        require(!t.format,"UI external printf templates unsupported");
        for(auto at:t.ordinary)if(auto ch=at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))) {
            require(!state.proportional || glyph_metric(std::uint16_t(t.target[at]*256+t.target[at+1]))!=state.metrics.end(),"external glyph metrics not prewarmed");
            require(std::find(state.glyphs.begin(),state.glyphs.end(),ch)!=state.glyphs.end(),"external glyph provider not admitted by UI configuration");
        }
        const bool append=reusable==state.external_slots.end();
        const auto row=append?state.targets.size():reusable->second;
        auto slot=state.external_slots.emplace(generation,row);
        try {
            state.external_ranges.emplace(source,row);
            state.external_ranges.emplace(translated,row);
            if(append)state.targets.push_back(std::move(t));
            else {
                state.targets[row]=std::move(t);
                state.external_slots.erase(reusable);
            }
        } catch(...) {
            state.external_ranges.erase(source);
            state.external_ranges.erase(translated);
            state.external_slots.erase(slot);
            throw;
        }
        ++stats.external_bindings;return true;
    } catch(const std::exception &e){error=e.what();return false;}
}
void unbind_external(std::uint64_t generation) {
    for(auto &s:state.scopes)require(!state.targets[s.target].external || state.targets[s.target].generation!=generation,"revoke active UI choice scope; terminate session");
    if(!generation)return;
    auto [it,end]=state.external_slots.equal_range(generation);
    while(it!=end) {
        auto slot=state.external_slots.extract(it++);
        auto &t=state.targets[slot.mapped()];
        state.external_ranges.erase(t.source);state.external_ranges.erase(t.pointer);
        t.live=false;
        slot.key()=0;
        state.external_slots.insert(std::move(slot));
    }
}
at1_input_prompts::SourceIdentity prompt_source_identity(const Cpu &c,std::uint32_t pc) {
    if(pc!=0x132af0 && pc!=0x13233c)return {};
    const auto o=object(c,pc);if(!span(o,180))return {};
    const auto certified=[](const Target &t) -> at1_input_prompts::SourceIdentity {
        // External dialogue choices and copied/formatted text never prove a
        // static menu action. Only the ELF-authenticated package row can.
        if(!t.external && !t.format && t.live && equal(t.source,t.original))return {t.source,t.original};
        return t.source;
    };
    for(auto i=state.scopes.rbegin();i!=state.scopes.rend();++i)
        if(i->sp==c.r[29].w[0] && i->object==o && i->pointer==ld32(o))return certified(state.targets[i->target]);
    const auto p=ld32(o);
    const auto row=indexed_row(state.static_sources,p);
    if(row!=state.targets.size())return certified(state.targets[row]);
    return p; // direct JP consumer, still authenticated by pinned prompt owner
}

} // namespace ps2::at1_ui_text
