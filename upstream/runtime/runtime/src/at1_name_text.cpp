#include "at1_name_text.hpp"
#include "at1_native_ui.hpp"
#include "at1_text_heap.hpp"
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
constexpr int offsets[][2]={{-1,-1},{0,-1},{1,-1},{-1,0},{1,0},
    {-1,1},{0,1},{1,1},{0,0}};
std::uint8_t tint(unsigned row,unsigned channel) {
    // Native GS MODULATE uses 128 as unity; round the selected RGB555 channel.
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
struct Name {std::uint32_t id{},source{},blob_offset{};int center_offset16{};Bytes original,image,target;std::u32string text;};
struct Draw {
    std::uint32_t entry_sp,slot,shadow,context,x,y;
    unsigned row,pass{};std::uint8_t alpha;
};
struct State {
    bool attempted{},configured{};at1_text::Mode mode=at1_text::Mode::observe_only;
    std::uint32_t pool_offset{},reported_native{};Bytes descriptor;std::vector<Name> rows;
    std::vector<Draw> draws;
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
void reserve() {
    std::string why;require(at1_text::reserve_external_text_blob(state.descriptor,state.pool_offset,why),why.c_str());
}
bool resident() {
    for(const auto &w:words)if(ld32(w[0])!=w[1])return false;
    return ld32(0x58efe0)==panel;
}
struct NameInk {
    int left=::at1::native_ui::speaker_box_width,right=0;
    bool append(const at1_text::Tile &tile,int pen) {
        // The 24px tile starts one row above the header. Keep that baseline
        // and room for the one-pixel outline, including descenders.
        for(int y=0;y<24;++y)for(int x=0;x<24;++x)
            if((tile[y*12+x/2]>>((x%2)*4))&15) {
                if(y<2)return false;
                left=std::min(left,pen+x);right=std::max(right,pen+x+1);
            }
        return true;
    }
    std::optional<int> center16() const {
        namespace src=::at1::ui_coordinates::source;
        constexpr int width=::at1::native_ui::speaker_box_width;
        if(left>=right)return {};
        const auto offset=src::dock_group({(left-1)*16,0,(right+1)*16,1},
                                         {0,0,width*16,1},src::AxisDock{::at1::ui_coordinates::Edge::center});
        if(!offset)return {};
        return offset->dx16;
    }
};
}
bool configure(const std::filesystem::path &package,std::span<const std::uint8_t> elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    error.clear();if(state.attempted){error="name configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"name mode");
        require(at1_text::supports_elf(elf),"actual name ELF hash drift");
        require(at1_ui_text::state_requires_cold_boot(),"configure the same UI package before names");
        for(const auto &w:words)require(word(elf,elf_offset(elf,w[0],4))==w[1],"name source instruction/data drift");
        for(const auto &n:names) {
            Name row;row.id=n[0];row.source=n[1];
            auto off=elf_offset(elf,row.source,1);
            for(unsigned i=0;i<128 && off+i<elf.size();++i){row.original.push_back(elf[off+i]);if(!elf[off+i])break;}
            require(row.original.size()>1 && row.original.back()==0,"name original C-string bounds");
            auto so=elf_offset(elf,sprite+(row.id-1)*20,20);
            row.image.assign(elf.begin()+so,elf.begin()+so+20);state.rows.push_back(std::move(row));
        }
        auto b=read(package);require(b.size()>=44 && std::equal(b.begin(),b.begin()+8,"AT1UI01\0"),"name UI package format");
        // The UI owner validates the complete payload. Independently bind its
        // executable identity and exact selected source rows, not equal contents.
        constexpr std::array<std::uint8_t,32> digest{0x2f,0x0a,0x3f,0xe2,0xd1,0x05,0x74,0x66,0x0c,0xe2,0x01,0xce,0x67,0x0d,0x4f,0x6e,0x74,0x56,0x8e,0x15,0xbe,0x83,0xb9,0xd8,0x79,0xc5,0x8e,0x17,0x17,0xfa,0x5a,0x15};
        require(std::equal(digest.begin(),digest.end(),b.begin()+8),"name package ELF binding");
        const auto count=word(b,40);require(count>0 && count<=at1_ui_text::package_max_rows,"name UI row count");
        std::size_t at=44;unsigned found=0;
        for(unsigned i=0;i<count;++i) {
            const auto off=word(b,at),ns=word(b,at+4),nt=word(b,at+8),flags=word(b,at+12);at+=16;
            require(ns>0 && ns<=at1_ui_text::package_max_row_bytes && nt>0 && nt<=at1_ui_text::package_max_row_bytes &&
                    at<=b.size() && std::uint64_t(ns)+nt<=b.size()-at,"name UI row bounds");
            for(auto &row:state.rows)if(off==elf_offset(elf,row.source,row.original.size())) {
                require(row.target.empty() && flags==0 && ns==row.original.size() && std::equal(row.original.begin(),row.original.end(),b.begin()+at),"name source row identity");
                row.target.assign(b.begin()+at+ns,b.begin()+at+ns+nt);++found;
            }
            at+=std::size_t(ns)+nt;
        }
        require(at==b.size() && found<=std::size(names),"name exact UI rows/EOF");
        // Names are an optional consumer of a valid UI package. A custom UI
        // subset or the retained fixed-grid mode must not become a boot error.
        // UI still authenticates the complete package; matched name identities
        // above keep their exact source/flags/duplicate guards.
        if(!found || (mode==at1_text::Mode::present && !font.proportional)) {
            state.mode=mode;return true;
        }
        for(auto &row:state.rows) {
        if(row.target==row.original)row.target.clear();
        if(row.target.empty())continue;
        require(row.target.size()>1 && row.target.back()==0 && row.target.size()%2==1,"name ordinary target bounds");
        int pen=0;NameInk ink;
        for(std::size_t i=0;i+1<row.target.size();i+=2) {
            const auto c=scalar(std::uint16_t(row.target[i]*256+row.target[i+1]));require(c!=0,"name target must contain only translated ordinary glyphs");
            row.text.push_back(c);
            if(mode==at1_text::Mode::present) {
                at1_text::Tile tile;at1_text::NativeGlyphMetrics m;std::string why;
                require(font.proportional,"name presentation requires the shared proportional UI font");
                require(at1_text::rasterize_translated_glyph(c,font,tile,why,&m),why.c_str());
                require(m.advance>0 && m.advance<=24 && m.ink_right>=0 && m.ink_right<=24,"name font metrics");
                require(ink.append(tile,pen),"name outline would leave original 116x24 header");
                pen+=m.advance;
            }
        }
        if(mode==at1_text::Mode::present) {
            const auto offset=ink.center16();
            require(pen<=::at1::native_ui::speaker_box_width && offset.has_value(),
                    "outlined name does not fit original 116x24 header");
            row.center_offset16=*offset;
        }
        // Immutable shadow, not a mutation of record 2 or the original ELF. Its
        // source pointer deliberately remains native; UI owns substitution and
        // proportional advances in the native type15 stack-local text object.
        auto po=elf_offset(elf,record,48);row.blob_offset=std::uint32_t(state.descriptor.size());
        state.descriptor.insert(state.descriptor.end(),elf.begin()+po,elf.begin()+po+48);
        auto put=[&](unsigned p,std::uint32_t v){for(unsigned i=0;i<4;++i)state.descriptor[row.blob_offset+p+i]=std::uint8_t(v>>(8*i));};
        // Fill at (0,6), one pixel above the old unoutlined (0,7), keeps real
        // GDI descenders plus outline inside the native name box. First pass
        // is (-1,-1). +28 stays zero: no native global colour/cache mutation.
        put(4,0x0005ffff);put(8,0);put(12,15);put(16,255);put(20,24);put(24,row.source);put(28,0);
        }
        state.mode=mode;
        state.configured=std::any_of(state.rows.begin(),state.rows.end(),[](const auto &row){return !row.target.empty();});
        if(state.configured && mode==at1_text::Mode::present)reserve();return true;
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
    if(!equal(row.source,row.original) || !equal(sprite+(row.id-1)*20,row.image) ||
       width<137 || width>640 || (x!=21 && x!=int(width)-137)) return {};
    return {&row,s,x};
}
}

int draw_high(Cpu &c) {
    namespace ui = ::at1::native_ui;
    namespace coords = ::at1::ui_coordinates::source;
    constexpr unsigned entry=0x116588, caller=0x1163f4;
    const bool resumed=c.r[31].d[0]==entry;
    if(resumed) {
        // The 1163b0 list owns these saved arguments across the original
        // packet flush, even if the EE scheduler yielded inside 10694c.
        c.r[4].d[0]=c.r[19].d[0];c.r[5].d[0]=c.r[16].d[0];
        c.r[6].d[0]=c.r[18].d[0];c.r[7].d[0]=c.r[17].d[0];c.r[31].d[0]=caller;
    }
    const auto submit=ui::submitter.load();
    if(state.mode!=at1_text::Mode::present || !submit || !at1_ui_text::label_font_ready()) return 0;
    const auto selection=select(c);
    const auto *row=selection.name;
    if(!row || c.r[28].w[0]!=0xa7ea70 || g_watch_on) return 0;
    const auto ctx=c.r[4].w[0];
    if((ctx&15) || !span(ctx,104) || ld32(ctx+48)>=512 || static_cast<std::int32_t>(ld32(ctx+100))<0 ||
       c.r[4].d[0]!=c.r[19].d[0] || c.r[5].d[0]!=c.r[16].d[0] ||
       c.r[6].d[0]!=c.r[18].d[0] || c.r[7].d[0]!=c.r[17].d[0]) return 0;
    const auto opacity=ld8(0xc265dc);
    if(!opacity) {c.pc=caller;return 2;}
    const auto x=std::int64_t(c.r[6].w[0])+(selection.x-coords::gs_origin_x)*16;
    const auto y=std::int64_t(c.r[7].w[0])-coords::gs_origin_y*16;
    if(x<0 || x>=coords::width*16 || y<0 || y>=coords::height*16 || opacity>128) return 0;
    if(ld32(ctx+48)) return resumed ? 0 : 1;
    const auto index=unsigned(row-state.rows.data());
    std::uint32_t rgb=0;
    for(unsigned ch=0;ch<3;++ch) rgb|=std::min(255u,(unsigned(tint(index,ch))*255+64)/128)<<(8*ch);
    ui::Canvas scratch;
    const auto *canvas=at1_ui_text::prepare_speaker_name(row->id,row->text,int(x),int(y),rgb,opacity,scratch);
    if(!canvas) return 0;
    const auto density=canvas->raster_scale;
    const auto ink_x=canvas->x,ink_y=canvas->y;
    if(!submit(*canvas)) return 0;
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

bool observe(Cpu &c,std::uint32_t pc) {
    if(!state.configured || pc!=0x116588 || c.r[5].w[0]!=record)return false;
    const auto [selected,s,x]=select(c);
    if(!selected) {++stats.refusals;return false;}
    const auto &row=*selected;
    const auto sp=c.r[29].w[0];
    ++stats.matched;if(state.mode!=at1_text::Mode::present)return false;
    const auto pointer=at1_text::external_text_address(state.pool_offset,state.descriptor.size());
    if(!pointer || !equal(pointer,state.descriptor) || sp<2224 ||
       state.draws.size()>=16 || std::any_of(state.draws.begin(),state.draws.end(),
           [=](const auto &d){return d.entry_sp==sp;})) {++stats.refusals;return false;}
    const auto x16=c.r[6].w[0]+std::uint32_t(x*16+row.center_offset16);
    state.draws.push_back({sp,s,pointer+row.blob_offset,c.r[4].w[0],
        x16,c.r[7].w[0]+6*16,unsigned(selected-state.rows.data()),0,ld8(0xc265dc)});
    c.r[5].sd[0]=pointer+row.blob_offset;
    // Keep the header and its left/right slot; center only this record's ink.
    c.r[6].sd[0]=static_cast<std::int32_t>(x16);
    ++stats.redirected;return false;
}
bool next_pass(Cpu &c) {
    // This is NOT a generic glyph/renderer hook. Only the authenticated native
    // 116588 frame admitted above can own this edge after a completed 13233c.
    // All ordinary UI/body calls (even the same source string) are identity.
    const auto sp=c.r[29].w[0];
    auto it=std::find_if(state.draws.begin(),state.draws.end(),
        [=](const auto &d){return std::uint64_t(sp)+2224==d.entry_sp;});
    if(it==state.draws.end())return false;
    const auto &d=*it;const auto &row=state.rows[d.row];const auto o=sp+464;
    // Mid-scope corruption cannot safely be 'recovered' by drawing more layers.
    // Like UI's scoped-buffer guard it is fatal BEFORE further guest writes.
    require(state.mode==at1_text::Mode::present && span(sp,2224+64) && resident() &&
        c.r[31].w[0]==0x117640 && ld32(sp+2216)==0x1163f4 &&
        ld32(d.entry_sp+32)==0x11907c && ld32(d.entry_sp+48)==0x1401ec &&
        ld32(d.entry_sp+8)==d.slot+16 && c.r[21].w[0]==d.shadow &&
        c.r[23].w[0]==d.context && ld16(d.slot)!=0xffff &&
        ld8(d.slot+18)==0 && ld16(d.slot+28)==100 && ld16(d.slot+42)==row.id &&
        ld32(record+8)==row.id-1 && equal(row.source,row.original) &&
        equal(sprite+(row.id-1)*20,row.image) &&
        at1_text::external_text_address(state.pool_offset,state.descriptor.size())==d.shadow-row.blob_offset &&
        equal(d.shadow-row.blob_offset,state.descriptor) &&
        ld32(o)==row.source && ld16(o+22)==384 && ld16(o+24)==384 &&
        ld16(o+174)==100 && ld16(o+176)==100 && ld8(o+30)==255 && ld8(o+19)==d.alpha &&
        ld32(o+8)==d.x+std::uint32_t(offsets[d.pass][0]*16) &&
        ld32(o+12)==d.y+std::uint32_t(offsets[d.pass][1]*16),
        "name outline owner/object/source drift; terminate session");
    for(unsigned channel=0;channel<3;++channel)
        require(ld8(o+16+channel)==(d.pass==8?tint(d.row,channel):128),
            "name outline local colour drift; terminate session");
    ++stats.layers;
    if(d.pass==8) {
        // Restore stack-local style; original native continuation/epilogue owns
        // destruction. No global colour/cache/palette or persistent guest state.
        for(unsigned channel=0;channel<3;++channel)st8(o+16+channel,128);
        state.draws.erase(it);++stats.outlined;return false;
    }
    ++it->pass;
    st32(o+8,d.x+std::uint32_t(offsets[d.pass][0]*16));
    st32(o+12,d.y+std::uint32_t(offsets[d.pass][1]*16));
    for(unsigned channel=0;channel<3;++channel)st8(o+16+channel,d.pass==8?tint(d.row,channel):128);
    // Re-enter the exact existing native jal and its UI substitution/metrics,
    // cache preload/upload, GS packet builder and budget accounting. All eight
    // complete white strings precede the complete coloured fill (no glyph halo
    // overwrites a previous glyph's fill). The instrumenter owns the local goto.
    c.r[4].d[0]=c.r[23].d[0];c.r[5].sd[0]=o;return true;
}
Counters counters(){return stats;}
void report(){std::fprintf(stderr,"[at1-name] matched=%llu redirected=%llu refused=%llu outlined=%llu layers=%llu native=%llu scope=name-ids-1-10,49-style-0\n",
    static_cast<unsigned long long>(stats.matched),static_cast<unsigned long long>(stats.redirected),static_cast<unsigned long long>(stats.refusals),
    static_cast<unsigned long long>(stats.outlined),static_cast<unsigned long long>(stats.layers),
    static_cast<unsigned long long>(stats.native_draws));}
}
