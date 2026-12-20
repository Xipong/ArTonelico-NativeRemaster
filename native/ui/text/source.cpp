#include "internal.hpp"
#include "help_art.hpp"
#include "../../at1_retail_elf.hpp"
#include "../../at1_story_controls.hpp"
#include "../../at1_text_heap.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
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
    if(const auto it=state.dynamic_sources.find(p);it!=state.dynamic_sources.end()) {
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

// Save/Load's two authored carousel templates draw both labels through
// the same 3D Type-15 consumer. Leave selection, fog, and number formatting
// with the stock widget renderer.
void save_slot_text(Cpu &c) {
    constexpr unsigned call=0x12d638, descriptor_size=48, time_source=0x94d2d8;
    const auto widget=c.r[18].w[0],source=c.r[5].w[0];
    const bool location=widget==0x42b190 || widget==0x42b760;
    const bool time=widget==0x42b1c0 || widget==0x42b790;
    if((!location && !time) || state.mode!=at1_text::Mode::present ||
       c.r[28].w[0]!=0xa7ea70 || ld16(widget+12)!=15 || ld32(widget+24)!=source ||
       ld32(call)!=0x0c04b0a9 || ld32(0x985834)!=0x12d4d8 || !binding())return;
    const auto next=widget+descriptor_size;
    // The following owner is the time caption (Type 15) or the first
    // number (Type 20). Only the caption's static authenticated source is
    // accepted; never substitute or move the formatted number.
    if(location ? ld16(next+12)!=15 || ld32(next+24)!=time_source
                : source!=time_source || ld16(next+12)!=20)return;
    const int advance=static_cast<int>(ld16(next+4))-static_cast<int>(ld16(widget+4));
    if(advance<=12 || advance>214)return;
    const unsigned width=unsigned(advance-12);
    const auto row=find_source(source);
    if(row==state.targets.size())return;
    auto &target=state.targets[row];
    // This consumer walks two bytes per glyph and has no inline controls.
    const auto glyphs=target.ordinary.size();
    if(target.external || target.format || !target.controls.empty() || 2*glyphs+1!=target.target.size())return;
    const auto cell=c.r[6].w[0];
    if(!glyphs || glyphs>width || !cell || cell>24)return;
    if(!target.pointer && !ensure_published(c,call))return;
    require(equal(target.pointer,target.target),"published save slot translation drift; terminate session");
    c.r[5].d[0]=target.pointer;
    c.r[6].d[0]=std::min<std::size_t>(cell,width/glyphs);
    ++stats.matched;++stats.draws;target.seen=true;
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

bool publish(std::uint32_t base,std::string &error) {
    error.clear();
    if(!state.configured || state.mode!=at1_text::Mode::present || state.base || (base&15) || base<RetailElf::guest_base+RetailElf::memory_size || !equal(base,state.blob)) {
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
    if(!state.configured || !state.proportional || !state.base ||
       !state.scopes.empty() || !state.composed_saved.empty() ||
       state.base!=at1_text::external_text_address(state.pool_offset,state.blob.size()))return false;
    digest=state.package_digest;
    return true;
}
void retire_replaced_heap() {
    // Keep cold data, discard the outgoing timeline's pointers and proofs.
    // The EVD owner republishes only choices proved against restored RAM.
    state.dynamic_sources.clear();
    state.dynamic_pointers.clear();
    state.targets.resize(state.static_sources.size());
    for(auto &t:state.targets){t.pointer=0;t.target_proof={};}
    for(auto &page:state.help_pages){page.pointer=0;page.layout_proof={};}
    state.font_proof={};
    state.scopes.clear();
    state.copies={};
    state.salon_price={};
    state.recipe=state.heading=state.crafting_heading={};
    state.pickup={};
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
        auto reusable=std::find_if(state.targets.begin()+state.static_sources.size(),state.targets.end(),[](auto &t){return t.external&&!t.live;});
        require(state.configured && generation && (state.targets.size()-state.static_sources.size()<max_external_slots || reusable!=state.targets.end()),
                "UI external generation/binding capacity");
        require(source!=translated && equal(source,original) && equal(translated,target),"UI external source/translation readback");
        for(auto &t:state.targets)if(t.live)require(t.source!=source && t.pointer!=translated,"duplicate UI external alias");
        Target t;t.source=source;t.pointer=translated;t.original.assign(original.begin(),original.end());t.target.assign(target.begin(),target.end());t.external=true;t.generation=generation;
        const auto literal=at1_text::choice_literal(original);
        parse(t,false,literal);t.format=std::find(t.controls.begin(),t.controls.end(),"%s")!=t.controls.end();parse(t,true,literal);
        require(!t.format,"UI external printf templates unsupported");
        for(auto at:t.ordinary)if(auto ch=at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))) {
            require(!state.proportional || glyph_metric(std::uint16_t(t.target[at]*256+t.target[at+1]))!=state.metrics.end(),"external glyph metrics not prewarmed");
            require(std::find(state.glyphs.begin(),state.glyphs.end(),ch)!=state.glyphs.end(),"external glyph provider not admitted by UI configuration");
        }
        const auto row=std::size_t(reusable-state.targets.begin());
        const auto [source_it,source_added]=state.dynamic_sources.emplace(source,row);
        require(source_added,"duplicate UI dynamic source key");
        try {
            const auto [pointer_it,pointer_added]=state.dynamic_pointers.emplace(translated,row);
            require(pointer_added,"duplicate UI dynamic pointer key");
            try {
                if(reusable==state.targets.end())state.targets.push_back(std::move(t));else *reusable=std::move(t);
            } catch(...) {
                state.dynamic_pointers.erase(pointer_it);
                throw;
            }
        } catch(...) {
            state.dynamic_sources.erase(source_it);
            throw;
        }
        ++stats.external_bindings;return true;
    } catch(const std::exception &e){error=e.what();return false;}
}
void unbind_external(std::uint64_t generation) {
    for(auto &s:state.scopes)require(!state.targets[s.target].external || state.targets[s.target].generation!=generation,"revoke active UI choice scope; terminate session");
    for(auto i=state.static_sources.size();i<state.targets.size();++i) {
        auto &t=state.targets[i];
        if(t.external && t.live && t.generation==generation) {
            state.dynamic_sources.erase(t.source);state.dynamic_pointers.erase(t.pointer);
            t.live=false;
        }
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
