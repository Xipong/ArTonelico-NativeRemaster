#include "at1_ui_text.hpp"
#include "at1_text_heap.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>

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
