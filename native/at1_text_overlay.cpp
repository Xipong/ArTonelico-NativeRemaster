#include "at1_retail_elf.hpp"
#include "at1_text_overlay.hpp"
#include "at1_text_source.hpp"
#include "at1_text_heap.hpp"
#include "at1_text_flow.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_dialogue_review.hpp"
#include "at1_dialogue_anchor_intent.hpp"
#include "at1_screen_source.hpp"
#include "at1_hud_source.hpp"
#include "at1_font_raster.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "at1_story_controls.hpp"
#include "ps2/utf8.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include "ps2/text_guest_heap.hpp"
#include <algorithm>
#include <bitset>
#include <charconv>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2::at1_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
using ::at1::identity::Hash;
using ::at1::identity::sha256;
constexpr char kRpk[] = "d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784";
constexpr char kIndex[] = "d48a70e04ab8020748684f547d0bfe8f1b8307d4f6c4ca9690221479e41a353c";
constexpr std::uint32_t kCache = 0xc2ee20, kDirty = 0xa76fb2;
// Generated from Python strict CP932, roundtripped by the compiler and native test.
constexpr std::uint16_t kRussian[] = {0x8440, 0x8441, 0x8442, 0x8443, 0x8444, 0x8445, 0x8447, 0x8448, 0x8449, 0x844a, 0x844b, 0x844c, 0x844d, 0x844e, 0x844f, 0x8450, 0x8451, 0x8452, 0x8453, 0x8454, 0x8455, 0x8456, 0x8457, 0x8458, 0x8459, 0x845a, 0x845b, 0x845c, 0x845d, 0x845e, 0x845f, 0x8460, 0x8470, 0x8471, 0x8472, 0x8473, 0x8474, 0x8475, 0x8477, 0x8478, 0x8479, 0x847a, 0x847b, 0x847c, 0x847d, 0x847e, 0x8480, 0x8481, 0x8482, 0x8483, 0x8484, 0x8485, 0x8486, 0x8487, 0x8488, 0x8489, 0x848a, 0x848b, 0x848c, 0x848d, 0x848e, 0x848f, 0x8490, 0x8491, 0x8446, 0x8476};
int russian_index(char32_t c) {
    if (c >= 0x410 && c <= 0x44f) return int(c - 0x410);
    if (c == 0x401) return 64;
    if (c == 0x451) return 65;
    return -1;
}
char32_t scalar(int i) { return i < 64 ? char32_t(0x410 + i) : (i == 64 ? U'Ё' : U'ё'); }
constexpr int kRussianCount=66,kAsciiCount=95,kEllipsisIndex=kRussianCount+kAsciiCount,kNumeroIndex=kEllipsisIndex+1,
              kOpenQuoteIndex=kNumeroIndex+1,kCloseQuoteIndex=kOpenQuoteIndex+1,kGlyphCount=kCloseQuoteIndex+1;
constexpr int kInnerOpenIndex=kGlyphCount,kInnerCloseIndex=kGlyphCount+1,kStoryGlyphCount=kGlyphCount+2;
constexpr std::uint16_t kEllipsisPair=0xf0a0; // private U+E05F wire code, never authored PUA
constexpr std::uint16_t kNumeroPair=0xf0a1; // private U+E060 wire code, not retail CP932's №
// Derived quotes or explicitly typed Russian dialogue. F0A2 is the UI join hint; F0A3
// stays unassigned. Never take ownership of the retail 8167/8168 cache keys.
constexpr std::uint16_t kOpenQuotePair=0xf0a4,kCloseQuotePair=0xf0a5;
// U+E000..E05E strict CP932 F040..F09F, skipping the invalid trail 7F.
constexpr std::uint16_t ascii_pair(unsigned i){return std::uint16_t(0xf040+i+(i>=63));}
int ascii_index(std::uint16_t pair){return pair>=0xf040&&pair<=0xf09f&&pair!=0xf07f?int(pair-0xf040-(pair>0xf07f)):-1;}
bool virtual_pair(std::uint16_t pair){return ascii_index(pair)>=0||pair==kEllipsisPair||pair==kNumeroPair||(pair>=kOpenQuotePair&&pair<=inner_close_pair);}
// Both the layout and the journal resolve these codes for every glyph.
// Build the inverse from the same CP932 table, including the two Yo slots.
constexpr auto russian_by_pair=[] {
    std::array<std::int8_t,0x8491-0x8440+1> index{};
    index.fill(-1);
    for(int i=0;i<kRussianCount;++i)index[kRussian[i]-0x8440]=std::int8_t(i);
    return index;
}();
int glyph_index(std::uint16_t pair){
    if(pair==kEllipsisPair)return kEllipsisIndex;
    if(pair==kNumeroPair)return kNumeroIndex;
    if(pair==kOpenQuotePair)return kOpenQuoteIndex;
    if(pair==kCloseQuotePair)return kCloseQuoteIndex;
    if(pair==inner_open_pair)return kInnerOpenIndex;
    if(pair==inner_close_pair)return kInnerCloseIndex;
    if(pair>=0x8440 && pair<=0x8491)return russian_by_pair[pair-0x8440];
    auto i=ascii_index(pair);return i<0?-1:kRussianCount+i;
}
char32_t glyph_scalar(int i){
    if(i==kOpenQuoteIndex)return U'«';
    if(i==kCloseQuoteIndex)return U'»';
    if(i==kInnerOpenIndex)return U'„';
    if(i==kInnerCloseIndex)return U'“';
    return i==kNumeroIndex?U'№':i==kEllipsisIndex?U'…':i<kRussianCount?scalar(i):char32_t(0x20+i-kRussianCount);
}
Hash hash(const std::uint8_t *p,std::size_t n){return sha256({p,n});}
Hash unhex(const char *s) {
    Hash h{};for(int i=0;i<32;++i){auto v=[](char c){return c<='9'?c-'0':c-'a'+10;};h[i]=std::uint8_t(v(s[2*i])*16+v(s[2*i+1]));}return h;
}
void require(bool yes,const char *s){if(!yes)throw std::runtime_error(s);}
Bytes read_file(const std::filesystem::path &p,std::size_t bound) {
    std::ifstream f;
#ifdef _WIN32
    // Large sequential package reads should not refill 4 KiB at a time on UNC.
    f.rdbuf()->pubsetbuf(nullptr, 256 * 1024);
#endif
    f.open(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open package/ELF");auto n=f.tellg();
    require(n>=0 && std::uint64_t(n)<=bound,"package/ELF size bound");Bytes b{ };b.resize(std::size_t(n));f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()),n);require(bool(f),"truncated package/ELF");return b;
}
std::uint32_t word(std::span<const std::uint8_t> b,std::size_t p) {
    require(p<=b.size() && b.size()-p>=4,"truncated source word");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
struct Reader {
    const Bytes &b;std::size_t p{};
    std::span<const std::uint8_t> view(std::size_t n){require(p<=b.size() && n<=b.size()-p,"truncated package");auto v=std::span(b).subspan(p,n);p+=n;return v;}
    Bytes take(std::size_t n){auto v=view(n);return Bytes(v.begin(),v.end());}
    std::uint32_t u32(){auto v=word(b,p);p+=4;return v;}
    Hash sha(){auto v=view(32);Hash h;std::copy(v.begin(),v.end(),h.begin());return h;}
};
constexpr unsigned kMaxTargets=1u<<15,kMaxEvents=2805;
constexpr std::uint16_t kNoTarget=std::numeric_limits<std::uint16_t>::max();
// These are host indices in EventSource, never guest descriptor fields.
static_assert(kMaxTargets<=kNoTarget);
struct Record {std::uint32_t offset,length;std::array<std::uint32_t,5> h;std::uint16_t target=kNoTarget;};
struct Choice {std::uint32_t group,option,offset,length;std::uint16_t target=kNoTarget;};
struct EventSource {
    Bytes evd;
    std::vector<Record> records;
    std::array<std::uint32_t,2> vm{};
    std::vector<Choice> choices;
    std::vector<std::uint32_t> choice_counts;
    std::vector<std::uint16_t> choice_targets; // translated labels in package publication order
};
using at1_story_controls::Grammar;
struct Target {
    std::uint32_t event{},ordinal{},offset{},source_length{},blob_offset{};
    Grammar grammar = Grammar::dialogue;
    std::span<const std::uint8_t> original; // checked slice of the owning event (caller-owned during synchronous V4 layout)
    Bytes replacement;
    ChoiceLiteral literal;
    bool virtual_ascii{}; // text contains glyphs from the translation atlas
    bool copied_prose{}; // authenticated popup, still using the interface control grammar
    bool typed_quotes{}; // set by explicit inner wire codes, never by CP932 punctuation
    bool is_choice() const {return (ordinal&0x80000000u)!=0;}
    bool is_prose() const {return !is_choice() && (grammar==Grammar::dialogue || copied_prose);}
    unsigned group() const {return (ordinal>>16)&0x7fffu;}
    unsigned option() const {return ordinal&0xffffu;}
    std::string id() const { return "Event/"+std::to_string(event)+".evd:"+(is_choice()?"choice/"+std::to_string(group())+"/"+std::to_string(option()):"dialogue/"+std::to_string(ordinal)); }
};
struct Config {
    Hash profile{};
    Mode mode{}; Bytes font,blob; std::map<std::uint32_t,EventSource> events; std::vector<Target> targets;
    std::array<Tile,kStoryGlyphCount> tiles{}; std::array<NativeGlyphMetrics,kStoryGlyphCount> metrics{}; NativeGlyphMetrics blank{};
    int glyph_count=kGlyphCount; // preserve the original tile/metric profile for ordinary packages
    std::uint32_t guest_blob{}; bool heap_declined{},proportional{},virtual_ascii{};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> external_ranges;
    ram_revision::Proof font_proof{},blob_proof{};
};
Config config; Counters stats; bool attempted{}, cold_only{};
struct Pending {bool used{};std::uint32_t event{},desc{},raw{},sp{};std::uint64_t generation{};};
struct Active {bool used{};std::uint32_t event{},desc{},raw{},records{};std::uint64_t generation{};bool translated_choices{}; mutable ram_revision::Proof raw_proof{},desc_proof{},records_proof{}; mutable bool checked_choices{}; mutable std::uint32_t checked_actor_forms{};};
void retire(Active &value){if(value.used)at1_ui_text::unbind_external(value.generation);value={};}
std::array<Pending,16> pending{}; std::array<Active,16> active{}; std::uint64_t generation{};
struct Selection {bool used{};std::size_t target{};Active source{};std::uint32_t sp{};};
Selection selected;
constexpr std::uint32_t kLayoutStride=4112;
struct Slot {
    std::uint64_t generation{};std::uint32_t pointer{};bool metric{};
    std::uint16_t d{},h{},v{};Bytes layout;
    std::vector<std::uint32_t> offsets,advances;
    // Run starts keyed by ordinary-operation index (stable through CR insertion).
    std::vector<std::pair<std::size_t,std::uint16_t>> local_scales;
    mutable ram_revision::Proof layout_proof{};
    // Only populated for authored campaign plans during a review.
    std::uint32_t review_target=kNoTarget;
    std::uint64_t review_instance{};
    unsigned review_rows{};
    std::uint16_t adaptive_width_extra{};
};
std::array<Slot,5> slots{};
namespace review=::at1::dialogue_review;
std::uint64_t review_instance{};
bool span(std::uint32_t a,std::size_t n){return a>=0x100000 && a<kRamSize && n<=kRamSize-a;}
bool overlap(std::uint32_t a,std::size_t n,std::uint32_t b,std::size_t m){return std::uint64_t(a)<std::uint64_t(b)+m && std::uint64_t(b)<std::uint64_t(a)+n;}
bool equal_guest(std::uint32_t p,std::span<const std::uint8_t> b){
    return span(p,b.size()) && std::equal(b.begin(),b.end(),ram_access_range(p,b.size()));
}
bool equal_owned(ram_revision::Proof &proof,std::uint32_t p,std::span<const std::uint8_t> b) {
    return span(p,b.size()) && proof.check(p,b.size(),[&]{return equal_guest(p,b);});
}
constexpr auto &kKinsoku=::at1::text_flow::stock_closing_pairs;
auto story_alternate(std::span<const std::uint8_t> b,std::size_t p,Grammar grammar) {
    using at1_story_controls::AlternateFontToken;
    if(b[p]!='#' || grammar==Grammar::interface_text)return AlternateFontToken{};
    auto token=at1_story_controls::parse_alternate_font(b,p);
    if(!token)return AlternateFontToken{};
    const std::string_view raw(reinterpret_cast<const char*>(token.raw.data()),token.raw.size());
    // Authenticated card labels contain a numeric suffix or a model name.
    // The full ordered token sequence must also match the source copy.
    if(grammar==Grammar::field_pickup) {
        if(raw=="##" || raw=="#1ELMA-I" || raw=="#1ELMA-II" || raw=="#1A.B.R." ||
           raw=="#1A" || raw=="#1B" ||
           (raw.starts_with("#1") && raw.size()<=4 && raw.find_first_not_of("0123456789",2)==raw.npos))
            return token;
        return AlternateFontToken{};
    }
    return raw=="#1MULE_TEIWAZ_ARTONELICO"||raw=="#1MISYA_FEHU_EOLIA_ARTONELICO"?token:AlternateFontToken{};
}
std::size_t control(std::span<const std::uint8_t> b,std::size_t p,Grammar grammar=Grammar::dialogue) {
    if(auto token=story_alternate(b,p,grammar))return token.raw.size();
    auto token=at1_story_controls::parse(b,p,grammar);
    require(bool(token),"unsupported geometry/control before measurement");return token.consumed;
}
constexpr std::uint32_t scaled_fixed(std::uint32_t units, unsigned scale) {
    return std::uint32_t(std::uint64_t(units)*scale/100);
}
bool ordinary_pair(std::uint8_t lead,std::uint8_t trail) {
    return ((lead>=0x81&&lead<=0x9f)||(lead>=0xe0&&lead<=0xfc))&&trail>=0x40&&trail<=0xfc&&trail!=0x7f;
}
bool ordinary_run(std::span<const std::uint8_t> bytes) {
    if(bytes.empty() || bytes.size()%2)return false;
    for(std::size_t i=0;i<bytes.size();i+=2)if(!ordinary_pair(bytes[i],bytes[i+1]))return false;
    return true;
}
unsigned preflight(const Bytes &b,unsigned columns,Grammar grammar=Grammar::dialogue,unsigned d=352) {
    require(columns>0&&columns<=255,"native columns bound");
    require(!b.empty()&&b.back()==0&&std::find(b.begin(),b.end()-1,0)==b.end()-1,"target NUL contract");
    unsigned glyphs=0,line=0,col=0,scale=100;
    auto ordinary=[&](std::size_t next){
        ++glyphs;++col;auto pair=next+1<b.size()?unsigned(b[next])*256+b[next+1]:0;
        if(col>=columns&&pair!=0x4352&&std::find(std::begin(kKinsoku),std::end(kKinsoku),pair)==std::end(kKinsoku)){++line;col=0;}
        require(glyphs<=255,"native uint8 glyph capacity 255 exceeded");
        require(line<20,"native line capacity 20 exceeded (index 20)");
    };
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){
            require(i+2<b.size()&&ordinary_pair(b[i],b[i+1]),"ordinary native pair");
            i+=2;ordinary(i);
        }else if(auto alternate=story_alternate(b,i,grammar)){
            const auto metrics=at1_story_controls::measure_alternate_font(alternate,100,d);
            require(metrics.has_value(),"inline Hymmnos preflight geometry");
            col+=metrics->columns;i+=alternate.raw.size();
        }else{
            auto token=at1_story_controls::parse(b,i,grammar);require(bool(token),"unsupported geometry/control before measurement");
            using Kind=at1_story_controls::Kind;
            if(token.kind==Kind::newline){++line;col=0;}
            else if(token.kind==Kind::image){require(d>0,"native image D bound");col+=scaled_fixed(token.width_fixed,scale)/d;} // no immediate wrap
            else if(token.kind==Kind::legacy_ascii)for(unsigned n=0;n<token.ordinary_pairs;++n)ordinary(i+(n+1)*2);
            else if(token.kind==Kind::scale)scale=token.parameter;
            i+=token.consumed;
        }
        require(line<20,"native line capacity 20 exceeded (index 20)");
    }
    return line;
}
std::vector<Bytes> tokens(std::span<const std::uint8_t> b,bool target,Grammar grammar=Grammar::dialogue) {
    std::vector<Bytes> out;
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){require(i+2<b.size(),"source pair bound");i+=2;continue;}
        if(!target && b[i]!='#'){auto at=i;while(i+1<b.size()&&b[i]<128&&b[i]!='#')++i;
            Bytes run(b.begin()+at,b.begin()+i);
            for(std::size_t j=0;j<run.size();){auto n=control(run,j,grammar);out.emplace_back(run.begin()+j,run.begin()+j+n);j+=n;}
        }else{auto n=control(b,i,grammar);out.emplace_back(b.begin()+i,b.begin()+i+n);i+=n;}
    }
    return out;
}
void validate_controls(const std::vector<Bytes> &src,const std::vector<Bytes> &dst) {
    std::size_t j=0;
    for(auto &v:dst){if(j<src.size() && v==src[j])++j;else require(v==Bytes{'C','R'},"protected source controls changed");}
    require(j==src.size(),"protected source controls missing");
}
void validate_event_file(std::uint32_t event, const EventSource &source, const EventFileReader &read_event) {
    const auto bytes = read_event("Event/" + std::to_string(event) + ".evd", 1u << 20);
    require(bool(bytes), "installed event file missing");
    require(bytes->size() == source.evd.size(), "RPK event size drift");
    require(*bytes == source.evd, "actual RPK EVD source drift");
}
// One exact membership table for the authenticated FontList. A campaign can
// contain tens of thousands of targets; rescanning all 2279 original pairs for
// every translated glyph made cold admission proportional to their product.
struct FontIndex {
    std::bitset<65536> pairs;
    explicit FontIndex(const Bytes &font) {
        for(std::size_t k=0;k+1<font.size();k+=2) {
            const auto pair=std::uint16_t(font[k]*256+font[k+1]);
            require(!virtual_pair(pair),"virtual ASCII collision with bound main FontList (including punctuation)");
            pairs.set(pair);
        }
    }
};
void validate_nested_prose(const Target &target) {
    require(!target.is_choice() && target.grammar==Grammar::dialogue,"nested quotes require dialogue");
    const auto &b=target.replacement;
    bool cyrillic=false;
    unsigned depth=0;
    for(std::size_t i=0;i+1<b.size();) {
        if(b[i]<128) {
            const auto token=at1_story_controls::parse(b,i,target.grammar);
            using Kind=at1_story_controls::Kind;
            require(token && (token.kind==Kind::newline || token.kind==Kind::color),"control in typed quotation");
            i+=token.consumed;
            continue;
        }
        const auto pair=std::uint16_t(b[i]*256u+b[i+1]);
        const auto glyph=glyph_index(pair);
        require(glyph>=0,"mixed stock glyph in typed quotation");
        cyrillic|=glyph<kRussianCount;
        if(pair==kOpenQuotePair){require(depth==0,"unexpected outer opener");depth=1;}
        if(pair==inner_open_pair){require(depth==1,"unexpected inner opener");depth=2;}
        if(pair==inner_close_pair){require(depth==2,"unexpected inner closer");depth=1;}
        if(pair==kCloseQuotePair){require(depth==1,"unexpected outer closer");depth=0;}
        i+=2;
    }
    require(cyrillic && !depth,"expected balanced Russian dialogue quotes");
}
void validate_target(Target &c,const FontIndex &font,bool allow_nested=false) {
    c.virtual_ascii=false;
    preflight(c.replacement,13,c.grammar);
    c.literal=c.is_choice()?choice_literal(c.original):ChoiceLiteral{};
    if(c.literal) {
        require(c.literal.matches(c.replacement),"protected choice literal edge/body changed");
    } else {
        validate_controls(tokens(c.original,false,c.grammar),tokens(c.replacement,true,c.grammar));
    }
    for(std::size_t i=0;i+1<c.replacement.size();){
        if(c.replacement[i]<128){i+=control(c.replacement,i,c.grammar);continue;}
        std::uint16_t pair=std::uint16_t(c.replacement[i]*256+c.replacement[i+1]);
        const auto owned=glyph_index(pair);
        c.typed_quotes|=owned>=kInnerOpenIndex;
        c.virtual_ascii=c.virtual_ascii||owned>=kRussianCount;
        require(owned>=0||font.pairs.test(pair),"unsupported target glyph");i+=2;
    }
    if(c.typed_quotes) {
        require(allow_nested,"typed nested quotes require proportional story text");
        validate_nested_prose(c);
    }
}
void validate_target(Target &c,const Bytes &font) { validate_target(c,FontIndex(font)); }

// A loose UTF-8 file may replace text runs in the authenticated binary
// package. Commands and any glyphs outside the editing alphabet are anchors.
struct EditPunctuation { char32_t scalar; std::uint16_t pair; };
constexpr EditPunctuation edit_punctuation[] = {
    {U'　',0x8140}, {U'‘',0x8165}, {U'’',0x8166}, {U'“',0x8167}, {U'”',0x8168},
    {U'―',0x815c}, {U'×',0x817e}, {U'○',0x819b},
    {U'«',0x8167}, {U'»',0x8168}, {U'„',0x8167}, {U'–',0x815c}, {U'—',0x815c},
};
bool editable_pair(std::uint16_t pair) {
    return dialogue_glyph_scalar(pair) ||
           std::any_of(std::begin(edit_punctuation), std::end(edit_punctuation),
                       [pair](const auto &entry) { return entry.pair == pair; });
}
Bytes encode_edit(std::string_view text,bool typed=false) {
    require(!text.empty() && text.size() <= 4096,"translation must contain 1 to 4096 UTF-8 bytes");
    Bytes result;
    for (std::size_t offset=0;offset<text.size();) {
        const auto decoded=::ps2::utf8::next(text,offset);
        require(decoded.valid,"invalid UTF-8 translation");
        offset+=decoded.bytes;
        auto scalar=decoded.value;
        if(scalar==U'\\') {
            require(offset<text.size() && (text[offset]=='\\' || text[offset]=='n'),
                    "expected \\n or \\\\ escape");
            scalar=text[offset++]=='n'?U'\u2028':U'\\';
        }
        if(scalar==U'\u2028') {
            result.insert(result.end(),{'C','R'});
            continue;
        }
        auto pair=translated_glyph_cp932(scalar);
        if(typed && scalar==U'„')pair=inner_open_pair;
        else if(typed && scalar==U'“')pair=inner_close_pair;
        else if(!typed || !pair)
            for(const auto &entry:edit_punctuation)if(entry.scalar==scalar)pair=entry.pair;
        if(!pair)throw std::runtime_error("unsupported translation character (Unicode decimal "+std::to_string(scalar)+")");
        result.push_back(std::uint8_t(pair>>8));
        result.push_back(std::uint8_t(pair));
    }
    return result;
}
struct TextEdit { std::size_t line; std::string text; };
using RecordEdits = std::map<unsigned,TextEdit>;
using StoryEdits = std::map<std::string,RecordEdits>;
std::runtime_error edit_error(std::size_t line,const std::string &what) {
    return std::runtime_error("dialogue edits line "+std::to_string(line)+": "+what);
}
StoryEdits read_edits(const std::filesystem::path &path,const Hash &package_hash) {
    StoryEdits result;
    const auto file=read_file(path,4u<<20);
    require(!file.empty(),"dialogue edits file is empty");
    std::string_view text(reinterpret_cast<const char*>(file.data()),file.size());
    if(text.starts_with("\xef\xbb\xbf"))text.remove_prefix(3);
    require(!text.empty() && text.find('\0')==std::string_view::npos && ::ps2::utf8::valid(text),
            "dialogue edits file must be UTF-8 text");
    constexpr std::string_view magic="AT1TEXT1\t";
    for(std::size_t line=1;!text.empty();++line) {
        const auto end=text.find('\n');
        auto row=text.substr(0,end);
        text=end==std::string_view::npos?std::string_view{}:text.substr(end+1);
        if(row.ends_with('\r'))row.remove_suffix(1);
        try {
            if(line==1) {
                require(row.starts_with(magic) && row.size()==magic.size()+64,"invalid AT1TEXT1 header");
                const auto digest=row.substr(magic.size());
                require(digest.find_first_not_of("0123456789abcdef")==std::string_view::npos &&
                        unhex(digest.data())==package_hash,"dialogue edits do not match this .at1ru package");
                continue;
            }
            if(row.empty() || row.starts_with('#'))continue;
            const auto tab=row.find('\t');
            require(tab>0 && tab<=64,"expected event identity followed by a tab");
            const auto id=row.substr(0,tab);
            row.remove_prefix(tab+1);
            const auto second=row.find('\t');
            require(second>0 && second<=4,"expected part number followed by a tab");
            unsigned part{};
            const auto field=row.substr(0,second);
            const auto parsed=std::from_chars(field.data(),field.data()+field.size(),part);
            require(parsed.ec==std::errc{} && parsed.ptr==field.data()+field.size() &&
                    (field.size()==1 || field.front()!='0'),"invalid part number");
            // Only the authenticated package row determines the meaning of U+201C.
            const auto body=row.substr(second+1);
            require(!body.empty() && body.size()<=4096,"translation must contain 1 to 4096 UTF-8 bytes");
            require(result[std::string(id)].emplace(part,TextEdit{line,std::string(body)}).second,"duplicate dialogue part");
        } catch(const std::exception &e) { throw edit_error(line,e.what()); }
    }
    return result;
}
unsigned apply_edits(Target &target,const RecordEdits &edits,const FontIndex &font) {
    const auto &original=target.replacement;
    const auto begin=target.literal.wire_prefix(),end=original.size()-1-target.literal.wire_suffix();
    Bytes edited(original.begin(),original.begin()+begin);
    auto pair_at=[&](std::size_t at) { return std::uint16_t(original[at]*256+original[at+1]); };
    auto mutable_at=[&](std::size_t at) {
        return at<end && original[at]>=0x80 && editable_pair(pair_at(at));
    };
    unsigned part=0, changed=0;
    std::size_t first_changed_line=0;
    auto edit=edits.begin();
    for(std::size_t at=begin;at<end;) {
        const auto start=at;
        if(mutable_at(at)) {
            do { at+=2; } while(mutable_at(at));
            if(edit!=edits.end() && edit->first==part) {
                Bytes bytes;
                try { bytes=encode_edit(edit->second.text,target.typed_quotes); }
                catch(const std::exception &e) { throw edit_error(edit->second.line,e.what()); }
                constexpr std::array<std::uint8_t,2> newline{'C','R'};
                if(target.is_choice() && std::search(bytes.begin(),bytes.end(),newline.begin(),newline.end())!=bytes.end())
                    throw edit_error(edit->second.line,"choice text cannot add line breaks");
                if(!std::equal(bytes.begin(),bytes.end(),original.begin()+start,original.begin()+at)) {
                    if(!changed)first_changed_line=edit->second.line;
                    ++changed;
                }
                edited.insert(edited.end(),bytes.begin(),bytes.end());
                ++edit;
            } else edited.insert(edited.end(),original.begin()+start,original.begin()+at);
            ++part;
        } else {
            at+=original[at]>=0x80?2:control(original,at,target.grammar);
            edited.insert(edited.end(),original.begin()+start,original.begin()+at);
        }
    }
    if(edit!=edits.end())throw edit_error(edit->second.line,"part number is absent in this package record");
    if(changed) {
        try {
            edited.insert(edited.end(),original.begin()+end,original.end()-1);
            require(edited.size()<4096,"edited text exceeds native target size");
            edited.push_back(0);
            target.replacement=std::move(edited);
            validate_target(target,font,target.typed_quotes);
        } catch(const std::exception &e) { throw edit_error(first_changed_line,e.what()); }
    }
    return changed;
}
bool guest_binding(const Cpu &c) {
    if(c.r[28].w[0]!=0xa7ea70 || ld32(0x195d74)!=0x27bdfed0 || ld32(0x196014)!=0x24020001 || ld32(0x13f444)!=0x27bdffe0 || ld32(0x13f2e8)!=0xae300040 || ld32(0x131440)!=0x27bdffe0 || ld32(0x58de80)!=0x644ef0 || ld32(0x58dea8)!=0x6460c0)return false;
    // Native 130adc uses this live table: don't assume an ELF snapshot if RAM drifted.
    for(unsigned i=0;i<15;++i){auto p=ld32(0x58ddb0+4*i);if(!span(p,2)||ld8(p)!=(kKinsoku[i]>>8)||ld8(p+1)!=(kKinsoku[i]&255))return false;}
    return ld32(0x58ddb0+60)==0;
}
enum class DescriptorPhase { parsed, live };
bool descriptor(const Active &p,const EventSource &c,DescriptorPhase phase=DescriptorPhase::live) {
    if(!span(p.desc,0x332)||!equal_owned(p.raw_proof,p.raw,c.evd)||!span(p.records,c.records.size()*24)||ld32(p.desc)!=c.records.size()||ld32(p.desc+4)!=p.records)return false;
    if(overlap(p.raw,c.evd.size(),p.desc,0x332)||overlap(p.raw,c.evd.size(),p.records,c.records.size()*24)||overlap(p.desc,0x332,p.records,c.records.size()*24))return false;
    const auto forms_base=ld16(0x5745da),forms_alternate=ld16(0x5745de);
    const auto forms=std::uint32_t(forms_base)|(std::uint32_t(forms_alternate)<<16);
    if(p.checked_actor_forms!=forms){p.records_proof={};p.checked_actor_forms=forms;}
    const auto delta=std::uint32_t(int(std::int16_t(forms_alternate))-int(std::int16_t(forms_base)));
    const auto records_match=[&]{
        for(std::size_t i=0;i<c.records.size();++i){
            const auto &r=c.records[i];const auto a=p.records+std::uint32_t(i)*24;
            const auto kind=std::uint16_t(r.h[0]);
            // The paired retail EVD-context passes at 195738/195864 can
            // rebind the actor at +8 (19581c/195948) and portrait at +12
            // (1957b8/1958e4) after parser completion. Those live operands
            // are consumed by the game, not used to select translated text.
            const auto actor=ld32(a+8),portrait=ld32(a+12);
            const bool live=phase==DescriptorPhase::live;
            bool actor_matches=actor==r.h[2];
            if(!actor_matches && live && kind>=1 && kind<=3 && r.h[2]>=150 && r.h[2]<164) {
                // Both native passes use the signed difference of these live
                // actor-table members (s16 at table +2/+6).
                actor_matches=actor==r.h[2]+delta || actor==r.h[2]-delta;
            }
            const bool portrait_matches=portrait==r.h[3] ||
                (live && r.h[1]==3 && (portrait==r.h[3]+1u || portrait==r.h[3]-1u));
            if(ld16(a)!=kind||ld32(a+4)!=r.h[1]||!actor_matches||!portrait_matches||ld16(a+16)!=std::uint16_t(r.h[4])||
               ld8(a+18)!=std::uint8_t(r.h[4]>>16)||ld32(a+20)!=p.raw+r.offset)return false;
        }
        return true;
    };
    if(phase==DescriptorPhase::parsed ? !records_match() :
       !p.records_proof.check(p.records,c.records.size()*24,records_match))return false;
    if(p.checked_choices!=p.translated_choices)p.desc_proof={};
    const bool valid=p.desc_proof.check(p.desc,0x332,[&]{
    for(int i=0;i<2;++i)if(ld32(p.desc+8+i*4)!=p.raw+c.vm[i])return false;
    if(ld16(p.desc+0x330)!=c.choice_counts.size())return false;
    for(auto &v:c.choices){
        auto expected=p.raw+v.offset;
        if(p.translated_choices&&config.guest_blob&&v.target!=kNoTarget)
            expected=config.guest_blob+config.targets[v.target].blob_offset;
        if(ld32(p.desc+16+v.group*40+v.option*4)!=expected)return false;
    }
    for(std::size_t g=0;g<c.choice_counts.size();++g)if(ld32(p.desc+16+std::uint32_t(g)*40+c.choice_counts[g]*4)!=0)return false;
    return true;});
    if(valid)p.checked_choices=p.translated_choices;
    return valid;
}
// The Japanese horizontal bar is also used intentionally in Russian authored
// text. Keep its source-native cell without classifying the whole reply as
// foreign prose. An ideograph or kana is never admitted by this exception.
char32_t borrowed_prose_punctuation(std::uint16_t pair) {
    switch(pair) {
    case 0x815c: return U'―';
    default: return 0;
    }
}

// By default the story and UI compilers and loose editor encode «» as CP932 8167/8168.
// That pair normally selects full-width retail tiles, forcing *all* glyphs
// in the translated balloon down the stock path. Give paired quotes their
// own proportional cache keys only in otherwise owned Russian prose. Leave
// source bytes, control offsets and the number of reveal operations intact.
void prepare_prose_quotes(Target &target) {
    auto &b=target.replacement;
    if(target.typed_quotes || !target.is_prose() ||
       std::find(b.begin(),b.end(),0x81)==b.end())return;
    std::vector<std::size_t> offsets;
    bool cyrillic=false,open=false;
    for(std::size_t i=0;i+1<b.size();) {
        if(b[i]<128) {
            const std::string_view tail(reinterpret_cast<const char*>(b.data()+i),b.size()-i);
            const auto token=at1_story_controls::ink_control(tail,target.grammar);
            if(token) {
                if(token.kind==at1_story_controls::Kind::spacing)return;
                i+=token.consumed;
                continue;
            }
            // Source authentication already validated the control stream.
            // A button sprite owns no font slot and stays on its original
            // renderer; it does not make the surrounding prose foreign ink.
            const auto image=at1_story_controls::parse(b,i,target.grammar);
            if(image.kind!=at1_story_controls::Kind::image)return;
            i+=image.consumed;
            continue;
        }
        const auto pair=std::uint16_t(b[i]*256u+b[i+1]);
        if(pair==0x8167 || pair==0x8168) {
            if(pair!=(open ? 0x8168 : 0x8167))return;
            open=!open;
            offsets.push_back(i);
        } else {
            const auto index=glyph_index(pair);
            if(index<0 && !borrowed_prose_punctuation(pair))return;
            cyrillic|=index>=0 && index<kRussianCount;
        }
        i+=2;
    }
    if(!cyrillic || open || offsets.empty())return;
    target.virtual_ascii=true;
    for(auto at:offsets) {
        const auto pair=b[at+1]==0x67 ? kOpenQuotePair : kCloseQuotePair;
        b[at]=std::uint8_t(pair>>8);
        b[at+1]=std::uint8_t(pair);
    }
}

// TKTE consumes quote roles. Keep the actual pair for metrics, ink and
// editing; only explicit inner codes share the outer punctuation policy.
char32_t flow_scalar(std::uint16_t pair) {
    if(pair==inner_open_pair)return U'«';
    if(pair==inner_close_pair)return U'»';
    const auto owned=translated_glyph_scalar(pair);
    return owned ? owned : borrowed_prose_punctuation(pair);
}
Slot plan_layout(const Target &target,std::uint32_t text) {
    Slot s;s.metric=true;s.d=ld16(text+22);s.h=ld16(text+24);s.v=ld16(text+28);
    require(s.d&&s.h&&ld16(text+26)==0&&(ld32(text+4)&15)==0&&ld16(text+174)==100&&ld16(text+176)==100,"proportional requires positive D/H, left alignment, zero gap and 100% object scale");
    auto width=std::uint64_t(ld8(text+30))*s.d;
    require(width&&width<=65535,"proportional native width bound");
    // Source adaptation ends at measured tokens. Flow itself never reads RAM.
    std::vector<::at1::text_flow::Token> measured;unsigned max_height=s.h;
    std::size_t ordinary=0;
    std::uint16_t scale=100;
    auto cell_width=std::uint32_t(s.d);
    const auto &b=target.replacement;
    bool alternate_font=false;
    bool russian_prose=target.is_prose(), has_cyrillic=false;
    for(std::size_t i=0;i+1<b.size();){
        if(auto token=story_alternate(b,i,target.grammar)){
            const auto metric=at1_story_controls::measure_alternate_font(token,ld16(text+174),s.d);
            require(metric.has_value(),"inline Hymmnos layout geometry");
            const auto n=std::uint32_t(token.raw.size());
            // The two stock MISYA balloons already measure 318 px for the
            // final quoted code, despite the nominal 13x22 px wrap policy.
            // Keep that exact terminal code+quotes on its source line, not
            // an extra break or a different alternate font at a lower scale.
            const bool misya=(target.event==584&&target.ordinal==9)||(target.event==586&&target.ordinal==6);
            if(misya && scale==100 && s.d==352 && i>=4 && i+n+3==b.size() &&
               b[i-4]=='C' && b[i-3]=='R' && b[i-2]==0x81 && b[i-1]==0x67 &&
               b[i+n]==0x81 && b[i+n+1]==0x68 && metric->advance_fixed==4384)
                width=std::max(width,std::uint64_t(metric->advance_fixed)+2*s.d);
            // A break before the following CP932 pair would become ASCII
            // letters in this run, not a CR. Keep this boundary indivisible.
            measured.push_back({std::uint32_t(i),n,metric->advance_fixed,metric->advance_fixed,
                                metric->columns,0,false,false,false,false,false,b[i+n]>=128});
            alternate_font=true;russian_prose=false;i+=n;continue;
        }
        if(b[i]<128){
            auto token=at1_story_controls::parse(b,i,target.grammar);require(bool(token),"unsupported geometry/control before measurement");
            using Kind=at1_story_controls::Kind;
            russian_prose &= token.kind==Kind::newline || token.kind==Kind::color || token.kind==Kind::image;
            if(token.kind==Kind::newline){measured.push_back({std::uint32_t(i),token.consumed,0,0,0,0,false,false,true});}
            else if(token.kind==Kind::legacy_ascii){
                // CS30 is TWO original ordinary fallback positions. Keep the
                // four-byte source span in one word; neither position is owned.
                for(unsigned n=0;n<token.ordinary_pairs;++n)
                    measured.push_back({std::uint32_t(i+n*2),2,cell_width,cell_width,1,1,true,false,false,false,n!=0,n+1<token.ordinary_pairs});
                ordinary+=token.ordinary_pairs;
            }else if(token.kind==Kind::image){
                const auto descriptor=token.descriptor;
                require(ld32(0x58dfc8+token.parameter*4)==descriptor&&ld16(descriptor+10)*16u==token.width_fixed&&ld16(descriptor+12)*16u==token.height_fixed,"source-bound native image descriptor drift");
                const auto image_width=scaled_fixed(token.width_fixed,scale);
                max_height=std::max(max_height,scaled_fixed(token.height_fixed,scale));
                measured.push_back({std::uint32_t(i),token.consumed,image_width,image_width,image_width/s.d,0,false});
                measured.back().inline_object=true;
            }else if(token.kind==Kind::spacing){
                measured.push_back({std::uint32_t(i),token.consumed,token.parameter,0,0,0,false});
            }else{
                if(token.kind==Kind::scale && scale!=token.parameter){
                    scale=token.parameter;
                    s.local_scales.emplace_back(ordinary,scale);
                    // Match native measure/quad quantization first, then map
                    // the font's 24-texel advance and ink into that cell.
                    cell_width=scaled_fixed(s.d,scale);
                    // Empty native lines may also use the current/final scale.
                    max_height=std::max(max_height,scaled_fixed(s.h,scale));
                }
                measured.push_back({std::uint32_t(i),token.consumed,0,0,0,0,false});
            }
            i+=token.consumed;continue;
        }
        auto pair=unsigned(b[i])*256+b[i+1];NativeGlyphMetrics metric{24,24};
        auto owned=glyph_index(std::uint16_t(pair));
        if(owned>=0)metric=config.metrics[owned];
        else if(pair==0x8140&&!target.virtual_ascii)metric=config.blank;
        require(metric.advance>0&&metric.advance<=24&&metric.ink_right>=0&&metric.ink_right<=24,"proportional glyph metric bound");
        auto advance=std::uint32_t(std::uint64_t(metric.advance)*cell_width/24);
        auto ink=std::uint32_t((std::uint64_t(metric.ink_right)*cell_width+23)/24);
        require(advance>0,"proportional quantized advance is zero");
        const auto ch=flow_scalar(std::uint16_t(pair));
        russian_prose &= ch!=0;
        has_cyrillic |= (ch>=U'А' && ch<=U'я') || ch==U'Ё' || ch==U'ё';
        auto glyph=::at1::text_flow::glyph(std::uint32_t(i),std::uint16_t(pair),ch,advance,ink);
        // The virtual ASCII blank is part of the original story grammar.
        if(pair==ascii_pair(0))glyph.space=glyph.break_after=true;
        measured.push_back(glyph);++ordinary;i+=2;
    }
    namespace flow=::at1::text_flow;
    namespace view=::at1::ui_coordinates::source;
    constexpr int margin=::at1::dialogue_scene::edge_margin;
    constexpr unsigned first_text=0xc3fbd8,last_text=first_text+5*480;
    const auto slot=text-64;
    // The setup has already selected style, speaker and tail at 13F224.
    // 13FE24 adds the style-0 20px/16px padding on each side, 13FEC0
    // adds the 24px header, and 13F7BC picks one tail quad. Reserve space
    // for the original chrome before publishing a translated layout pointer.
    const bool common=text>=first_text && text<last_text && (text-first_text)%480==0 &&
        ld8(slot+18)==0;
    unsigned line_limit=20;
    auto width_limit=width;
    if(common) {
        const auto tail=ld8(slot+40);
        const int tail_width=tail==3 ? 17 : tail==4 ? 35 : tail==5 ? 67 : tail==6 ? 74 : 0;
        const int tail_height=tail==2 ? 35 : 0;
        const int name_height=ld16(slot+42) ? 24 : 0;
        width_limit=16u*(view::width-2*margin-40-tail_width);
        const unsigned height_limit=16u*(view::height-2*margin-32-name_height-tail_height);
        line_limit=std::min(20u,height_limit/(max_height+s.v));
        require(line_limit,"translated dialogue row exceeds the common balloon safe area");
        width=std::min(width,width_limit);
    }
    const auto decode=[&](unsigned at){
        const auto pair=std::uint16_t(b[at]*256u+b[at+1]);
        return flow_scalar(pair);
    };
    flow::mark_russian_links(measured,decode);
    flow::Layout planned;
    std::uint32_t layout_width{};
    const auto fit=[&](std::uint32_t available,flow::Layout &result,unsigned rows) {
        const auto error=flow::plan(b,measured,available,result,flow::Wrap::dialogue,rows);
        // Keep full text at the same width when a phrase cannot fit or the
        // extra line would overflow the original balloon or its byte budget.
        if(error==flow::Error::width || error==flow::Error::lines || error==flow::Error::bytes)
            return flow::plan(b,measured,available,result,flow::Wrap::greedy,rows);
        return error;
    };
    const auto attempt=[&](std::uint32_t available) {
        layout_width=available;
        return fit(available,planned,line_limit);
    };
    const auto nominal_width=std::uint32_t(width);
    auto error=attempt(nominal_width);
    const auto needs_room=[&] {
        // A glued quote + letter can already exceed a very narrow frame
        // before the greedy planner reaches its vertical limit.
        return error==flow::Error::lines || (russian_prose && has_cyrillic && error==flow::Error::width);
    };
    if(common && needs_room() && width<width_limit) {
        // Authored CR tokens are never removed and native metrics don't shrink.
        for(auto candidate : {std::min(width*5/4,width_limit),std::min(width*3/2,width_limit),std::min(width*2,width_limit),width_limit}) {
            if(candidate<=width)continue;
            error=attempt(std::uint32_t(candidate));
            if(!needs_room())break;
            width=candidate;
        }
    }
    require(error!=flow::Error::lines || !common,"translated dialogue exceeds the common balloon safe area; split the reply or shorten its lines");
    require(error==flow::Error::none,flow::message(error));
    if(russian_prose && has_cyrillic && planned.lines>1) {
        flow::Layout candidate;
        const auto prose_cap=std::min(nominal_width+std::min(unsigned(s.d),nominal_width/10u),
                                      std::uint32_t(width_limit));
        // Keep the admitted row count; on an unsplittable phrase keep the
        // proven original plan unchanged.
        flow::mark_dialogue_prose(measured,decode);
        const auto reflow=[&](std::uint32_t available) {
            return flow::plan(b,measured,available,candidate,flow::Wrap::dialogue_prose,planned.lines)
                ==flow::Error::none;
        };
        // Long, authored paragraphs can turn into a stack of half-lines
        // when each row just misses its original width. Restore *all* of the
        // author's rows if they fit within a third more width. Never remove
        // a CR, widen a nonstandard frame, or move past the chrome allowance.
        const auto authored=1u+unsigned(std::count_if(measured.begin(),measured.end(),
            [](const auto &token){return token.newline;}));
        if(common && layout_width==nominal_width && authored>=2 && planned.lines>=4 && planned.lines>authored) {
            const auto cap=std::min(nominal_width+nominal_width/3u,std::uint32_t(width_limit));
            if(cap>nominal_width &&
               flow::plan(b,measured,cap,candidate,flow::Wrap::dialogue_prose,authored)==flow::Error::none &&
               candidate.bytes==b) {
                planned=std::move(candidate);
                s.adaptive_width_extra=std::uint16_t(cap-nominal_width);
            }
        }
        // A word just wider than the nominal box forces the emergency
        // splitter. The prose solver cannot accept that cut, so give the
        // whole word the same bounded room as an orphan before reflow.
        // As at nominal width, a short preposition may need to stay on
        // the previous row so the next word can fit intact.
        const bool fit_word=!s.adaptive_width_extra && common && layout_width==nominal_width &&
            planned.split_word && prose_cap>nominal_width &&
            fit(prose_cap,candidate,planned.lines)==flow::Error::none &&
            !candidate.split_word;
        if(fit_word) {
            planned=std::move(candidate);
            layout_width=prose_cap;
            s.adaptive_width_extra=std::uint16_t(prose_cap-nominal_width);
        }
        if((!s.adaptive_width_extra || fit_word) && reflow(layout_width)) {
            planned=std::move(candidate);
            // Give an awkward automatic cut or orphan line at most one extra
            // cell (and never >10%), not more rows or a different paragraph height.
            // Make this exception only for the
            // common frame we know how to keep, with its chrome, in view.
            // A plan already widened for vertical fit is left alone.
            if(common && layout_width==nominal_width && (planned.prose_weak_breaks || planned.prose_short_fragments)) {
                const auto step=std::max(1u,unsigned(s.d)/4u);
                for(auto available=nominal_width;available<prose_cap;) {
                    available=std::min(available+step,prose_cap);
                    if(!reflow(available) || candidate.prose_weak_breaks>planned.prose_weak_breaks ||
                       candidate.prose_short_fragments>planned.prose_short_fragments ||
                       (candidate.prose_weak_breaks==planned.prose_weak_breaks &&
                        candidate.prose_short_fragments==planned.prose_short_fragments) ||
                       candidate.prose_authored_rows!=planned.prose_authored_rows)continue;
                    planned=std::move(candidate);
                    s.adaptive_width_extra=std::uint16_t(available-nominal_width);
                    break;
                }
            }
        }
    }
    if(alternate_font)validate_controls(tokens(b,true,target.grammar),tokens(planned.bytes,true,target.grammar));
    require(std::uint64_t(planned.lines)*(max_height+s.v)<=65535,"native proportional halfword height overflow");
    if(review::range())s.review_rows=planned.lines;
    s.layout=std::move(planned.bytes);s.offsets=std::move(planned.offsets);s.advances=std::move(planned.advances);
    preflight(s.layout,255,target.grammar,s.d);return s;
}
// Decode only the plain proportional plan we can faithfully reconstruct.
// Character indices and pens belong to that plan, not to the typewriter.
void review_plan(std::uint64_t source,std::uint32_t slot,const Slot &plan,const Target &target) noexcept try {
    std::string scalars, pens;
    std::uint32_t pen=0;
    std::size_t op=0;
    bool plain=true, first=true;
    using Kind=at1_story_controls::Kind;
    const auto &bytes=plan.layout;
    for(std::size_t i=0;i+1<bytes.size();) {
        if(bytes[i]>=0x80) {
            if(i+2>=bytes.size() || op>=plan.offsets.size() || plan.offsets[op]!=i) {plain=false;break;}
            const auto code=dialogue_glyph_scalar(std::uint16_t(bytes[i]*256u+bytes[i+1]));
            if(!code) {plain=false;break;}
            if(!first)scalars+=',';
            scalars+=std::to_string(unsigned(code));first=false;
            pen+=plan.advances[op++];
            i+=2;
        } else {
            const auto token=at1_story_controls::parse(bytes,i,target.grammar);
            if(!token || (token.kind!=Kind::newline && token.kind!=Kind::color)) {plain=false;break;}
            if(token.kind==Kind::newline) {
                scalars+=';';first=true;
                pens+=std::to_string(pen)+',';pen=0;
            }
            i+=token.consumed;
        }
    }
    plain &= op==plan.advances.size();
    pens+=std::to_string(pen);
    std::fprintf(stderr,"[at1-dialogue-review] kind=plan source=%llu epoch=%llu slot=%u id=Event/%u.evd:dialogue/%u instance=%llu rows=%u scalars=%s pens16=%s adaptive_width_extra16=%u\n",
        static_cast<unsigned long long>(source),static_cast<unsigned long long>(scene_source::visual_epoch),
        slot,target.event,target.ordinal,static_cast<unsigned long long>(plan.review_instance),plan.review_rows,
        plain && !scalars.empty() ? scalars.c_str() : "-",plain ? pens.c_str() : "-",unsigned(plan.adaptive_width_extra));
} catch (const std::bad_alloc &) { /* A review cannot revoke an admitted layout. */ }

std::uint32_t publish_layout(std::uint32_t slot,Slot &&planned,std::uint64_t owner) {
    const auto index=(slot-0xc3fb98)/480;
    const auto pointer=config.guest_blob+std::uint32_t(config.blob.size())+index*kLayoutStride;
    const auto size=planned.layout.size();
    require(index<slots.size() && size<=kLayoutStride && span(pointer,kLayoutStride),"derived slot slice bound");
    copy_to_ram(pointer,planned.layout.data(),size);
    fill_ram(pointer+std::uint32_t(size),0,kLayoutStride-size);
    planned.generation=owner;
    planned.pointer=pointer;
    slots[index]=std::move(planned);
    st8(slot+0x5e,255); // The validated layout owns all line breaks.
    return pointer;
}
bool slot_metric_advance(Cpu &c,std::uint32_t pc) {
    auto text=pc==0x1321d4?c.r[17].w[0]:c.r[16].w[0];
    if(text<0xc3fbd8||text>=0xc40538||(text-0xc3fbd8)%480)return false;
    auto index=(text-0xc3fbd8)/480;if(index>=slots.size()||!slots[index].metric)return false;
    auto &s=slots[index];auto context=pc==0x1321d4?c.r[16].w[0]:c.r[29].w[0];
    require(span(context,64)&&ld32(text)==s.pointer&&ld16(text-64)!=0xffff&&ld16(text+22)==s.d&&ld16(text+24)==s.h&&ld16(text+28)==s.v&&
            !ld16(text+26)&&!(ld32(text+4)&15)&&ld8(text+30)==255&&ld16(text+174)==100&&ld16(text+176)==100,
            "published proportional slot geometry/consumer drift; terminate session");
    auto pointer=ld32(context+36);
    require(pointer>=s.pointer,"proportional current pointer underflow");auto offset=pointer-s.pointer;
    auto at=std::lower_bound(s.offsets.begin(),s.offsets.end(),offset);
    require(at!=s.offsets.end()&&*at==offset&&equal_owned(s.layout_proof,s.pointer,s.layout),"proportional slot generation/token/blob drift; terminate session");
    require(offset+1<s.layout.size() && ld8(pointer)==s.layout[offset] && ld8(pointer+1)==s.layout[offset+1],"published metric token changed");
    const auto ordinary=std::size_t(at-s.offsets.begin());
    auto run=std::upper_bound(s.local_scales.begin(),s.local_scales.end(),ordinary,
        [](std::size_t index,const auto &start){return index<start.first;});
    const auto scale=run==s.local_scales.begin()?100u:unsigned(std::prev(run)->second);
    require(ld16(context+60)==scale&&(s.local_scales.empty()||ld16(context+62)==scale)&&
            c.r[15].w[0]==scaled_fixed(s.d,scale),"published proportional local scale/consumer drift; terminate session");
    c.r[15].sd[0]=s.advances[ordinary];return false;
}
namespace anchor=::at1::dialogue_scene::actor_anchor;
namespace dialogue=::at1::dialogue_scene;
namespace hud=::at1::hud_source;
thread_local anchor::Invocation balloon_draw;
thread_local anchor::SourceInvocation actor_source;
thread_local std::uint64_t actor_serial{};

bool balloon_current() {
    if (!balloon_draw || balloon_draw.timeline!=hud::epoch.load(std::memory_order_acquire))return false;
    const auto source=dialogue::source_now.load(std::memory_order_acquire);
    const auto index=(balloon_draw.slot-0xc3fb98)/480;
    return source && source()==balloon_draw.source && slots[index].generation==balloon_draw.generation;
}
void anchor_actor(const Cpu &c,unsigned pc) {
    if (pc==0x13f9e4) {
        if(c.r[31].w[0]!=0x13e864)return;
        actor_source.revoke();balloon_draw={};
        const auto s=c.r[5].w[0],sp=c.r[29].w[0];
        if(config.mode!=Mode::present || !config.proportional || ::at1::camera::active_x_scale()>=1.f ||
            sp<128 || s<0xc3fba8 || s>=0xc40508 || (s-0xc3fba8)%480 ||
            !hud::enabled.load(std::memory_order_acquire) || actor_serial==UINT64_MAX ||
            (ld8(s)>1 && ld8(s)!=6 && ld8(s)!=7) || ld8(s+2)!=0)return;
        const auto source=dialogue::source_now.load(std::memory_order_acquire);
        const auto index=(s-0xc3fba8)/480;
        const auto &owned=slots[index];
        if(!source || !owned.metric || !owned.pointer || ld32(s+48)!=owned.pointer)return;
        balloon_draw={hud::epoch.load(std::memory_order_acquire),source(),owned.generation,++actor_serial,
                    s-16,sp-128,c.r[4].w[0]};
        if (ld8(s)>=6)actor_source.begin(balloon_draw);
        return;
    }
    if(!balloon_current())return;
    const auto sp=c.r[29].w[0];
    if(pc==0x13fcc0) {
        const auto s=c.r[17].w[0];
        if(sp==balloon_draw.draw_stack && span(sp,128) && ld32(sp+120)==0x13e864 && s==balloon_draw.slot+16) {
            actor_source.observe_stock(balloon_draw,{ld8(s),ld8(s+1),std::int32_t(ld32(s+4)),std::int32_t(ld32(sp+32)),
                c.r[2].sw[0],c.r[7].sw[0],c.r[6].sw[0]/2});
        }
        return;
    }
}

dialogue::PortraitLink linked_portrait(std::uint32_t state,const anchor::Invocation &owner) {
    const auto mode=ld8(state);
    if (mode>1 || ld8(state+24)!=mode+5 || ld32(0x124bdc)!=0x27bdffe0 ||
        ld32(0x12562c)!=0x2c8f01eb)return {};
    // 13FA60/88 call the stock portrait-coordinate owner for left/right.
    const auto author=mode ? 0x13fa88u : 0x13fa60u;
    if (ld32(author)!=0x27a40020 || ld32(author+12)!=0x0c0492f7 ||
        ld32(author+16)!=(0x24060001u+mode))return {};
    const auto &written=dialogue::producer::portraits[mode];
    const auto portrait=0x573ee0u+256u*(mode+1);
    const auto art=ld32(portrait);
    if (!written.link || written.link.source!=owner.source || written.link.epoch!=owner.timeline ||
        written.art!=art || art>=491 || !ld8(portrait+4) ||
        ld32(owner.slot+4)!=std::uint32_t(std::int16_t(ld16(0x5741f8u+2*art))))return {};
    return written.link;
}
// Final common-balloon presentation owner, AFTER native anchor/smoothing,
// name minimum-height and tail placement, BEFORE list draw/pointer capture.
// Move the complete native composition, never a text-only overlay or viewport.
bool fit_balloon(Cpu &c) {
    namespace source=::at1::ui_coordinates::source;
    if(config.mode!=Mode::present||!config.proportional)return false;
    const auto state=c.r[17].w[0],sp=c.r[29].w[0];
    if(state<0xc3fba8||state>=0xc40508||(state-0xc3fba8)%480)return false;
    const auto slot=state-16,index=(slot-0xc3fb98)/480,text=slot+64;
    const auto &owned=slots[index];
    if(!owned.metric||!owned.pointer||ld32(text)!=owned.pointer||ld16(slot)==0xffff)return false;
    const auto opacity=ld16(state+12);
    const auto phase=ld8(state+3);
    // The retail fade draws the frame and tail, then skips the text at
    // 13E864. The same portrait owns their placement during the fade.
    const bool chrome_only=opacity>=30 && opacity<100 && (phase==1 || phase==2);
    // Only the actual dialogue draw caller, not the other 13f9e4 UI callers.
    if(!span(sp,176)||ld32(sp+120)!=0x13e864||c.r[19].w[0]!=sp+160||
       ld8(state+2)!=0||(opacity!=100 && !chrome_only)||c.r[15].w[0]!=0x58efe0)return false;
    const auto context=c.r[22].w[0], caller=sp+128;
    const bool draw_scope=span(caller,80) && ld32(caller+64)==0x13e9c0 && !(context&15u) &&
        span(context,104) && std::int32_t(ld32(context+100))>=0;
    const bool author_current=draw_scope && balloon_current() && balloon_draw.slot==slot &&
        balloon_draw.draw_stack==sp && balloon_draw.context==context;
    auto portrait=author_current ? linked_portrait(state,balloon_draw) : dialogue::PortraitLink{};
    require(guest_binding(c)&&ld32(0x1401e0)==0x02c0202d&&ld32(0x58efe0)==0x4177b0&&
            equal_owned(owned.layout_proof,owned.pointer,owned.layout),"published dialogue safe-area binding drift; terminate session");
    constexpr unsigned frame=0x4177b0;
    const int w=int(ld32(sp+16)),h=int(ld32(sp+20));
    require(w>0&&w<=source::width&&h>0&&h<=source::height&&ld32(frame+16)==unsigned(w)&&ld32(frame+20)==unsigned(h)&&
            ld32(frame)==0x410dd0&&ld16(frame+12)==14&&ld32(frame+9*48)==0,
            "translated balloon cannot fit native safe area / common body drift");
    int left=0,top=0,right=w,bottom=h;
    auto include=[&](int x,int y,int width,int height){
        left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+width);bottom=std::max(bottom,y+height);
    };
    // Header frame and name ink are inside the unchanged original 116x24 name
    // region. Include that region even for short bodies; never guess from text.
    if(std::int16_t(ld16(frame+48+8))>=0){
        require(ld32(frame+48)==0x410d80&&ld16(frame+48+12)==25&&ld32(frame+64)<=source::width,"native name frame drift");
        include(std::int16_t(ld16(frame+52)),std::int16_t(ld16(frame+54)),int(ld32(frame+64)),27);
    }
    if(std::int16_t(ld16(frame+96+8))>=0){
        auto name=ld16(frame+104);
        require(ld32(frame+96)==0x40ff80&&ld16(frame+108)==0&&name<165&&
                ld16(0x40ff80+name*20+10)==116&&ld16(0x40ff80+name*20+12)==24,"native name image drift");
        include(std::int16_t(ld16(frame+100)),std::int16_t(ld16(frame+102)),116,24);
    }
    std::optional<dialogue::Rect> actor_tip;
    dialogue::Rect rigid;
    for(unsigned i=3;i<=7;++i){
        auto rec=frame+i*48;if(std::int16_t(ld16(rec+8))<0)continue;
        // Native kind3 (116710 -> 114788 -> 113e98) reverses U, not the
        // positive XY rectangle: root + signed child offset + sprite size.
        // Only its original horizontal flip, unit scales and zero rotation are
        // certified; other transforms keep the untouched native fallback.
        const bool mirrored=i==4||i==6;
        if(mirrored&&(ld32(rec+16)||ld32(0x56e288)!=0x3f800000||
                     ld32(0x56e28c)!=0x3f800000||(ld32(0xa7a78c)&0x7fffffff)))return false;
        auto resource=i<=4?0x410d40u:i<=6?0x410d2cu:0x410d54u;
        require(ld32(rec)==resource&&ld16(rec+12)==(mirrored?3:0)&&ld16(rec+8)==0&&
                !ld16(resource+16)&&!ld16(resource+18),"native tail sprite drift");
        const int x=std::int16_t(ld16(rec+4)),y=std::int16_t(ld16(rec+6));
        const int w=ld16(resource+10),h=ld16(resource+12);
        if (i==7) {actor_tip={{x,y,x+w,y+h}};rigid={left,top,right,bottom};}
        include(x,y,w,h);
    }
    // Record8 is an unrelated optional text label, not a portrait. The common
    // named body has no portrait record: authored splash/foreground stays put.
    if(std::int16_t(ld16(frame+8*48+8))>=0)return false;
    constexpr int margin=dialogue::edge_margin;
    require(right-left<=source::width-2*margin && bottom-top<=source::height-2*margin,
            "translated balloon decoration exceeds native safe area; pagination/layout required");
    const int x=std::int32_t(c.r[6].w[0]),y=std::int32_t(c.r[7].w[0]);
    const int bx=std::clamp(x,margin-left,source::width-margin-right);
    const int by=std::clamp(y,margin-top,source::height-margin-bottom);
    const auto at_root=[&](dialogue::Rect r) {
        return dialogue::Rect{r.left+bx,r.top+by,r.right+bx,r.bottom+by};
    };
    dialogue::Placement placement{at_root({left,top,right,bottom}),x,bx};
    const auto scale=::at1::camera::active_x_scale();
    const int portrait_dx=dialogue::portrait_offset(placement,scale,portrait);

    // Fades have no ink draw to move the chrome at scene submission.
    // Apply each delta once to the complete composition and its text pen.
    const int root_x=bx+(chrome_only ? portrait_dx : 0);
    const auto origin=c.r[19].w[0];
    c.r[6].sd[0]=root_x;
    c.r[7].sd[0]=by;
    if(root_x!=x)st32(origin,ld32(origin)+std::uint32_t(root_x)-std::uint32_t(x));
    if(by!=y)st32(origin+4,ld32(origin+4)+std::uint32_t(by)-std::uint32_t(y));
    if(!draw_scope || chrome_only)return false;

    if(const auto source_token=review::ee_source()) {
        // These are the authenticated native frame, name image and chrome
        // extents at the fallback root, before an optional renderer-wide move.
        const auto bounds=review::rectangle(placement.baseline);
        const auto body=review::rectangle(at_root({0,0,w,h}));
        const auto named=std::int16_t(ld16(frame+96+8))>=0;
        const auto has_bar=std::int16_t(ld16(frame+48+8))>=0;
        std::array<char,64> name{},bar{};
        if(named) {
            const int x=std::int16_t(ld16(frame+100)),y=std::int16_t(ld16(frame+102));
            name=review::rectangle(at_root({x,y,x+116,y+24}));
        }
        if(has_bar) {
            const int x=std::int16_t(ld16(frame+52)),y=std::int16_t(ld16(frame+54));
            bar=review::rectangle(at_root({x,y,x+int(ld32(frame+64)),y+27}));
        }
        std::array<char,72> id{};
        if(owned.review_target<config.targets.size()) {
            const auto &target=config.targets[owned.review_target];
            std::snprintf(id.data(),id.size(),"Event/%u.evd:dialogue/%u",target.event,target.ordinal);
        }
        std::fprintf(stderr,"[at1-dialogue-review] kind=box source=%llu epoch=%llu slot=%u id=%s instance=%llu body=%s outer=%s name=%s name_frame=%s safe=%d,%d,%d,%d\n",
            static_cast<unsigned long long>(source_token),static_cast<unsigned long long>(scene_source::visual_epoch),
            slot,id[0] ? id.data() : "-",static_cast<unsigned long long>(owned.review_instance),body.data(),bounds.data(),
            named ? name.data() : "-",has_bar ? bar.data() : "-",
            margin,margin,source::width-margin,source::height-margin);
    }

    std::optional<anchor::Plan> plan;
    if(author_current && actor_tip && !phase && !ld32(state+16)) {
        const auto descriptor_dx=std::int32_t(ld32(c.r[15].w[0]+12));
        const auto layout_x=std::int32_t(ld32(sp+32));
        if(std::int64_t(layout_x)+descriptor_dx==x)
            plan=actor_source.prepare(balloon_draw,{at_root(rigid),at_root(*actor_tip),x,bx,actor_tip->left,
                std::int32_t(ld32(state+32)),std::int32_t(ld32(state+40)),descriptor_dx},scale);
    }
    if(!plan && portrait_dx)placement.original_x=bx+portrait_dx;
    else portrait={};
    dialogue::begin(slot,caller,context,placement,bool(plan),plan ? plan->body_dx : 0,plan ? plan->tip_dx : 0,
        portrait);
    return false;
}
void parse_source(EventSource &c) {
    auto n=word(c.evd,0);require(n<=c.evd.size()/28,"dialogue count bound");std::size_t p=4;
    auto text=[&](std::size_t length_at,std::size_t at){auto len=word(c.evd,length_at);auto end=at+(std::uint64_t(len)/4+1)*4;
        require(len>0 && end<=c.evd.size(),"text span bound");
        require(c.evd[at+len-1]==0 && std::find(c.evd.begin()+at,c.evd.begin()+at+len-1,0)==c.evd.begin()+at+len-1,"text NUL contract");return std::pair{len,std::size_t(end)};};
    for(std::uint32_t i=0;i<n;++i){Record r{};for(int j=0;j<5;++j)r.h[j]=word(c.evd,p+j*4);
        auto [len,end]=text(p+20,p+24);r.offset=std::uint32_t(p+24);r.length=len;c.records.push_back(r);p=end;}
    for(int i=0;i<2;++i){auto words=word(c.evd,p);p+=4;c.vm[i]=std::uint32_t(p);require(words<=(c.evd.size()-p)/4,"VM span bound");p+=std::size_t(words)*4;}
    auto groups=word(c.evd,p);p+=4;require(groups<=20,"descriptor choice group bound");
    for(std::uint32_t g=0;g<groups;++g){auto count=word(c.evd,p);p+=4;require(count<10,"choice pointer/null capacity bound");c.choice_counts.push_back(count);
        for(std::uint32_t i=0;i<count;++i){auto [len,end]=text(p,p+4);c.choices.push_back({g,i,std::uint32_t(p+4),len});p=end;}}
    require(p==c.evd.size(),"EVD trailing bytes");
}
// Exact identity is a property of each wire row, not of the event as a whole.
std::uint16_t &bind_source_span(Target &t,EventSource &source) {
    auto bind=[&](auto &line,const char *error)->std::uint16_t& {
        require(line.offset==t.offset&&line.length==t.source_length,error);
        t.original=std::span(source.evd).subspan(line.offset,line.length);
        return line.target;
    };
    if(t.is_choice()) {
        const auto key=std::pair{t.group(),t.option()};
        auto it=std::lower_bound(source.choices.begin(),source.choices.end(),key,
            [](const Choice &v,auto k){return std::pair{v.group,v.option}<k;});
        require(it!=source.choices.end()&&it->group==key.first&&it->option==key.second,"choice target span identity drift");
        return bind(*it,"choice target span identity drift");
    }
    require(t.ordinal<source.records.size(),"target ordinal bound");
    return bind(source.records[t.ordinal],"target span identity drift");
}
} // namespace

std::uint16_t russian_cp932(char32_t c){int i=russian_index(c);return i<0?0:kRussian[i];}
std::uint16_t translated_ascii_cp932(char32_t c){return c>=0x20&&c<=0x7e?ascii_pair(unsigned(c-0x20)):0;}
std::uint16_t translated_glyph_cp932(char32_t c){
    if(c==U'«')return kOpenQuotePair;
    if(c==U'»')return kCloseQuotePair;
    return c==U'№'?kNumeroPair:c==U'…'?kEllipsisPair:c>=0x20&&c<=0x7e?translated_ascii_cp932(c):russian_cp932(c);
}
char32_t translated_glyph_scalar(std::uint16_t pair){auto i=glyph_index(pair);return i<0||i>=kGlyphCount?0:glyph_scalar(i);}

ChoiceLiteral choice_literal(std::span<const std::uint8_t> source) {
    // Work from the exact NUL-inclusive source span, not aligned EVD padding.
    if(source.size()<4 || source.back()!=0)return {};
    source=source.first(source.size()-1);
    if(source[0]=='D' && source[1]=='P' && ordinary_run(source.subspan(2)))return {2,0,0};
    const auto digit=source.back();
    if(digit>='1' && digit<='4' && ordinary_run(source.first(source.size()-1)))return {0,1,char(digit)};
    return {};
}
bool ChoiceLiteral::matches(std::span<const std::uint8_t> target) const {
    if(!*this)return true;
    const auto front=wire_prefix(),back=wire_suffix();
    if(target.size()<front+back+3 || target.back()!=0)return false;
    target=target.first(target.size()-1);
    auto pair_at=[&](std::size_t i){return std::uint16_t(target[i]*256+target[i+1]);};
    if(front && (pair_at(0)!=translated_ascii_cp932(U'D') || pair_at(2)!=translated_ascii_cp932(U'P')))return false;
    if(back && pair_at(target.size()-back)!=translated_ascii_cp932(digit))return false;
    return ordinary_run(target.subspan(front,target.size()-front-back));
}

bool rasterize_translated_glyph(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics){
    // One shared guard pixel for ALL owned glyphs in the virtual domain. Mplus
    // 'j' has bearing -1. Preserve its ink/advance without clipping or per-glyph
    // recentering: the complete translated run is uniformly inset by one texel.
    return font_backend::rasterize(c,font,out,error,metrics,1);
}
bool rasterize_russian(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics){
    if(russian_index(c)<0&&!(c==U' '&&metrics)){out.fill(0);error="not one of the 66 Russian letters";return false;}
    return font_backend::rasterize(c,font,out,error,metrics,0);
}
struct StoryCandidate {
    Config next;
    ::at1::identity::Sha256 profile;
};
void DiscardStory::operator()(StoryCandidate *story) const {delete story;}

PreparedStory prepare_story(const std::filesystem::path &package,const ColdTextElf &source_elf,
                            const EventFileReader &read_event,Mode mode,bool proportional,
                            std::string &error,const std::filesystem::path &edit_path) {
    const auto elf=source_elf.bytes();
    error.clear();
    try {
        require(mode==Mode::observe_only||mode==Mode::present,"unknown presentation mode");
        auto bytes=read_file(package,64u<<20);require(bytes.size()>=140,"package too short");
        require(hash(bytes.data(),bytes.size()-32)==[&]{Hash h;std::copy(bytes.end()-32,bytes.end(),h.begin());return h;}(),"package checksum drift");
        StoryEdits edits;
        if(!edit_path.empty()) {
            try { edits=read_edits(edit_path,hash(bytes.data(),bytes.size())); }
            catch(const std::exception &e) { throw std::runtime_error(std::string("editable translation: ")+e.what()); }
        }
        Reader r{bytes};auto magic=r.take(8);
        require(std::memcmp(magic.data(),"AT1RU04\0",8)==0,"package format");
        require(r.sha()==RetailElf::digest&&r.sha()==unhex(kRpk)&&r.sha()==unhex(kIndex),"package retail binding drift");
        require(!elf.empty() && elf.size()<=(16u<<20),"ELF size bound");
        require(source_elf.supported(),"actual ELF hash drift");
        // Full archive provenance is checked at import/offline. Startup only
        // needs the source EVDs this package will actually translate.
        PreparedStory story(new StoryCandidate);
        auto &next=story->next;
        next.mode=mode;next.proportional=proportional;auto count=r.u32();
        require(count<=kMaxTargets,"target count bound");
        next.targets.reserve(count);
        unsigned edited_parts=0,edited_records=0;
        constexpr std::size_t font_start = 0x545ef0, font_size = 4558;
        require(elf.size() >= font_start + font_size, "retail font source bound");
        next.font=Bytes(elf.begin()+font_start,elf.begin()+font_start+font_size);
        const FontIndex font_index(next.font);
        const auto event_count=r.u32();
        require(event_count<=kMaxEvents&&event_count<=count,"V4 event table count bound");
        for(unsigned i=0;i<event_count;++i){
            const auto event=r.u32(),evdlen=r.u32();const auto expected=r.sha();
            require(event<=0x7fffffff&&evdlen>=16&&evdlen<=(1u<<20),"V4 event table field bound");
            auto [entry,first]=next.events.try_emplace(event);
            require(first,"duplicate V4 event table identity");
            auto &source=entry->second;
            source.evd=r.take(evdlen);
            require(hash(source.evd.data(),source.evd.size())==expected,"V4 event table source hash drift");
            parse_source(source);
            validate_event_file(event,source,read_event);
        }
        for(unsigned ti=0;ti<count;++ti){
            Target t;t.event=r.u32();t.ordinal=r.u32();t.offset=r.u32();t.source_length=r.u32();const auto len=r.u32();
            const auto sourcehash=r.sha();
            try {
                require(t.event<=0x7fffffff&&len>0&&len<=4096,"package field bound");
                t.replacement=r.take(len);
                auto entry=next.events.find(t.event);
                require(entry!=next.events.end(),"V4 target event absent from table");
                auto &source=entry->second;
                auto &slot=bind_source_span(t,source);
                require(hash(t.original.data(),t.original.size())==sourcehash,"source identity hash drift");
                require(slot==kNoTarget,"duplicate target identity");
                slot=static_cast<std::uint16_t>(ti);
                if(t.is_choice())source.choice_targets.push_back(slot);
                validate_target(t,font_index,proportional);
                if(t.typed_quotes)next.glyph_count=kStoryGlyphCount;
                if(auto edit=edits.find(t.id());edit!=edits.end()) {
                    const auto changed=apply_edits(t,edit->second,font_index);
                    edited_parts+=changed;
                    edited_records+=changed!=0;
                    edits.erase(edit);
                }
                if(proportional)prepare_prose_quotes(t);
                // Proportional dialogue is published from the live slot's layout.
                // Only choices pass their original replacement bytes to the guest.
                if (!proportional || t.is_choice()) {
                    require(next.blob.size()+t.replacement.size()+32<=guest_pool_bytes,"session text blob bound");
                    t.blob_offset=std::uint32_t(next.blob.size());
                    next.blob.insert(next.blob.end(),t.replacement.begin(),t.replacement.end());
                    next.blob.resize((next.blob.size()+31)&~std::size_t(15),0);
                }
                next.targets.push_back(std::move(t));
            }catch(const std::exception &e){throw std::runtime_error(t.id()+": "+e.what());}
        }
        require(r.p+32==bytes.size(),"package EOF/trailing bytes");
        for(const auto &entry:next.events){
            const auto &source=entry.second;
            require(!source.choice_targets.empty()||std::any_of(source.records.begin(),source.records.end(),
                [](const auto &record){return record.target!=kNoTarget;}),"unreferenced V4 event table entry");
        }
        if(!edits.empty())throw edit_error(edits.begin()->second.begin()->second.line,
                                          "record absent from package: "+edits.begin()->first);
        next.virtual_ascii=std::any_of(next.targets.begin(),next.targets.end(),[](const auto &t){return t.virtual_ascii;});
        if(!edit_path.empty())std::fprintf(stderr,"[at1-text-edits] edited_parts=%u edited_records=%u\n",edited_parts,edited_records);
        // Bind the admitted story package, *effective* replacements (including
        // edited proportional dialogue not stored in the shared pool), and
        // actual rendered glyphs. Never reopen mutable files during F5/F8.
        auto &profile=story->profile;
        profile.update(std::span(bytes).last(32));
        for(const auto &t:next.targets)profile.update(t.replacement); // NUL terminated
        return story;
    }catch(const std::exception &e){error=e.what();return {};}
}

bool install_story(PreparedStory story,const NativeFontConfig &font,std::string &error) {
    if(attempted){error="configure is cold-boot/process-once; hot toggle refused";return false;}
    attempted=true;
    if(!story)return false;
    try {
        auto &next=story->next;
        const auto count=next.targets.size();
        const auto mode=next.mode;
        require(font.proportional==next.proportional,"story font layout mode changed during preparation");
        if(count&&mode==Mode::present){
            require(!font.file.empty(),"missing bundled font for translated text");
            const bool ascii=next.virtual_ascii;
            for(int i=0;i<(ascii?next.glyph_count:kRussianCount);++i){std::string why;
                if(!(ascii?rasterize_translated_glyph(glyph_scalar(i),font,next.tiles[i],why,&next.metrics[i]):
                            rasterize_russian(glyph_scalar(i),font,next.tiles[i],why,&next.metrics[i])))
                    throw std::runtime_error("glyph scalar "+std::to_string(unsigned(glyph_scalar(i)))+" (decimal): "+why);
                // Latin/Cyrillic lookalikes may be identical; Russian identity guard stays.
                if(i<kRussianCount)for(int j=0;j<i;++j)require(next.tiles[i]!=next.tiles[j],"duplicate Russian glyph tile refused");}
        }
        if(count&&mode==Mode::present&&font.proportional){Tile ignored;std::string why;
            require(rasterize_russian(U' ',font,ignored,why,&next.blank),why.c_str());
            require(next.blob.size()+5*kLayoutStride<=guest_pool_bytes,"canonical plus five derived buffers exceed heap blob bound");}
        auto &profile=story->profile;
        for(const auto &tile:std::span(next.tiles).first(next.glyph_count))profile.update(tile);
        state::Writer metrics;
        for(auto &metric:std::span(next.metrics).first(next.glyph_count))metrics.fields(metric.advance,metric.ink_right);
        metrics.fields(next.blank.advance,next.blank.ink_right);
        profile.update(metrics.out);
        next.profile=profile.finish();
        config=std::move(next);cold_only=count!=0;return true;
    }catch(const std::exception &e){error=e.what();return false;}
}
bool configure(const std::filesystem::path &package,const ColdTextElf &source_elf,const EventFileReader &read_event,Mode mode,
               const NativeFontConfig &font,std::string &error,const std::filesystem::path &edit_path) {
    auto story=attempted ? PreparedStory{} :
        prepare_story(package,source_elf,read_event,mode,font.proportional,error,edit_path);
    return install_story(std::move(story),font,error);
}
bool state_requires_cold_boot(){return cold_only||at1_ui_text::state_requires_cold_boot()||at1_name_text::state_requires_cold_boot();}
bool supports_elf(std::span<const std::uint8_t> elf) { return !RetailElf(elf).bytes().empty(); }
ColdTextElf::ColdTextElf(const RetailElf &source)
    : bytes_(source.bytes()), supported_(!bytes_.empty()) {}
// The draw adapter consumes the already-published original layout, not a
// second translation lookup. Slot reuse invalidates this proof before copy.
bool owns_dialogue_layout(std::uint32_t slot,std::uint32_t pointer) {
    if(slot<0xc3fb98 || (slot-0xc3fb98)%480) return false;
    const auto index=(slot-0xc3fb98)/480;
    if(index>=slots.size() || config.mode!=Mode::present || !pointer) return false;
    const auto &s=slots[index];
    return s.pointer==pointer && s.metric && equal_owned(s.layout_proof,pointer,s.layout);
}
bool reserve_external_text_blob(std::span<const std::uint8_t> bytes,std::uint32_t &offset,std::string &error){
    offset=0;error.clear();
    if(!attempted||config.mode!=Mode::present||config.targets.empty()||config.guest_blob||config.heap_declined||bytes.empty()||bytes.back()!=0){error="external text requires configured cold immutable presentation pool";return false;}
    auto start=config.blob.size();auto end=(start+bytes.size()+31)&~std::size_t(15);
    if(end+5*kLayoutStride>guest_pool_bytes){error="shared immutable text pool capacity exceeded";return false;}
    config.blob.insert(config.blob.end(),bytes.begin(),bytes.end());config.blob.resize(end,0);
    offset=std::uint32_t(start);config.external_ranges.emplace_back(offset,std::uint32_t(bytes.size()));return true;
}
bool ensure_external_text_blob(Cpu &c,std::uint32_t pc,std::string &error){
    error.clear();if(config.guest_blob)return true;
    if(config.mode!=Mode::present||config.targets.empty()||config.heap_declined){error="immutable text pool unavailable";return false;}
    std::vector<kernel::TextProtectedSpan> protected_spans;
    for(auto &v:active)if(v.used){const auto &bound=config.events.at(v.event);
        protected_spans.push_back({v.desc,0x332});protected_spans.push_back({v.raw,std::uint32_t(bound.evd.size())});protected_spans.push_back({v.records,std::uint32_t(bound.records.size()*24)});}
    std::uint32_t base=0;
    if(!kernel::allocate_text_blob(c,pc,std::uint32_t(config.blob.size()+(config.proportional?5*kLayoutStride:0)),protected_spans,base,error)){
        if(error.find("exhausted")!=std::string::npos||error.find("one attempt")!=std::string::npos)config.heap_declined=true;
        return false;
    }
    require(span(base,config.blob.size())&&(base&15)==0,"checked heap returned invalid blob");
    copy_to_ram(base,config.blob.data(),config.blob.size());
    config.guest_blob=base;config.blob_proof={};
    require(equal_owned(config.blob_proof,base,config.blob),"immutable text pool publication drift");return true;
}
std::uint32_t external_text_address(std::uint32_t offset,std::size_t bytes){
    if(!config.guest_blob||!bytes)return 0;
    for(const auto &[start,size]:config.external_ranges)if(offset>=start&&offset-start<=size&&bytes<=size-(offset-start)){
        const auto pointer=config.guest_blob+offset;
        if(!span(pointer,bytes))return 0;
        if(std::memcmp(ram_access_range(pointer,bytes),config.blob.data()+offset,bytes))return 0;
        return pointer;
    }
    return 0;
}
bool present_external_dialogue(Cpu &c,std::uint32_t source,std::span<const std::uint8_t> original,
    std::span<const std::uint8_t> replacement,std::uint32_t &published,std::string &error,CopyOrigin origin){
    published=0;error.clear();const auto slot=c.r[17].w[0];
    if(config.mode!=Mode::present||!config.proportional||!guest_binding(c)||ld32(0x13f2e8)!=0xae300040||
       slot<0xc3fb98||slot>=0xc404f8||(slot-0xc3fb98)%480||c.r[16].w[0]!=slot+244||
       c.r[30].w[0]!=source||!span(c.r[29].w[0],112)||original.empty()||original.size()>234||
       original.back()!=0||!span(source,original.size())||!std::equal(original.begin(),original.end(),ram_access_range(source,original.size()))||
       !std::equal(original.begin(),original.end(),ram_access_range(slot+244,original.size()))){
        error="UI dialogue copy/slot/source/geometry binding refused";return false;
    }
    Target target;target.grammar=origin==CopyOrigin::field_pickup?Grammar::field_pickup:Grammar::interface_text;
    target.original=original;
    target.source_length=std::uint32_t(original.size());target.replacement.assign(replacement.begin(),replacement.end());
    Bytes controls_source;
    Slot planned;
    try {
        if(origin==CopyOrigin::save_status) {
            require(save_console_wordmark_source(source),"UI save status source identity refused");
            // The complete retail string and its copied slot were verified
            // above. Omit only the console wordmark from the control comparison.
            const auto at=std::search(original.begin(),original.end(),
                save_console_wordmark.begin(),save_console_wordmark.end());
            require(at!=original.end(),"UI save status source wordmark drift");
            controls_source.reserve(original.size()-save_console_wordmark.size());
            controls_source.insert(controls_source.end(),original.begin(),at);
            controls_source.insert(controls_source.end(),at+save_console_wordmark.size(),original.end());
            target.original=controls_source;
        }
        validate_target(target,config.font);
        // A validated ELF message now belongs to a dialogue balloon. Apply
        // typography only to this private copy, after checking the original
        // UI controls. Receipts, pickups and save status keep their grammar.
        target.copied_prose=origin==CopyOrigin::elf_ui;
        if(config.virtual_ascii)prepare_prose_quotes(target);
        planned=plan_layout(target,slot+64);
    } catch(const std::exception &e){error=e.what();return false;}
    // From this point, never catch a fatal partial allocator execution.
    if(!ensure_external_text_blob(c,0x13f2e8,error))return false;
    require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable UI dialogue pool drift; cold process restart required");
    published=publish_layout(slot,std::move(planned),++generation);
    c.r[16].sd[0]=published;
    return true;
}
void report(){
    at1_ui_text::report();
    at1_name_text::report();
    std::fprintf(stderr,"[at1-text] parser_entries=%llu source_matches=%llu substitutions=%llu dialogues=%llu glyphs=%llu refusals=%llu heap=0x%08x proportional=%d\n",
        static_cast<unsigned long long>(stats.parser_entries),static_cast<unsigned long long>(stats.source_matches),
        static_cast<unsigned long long>(stats.substitutions),static_cast<unsigned long long>(stats.dialogues),
        static_cast<unsigned long long>(stats.glyphs),static_cast<unsigned long long>(stats.refusals),config.guest_blob,config.proportional);
    for(unsigned i=0;i<slots.size();++i){const auto &s=slots[i];if(!s.pointer)continue;const auto t=0xc3fb98+i*480+64;
        const bool current=ld32(t)==s.pointer;
        std::fprintf(stderr,"[at1-text] slot=%u generation=%llu T=0x%08x S=0x%08x current=%d metric=%d lines=%u width_fixed=%u height_fixed=%u layout_bytes=%zu\n",
            i,static_cast<unsigned long long>(s.generation),t,s.pointer,current,s.metric,
            current?ld16(t+48):0,current?ld16(t+170):0,current?ld16(t+172):0,s.layout.size());}
}

void observe_screen(const Cpu &c,screen_source::Draw &draw) {
    if(config.targets.empty() || !balloon_current() || c.r[17].w[0]!=anchor::actor_tip_resource)return;
    const auto &scope=dialogue::producer::open;
    if(!scope.ticket.actor_tip || scope.ticket.slot!=balloon_draw.slot || scope.ticket.source!=balloon_draw.source)return;
    const auto sp=c.r[29].w[0],list_stack=sp+2320u;
    if(sp>kRamSize-2384 || list_stack+64!=balloon_draw.draw_stack || c.r[16].w[0]!=balloon_draw.context ||
       ld64(sp+48)!=0x114a70 || ld64(sp+80)!=0x118b90 || ld64(sp+2312)!=0x1163f4 ||
       ld32(sp+2240)!=anchor::actor_tip_record || ld32(sp+40)!=anchor::actor_tip_record)return;
    if(draw.count!=2 || draw.topology!=scene_source::WorldTopology::rectangle ||
       !draw.textured || !draw.blend || !draw.fixed_uv || !draw.texture){actor_source.revoke();return;}
    const auto record=anchor::actor_tip_record;
    const anchor::RecordOwner owner{list_stack,c.r[16].w[0],record,ld32(record),
        ld32(list_stack+32),ld32(list_stack+48),ld16(record+8),ld16(record+10),ld16(record+12)};
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(!actor_source.complete(balloon_draw,owner,{a.x,a.y,b.x,b.y}))return;
    hud::Vertex first{};
    first.owner=balloon_draw.slot;first.family=hud::Family::dialogue_actor_tip;
    first.frame=balloon_draw.source;first.epoch=balloon_draw.timeline;first.scene_invocation=scope.ticket.serial;
    first.original=first.actual=std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);
    hud::Pair pair{first,first};
    pair.second.original=pair.second.actual=std::uint64_t(b.x)|(std::uint64_t(b.y)<<16)|(std::uint64_t(b.z)<<32);
    draw.hud=pair;
}
// Native plan callees (tools/native_plan.py TEXT_CALLEES), one per decoded
// retail instruction. Configured targets gate every source owner except the
// 13f2e8 slot retirement, which precedes the UI copy and the core publication.
bool retire_dialogue_slot(Cpu &c) {
    const auto slot=c.r[17].w[0];
    if(slot>=0xc3fb98&&slot<0xc404f8&&(slot-0xc3fb98)%480==0)slots[(slot-0xc3fb98)/480]={};
    return false;
}
bool fit_dialogue_balloon(Cpu &c){return !config.targets.empty()&&fit_balloon(c);}
void observe_actor_anchor(const Cpu &c,std::uint32_t pc){if(!config.targets.empty())anchor_actor(c,pc);}
bool metric_advance(Cpu &c,std::uint32_t pc){return !config.targets.empty()&&slot_metric_advance(c,pc);}
bool parser_entry(Cpu &c) {
    if(config.targets.empty())return false;
    ++stats.parser_entries;auto desc=c.r[5].w[0],raw=c.r[6].w[0];selected={};
    auto it=config.events.find(c.r[4].w[0]);
    // A parser entry is a new generation even if ALL bytes/addresses match.
    // Unknown resource size: conservatively expire all source associations
    // (published slot pointers remain owned/immutable). Known resources use
    // FULL spans, including cross-aliases; start-address equality is not enough.
    const bool unknown=it==config.events.end();
    const auto raw_size=unknown?std::size_t(0):it->second.evd.size();
    auto incoming=[&](std::uint32_t p,std::size_t n){return unknown||overlap(desc,0x332,p,n)||overlap(raw,raw_size,p,n);};
    for(auto &a:active)if(a.used){const auto &t=config.events.at(a.event);
        if(incoming(a.desc,0x332)||incoming(a.raw,t.evd.size())||incoming(a.records,t.records.size()*24))retire(a);}
    for(auto &p:pending)if(p.used){const auto &t=config.events.at(p.event);
        if(incoming(p.desc,0x332)||incoming(p.raw,t.evd.size()))p={};}
    if(unknown)return false;
    if(!guest_binding(c)||!span(desc,0x332)||!span(raw,it->second.evd.size())||c.r[29].w[0]<304){++stats.refusals;return false;}
    for(auto &p:pending)if(!p.used){p={true,it->first,desc,raw,c.r[29].w[0],++generation};return false;}
    ++stats.refusals;return false;
}
bool parser_complete(Cpu &c) {
    if(config.targets.empty())return false;
    for(auto &p:pending)if(p.used&&p.desc==c.r[18].w[0]&&p.raw==c.r[16].w[0]&&std::uint64_t(c.r[29].w[0])+304==p.sp){
        auto witness=p;p={};const auto &t=config.events.at(witness.event);
        Active a{true,witness.event,witness.desc,witness.raw,span(witness.desc,8)?ld32(witness.desc+4):0,witness.generation};
        for(auto &old:active)if(old.used){const auto &bound=config.events.at(old.event);
            if(overlap(a.records,t.records.size()*24,old.desc,0x332)||overlap(a.records,t.records.size()*24,old.raw,bound.evd.size())||overlap(a.records,t.records.size()*24,old.records,bound.records.size()*24))retire(old);}
        if(!guest_binding(c)||!equal_owned(config.font_proof,0x644ef0,config.font)||!descriptor(a,t,DescriptorPhase::parsed)){++stats.refusals;return false;}
        for(auto &v:active)if(!v.used){v=a;++stats.source_matches;return false;}
        ++stats.refusals;return false;
    }
    return false;
}
static void bind_choices(const Active &a,const EventSource &source) {
    if(!at1_ui_text::state_requires_cold_boot())return;
    std::string why;
    for(auto index:source.choice_targets){
        const auto &t=config.targets[index];
        if(!at1_ui_text::bind_external(a.generation,a.raw+t.offset,t.original,
                config.guest_blob+t.blob_offset,t.replacement,why)){
            // No descriptor pointers have been published yet. Do not retain
            // earlier rows if a later option fails admission.
            at1_ui_text::unbind_external(a.generation);
            throw std::runtime_error(why);
        }
    }
}

static bool idle_pool(std::uint32_t base) {
    // No dialogue can retain a derived layout or an in-progress selection.
    for(unsigned i=0;i<slots.size();++i)if(ld16(0xc3fb98+480*i)!=0xffff)return false;
    return !(base&15) && base>=RetailElf::guest_base+RetailElf::memory_size &&
        span(base,config.blob.size()+slots.size()*kLayoutStride) &&
        equal_guest(base,config.blob) && equal_guest(0x644ef0,config.font);
}
bool checkpoint_identity(Hash &digest) {
    Hash ui;
    if(!cold_only || config.mode!=Mode::present || !config.proportional ||
       selected.used || std::ranges::any_of(pending,&Pending::used) ||
       !idle_pool(config.guest_blob) || !at1_ui_text::checkpoint_identity(ui))return false;
    ::at1::identity::Sha256 profile;
    profile.update(config.profile);
    profile.update(ui);
    profile.update(config.blob);
    digest=profile.finish();
    return true;
}
void retire_replaced_heap() {
    config.guest_blob=0;
    config.heap_declined=false;
    config.font_proof=config.blob_proof={};
    pending={};active={};selected={};slots={};
    actor_source.revoke();balloon_draw={};
    at1_name_text::reset_timeline();
    at1_ui_text::retire_replaced_heap();
}

void checkpoint_state(state::Stream &s) {
    s.tag("ru-evd");
    auto base=config.guest_blob;
    s.pod(base);
    if(s.loading()){
        // The restored heap already contains the allocation. Re-adopt it
        // only after checking all immutable bytes and the five idle slots.
        require(idle_pool(base),"invalid restored text pool or active dialogue");
        config.guest_blob=base;
        config.font_proof=config.blob_proof={};
        pending={};active={};selected={};slots={};
        actor_source.revoke();balloon_draw={};
        at1_name_text::reset_timeline();
        at1_ui_text::restore_checkpoint();
    }
    // Serialize only checked guest coordinates, never host proof caches,
    // parser generations, pointers, layouts or translated source bytes.
    for(auto &slot:active){
        bool live=s.saving() && slot.used && descriptor(slot,config.events.at(slot.event));
        s.pod(live);
        if(!live)continue;
        s.fields(slot.event,slot.desc,slot.raw,slot.records,slot.translated_choices);
        if(s.loading()){
            const auto &source=config.events.at(slot.event);
            require(descriptor(slot,source),"restored EVD descriptor does not match the story package");
            slot.used=true;slot.generation=++generation;
            if(slot.translated_choices)bind_choices(slot,source);
        }
    }
}

bool translate_choices(Cpu &c) {
    if(config.targets.empty())return false;
    if(config.mode!=Mode::present)return false;
    const auto group=c.r[5].w[0];
    if(!guest_binding(c)||group>=20||ld32(0x18bdd0)!=0x27bdffb0)return false;
    for(auto &a:active)if(a.used&&a.desc==c.r[4].w[0]){
        const auto &source=config.events.at(a.event);
        if(group>=source.choice_counts.size())return false;
        if(!descriptor(a,source)){retire(a);++stats.refusals;return false;}
        if(a.translated_choices||!span(a.desc,1111)||ld8(a.desc+1110)!=0||source.choice_targets.empty())return false;
        std::string error;if(!ensure_external_text_blob(c,0x18bdd0,error)){++stats.refusals;return false;}
        require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable choice text blob drift; cold process restart required");
        bind_choices(a,source);
        for(auto index:source.choice_targets){const auto &t=config.targets[index];
            st32(a.desc+16+t.group()*40+t.option()*4,config.guest_blob+t.blob_offset);}
        a.translated_choices=true;stats.substitutions+=source.choice_targets.size();
        require(descriptor(a,source),"published source-bound choice pointer drift");
        return false;
    }
    return false;
}
bool select_dialogue(Cpu &c) {
    if(config.targets.empty())return false;
    selected={};
    const auto record=c.r[4].w[0];
    for(auto &a:active)if(a.used&&record>=a.records){
        const auto delta=record-a.records;
        const auto &source=config.events.at(a.event);
        if(delta%24||delta/24>=source.records.size())continue;
        const auto index=source.records[delta/24].target;
        if(index==kNoTarget)continue;
        if(guest_binding(c)&&descriptor(a,source)){selected={true,index,a,c.r[29].w[0]};++stats.dialogues;}
        else{retire(a);++stats.refusals;}return false;
    }
    return false;
}
bool publish_dialogue(Cpu &c) {
    if(config.targets.empty())return false;
    auto slot=c.r[17].w[0];
    auto selection=selected;selected={};if(!selection.used||config.mode!=Mode::present)return false;
    auto &t=config.targets[selection.target];
    auto live=std::find_if(active.begin(),active.end(),[&](auto &v){return v.used&&v.desc==selection.source.desc&&v.generation==selection.source.generation;});
    // 13f444 frame32 + setup frame112 (verified generated prologues).
    if(live==active.end()||!guest_binding(c)||!descriptor(*live,config.events.at(t.event))||c.r[30].w[0]!=selection.source.raw+t.offset||
       slot<0xc3fb98||slot>=0xc404f8||(slot-0xc3fb98)%480||c.r[16].w[0]!=slot+244||
       !span(c.r[29].w[0],112)||std::uint64_t(c.r[29].w[0])+144!=selection.sp||
       !equal_guest(slot+244,t.original)){++stats.refusals;return false;}
    Slot planned;
    try{if(config.proportional)planned=plan_layout(t,slot+64);else preflight(t.replacement,ld8(slot+0x5e),t.grammar,ld16(slot+86));}catch(const std::exception &e){++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),e.what());return false;}
    if(config.heap_declined)return false;
    if(!config.guest_blob){std::string error;if(!ensure_external_text_blob(c,0x13f2e8,error)){
        ++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),error.c_str());return false;}}
    require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable text blob drift; cold process restart required");
    auto index=(slot-0xc3fb98)/480;auto pointer=config.guest_blob+t.blob_offset;
    if(config.proportional) {
        if(review::range()) {
            planned.review_target=selection.target;
            planned.review_instance=++review_instance;
        }
        pointer=publish_layout(slot,std::move(planned),selection.source.generation);
        if(const auto source_token=review::ee_source())review_plan(source_token,slot,slots[index],t);
    } else {
        slots[index].generation=selection.source.generation;
        slots[index].pointer=pointer;
    }
    // Fixed mode changes only s0; proportional also publishes this T+30=255.
    // Native next instruction stores the owned pointer, then
    // the original measure/preload/typewriter/draw/count consume this pointer.
    c.r[16].sd[0]=pointer;++stats.substitutions;
    return false;
}
bool glyph_leaf(Cpu &c) {
    if(config.targets.empty()||config.mode!=Mode::present||!config.guest_blob)return false;
    if(!span(c.r[4].w[0],2)||c.r[6].w[0]!=0)return false;
    auto pair=std::uint16_t(ld8(c.r[4].w[0])*256+ld8(c.r[4].w[0]+1));
    auto owned=glyph_index(pair);if(owned<0||owned>=config.glyph_count||(owned>=kRussianCount&&!config.virtual_ascii))return false;
    auto slot=c.r[5].w[0],ra=c.r[31].w[0];
    if(slot>=210||!guest_binding(c)||!equal_owned(config.font_proof,0x644ef0,config.font)||ra!=0x1313c4){++stats.refusals;return false;}
    const auto &tile=config.tiles[owned];
    const auto dst=kCache+0x100+(slot/21)*24*256+(slot%21)*12;
    if(!span(dst,23*256+12)){++stats.refusals;return false;}
    for(unsigned y=0;y<24;++y)copy_to_ram(dst+y*256,tile.data()+y*12,12);
    st8(kDirty,1);++stats.glyphs;
    auto budget=std::int64_t(c.budget)-2601;c.budget=std::int32_t(std::max(budget,std::int64_t(std::numeric_limits<std::int32_t>::min())));
    c.pc=ra;if(c.budget<0&&preempt(c))c.pc=ra|kUnwind;return true;
}
Counters counters(){return stats;}
} // namespace ps2::at1_text
