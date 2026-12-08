#include "at1_dialogue_scene.hpp"
#include "at1_crafting_pointer.hpp"
#include "at1_ui_text.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_help_layout.hpp"
#include "at1_native_ui.hpp"
#include "at1_text_renderer.hpp"
#include "at1_title_captions.hpp"
#include "at1_story_controls.hpp"
#include "at1_text_flow.hpp"
#include "at1_utf8.hpp"
#ifdef _WIN32
#include "at1_font_profiles.hpp"
#include "at1_font_raster.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "at1_text_heap.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <bitset>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace ps2::at1_text {
bool owns_dialogue_layout(std::uint32_t slot,std::uint32_t pointer);
}
namespace ps2::at1_ui_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
using IndexedRow = std::pair<std::uint32_t,std::size_t>;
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
struct Segment {std::uint32_t off,va,size,mem;};
struct Target {
    std::uint32_t source{},pointer{},blob_offset{};Bytes original,target;
    std::vector<std::uint32_t> ordinary;std::vector<std::string> controls;
    std::uint64_t generation{};unsigned format{};bool external{},live=true,seen{},copy_refusal_logged{};
    unsigned help_page=~0u;
    bool help_source{},skill_description{},flow_refusal_logged{};
    std::vector<std::uint32_t> join_offsets; // normalized spaces, sorted by input position
    mutable ram_revision::Proof target_proof{};
};
// Exact file offsets of the 35 description rows of the five physical-skill
// families in the authenticated retail catalogue. Titles and all other
// sources are excluded. Role membership is data, not per-word geometry.
constexpr unsigned skill_description_offsets[]={
    0x8a3568,0x8a35b0,0x8a3600,0x8a3650,0x8a36b0,0x8a3700,0x8a3758,
    0x8a37b8,0x8a3808,0x8a3850,0x8a38a8,0x8a3900,0x8a3958,0x8a3998,
    0x8a39d8,0x8a3a30,0x8a3a88,0x8a3ad8,0x8a3b30,0x8a3b98,0x8a3bf8,
    0x8a3c50,0x8a3ca8,0x8a3cf8,0x8a3d50,0x8a3da8,0x8a3e00,0x8a3e50,
    0x8a3e98,0x8a3ed0,0x8a3f18,0x8a3f58,0x8a3fb0,0x8a4008,0x8a4058
};
bool skill_description_offset(unsigned offset) {
    return std::binary_search(std::begin(skill_description_offsets),std::end(skill_description_offsets),offset);
}
struct HelpPage {
    ::at1::text_flow::Layout layout;
    std::uint32_t blob_offset{},pointer{};
    unsigned cell{},gap{};bool illustrated{};
    mutable ram_revision::Proof layout_proof{};
};
namespace flow=::at1::text_flow;
constexpr unsigned flow_slots=8,flow_stride=4096;
struct FlowScope {
    std::shared_ptr<const flow::Fit> fit;
    unsigned slot{},d{},h{},gap{},columns{},y{};
    mutable ram_revision::Proof layout_proof{};
};
struct Scope {
    std::uint32_t sp,object,original,pointer,frame;
    std::size_t target;
    std::uint64_t copy_generation{};
    bool composed_heading{};
    std::uint32_t caption_anchor{};
    std::uint16_t caption_cell{};
    unsigned help_page=~0u;
    std::uint8_t help_columns{};
    std::uint16_t help_cell{},help_gap{};
    std::array<std::uint8_t,126> help_layout{};
    std::optional<FlowScope> flow{};
};
// These are native dialogue slots, not a second guest allocation or aliases for
// their mutable +244 copies. Only the exact producer below may publish a layout.
constexpr std::uint32_t copy_base=0xc3fb98,copy_stride=480,copy_count=5;
struct CopyBinding {
    std::uint64_t generation{};std::uint32_t pointer{},id{},selector{};
    std::size_t target{};Bytes layout;
    mutable ram_revision::Proof layout_proof{};
};
struct RecipeMessage {
    std::uint32_t owner{},sp{},source{},retire{},producer{};
    std::size_t format{},name{};
    Bytes jp,ru;
};
struct PickupMessage {
    const Cpu *cpu{};
    unsigned sp{},show{},full_show{},dest{},item{},quantity{},name{},format{};
    Bytes badge,jp,ru;
    bool ready{},popup{};
};
struct State {
    at1_text::Mode mode=at1_text::Mode::observe_only;bool attempted{},configured{},proportional{};
    std::uint32_t base{},pool_offset{},elf_end{};Bytes blob,font;std::vector<Target> targets;
    std::filesystem::path admitted_package;
    at1_text::NativeFontConfig admitted_font;
    std::bitset<65536> original_glyphs;
    // The AT1UI01 prefix is immutable and keeps its wire order/row indices.
    // External generations reuse slots only in the independent suffix.
    std::vector<IndexedRow> static_sources,static_blob_offsets;
    std::map<std::uint32_t,std::size_t> dynamic_sources,dynamic_pointers;
    std::vector<Segment> segments;std::vector<char32_t> glyphs;
    std::vector<std::pair<std::uint16_t,at1_text::NativeGlyphMetrics>> metrics;
    std::vector<HelpPage> help_pages;
    unsigned flow_offset{};
    std::map<std::array<unsigned,7>,std::shared_ptr<const flow::Fit>> flow_cache;
    std::map<std::array<unsigned,5>,unsigned> skill_flow_profiles;
    std::vector<Scope> scopes;
    std::array<CopyBinding,copy_count> copies{};std::uint64_t copy_generation{};
    RecipeMessage recipe,heading,crafting_heading;
    PickupMessage pickup;
    bool heading_ready{};
    Target composed_draw;
    Bytes composed_saved;
    ram_revision::Proof font_proof{};
} state;
Counters stats;
char32_t scalar(std::uint16_t pair) {
    return at1_text::translated_glyph_scalar(pair);
}
bool original_pair(std::uint16_t p) {
    return state.original_glyphs.test(p);
}
void index_original_font() {
    state.original_glyphs.reset();
    for(std::size_t i=0;i+1<state.font.size();i+=2) {
        const auto pair=std::uint16_t(state.font[i]*256+state.font[i+1]);
        require(!scalar(pair) && pair!=flow::ui_join_space,"UI owned/original glyph collision");
        state.original_glyphs.set(pair);
    }
}
bool hex(std::uint8_t c) { return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'); }
std::size_t retail_item_literal(std::uint32_t source,std::span<const std::uint8_t> b,std::size_t i) {
    // These original item-card abbreviations are data, not new wire controls.
    // Admit only these bytes at the exact position in the authenticated ELF row.
    struct Literal {std::uint32_t file_offset;std::size_t position;std::string_view text;};
    constexpr Literal fields[]={{0x8bef08,0,"HP"},{0x8bef98,0,"HP"},{0x8bf050,0,"HP"},{0x8bf0e8,0,"HP"},
                                {0x8bf630,4,"A2"},{0x8bff98,6,"RT"},{0x8c0120,0,"MP"},{0x8c0410,4,"A2"},
                                {0x8a4408,10,"C"},{0x8a4430,10,"D"},
                                {0x8c44e8,0,"HP"},{0x8c4590,0,"RT"}};
    for(const auto &f:fields)if(source==f.file_offset+0xff000 && i==f.position &&
        i+f.text.size()<b.size() && (f.text.size()>1 || b[i+1]==0) &&
        std::equal(f.text.begin(),f.text.end(),b.begin()+i))return f.text.size();
    return 0;
}
void parse(Target &t, bool translated, at1_text::ChoiceLiteral literal={}) {
    auto &b=translated?t.target:t.original;
    require(!b.empty() && b.size()<=4096 && b.back()==0 && std::find(b.begin(),b.end()-1,0)==b.end()-1,"UI C-string NUL/bounds");
    // Only the authenticated external choice bridge supplies a literal.
    // Its source edge is not a control; the target edge is counted as glyphs.
    if(translated)require(literal.matches(b),"UI protected choice literal edge/body changed");
    const auto payload_end=b.size()-1-(translated?0:literal.suffix);
    std::vector<std::string> controls;std::vector<std::uint32_t> ordinary;
    for(std::size_t i=translated?0:literal.prefix;i<payload_end;) {
        if(b[i]>=0x80) {
            require(i+1<payload_end,"UI dangling ordinary byte");auto pair=std::uint16_t(b[i]*256+b[i+1]);
            if(pair==flow::ui_join_space) {
                const auto blank=[](unsigned p){return p==flow::ui_plain_space || p==flow::ui_join_space || p==0x8140;};
                require(translated && !t.external && !t.format &&
                        std::all_of(t.controls.begin(),t.controls.end(),[](const auto &tag){return tag=="CR";}) &&
                        !ordinary.empty() && ordinary.back()+2==i && i+3<payload_end &&
                        b[i+2]>=0x80 && !blank(unsigned(b[i-2])*256+b[i-1]) &&
                        !blank(unsigned(b[i+2])*256+b[i+3]),"UI nonbreaking space must join two plain text tokens");
                t.join_offsets.push_back(unsigned(i));
                pair=flow::ui_plain_space;
                b[i]=std::uint8_t(pair>>8);b[i+1]=std::uint8_t(pair);
            }
            require((translated && scalar(pair)) || original_pair(pair),"UI glyph absent from owned/original FontList");
            ordinary.push_back(std::uint32_t(i));i+=2;
        } else if(b[i]=='#') {
            const auto token=at1_story_controls::parse_alternate_font(b,i);
            require(token && token.raw.size()<=payload_end-i,"UI invalid alternate-font run");
            controls.emplace_back(reinterpret_cast<const char*>(token.raw.data()),token.raw.size());
            i+=token.raw.size();
        } else if(const auto literal_size=translated||t.external?0:retail_item_literal(t.source,b,i)) {
            i+=literal_size; // Translated abbreviations use ordinary private glyphs.
        } else {
            std::size_t n=0;
            if(b[i]=='C' && b[i+1]=='R')n=2;
            if((b[i]=='I'&&b[i+1]=='M')||(b[i]=='S'&&b[i+1]=='P')) {
                require(i+4<b.size() && hex(b[i+2]) && hex(b[i+3]),"UI IM/SP argument");n=4;
            }
            if(b[i]=='%'&&b[i+1]=='s')n=2;
            require(n>0,"UI unknown native control/ASCII run");
            controls.emplace_back(reinterpret_cast<const char*>(b.data()+i),n);i+=n;
        }
    }
    if(translated) {
        require(controls==t.controls,"UI protected native controls/format tokens changed");
        require(std::count(controls.begin(),controls.end(),"%s")==int(t.format),"UI template flag drift");
        require(ordinary.size()<=255,"UI native glyph counter exceeds 255");t.ordinary=std::move(ordinary);
    } else t.controls=std::move(controls);
}
void remove_save_console_wordmark(Target &target) {
    if (!at1_text::save_console_wordmark_source(target.source)) return;
    // These five retail file-operation messages assemble a decorative
    // PlayStation 2 wordmark out of three atlas images and spacing commands.
    // Keep protected package validation intact, then omit that art on PC.
    constexpr auto art=at1_text::save_console_wordmark;
    constexpr std::array<std::string_view,8> tags{"IM08","SP20","IM07","SP80","IM09","SP02","IM08","SP04"};
    const auto controls=std::search(target.controls.begin(),target.controls.end(),tags.begin(),tags.end());
    const auto bytes=std::search(target.target.begin(),target.target.end(),art.begin(),art.end());
    require(controls!=target.controls.end() && bytes!=target.target.end(),"Save status wordmark source drift");
    const auto start=unsigned(bytes-target.target.begin());
    target.controls.erase(controls,controls+tags.size());
    target.target.erase(bytes,bytes+art.size());
    for (auto &glyph:target.ordinary) if (glyph>start) glyph-=unsigned(art.size());
    for (auto &space:target.join_offsets) if (space>start) space-=unsigned(art.size());
}
std::uint32_t address(std::uint32_t offset, std::uint32_t n) {
    unsigned count=0;std::uint32_t result=0;
    for(auto &s:state.segments)if(offset>=s.off && std::uint64_t(offset)+n<=std::uint64_t(s.off)+s.size) {++count;result=s.va+offset-s.off;}
    require(count==1,"UI file offset does not map to exactly one PT_LOAD");return result;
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
void retire_copy(std::size_t index) {
    const auto generation=state.copies[index].generation;
    for(const auto &s:state.scopes)require(!generation || s.copy_generation!=generation,
        "reuse active UI copied-dialogue generation; terminate session");
    state.copies[index]={};
}
CopyBinding *find_copy(std::uint32_t o) {
    if(o<copy_base+64 || o>=copy_base+64+copy_count*copy_stride || (o-copy_base-64)%copy_stride)return nullptr;
    const auto index=(o-copy_base-64)/copy_stride;auto &b=state.copies[index];
    if(!b.generation)return nullptr;
    if(ld32(o)!=b.pointer || ld16(o-64)!=b.id || ld32(o-60)!=b.selector) {retire_copy(index);return nullptr;}
    require(equal_owned(b.layout_proof,b.pointer,b.layout),"published UI copied-dialogue layout drift; terminate session");return &b;
}
bool copy_frame(const Cpu &c) {
    const auto slot=c.r[17].w[0],sp=c.r[29].w[0];
    if(slot<copy_base || slot>=copy_base+copy_count*copy_stride || (slot-copy_base)%copy_stride ||
       c.r[16].w[0]!=slot+244 || !span(sp,112) || c.r[31].w[0]!=0x13f2e8 || ld16(slot)==0xffff ||
       ld32(0x13ed88)!=0x27bdff90 || ld32(0x13f2e0)!=0x0c0f5bd4 || ld32(0x13f2e8)!=0xae300040)return false;
    // 13ed88 saves its caller at SP+104 in its original 112-byte frame.
    // Only these four retail direct callers enter that owner; the original JAL
    // and its return identity are checked, not an arbitrary readable stack word.
    const auto caller=ld32(sp+104);
    return (caller==0x13f3d8 || caller==0x13f408 || caller==0x13f438 || caller==0x13f4ac) &&
           ld32(caller-8)==0x0c04fb62;
}
constexpr unsigned recipe_slots(std::uint32_t source) {
    switch(source) {
    case 0xa5fa50:case 0xa5fa78:case 0xa5fbd8:
    case 0xa5fee8:case 0xa5fef8:case 0xa5ff18:return 1;
    case 0xa5faf8:return 3;
    case 0xa5fb38:case 0xa5fb88:return 4;
    default:return 0;
    }
}
struct RecipeEdge { std::uint32_t pc,delay,retire;unsigned owner_register,slots; };
constexpr RecipeEdge recipe_edges[]={
    {0x314514,0x24a5fa50,0x314544,17,1},
    {0x315054,0x27a80020,0x315128,20,3},{0x315114,0x27a90020,0x315128,20,4},
    {0x317120,0x27a80020,0x3171f4,20,3},{0x3171e0,0x27a90020,0x3171f4,20,4},
    {0x315810,0x24a5fbd8,0x315834,21,1},
    {0x3145e4,0x24a5fa78,0x3145ec,18,1},{0x3167f4,0x24a5fa78,0x3167fc,19,1},
};
const RecipeEdge *recipe_edge(std::uint32_t pc) {
    for(const auto &edge:recipe_edges)if(edge.pc==pc)return &edge;
    return nullptr;
}
bool recipe_call_binding(const RecipeEdge &e) {
    if(ld32(e.pc)!=0x0c0f5a46 || ld32(e.pc+4)!=e.delay)return false;
    if(e.retire==0x314544)
        return ld32(0x3144f4)==0x0c0b5df3 && ld32(0x31453c)==0x0c04fcf0;
    if(e.retire==0x315834)
        return ld32(0x31581c)==0xae306b64 && ld32(0x31582c)==0x0c04fd38 &&
               ld32(0x13f4a4)==0x0c04fb62 && ld32(0x13f4f0)==0x0c04fd11;
    if(e.delay==0x24a5fa78)
        return ld32(e.retire+4)==0xadf07e78 && ld32(0x116560)==0xae320000 &&
               ld32(0x117638)==0x0c04c8cf && ld32(0x312d94)==0x0c0478f5;
    return ld32(e.retire-8)==0x0c04f30e && ld32(0x315b74)==0x0c04fcf0 && ld32(0x13cc9c)==0x01e0f809;
}
bool recipe_plain_name(const Bytes &b) {
    if(b.size()<3 || !(b.size()&1))return false;
    for(std::size_t i=0;i+1<b.size();i+=2)if(b[i]<0x80)return false;
    return true;
}
Bytes recipe_number(std::uint32_t pointer,unsigned max_digits) {
    if(!span(pointer,2*(max_digits+1)+1))return {};
    Bytes b;
    if(ld16(pointer)==0x5b81){b={0x81,0x5b};pointer+=2;}
    for(unsigned digits=0;digits<max_digits;++digits,pointer+=2) {
        const auto hi=ld8(pointer),lo=ld8(pointer+1);
        if(hi!=0x82 || lo<0x4f || lo>0x58)return {};
        b.insert(b.end(),{hi,lo});
        if(!ld8(pointer+2)){b.push_back(0);return b;}
    }
    return {};
}
Bytes recipe_quality(std::uint32_t pointer) {
    constexpr std::array<std::uint8_t,4> low{0x62,0x61,0x60,0x72}; // Ｃ, Ｂ, Ａ, Ｓ
    if(pointer<0xa5f940 || pointer>0xa5f958 || (pointer-0xa5f940)%8)return {};
    const auto i=(pointer-0xa5f940)/8;
    if(ld32(0x8bc038+4*i)!=pointer || ld16(pointer)!=(low[i]*256+0x82) || ld8(pointer+2))return {};
    return {0x82,low[i],0};
}
Bytes recipe_expand(const Bytes &format,std::span<const Bytes *const> slots,std::size_t limit) {
    Bytes bytes;std::size_t slot=0;
    for(std::size_t at=0;at<format.size()-1;) {
        if(format[at]=='%' && format[at+1]=='s') {
            if(slot>=slots.size())return {};
            const auto &operand=*slots[slot++];
            if(operand.empty() || bytes.size()+operand.size()>limit)return {};
            bytes.insert(bytes.end(),operand.begin(),operand.end()-1);at+=2;
        } else {
            bytes.push_back(format[at++]);
            if(bytes.back()>=0x80)bytes.push_back(format[at++]);
            if(bytes.size()>=limit)return {};
        }
    }
    if(slot!=slots.size())return {};
    bytes.push_back(0);return bytes;
}
void capture_recipe_message(const Cpu &c,const RecipeEdge &e) {
    // Exact call after its delay slot. No guest write: the formatter still
    // receives, returns and stores all of its original operands and bytes.
    const bool heading=e.delay==0x24a5fa78;
    const auto owner=c.r[e.owner_register].w[0],sp=c.r[29].w[0],source=c.r[4].w[0],fmt=c.r[5].w[0];
    if(heading || (state.heading.source && source==state.heading.source)){state.heading={};state.heading_ready=false;}
    auto &pending=heading?state.heading:state.recipe;
    pending={};
    const auto offset=e.pc==0x314514?0x2f5aau:0x2f52au;
    const auto mix=e.slots==3;
    if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70 ||
       c.r[31].w[0]!=e.pc+8 || !span(owner,offset+1) || source!=owner+offset || !span(sp,64) ||
       recipe_slots(fmt)!=e.slots || !recipe_call_binding(e))return;
    if((e.pc==0x314514 && fmt!=0xa5fa50) || (e.pc==0x315810 && fmt!=0xa5fbd8))return;
    if(heading && fmt!=0xa5fa78)return;
    const auto name_slot=e.slots==1?0u:mix?1u:2u;
    const auto format=find_source(fmt),name=find_source(c.r[6+name_slot].w[0]);
    if(format==state.targets.size() || name==state.targets.size())return;
    const auto &t=state.targets[format],&n=state.targets[name];
    if(t.external || t.format!=e.slots || n.external || n.format || !n.controls.empty() ||
       !recipe_plain_name(n.original) || !recipe_plain_name(n.target))return;
    std::array<const Bytes *,4> args{};
    Bytes amount,quality,count;
    if(e.slots>1) {
        // 1307E4 writes already formatted zenkaku decimal; the quality table
        // supplies a fullwidth score. Those bytes are shared, not recomputed.
        if(c.r[6+e.slots-1].w[0]!=sp+32 || (!mix && c.r[6].w[0]!=sp))return;
        if(!mix){amount=recipe_number(sp,10);args[0]=&amount;}
        quality=recipe_quality(c.r[6+(mix?0:1)].w[0]);args[mix?0:1]=&quality;
        count=recipe_number(sp+32,3);args[e.slots-1]=&count;
    }
    args[name_slot]=&n.original;
    auto jp=recipe_expand(t.original,std::span(args).first(e.slots),234);
    args[name_slot]=&n.target;
    auto ru=recipe_expand(t.target,std::span(args).first(e.slots),4096);
    if(jp.empty() || ru.empty())return;
    pending={owner,sp,source,e.retire,e.pc,format,name,std::move(jp),std::move(ru)};
}
void commit_recipe_heading(const Cpu &c,std::uint32_t pc) {
    const auto &h=state.heading;
    if(h.retire!=pc || !h.owner)return;
    const auto &edge=*recipe_edge(h.producer);
    state.heading_ready=h.sp==c.r[29].w[0] && h.owner==c.r[edge.owner_register].w[0] &&
        c.r[16].w[0]==h.source && c.r[2].w[0]==h.jp.size()-1 && recipe_call_binding(edge) && equal(h.source,h.jp);
    if(!state.heading_ready)state.heading={};
}
bool draw_composed_heading(const Cpu &c,std::uint32_t o,std::uint32_t source,
                           std::size_t row,Bytes bytes,unsigned max_width=0);

bool draw_recipe_heading(const Cpu &c,std::uint32_t o,const RecipeMessage &h) {
    return draw_composed_heading(c,o,h.source,h.format,h.ru);
}
bool begin_recipe_heading(const Cpu &c,std::uint32_t o) {
    if(!state.heading_ready || c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=0x427e60)return false;
    const auto sp=c.r[29].w[0];const auto &h=state.heading;
    if(!span(sp,2344) || o!=sp+656 || ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c ||
       ld64(sp+2272)!=0x11e4e8 || ld64(sp+2288)!=h.owner+0x2ebcc || ld64(sp+2304)!=0x11e430 ||
       ld64(sp+2336)!=0x312d9c || ld16(0x427e6c)!=16)return false;
    const auto &t=state.targets[h.format],&n=state.targets[h.name];
    if(ld32(0x427e78)!=h.source || ld32(o)!=h.source || !equal(h.source,h.jp) ||
       !equal(t.source,t.original) || !equal(n.source,n.original)) {
        state.heading={};state.heading_ready=false;return false;
    }
    return recipe_call_binding(*recipe_edge(h.producer)) && draw_recipe_heading(c,o,h);
}
// These three crafting panels format a fresh heading just before drawing
// their own type-16 widget. The main recipe heading has a different lifetime.
struct CraftingHeadingEdge {
    unsigned format,call,draw_return,widget,source_offset;
};
constexpr CraftingHeadingEdge crafting_headings[]={
    {0xa5fee8,0x31ebb0,0x31ecf8,0x4275f0,86},
    {0xa5fef8,0x31f474,0x31f6fc,0x426d50,1100},
    {0xa5ff18,0x31fdd0,0x31fdf4,0x427f20,436},
};
bool crafting_heading_binding(const CraftingHeadingEdge &e) {
    return ld32(e.call)==0x0c0f5a46 && ld32(e.call+4)==(0x24a50000|(e.format&0xffff)) &&
        ld32(e.call+8)==(0x26100000|((e.widget-96)&0xffff)) && ld32(e.call+12)==0xae110078 &&
        ld32(e.draw_return-8)==0x0c046418 && ld32(0x119074)==0x0c0458ec &&
        ld32(0x1163ec)==0x0c045962 && ld32(0x116560)==0xae320000 && ld32(0x117638)==0x0c04c8cf;
}
void capture_crafting_heading(const Cpu &c,const CraftingHeadingEdge &e) {
    state.crafting_heading={};
    const auto owner=c.r[18].w[0],sp=c.r[29].w[0],source=c.r[4].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70 ||
       c.r[31].w[0]!=e.call+8 || !span(owner,e.source_offset+1) ||
       source!=owner+e.source_offset || source!=c.r[17].w[0] || c.r[5].w[0]!=e.format ||
       (sp&15) || !span(sp,64) || !crafting_heading_binding(e))return;
    const auto format=find_source(e.format),name=find_source(c.r[6].w[0]);
    if(format==state.targets.size() || name==state.targets.size())return;
    const auto &t=state.targets[format],&n=state.targets[name];
    if(t.external || t.format!=1 || n.external || n.format || !n.controls.empty() ||
       !recipe_plain_name(n.original) || !recipe_plain_name(n.target))return;
    const std::array jp_args{&n.original},ru_args{&n.target};
    auto jp=recipe_expand(t.original,jp_args,234);
    auto ru=recipe_expand(t.target,ru_args,512);
    if(!jp.empty() && !ru.empty())
        state.crafting_heading={owner,sp,source,e.draw_return,e.call,format,name,std::move(jp),std::move(ru)};
}
bool begin_crafting_heading(const Cpu &c,std::uint32_t o) {
    const auto &h=state.crafting_heading;
    const auto sp=c.r[29].w[0];
    if(!h.owner || c.r[31].w[0]!=0x117640 || !span(sp,2288) || o!=sp+656 ||
       h.sp!=sp+2288 || ld64(sp+2216)!=0x1163f4 || ld64(sp+2240)!=h.owner ||
       ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=h.retire)return false;
    for(const auto &e:crafting_headings)
        if(h.producer==e.call && c.r[21].w[0]==e.widget && ld16(e.widget+12)==16) {
            auto witness=std::move(state.crafting_heading);
            state.crafting_heading={};
            const auto &t=state.targets[witness.format],&n=state.targets[witness.name];
            return ld32(e.widget+24)==witness.source && ld32(o)==witness.source &&
                crafting_heading_binding(e) && equal(witness.source,witness.jp) &&
                equal(t.source,t.original) && equal(n.source,n.original) &&
                draw_recipe_heading(c,o,witness);
        }
    return false;
}
std::size_t take_recipe_copy(const Cpu &c,std::uint32_t source,Bytes &jp,Bytes &ru) {
    const auto &pending=state.recipe;const auto sp=c.r[29].w[0];
    if(!pending.owner || source!=pending.source || !span(sp,112) || !copy_frame(c))return state.targets.size();
    const auto owner=pending.owner;
    if(pending.retire==0x314544) {
        if(sp+128!=pending.sp || ld64(sp+40)!=owner || ld64(sp+104)!=0x13f3d8 ||
           ld64(sp+112)!=pending.retire)return state.targets.size();
    } else if(pending.retire==0x315834) {
        if(sp+160!=pending.sp || ld64(sp+104)!=0x13f4ac || ld64(sp+128)!=0x13f4f8 ||
           ld64(sp+144)!=pending.retire || ld64(sp+32)!=owner+0x2eb50 || ld64(sp+72)!=owner ||
           ld32(owner+0x2eb64)!=source)return state.targets.size();
    } else {
        const auto mode=pending.retire==0x315128?11u:10u;
        if(sp+192!=pending.sp || ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=0x315b7c ||
           ld64(sp+136)!=0x13cca4 || ld64(sp+176)!=pending.retire || ld64(sp+32)!=source ||
           ld64(sp+64)!=owner || ld64(sp+128)!=owner || ld16(owner)!=mode || ld32(owner+8)!=owner ||
           ld32(owner+32+mode*4)!=0x315b3c)return state.targets.size();
    }
    // The matching copy consumes the witness even on refusal; a continuation
    // which skipped publication expires it at the original caller's return.
    auto r=std::move(state.recipe);state.recipe={};
    if(!recipe_call_binding(*recipe_edge(r.producer)) || !equal(source,r.jp))return state.targets.size();
    const auto &t=state.targets[r.format],&n=state.targets[r.name];
    if(!equal(t.source,t.original) || !equal(n.source,n.original))return state.targets.size();
    jp=std::move(r.jp);ru=std::move(r.ru);return r.format;
}
// Field pickups keep the retail formatter and both strcpy calls, which
// still execute with their original operands. The only substitution is the
// derived layout consumed by the existing copied-dialogue owner.
struct PickupPopup { unsigned resume, delay; };
struct PickupRoute { unsigned make, offset, make_delay; PickupPopup success, full; };
constexpr PickupRoute pickup_routes[] = {
    {0x1be990,32, 0x0220302d,{0x1be9dc,0x27a40020},{0x1be9a0,0x0220202d}},
    {0x1bebf8,304,0x0200302d,{0x1bed8c,0x27a40130},{0x1bec08,0x0200202d}},
    {0x1c08d4,464,0x0220302d,{0x1c0910,0x27a401d0},{0x1c08e4,0x0220202d}},
    {0x1c8f3c,32, 0x0220302d,{0x1c8f88,0x27a40020},{0x1c8f4c,0x0220202d}},
    {0x1c9068,32, 0x0200302d,{0x1c909c,0x0200202d},{0x1c909c,0x0200202d}},
};
bool pickup_route_binding(const PickupRoute &r) {
    const auto popup=[](const PickupPopup &p) {
        return ld32(p.resume-8)==0x0c066ff5 && ld32(p.resume-4)==p.delay;
    };
    return ld32(r.make-8)==0x0c066fa3 && ld32(r.make-4)==r.make_delay &&
           popup(r.success) && (r.success.resume==r.full.resume || popup(r.full));
}
constexpr auto pickup_full=0xa0b278u,pickup_plural=0xa0b2b0u,pickup_single=0xa0b2d0u;
void pickup_observe(const Cpu &c,unsigned pc) {
    auto &p=state.pickup;
    const auto sp=c.r[29].w[0],ra=c.r[31].w[0],a0=c.r[4].w[0],a1=c.r[5].w[0];
    if(pc==0x19be8c) {
        p={};
        if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70)return;
        const auto route=std::find_if(std::begin(pickup_routes),std::end(pickup_routes),[&](auto &r){return r.make==ra;});
        if(route==std::end(pickup_routes) || !pickup_route_binding(*route) || sp<0x100000+624 ||
           !span(sp,route->offset+234) || c.r[6].w[0]!=sp+route->offset || a0>=925 ||
           !a1 || a1>99 || ld32(pc)!=0x27bdfdc0)return;
        p.cpu=&c;p.sp=sp;p.show=route->success.resume;p.full_show=route->full.resume;
        p.dest=c.r[6].w[0];p.item=a0;p.quantity=a1;
        return;
    }
    if(p.cpu!=&c)return;
    if(pc==0x2d94a8) {
        // The name operand is captured at the exact badge formatter edge,
        // while it is still a resolver pointer (not materialized text).
        if(sp+624!=p.sp || ld64(sp+32)!=0x19bee0 || ld32(0x19bed8)!=0x0c0b64b3 ||
           ld32(0x2d92cc)!=0x27bdffd0 || ra!=pc+8 || ld32(pc)!=0x0c0f5a46 ||
           a0!=sp+304 || c.r[17].w[0]!=p.item)return;
        const auto raw_name=c.r[6].w[0];
        const auto name=find_source(raw_name);
        if(name==state.targets.size())return;
        const auto &row=state.targets[name];
        if(row.external || row.format || !row.controls.empty() || !recipe_plain_name(row.original) ||
           !recipe_plain_name(row.target))return;
        // Family 7 supplies a dynamic icon through a different call site;
        // it deliberately falls through to retail here.
        constexpr std::string_view badge_codes[]={"1D","1A","","1B","1C","1E","1F","20","21"};
        if(a1<0xa796b0 || a1>0xa796f0 || (a1&7))return;
        const auto badge=badge_codes[(a1-0xa796b0)/8];
        Bytes syntax;
        if(!badge.empty())syntax={'I','M',std::uint8_t(badge[0]),std::uint8_t(badge[1])};
        p.badge=syntax;
        syntax.insert(syntax.end(),{'%','s',0});
        if(!equal(a1,syntax))return;
        p.name=raw_name;
        return;
    }
    if(pc==0x19bf4c || pc==0x19bf84 || pc==0x19bf9c) {
        const bool full=pc==0x19bf4c,plural=pc==0x19bf84;
        const auto format=full?pickup_full:plural?pickup_plural:pickup_single;
        if(sp+576!=p.sp || !p.name || c.r[19].w[0]!=p.dest || c.r[17].w[0]!=p.quantity ||
           (plural && p.quantity<2) || (!full && !plural && p.quantity!=1) ||
           a0!=sp || a1!=format || c.r[6].w[0]!=sp+256 || ra!=pc+8 || ld32(pc)!=0x0c0f5a46)return;
        const auto f=find_source(a1),n=find_source(p.name);
        if(f==state.targets.size() || n==state.targets.size())return;
        const auto &fmt=state.targets[f],&name=state.targets[n];
        if(fmt.external || fmt.format!=(plural?2u:1u))return;
        auto jp_name=p.badge,ru_name=p.badge;
        jp_name.insert(jp_name.end(),name.original.begin(),name.original.end());
        ru_name.insert(ru_name.end(),name.target.begin(),name.target.end());
        if(!equal(sp+256,jp_name))return;
        Bytes count;
        if(plural) {
            if(c.r[7].w[0]!=sp+512 || ld32(0x19bf6c)!=0x0c04c9fd)return;
            count=recipe_number(sp+512,2);
            unsigned quantity=0;
            if(count.empty() || count[0]!=0x82)return;
            for(std::size_t i=1;i<count.size();i+=2)quantity=10*quantity+(count[i]-0x4f);
            if(quantity!=p.quantity)return;
        }
        const auto nslots=std::size_t(fmt.format);
        const std::array<const Bytes*,2> jp{&jp_name,&count},ru{&ru_name,&count};
        p.jp=recipe_expand(fmt.original,std::span(jp).first(nslots),234);
        p.ru=recipe_expand(fmt.target,std::span(ru).first(nslots),4096);
        p.format=a1;
        if(full)p.show=p.full_show;
        return;
    }
    if(pc==0x19bfb4) {
        // Original inner sprintf followed by its stock strcpy to caller RAM.
        if(sp+576!=p.sp || p.jp.empty() || p.ru.empty() || ra!=pc ||
           c.r[2].w[0]!=p.dest || ld32(0x19bfac)!=0x0c0f5bd4 ||
           !equal(sp,p.jp) || !equal(p.dest,p.jp))p={};
        else p.ready=true;
        return;
    }
    if(pc==0x19c010) {
        // The 32-byte popup wrapper gets the *same* actor stack buffer.
        if(!p.ready || sp+32!=p.sp || a0!=p.dest || a1!=6 || ra!=0x19c018 ||
           ld64(sp+24)!=p.show || ld32(0x19bfd4)!=0x27bdffe0 || ld32(pc)!=0x0c04fcf0 ||
           !equal(p.dest,p.jp))p={};
        else p.popup=true;
        return;
    }
    if(pc==0x19c018 && sp+32==p.sp)p={};
}
std::size_t take_pickup_copy(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    auto &p=state.pickup;
    const auto sp=c.r[29].w[0];
    const auto none=state.targets.size();
    if(p.cpu!=&c || !p.popup || source!=p.dest || sp+160!=p.sp || !span(sp,160) ||
       ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=0x19c018 || ld64(sp+152)!=p.show || !copy_frame(c))return none;
    auto witness=std::move(p);p={};
    const auto fmt=find_source(witness.format),name=find_source(witness.name);
    if(fmt==none || name==none || !equal(source,witness.jp))return none;
    jp=std::move(witness.jp);ru=std::move(witness.ru);return fmt;
}
void copied_dialogue(Cpu &c) {
    const auto slot=c.r[17].w[0];
    if(slot<copy_base || slot>=copy_base+copy_count*copy_stride || (slot-copy_base)%copy_stride)return;
    // Core has retired its old derived slot before delegating here. Revoke our
    // generation BEFORE its helper can overwrite that owned derived layout.
    retire_copy((slot-copy_base)/copy_stride);
    const auto source=c.r[30].w[0];auto i=find_source(source);
    Bytes jp,ru;
    if(i==state.targets.size())i=take_pickup_copy(c,source,jp,ru);
    const auto origin=i<state.targets.size() && !jp.empty()?at1_text::CopyOrigin::field_pickup:
        at1_text::save_console_wordmark_source(source)?at1_text::CopyOrigin::save_status:at1_text::CopyOrigin::elf_ui;
    if(i==state.targets.size())i=take_recipe_copy(c,source,jp,ru);
    if(i==state.targets.size() || state.targets[i].external || (state.targets[i].format && jp.empty()))return;
    auto &t=state.targets[i];
    const auto &original=t.format?jp:t.original,&replacement=t.format?ru:t.target;
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !copy_frame(c) || original.size()>234 || !equal(slot+244,original)) {
        ++stats.refusals;return;
    }
    ++stats.matched;t.seen=true;
    if(state.mode!=at1_text::Mode::present)return;
    std::uint32_t pointer=0;std::string why;
    if(!at1_text::present_external_dialogue(c,source,original,replacement,pointer,why,origin)) {
        ++stats.refusals;
        if(!t.copy_refusal_logged) {
            std::fprintf(stderr,"[at1-ui] copied source=%08x refused: %s\n",source,why.c_str());t.copy_refusal_logged=true;
        }
        return;
    }
    require(pointer && c.r[16].w[0]==pointer && span(pointer,4096),"UI copied-dialogue publication contract drift; terminate session");
    Bytes layout;for(unsigned at=0;at<4096;++at){layout.push_back(ld8(pointer+at));if(!layout.back())break;}
    require(!layout.empty() && layout.back()==0,"UI copied-dialogue layout bound; terminate session");
    state.copies[(slot-copy_base)/copy_stride]={++state.copy_generation,pointer,ld16(slot),ld32(slot+4),i,std::move(layout)};
}
auto glyph_metric(std::uint16_t pair) {
    const auto it=std::lower_bound(state.metrics.begin(),state.metrics.end(),pair,
        [](const auto &m,std::uint16_t key){return m.first<key;});
    return it!=state.metrics.end() && it->first==pair?it:state.metrics.end();
}
namespace plain_help {
constexpr unsigned widgets=0x435390, box=widgets+864;
constexpr unsigned cell=18, gap=4, columns=13;
// The real type-13 paper is 288x365. Its type-15 text starts at (24,39).
// Keep twelve pixels inside the paper's right and bottom edges.
constexpr unsigned width=252*16, height=314*16;
// Illustrated paper shares the width but the 256px artwork starts at y=178.
constexpr unsigned illustrated_height=(178-39-3)*16;
}

// Same ordinary-glyph adapter for all plain measured UI runs. Preserve
// authored CR and every pair, reserve the last complete glyph quad, and
// leave inline images, alternate fonts and other controls to their owners.
std::optional<std::vector<flow::Token>> plain_tokens(const Target &t,unsigned cell,
                                                    bool reserve_cell=false,flow::Wrap wrap=flow::Wrap::greedy) {
    std::vector<flow::Token> tokens;
    for(std::size_t at=0;at+1<t.target.size();) {
        if(t.target[at]=='C' && t.target[at+1]=='R') {
            tokens.push_back({unsigned(at),2,0,0,0,0,false,false,true});at+=2;continue;
        }
        if(t.target[at]<128 || at+2>=t.target.size())return {};
        const auto pair=std::uint16_t(t.target[at]*256u+t.target[at+1]);
        const auto ch=scalar(pair);
        const auto m=glyph_metric(pair);
        if(ch && m==state.metrics.end())return {};
        const unsigned advance=m==state.metrics.end()?cell:unsigned(m->second.advance)*cell/24;
        if(!advance)return {};
        const bool space=ch==U' ' || pair==0x8140;
        const unsigned ink=space?0u:reserve_cell || m==state.metrics.end()?cell:
            unsigned((std::uint64_t(m->second.ink_right)*cell+23)/24);
        auto token=flow::glyph(unsigned(at),pair,ch,advance,ink);
        token.join_space=std::binary_search(t.join_offsets.begin(),t.join_offsets.end(),unsigned(at));
        tokens.push_back(token);
        at+=2;
    }
    if(flow::readable_wrap(wrap))
        flow::mark_russian_links(tokens,[&](unsigned at){return scalar(std::uint16_t(t.target[at]*256u+t.target[at+1]));});
    return tokens;
}

flow::Error plain_plan(const Target &t,unsigned cell,unsigned width,flow::Layout &out,
                       bool reserve_cell=false,flow::Wrap wrap=flow::Wrap::greedy,unsigned rows=20) {
    const auto tokens=plain_tokens(t,cell,reserve_cell,wrap);
    return tokens?flow::plan(t.target,*tokens,width,out,wrap,rows):flow::Error::input;
}
// All bounded static descriptions share the same strict/flexible phrase
// policy, including explicit NBSP hints, linking words and atomic quantities.
flow::Error readable_plan(const Target &t,unsigned cell,unsigned width,flow::Layout &out,
                          bool reserve_cell,unsigned rows) {
    const auto error=plain_plan(t,cell,width,out,reserve_cell,flow::Wrap::readable,rows);
    if(error!=flow::Error::none && !t.join_offsets.empty())
        return plain_plan(t,cell,width,out,reserve_cell,flow::Wrap::readable_flexible,rows);
    return error;
}

void prepare_help_pages(std::span<const std::uint8_t> elf) {
    if(!state.proportional)return;
    require(!state.base && state.help_pages.empty(),"Help layout requires cold immutable UI pool");
    const auto read=[&](unsigned va) {
        for(const auto &s:state.segments)
            if(va>=s.va && std::uint64_t(va)+4<=std::uint64_t(s.va)+s.size)
                return word(elf,s.off+va-s.va);
        throw std::runtime_error("Help catalog outside bound ELF segment");
    };
    for(const auto &[table,topics]:{std::pair{0x891280u,16u},std::pair{0x891780u,73u}})
    for(unsigned topic=0;topic<topics;++topic)for(unsigned page=0;page<9;++page) {
        const auto row=table+80*topic+8+8*page,source=read(row);
        if(!source)break;
        const auto index=indexed_row(state.static_sources,source);
        if(index==state.targets.size())continue;
        auto &t=state.targets[index];t.help_source=true;
        const bool illustrated=(read(row+4)&65535u)!=65535u;
        if(t.help_page!=~0u || t.format || t.external ||
           std::any_of(t.controls.begin(),t.controls.end(),[](const auto &tag){return tag!="CR";}))continue;
        HelpPage result;result.illustrated=illustrated;
        const auto try_style=[&](unsigned cell,unsigned gap) {
            const auto height=illustrated?plain_help::illustrated_height:plain_help::height;
            flow::Layout layout;
            const unsigned rows=height/((cell+gap)*16);
            const auto error=illustrated?readable_plan(t,cell*16,plain_help::width,layout,true,rows):
                plain_plan(t,cell*16,plain_help::width,layout,true,flow::Wrap::greedy,rows);
            if(error!=flow::Error::none || layout.lines*(cell+gap)*16>height)return false;
            result.cell=cell;result.gap=gap;result.layout=std::move(layout);return true;
        };
        if(illustrated) {
            // Same finite square-font roles and physical aperture used by the
            // illustrated producer; choose the largest complete measured run.
            // Compact control/inline-image pages retain their established path.
            for(const auto style:at1_help_layout::styles) {
                if(style.columns==13 || style.columns>=24)
                    if(try_style(style.cell,style.gap))break;
            }
        } else try_style(plain_help::cell,plain_help::gap);
        if(!result.cell)continue;
        result.blob_offset=unsigned(state.blob.size());
        state.blob.insert(state.blob.end(),result.layout.bytes.begin(),result.layout.bytes.end());
        state.blob.resize((state.blob.size()+31)&~std::size_t(15),0);
        t.help_page=unsigned(state.help_pages.size());state.help_pages.push_back(std::move(result));
    }
}

bool plain_help_owner(const Cpu &c,unsigned object) {
    using namespace plain_help;
    const auto sp=c.r[29].w[0];
    if(c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=box || object!=sp+464 || (sp&15u) || !span(sp,2352) ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c || ld32(sp+2272)!=0x11e4e8 ||
       ld32(sp+2304)!=0x11e430 || ld32(sp+2336)!=0x2ccdf0)return false;
    const auto owner=ld32(sp+2320);
    if((owner&3) || !span(owner,9828) || ld32(owner+7424)!=widgets)return false;
    const unsigned table=ld32(owner+9824),topic=ld16(owner+9816),page=ld16(owner+9818);
    const auto topics=table==0x891280?16u:table==0x891780?73u:0u;
    if(topic>=topics || page>=9)return false;
    const auto row=table+80*topic+8+page*8;
    return ld16(row+4)==65535 && ld32(row)==ld32(object) && ld32(box+24)==ld32(object) &&
        ld32(widgets)==0x4111e0 && !ld32(widgets+4) && ld32(widgets+12)==13 && ld32(widgets+16)==288 && ld32(widgets+20)==365 &&
        ld32(0x56e288)==0x3f800000 && ld32(0x56e28c)==0x3f800000 &&
        ld32(box)==0xc265b0 && ld16(box+4)==24 && ld16(box+6)==39 && ld32(box+12)==15 &&
        ld32(box+16)==0x040d && !ld32(box+20) &&
        ld8(object+4)==16 && !ld16(object+20) && ld16(object+22)==cell*16 && ld16(object+24)==cell*16 &&
        !ld16(object+26) && ld16(object+28)==gap*16 && ld8(object+30)==columns && ld8(object+31)==255 &&
        !ld16(object+48) && ld16(object+174)==100 && ld16(object+176)==100 &&
        ld32(object+8)==c.r[22].w[0]+24*16 && ld32(object+12)==c.r[30].w[0]+39*16;
}

bool illustrated_help_owner(const Cpu &c,unsigned object,const HelpPage &page) {
    return page.illustrated && at1_help_layout::illustrated_owner(c,0x117640) &&
        at1_help_layout::illustrated_style(c,object) &&
        ld32(object+8)==c.r[22].w[0]+24*16 && ld32(object+12)==c.r[30].w[0]+39*16;
}

// The recorded Skill panel is full-reveal, left-aligned, nine-column.
// Keep this role scoped to its authenticated source rows and geometry.
bool skill_panel(const Target &t,unsigned object) {
    return t.skill_description && !t.external && ld8(object+30)==9 && ld8(object+31)==255;
}
// The battle Skill-card description owns four 18px rows at a 24px
// pitch starting at y=83. Match its real descriptor and draw ancestry;
// another use of the same text must not acquire the extra space.
constexpr unsigned skill_card_rows=4;
bool stock_description_style(unsigned o,unsigned cell,unsigned gap,unsigned columns) {
    return ld8(o+4)==16 && !ld16(o+20) && ld16(o+22)==cell*16 && ld16(o+24)==cell*16 &&
        !ld16(o+26) && ld16(o+28)==gap*16 && ld8(o+30)==columns && ld8(o+31)==255 && !ld16(o+48) &&
        ld16(o+174)==100 && ld16(o+176)==100;
}
bool skill_card_draw(const Cpu &c,unsigned object) {
    constexpr unsigned descriptor=0x436110;
    const auto sp=c.r[29].w[0];
    return !(sp&15u) && span(sp,2336) && object==sp+464 &&
        c.r[31].w[0]==0x117640 && c.r[21].w[0]==descriptor &&
        ld32(sp+2216)==0x1163f4 && ld32(sp+2256)==0x11907c &&
        ld32(sp+2272)==0x32a198 && ld32(sp+2328)==0x1cf524 &&
        ld32(descriptor)==0xc265b0 && ld16(descriptor+4)==13 && ld16(descriptor+6)==83 &&
        ld32(descriptor+12)==15 && ld32(descriptor+16)==0x609 && !ld32(descriptor+20) &&
        ld32(descriptor+24)==ld32(object) && ld32(object+8)==c.r[22].w[0]+13*16 &&
        ld32(object+12)==c.r[30].w[0]+83*16 &&
        stock_description_style(object,18,6,9);
}
// Field Items mode 0, not the neighboring item preview, list name or
// category. Four authored 22px rows before the next text field at y=243.
constexpr unsigned items_card_rows=4;
bool items_card_draw(const Cpu &c,unsigned object) {
    constexpr unsigned descriptor=0x421ec0,widgets=0x421920;
    const auto sp=c.r[29].w[0];
    if((sp&15u) || !span(sp,2448) || object!=sp+464 || c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=descriptor ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c || ld32(sp+2272)!=0x11e4e8 ||
       ld32(sp+2304)!=0x11e430 || ld32(sp+2336)!=0x2c6368 || ld32(sp+2440)!=0x2c4988)return false;
    const auto detail=ld32(sp+2224),items=ld32(sp+2368);
    return !(detail&3) && span(detail,116) && span(items,25484+116) && detail==items+25484 &&
        ld32(detail)==widgets && ld32(detail+112)==widgets && ld32(detail+96)==1 && !ld32(detail+104) &&
        ld32(descriptor)==0xc265b0 && ld16(descriptor+4)==24 && ld16(descriptor+6)==151 &&
        ld32(descriptor+12)==15 && ld32(descriptor+16)==0x40d && !ld32(descriptor+20) &&
        ld32(descriptor+24)==ld32(object) && ld32(object+8)==c.r[22].w[0]+24*16 &&
        ld32(object+12)==c.r[30].w[0]+151*16 && stock_description_style(object,18,4,13);
}
bool plain_controls(const Target &t) {
    return std::none_of(t.controls.begin(),t.controls.end(),[](const auto &tag){return tag!="CR";});
}

// A stock plain multiline text object supplies a conservative aperture:
// nominal column width and the occupied source row envelope. No source
// string IDs, screen-resolution constants or skill-specific fixes. Owners
// with a proven panel rectangle (Help), dynamic choices, other controls,
// centered text and unverified style contracts stay with their own adapters.
std::optional<flow::Box> direct_flow_box(const Target &t,unsigned o,unsigned fixed_rows=0) {
    if(!state.proportional || !state.flow_offset || t.external || t.format || t.help_source ||
       (ld8(o+4)&15) || ld16(o+26) || ld16(o+174)!=100 || ld16(o+176)!=100 ||
       !plain_controls(t))
        return {};
    const unsigned d=ld16(o+22),h=ld16(o+24),gap=ld16(o+28),n=ld8(o+30);
    const auto stock_rows=flow::stock_plain_rows(t.original,n);
    const auto rows=fixed_rows?fixed_rows:stock_rows;
    if(d<16 || h<16 || n<2 || stock_rows<((fixed_rows || skill_panel(t,o))?1u:2u) || std::uint64_t(d)*n>640*16 ||
       std::uint64_t(h+gap)*rows>448*16)return {};
    return flow::Box{d*n,(h+gap)*rows,d,h,gap};
}

// The strict phrase layout always gets the first attempt. If no complete
// layout fits the actual card, soften ONLY author-supplied group joins,
// not words, punctuation, linking words or grouped decimal numbers.
// Prefer this complete text to a truncated description. Do not change size
// per selection or discard all semantic information in the fallback.
bool fit_skill_description(const Target &t,const flow::Box &box,flow::Fit &fit) {
    const auto pitch=std::uint64_t(box.cell_y)+box.gap;
    if(!pitch)return false;
    const auto rows=unsigned(std::min<std::uint64_t>(20,box.height/pitch));
    return flow::fit_box(box,[&](unsigned cell,flow::Layout &out){
        return readable_plan(t,cell,box.width,out,false,rows);
    },fit);
}

// Derive the largest common isotropic font for the installed family.
// Do not make all 35 bodies tiny because one exceptional paragraph needs
// more space. Compact only a run that cannot fit this shared font, with
// unchanged panel aperture/pitch and no lost content.
unsigned skill_flow_width(const flow::Box &box,unsigned columns,unsigned fixed_rows) {
    const std::array<unsigned,5> key{box.cell_x,box.cell_y,box.gap,columns,fixed_rows};
    if(const auto it=state.skill_flow_profiles.find(key);it!=state.skill_flow_profiles.end())return it->second;
    if(state.skill_flow_profiles.size()>=16)state.skill_flow_profiles.clear();
    const auto score=[&](unsigned cell) {
        unsigned complete=0;
        for(const auto &member:state.targets) {
            if(!member.live || member.external || member.format || !member.skill_description || !plain_controls(member))continue;
            const auto stock_rows=flow::stock_plain_rows(member.original,columns);
            const auto height=std::uint64_t(fixed_rows?fixed_rows:stock_rows)*(box.cell_y+box.gap);
            if(!stock_rows || height>448*16)continue;
            flow::Fit fit;
            auto candidate=flow::scale_role_cell(box,cell);
            candidate.height=unsigned(height);
            if(fit_skill_description(member,candidate,fit))++complete;
        }
        return complete;
    };
    const auto cell=flow::choose_common_role_width(box.cell_x,score);
    state.skill_flow_profiles.emplace(key,cell);
    return cell;
}
bool skill_excerpt(const Target &t,const flow::Box &box,flow::Fit &out) {
    const auto tokens=plain_tokens(t,box.cell_x,false,flow::Wrap::readable);
    const auto pair=at1_text::translated_glyph_cp932(U'…');
    const auto metric=glyph_metric(pair);
    if(!tokens || !pair || metric==state.metrics.end())return false;
    const std::array<std::uint8_t,2> bytes{std::uint8_t(pair>>8),std::uint8_t(pair)};
    const auto mark=flow::glyph(0,pair,U'…',unsigned(metric->second.advance)*box.cell_x/24,
        unsigned((std::uint64_t(metric->second.ink_right)*box.cell_x+23)/24));
    flow::Layout layout;
    if(!flow::description_excerpt(t.target,*tokens,box.width,box.height/(box.cell_y+box.gap),bytes,mark,layout,
                                  flow::Wrap::readable))return false;
    out={std::move(layout),box.cell_x,box.cell_y,box.gap,true};
    return true;
}

bool prepare_flow_scope(const Target &t,const flow::Box &box,Scope &scope,unsigned fixed_rows=0) {
    const auto o=scope.object;
    const bool skill=skill_panel(t,o);
    const bool static_plain=!skill && ld8(o+31)==255;
    const unsigned role=skill?(fixed_rows?2u:1u):(fixed_rows?4u:static_plain?3u:0u);
    const std::array<unsigned,7> key{unsigned(scope.target),box.width,box.height,box.cell_x,box.cell_y,box.gap,role};
    auto it=state.flow_cache.find(key);
    if(it==state.flow_cache.end()) {
        if(state.flow_cache.size()>=128)state.flow_cache.clear();
        flow::Fit fit;
        auto profile=box;
        if(skill)profile=flow::scale_role_cell(box,skill_flow_width(box,ld8(o+30),fixed_rows));
        const auto rows=unsigned(std::min<std::uint64_t>(20,box.height/(std::uint64_t(box.cell_y)+box.gap)));
        const auto measured=[&](unsigned cell,flow::Layout &layout){
            return static_plain?readable_plan(t,cell,box.width,layout,false,rows):plain_plan(t,cell,box.width,layout);
        };
        std::shared_ptr<const flow::Fit> result;
        const bool complete=skill?flow::try_role_cells(box.cell_x,profile.cell_x,[&](unsigned cell) {
            return fit_skill_description(t,flow::scale_role_cell(box,cell),fit);
        }):static_plain?flow::fit_static_panel(profile,measured,12*16,fit):flow::fit_box(profile,measured,fit);
        if(complete || (skill && fixed_rows && skill_excerpt(t,profile,fit))) {
            if(fit.excerpt)std::fprintf(stderr,"[at1-ui] skill description %08x exceeds shared profile; bounded Russian excerpt\n",t.source);
            result=std::make_shared<const flow::Fit>(std::move(fit));
        }
        it=state.flow_cache.emplace(key,std::move(result)).first;
    }
    if(!it->second)return false;
    unsigned slot=0;
    for(;slot<flow_slots;++slot)
        if(std::none_of(state.scopes.begin(),state.scopes.end(),[&](const auto &s){return s.flow && s.flow->slot==slot;}))break;
    if(slot==flow_slots)return false;
    const auto pointer=state.base+state.flow_offset+slot*flow_stride;
    const auto &bytes=it->second->layout.bytes;
    require(bytes.size()<=flow_stride && span(pointer,flow_stride),
            "UI derived flow scratch drift; terminate session");
    const auto *scratch=ram_access_range(pointer,bytes.size());
    require(std::all_of(scratch,scratch+bytes.size(),[](auto b){return b==0;}),
            "UI derived flow scratch drift; terminate session");
    const auto y=ld32(o+12);
    const auto inset=(box.cell_y-it->second->cell_y)/2;
    if(scope.frame==2160 && y>UINT32_MAX-inset)return false;
    scope.pointer=pointer;
    scope.flow=FlowScope{it->second,slot,box.cell_x,box.cell_y,box.gap,ld8(o+30),y};
    if(scope.frame==2160)
        for(unsigned at=0;at<scope.help_layout.size();++at)scope.help_layout[at]=ld8(o+48+at);
    return true;
}
void begin_flow_scope(const Scope &scope) {
    const auto &fit=*scope.flow->fit;
    const auto o=scope.object;
    for(unsigned i=0;i<fit.layout.bytes.size();++i)st8(scope.pointer+i,fit.layout.bytes[i]);
    st16(o+22,fit.cell_x);st16(o+24,fit.cell_y);st16(o+28,fit.gap);
    // The four horizontal rules still own their original row spacing.
    // Center the uniformly scaled glyph cell within each authored row.
    if(scope.frame==2160 && fit.cell_y!=scope.flow->h)
        st32(o+12,scope.flow->y+(scope.flow->h-fit.cell_y)/2);
    st8(o+30,255); // the measured plan, never the guest column count, owns CR
    // Left-aligned direct draw: never use stale arrays from another source,
    // scale or plan. The scoped draw restores every original layout byte.
    if(scope.frame==2160)st16(o+48,0);
}

unsigned proportional_advance(unsigned cell,unsigned scale,unsigned advance) {
    return cell*scale*advance/2400;
}

bool draw_composed_heading(const Cpu &c,std::uint32_t o,std::uint32_t source,
                           std::size_t row,Bytes bytes,unsigned max_width) {
    const auto sp=c.r[29].w[0];
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !state.composed_saved.empty() ||
       state.scopes.size()>=64 || bytes.size()>511 || !recipe_plain_name(bytes))return false;
    Target draw;draw.target=std::move(bytes);
    for(std::uint32_t i=0;i+1<draw.target.size();i+=2)draw.ordinary.push_back(i);
    if(!admission(draw,o))return false;
    // The Type 15/16 objects live at SP+464/656. Borrow the disjoint
    // SP+1232 object through the original draw epilogue, including AOT resume.
    draw.pointer=sp+1232;
    Scope scope{sp,o,source,draw.pointer,2160,row,0,true};
    auto cell=unsigned(ld16(o+22));
    if(max_width) {
        unsigned units=24; // the final glyph still occupies one full cell
        for(std::size_t i=0;i+1<draw.ordinary.size();++i) {
            const auto code=std::uint16_t(draw.target[2*i]*256u+draw.target[2*i+1]);
            const auto metric=glyph_metric(code);
            units+=metric==state.metrics.end()?24u:unsigned(metric->second.advance);
        }
        const auto fitted=std::min(cell,max_width*24/units);
        if(!fitted)return false;
        if(fitted!=cell) {
            scope.caption_cell=cell;
            scope.caption_anchor=ld32(o+8);
            cell=fitted;
        }
    }
    if(!span(draw.pointer,draw.target.size()))return false;
    const auto *scratch=ram_access_range(draw.pointer,draw.target.size());
    state.composed_saved.assign(scratch,scratch+draw.target.size());
    state.scopes.push_back(scope);
    for(std::size_t i=0;i<draw.target.size();++i)st8(draw.pointer+i,draw.target[i]);
    st32(o,draw.pointer);
    if(scope.caption_cell)st16(o+22,cell);
    state.composed_draw=std::move(draw);++stats.draws;++stats.matched;state.targets[row].seen=true;
    return true;
}

bool begin_reward_heading(const Cpu &c,std::uint32_t o) {
    constexpr unsigned widget=0x4a4788,name_table=0x6f2620,enemy_count=171;
    constexpr unsigned suffix_table=0x8bc0b0,suffix_base=0xa79b60;
    constexpr unsigned result_count=432,row_base=96,row_size=96,name_offset=12,name_capacity=23;
    const auto sp=c.r[29].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional ||
       c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=widget ||
       o!=sp+464 || !span(sp,2272) || ld64(sp+2216)!=0x1163f4 ||
       ld64(sp+2256)!=0x323e8c || ld16(widget+12)!=15)return false;

    // The producer at 323b68 formats the name and optional A–D suffix into
    // a result row. The Type 15 widget carries that copy, losing its ELF key.
    const auto owner=ld64(sp+2248), index=ld64(sp+2192);
    if(owner>=kRamSize || !span(std::uint32_t(owner),result_count+2) || index>=4 ||
       index>=ld16(owner+result_count))return false;
    const auto result=std::uint32_t(owner)+row_base+row_size*unsigned(index);
    const auto source=result+name_offset;
    if(result+row_size>kRamSize || ld32(widget+24)!=source || ld32(o)!=source)return false;
    const auto enemy=ld16(result+8);
    // The retail producer sign-extends the variant at 323b48 and loads
    // table[variant+1] in the formatter's delay slot at 323b6c. A single
    // enemy stores -1; variants 0 through 3 are the letters A through D.
    const auto suffix_index=unsigned(std::int16_t(ld16(result+10))+1);
    if(enemy>=enemy_count || suffix_index>=5)return false;
    const auto suffix=ld32(suffix_table+4*suffix_index);
    if(suffix!=suffix_base+8*suffix_index)return false;
    const auto suffix_size=suffix_index?2u:0u;
    if((suffix_index && (ld8(suffix)!=0x82 || ld8(suffix+1)!=0x5f+suffix_index)) || ld8(suffix+suffix_size))return false;

    const auto row=find_source(ld32(name_table+64*enemy));
    if(row==state.targets.size())return false;
    const auto &name=state.targets[row];
    const auto *suffix_bytes=ram_access_range(suffix,suffix_size+1);
    if(name.external || name.format || !name.controls.empty() || !recipe_plain_name(name.target) ||
       name.original.size()+suffix_size>name_capacity ||
       !equal(source,std::span(name.original).first(name.original.size()-1)) ||
       !equal(source+name.original.size()-1,{suffix_bytes,suffix_size+1}))return false;

    // The adjacent Type 25 header plate is 206 pixels wide. Leave the same
    // inset on both sides while preserving the original vertical cell.
    constexpr unsigned plate=widget-48;
    const auto inset=int(ld16(widget+4))-int(ld16(plate+4));
    if(ld16(plate+12)!=25 || ld32(plate+16)!=206 || inset!=2 ||
       (ld8(o+4)&15) || ld16(o+26) || ld16(o+48) || ld16(o+174)!=100 || ld16(o+176)!=100)return false;
    auto heading=name.target;
    heading.pop_back();
    heading.insert(heading.end(),suffix_bytes,suffix_bytes+suffix_size+1);
    return draw_composed_heading(c,o,source,row,std::move(heading),(206-2*inset)*16);
}

constexpr unsigned attack_template=0x4a3b28, attack_widget_stride=48;
constexpr unsigned attack_cell=20*16, attack_inset=27, attack_shadow_x=2, attack_max_width=640;
struct AttackCaptionLayout {unsigned plate_width, cell, ink_width;};

// Share one width policy between the plate producer and both type-16 text
// passes. The last glyph still has a full quad; the previous ones advance
// by the same fixed-point metrics used by 1321d4. Reserve the authored +2 px
// shadow offset symmetrically so the foreground keeps its original center.
AttackCaptionLayout attack_caption_layout(const Target &t) {
    const auto count=t.ordinary.size();
    if(t.external || t.format || !count || count>=100 || !t.controls.empty() || t.target.size()!=2*count+1)return {};
    std::array<unsigned,99> advances{};
    for(std::size_t i=0;i<count;++i) {
        if(t.ordinary[i]!=2*i)return {};
        const auto pair=std::uint16_t(t.target[2*i]*256+t.target[2*i+1]);
        const auto m=glyph_metric(pair);
        advances[i]=state.proportional && m!=state.metrics.end()?unsigned(m->second.advance):24;
    }
    const auto ink_width=[&](unsigned cell) {
        auto width=cell;
        for(std::size_t i=0;i+1<count;++i)width+=proportional_advance(cell,100,advances[i]);
        return width;
    };
    const auto plate_width=[](unsigned ink) {
        // Original `320 - width/2` is integer. An even width keeps both caps
        // equidistant from the original anchor at every stage of the fade.
        return (((ink+31)/32)*2)+2*(attack_inset+attack_shadow_x);
    };
    // The banner's plate may grow with the caption, but its font is a
    // property of the attack-title role. Do not horizontally squash an
    // individual long name (height remained at the stock cell before).
    const auto ink=ink_width(attack_cell),plate=plate_width(ink);
    if(plate>attack_max_width)return {};
    return {plate,attack_cell,ink};
}

bool attack_caption_pass(const Cpu &c,std::uint32_t o) {
    const auto sp=c.r[29].w[0], w=c.r[21].w[0];
    return c.r[31].d[0]==0x117640 && (w==attack_template+attack_widget_stride || w==attack_template+2*attack_widget_stride) &&
           o==sp+656 && span(sp,2344) && ld64(sp+2216)==0x1163f4 && ld64(sp+2256)==0x11907c &&
           ld64(sp+2272)==0x11e4e8 && ld64(sp+2304)==0x11e430 && ld64(sp+2336)==0x2b99e4 &&
           ld32(0x2b99dc)==(0x0c000000|(0x11e3d4/4));
}
bool fit_attack_caption(const Cpu &c,const Target &t,Scope &s) {
    const auto sp=s.sp, o=s.object, w=c.r[21].w[0];
    const auto owner=ld64(sp+2288); // 11e444 saved s0 from 11e3d4, also saved by 11e3d4
    if(owner>=kRamSize || owner!=ld64(sp+2320) || !span(std::uint32_t(owner),128) || t.external ||
       ld32(owner)!=attack_template || ld32(owner+0x60)!=1 || ld32(owner+0x64)!=0x00010000 ||
       ld32(owner+0x6c)!=0x00030001 || ld32(owner+0x74)!=0x00030002 ||
       ld32(owner+0x70)!=t.source || ld32(owner+0x78)!=t.source || ld32(w+24)!=t.source || ld16(w+12)!=16)
        return false;

    const auto plan=attack_caption_layout(t);
    const auto plate_width=ld32(owner+0x68), x=ld32(o+8);
    const auto origin=(1728+ld16(owner+8))*16u;
    if(!plan.plate_width || plan.plate_width!=plate_width || ld16(owner+8)!=320u-plate_width/2 ||
       ld32(attack_template+16)!=plate_width || ld16(attack_template+attack_widget_stride+4)!=plate_width/2 ||
       ld16(attack_template+2*attack_widget_stride+4)!=plate_width/2+attack_shadow_x ||
       c.r[22].d[0]!=origin || x!=origin+ld16(w+4)*16u || ld16(o+22)!=attack_cell || ld16(o+24)!=attack_cell ||
       (ld8(o+4)&0xf)!=1 || ld16(o+26) || ld16(o+174)!=100 || t.ordinary.size()>=ld8(o+30))
        return false;
    s.caption_anchor=x;s.caption_cell=attack_cell;
    // Keep stock centering/renderer; compensate its fixed-width estimate.
    st32(o+8,x+unsigned(t.ordinary.size())*plan.cell/2-plan.ink_width/2);
    st16(o+22,std::uint16_t(plan.cell));
    return true;
}

// The unmeasured style-1 retail path subtracts count*D/2 (1325d0),
// but 1321d4 advances the translated glyphs proportionally. Correct its
// anchor for any bound, fully revealed single-line widget, not just
// attack names. A measured row already owns its width and must NOT shift.
// Attack passes retain their stricter plate/width owner and cannot reach
// this general adjustment through a failed/mismatched attack descriptor.
bool fit_centered_widget(const Cpu &c,const Target &t,Scope &s) {
    if(!state.proportional || t.external || t.format || !t.controls.empty() || s.flow ||
       c.r[31].w[0]!=0x117640)return false;
    const auto o=s.object,sp=s.sp,w=c.r[21].w[0];
    if(!span(o,180) || !span(w,48) || !span(sp,2224) || (sp&15u) ||
       w==attack_template+attack_widget_stride || w==attack_template+2*attack_widget_stride ||
       ld32(w+24)!=t.source || ld32(o)!=t.source ||
       ld8(o+4)!=17 || ld8(o+31)!=255 || ld16(o+48) || ld16(o+26) ||
       ld16(o+174)!=100 || ld16(o+176)!=100)return false;
    const unsigned type=ld16(w+12);
    if((type!=15 && type!=16) || o!=sp+(type==15?464u:656u))return false;
    const unsigned cell=ld16(o+22),columns=ld8(o+30);
    const auto count=t.ordinary.size();
    if(!cell || cell>512 || !count || count>=columns || t.target.size()!=2*count+1 ||
       flow::stock_plain_rows(t.original,columns)!=1)return false;
    const auto anchor=ld32(o+8);
    const auto expected=std::int64_t(c.r[22].w[0])+std::int64_t(std::int16_t(ld16(w+4)))*16;
    if(expected<0 || expected>UINT32_MAX || anchor!=unsigned(expected))return false;
    std::uint64_t width=cell;
    for(std::size_t i=0;i<count;++i) {
        if(t.ordinary[i]!=2*i)return false;
        const auto pair=std::uint16_t(t.target[2*i]*256u+t.target[2*i+1]);
        const auto m=glyph_metric(pair);
        if(scalar(pair) && m==state.metrics.end())return false;
        if(i+1<count)width+=m==state.metrics.end()?cell:proportional_advance(cell,100,unsigned(m->second.advance));
    }
    const auto stock=std::uint64_t(count)*cell;
    if(width>stock || anchor>UINT32_MAX-(stock/2-width/2))return false;
    s.caption_anchor=anchor;s.caption_cell=cell;
    st32(o+8,unsigned(anchor+stock/2-width/2));
    return true;
}

void metric(Cpu &c,std::uint32_t pc) {
    if(!state.proportional)return;
    const auto text=c.r[pc==0x1321d4?17:16].w[0],context=c.r[pc==0x1321d4?16:29].w[0];
    if(!span(text,180)||!span(context,64))return;
    if(auto *b=find_copy(text)) {
        require(pc!=0x132c0c && std::any_of(state.scopes.begin(),state.scopes.end(),[&](auto &s){return s.object==text&&s.copy_generation==b->generation;}),
            "UI copied-dialogue metric scope/threshold drift; terminate session");
        // Count the real ordinary consumer, but DO NOT set its advance: the
        // original core owns this derived word-layout and validates its tokens.
        const auto current=ld32(context+36);
        require(current>=b->pointer && std::uint64_t(current)+2<=std::uint64_t(b->pointer)+b->layout.size()-1 && equal_token(b->pointer,current,b->layout),
            "UI copied-dialogue metric pointer drift; terminate session");
        if(scalar(std::uint16_t(ld8(current)*256+ld8(current+1))))++stats.metric_advances;
        return;
    }
    auto start=ld32(text),current=ld32(context+36);
    for(const auto &scope:state.scopes)if(scope.object==text && scope.flow) {
        const auto &fit=*scope.flow->fit;
        const auto &layout=fit.layout;
        require(start==scope.pointer && equal_owned(scope.flow->layout_proof,start,layout.bytes) && equal_token(start,current,layout.bytes) &&
                ld16(text+22)==fit.cell_x && ld16(text+24)==fit.cell_y && !ld16(text+26) &&
                ld16(text+28)==fit.gap && ld8(text+30)==255 &&
                ld16(text+174)==100 && ld16(text+176)==100 && ld16(context+60)==100 &&
                c.r[15].w[0]==fit.cell_x && current>=start,
                "UI derived flow scope/geometry drift; terminate session");
        const auto at=std::lower_bound(layout.offsets.begin(),layout.offsets.end(),current-start);
        require(at!=layout.offsets.end() && *at==current-start,
                "UI derived flow metric token drift; terminate session");
        c.r[15].sd[0]=layout.advances[at-layout.offsets.begin()];
        if(scalar(std::uint16_t(ld8(current)*256u+ld8(current+1))))++stats.metric_advances;
        return;
    }
    for(const auto &scope:state.scopes)if(scope.object==text && scope.help_page!=~0u) {
        const auto &page=state.help_pages.at(scope.help_page);
        require(pc!=0x132c0c && start==page.pointer && equal_owned(page.layout_proof,start,page.layout.bytes) && equal_token(start,current,page.layout.bytes) &&
                ld16(text+22)==page.cell*16 && ld16(text+24)==page.cell*16 && !ld16(text+26) &&
                ld16(text+28)==page.gap*16 && ld8(text+30)==255 &&
                ld16(text+174)==100 && ld16(text+176)==100 && ld16(context+60)==100 &&
                c.r[15].w[0]==page.cell*16,"Help derived metric scope/geometry drift; terminate session");
        const auto offset=current-start;
        const auto at=std::lower_bound(page.layout.offsets.begin(),page.layout.offsets.end(),offset);
        require(current>=start && at!=page.layout.offsets.end() && *at==offset,
                "Help derived metric token drift; terminate session");
        c.r[15].sd[0]=page.layout.advances[at-page.layout.offsets.begin()];++stats.metric_advances;return;
    }
    const auto apply=[&](const Target &t) {
        require(equal_owned(t.target_proof,start,t.target) && equal_token(start,current,t.target),"published UI/choice buffer drift; terminate session");
        require(current>=start && std::binary_search(t.ordinary.begin(),t.ordinary.end(),current-start),"UI metric token provenance drift; terminate session");
        auto pair=std::uint16_t(ld8(current)*256+ld8(current+1));
        auto it=glyph_metric(pair);
        if(it==state.metrics.end())return; // Japanese/fullwidth glyph remains native.
        auto d=ld16(text+22),scale=ld16(context+60);
        require(d>0 && scale>0 && scale<=1000 && c.r[15].w[0]==std::uint32_t(d)*scale/100,"UI metric geometry/advance drift; terminate session");
        c.r[15].sd[0]=proportional_advance(d,scale,unsigned(it->second.advance));
        ++stats.metric_advances;
    };
    if(!state.composed_saved.empty() && start==state.composed_draw.pointer) {
        require(std::any_of(state.scopes.begin(),state.scopes.end(),[&](const auto &s){return s.composed_heading&&s.object==text;}),
                "Composed heading metric escaped its widget frame; terminate session");
        apply(state.composed_draw);return;
    }
    if(state.base && start>=state.base) {
        const auto row=indexed_row(state.static_blob_offsets,start-state.base);
        if(row!=state.targets.size()) {
            const auto &t=state.targets[row];
            if(t.live && t.pointer==start){apply(t);return;}
        }
    }
    if(const auto it=state.dynamic_pointers.find(start);it!=state.dynamic_pointers.end()) {
        const auto &t=state.targets[it->second];
        if(t.live && t.pointer && t.pointer==start && !t.format)apply(t);
    }
}
void end(Cpu &c,std::uint32_t pc) {
    const auto frame=pc==0x132e34?2176u:2160u;
    for(std::size_t i=state.scopes.size();i-- > 0;) {
        const auto &s=state.scopes[i];if(s.frame!=frame || s.sp!=c.r[29].w[0]+frame)continue;
        require(c.r[16].w[0]==s.object && ld32(s.object)==s.pointer,"UI scope object/pointer drift; terminate session");
        if(s.flow) {
            const auto &run=*s.flow;const auto &fit=*run.fit;
            require(equal(s.pointer,fit.layout.bytes) && equal(s.original,state.targets[s.target].original) &&
                    ld16(s.object+22)==fit.cell_x && ld16(s.object+24)==fit.cell_y &&
                    ld16(s.object+28)==fit.gap && ld8(s.object+30)==255,
                    "UI derived flow end drift; terminate session");
            st32(s.object,s.original);st16(s.object+22,run.d);st16(s.object+24,run.h);
            st16(s.object+28,run.gap);st8(s.object+30,run.columns);
            if(frame==2160 && fit.cell_y!=run.h)st32(s.object+12,run.y);
            if(frame==2160)
                for(unsigned at=0;at<s.help_layout.size();++at)st8(s.object+48+at,s.help_layout[at]);
            for(unsigned at=0;at<fit.layout.bytes.size();++at)st8(s.pointer+at,0);
        } else if(s.help_page!=~0u) {
            const auto &page=state.help_pages.at(s.help_page);
            require(equal(s.pointer,page.layout.bytes) && equal(s.original,state.targets[s.target].original) &&
                    ld8(s.object+30)==255,"Help derived scope buffer drift; terminate session");
            st32(s.object,s.original);st8(s.object+30,s.help_columns);
            st16(s.object+22,s.help_cell);st16(s.object+24,s.help_cell);st16(s.object+28,s.help_gap);
            for(unsigned at=0;at<s.help_layout.size();++at)st8(s.object+48+at,s.help_layout[at]);
        } else if(s.copy_generation) {
            auto *b=find_copy(s.object);
            require(b && b->generation==s.copy_generation,"UI copied-dialogue scope generation drift; terminate session");
        } else if(s.composed_heading) {
            require(equal(s.pointer,state.composed_draw.target) && state.composed_draw.pointer==s.pointer &&
                    state.composed_saved.size()==state.composed_draw.target.size(),"Composed heading scoped bytes drift; terminate session");
            st32(s.object,s.original);
            if(s.caption_cell)st16(s.object+22,s.caption_cell);
            for(std::size_t at=0;at<state.composed_saved.size();++at)st8(s.pointer+at,state.composed_saved[at]);
            state.composed_saved.clear();state.composed_draw={};
        } else {
            require(equal(s.pointer,state.targets[s.target].target),"UI scoped immutable buffer drift; terminate session");
            st32(s.object,s.original);
            if(s.caption_cell) {
                st32(s.object+8,s.caption_anchor);
                st16(s.object+22,s.caption_cell);
            }
        }
        state.scopes.erase(state.scopes.begin()+i);return;
    }
}

namespace ui = ::at1::native_ui;
namespace coordinates = ::at1::ui_coordinates::source;

thread_local ::at1::text_renderer::GlyphCache label_renderer, dialogue_renderer;
std::optional<at1_text::NativeFontConfig> translated_dialogue_font;
#ifdef _WIN32
namespace fonts = at1_text::font_backend;
bool label_outline(char32_t ch,ui::HighGlyph &tile,int &advance,fonts::LabelFont role) {
    at1_text::NativeGlyphMetrics metrics;
    std::string why;
    if(!fonts::rasterize_label(ch,tile,why,metrics,role)) {
        std::fprintf(stderr,"[at1-ui] outline glyph U+%04X refused: %s\n",unsigned(ch),why.c_str());
        return false;
    }
    advance=metrics.advance;return true;
}
bool bundled_label_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    return label_outline(ch,tile,advance,fonts::LabelFont::menu);
}
bool selected_dialogue_outline(char32_t ch,ui::HighGlyph &tile,int &advance) {
    return label_outline(ch,tile,advance,fonts::LabelFont::translated_dialogue);
}
#endif
bool bundled_label_glyph(char32_t ch,ui::LabelGlyph &out) {
    return label_renderer.glyph(ch,out);
}
#ifdef _WIN32
bool selected_dialogue_glyph(char32_t ch,ui::LabelGlyph &out) {
    return dialogue_renderer.glyph(ch,out);
}
#endif
// Controlled font seam for the AOT producer/consumer fixture.
ui::LabelRaster label_font=bundled_label_glyph;
thread_local ui::LabelRaster dialogue_font_override{};
ui::LabelRaster dialogue_raster(unsigned text) {
    if (ld32(text) != text-64+244 && translated_dialogue_font)
        return dialogue_font_override; // A refused face retains the normal translated tiles.
    return label_font;
}

// Edited labels are owned UTF-8 data, not alternate guest source pointers.
// The EE owner loads once at startup; all successful native draws stay on it.
// Exact stock type-16 value identities; the generated catalog and caller
// chain still have to authenticate the source before these edits apply.
struct SystemLabelKey { std::string_view key; std::uint32_t source; };
constexpr SystemLabelKey system_label_keys[]{
    {"system.instant",0xa369d0},
    {"system.character-by-character",0xa369e0},
    {"system.off",0xa79578},
    {"system.on",0xa79580},
};
struct LabelEdits {
    std::array<std::u32string,14> field;
    std::array<std::u32string,8> actor;
    std::array<std::u32string,11> speaker;
    std::array<std::u32string,std::size(system_label_keys)> system;
};
thread_local LabelEdits label_edits;

std::size_t speaker_edit_index(unsigned id) {
    if(id>=1 && id<=10) return id-1;
    if(id==49) return 10;
    return label_edits.speaker.size();
}

std::u32string &label_edit_row(LabelEdits &edits,std::string_view key) {
    if (key.starts_with("system.")) {
        for (std::size_t i=0;i<std::size(system_label_keys);++i)
            if (system_label_keys[i].key==key) return edits.system[i];
        require(false,"unknown native System label edit key");
    }
    const bool field=key.starts_with("field."), speaker=key.starts_with("speaker.");
    require(field || speaker || key.starts_with("actor."),"unknown native label edit group");
    key.remove_prefix(speaker?8:6);
    unsigned id=0;
    const auto parsed=std::from_chars(key.data(),key.data()+key.size(),id);
    require(parsed.ec==std::errc{} && parsed.ptr==key.data()+key.size() &&
            (key.size()==1 || key.front()!='0'),"invalid native label edit ID");
    if(speaker) {
        const auto at=speaker_edit_index(id);
        require(at<edits.speaker.size(),"unknown native speaker edit ID");
        return edits.speaker[at];
    }
    auto rows=field ? std::span<std::u32string>(edits.field) : std::span<std::u32string>(edits.actor);
    const unsigned base=field?4:0;
    require(id>=base && id-base<rows.size(),"unknown native label edit ID");
    return rows[id-base];
}

std::u32string_view system_label_edit(std::uint32_t source) {
    for (std::size_t i=0;i<std::size(system_label_keys);++i)
        if (system_label_keys[i].source==source) return label_edits.system[i];
    return {};
}

void parse_label_edits(std::string_view input) {
    if(input.starts_with("\xef\xbb\xbf")) input.remove_prefix(3);
    require(::at1::utf8::valid(input) && input.find('\0')==std::string_view::npos,"invalid native label edit UTF-8");
    const auto line=[&]() {
        const auto end=input.find('\n');
        auto part=input.substr(0,end);
        input.remove_prefix(end==std::string_view::npos?input.size():end+1);
        if(part.ends_with('\r'))part.remove_suffix(1);
        return part;
    };
    require(line()=="AT1-NATIVE-LABELS-1","native label edit header");
    LabelEdits next;
    while(!input.empty()) {
        auto row=line();
        if(row.empty() || row.starts_with('#')) continue;
        const auto eq=row.find('=');
        require(eq!=std::string_view::npos,"native label edit requires key=value");
        auto &value=label_edit_row(next,row.substr(0,eq));
        require(value.empty(),"duplicate native label edit ID");
        require(::at1::utf8::decode(row.substr(eq+1),21,value)==::at1::utf8::Error::none &&
                std::any_of(value.begin(),value.end(),[](char32_t ch){return ch!=U' ' && ch!=0x3000;}),
                "invalid UTF-8, empty or overlong native label edit");
        require(std::all_of(value.begin(),value.end(),[](char32_t ch) {
            return (ch>=0x20 && ch<0x7f) || ch==U'…' || ch==U'—' || ch==U'«' || ch==U'»' ||
                   (ch>=0x0400 && ch<=0x045f) || (ch>=0x3000 && ch<=0x30ff) ||
                   (ch>=0x3400 && ch<=0x9fff) || (ch>=0xff01 && ch<=0xffef);
        }),"unsupported native label edit character");
    }
    label_edits=std::move(next);
}

void load_label_edits() {
    label_edits={};
    // PLAYER enters the selected user-data folder before starting the EE.
    const std::filesystem::path file="native-labels.at1text";
    std::error_code ec;
    const auto status=std::filesystem::symlink_status(file,ec);
    if(status.type()==std::filesystem::file_type::not_found && (!ec || ec==std::errc::no_such_file_or_directory))
        return;
    try {
        require(!ec && std::filesystem::is_regular_file(status),"native label edits must be a regular file");
        const auto bytes=read(file,8192);
        require(!bytes.empty(),"empty native label edit file");
        parse_label_edits({reinterpret_cast<const char*>(bytes.data()),bytes.size()});
    } catch(const std::exception &e) {
        std::fprintf(stderr,"[at1-ui] native-labels.at1text rejected: %s\n",e.what());
    }
}

constexpr unsigned dialogue_caller=0x13e8c0, dialogue_loop=0x13e9c0;
constexpr unsigned dialogue_frame=2160, dialogue_mark=2100, dialogue_count=2104;
constexpr unsigned dialogue_signature=0xd1a1090e;
constexpr unsigned max_dialogue_glyphs=(2096-64)/10;

bool dialogue_owner(std::uint32_t frame,std::uint32_t text) {
    return text>=copy_base+64 && text<copy_base+copy_stride*copy_count &&
        (text-copy_base-64)%copy_stride==0 && span(frame,dialogue_frame+80) &&
        ld64(frame+2144)==dialogue_caller && ld64(frame+dialogue_frame+64)==dialogue_loop &&
        ld16(text-64)!=0xffff && !ld8(text-64+19);
}
char32_t dialogue_scalar(std::uint16_t pair,std::span<const MenuCodepoint> pairs) {
    if(auto ch=scalar(pair)) return ch;
    const auto row=std::lower_bound(pairs.begin(),pairs.end(),pair,
        [](const auto &v,std::uint16_t code){return v.pair<code;});
    return row!=pairs.end()&&row->pair==pair ? row->scalar : 0;
}
// An admitted prefix includes its terminator; zero means the stock path.
std::size_t dialogue_tokens(std::span<const std::uint8_t> bytes,std::span<const MenuCodepoint> pairs,bool translated, ui::LabelRaster raster) {
    unsigned glyphs=0;
    for(std::size_t i=0;i<bytes.size();) {
        if(!bytes[i]) return i+1;
        if(bytes.size()-i<2) return 0;
        if(bytes[i]>=0x80) {
            const auto pair=std::uint16_t(bytes[i]*256u+bytes[i+1]);
            const auto owned=scalar(pair);
            // A selected Cyrillic face owns only injected glyph codes. Mixed
            // stock/owned runs use the existing tile writer, not a substitute
            // face for the original Japanese glyphs.
            if(translated && translated_dialogue_font && !owned) return 0;
            const auto ch=owned ? owned : dialogue_scalar(pair,pairs);
            if(!bytes[i+1] || (!translated&&scalar(pair)) || !ch ||
               ++glyphs>max_dialogue_glyphs) return 0;
            // A retail codepoint does not prove that the selected bundled face
            // has an outline (Mplus lacks, for example, CP932 9CD4 / U+615F).
            // Admit the entire line before retiring any guest glyph. The EE
            // font cache retains immutable tiles and negative lookups, so this
            // token scan never rerasterizes an already encountered character.
            ui::LabelGlyph glyph;
            if(!raster(ch,glyph) || !glyph.tile) return 0;
            const auto &b=glyph.ink;
            if(b.x0<b.x1 && b.y0<b.y1 && (b.x0<0 || b.x1>96 || b.y0<0 || b.y1>96)) return 0;
            i+=2;continue;
        }
        const std::string_view tail(reinterpret_cast<const char *>(bytes.data()+i),bytes.size()-i);
        if(tail.starts_with("CR") || tail.starts_with("1X")) { i+=2;continue; }
        // Keep the actual colour handler and its flush of the (now empty) old batch.
        constexpr std::string_view colors[]={"CLBK","CLRE","CLGR","CLBL","CLNR","CLR1","CLG1","CLP1"};
        if(std::any_of(std::begin(colors),std::end(colors),[&](auto color){return tail.starts_with(color);})) {
            i+=4;continue;
        }
        return 0; // sprites, shake, legacy ASCII and other controls are not this lane
    }
    return 0;
}

// This is immutable logical text ink, not a retained frame or a draw
// receipt. Stable internal faces may reuse only an exact AOT journal.
// Changing prefixes and opacity reuse individual glyph coverage tiles.
struct DialogueInk {
    struct Glyph {
        std::uint32_t rgba{};
        int x16{},y16{};
        char32_t scalar{};
        bool operator==(const Glyph &) const = default;
    };
    struct Key {
        std::array<Glyph,max_dialogue_glyphs> glyphs;
        unsigned count{},cell_x{},cell_y{};
        ui::LabelRaster raster{};
        std::uint64_t font_generation{};
        std::span<const Glyph> used() const { return std::span(glyphs).first(count); }
        bool matches(const Key &other) const {
            return raster==other.raster && font_generation==other.font_generation && cell_x==other.cell_x && cell_y==other.cell_y &&
                   std::ranges::equal(used(),other.used());
        }
    };
    Key key;
    ui::Canvas canvas;
};
constexpr unsigned translated_dialogue_bound=4096;
struct DialogueSourceProof {
    std::array<std::uint8_t,translated_dialogue_bound> bytes{};
    std::size_t size{};
    ui::LabelRaster raster{};
    std::uint64_t font_generation{};
};
struct DialogueCache {
    std::shared_ptr<const DialogueInk> ink;
    std::array<DialogueSourceProof,copy_count> sources;
};
thread_local DialogueCache dialogue_cache;
thread_local std::uint64_t dialogue_ink_font_epoch{};

std::uint64_t immutable_dialogue_face(ui::LabelRaster raster) {
    if(raster==bundled_label_glyph && label_renderer.ready())return label_renderer.generation();
#ifdef _WIN32
    if(raster==selected_dialogue_glyph && dialogue_renderer.ready())return dialogue_renderer.generation();
#endif
    return 0;
}

bool admit_dialogue_tokens(unsigned slot,std::span<const std::uint8_t> bytes,
                           std::span<const MenuCodepoint> pairs,bool translated,ui::LabelRaster raster) {
    // Only a selected internal face drawing private codes is independent of
    // the caller's CP932 table. Keep stock/mixed text and mutable providers
    // on the original preflight. The caller still authenticates the live slot
    // and published layout before this proof, even after slot reuse or RAM
    // restore. Proofs cover content only, never a guest pointer or draw state.
    const auto font_generation=immutable_dialogue_face(raster);
    auto *proof=translated && translated_dialogue_font && font_generation
        ? &dialogue_cache.sources[(slot-copy_base)/copy_stride] : nullptr;
    if(proof && proof->raster==raster && proof->font_generation==font_generation && proof->size && proof->size<=bytes.size() &&
       std::memcmp(proof->bytes.data(),bytes.data(),proof->size)==0) return true;
    const auto size=dialogue_tokens(bytes,pairs,translated,raster);
    if(proof && size) {
        std::copy_n(bytes.begin(),size,proof->bytes.begin());
        proof->size=size;
        proof->raster=raster;
        proof->font_generation=font_generation;
    }
    return size!=0;
}

bool paint_dialogue(unsigned frame,unsigned text,std::span<const MenuCodepoint> pairs,bool &native_canvas) {
    const auto submit=ui::submitter.load();
    const auto raster=dialogue_raster(text);
    if(!submit || !raster) return false;
    const unsigned count=ld32(frame+dialogue_count);
    if(count>max_dialogue_glyphs)return false;
    const auto font_epoch=dialogue_ink_font_epoch;
    DialogueInk::Key key;
    key.raster=raster;key.font_generation=immutable_dialogue_face(raster);
    key.cell_x=ld16(text+22);
    key.cell_y=ld16(text+24);
    bool reusable=key.font_generation!=0;
    for(unsigned i=0;i<count;++i) {
        const auto entry=frame+64+i*10;
        const auto rgba=std::uint32_t(ld16(entry))|(std::uint32_t(ld16(entry+2))<<16);
        if(!(rgba>>24))continue;
        reusable &= (rgba>>24)==128;
        key.glyphs[key.count++]={rgba,int(ld16(entry+4))-coordinates::gs_origin_x*16,
            int(ld16(entry+6))-coordinates::gs_origin_y*16,dialogue_scalar(ld16(entry+8),pairs)};
    }
    if(const auto saved=reusable ? dialogue_cache.ink : nullptr; saved && saved->key.matches(key)) {
        auto canvas=saved->canvas;
        canvas.visual_owner={ui::VisualProducer::dialogue,text-64,0};
        native_canvas=submit(std::move(canvas)); // ordered native draw, geometry shared
        return native_canvas;
    }

    std::vector<::at1::text_renderer::PlacedGlyph> ink;
    ink.reserve(key.count);
    for(const auto &entry:key.used()) {
        ui::LabelGlyph glyph;
        if(!raster(entry.scalar,glyph) || !glyph.tile)return false;
        ink.push_back({std::move(glyph),entry.x16,entry.y16,entry.rgba});
    }
    ui::Canvas canvas;
    if(!::at1::text_renderer::make_dialogue_ink(ink,key.cell_x,key.cell_y,
            {0,0,coordinates::width,coordinates::height},canvas,
            immutable_dialogue_face(raster)))return false;
    // Empty ink deliberately draws nothing and needs no output allocation.
    if(!canvas.width)return true;
    canvas.visual_owner={ui::VisualProducer::dialogue,text-64,0};
    if(!submit(canvas))return false;
    native_canvas=true;
    if(reusable && font_epoch==dialogue_ink_font_epoch) try {
        dialogue_cache.ink=std::make_shared<DialogueInk>(DialogueInk{std::move(key),std::move(canvas)});
    } catch(const std::bad_alloc &) { /* Cache allocation cannot revoke an accepted draw. */ }
    return true;
}

// These labels already belong to the native UI consumer. Preserve the
// existing per-draw authentication/admission, but keep successful, identical
// instance geometry on the EE owner rather than repeating glyph layout.
// All coverage and outline composition belongs to the GPU. Space/clip remain logical: the renderer still
// projects and clips each submission against that frame's actual drawable.
// The bundled face is immutable until prepare_label_font() resets it;
// externally installed/mutable providers do not share cached coverage.
struct PreparedLabel {
    std::u32string text;
    ui::LabelRole role;
    int phase_x,phase_y,cell16;
    std::array<int,4> speaker_clip{};
    ui::Canvas local;
    std::uint64_t font_generation{};
    bool matches(std::u32string_view value,ui::LabelRole r,int x,int y,int cell,std::array<int,4> clip_key) const {
        return role==r && phase_x==x && phase_y==y && cell16==cell && text==value &&
            speaker_clip==clip_key && font_generation==label_renderer.generation();
    }
};
thread_local std::list<PreparedLabel> prepared_labels;

const ui::Canvas *prepare_label(std::u32string_view text,ui::LabelRole role,int x,int y,
                                coordinates::Rect clip,std::uint32_t color,unsigned opacity,
                                ui::Canvas &scratch,int cell=0,bool *speaker_width_exceeded=nullptr,bool speaker_extended=false) {
    if(color>0xffffffu || !opacity || opacity>128)return nullptr;
    const bool reusable=label_font==bundled_label_glyph && label_renderer.ready();
    const int origin_x=int(coordinates::floor_div(x,16)),origin_y=int(coordinates::floor_div(y,16));
    const auto phase_x=x-origin_x*16,phase_y=y-origin_y*16;
    const auto clip_key=speaker_extended
        ? std::array{clip.left-origin_x,clip.top-origin_y,clip.right-origin_x,clip.bottom-origin_y}
        : std::array<int,4>{};
    const auto visible=[&]{
        if(!scratch.ink || !scratch.ink->max_label_alpha4 ||
           scratch.x<clip.left || scratch.y<clip.top ||
           scratch.x+int(scratch.width)>clip.right || scratch.y+int(scratch.height)>clip.bottom)return false;
        const auto a=scratch.ink->max_label_alpha4;
        return (scratch.ink->mode==ui::OutlineMode::speaker?
            (((a*128+7)/15)*opacity+64)/128:(a*opacity+7)/15)!=0;
    };
    if(reusable) {
        const auto found=std::find_if(prepared_labels.begin(),prepared_labels.end(),[&](const auto &entry){
            return entry.matches(text,role,phase_x,phase_y,cell,clip_key);
        });
        if(found!=prepared_labels.end()) {
            scratch=found->local;scratch.x+=origin_x;scratch.y+=origin_y;
            scratch.ink_rgb=color;scratch.ink_opacity=opacity;
            prepared_labels.splice(prepared_labels.begin(),prepared_labels,found);
            return visible()?&scratch:nullptr;
        }
    }
    if(!::at1::text_renderer::make_label_ink(text,role,x,y,clip,color,label_font,scratch,cell,reusable,speaker_width_exceeded) ||
       !visible())return nullptr;
    scratch.ink_opacity=opacity;
    if(reusable) {
        auto local=scratch;local.x-=origin_x;local.y-=origin_y;local.ink_rgb=0;local.ink_opacity=128;
        prepared_labels.emplace_front(PreparedLabel{std::u32string(text),role,phase_x,phase_y,cell,clip_key,
            std::move(local),label_renderer.generation()});
        while(prepared_labels.size()>32)prepared_labels.pop_back();
    }
    return &scratch;
}

bool menu_canvas(const MenuLabel &label,std::span<const MenuCodepoint> pairs,std::uint32_t o,std::uint32_t owner,
                 ui::LabelRole role,coordinates::Rect clip,std::u32string_view edit={},int wide_dx=0) try {
    const auto submit=ui::submitter.load();
    if (!submit || ld16(o+20) || ld16(o+26) || ld16(o+28) || ld8(o+31)!=255 ||
        ld8(o+4)!=(ui::label_style(role).centered?17:16)) return false;
    std::array<std::uint8_t,17> original{};
    std::size_t size=0;
    for (auto p:label.pairs) if (p) { original[size++]=p>>8;original[size++]=p&255; }
    const auto source_bytes=std::span(original).first(size+1);
    if (!equal(label.source,source_bytes)) return false;
    const auto x=ld32(o+8),y=ld32(o+12);
    constexpr auto ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if (x<ox || x>=ox+coordinates::width*16 || y<oy || y>=oy+coordinates::height*16) return false;
    const auto opacity=ld8(o+19);
    if (!opacity) return true; // Intentional hide, not a failed visible draw.
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    const auto color=rgb(ld8(o+16))|(rgb(ld8(o+17))<<8)|(rgb(ld8(o+18))<<16);
    ui::Canvas canvas;
    const auto paint=[&](std::u32string_view value) {
        const auto *prepared=prepare_label(value,role,int(x-ox),int(y-oy),clip,color,opacity,canvas);
        canvas.visual_owner={ui::VisualProducer::menu_label,owner,0};
        if(prepared && wide_dx) canvas.wide_origin={{canvas.x+wide_dx,canvas.y}};
        return prepared;
    };
    // An invalid text edit uses the configured native label. Submission is
    // attempted once; its caller treats an owned renderer refusal as fatal.
    if (!edit.empty() && edit.size()<=ld8(o+30))
        if (const auto *prepared=paint(edit)) return submit(*prepared);
    const auto i=find_source(label.source);
    const auto text=state.configured && state.mode==at1_text::Mode::present && i<state.targets.size()
        ? std::span<const std::uint8_t>(state.targets[i].target) : std::span<const std::uint8_t>(source_bytes);
    if (text.size()<3 || text.size()>43 || !(text.size()&1) || text.back() || text.size()/2>ld8(o+30)) return false;
    std::array<char32_t,21> decoded{};
    for (std::size_t at=0;at+1<text.size();at+=2) {
        const auto pair=std::uint16_t(text[at]*256+text[at+1]);
        auto ch=scalar(pair);
        if (!ch) {
            const auto row=std::lower_bound(pairs.begin(),pairs.end(),pair,
                [](const auto &v,std::uint16_t p){ return v.pair<p; });
            if (row==pairs.end() || row->pair!=pair) return false;
            ch=row->scalar;
        }
        decoded[at/2]=ch;
    }
    const auto *prepared=paint({decoded.data(),text.size()/2});
    return prepared && submit(*prepared);
} catch(const std::bad_alloc &) {
    // The owner turns this refusal into a fatal draw error; it never replays
    // the label through another renderer.
    return false;
}
}

void set_dialogue_font(const at1_text::NativeFontConfig &font) {
    translated_dialogue_font = font;
}

void prepare_label_font() {
    ++dialogue_ink_font_epoch;
    dialogue_cache.ink.reset();
    for(auto &proof:dialogue_cache.sources)proof.size=0;
    prepared_labels.clear();
    load_label_edits();
    at1_title_captions::raster=label_font;
    label_renderer.reset();
    dialogue_renderer.reset();
#ifdef _WIN32
    dialogue_font_override = nullptr;
    try {
        std::wstring exe(32768, L'\0');
        const auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
        if (!n || n >= exe.size()) throw std::runtime_error("cannot resolve native executable folder");
        exe.resize(n);
        const auto root = std::filesystem::path(exe).parent_path();
        const auto catalog = ::at1::font_profiles::load(root);
        auto font = catalog.find({})->config<at1_text::NativeFontConfig>(root);
        font.proportional = true;
        std::string error;
        if (fonts::prepare_label(font, error)) {
            if(!label_renderer.bind(bundled_label_outline,font.baseline*4))
                throw std::runtime_error("invalid native label renderer configuration");
            ui::LabelGlyph period;
            (void)bundled_label_glyph(U'.', period); // Realize the outline path before frame 1.
        } else {
            std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",error.c_str());
        }
        if (translated_dialogue_font && label_renderer.ready()) {
            const auto &picked = *translated_dialogue_font;
            if (picked.file == font.file && picked.face == font.face && picked.weight == font.weight &&
                picked.em == font.em && picked.baseline == font.baseline && picked.registration == font.registration)
                dialogue_font_override = bundled_label_glyph;
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",e.what());
    }
    if (translated_dialogue_font && !dialogue_font_override) try {
        const auto &font = *translated_dialogue_font;
        std::string error;
        if (!fonts::prepare_label(font, error, fonts::LabelFont::translated_dialogue))
            throw std::runtime_error(error);
        if(!dialogue_renderer.bind(selected_dialogue_outline,font.baseline*4))
            throw std::runtime_error("invalid native dialogue renderer configuration");
        ui::LabelGlyph period;
        (void)selected_dialogue_glyph(U'.', period);
        dialogue_font_override = selected_dialogue_glyph;
    } catch (const std::exception &e) {
        dialogue_renderer.reset();
        std::fprintf(stderr,"[at1-ui] selected dialogue face refused: %s\n",e.what());
    }
#endif
}

bool label_font_ready() {
    return label_font && (label_font!=bundled_label_glyph || label_renderer.ready());
}

const ui::Canvas *prepare_speaker_name(unsigned id,std::u32string_view translated,int x16,int y16,
                                       std::uint32_t rgb,unsigned opacity,ui::Canvas &scratch,bool *width_exceeded,
                                       int extend_left,int extend_right,::at1::ui_coordinates::Edge dock) {
    constexpr int width=ui::speaker_box_width;
    if(width_exceeded)*width_exceeded=false;
    if(!label_font_ready() || x16<0 || x16>(coordinates::width-width)*16 ||
       y16<0 || y16>(coordinates::height-31)*16 || !opacity || opacity>128 ||
       extend_left<0 || extend_right<0 || extend_left>coordinates::width || extend_right>coordinates::width) return nullptr;
    const auto left=int(coordinates::floor_div(x16,16));
    const auto top=int(coordinates::floor_div(y16,16));
    const coordinates::Rect clip{std::max(0,left-extend_left),top+7,
                                 std::min(int(coordinates::width),left+width+extend_right),top+31};
    const auto paint=[&](std::u32string_view value,bool *out=nullptr) {
        const auto *canvas=prepare_label(value,ui::LabelRole::speaker_name,x16+width*8,y16+6*16,clip,rgb,opacity,
            scratch,0,out,extend_left||extend_right);
        using ::at1::ui_coordinates::Edge;
        if (canvas && dock!=Edge::center) {
            // Leard and Lyner's original outlined names start/end 38 source
            // pixels from the speech-frame edge. The retail slot starts 21
            // pixels in. Keep that bearing when Russian ink is narrower.
            constexpr int inset=17;
            const int ink_width=int(scratch.width);
            const int aligned=dock==Edge::start ? left+inset : left+width-inset-ink_width;
            scratch.x=std::clamp(aligned,clip.left,clip.right-ink_width);
        }
        return canvas;
    };
    const auto at=speaker_edit_index(id);
    if(at<label_edits.speaker.size() && !label_edits.speaker[at].empty())
        if(const auto *prepared=paint(label_edits.speaker[at])) return prepared;
    return paint(translated,width_exceeded);
}

// Journal lives in the original 2048-byte text scratch span. It has the same
// lifetime as the AOT frame, including budget resumption, not the prior line.
bool begin_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!span(frame,dialogue_frame)) return false;
    st32(frame+dialogue_mark,0);
    if(!dialogue_owner(frame,text) || c.r[28].w[0]!=0xa7ea70 || !ui::submitter.load() ||
       !span(ctx,104) || (ctx&15) || static_cast<std::int32_t>(ld32(ctx+100))<0 || ld8(text+4)!=16 ||
       !ld16(text+22) || ld16(text+22)>512 || !ld16(text+24) || ld16(text+24)>512 ||
       ld16(text+174)!=100 || ld16(text+176)!=100) return false;
    // The unmeasured CR path can publish row metrics into the text object.
    // Keep that uncommon writer stock instead of executing its mutations twice.
    if(!ld16(text+48) && ld8(0xa76fc0)) return false;
    const auto slot=text-64,ptr=ld32(text);
    const bool original=ptr==slot+244;
    if(!original && !at1_text::owns_dialogue_layout(slot,ptr)) return false;
    if((original || !translated_dialogue_font) && !label_font_ready()) return false;
    const auto raster=dialogue_raster(text);
    if(!raster) return false;
    const auto bound=original?234u:translated_dialogue_bound;
    if(!span(ptr,bound)) return false;
    try {
        if(!admit_dialogue_tokens(slot,{ram_access_range(ptr,bound),bound},pairs,!original,raster)) return false;
    } catch(const std::bad_alloc &) {
        return false; // Original batch and continuation still own this line.
    }
    st32(frame+2096,0); // Original glyph batch stays empty, including colour flushes.
    st32(frame+dialogue_count,0);
    st32(frame+dialogue_mark,dialogue_signature);
    return true;
}
bool dialogue_glyph(Cpu &c) {
    const auto frame=c.r[6].w[0],text=c.r[5].w[0];
    if(c.r[31].w[0]!=0x13214c || c.r[29].w[0]+32!=frame || !dialogue_owner(frame,text) ||
       ld32(frame+dialogue_mark)!=dialogue_signature) return false;
    const auto p=ld32(frame+36),count=ld32(frame+dialogue_count);
    const auto line=ld8(frame+28);
    require(span(p,2) && ld8(p)>=0x80 && count<max_dialogue_glyphs && line<20,
            "admitted dialogue token stream drift");
    auto y=ld32(frame+20);
    if(ld16(text+48)) y+=ld16(text+130+line*2)-ld16(text+24);
    const auto next=frame+64+count*10;
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    st16(next,rgb(ld32(frame))|(rgb(ld32(frame+4))<<8));
    st16(next+2,rgb(ld32(frame+8))|(std::min(128u,ld32(frame+12))<<8));
    st16(next+4,ld32(frame+16));st16(next+6,y);
    st16(next+8,std::uint16_t(ld8(p)*256u+ld8(p+1)));
    st32(frame+dialogue_count,count+1);
    c.pc=c.r[31].w[0];return true;
}
int finish_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!dialogue_owner(frame,text) || ld32(frame+dialogue_mark)!=dialogue_signature) return 0;
    const auto count=ld32(frame+dialogue_count);
    require(count<=max_dialogue_glyphs && ld32(frame+2096)==0,"admitted dialogue journal drift");
    st32(frame+dialogue_mark,0);
    bool native_canvas=false;
    // The admitted journal has already retired the original glyph batch.
    // One writer owns it. Never replay a second writer after publication.
    require(!count || paint_dialogue(frame,text,pairs,native_canvas),
            "admitted native dialogue ink refused; terminate session");
    ::at1::dialogue_scene::admit_body(text-64,frame+dialogue_frame,ctx,native_canvas);
    return 2;
}

constexpr unsigned menu_draw_caller=0x117640;

// Plain field Items row names. The same type-15 leaf is used by other lists;
// only accept the ranged draw from this item menu and its live row command.
int draw_inventory_name(Cpu &c,std::span<const MenuCodepoint> pairs,
                        unsigned sp,unsigned w,unsigned ctx) {
    constexpr unsigned caller=menu_draw_caller, object_offset=464;
    const auto object=sp+object_offset;
    if(!span(sp,2408) || ld16(w+12)!=15 || ld32(w)!=0xc265b0 ||
       ld32(w+16) || ld32(w+20) || (c.r[4].d[0]!=ctx || c.r[5].d[0]!=object) ||
       (ld64(sp+2280)!=0x142658 && ld64(sp+2280)!=0x1426b8) ||
       ld64(sp+2352)!=0x14278c || ld64(sp+2384)!=0x31ae04 || ld64(sp+2400)!=0x2c497c)
        return 0;
    // 31BF00 passes the mode-3 layout to 142CA8/142D70. The command
    // arena ends at the next parent member, the row-to-item map at +20416.
    constexpr unsigned base=0x4207b0, visible=10, first_slot=6, slots_per_row=4, widget_size=48;
    constexpr unsigned list_offset=16, commands_offset=2304-list_offset, commands_per_row=5;
    constexpr unsigned row_bytes=commands_per_row*8, row_capacity=(20416-2304)/row_bytes;
    const auto list=ld64(sp+2232),owner=ld64(sp+2368);
    if(owner>=kRamSize || list>=kRamSize || !span(std::uint32_t(list),commands_offset) || list!=owner+2704)
        return 0;
    if(ld16(list-12)!=3) return 0; // mode 4 has another numeric field
    const auto source=ld32(w+24);
    const auto refuse=[&](const char *why) {
        static bool reported=false;
        if(!reported) {
            reported=true;
            std::fprintf(stderr,"[at1-ui] native Items name refused: source=%08x reason=%s\n",source,why);
        }
        return 0;
    };
    if(ld8(0xa76fb2) || ld8(0xa76fb3)) return refuse("retail-font-reload");
    constexpr unsigned first=base+first_slot*widget_size, widget_row_bytes=slots_per_row*widget_size;
    if(ld32(list)!=base || ld32(list+12)!=visible || ld32(list+16)!=first_slot ||
       ld32(list+20)!=slots_per_row || ld32(list+28)!=commands_per_row || w<first ||
       (w-first)%widget_row_bytes || (w-first)/widget_row_bytes>=visible)
        return refuse("widget-layout");
    const auto row=(w-first)/widget_row_bytes, count=ld32(list+24), start=ld32(list+2144);
    const auto command_base=ld32(list+36);
    if(count>row_capacity || start>=count || row>=count-start || command_base!=list+commands_offset ||
       !span(command_base,count*row_bytes))
        return refuse("command-arena");
    const auto command=command_base+(start+row)*row_bytes;
    const auto max_glyphs=std::min(21u,unsigned(ld8(object+30)));
    if(ld16(command) || ld16(command+2)!=3 || ld32(command+4)!=source ||
       ld32(object)!=source || !span(source,max_glyphs*2+1)) return refuse("name-command");
    // Original 0x1321b4..0x1321fc advances by (+22 * runScale/100 +
    // tracking +26) * (+174)/100. Plain mode-3 names have a 100% run,
    // zero tracking and unscaled square cells, as built by 0x117164.
    const auto cell16=ld16(object+22);
    if((ctx&15u) || !span(ctx,104) ||
       static_cast<std::int32_t>(ld32(ctx+100))<0 || ld8(object+4)!=16 || ld16(object+20) || cell16!=18*16 || ld16(object+24)!=cell16 ||
       ld16(object+26) || ld16(object+28) || ld16(object+174)!=100 || ld16(object+176)!=100 ||
       ld8(object+31)!=255 || !ld8(object+19))
        return refuse("draw-context");
    const Target *localized=nullptr;
    if(state.configured && state.mode==at1_text::Mode::present && binding()) {
        const auto at=find_source(source);
        if(at<state.targets.size()) {
            const auto &t=state.targets[at];
            if(!t.format && !t.external && t.controls.empty())localized=&t;
        }
    }
    constexpr auto stock_role=ui::LabelRole::menu_item;
    constexpr auto ru_role=ui::LabelRole::inventory_translation;
    std::array<char32_t,ui::label_glyph_limit(ru_role)> text{};
    unsigned n=0;
    const auto byte=[&](unsigned i){return localized?localized->target[i]:ld8(source+i);};
    const auto limit=localized?unsigned(localized->ordinary.size()):max_glyphs;
    if(limit>text.size() || (localized && localized->target.size()!=limit*2+1))return refuse("name-length");
    for(;n<limit && byte(n*2);++n) {
        const auto pair=std::uint16_t(byte(n*2)*256u+byte(n*2+1));
        if(localized)if(const auto ch=scalar(pair)){text[n]=ch;continue;}
        const auto found=std::lower_bound(pairs.begin(),pairs.end(),pair,
            [](const auto &entry,std::uint16_t code){return entry.pair<code;});
        if(pair<0x8000 || !byte(n*2+1) || found==pairs.end() || found->pair!=pair)
            return refuse("non-literal-name"); // controls or a non-retail glyph code
        text[n]=found->scalar;
    }
    if(!n || byte(n*2)) return refuse("name-length");
    const auto x=ld32(object+8),y=ld32(object+12);
    constexpr unsigned ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if(x<ox || x>=ox+coordinates::width*16 || y<oy || y>=oy+coordinates::height*16)
        return refuse("name-position");
    const auto submit=ui::submitter.load();
    require(submit && label_font_ready(),"owned native Items renderer is unavailable");
    // Leave enough room for the adjacent right-aligned stock quantity. Use
    // original logical coordinates; no label scaling or partial clipping.
    const int left=int(x-ox)/16, top=int(y-oy)/16;
    const auto quantity=w+widget_size, amount=ld32(command+12);
    // 31B044/31B4E0 publish a signed-byte amount and packed stock tint.
    // 117648 decodes that tint; it is not a second decimal quantity.
    constexpr unsigned quantity_tint=0x433dde80;
    if(ld32(quantity)!=0x40ce90 || ld16(quantity+12)!=20 ||
       ld32(command+8)!=0x00010001 || amount>127 || ld32(quantity+16)!=amount ||
       ld32(command+32)!=0x00020001 || ld32(command+36)!=quantity_tint || ld32(quantity+20)!=quantity_tint)
        return refuse("quantity-command");
    // 119a94 font 2 measures U1-U0+1 for the live nonnegative decimal;
    // each of the ten bound 40ce90 digit descriptors is exactly 12 px.
    unsigned digits=1;
    for(auto value=amount;value>=10;value/=10) ++digits;
    const int right=left+int(std::int16_t(ld16(quantity+4)))-int(std::int16_t(ld16(w+4)))-int(12*digits);
    const int bottom=top+24;
    ui::Canvas canvas;
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    const auto color=rgb(ld8(object+16))|(rgb(ld8(object+17))<<8)|(rgb(ld8(object+18))<<16);
    const auto *prepared=prepare_label({text.data(),n},localized?ru_role:stock_role,int(x-ox),int(y-oy),
                                      {left,top,right,bottom},color,ld8(object+19),canvas,localized?0:cell16);
    require(prepared,"owned native Items layout refused");
    canvas.visual_owner={ui::VisualProducer::inventory_label,w,0};
    require(submit(*prepared),"owned native Items submission refused");
    static bool reported=false;
    if(!reported) {
        reported=true;
        std::fprintf(stderr,"[at1-ui] native Items name drawn: source=%08x row=%u commands=%u\n",
                     source,row,commands_per_row);
    }
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

int draw_menu_label(Cpu &c,std::span<const MenuLabel> main,std::span<const MenuLabel> system,
                    std::span<const MenuLabel> items_names,std::span<const MenuCodepoint> pairs) {
    constexpr unsigned caller=menu_draw_caller, widget_frame=2224, list_frame=48, pixel_frame=16;
    if(c.r[31].d[0]!=caller) return 0;
    const auto sp=c.r[29].w[0], w=c.r[21].w[0], ctx=c.r[23].w[0];
    if(c.r[28].d[0]!=0xa7ea70 || c.r[29].d[0]!=sp || c.r[21].d[0]!=w || c.r[23].d[0]!=ctx ||
       !span(sp,widget_frame+list_frame+pixel_frame+72) || !span(w,48)) return 0;
    const auto widget_return=ld64(sp+2216);
    if(widget_return==0x116480) return draw_inventory_name(c,pairs,sp,w,ctx);
    if(widget_return!=0x1163f4) return 0;
    const bool context_ok=!(ctx&15u) && span(ctx,104);
    if(ld64(sp+2256)==0x2c09b8) {
        // The field menu's party grid and the Items target grid share the same
        // mode-0 card producer. Keep the distinct owners above the grid frame.
        // Each frame saves its caller's r17: list -> card -> grid -> context.
        const auto object=sp+464;
        if(!span(sp,2528) || ld64(sp+2464)!=0x2c18f4) return 0;
        const auto card=ld64(sp+2232), grid=ld64(sp+2408);
        if(grid>=kRamSize || !span(std::uint32_t(grid),42900) || (grid&15) ||
           card<grid+16 || card>=grid+16+8*5360 || (card-grid-16)%5360 ||
           w!=card+308 || !ld8(card+13) || ld16(card+104)!=0 || ld16(w+12)!=15 ||
           ld32(card+212)!=0x411020 || ld32(card+228)!=192 || ld32(card+232)!=94 ||
           ld32(w+4)!=0x00090011 || ld32(w+16) || ld32(w+20) ||
           (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx)) return 0;
        const auto grid_return=ld64(sp+2520);
        if(grid_return==0x2bf694) {
            // 0x2bf4ec stores its 44848-byte field owner at its own SP, using
            // the embedded grid at +1584 and the original field draw context.
            const auto field=sp+2528;
            const auto count=ld16(grid+42896);
            if(!span(field,44848) || grid!=field+1584 || ld64(sp+2496)!=field ||
               ctx!=0xade9c0 || ld64(sp+2488)!=ctx || count>8 || card>=grid+16+count*5360)
                return 0;
        } else if(grid_return!=0x2c22d4 || !span(sp,2552) || ld64(sp+2544)!=0x327d34) {
            return 0;
        }
        const unsigned actor=ld16(card+112),source=ld32(w+24);
        if(actor>=items_names.size() || ld32(0x6f2028+actor*4)!=source || items_names[actor].source!=source ||
           ld32(object)!=source || !context_ok || static_cast<std::int32_t>(ld32(ctx+100))<0) return 0;
        const auto x=ld32(card+52), y=ld32(card+56);
        if(x<1728*16 || x>(1728+640-192)*16 || y<1824*16 || y>(1824+448-94)*16 ||
           ld32(object+8)!=x+17*16 || ld32(object+12)!=y+9*16 ||
           ld8(object+4)!=16 || ld16(object+22)!=18*16 || ld16(object+24)!=18*16 ||
           !ld8(object+19)) return 0;
        require(ui::submitter.load() && label_font_ready(),"owned native actor label renderer is unavailable");
        const int left=int(x/16)-1728,top=int(y/16)-1824;
        require(menu_canvas(items_names[actor],pairs,object,w,ui::LabelRole::actor_name,
                                       {left,top,left+192,top+94}, actor<label_edits.actor.size()
                                           ? std::u32string_view(label_edits.actor[actor]) : std::u32string_view{}),
                "owned native actor label draw refused");
        c.r[31].d[0]=caller;c.pc=caller;return 2;
    }
    if(ld64(sp+widget_frame+32)!=0x11907c) return 0;
    const auto outer=ld64(sp+widget_frame+list_frame);
    const bool field=outer==0x2bedf4 && ld16(w+12)==15;
    const bool base_system=outer==0x11e4e8 && ld16(w+12)==16 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+16)==0x11e430 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+32+16)==0x2cda90;
    if(!field && !base_system) return 0;
    const auto labels=field?main:system;
    const auto object=sp+(field?464:656), source=ld32(w+24);
    const auto label=std::find_if(labels.begin(),labels.end(),[=](const auto &v){return v.source==source;});
    if(label==labels.end() || ld32(object)!=source ||
       (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx)) return 0;
    if(!context_ok || static_cast<std::int32_t>(ld32(ctx+100))<0) return 0;
    require(ui::submitter.load() && label_font_ready(),"owned native menu renderer is unavailable");
    const auto row=std::size_t(label-labels.begin());
    const auto edit=field ? (row<label_edits.field.size() ? std::u32string_view(label_edits.field[row])
                                                         : std::u32string_view{}) : system_label_edit(source);
    const int wide_dx=field && at1_crafting_pointer::field_menu_row(
        guest_source_ram(),sp,w)
        ? ::at1::ui_coordinates::source::left_dock_delta() : 0;
    require(menu_canvas(*label,pairs,object,w,field?ui::LabelRole::menu_item:ui::LabelRole::setting_value,
                                   {0,0,coordinates::width,coordinates::height},edit,wide_dx),
            "owned native menu draw refused");
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

void size_attack_caption(Cpu &c) {
    // 2b9850 has calculated the original width from the original string.
    // Feed just the replacement width into its original anchor/plate/text
    // setup; no guest pointers, template bytes or animation state are edited here.
    const auto sp=c.r[29].w[0], owner=c.r[17].w[0], source=c.r[20].w[0];
    if(!state.configured || state.mode!=at1_text::Mode::present || c.r[28].d[0]!=0xa7ea70 ||
       !span(sp,48) || !span(owner,128) || c.r[31].d[0]!=0x2b987c || ld64(sp+40)!=0x2b9930 ||
       ld32(0x2b988c)!=0x00109843 || ld32(0x2b9928)!=0x0c0ae614 || !binding())return;
    const auto row=find_source(source);
    if(row==state.targets.size())return;
    const auto &t=state.targets[row];
    if(c.r[16].d[0]!=2*attack_inset+20*((t.original.size()-1)/2))return;
    if(const auto layout=attack_caption_layout(t); layout.plate_width)
        c.r[16].d[0]=layout.plate_width;
}

bool configure(const std::filesystem::path &package,const at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    const auto elf=source_elf.bytes();
    error.clear();if(state.attempted){error="UI configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"UI mode");
        require(source_elf.supported(),"actual UI ELF hash drift");
        require(elf.size()>=52 && elf[4]==1 && elf[5]==1,"UI ELF32 little endian");
        auto ph=word(elf,28);auto entsize=elf[42]|(unsigned(elf[43])<<8),count=elf[44]|(unsigned(elf[45])<<8);
        require(entsize==32 && count>0 && count<=64,"UI ELF program headers");
        for(unsigned i=0;i<count;++i) {
            auto at=ph+i*32;if(word(elf,at)!=1)continue;
            Segment s{word(elf,at+4),word(elf,at+8),word(elf,at+16),word(elf,at+20)};
            require(s.size<=s.mem && std::uint64_t(s.off)+s.size<=elf.size() && span(s.va,s.mem),"UI ELF PT_LOAD bounds");
            state.segments.push_back(s);state.elf_end=std::max(state.elf_end,s.va+s.mem);
        }
        // Obtain the actual bound FontList through its guest VA, not a guessed
        // relationship between UI source file offsets and virtual addresses.
        for(auto &s:state.segments)if(0x644ef0>=s.va && 0x644ef0+4558<=s.va+s.size) {
            auto at=s.off+0x644ef0-s.va;state.font.assign(elf.begin()+at,elf.begin()+at+4558);
        }
        require(state.font.size()==4558,"UI FontList mapping");
        index_original_font();
        auto bytes=read(package,package_max_bytes);std::size_t pos=0;
        auto take=[&](std::size_t n) {require(pos<=bytes.size()&&n<=bytes.size()-pos,"truncated UI package");Bytes b(bytes.begin()+pos,bytes.begin()+pos+n);pos+=n;return b;};
        auto u32=[&]() {auto w=word(bytes,pos);pos+=4;return w;};
        auto magic=take(8);require(std::memcmp(magic.data(),"AT1UI01\0",8)==0,"UI package format");
        constexpr std::uint8_t hash[]={0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};
        require(take(32)==Bytes(std::begin(hash),std::end(hash)),"UI package ELF binding");
        auto rows=u32();require(rows>0&&rows<=package_max_rows,"UI target count");std::set<std::uint32_t> offsets;std::set<char32_t> glyphs;
        state.targets.reserve(rows);state.static_sources.reserve(rows);state.static_blob_offsets.reserve(rows);
        for(unsigned i=0;i<rows;++i) {
            auto off=u32(),ns=u32(),nt=u32(),flags=u32();
            require(offsets.insert(off).second && ns>0 && ns<=package_max_row_bytes && nt>0 && nt<=package_max_row_bytes,"UI row identity/bounds");
            Target t;t.source=address(off,ns);t.original=take(ns);t.target=take(nt);t.format=flags;
            t.skill_description=skill_description_offset(off);
            const auto slots=t.source==pickup_plural?2u:
                t.source==pickup_single || t.source==pickup_full?1u:recipe_slots(t.source);
            require(slots?flags==slots:flags<=1,"UI unbound printf template slots");
            require(std::equal(t.original.begin(),t.original.end(),elf.begin()+off),"UI actual ELF C-string drift");
            parse(t,false);parse(t,true);
            remove_save_console_wordmark(t);
            for(auto at:t.ordinary)if(auto ch=scalar(std::uint16_t(t.target[at]*256+t.target[at+1])))glyphs.insert(ch);
            if(t.format)++stats.deferred_templates;
            else {
                t.blob_offset=std::uint32_t(state.blob.size());state.blob.insert(state.blob.end(),t.target.begin(),t.target.end());
                state.blob.resize((state.blob.size()+31)&~std::size_t(15),0);
                state.static_blob_offsets.emplace_back(t.blob_offset,i); // packed in strictly increasing order
            }
            state.static_sources.emplace_back(t.source,i);
            state.targets.push_back(std::move(t));
        }
        require(pos==bytes.size(),"UI package EOF/trailing bytes");
        std::sort(state.static_sources.begin(),state.static_sources.end());
        // The optional EVD-choice bridge shares this exact finite domain. Ask
        // the parent tile provider for all owned pairs before boot, so later
        // generation-bound choices cannot introduce an unprewarmed letter.
        for(char32_t ch=32;ch<=126;++ch)glyphs.insert(ch);
        for(char32_t ch=0x410;ch<=0x44f;++ch)glyphs.insert(ch);
        glyphs.insert(0x401);glyphs.insert(0x451);glyphs.insert(U'…');glyphs.insert(U'№');
        state.glyphs.assign(glyphs.begin(),glyphs.end());state.mode=mode;state.proportional=font.proportional;
        if(mode==at1_text::Mode::present && font.proportional)for(auto ch:state.glyphs) {
            at1_text::Tile tile;at1_text::NativeGlyphMetrics m;std::string why;
            require(at1_text::rasterize_translated_glyph(ch,font,tile,why,&m),why.c_str());
            require(m.advance>0&&m.advance<=24 && m.ink_right>=0&&m.ink_right<=24,"UI font metrics bound");
            auto pair=at1_text::translated_glyph_cp932(ch);
            state.metrics.emplace_back(pair,m);
        }
        // Pairs are wire-order keys, not monotonically related to Unicode.
        // Keep tie order identical to the original first-match scan.
        std::stable_sort(state.metrics.begin(),state.metrics.end(),
            [](const auto &a,const auto &b){return a.first<b.first;});
        if(mode==at1_text::Mode::present) {
            prepare_help_pages(elf);
            std::string why;
            // One shared checked guest allocation. The tail is explicitly
            // owned, zeroed scoped scratch; static targets and Help pages
            // remain immutable. No allocation or guest pointer escape on draw.
            const auto old_size=state.blob.size();
            if(state.proportional) {
                state.flow_offset=unsigned(old_size);
                state.blob.resize(old_size+flow_slots*flow_stride,0);
            }
            if(!at1_text::reserve_external_text_blob(state.blob,state.pool_offset,why)) {
                if(!state.flow_offset || why!="shared immutable text pool capacity exceeded")
                    throw std::runtime_error(why);
                state.blob.resize(old_size);state.flow_offset=0;
                std::fprintf(stderr,"[at1-ui] bounded multiline flow scratch unavailable: %s\n",why.c_str());
                require(at1_text::reserve_external_text_blob(state.blob,state.pool_offset,why),why.c_str());
            }
        }
        state.admitted_package=package;
        state.admitted_font=font;
        state.configured=true;return true;
    } catch(const std::exception &e) {
        error=e.what();state.configured=false;state.targets.clear();state.blob.clear();state.help_pages.clear();
        state.static_sources.clear();state.static_blob_offsets.clear();state.flow_offset=0;state.flow_cache.clear();state.skill_flow_profiles.clear();return false;
    }
}
bool configure(const std::filesystem::path &package,const std::filesystem::path &elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    try {auto b=read(elf,16u<<20);return configure(package,b,mode,font,error);}catch(const std::exception &e){error=e.what();return false;}
}
std::span<const std::uint8_t> guest_blob() {return state.blob;}
std::span<const char32_t> required_glyphs() {return state.glyphs;}
bool cold_name_source(const std::filesystem::path &package, at1_text::Mode mode,
                      const at1_text::NativeFontConfig &font) {
    const auto &f=state.admitted_font;
    return state.configured && !state.base && state.mode==mode &&
        state.admitted_package==package && f.file==font.file && f.face==font.face &&
        f.weight==font.weight && f.em==font.em && f.baseline==font.baseline &&
        f.registration==font.registration && f.proportional==font.proportional;
}
std::optional<ColdNameRow> cold_name_row(std::uint32_t source) {
    if (!state.configured || state.base) return {};
    const auto i=indexed_row(state.static_sources,source);
    if (i==state.targets.size()) return {};
    const auto &row=state.targets[i];
    if (row.external || !row.live) return {};
    return ColdNameRow{row.original,row.target,row.format};
}
bool state_requires_cold_boot() {return state.configured && !state.targets.empty();}
bool publish(std::uint32_t base,std::string &error) {
    error.clear();
    if(!state.configured || state.mode!=at1_text::Mode::present || state.base || (base&15) || base<state.elf_end || !equal(base,state.blob)) {
        error="UI publication requires copied immutable legal heap subspan, alignment, cold process";return false;
    }
    state.base=base;
    for(const auto &[offset,row]:state.static_blob_offsets)state.targets[row].pointer=base+offset;
    for(auto &page:state.help_pages)page.pointer=base+page.blob_offset;
    return true;
}
namespace {
bool ensure_published(Cpu &c,std::uint32_t pc) {
    std::string why;
    if(!at1_text::ensure_external_text_blob(c,pc,why)){++stats.refusals;return false;}
    const auto base=at1_text::external_text_address(state.pool_offset,state.blob.size());
    require(publish(base,why),why.c_str());
    return true;
}

// Save/Load's animated slots use the 3D Type-15 text consumer. The two
// location widgets retain their stock table pointer, attributes and transforms.
void save_location_text(Cpu &c) {
    constexpr unsigned call=0x12d638;
    const auto widget=c.r[18].w[0],source=c.r[5].w[0];
    if((widget!=0x42b190 && widget!=0x42b760) || state.mode!=at1_text::Mode::present ||
       c.r[28].w[0]!=0xa7ea70 || ld16(widget+12)!=15 || ld32(widget+24)!=source ||
       ld32(call)!=0x0c04b0a9 || ld32(0x985834)!=0x12d4d8 || !binding())return;
    const auto row=find_source(source);
    if(row==state.targets.size())return;
    auto &target=state.targets[row];
    // This consumer walks two bytes per glyph and has no inline controls.
    const auto glyphs=target.ordinary.size();
    if(target.external || target.format || !target.controls.empty() || 2*glyphs+1!=target.target.size())return;
    const auto cell=c.r[6].w[0];
    // The following time-label widget begins at x+214 in both templates.
    // Keep an inset before it while preserving the original square cell.
    constexpr unsigned width=202;
    if(!glyphs || glyphs>width || !cell || cell>24)return;
    if(!target.pointer && !ensure_published(c,call))return;
    require(equal(target.pointer,target.target),"published save location translation drift; terminate session");
    c.r[5].d[0]=target.pointer;
    c.r[6].d[0]=std::min<std::size_t>(cell,width/glyphs);
    ++stats.matched;++stats.draws;target.seen=true;
}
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
bool has_illustrated_help_plan(std::uint32_t source) {
    if(!state.proportional || !state.configured || state.mode!=at1_text::Mode::present || !binding())return false;
    const auto index=find_source(source);
    if(index==state.targets.size())return false;
    const auto page=state.targets[index].help_page;
    return page<state.help_pages.size() && state.help_pages[page].illustrated;
}
bool observe(Cpu &c,std::uint32_t pc) {
    if(!state.configured)return false;
    switch(pc) {
    case 0x12d638:save_location_text(c);return false;
    case 0x19be8c:case 0x2d94a8:case 0x19bf4c:case 0x19bf84:case 0x19bf9c:
    case 0x19bfb4:case 0x19c010:case 0x19c018:pickup_observe(c,pc);return false;
    default:break;
    }
    if(const auto *edge=recipe_edge(pc)){capture_recipe_message(c,*edge);return false;}
    for(const auto &edge:crafting_headings)if(edge.call==pc) {
        capture_crafting_heading(c,edge);return false;
    }
    if(pc && pc==state.crafting_heading.retire) {
        if(c.r[29].w[0]==state.crafting_heading.sp && c.r[18].w[0]==state.crafting_heading.owner)
            state.crafting_heading={};
        return false;
    }
    if(pc==0x3145ec || pc==0x3167fc){commit_recipe_heading(c,pc);return false;}
    if(pc==0x314a58 || pc==0x316a90) {
        if(state.heading.owner==c.r[16].w[0]){state.heading={};state.heading_ready=false;}
        return false;
    }
    if(pc==state.recipe.retire && pc) {
        const auto &r=state.recipe;
        if(r.sp==c.r[29].w[0] && r.owner==c.r[recipe_edge(r.producer)->owner_register].w[0])state.recipe={};
        return false;
    }
    if(pc==0x13f2e8){copied_dialogue(c);return false;}
    if(state.mode==at1_text::Mode::present && (pc==0x132e34 || pc==0x1324fc)){end(c,pc);return false;}
    if(pc==0x1321d4 || pc==0x132cd8 || pc==0x132c0c) {
        if(state.mode==at1_text::Mode::present)metric(c,pc);
        return false;
    }
    if(pc!=0x132af0 && pc!=0x13233c)return false;
    auto o=object(c,pc);if(!span(o,180))return false;
    if(pc==0x13233c && (begin_reward_heading(c,o) || begin_crafting_heading(c,o) || begin_recipe_heading(c,o)))return false;
    if(state.mode==at1_text::Mode::present)if(auto *b=find_copy(o)) {
        require(binding() && c.r[28].w[0]==0xa7ea70 && state.scopes.size()<64,
            "published UI copied-dialogue consumer binding drift; terminate session");
        ++stats.matched;state.targets[b->target].seen=true;
        state.scopes.push_back({c.r[29].w[0],o,b->pointer,b->pointer,pc==0x132af0?2176u:2160u,b->target,b->generation});
        if(pc==0x132af0)++stats.measurements;else ++stats.draws;
        return false; // core owns derived layout/advances; NEVER rewrite its pointer
    }
    auto i=find_source(ld32(o));if(i==state.targets.size())return false;auto &t=state.targets[i];
    ++stats.matched;t.seen=true;
    if(state.mode!=at1_text::Mode::present || t.format)return false;
    const bool help=state.proportional && pc==0x13233c && t.help_page<state.help_pages.size() &&
        (state.help_pages[t.help_page].illustrated?illustrated_help_owner(c,o,state.help_pages[t.help_page]):plain_help_owner(c,o));
    const auto fixed_rows=pc!=0x13233c?0u:
        skill_panel(t,o) && skill_card_draw(c,o)?skill_card_rows:items_card_draw(c,o)?items_card_rows:0u;
    const auto box=help?std::optional<flow::Box>{}:direct_flow_box(t,o,fixed_rows);
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || (!help && !box && !admission(t,o)) || state.scopes.size()>=64) {++stats.refusals;return false;}
    if(!t.pointer && !t.external && !ensure_published(c,pc))return false;
    if(!t.pointer){++stats.refusals;return false;}
    require(equal(t.pointer,t.target),"published UI translation drift; terminate session");
    Scope scope{c.r[29].w[0],o,t.source,t.pointer,pc==0x132af0?2176u:2160u,i};
    if(help) {
        const auto &page=state.help_pages[t.help_page];
        require(page.pointer && equal(page.pointer,page.layout.bytes),"published Help layout drift; terminate session");
        scope.pointer=page.pointer;scope.help_page=t.help_page;scope.help_columns=ld8(o+30);
        scope.help_cell=ld16(o+22);scope.help_gap=ld16(o+28);
        for(unsigned at=0;at<scope.help_layout.size();++at)scope.help_layout[at]=ld8(o+48+at);
    }
    if(box && !prepare_flow_scope(t,*box,scope,fixed_rows)) {
        if(!t.flow_refusal_logged) {
            t.flow_refusal_logged=true;
            std::fprintf(stderr,"[at1-ui] bounded flow refused source=%08x cols=%u width16=%u height16=%u cell16=%u/%u gap16=%u glyphs=%zu\n",
                t.source,unsigned(ld8(o+30)),box->width,box->height,box->cell_x,box->cell_y,box->gap,t.ordinary.size());
        }
        ++stats.refusals;return false;
    }
    if(pc==0x13233c) {
        if(attack_caption_pass(c,o)) {
            if(!fit_attack_caption(c,t,scope)){++stats.refusals;return false;}
        } else (void)fit_centered_widget(c,t,scope); // optional, no guessed geometry or extra rejection
    }
    state.scopes.push_back(scope);
    if(help) {
        const auto &page=state.help_pages[t.help_page];
        st16(o+22,page.cell*16);st16(o+24,page.cell*16);st16(o+28,page.gap*16);
        st8(o+30,255); // explicit derived CR owns every row boundary
    }
    if(scope.flow)begin_flow_scope(state.scopes.back());
    st32(o,scope.pointer);if(pc==0x132af0)++stats.measurements;else ++stats.draws;
    return false;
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
        for(auto at:t.ordinary)if(auto ch=scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))) {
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
Counters counters(){return stats;}
void report() {
    auto seen=std::count_if(state.targets.begin(),state.targets.end(),[](auto &t){return t.seen&&!t.external;});
    std::fprintf(stderr,"[at1-ui] targets=%zu unique_seen=%zu matched=%llu measure=%llu draw=%llu metrics=%llu refusals=%llu templates=%llu published=%08x active_scopes=%zu\n",
        state.targets.size(),std::size_t(seen),(unsigned long long)stats.matched,(unsigned long long)stats.measurements,
        (unsigned long long)stats.draws,(unsigned long long)stats.metric_advances,(unsigned long long)stats.refusals,
        (unsigned long long)stats.deferred_templates,state.base,state.scopes.size());
}
}
