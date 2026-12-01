#include "at1_name_text.hpp"
#include "at1_native_ui.hpp"
#include "source_memory_revision.hpp"
#include "at1_ui_text.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace ps2::at1_name_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t panel=0x4177b0, record=panel+96, sprite=0x40ff80;
constexpr std::uint32_t slot_base=0xc3fb98;
// Parallel table indices are not inferred from 185120's eight-entry getter.
// The actual selected retail TIM crops independently establish these identities;
// the test receipt binds their bytes, texture registry and original name records.
constexpr std::uint32_t names[][2]={{1,0x9b1ca0},{2,0x9b1cb0},{3,0x9b1cb8},
    {4,0x9b1cc0},{5,0x9b1cd0},{6,0x9b1ce0},{7,0x9b1cf0},{8,0x9b1d20},
    {9,0x9b1d00},{10,0x9b1d28},
    {49,0x9b2230}}; // AT_NAME05, Event/8.evd:dialogue/13
// Dominant interior RGB555 entries in the independently pinned actual TIM
// crops, not C-string-table order or a global font CLUT. Bit15 is TIM STP.
constexpr std::uint16_t fills[]={0x1918,0x5138,0x592e,0x2a26,0x09f8,
    0x2a26,0x592e,0x5138,0x65a6,0x39ce,0x09f8};
std::uint8_t tint(unsigned row,unsigned channel) {
    // The source material uses 128 as unity; round the selected RGB555 channel.
    return std::uint8_t((((fills[row]>>(channel*5))&31)*128+15)/31);
}
// Actual producer, list caller, type-dispatch, type15 constructor, text consumer.
constexpr std::uint32_t words[][2] = {
    {0x13ffb4,0x25efffff}, {0x13ffb8,0xa5cf0068},
    {0x1401e4,0x0c046418}, {0x119060,0x27bdfff0},
    {0x119074,0x0c0458ec}, {0x1163ec,0x0c045962},
    {0x116588,0x27bdf750}, {0x117164,0x8eaf0018},
    {0x116510,0x27bdffe0}, {0x117638,0x0c04c8cf},
    {0x11763c,0x00000000}, {0x117640,0x10000668}, {0x117644,0x8eaf001c},
    {0x13233c,0x27bdf790}, {0x131440,0x27bdffe0},
    {0x968110,0x118b58}, {0x96814c,0x117164},
};
struct Name {std::uint32_t id{},source{};Bytes original,image,target;std::u32string text;};
struct State {
    bool attempted{},configured{};at1_text::Mode mode=at1_text::Mode::observe_only;
    std::uint32_t reported_native{};std::vector<Name> rows;
} state;
Counters stats;
void require(bool yes,const char *why) {if(!yes)throw std::runtime_error(why);}
bool span(std::uint32_t a,std::size_t n) {return a>=0x100000 && n<=kRamSize && a<=kRamSize-n;}
bool equal(std::uint32_t a,std::span<const std::uint8_t> b) {
    return span(a,b.size()) && std::equal(b.begin(),b.end(),g_ram+a);
}
std::uint32_t word(std::span<const std::uint8_t> b,std::size_t p) {
    require(p<=b.size()&&b.size()-p>=4,"truncated name package/ELF");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
std::size_t elf_offset(std::span<const std::uint8_t> e,std::uint32_t va,std::size_t n) {
    const auto ph=word(e,28);require(e.size()>=52 && e[42]==32 && !e[43],"name ELF32 program headers");
    const auto count=e[44]|(unsigned(e[45])<<8);unsigned hits=0;std::size_t out=0;
    for(unsigned i=0;i<count;++i) {
        const auto at=std::size_t(ph)+32*i;if(word(e,at)!=1)continue;
        auto off=word(e,at+4),base=word(e,at+8),size=word(e,at+16);
        if(va>=base && std::uint64_t(va)+n<=std::uint64_t(base)+size) {++hits;out=off+va-base;}
    }
    require(hits==1 && out<=e.size() && n<=e.size()-out,"name ELF PT_LOAD mapping");return out;
}
Bytes read(const std::filesystem::path &p) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open name UI package");
    auto n=f.tellg();require(n>0 && std::uint64_t(n)<=at1_ui_text::package_max_bytes,"name UI package size");
    Bytes b(static_cast<std::size_t>(n));f.seekg(0);f.read(reinterpret_cast<char*>(b.data()),n);
    require(bool(f),"truncated name UI package");return b;
}
char32_t scalar(std::uint16_t pair) {
    if(pair>=0xf040 && pair<=0xf09f && pair!=0xf07f)return 0x20+pair-0xf040-(pair>0xf07f);
    for(char32_t c=0x410;c<=0x44f;++c)if(at1_text::russian_cp932(c)==pair)return c;
    for(auto c:{char32_t(0x401),char32_t(0x451)})if(at1_text::russian_cp932(c)==pair)return c;
    return 0;
}
bool resident() {
    namespace revision=source_memory_revision;
    static revision::CachedCheck proof;
    const bool immutable=proof.matches(revision::revision(g_ram,revision::Proof::speaker_name),[]{
        for(const auto &w:words)if(ld32(w[0])!=w[1])return false;
        for(const auto &row:state.rows)
            if(!equal(row.source,row.original) || !equal(sprite+(row.id-1)*20,row.image))return false;
        return true;
    });
    return immutable && ld32(0x58efe0)==panel;
}
}
bool configure(const std::filesystem::path &package,std::span<const std::uint8_t> elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    error.clear();if(state.attempted){error="name configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"name mode");
        require(at1_text::supports_elf(elf),"actual name ELF hash drift");
        require(at1_ui_text::cold_name_source(package,mode,font),"configure the same UI package before names");
        for(const auto &w:words)require(word(elf,elf_offset(elf,w[0],4))==w[1],"name source instruction/data drift");
        for(const auto &n:names) {
            Name row;row.id=n[0];row.source=n[1];
            auto off=elf_offset(elf,row.source,1);
            for(unsigned i=0;i<128 && off+i<elf.size();++i){row.original.push_back(elf[off+i]);if(!elf[off+i])break;}
            require(row.original.size()>1 && row.original.back()==0,"name original C-string bounds");
            auto so=elf_offset(elf,sprite+(row.id-1)*20,20);
            row.image.assign(elf.begin()+so,elf.begin()+so+20);
            namespace rev=source_memory_revision;
            require(rev::covers_data(rev::Proof::speaker_name,row.source,row.original.size()) &&
                    rev::covers_data(rev::Proof::speaker_name,sprite+(row.id-1)*20,row.image.size()),
                    "name immutable source invalidation coverage");
            state.rows.push_back(std::move(row));
        }
        unsigned found=0;
        for (auto &row:state.rows) {
            if (const auto admitted=at1_ui_text::cold_name_row(row.source)) {
                require(admitted->format==0 && std::ranges::equal(row.original,admitted->original),
                        "name source row identity");
                row.target.assign(admitted->target.begin(),admitted->target.end());
                ++found;
            }
        }
        // Names are an optional consumer of a valid UI package. A custom UI
        // subset or fixed-grid mode does not request this outline compositor.
        // UI still authenticates the complete package; matched name identities
        // above keep their exact source/flags/duplicate guards.
        if(!found || (mode==at1_text::Mode::present && !font.proportional)) {
            state.mode=mode;return true;
        }
        for(auto &row:state.rows) {
            if(row.target==row.original)row.target.clear();
            if(row.target.empty())continue;
            require(row.target.size()>1 && row.target.back()==0 && row.target.size()%2==1,"name ordinary target bounds");
            for(std::size_t i=0;i+1<row.target.size();i+=2) {
                const auto c=scalar(std::uint16_t(row.target[i]*256+row.target[i+1]));require(c!=0,"name target must contain only translated ordinary glyphs");
                row.text.push_back(c);
            }
        }
        state.mode=mode;
        state.configured=std::any_of(state.rows.begin(),state.rows.end(),[](const auto &row){return !row.target.empty();});
        return true;
    } catch(const std::exception &e) {error=e.what();state.configured=false;return false;}
}
bool configure(const std::filesystem::path &package,const std::filesystem::path &elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    try {auto bytes=read(elf);return configure(package,bytes,mode,font,error);}
    catch(const std::exception &e){error=e.what();return false;}
}
bool state_requires_cold_boot() {return state.configured;}
namespace {
struct Selection {const Name *name{};unsigned slot{};int x{};};
Selection select(const Cpu &c) {
    if(!state.configured || c.r[5].w[0]!=record) return {};
    // 119060 allocates 16 bytes, then 1163b0 allocates 48 bytes. Both saved RAs
    // and the saved original r17=slot+16 authenticate the actual dialogue owner.
    const auto sp=c.r[29].w[0];
    if(!span(sp,64) || (sp&15) || c.r[31].w[0]!=0x1163f4 || ld32(sp+32)!=0x11907c || ld32(sp+48)!=0x1401ec || !resident()) return {};
    const auto s=ld32(sp+8)-16;
    if(s<slot_base || s>=slot_base+5*480 || (s-slot_base)%480 || !span(s,480) ||
       ld16(s)==0xffff || ld8(s+18)!=0 || ld16(s+28)!=100 ||
       ld32(record)!=sprite || ld16(record+6)!=7 || ld32(record+12)!=0 ||
       ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000) return {};
    const auto id=ld16(s+42);
    const auto selected=std::find_if(state.rows.begin(),state.rows.end(),[=](const auto &r){return r.id==id;});
    if(selected==state.rows.end() || ld32(record+8)!=id-1u) return {};
    const auto &row=*selected;
    if(row.target.empty())return {}; // no name translation in this UI subset
    const auto x=static_cast<std::int16_t>(ld16(record+4));const auto width=ld32(panel+16);
    if(width<137 || width>640 || (x!=21 && x!=int(width)-137)) return {};
    return {&row,s,x};
}
}

int draw_high(Cpu &c) {
    namespace ui = ::at1::native_ui;
    namespace coords = ::at1::ui_coordinates::source;
    constexpr unsigned caller=0x1163f4;
    if(state.mode!=at1_text::Mode::present) return 0;
    const auto selection=select(c);
    const auto *row=selection.name;
    if(!row || c.r[28].w[0]!=0xa7ea70 || g_watch_on) return 0;
    const auto ctx=c.r[4].w[0];
    if((ctx&15) || !span(ctx,104) || static_cast<std::int32_t>(ld32(ctx+100))<0 ||
       c.r[4].d[0]!=c.r[19].d[0] || c.r[5].d[0]!=c.r[16].d[0] ||
       c.r[6].d[0]!=c.r[18].d[0] || c.r[7].d[0]!=c.r[17].d[0]) return 0;
    const auto opacity=ld8(0xc265dc);
    if(!opacity) {c.pc=caller;return 2;}
    const auto x=std::int64_t(c.r[6].w[0])+(selection.x-coords::gs_origin_x)*16;
    const auto y=std::int64_t(c.r[7].w[0])-coords::gs_origin_y*16;
    if(x<0 || x>=coords::width*16 || y<0 || y>=coords::height*16 || opacity>128) return 0;
    const auto submit=ui::submitter.load();
    require(submit && at1_ui_text::label_font_ready(),"owned native speaker renderer is unavailable");
    const auto index=unsigned(row-state.rows.data());
    std::uint32_t rgb=0;
    for(unsigned ch=0;ch<3;++ch) rgb|=std::min(255u,(unsigned(tint(index,ch))*255+64)/128)<<(8*ch);
    ui::Canvas scratch;
    const auto *canvas=at1_ui_text::prepare_speaker_name(row->id,row->text,int(x),int(y),rgb,opacity,scratch);
    require(canvas,"owned native speaker layout refused");
    const auto density=canvas->raster_scale;
    const auto ink_x=canvas->x,ink_y=canvas->y;
    require(submit(*canvas),"owned native speaker submission refused");
    ++stats.matched;++stats.native_draws;
    const auto bit=1u<<index;
    if(!(state.reported_native&bit)) {
        state.reported_native|=bit;
        std::fprintf(stderr,"[at1-name] native speaker id=%u density=%u at=%d,%d\n",
                     row->id,density,ink_x,ink_y);
    }
    c.pc=caller;
    return 2;
}

Counters counters(){return stats;}
void report(){std::fprintf(stderr,"[at1-name] matched=%llu native=%llu scope=name-ids-1-10,49-style-0\n",
    static_cast<unsigned long long>(stats.matched),static_cast<unsigned long long>(stats.native_draws));}
}
