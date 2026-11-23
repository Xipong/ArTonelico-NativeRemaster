#include "at1_ui_text.hpp"
#include "at1_native_ui.hpp"
#include "at1_utf8.hpp"
#ifdef _WIN32
#include "at1_font_profiles.hpp"
#include "at1_font_raster.hpp"
#include <map>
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
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>

namespace ps2::at1_text {
bool owns_dialogue_layout(std::uint32_t slot,std::uint32_t pointer);
}
namespace ps2::at1_ui_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
void require(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
bool span(std::uint32_t p, std::size_t n) { return p >= 0x100000 && n <= kRamSize && p <= kRamSize-n; }
bool equal(std::uint32_t p, std::span<const std::uint8_t> b) {
    return span(p,b.size()) && std::equal(b.begin(),b.end(),g_ram+p);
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
    std::uint64_t generation{};bool format{},external{},live=true,seen{},copy_refusal_logged{};
};
struct Scope {std::uint32_t sp,object,original,pointer,frame;std::size_t target;std::uint64_t copy_generation{};};
// These are native dialogue slots, not a second guest allocation or aliases for
// their mutable +244 copies. Only the exact producer below may publish a layout.
constexpr std::uint32_t copy_base=0xc3fb98,copy_stride=480,copy_count=5;
struct CopyBinding {
    std::uint64_t generation{};std::uint32_t pointer{},id{},selector{};
    std::size_t target{};Bytes layout;
};
struct State {
    at1_text::Mode mode=at1_text::Mode::observe_only;bool attempted{},configured{},proportional{};
    std::uint32_t base{},pool_offset{},elf_end{};Bytes blob,font;std::vector<Target> targets;
    std::vector<Segment> segments;std::vector<char32_t> glyphs;
    std::vector<std::pair<std::uint16_t,at1_text::NativeGlyphMetrics>> metrics;
    std::vector<Scope> scopes;
    std::array<CopyBinding,copy_count> copies{};std::uint64_t copy_generation{};
} state;
Counters stats;
char32_t scalar(std::uint16_t pair) {
    return at1_text::translated_glyph_scalar(pair);
}
bool original_pair(std::uint16_t p) {
    for(std::size_t i=0;i+1<state.font.size();i+=2)if(state.font[i]*256u+state.font[i+1]==p)return true;
    return false;
}
bool hex(std::uint8_t c) { return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'); }
void parse(Target &t, bool translated) {
    const auto &b=translated?t.target:t.original;
    require(!b.empty() && b.size()<=4096 && b.back()==0 && std::find(b.begin(),b.end()-1,0)==b.end()-1,"UI C-string NUL/bounds");
    std::vector<std::string> controls;std::vector<std::uint32_t> ordinary;
    for(std::size_t i=0;i+1<b.size();) {
        if(b[i]>=0x80) {
            require(i+2<b.size(),"UI dangling ordinary byte");auto pair=std::uint16_t(b[i]*256+b[i+1]);
            require((translated && scalar(pair)) || original_pair(pair),"UI glyph absent from owned/original FontList");
            ordinary.push_back(std::uint32_t(i));i+=2;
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
std::uint32_t address(std::uint32_t offset, std::uint32_t n) {
    unsigned count=0;std::uint32_t result=0;
    for(auto &s:state.segments)if(offset>=s.off && std::uint64_t(offset)+n<=std::uint64_t(s.off)+s.size) {++count;result=s.va+offset-s.off;}
    require(count==1,"UI file offset does not map to exactly one PT_LOAD");return result;
}
std::uint32_t object(const Cpu &c,std::uint32_t pc) {return c.r[pc==0x132af0?4:5].w[0];}
std::size_t find_source(std::uint32_t p) {
    for(std::size_t i=0;i<state.targets.size();++i) {
        auto &t=state.targets[i];if(t.live && t.source==p && equal(p,t.original))return i;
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
        const auto value=digit(tag[2])*16+digit(tag[3]);
        if(tag.starts_with("SP")){width+=value;continue;}
        if(!tag.starts_with("IM") || value>=std::size(icons) || ld32(0x58dfc8+value*4)!=icons[value])return false;
        auto w=static_cast<std::int16_t>(ld16(icons[value]+10));
        auto h=static_cast<std::int16_t>(ld16(icons[value]+12));
        if(w<=0||h<=0||w>4096||h>4096)return false;
        auto fixed=std::uint32_t(w)*16;columns+=fixed/d;width+=fixed+ld16(o+26);
    }
    // IM contributes floor(iconWidth/D) columns, NOT one ordinary glyph. SP
    // contributes fixed pen units only; native dispatch owns both operations.
    return columns/n+breaks<20 && width<=65535;
}
bool binding() {
    return ld32(0x132af0)==0x27bdf780 && ld32(0x13233c)==0x27bdf790 &&
           ld32(0x58de80)==0x644ef0 && equal(0x644ef0,state.font);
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
    require(equal(b.pointer,b.layout),"published UI copied-dialogue layout drift; terminate session");return &b;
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
void copied_dialogue(Cpu &c) {
    const auto slot=c.r[17].w[0];
    if(slot<copy_base || slot>=copy_base+copy_count*copy_stride || (slot-copy_base)%copy_stride)return;
    // Core has retired its old derived slot before delegating here. Revoke our
    // generation BEFORE its helper can overwrite that owned derived layout.
    retire_copy((slot-copy_base)/copy_stride);
    const auto source=c.r[30].w[0];const auto i=find_source(source);
    if(i==state.targets.size() || state.targets[i].external || state.targets[i].format)return;
    auto &t=state.targets[i];
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !copy_frame(c) || t.original.size()>234 || !equal(slot+244,t.original)) {
        ++stats.refusals;return;
    }
    ++stats.matched;t.seen=true;
    if(state.mode!=at1_text::Mode::present)return;
    std::uint32_t pointer=0;std::string why;
    if(!at1_text::present_external_dialogue(c,source,t.original,t.target,pointer,why)) {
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
        require(current>=b->pointer && std::uint64_t(current)+2<=std::uint64_t(b->pointer)+b->layout.size()-1,
            "UI copied-dialogue metric pointer drift; terminate session");
        if(scalar(std::uint16_t(ld8(current)*256+ld8(current+1))))++stats.metric_advances;
        return;
    }
    auto start=ld32(text),current=ld32(context+36);
    for(auto &t:state.targets)if(t.live && t.pointer && t.pointer==start && !t.format) {
        require(equal(start,t.target),"published UI/choice buffer drift; terminate session");
        require(current>=start && std::binary_search(t.ordinary.begin(),t.ordinary.end(),current-start),"UI metric token provenance drift; terminate session");
        auto pair=std::uint16_t(ld8(current)*256+ld8(current+1));
        auto it=std::find_if(state.metrics.begin(),state.metrics.end(),[&](auto &m){return m.first==pair;});
        if(it==state.metrics.end())return; // Japanese/fullwidth glyph remains native.
        auto d=ld16(text+22),scale=ld16(context+60);
        require(d>0 && scale>0 && scale<=1000 && c.r[15].w[0]==std::uint32_t(d)*scale/100,"UI metric geometry/advance drift; terminate session");
        c.r[15].sd[0]=std::uint32_t(d)*scale*std::uint32_t(it->second.advance)/2400;
        ++stats.metric_advances;return;
    }
}
void end(Cpu &c,std::uint32_t pc) {
    const auto frame=pc==0x132e34?2176u:2160u;
    for(std::size_t i=state.scopes.size();i-- > 0;) {
        auto s=state.scopes[i];if(s.frame!=frame || s.sp!=c.r[29].w[0]+frame)continue;
        require(c.r[16].w[0]==s.object && ld32(s.object)==s.pointer,"UI scope object/pointer drift; terminate session");
        if(s.copy_generation) {
            auto *b=find_copy(s.object);
            require(b && b->generation==s.copy_generation,"UI copied-dialogue scope generation drift; terminate session");
        } else {
            require(equal(s.pointer,state.targets[s.target].target),"UI scoped immutable buffer drift; terminate session");
            st32(s.object,s.original);
        }
        state.scopes.erase(state.scopes.begin()+i);return;
    }
}

namespace ui = ::at1::native_ui;
namespace coordinates = ::at1::ui_coordinates::source;

#ifdef _WIN32
thread_local int label_baseline = -1;
// Negative entries prevent repeated GDI calls for missing outlines.
thread_local std::map<char32_t,ui::LabelGlyph> label_cache;
#endif

bool bundled_label_glyph(char32_t ch,ui::LabelGlyph &out) {
#ifdef _WIN32
    if (label_baseline < 0) return false;
    auto it=label_cache.find(ch);
    if (it==label_cache.end()) {
        // Complete retail FontList plus owned ASCII/Russian scalar domain.
        if (label_cache.size()>=2440) return false;
        it=label_cache.emplace(ch,ui::LabelGlyph{}).first;
        auto tile=std::make_shared<ui::HighGlyph>();
        at1_text::NativeGlyphMetrics metrics;
        std::string why;
        if (at1_text::font_backend::rasterize_label(ch,*tile,why,metrics))
            it->second={tile,ui::high_ink_bounds(*tile),metrics.advance,label_baseline};
        else std::fprintf(stderr,"[at1-ui] bundled label glyph U+%04X refused: %s\n",unsigned(ch),why.c_str());
    }
    out=it->second;
    return bool(out.tile);
#else
    (void)ch; (void)out; return false;
#endif
}
// Controlled font seam for the AOT producer/consumer fixture. It never sees
// the source pointers or decides how to lay out, paint or retire the label.
ui::LabelRaster label_font=bundled_label_glyph;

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
    std::array<std::u32string,std::size(system_label_keys)> system;
};
thread_local LabelEdits label_edits;

std::u32string &label_edit_row(LabelEdits &edits,std::string_view key) {
    if (key.starts_with("system.")) {
        for (std::size_t i=0;i<std::size(system_label_keys);++i)
            if (system_label_keys[i].key==key) return edits.system[i];
        require(false,"unknown native System label edit key");
    }
    const bool field=key.starts_with("field.");
    require(field || key.starts_with("actor."),"unknown native label edit group");
    key.remove_prefix(6);
    unsigned id=0;
    const auto parsed=std::from_chars(key.data(),key.data()+key.size(),id);
    require(parsed.ec==std::errc{} && parsed.ptr==key.data()+key.size() &&
            (key.size()==1 || key.front()!='0'),"invalid native label edit ID");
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
constexpr unsigned dialogue_signature=0xd1a1090e, max_dialogue_glyphs=(2096-64)/10;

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
bool dialogue_tokens(std::span<const std::uint8_t> bytes,std::span<const MenuCodepoint> pairs,bool translated) {
    unsigned glyphs=0;
    for(std::size_t i=0;i<bytes.size();) {
        if(!bytes[i]) return true;
        if(bytes.size()-i<2) return false;
        if(bytes[i]>=0x80) {
            const auto pair=std::uint16_t(bytes[i]*256u+bytes[i+1]);
            if(!bytes[i+1] || (!translated&&scalar(pair)) || !dialogue_scalar(pair,pairs) ||
               ++glyphs>max_dialogue_glyphs) return false;
            i+=2;continue;
        }
        const std::string_view tail(reinterpret_cast<const char *>(bytes.data()+i),bytes.size()-i);
        if(tail.starts_with("CR") || tail.starts_with("1X")) { i+=2;continue; }
        // Keep the actual colour handler and its flush of the (now empty) old batch.
        constexpr std::string_view colors[]={"CLBK","CLRE","CLGR","CLBL","CLNR","CLR1","CLG1","CLP1"};
        if(std::any_of(std::begin(colors),std::end(colors),[&](auto color){return tail.starts_with(color);})) {
            i+=4;continue;
        }
        return false; // sprites, shake, legacy ASCII and other controls are not this lane
    }
    return false;
}

struct DialogueInk { ui::LabelGlyph glyph; int x,y; std::uint32_t rgba; };
bool paint_dialogue(unsigned frame,unsigned text,std::span<const MenuCodepoint> pairs) {
    const auto submit=ui::submitter.load();
    if(!submit) return false;
    constexpr int density=4, unit=96, sample=unit/density;
    constexpr int width=coordinates::width*unit,height=coordinates::height*unit;
    int left=width,top=height,right=0,bottom=0;
    const auto w=int(ld16(text+22))*6,h=int(ld16(text+24))*6;
    std::vector<DialogueInk> ink;
    for(unsigned i=0;i<ld32(frame+dialogue_count);++i) {
        const auto entry=frame+64+i*10;
        const auto rgba=std::uint32_t(ld16(entry))|(std::uint32_t(ld16(entry+2))<<16);
        if(!(rgba>>24)) continue;
        ui::LabelGlyph glyph;
        if(!label_font(dialogue_scalar(ld16(entry+8),pairs),glyph) || !glyph.tile) return false;
        const auto &b=glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1) continue;
        if(b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit) return false;
        const int x=(int(ld16(entry+4))-coordinates::gs_origin_x*16)*6;
        const int y=(int(ld16(entry+6))-coordinates::gs_origin_y*16)*6;
        left=std::max(0,std::min(left,x+b.x0*w/unit)); top=std::max(0,std::min(top,y+b.y0*h/unit));
        right=std::min(width,std::max(right,x+int(coordinates::ceil_div(b.x1*w,unit))));
        bottom=std::min(height,std::max(bottom,y+int(coordinates::ceil_div(b.y1*h,unit))));
        ink.push_back({std::move(glyph),x,y,rgba});
    }
    if(ink.empty() || left>=right || top>=bottom) return true;
    ui::Canvas next{left/unit,top/unit,unsigned(coordinates::ceil_div(right,unit)-left/unit),
        unsigned(coordinates::ceil_div(bottom,unit)-top/unit),{},density};
    const int stride=int(next.width)*density, rows=int(next.height)*density;
    next.rgba.resize(std::size_t(stride)*rows);
    if(!ui::valid(next)) return false;
    for(const auto &placed:ink) {
        const auto &b=placed.glyph.ink;
        const int x=placed.x-next.x*unit,y=placed.y-next.y*unit;
        const auto first=[](int start,int edge,int size) {
            return int(coordinates::ceil_div((start-sample/2)*unit+edge*size,sample*unit));
        };
        for(int r=std::max(0,first(y,b.y0,h));r<std::min(rows,first(y,b.y1,h));++r) {
            const int sy=(r*sample+sample/2-y)*unit/h;
            for(int c=std::max(0,first(x,b.x0,w));c<std::min(stride,first(x,b.x1,w));++c) {
                const int sx=(c*sample+sample/2-x)*unit/w;
                const auto a=((*placed.glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                if(a) {
                    auto &pixel=next.rgba[r*stride+c];
                    const auto opacity=(a*(placed.rgba>>24)+7)/15;
                    if(opacity>=pixel>>24) pixel=(placed.rgba&0xffffffu)|(opacity<<24);
                }
            }
        }
    }
    return ui::submit_authored_ink(std::move(next));
}

bool menu_canvas(const MenuLabel &label,std::span<const MenuCodepoint> pairs,std::uint32_t o,
                 ui::LabelRole role,coordinates::Rect clip,std::u32string_view edit={}) {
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
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    const auto color=rgb(ld8(o+16))|(rgb(ld8(o+17))<<8)|(rgb(ld8(o+18))<<16);
    ui::Canvas canvas;
    const auto paint=[&](std::u32string_view value) {
        return ui::paint_label(value,role,int(x-ox),int(y-oy),clip,color,ld8(o+19),label_font,canvas);
    };
    const auto post=[&](){return !canvas.width || ui::submit_authored_ink(std::move(canvas));};
    // A glyph can resolve successfully yet have no ink. A visible label
    // must not disappear because the edit produced an empty run. Zero
    // opacity is intentional and still retires without submitting a canvas.
    if (!edit.empty() && edit.size()<=ld8(o+30) && paint(edit)) {
        if (!ld8(o+19)) return true;
        if (std::any_of(canvas.rgba.begin(),canvas.rgba.end(),
                        [](std::uint32_t pixel){return pixel>>24;})) return post();
    }
    // A missing font glyph or a role that cannot fit the edited text leaves
    // the original native label eligible, never a second guest text draw.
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
    return paint({decoded.data(),text.size()/2}) && post();
}
void report_label_refusal(std::uint32_t source) {
    static bool reported=false;
    if (!reported) {
        reported=true;
        std::fprintf(stderr,"[at1-ui] native menu label %08x unavailable; guest text draw suppressed\n",source);
    }
}
}

void prepare_label_font() {
    load_label_edits();
#ifdef _WIN32
    label_cache.clear();
    label_baseline = -1;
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
        if (!at1_text::font_backend::prepare_label(font, error)) throw std::runtime_error(error);
        label_baseline = font.baseline * 4;
        ui::LabelGlyph period;
        (void)bundled_label_glyph(U'.', period); // Realize the outline path before frame 1.
    } catch (const std::exception &e) {
        std::fprintf(stderr,"[at1-ui] bundled label font refused: %s\n",e.what());
    }
#endif
}

// Journal lives in the original 2048-byte text scratch span. It has the same
// lifetime as the AOT frame, including budget resumption, not the prior line.
bool begin_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!span(frame,dialogue_frame)) return false;
    st32(frame+dialogue_mark,0);
    if(!dialogue_owner(frame,text) || c.r[28].w[0]!=0xa7ea70 || !ui::submitter.load() ||
       !span(ctx,104) || (ctx&15) || ld32(ctx+48)>=512 || g_watch_on ||
       static_cast<std::int32_t>(ld32(ctx+100))<0 || ld8(text+4)!=16 ||
       !ld16(text+22) || ld16(text+22)>512 || !ld16(text+24) || ld16(text+24)>512 ||
       ld16(text+174)!=100 || ld16(text+176)!=100) return false;
    const auto slot=text-64,ptr=ld32(text);
    const bool original=ptr==slot+244;
    if(!original && !at1_text::owns_dialogue_layout(slot,ptr)) return false;
    const auto bound=original?234u:4096u;
    if(!span(ptr,bound) || !dialogue_tokens({g_ram+ptr,bound},pairs,!original)) return false;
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
int finish_dialogue(Cpu &c,bool after_flush,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!dialogue_owner(frame,text) || ld32(frame+dialogue_mark)!=dialogue_signature) return 0;
    const auto count=ld32(frame+dialogue_count);
    require(count<=max_dialogue_glyphs && ld32(frame+2096)==0,"admitted dialogue journal drift");
    if(count && !after_flush && ld32(ctx+48)) return 1;
    st32(frame+dialogue_mark,0);
    if(count && (ld32(ctx+48) || !paint_dialogue(frame,text,pairs))) {
        static bool reported=false;
        if(!reported) { reported=true;std::fputs("[at1-ui] native dialogue canvas refused; guest glyphs suppressed\n",stderr); }
    }
    return 2;
}

// Plain field Items row names. The same type-15 leaf is used by other lists;
// only accept the ranged draw from this item menu and its live row command.
int draw_inventory_name(Cpu &c,std::span<const MenuCodepoint> pairs,
                        unsigned sp,unsigned w,unsigned ctx,bool resumed) {
    constexpr unsigned caller=0x117640, object_offset=464;
    const auto object=sp+object_offset;
    const auto fallback=[&]() {
        if(resumed) {
            c.r[4].d[0]=ctx;c.r[5].d[0]=object;c.r[31].d[0]=caller;
        }
        return 0;
    };
    if(!span(sp,2408) || ld16(w+12)!=15 || ld32(w)!=0xc265b0 ||
       ld32(w+16) || ld32(w+20) || (!resumed && (c.r[4].d[0]!=ctx || c.r[5].d[0]!=object)) ||
       (ld64(sp+2280)!=0x142658 && ld64(sp+2280)!=0x1426b8) ||
       ld64(sp+2352)!=0x14278c || ld64(sp+2384)!=0x31ae04 || ld64(sp+2400)!=0x2c497c)
        return fallback();
    const auto list=ld64(sp+2232),owner=ld64(sp+2368);
    if(owner>=kRamSize || list>=kRamSize || !span(std::uint32_t(list),2288) || list!=owner+2704 ||
       ld8(0xa76fb2) || ld8(0xa76fb3))
        return fallback(); // A dirty retail font still needs the original reload.
    if(ld16(list-12)!=3) return fallback(); // mode 4 has another numeric field
    constexpr unsigned base=0x4207b0, stride=4;
    const auto first=base+6*48;
    if(ld32(list)!=base || ld32(list+12)!=10 || ld32(list+16)!=6 ||
       ld32(list+20)!=stride || ld32(list+28)!=3 || w<first ||
       (w-first)%(stride*48) || (w-first)/(stride*48)>=10)
        return fallback();
    const auto row=(w-first)/(stride*48), count=ld32(list+24), start=ld32(list+2144);
    if(count>566 || start>=count || row>=count-start || ld32(list+36)!=list+2288)
        return fallback();
    const auto command=std::uint32_t(list+2288+(start+row)*ld32(list+28)*8);
    const auto source=ld32(w+24),max_glyphs=std::min(21u,unsigned(ld8(object+30)));
    if(!span(command,8) || ld16(command) || ld16(command+2)!=3 || ld32(command+4)!=source ||
       ld32(object)!=source || !span(source,max_glyphs*2+1) ||
       (ctx&15u) || !span(ctx,104) || ld32(ctx+48)>=512 ||
       static_cast<std::int32_t>(ld32(ctx+100))<0 || g_watch_on ||
       ld8(object+4)!=16 || ld16(object+20) || ld16(object+22)!=288 || ld16(object+24)!=288 ||
       ld16(object+26) || ld16(object+28) || ld8(object+31)!=255 || !ld8(object+19))
        return fallback();
    std::array<char32_t,21> text{};
    unsigned n=0;
    for(;n<max_glyphs && ld8(source+n*2);++n) {
        const auto pair=std::uint16_t(ld8(source+n*2)*256u+ld8(source+n*2+1));
        const auto found=std::lower_bound(pairs.begin(),pairs.end(),pair,
            [](const auto &entry,std::uint16_t code){return entry.pair<code;});
        if(pair<0x8000 || !ld8(source+n*2+1) || found==pairs.end() || found->pair!=pair)
            return fallback(); // controls or a non-retail glyph code
        text[n]=found->scalar;
    }
    if(!n || ld8(source+n*2)) return fallback();
    const auto x=ld32(object+8),y=ld32(object+12);
    constexpr unsigned ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if(x<ox || x>=ox+coordinates::width*16 || y<oy || y>=oy+coordinates::height*16)
        return fallback();
    const auto submit=ui::submitter.load();
    if(!submit) return fallback();
    // Leave enough room for the adjacent right-aligned stock quantity. Use
    // original logical coordinates; no label scaling or partial clipping.
    const int left=int(x-ox)/16, top=int(y-oy)/16;
    const auto quantity=w+48;
    if(ld32(quantity)!=0x40ce90 || ld16(quantity+12)!=20 || ld32(quantity+16)>999999 || ld32(quantity+20)>999999999)
        return fallback();
    // 119a94 font 2 measures U1-U0+1 for the live nonnegative decimal;
    // each of the ten bound 40ce90 digit descriptors is exactly 12 px.
    unsigned digits=1;
    for(auto value=ld32(quantity+16);value>=10;value/=10) ++digits;
    const int right=left+int(std::int16_t(ld16(quantity+4)))-int(std::int16_t(ld16(w+4)))-int(12*digits);
    const int bottom=top+24;
    ui::Canvas canvas;
    const auto rgb=[](unsigned v){return std::min(255u,(v*255u+64u)/128u);};
    const auto color=rgb(ld8(object+16))|(rgb(ld8(object+17))<<8)|(rgb(ld8(object+18))<<16);
    if(!ui::paint_label({text.data(),n},ui::LabelRole::menu_item,int(x-ox),int(y-oy),
                       {left,top,right,bottom},color,ld8(object+19),label_font,canvas) ||
       std::none_of(canvas.rgba.begin(),canvas.rgba.end(),[](auto rgba){return rgba>>24;}))
        return fallback();
    if(!resumed && ld32(ctx+48)) return 1; // original queued chrome must precede the name
    if(ld32(ctx+48) || !submit(canvas)) return fallback();
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

int draw_menu_label(Cpu &c,std::span<const MenuLabel> main,std::span<const MenuLabel> system,
                    std::span<const MenuLabel> items_names,std::span<const MenuCodepoint> pairs) {
    constexpr unsigned draw=0x13233c, caller=0x117640, widget_frame=2224, list_frame=48, pixel_frame=16;
    const bool resumed=c.r[31].d[0]==draw;
    if(!resumed && c.r[31].d[0]!=caller) return 0;
    const auto sp=c.r[29].w[0], w=c.r[21].w[0], ctx=c.r[23].w[0];
    const auto foreign=[&]() {require(!resumed,"native menu flush lost source frame");return 0;};
    if(c.r[28].d[0]!=0xa7ea70 || c.r[29].d[0]!=sp || c.r[21].d[0]!=w || c.r[23].d[0]!=ctx ||
       !span(sp,widget_frame+list_frame+pixel_frame+72) || !span(w,48)) return foreign();
    const auto widget_return=ld64(sp+2216);
    if(widget_return==0x116480) {
        // Synchronous render receipts make rejection reversible but may stall
        // multiple times per inventory frame. Do not enable before live QA.
        static const bool qa=[]() {
            const auto *value=std::getenv("AT1_NATIVE_INVENTORY_NAMES_QA");
            return value && std::string_view(value)=="1";
        }();
        if(qa) return draw_inventory_name(c,pairs,sp,w,ctx,resumed);
    }
    if(widget_return!=0x1163f4) return foreign();
    const bool context_ok=!(ctx&15u) && span(ctx,104) && ld32(ctx+48)<512;
    if(ld64(sp+2256)==0x2c09b8) {
        // The field menu's party grid and the Items target grid share the same
        // mode-0 card producer. Keep the distinct owners above the grid frame.
        // Each frame saves its caller's r17: list -> card -> grid -> context.
        const auto card=ld64(sp+2232), grid=ld64(sp+2408);
        const auto object=sp+464;
        const auto fallback=[&]() {
            if(resumed) {
                c.r[4].d[0]=ctx;c.r[5].d[0]=object;c.r[31].d[0]=caller;
            }
            return 0;
        };
        if(!span(sp,2528) || ld64(sp+2464)!=0x2c18f4 ||
           grid>=kRamSize || !span(std::uint32_t(grid),42900) || (grid&15) ||
           card<grid+16 || card>=grid+16+8*5360 || (card-grid-16)%5360 ||
           w!=card+308 || !ld8(card+13) || ld16(card+104)!=0 || ld16(w+12)!=15 ||
           ld32(card+212)!=0x411020 || ld32(card+228)!=192 || ld32(card+232)!=94 ||
           ld32(w+4)!=0x00090011 || ld32(w+16) || ld32(w+20) ||
           (!resumed && (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx))) return fallback();
        const auto grid_return=ld64(sp+2520);
        if(grid_return==0x2bf694) {
            // 0x2bf4ec stores its 44848-byte field owner at its own SP, using
            // the embedded grid at +1584 and the original field draw context.
            const auto field=sp+2528;
            const auto count=ld16(grid+42896);
            if(!span(field,44848) || grid!=field+1584 || ld64(sp+2496)!=field ||
               ctx!=0xade9c0 || ld64(sp+2488)!=ctx || count>8 || card>=grid+16+count*5360)
                return fallback();
        } else if(grid_return!=0x2c22d4 || !span(sp,2552) || ld64(sp+2544)!=0x327d34) {
            return fallback();
        }
        const unsigned actor=ld16(card+112),source=ld32(w+24);
        if(actor>=items_names.size() || ld32(0x6f2028+actor*4)!=source || items_names[actor].source!=source ||
           ld32(object)!=source || !context_ok || g_watch_on ||
           static_cast<std::int32_t>(ld32(ctx+100))<0) return fallback();
        const auto x=ld32(card+52), y=ld32(card+56);
        if(x<1728*16 || x>(1728+640-192)*16 || y<1824*16 || y>(1824+448-94)*16 ||
           ld32(object+8)!=x+17*16 || ld32(object+12)!=y+9*16 ||
           ld8(object+4)!=16 || ld16(object+22)!=18*16 || ld16(object+24)!=18*16 ||
           !ld8(object+19)) return fallback();
        if(!resumed && ld32(ctx+48)) return 1;
        const int left=int(x/16)-1728,top=int(y/16)-1824;
        if(ld32(ctx+48) || !menu_canvas(items_names[actor],pairs,object,ui::LabelRole::actor_name,
                                       {left,top,left+192,top+94}, actor<label_edits.actor.size()
                                           ? std::u32string_view(label_edits.actor[actor]) : std::u32string_view{}))
            report_label_refusal(source);
        c.r[31].d[0]=caller;c.pc=caller;return 2;
    }
    if(ld64(sp+widget_frame+32)!=0x11907c) return foreign();
    const auto outer=ld64(sp+widget_frame+list_frame);
    const bool field=outer==0x2bedf4 && ld16(w+12)==15;
    const bool base_system=outer==0x11e4e8 && ld16(w+12)==16 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+16)==0x11e430 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+32+16)==0x2cda90;
    if(!field && !base_system) return foreign();
    const auto labels=field?main:system;
    const auto object=sp+(field?464:656), source=ld32(w+24);
    const auto label=std::find_if(labels.begin(),labels.end(),[=](const auto &v){return v.source==source;});
    if(label==labels.end() || ld32(object)!=source ||
       (!resumed && (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx))) return foreign();
    if(context_ok && static_cast<std::int32_t>(ld32(ctx+100))>=0 && !g_watch_on) {
        if(!resumed && ld32(ctx+48)) return 1;
        const auto row=std::size_t(label-labels.begin());
        const auto edit=field ? (row<label_edits.field.size() ? std::u32string_view(label_edits.field[row])
                                                             : std::u32string_view{}) : system_label_edit(source);
        if(ld32(ctx+48) || !menu_canvas(*label,pairs,object,field?ui::LabelRole::menu_item:ui::LabelRole::setting_value,
                                       {0,0,coordinates::width,coordinates::height},edit))
            report_label_refusal(source);
    }
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

bool configure(const std::filesystem::path &package,std::span<const std::uint8_t> elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    error.clear();if(state.attempted){error="UI configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"UI mode");
        require(at1_text::supports_elf(elf),"actual UI ELF hash drift");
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
        for(std::size_t i=0;i<state.font.size();i+=2)require(!scalar(std::uint16_t(state.font[i]*256+state.font[i+1])),"UI owned/original glyph collision");
        auto bytes=read(package,32u<<20);std::size_t pos=0;
        auto take=[&](std::size_t n) {require(pos<=bytes.size()&&n<=bytes.size()-pos,"truncated UI package");Bytes b(bytes.begin()+pos,bytes.begin()+pos+n);pos+=n;return b;};
        auto u32=[&]() {auto w=word(bytes,pos);pos+=4;return w;};
        auto magic=take(8);require(std::memcmp(magic.data(),"AT1UI01\0",8)==0,"UI package format");
        constexpr std::uint8_t hash[]={0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};
        require(take(32)==Bytes(std::begin(hash),std::end(hash)),"UI package ELF binding");
        auto rows=u32();require(rows>0&&rows<=4096,"UI target count");std::set<std::uint32_t> offsets;std::set<char32_t> glyphs;
        for(unsigned i=0;i<rows;++i) {
            auto off=u32(),ns=u32(),nt=u32(),flags=u32();
            require(offsets.insert(off).second && ns>0 && ns<=4096 && nt>0 && nt<=4096 && flags<=1,"UI row identity/bounds");
            Target t;t.source=address(off,ns);t.original=take(ns);t.target=take(nt);t.format=flags!=0;
            require(std::equal(t.original.begin(),t.original.end(),elf.begin()+off),"UI actual ELF C-string drift");
            parse(t,false);parse(t,true);
            for(auto at:t.ordinary)if(auto ch=scalar(std::uint16_t(t.target[at]*256+t.target[at+1])))glyphs.insert(ch);
            if(t.format)++stats.deferred_templates;
            else {
                t.blob_offset=std::uint32_t(state.blob.size());state.blob.insert(state.blob.end(),t.target.begin(),t.target.end());
                state.blob.resize((state.blob.size()+31)&~std::size_t(15),0);
            }
            state.targets.push_back(std::move(t));
        }
        require(pos==bytes.size(),"UI package EOF/trailing bytes");
        // The optional EVD-choice bridge shares this exact finite domain. Ask
        // the parent tile provider for all owned pairs before boot, so later
        // generation-bound choices cannot introduce an unprewarmed letter.
        for(char32_t ch=32;ch<=126;++ch)glyphs.insert(ch);
        for(char32_t ch=0x410;ch<=0x44f;++ch)glyphs.insert(ch);
        glyphs.insert(0x401);glyphs.insert(0x451);glyphs.insert(U'…');
        state.glyphs.assign(glyphs.begin(),glyphs.end());state.mode=mode;state.proportional=font.proportional;
        if(mode==at1_text::Mode::present && font.proportional)for(auto ch:state.glyphs) {
            at1_text::Tile tile;at1_text::NativeGlyphMetrics m;std::string why;
            require(at1_text::rasterize_translated_glyph(ch,font,tile,why,&m),why.c_str());
            require(m.advance>0&&m.advance<=24 && m.ink_right>=0&&m.ink_right<=24,"UI font metrics bound");
            auto pair=at1_text::translated_glyph_cp932(ch);
            state.metrics.emplace_back(pair,m);
        }
        if(mode==at1_text::Mode::present) {
            std::string why;
            require(at1_text::reserve_external_text_blob(state.blob,state.pool_offset,why),why.c_str());
        }
        state.configured=true;return true;
    } catch(const std::exception &e) {
        error=e.what();state.configured=false;state.targets.clear();state.blob.clear();return false;
    }
}
bool configure(const std::filesystem::path &package,const std::filesystem::path &elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    try {auto b=read(elf,16u<<20);return configure(package,b,mode,font,error);}catch(const std::exception &e){error=e.what();return false;}
}
std::span<const std::uint8_t> guest_blob() {return state.blob;}
std::span<const char32_t> required_glyphs() {return state.glyphs;}
bool state_requires_cold_boot() {return state.configured && !state.targets.empty();}
bool publish(std::uint32_t base,std::string &error) {
    error.clear();
    if(!state.configured || state.mode!=at1_text::Mode::present || state.base || (base&15) || base<state.elf_end || !equal(base,state.blob)) {
        error="UI publication requires copied immutable legal heap subspan, alignment, cold process";return false;
    }
    state.base=base;for(auto &t:state.targets)if(!t.format && !t.external)t.pointer=base+t.blob_offset;return true;
}
bool wants_buffer(const Cpu &c,std::uint32_t pc) {
    if(!state.configured || (pc!=0x132af0 && pc!=0x13233c))return false;
    auto o=object(c,pc);if(!span(o,180))return false;auto i=find_source(ld32(o));
    return i<state.targets.size() && !state.targets[i].format;
}
bool observe(Cpu &c,std::uint32_t pc) {
    if(!state.configured)return false;
    if(pc==0x13f2e8){copied_dialogue(c);return false;}
    if(state.mode==at1_text::Mode::present && (pc==0x132e34 || pc==0x1324fc)){end(c,pc);return false;}
    if(pc==0x1321d4 || pc==0x132cd8 || pc==0x132c0c) {
        if(state.mode==at1_text::Mode::present)metric(c,pc);return false;
    }
    if(pc!=0x132af0 && pc!=0x13233c)return false;
    auto o=object(c,pc);if(!span(o,180))return false;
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
    // Preserve all native styles, N, counters, alignment, CR/IM/SP and outcomes.
    // Conservative line-array bound; do not authorize an unknown larger domain.
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !admission(t,o) || state.scopes.size()>=64) {++stats.refusals;return false;}
    if(!t.pointer && !t.external) {
        std::string why;
        if(!at1_text::ensure_external_text_blob(c,pc,why)) {++stats.refusals;return false;}
        auto base=at1_text::external_text_address(state.pool_offset,state.blob.size());
        require(publish(base,why),why.c_str());
    }
    if(!t.pointer){++stats.refusals;return false;}
    require(equal(t.pointer,t.target),"published UI translation drift; terminate session");
    state.scopes.push_back({c.r[29].w[0],o,t.source,t.pointer,pc==0x132af0?2176u:2160u,i});
    st32(o,t.pointer);if(pc==0x132af0)++stats.measurements;else ++stats.draws;
    return false;
}
bool bind_external(std::uint64_t generation,std::uint32_t source,std::span<const std::uint8_t> original,
                   std::uint32_t translated,std::span<const std::uint8_t> target,std::string &error) {
    error.clear();try {
        auto reusable=std::find_if(state.targets.begin(),state.targets.end(),[](auto &t){return t.external&&!t.live;});
        require(state.configured && generation && (state.targets.size()<8192 || reusable!=state.targets.end()),"UI external generation/binding capacity");
        require(source!=translated && equal(source,original) && equal(translated,target),"UI external source/translation readback");
        for(auto &t:state.targets)if(t.live)require(t.source!=source && t.pointer!=translated,"duplicate UI external alias");
        Target t;t.source=source;t.pointer=translated;t.original.assign(original.begin(),original.end());t.target.assign(target.begin(),target.end());t.external=true;t.generation=generation;
        parse(t,false);t.format=std::find(t.controls.begin(),t.controls.end(),"%s")!=t.controls.end();parse(t,true);
        require(!t.format,"UI external printf templates unsupported");
        for(auto at:t.ordinary)if(auto ch=scalar(std::uint16_t(t.target[at]*256+t.target[at+1]))) {
            require(!state.proportional || std::any_of(state.metrics.begin(),state.metrics.end(),[&](auto &m){return m.first==std::uint16_t(t.target[at]*256+t.target[at+1]);}),"external glyph metrics not prewarmed");
            require(std::find(state.glyphs.begin(),state.glyphs.end(),ch)!=state.glyphs.end(),"external glyph provider not admitted by UI configuration");
        }
        if(reusable==state.targets.end())state.targets.push_back(std::move(t));else *reusable=std::move(t);
        ++stats.external_bindings;return true;
    } catch(const std::exception &e){error=e.what();return false;}
}
void unbind_external(std::uint64_t generation) {
    for(auto &s:state.scopes)require(!state.targets[s.target].external || state.targets[s.target].generation!=generation,"revoke active UI choice scope; terminate session");
    for(auto &t:state.targets)if(t.external && t.generation==generation)t.live=false;
}
std::uint32_t prompt_source_identity(const Cpu &c,std::uint32_t pc) {
    if(pc!=0x132af0 && pc!=0x13233c)return 0;
    const auto o=object(c,pc);if(!span(o,180))return 0;
    for(auto i=state.scopes.rbegin();i!=state.scopes.rend();++i)
        if(i->sp==c.r[29].w[0] && i->object==o && i->pointer==ld32(o))return state.targets[i->target].source;
    return ld32(o); // direct JP consumer, still authenticated by prompt owner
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
