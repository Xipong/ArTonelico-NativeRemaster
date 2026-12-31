#include "internal.hpp"
#include "help_art.hpp"
#include "../../at1_retail_elf.hpp"
#include "../../at1_story_controls.hpp"
#include "../../at1_text_heap.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <stdexcept>

namespace ps2::at1_ui_text::detail {
bool skill_description_offset(unsigned offset,const db::SkillDescriptions &descriptions) {
    return std::ranges::binary_search(descriptions,address(offset,1));
}
static unsigned bind_recipe_format(Target &target,db::View database) {
    for(unsigned i=0;i<db::recipe_speakers.count;++i) {
        const auto speaker=db::recipe_speakers.find(database,i).value();
        const auto slots=target.source==speaker.missing()?1u:target.source==speaker.made()?2u:0u;
        if(!slots)continue;
        target.recipe_speaker=std::uint8_t(i);
        return slots;
    }
    return recipe_slots(target.source);
}
void index_original_font() {
    state.original_glyphs.reset();
    for(std::size_t i=0;i+1<state.font.size();i+=2) {
        const auto pair=std::uint16_t(state.font[i]*256+state.font[i+1]);
        require(!at1_text::translated_glyph_scalar(pair) && pair!=flow::ui_join_space,"UI owned/original glyph collision");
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
static void parse_impl(Target &t, bool translated, at1_text::ChoiceLiteral literal, bool elf_attested) {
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
            // Exact ELF bytes identify the source text; only the bytes of
            // the replacement must have drawable glyphs.
            const auto lead=b[i],trail=b[i+1];
            const bool opaque_source_pair=elf_attested &&
                ((lead>=0x81 && lead<=0x9f) || (lead>=0xe0 && lead<=0xfc)) &&
                ((trail>=0x40 && trail<=0x7e) || (trail>=0x80 && trail<=0xfc));
            require((translated && at1_text::translated_glyph_scalar(pair)) || original_pair(pair) ||
                    opaque_source_pair,"UI glyph absent from owned/original FontList");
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
            if(b[i]=='%' && (b[i+1]=='s' || (t.source==pickup_money && b[i+1]=='d')))n=2;
            require(n>0,"UI unknown native control/ASCII run");
            controls.emplace_back(reinterpret_cast<const char*>(b.data()+i),n);i+=n;
        }
    }
    if(translated) {
        require(controls==t.controls,"UI protected native controls/format tokens changed");
        require(std::count(controls.begin(),controls.end(),t.source==pickup_money?"%d":"%s")==int(t.format),"UI template flag drift");
        require(ordinary.size()<=255,"UI native glyph counter exceeds 255");t.ordinary=std::move(ordinary);
    } else t.controls=std::move(controls);
}
void parse(Target &t, bool translated, at1_text::ChoiceLiteral literal) {
    parse_impl(t,translated,literal,false);
}
void parse_authenticated_elf_source(Target &t, std::span<const std::uint8_t> source) {
    require(!t.external && std::ranges::equal(t.original,source),"UI actual ELF C-string drift");
    parse_impl(t,false,{},true);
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
    require(offset >= RetailElf::file_offset &&
            std::uint64_t(offset) + n <= RetailElf::file_offset + RetailElf::initialized_size,
            "UI file offset outside retail PT_LOAD");
    return RetailElf::guest_base + (offset - RetailElf::file_offset);
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

bool configure(const std::filesystem::path &package,const at1_text::ColdTextElf &source_elf,
               at1_text::Mode mode,const at1_text::NativeFontConfig &font,std::string &error) {
    const auto elf=source_elf.bytes();
    error.clear();if(state.attempted){error="UI configure is process-once/cold-boot";return false;}
    state.attempted=true;
    try {
        if(package.empty())return true;
        require(mode==at1_text::Mode::present || mode==at1_text::Mode::observe_only,"UI mode");
        require(source_elf.supported(),"actual UI ELF hash drift");
        const db::View database{elf,RetailElf::guest_base-RetailElf::file_offset};
        const auto descriptions=db::physical_descriptions(database);
        constexpr auto font_offset = RetailElf::file_offset + (0x644ef0 - RetailElf::guest_base);
        const auto font_list = elf.subspan(font_offset, 4558);
        state.font.assign(font_list.begin(), font_list.end());
        index_original_font();
        auto bytes=read(package,package_max_bytes);std::size_t pos=0;
        auto take=[&](std::size_t n) {require(pos<=bytes.size()&&n<=bytes.size()-pos,"truncated UI package");Bytes b(bytes.begin()+pos,bytes.begin()+pos+n);pos+=n;return b;};
        auto u32=[&]() {auto w=word(bytes,pos);pos+=4;return w;};
        auto magic=take(8);require(std::memcmp(magic.data(),"AT1UI01\0",8)==0,"UI package format");
        require(std::ranges::equal(take(32), RetailElf::digest),"UI package ELF binding");
        static_assert(sizeof(Target)+2*sizeof(IndexedRow)<=static_row_charge);
        constexpr auto min_row_bytes=4*sizeof(std::uint32_t)+2; // header and two NULs
        const auto rows=u32();
        require(rows>0 && rows<=package_max_rows && rows<=(bytes.size()-pos)/min_row_bytes,
                "UI target count");
        std::set<std::uint32_t> offsets;std::set<char32_t> glyphs;
        state.targets.reserve(rows);state.static_sources.reserve(rows);state.static_blob_offsets.reserve(rows);
        for(unsigned i=0;i<rows;++i) {
            auto off=u32(),ns=u32(),nt=u32(),flags=u32();
            require(offsets.insert(off).second && ns>0 && ns<=package_max_row_bytes && nt>0 && nt<=package_max_row_bytes,"UI row identity/bounds");
            Target t;t.source=address(off,ns);t.original=take(ns);t.target=take(nt);t.format=flags;
            t.skill_description=skill_description_offset(off,descriptions);
            const auto slots=t.source==pickup_plural || t.source==pickup_topic ||
                t.source==next_skill || t.source==learned_skills?2u:
                t.source==pickup_single || t.source==pickup_full || t.source==0xa2d0b0 ||
                t.source==pickup_delivery || t.source==pickup_money || t.source==first_skill ||
                std::ranges::find(procurement_formats,t.source)!=procurement_formats.end()?1u:bind_recipe_format(t,database);
            require(slots?flags==slots:flags<=1,"UI unbound printf template slots");
            parse_authenticated_elf_source(t,elf.subspan(off,ns));
            parse(t,true);
            remove_save_console_wordmark(t);
            for(auto at:t.ordinary)if(auto ch=at1_text::translated_glyph_scalar(std::uint16_t(t.target[at]*256+t.target[at+1])))glyphs.insert(ch);
            if(t.format)++stats.deferred_templates;
            else {
                const auto end=(state.blob.size()+t.target.size()+31)&~std::size_t(15);
                if(mode==at1_text::Mode::present)
                    require(end<=at1_text::guest_pool_bytes,"shared immutable text pool capacity exceeded");
                t.blob_offset=std::uint32_t(state.blob.size());
                state.blob.insert(state.blob.end(),t.target.begin(),t.target.end());
                state.blob.resize(end,0);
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
        state.package_digest=::at1::identity::sha256(bytes);
        state.admitted_package=package;
        state.admitted_font=font;
        if(mode==at1_text::Mode::present)help_art::bind_titles(elf);
        state.configured=true;return true;
    } catch(const std::exception &e) {
        error=e.what();state.configured=false;state.targets.clear();state.blob.clear();state.help_pages.clear();
        state.static_sources.clear();state.static_blob_offsets.clear();state.flow_offset=0;state.flow_cache.clear();state.skill_flow_profiles.clear();return false;
    }
}
std::span<const std::uint8_t> guest_blob() {return state.blob;}
std::span<const char32_t> required_glyphs() {return state.glyphs;}
bool cold_name_source(const std::filesystem::path &package, at1_text::Mode mode,
                      const at1_text::NativeFontConfig &font) {
    return state.configured && !state.base && state.mode==mode &&
        state.admitted_package==package && state.admitted_font==font;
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

} // namespace ps2::at1_ui_text
