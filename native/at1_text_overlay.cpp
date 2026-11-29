#include "at1_sha256.hpp"
#include "at1_text_overlay.hpp"
#include "at1_text_source.hpp"
#include "at1_text_heap.hpp"
#include "at1_text_flow.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_dialogue_anchor_intent.hpp"
#include "at1_hud_packets.hpp"
#include "at1_font_raster.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "at1_story_controls.hpp"
#include "at1_utf8.hpp"
#include "ps2/memory.hpp"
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
constexpr char kElf[] = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15";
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
constexpr int kRussianCount=66,kAsciiCount=95,kEllipsisIndex=kRussianCount+kAsciiCount,kNumeroIndex=kEllipsisIndex+1,kGlyphCount=kNumeroIndex+1;
constexpr std::uint16_t kEllipsisPair=0xf0a0; // private U+E05F wire code, never authored PUA
constexpr std::uint16_t kNumeroPair=0xf0a1; // private U+E060 wire code, not retail CP932's №
// U+E000..E05E strict CP932 F040..F09F, skipping the invalid trail 7F.
constexpr std::uint16_t ascii_pair(unsigned i){return std::uint16_t(0xf040+i+(i>=63));}
int ascii_index(std::uint16_t pair){return pair>=0xf040&&pair<=0xf09f&&pair!=0xf07f?int(pair-0xf040-(pair>0xf07f)):-1;}
bool virtual_pair(std::uint16_t pair){return ascii_index(pair)>=0||pair==kEllipsisPair||pair==kNumeroPair;}
int glyph_index(std::uint16_t pair){
    if(pair==kEllipsisPair)return kEllipsisIndex;
    if(pair==kNumeroPair)return kNumeroIndex;
    auto ru=std::find(std::begin(kRussian),std::end(kRussian),pair);
    if(ru!=std::end(kRussian))return int(ru-std::begin(kRussian));
    auto i=ascii_index(pair);return i<0?-1:kRussianCount+i;
}
char32_t glyph_scalar(int i){return i==kNumeroIndex?U'№':i==kEllipsisIndex?U'…':i<kRussianCount?scalar(i):char32_t(0x20+i-kRussianCount);}
Hash hash(const std::uint8_t *p,std::size_t n){return sha256({p,n});}
Hash unhex(const char *s) {
    Hash h{};for(int i=0;i<32;++i){auto v=[](char c){return c<='9'?c-'0':c-'a'+10;};h[i]=std::uint8_t(v(s[2*i])*16+v(s[2*i+1]));}return h;
}
void require(bool yes,const char *s){if(!yes)throw std::runtime_error(s);}
Bytes read_source(const SourceReader &source,std::uint64_t offset,std::size_t size) {
    require(source.read && offset<=source.size && size<=source.size-offset,"source slice bound");
    Bytes bytes(size);require(source.read(offset,bytes),"source input read failed");return bytes;
}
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
constexpr unsigned kLegacyTargets=4096,kMaxV4Targets=1u<<15,kMaxEvents=2805;
constexpr std::uint16_t kNoTarget=std::numeric_limits<std::uint16_t>::max();
// These are host indices in EventSource, never guest descriptor fields.
static_assert(kMaxV4Targets<=kNoTarget);
struct Record {std::uint32_t offset,length;std::array<std::uint32_t,5> h;std::uint16_t target=kNoTarget;};
struct Choice {std::uint32_t group,option,offset,length;std::uint16_t target=kNoTarget;};
struct EventSource {
    Bytes evd;
    Hash digest{};
    std::vector<Record> records;
    std::array<std::uint32_t,2> vm{};
    std::vector<Choice> choices;
    std::vector<std::uint32_t> choice_counts;
    std::vector<std::uint16_t> choice_targets; // translated labels in package publication order
};
struct Target {
    std::uint32_t event{},ordinal{},offset{},source_length{},blob_offset{};unsigned version=2;
    std::span<const std::uint8_t> original; // checked slice of the owning event (caller-owned during synchronous V4 layout)
    Bytes replacement;
    ChoiceLiteral literal;
    bool virtual_ascii{}; // additive V2 domain; no reinterpretation of original pairs
    bool is_choice() const {return (ordinal&0x80000000u)!=0;}
    unsigned group() const {return (ordinal>>16)&0x7fffu;}
    unsigned option() const {return ordinal&0xffffu;}
    std::string id() const { return "Event/"+std::to_string(event)+".evd:"+(is_choice()?"choice/"+std::to_string(group())+"/"+std::to_string(option()):"dialogue/"+std::to_string(ordinal)); }
};
struct Config {
    Mode mode{}; Bytes font,blob; std::map<std::uint32_t,EventSource> events; std::vector<Target> targets;
    std::array<Tile,kGlyphCount> tiles{}; std::array<NativeGlyphMetrics,kGlyphCount> metrics{}; NativeGlyphMetrics blank{};
    std::uint32_t guest_blob{}; bool heap_declined{},proportional{},virtual_ascii{};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> external_ranges;
    ram_revision::Proof font_proof{},blob_proof{};
};
Config config; Counters stats; bool attempted{}, cold_only{}, nemo_arrival_reported{};
struct Pending {bool used{};std::uint32_t event{},desc{},raw{},sp{};std::uint64_t generation{};};
struct Active {bool used{};std::uint32_t event{},desc{},raw{},records{};std::uint64_t generation{};bool translated_choices{}; mutable ram_revision::Proof raw_proof{},desc_proof{},records_proof{}; mutable bool checked_choices{};};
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
};
std::array<Slot,5> slots{};
bool span(std::uint32_t a,std::size_t n){return a>=0x100000 && a<kRamSize && n<=kRamSize-a;}
bool overlap(std::uint32_t a,std::size_t n,std::uint32_t b,std::size_t m){return std::uint64_t(a)<std::uint64_t(b)+m && std::uint64_t(b)<std::uint64_t(a)+n;}
bool equal_guest(std::uint32_t p,std::span<const std::uint8_t> b){
    return span(p,b.size()) && std::equal(b.begin(),b.end(),PS2_RAM+p);
}
bool equal_owned(ram_revision::Proof &proof,std::uint32_t p,std::span<const std::uint8_t> b) {
    return span(p,b.size()) && proof.check(p,b.size(),[&]{return equal_guest(p,b);});
}
constexpr auto &kKinsoku=::at1::text_flow::stock_closing_pairs;
auto story_alternate(std::span<const std::uint8_t> b,std::size_t p,unsigned version) {
    using at1_story_controls::AlternateFontToken;
    if(version!=3||b[p]!='#')return AlternateFontToken{};
    auto token=at1_story_controls::parse_alternate_font(b,p);
    if(!token)return AlternateFontToken{};
    const std::string_view raw(reinterpret_cast<const char*>(token.raw.data()),token.raw.size());
    return raw=="#1MULE_TEIWAZ_ARTONELICO"||raw=="#1MISYA_FEHU_EOLIA_ARTONELICO"?token:AlternateFontToken{};
}
std::size_t control(std::span<const std::uint8_t> b,std::size_t p,unsigned version=2) {
    if(auto token=story_alternate(b,p,version))return token.raw.size();
    auto token=at1_story_controls::parse(b,p,version);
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
unsigned preflight(const Bytes &b,unsigned columns,unsigned version=2,unsigned d=352) {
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
        }else if(auto alternate=story_alternate(b,i,version)){
            const auto metrics=at1_story_controls::measure_alternate_font(alternate,100,d);
            require(metrics.has_value(),"inline Hymmnos preflight geometry");
            col+=metrics->columns;i+=alternate.raw.size();
        }else{
            auto token=at1_story_controls::parse(b,i,version);require(bool(token),"unsupported geometry/control before measurement");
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
std::vector<Bytes> tokens(std::span<const std::uint8_t> b,bool target,unsigned version=2) {
    std::vector<Bytes> out;
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){require(i+2<b.size(),"source pair bound");i+=2;continue;}
        if(!target && b[i]!='#'){auto at=i;while(i+1<b.size()&&b[i]<128&&b[i]!='#')++i;
            Bytes run(b.begin()+at,b.begin()+i);
            for(std::size_t j=0;j<run.size();){auto n=control(run,j,version);out.emplace_back(run.begin()+j,run.begin()+j+n);j+=n;}
        }else{auto n=control(b,i,version);out.emplace_back(b.begin()+i,b.begin()+i+n);i+=n;}
    }
    return out;
}
void validate_controls(const std::vector<Bytes> &src,const std::vector<Bytes> &dst) {
    std::size_t j=0;
    for(auto &v:dst){if(j<src.size() && v==src[j])++j;else require(v==Bytes{'C','R'},"protected source controls changed");}
    require(j==src.size(),"protected source controls missing");
}
// Index offsets and sizes come from the independently verified retail ELF.
void validate_rpk_event(std::uint32_t event,const EventSource &t,std::span<const std::uint8_t> elf,const SourceReader &rpk) {
    const std::string name="Event/"+std::to_string(event)+".evd";
    if (rpk.named) {
        Bytes actual;
        if (rpk.named(name, 1u << 20, &actual)) {
            require(actual.size()==t.evd.size(),"RPK event size drift");
            require(actual==t.evd,"actual RPK EVD source drift");
            return;
        }
    }
    // Contiguous RPK and sector-only sources have no authenticated named member.
    std::size_t matched=0;
    for(unsigned i=0;i<kMaxEvents;++i){
        const std::size_t at=0x2e7d88+i*12;
        const auto ptr=word(elf,at);
        require(ptr>=0x100000&&ptr-0xff000<elf.size(),"ELF index pointer bound");
        const std::size_t off=ptr-0xff000;
        if(name.size()+1>elf.size()-off||std::memcmp(elf.data()+off,name.c_str(),name.size()+1))continue;
        require(!matched,"duplicate source event index");matched=at;
    }
    require(matched,"event number absent from ELF index");
    require(word(elf,matched+8)==t.evd.size(),"RPK event size drift");
    auto actual=read_source(rpk,std::uint64_t(word(elf,matched+4))*2048,t.evd.size());
    require(actual==t.evd,"actual RPK EVD source drift");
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
void validate_target(Target &c,const FontIndex &font) {
    c.virtual_ascii=false;
    preflight(c.replacement,13,c.version);
    c.literal=c.is_choice()?choice_literal(c.original):ChoiceLiteral{};
    if(c.literal) {
        require(c.literal.matches(c.replacement),"protected choice literal edge/body changed");
    } else {
        validate_controls(tokens(c.original,false,c.version),tokens(c.replacement,true,c.version));
    }
    for(std::size_t i=0;i+1<c.replacement.size();){
        if(c.replacement[i]<128){i+=control(c.replacement,i,c.version);continue;}
        std::uint16_t pair=std::uint16_t(c.replacement[i]*256+c.replacement[i+1]);
        const auto owned=glyph_index(pair);
        c.virtual_ascii=c.virtual_ascii||owned>=kRussianCount;
        require(owned>=0||font.pairs.test(pair),"unsupported target glyph");i+=2;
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
    return translated_glyph_scalar(pair) ||
           std::any_of(std::begin(edit_punctuation), std::end(edit_punctuation),
                       [pair](const auto &entry) { return entry.pair == pair; });
}
Bytes encode_edit(std::string_view text) {
    require(!text.empty() && text.size() <= 4096,"translation must contain 1 to 4096 UTF-8 bytes");
    Bytes result;
    for (std::size_t offset=0;offset<text.size();) {
        const auto decoded=::at1::utf8::next(text,offset);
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
        for(const auto &entry:edit_punctuation)if(entry.scalar==scalar)pair=entry.pair;
        if(!pair)throw std::runtime_error("unsupported translation character (Unicode decimal "+std::to_string(scalar)+")");
        result.push_back(std::uint8_t(pair>>8));
        result.push_back(std::uint8_t(pair));
    }
    return result;
}
struct TextEdit { std::size_t line; Bytes bytes; };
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
    require(!text.empty() && text.find('\0')==std::string_view::npos && ::at1::utf8::valid(text),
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
            auto replacement=encode_edit(row.substr(second+1));
            require(result[std::string(id)].emplace(part,TextEdit{line,std::move(replacement)}).second,"duplicate dialogue part");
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
                const auto &bytes=edit->second.bytes;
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
            at+=original[at]>=0x80?2:control(original,at,target.version);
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
            validate_target(target,font);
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
bool descriptor(const Active &p,const EventSource &c) {
    if(!span(p.desc,0x332)||!equal_owned(p.raw_proof,p.raw,c.evd)||!span(p.records,c.records.size()*24)||ld32(p.desc)!=c.records.size()||ld32(p.desc+4)!=p.records)return false;
    if(overlap(p.raw,c.evd.size(),p.desc,0x332)||overlap(p.raw,c.evd.size(),p.records,c.records.size()*24)||overlap(p.desc,0x332,p.records,c.records.size()*24))return false;
    if(!p.records_proof.check(p.records,c.records.size()*24,[&]{
    for(std::size_t i=0;i<c.records.size();++i){auto &r=c.records[i];auto a=p.records+std::uint32_t(i)*24;
        if(ld16(a)!=std::uint16_t(r.h[0])||ld32(a+4)!=r.h[1]||ld32(a+8)!=r.h[2]||ld32(a+12)!=r.h[3]||ld16(a+16)!=std::uint16_t(r.h[4])||ld8(a+18)!=std::uint8_t(r.h[4]>>16)||ld32(a+20)!=p.raw+r.offset)return false;
    }
    return true;}))return false;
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
    for(std::size_t i=0;i+1<b.size();){
        if(auto token=story_alternate(b,i,target.version)){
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
            alternate_font=true;i+=n;continue;
        }
        if(b[i]<128){
            auto token=at1_story_controls::parse(b,i,target.version);require(bool(token),"unsupported geometry/control before measurement");
            using Kind=at1_story_controls::Kind;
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
        const auto ch=owned<0?char32_t{}:glyph_scalar(owned);
        auto glyph=::at1::text_flow::glyph(std::uint32_t(i),std::uint16_t(pair),ch,advance,ink);
        // The virtual ASCII blank is part of the original story grammar.
        if(pair==ascii_pair(0))glyph.space=glyph.break_after=true;
        measured.push_back(glyph);++ordinary;i+=2;
    }
    ::at1::text_flow::Layout planned;
    const auto error=::at1::text_flow::plan(b,measured,std::uint32_t(width),planned);
    require(error==::at1::text_flow::Error::none,::at1::text_flow::message(error));
    if(alternate_font)validate_controls(tokens(b,true,target.version),tokens(planned.bytes,true,target.version));
    require(std::uint64_t(planned.lines)*(max_height+s.v)<=65535,"native proportional halfword height overflow");
    s.layout=std::move(planned.bytes);s.offsets=std::move(planned.offsets);s.advances=std::move(planned.advances);
    preflight(s.layout,255,target.version,s.d);return s;
}
bool metric_advance(Cpu &c,std::uint32_t pc) {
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
namespace hud=::at1::hud_packets;
thread_local anchor::Invocation balloon_draw;
thread_local anchor::SourceInvocation actor_source;
thread_local std::uint64_t actor_serial{};

constexpr unsigned balloon_draw_entry=0x1401e0;
struct DialoguePrefix {
    anchor::Invocation owner;
    dialogue::Placement placement;
    std::optional<anchor::Plan> actor;
    dialogue::PortraitLink portrait;
    float scale;
    unsigned bank;
    // Only registers live into the real 119060 call, plus the previous return
    // link. The original flush retains ABI-preserved r17/r19/r22/sp.
    Reg128 x, y, descriptor, return_address;
    bool awaiting{};
};
thread_local std::optional<DialoguePrefix> dialogue_prefix;

bool prefix_context(const Cpu &c,unsigned context,unsigned bank,unsigned reserved) {
    constexpr unsigned scratch=0x70000000,dma_scratch=0x80000000;
    if(c.r[28].w[0]!=0xa7ea70 || !span(context,104) || (context&15u) || bank>=2 || reserved>=512 ||
       ld32(context+64)!=bank || ld32(context+48)!=reserved || std::int32_t(ld32(context+100))<0)return false;
    const auto gp=c.r[28].w[0],offset=bank*hud::bank_bytes,base=scratch+offset;
    if (ld32(gp-32408+4*bank)!=base || ld32(gp-32400+4*bank)!=dma_scratch+offset ||
        ld32(context+4)!=base)return false;
    // The guest reserves capacity in +48 before writing packets. 10694C
    // derives DMA QWC from the aligned cursor and base, then clears the reserve.
    const auto cursor=ld32(context);
    if (!reserved)return cursor==base;
    return cursor>base && (cursor-base)%16==0 && cursor-base<=16*reserved;
}
bool prefix_ready() {
    const auto ready=dialogue::prefix_ready.load(std::memory_order_acquire);
    return ready && ready();
}
bool prefix_owner(const Cpu &c,const anchor::Invocation &owner) {
    return c.r[29].w[0]==owner.draw_stack && c.r[17].w[0]==owner.slot+16 && c.r[22].w[0]==owner.context;
}

bool balloon_current() {
    if (!balloon_draw || balloon_draw.timeline!=hud::epoch.load(std::memory_order_acquire))return false;
    const auto source=dialogue::source_now.load(std::memory_order_acquire);
    const auto index=(balloon_draw.slot-0xc3fb98)/480;
    return source && source()==balloon_draw.source && slots[index].generation==balloon_draw.generation;
}
bool resume_dialogue_prefix(Cpu &c) {
    if (!dialogue_prefix || !dialogue_prefix->awaiting || c.r[31].w[0]!=balloon_draw_entry ||
        !prefix_owner(c,dialogue_prefix->owner))return false;
    const auto saved=*std::exchange(dialogue_prefix,{});
    c.r[6]=saved.x;c.r[7]=saved.y;c.r[15]=saved.descriptor;c.r[31]=saved.return_address;
    // The guest draw must always resume, including after a source cut or an
    // intervening invocation. Only the exact, completed prefix opens a scene
    // group. 10694C has already sent its original bytes on the old bank.
    const auto &owner=saved.owner;
    const bool same_portrait=!saved.portrait ||
        dialogue::producer::portraits[saved.portrait.side-1].link==saved.portrait;
    if (same_portrait && balloon_current() && balloon_draw==owner &&
        ::at1::camera::active_x_scale()==saved.scale && prefix_ready() && prefix_context(c,owner.context,saved.bank^1u,0)) {
        dialogue::begin(owner.slot,owner.draw_stack+128,owner.context,saved.placement,bool(saved.actor),
            saved.actor ? saved.actor->body_dx : 0,saved.actor ? saved.actor->tip_dx : 0,saved.portrait);
    }
    return true;
}
void observe_actor_anchor(const Cpu &c,unsigned pc) {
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
    if(c.r[16].w[0]!=anchor::actor_tip_record || sp+64!=balloon_draw.draw_stack || !span(sp,56))return;
    const auto &scope=dialogue::producer::open;
    if(!scope.ticket.actor_tip || scope.ticket.slot!=balloon_draw.slot || scope.ticket.source!=balloon_draw.source)return;
    const auto ctx=c.r[19].w[0],record=c.r[16].w[0];
    if(ctx!=balloon_draw.context || !span(ctx,52))return;
    const anchor::RecordCursor cursor{sp,ctx,record,ld32(record),ld32(ctx+4),ld32(ctx),ld32(ctx+48),
                                      ld32(sp+32),ld32(sp+48),ld16(record+8),ld16(record+10),ld16(record+12)};
    constexpr std::uint32_t scratch=0x70000000;
    if (cursor.base!=scratch && cursor.base!=scratch+hud::bank_bytes)return;
    if(pc==0x1163e4) {actor_source.before_record(balloon_draw,cursor);return;}
    if(!actor_source.after_record(balloon_draw,cursor,{PS2_SPR,kScratchpadSize},scratch))return;
    const auto proof=actor_source.take(balloon_draw);
    if(!proof)return;
    const auto offset=proof->base-scratch+proof->byte_offset;
    const auto packet=ps2::scratch_revision::snapshot80(offset);
    for (const unsigned i:{48u,64u}) {
        std::uint64_t value{};
        std::memcpy(&value,proof->packet.data()+i,sizeof value);
        const hud::Vertex v{offset+i,balloon_draw.slot,hud::Family::dialogue_actor_tip,0,
            value,value,balloon_draw.source,balloon_draw.timeline,{},{},scope.ticket.serial};
        if(!hud::stage(v,packet,&proof->packet))return;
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
bool fit_dialogue_balloon(Cpu &c) {
    if (resume_dialogue_prefix(c))return false;
    if(config.mode!=Mode::present||!config.proportional)return false;
    const auto state=c.r[17].w[0],sp=c.r[29].w[0];
    if(state<0xc3fba8||state>=0xc40508||(state-0xc3fba8)%480)return false;
    const auto slot=state-16,index=(slot-0xc3fb98)/480,text=slot+64;
    const auto &owned=slots[index];
    if(!owned.metric||!owned.pointer||ld32(text)!=owned.pointer||ld16(slot)==0xffff)return false;
    // Only the actual dialogue draw caller, not the other 13f9e4 UI callers.
    if(!span(sp,176)||ld32(sp+120)!=0x13e864||c.r[19].w[0]!=sp+160||
       ld8(state+2)!=0||ld16(state+12)!=100||c.r[15].w[0]!=0x58efe0)return false;
    require(guest_binding(c)&&ld32(0x1401e0)==0x02c0202d&&ld32(0x58efe0)==0x4177b0&&
            equal_owned(owned.layout_proof,owned.pointer,owned.layout),"published dialogue safe-area binding drift; terminate session");
    constexpr unsigned frame=0x4177b0;
    const int w=int(ld32(sp+16)),h=int(ld32(sp+20));
    require(w>0&&w<=640&&h>0&&h<=448&&ld32(frame+16)==unsigned(w)&&ld32(frame+20)==unsigned(h)&&
            ld32(frame)==0x410dd0&&ld16(frame+12)==14&&ld32(frame+9*48)==0,
            "translated balloon cannot fit native safe area / common body drift");
    int left=0,top=0,right=w,bottom=h;
    auto include=[&](int x,int y,int width,int height){
        left=std::min(left,x);top=std::min(top,y);right=std::max(right,x+width);bottom=std::max(bottom,y+height);
    };
    // Header frame and name ink are inside the unchanged original 116x24 name
    // region. Include that region even for short bodies; never guess from text.
    if(std::int16_t(ld16(frame+48+8))>=0){
        require(ld32(frame+48)==0x410d80&&ld16(frame+48+12)==25,"native name frame drift");
        include(std::int16_t(ld16(frame+52)),std::int16_t(ld16(frame+54)),int(ld32(frame+64)),27);
    }
    if(std::int16_t(ld16(frame+96+8))>=0){
        auto name=ld16(frame+104);
        require(ld32(frame+96)==0x40ff80&&ld16(frame+108)==0&&name<165&&
                ld16(0x40ff80+name*20+10)==116&&ld16(0x40ff80+name*20+12)==24,"native name image drift");
        include(std::int16_t(ld16(frame+100)),std::int16_t(ld16(frame+102)),116,24);
    }
    std::optional<::at1::dialogue_scene::Rect> actor_tip, rigid;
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
        if (i==7) {actor_tip={{x,y,x+w,y+h}};rigid={{left,top,right,bottom}};}
        include(x,y,w,h);
    }
    // Record8 is an unrelated optional text label, not a portrait. The common
    // named body has no portrait record: authored splash/foreground stays put.
    if(std::int16_t(ld16(frame+8*48+8))>=0)return false;
    constexpr int safe_left=8,safe_top=8,safe_right=632,safe_bottom=440;
    require(right-left<=safe_right-safe_left&&bottom-top<=safe_bottom-safe_top,
            "translated balloon decoration exceeds native safe area; pagination/layout required");
    const int x=std::int32_t(c.r[6].w[0]),y=std::int32_t(c.r[7].w[0]);
    // int64 prevents malformed anchor overflow; only a minimal translation.
    const auto dx=std::clamp<std::int64_t>(x,safe_left-left,safe_right-right)-x;
    const auto dy=std::clamp<std::int64_t>(y,safe_top-top,safe_bottom-bottom)-y;
    c.r[6].sd[0]=std::int32_t(std::int64_t(x)+dx);c.r[7].sd[0]=std::int32_t(std::int64_t(y)+dy);
    auto origin=c.r[19].w[0];
    st32(origin,std::uint32_t(std::int64_t(std::int32_t(ld32(origin)))+dx));
    st32(origin+4,std::uint32_t(std::int64_t(std::int32_t(ld32(origin+4)))+dy));
    const auto context=c.r[22].w[0];
    const auto caller=sp+128;
    // A side group starts after preceding raw GIF, never around it.
    if (span(caller,80) && ld32(caller+64)==0x13e9c0 && !(context&15u) &&
        span(context,104) && std::int32_t(ld32(context+100))>=0) {
        const auto pending=ld32(context+48);
        const auto scale=::at1::camera::active_x_scale();
        const auto baseline_x=std::int32_t(c.r[6].w[0]),baseline_y=std::int32_t(c.r[7].w[0]);
        std::optional<anchor::Plan> plan;
        const auto descriptor_dx=std::int32_t(ld32(c.r[15].w[0]+12));
        const auto layout_x=std::int32_t(ld32(sp+32));
        const bool author_current=balloon_current() && balloon_draw.slot==slot &&
            balloon_draw.draw_stack==sp && balloon_draw.context==context;
        if(author_current && actor_tip && rigid && !ld8(state+3) && !ld32(state+16) &&
            std::int64_t(layout_x)+descriptor_dx==x) {
            const auto origin=[&](::at1::dialogue_scene::Rect r) {
                return ::at1::dialogue_scene::Rect{r.left+baseline_x,r.top+baseline_y,r.right+baseline_x,r.bottom+baseline_y};
            };
            plan=actor_source.prepare(balloon_draw,{origin(*rigid),origin(*actor_tip),x,baseline_x,actor_tip->left,
                std::int32_t(ld32(state+32)),std::int32_t(ld32(state+40)),descriptor_dx},scale);
        }
        dialogue::Placement placement{
            {baseline_x+left,baseline_y+top,baseline_x+right,baseline_y+bottom},x,baseline_x};
        auto portrait=author_current && !plan ? linked_portrait(state,balloon_draw) : dialogue::PortraitLink{};
        if (portrait && !(scale>0.f && scale<1.f))portrait={};
        if (portrait) {
            using ::at1::ui_coordinates::source::width;
            const auto inset=::at1::camera::project_x(0,width,scale)/scale;
            const auto dx=int(std::lround(portrait.side==1 ? -inset : inset));
            placement.original_x=baseline_x+dx;
            if (!dx || placement.shift(scale)!=dx) {portrait={};placement.original_x=x;}
        }
        if (!pending) {
            dialogue::begin(slot,caller,context,placement,bool(plan),plan ? plan->body_dx : 0,plan ? plan->tip_dx : 0,
                portrait);
        } else if ((plan || portrait) && !dialogue_prefix && prefix_ready()) {
            const auto bank=ld32(context+64);
            if (prefix_context(c,context,bank,pending))
                dialogue_prefix=DialoguePrefix{balloon_draw,placement,plan,portrait,scale,bank,
                                               c.r[6],c.r[7],c.r[15],c.r[31]};
        }
    }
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
std::uint16_t translated_glyph_cp932(char32_t c){return c==U'№'?kNumeroPair:c==U'…'?kEllipsisPair:c>=0x20&&c<=0x7e?translated_ascii_cp932(c):russian_cp932(c);}
char32_t translated_glyph_scalar(std::uint16_t pair){auto i=glyph_index(pair);return i<0?0:glyph_scalar(i);}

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

static bool rasterize_glyph(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics,int pen_inset) {
    return font_backend::rasterize(c,font,out,error,metrics,pen_inset);
}

bool rasterize_translated_glyph(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics){
    // One shared guard pixel for ALL owned glyphs in the virtual domain. Mplus
    // 'j' has bearing -1. Preserve its ink/advance without clipping or per-glyph
    // recentering: the complete translated run is uniformly inset by one texel.
    return rasterize_glyph(c,font,out,error,metrics,1);
}
bool rasterize_russian(char32_t c,const NativeFontConfig &font,Tile &out,std::string &error,NativeGlyphMetrics *metrics){
    if(russian_index(c)<0&&!(c==U' '&&metrics)){out.fill(0);error="not one of the 66 Russian letters";return false;}
    return rasterize_glyph(c,font,out,error,metrics,0);
}
bool configure(const std::filesystem::path &package,std::span<const std::uint8_t> elf,const SourceReader &rpk,Mode mode,
               const NativeFontConfig &font,std::string &error,const std::filesystem::path &edit_path) {
    error.clear();if(attempted){error="configure is cold-boot/process-once; hot toggle refused";return false;}attempted=true;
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
        require(std::memcmp(magic.data(),"AT1RU01\0",8)!=0,"V1 raw-mutation packages retired; recompile typed overlay as V2");
        const bool compact=std::memcmp(magic.data(),"AT1RU04\0",8)==0;
        const bool story_choices=compact||std::memcmp(magic.data(),"AT1RU03\0",8)==0;
        require(story_choices||std::memcmp(magic.data(),"AT1RU02\0",8)==0,"package format");
        require(r.sha()==unhex(kElf)&&r.sha()==unhex(kRpk)&&r.sha()==unhex(kIndex),"package retail binding drift");
        require(!elf.empty() && elf.size()<=(16u<<20),"ELF size bound");
        require(hash(elf.data(),elf.size())==unhex(kElf),"actual ELF hash drift");
        // Full archive provenance is checked at import/offline. Startup only
        // needs the source EVDs this package will actually translate.
        require(rpk.read && rpk.size>0 && rpk.size<=(8ull<<30),"source size/reader bound");
        Config next;next.mode=mode;next.proportional=font.proportional;auto count=r.u32();
        require(count<=(compact?kMaxV4Targets:kLegacyTargets),"target count bound");
        unsigned edited_parts=0,edited_records=0;
        constexpr std::size_t font_start = 0x545ef0, font_size = 4558;
        require(elf.size() >= font_start + font_size, "retail font source bound");
        next.font=Bytes(elf.begin()+font_start,elf.begin()+font_start+font_size);
        const FontIndex font_index(next.font);
        if(compact){
            // V4 factors complete original EVDs out of the per-target rows.
            // Still authenticate each against the independently bound RPK.
            const auto event_count=r.u32();
            require(event_count<=kMaxEvents&&event_count<=count,"V4 event table count bound");
            for(unsigned i=0;i<event_count;++i){
                const auto event=r.u32(),evdlen=r.u32();const auto expected=r.sha();
                require(event<=0x7fffffff&&evdlen>=16&&evdlen<=(1u<<20),"V4 event table field bound");
                auto [entry,first]=next.events.try_emplace(event);
                require(first,"duplicate V4 event table identity");
                auto &source=entry->second;
                source.evd=r.take(evdlen);
                source.digest=hash(source.evd.data(),source.evd.size());
                require(source.digest==expected,"V4 event table source hash drift");
                parse_source(source);
                validate_rpk_event(event,source,elf,rpk);
            }
        }
        for(unsigned ti=0;ti<count;++ti){
            // V4 changes wire storage only. It never admits V4 UI controls.
            Target t;t.version=story_choices?3:2;t.event=r.u32();t.ordinal=r.u32();t.offset=r.u32();t.source_length=r.u32();const auto len=r.u32();
            const auto evdlen=compact?0:r.u32();const auto evdhash=compact?Hash{}:r.sha();const auto sourcehash=r.sha();
            try {
                require(t.event<=0x7fffffff&&evdlen<=(1u<<20)&&len>0&&len<=4096,"package field bound");
                require(story_choices||!t.is_choice(),"choice target requires package V3");
                const auto wire=r.view(evdlen);
                t.replacement=r.take(len);
                auto entry=next.events.find(t.event);
                const bool first=entry==next.events.end();
                if(compact){
                    require(!first,"V4 target event absent from table");
                }else{
                    if(first){
                        entry=next.events.try_emplace(t.event).first;
                        auto &source=entry->second;
                        source.evd.assign(wire.begin(),wire.end());
                        source.digest=hash(wire.data(),wire.size());
                        parse_source(source);
                    }else{
                        const auto &evd=entry->second.evd;
                        // Old formats still carry the complete original in every row.
                        require(std::equal(wire.begin(),wire.end(),evd.begin(),evd.end()),"same resource source drift");
                    }
                }
                auto &source=entry->second;
                auto &slot=bind_source_span(t,source);
                require((compact||source.digest==evdhash)&&hash(t.original.data(),t.original.size())==sourcehash,"source identity hash drift");
                require(slot==kNoTarget,"duplicate target identity");
                if(first)validate_rpk_event(t.event,source,elf,rpk);
                slot=static_cast<std::uint16_t>(ti);
                if(t.is_choice())source.choice_targets.push_back(slot);
                validate_target(t,font_index);
                if(auto edit=edits.find(t.id());edit!=edits.end()) {
                    const auto changed=apply_edits(t,edit->second,font_index);
                    edited_parts+=changed;
                    edited_records+=changed!=0;
                    edits.erase(edit);
                }
                require(next.blob.size()+t.replacement.size()+32<=(4u<<20),"session text blob bound");
                t.blob_offset=std::uint32_t(next.blob.size());next.blob.insert(next.blob.end(),t.replacement.begin(),t.replacement.end());
                next.blob.resize((next.blob.size()+16+15)&~std::size_t(15),0); // NUL + >=16 readable zero padding per string
                next.targets.push_back(std::move(t));
            }catch(const std::exception &e){throw std::runtime_error(t.id()+": "+e.what());}
        }
        require(r.p+32==bytes.size(),"package EOF/trailing bytes");
        if(compact)for(const auto &entry:next.events){
            const auto &source=entry.second;
            require(!source.choice_targets.empty()||std::any_of(source.records.begin(),source.records.end(),
                [](const auto &record){return record.target!=kNoTarget;}),"unreferenced V4 event table entry");
        }
        if(!edits.empty())throw edit_error(edits.begin()->second.begin()->second.line,
                                          "record absent from package: "+edits.begin()->first);
        next.virtual_ascii=std::any_of(next.targets.begin(),next.targets.end(),[](const auto &t){return t.virtual_ascii;});
        if(count&&mode==Mode::present){
            require(!font.file.empty(),"production V2 requires an explicit private bundled TTF, not implicit Arial");
            const bool ascii=next.virtual_ascii;
            for(int i=0;i<(ascii?kGlyphCount:kRussianCount);++i){std::string why;
                if(!(ascii?rasterize_translated_glyph(glyph_scalar(i),font,next.tiles[i],why,&next.metrics[i]):
                            rasterize_russian(glyph_scalar(i),font,next.tiles[i],why,&next.metrics[i])))
                    throw std::runtime_error("glyph scalar "+std::to_string(unsigned(glyph_scalar(i)))+" (decimal): "+why);
                // Latin/Cyrillic lookalikes may be identical; Russian identity guard stays.
                if(i<kRussianCount)for(int j=0;j<i;++j)require(next.tiles[i]!=next.tiles[j],"duplicate Russian glyph tile refused");}
        }
        if(count&&mode==Mode::present&&font.proportional){Tile ignored;std::string why;
            require(rasterize_russian(U' ',font,ignored,why,&next.blank),why.c_str());
            require(next.blob.size()+5*kLayoutStride<=(4u<<20),"canonical plus five derived buffers exceed heap blob bound");}
        if(!edit_path.empty())std::fprintf(stderr,"[at1-text-edits] edited_parts=%u edited_records=%u\n",edited_parts,edited_records);
        config=std::move(next);cold_only=count!=0;return true;
    }catch(const std::exception &e){error=e.what();return false;}
}
bool configure(const std::filesystem::path &p,const std::filesystem::path &e,const std::filesystem::path &r,Mode m,
               const NativeFontConfig &font,std::string &why,const std::filesystem::path &edit_path){
    why.clear();if(attempted){why="configure is cold-boot/process-once; hot toggle refused";return false;}
    try{
        auto elf=read_file(e,16u<<20);
        auto file=std::make_shared<std::ifstream>(r,std::ios::binary|std::ios::ate);
        require(bool(*file),"cannot open source input");auto end=file->tellg();require(end>=0,"source input size failed");
        SourceReader reader{std::uint64_t(end),[file](std::uint64_t offset,std::span<std::uint8_t> bytes){
            file->clear();file->seekg(std::streamoff(offset));
            if(!*file)return false;
            file->read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
            return bool(*file);
        }};
        return configure(p,elf,reader,m,font,why,edit_path);
    }catch(const std::exception &error){attempted=true;why=error.what();return false;}
}
bool configure(const std::filesystem::path &p, const std::filesystem::path &e,
               const std::filesystem::path &r, Mode mode, const NativeFontConfig &font, std::string &why) {
    return configure(p, e, r, mode, font, why, {});
}
bool configure(const std::filesystem::path &p,const std::filesystem::path &e,const std::filesystem::path &r,Mode m,std::string &why){return configure(p,e,r,m,NativeFontConfig{},why);}
bool state_requires_cold_boot(){return cold_only||at1_ui_text::state_requires_cold_boot()||at1_name_text::state_requires_cold_boot();}
bool supports_elf(std::span<const std::uint8_t> elf){return !elf.empty()&&hash(elf.data(),elf.size())==unhex(kElf);}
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
    if(end+5*kLayoutStride>(4u<<20)){error="shared immutable text pool capacity exceeded";return false;}
    config.blob.insert(config.blob.end(),bytes.begin(),bytes.end());config.blob.resize(end,0);
    offset=std::uint32_t(start);config.external_ranges.emplace_back(offset,std::uint32_t(bytes.size()));return true;
}
bool ensure_external_text_blob(Cpu &c,std::uint32_t pc,std::string &error){
    error.clear();if(config.guest_blob)return true;
    if(config.mode!=Mode::present||config.blob.empty()||config.heap_declined){error="immutable text pool unavailable";return false;}
    std::vector<kernel::TextProtectedSpan> protected_spans;
    for(auto &v:active)if(v.used){const auto &bound=config.events.at(v.event);
        protected_spans.push_back({v.desc,0x332});protected_spans.push_back({v.raw,std::uint32_t(bound.evd.size())});protected_spans.push_back({v.records,std::uint32_t(bound.records.size()*24)});}
    std::uint32_t base=0;
    if(!kernel::allocate_text_blob(c,pc,std::uint32_t(config.blob.size()+(config.proportional?5*kLayoutStride:0)),protected_spans,base,error)){
        if(error.find("exhausted")!=std::string::npos||error.find("one attempt")!=std::string::npos)config.heap_declined=true;
        return false;
    }
    require(span(base,config.blob.size())&&(base&15)==0,"checked heap returned invalid blob");
    for(std::size_t i=0;i<config.blob.size();++i)st8(base+std::uint32_t(i),config.blob[i]);
    config.guest_blob=base;config.blob_proof={};
    require(equal_owned(config.blob_proof,base,config.blob),"immutable text pool publication drift");return true;
}
std::uint32_t external_text_address(std::uint32_t offset,std::size_t bytes){
    if(!config.guest_blob||!bytes)return 0;
    for(const auto &[start,size]:config.external_ranges)if(offset>=start&&offset-start<=size&&bytes<=size-(offset-start)){
        const auto pointer=config.guest_blob+offset;
        if(!span(pointer,bytes))return 0;
        for(std::size_t i=0;i<bytes;++i)if(ld8(pointer+std::uint32_t(i))!=config.blob[offset+i])return 0;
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
       original.back()!=0||!span(source,original.size())||!std::equal(original.begin(),original.end(),g_ram+source)||
       !std::equal(original.begin(),original.end(),g_ram+slot+244)){
        error="UI dialogue copy/slot/source/geometry binding refused";return false;
    }
    Target target;target.version=origin==CopyOrigin::field_pickup?at1_story_controls::kFieldPickupGrammar:4;
    target.original=original;
    target.source_length=std::uint32_t(original.size());target.replacement.assign(replacement.begin(),replacement.end());
    Slot planned;
    try{validate_target(target,config.font);planned=plan_layout(target,slot+64);}
    catch(const std::exception &e){error=e.what();return false;}
    // From this point, never catch a fatal partial allocator execution.
    if(!ensure_external_text_blob(c,0x13f2e8,error))return false;
    require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable UI dialogue pool drift; cold process restart required");
    const auto index=(slot-0xc3fb98)/480;
    const auto pointer=config.guest_blob+std::uint32_t(config.blob.size())+index*kLayoutStride;
    require(span(pointer,kLayoutStride),"derived UI slot span bound");
    for(unsigned i=0;i<kLayoutStride;++i)st8(pointer+i,i<planned.layout.size()?planned.layout[i]:0);
    planned.generation=++generation;planned.pointer=pointer;slots[index]=std::move(planned);
    st8(slot+0x5e,255);c.r[16].sd[0]=pointer;published=pointer;return true;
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

bool take_dialogue_prefix(const Cpu &c) {
    if (!dialogue_prefix || dialogue_prefix->awaiting || !prefix_owner(c,dialogue_prefix->owner))return false;
    dialogue_prefix->awaiting=true;
    return true;
}
bool observe(Cpu &c,std::uint32_t pc) {
    if(pc==0x13f2e8){const auto slot=c.r[17].w[0];
        if(slot>=0xc3fb98&&slot<0xc404f8&&(slot-0xc3fb98)%480==0)slots[(slot-0xc3fb98)/480]={};}
    if(at1_ui_text::observe(c,pc))return true;
    if(config.targets.empty())return false;
    if(pc==0x1401e0)return fit_dialogue_balloon(c);
    if(pc==0x13f9e4 || pc==0x13fcc0 || pc==0x1163e4 || pc==0x1163f4) {
        observe_actor_anchor(c,pc);
        return false;
    }
    if(pc==0x1321d4||pc==0x132cd8)return metric_advance(c,pc);
    if(pc==0x195d74){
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
    if(pc==0x196014){
        for(auto &p:pending)if(p.used&&p.desc==c.r[18].w[0]&&p.raw==c.r[16].w[0]&&std::uint64_t(c.r[29].w[0])+304==p.sp){
            auto witness=p;p={};const auto &t=config.events.at(witness.event);
            Active a{true,witness.event,witness.desc,witness.raw,span(witness.desc,8)?ld32(witness.desc+4):0,witness.generation};
            for(auto &old:active)if(old.used){const auto &bound=config.events.at(old.event);
                if(overlap(a.records,t.records.size()*24,old.desc,0x332)||overlap(a.records,t.records.size()*24,old.raw,bound.evd.size())||overlap(a.records,t.records.size()*24,old.records,bound.records.size()*24))retire(old);}
            if(!guest_binding(c)||!equal_owned(config.font_proof,0x644ef0,config.font)||!descriptor(a,t)){++stats.refusals;return false;}
            for(auto &v:active)if(!v.used){v=a;++stats.source_matches;return false;}
            ++stats.refusals;return false;
        }
        return false;
    }
    if(pc==0x18bdd0){
        if(config.mode!=Mode::present)return false;
        const auto group=c.r[5].w[0];
        if(!guest_binding(c)||group>=20||ld32(pc)!=0x27bdffb0)return false;
        for(auto &a:active)if(a.used&&a.desc==c.r[4].w[0]){
            const auto &source=config.events.at(a.event);
            if(group>=source.choice_counts.size())return false;
            if(!descriptor(a,source)){retire(a);++stats.refusals;return false;}
            if(a.translated_choices||!span(a.desc,1111)||ld8(a.desc+1110)!=0||source.choice_targets.empty())return false;
            std::string error;if(!ensure_external_text_blob(c,pc,error)){++stats.refusals;return false;}
            require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable choice text blob drift; cold process restart required");
            if(at1_ui_text::state_requires_cold_boot())for(auto index:source.choice_targets){
                const auto &t=config.targets[index];
                require(at1_ui_text::bind_external(a.generation,a.raw+t.offset,t.original,config.guest_blob+t.blob_offset,t.replacement,error),error.c_str());
            }
            for(auto index:source.choice_targets){const auto &t=config.targets[index];
                st32(a.desc+16+t.group()*40+t.option()*4,config.guest_blob+t.blob_offset);}
            a.translated_choices=true;stats.substitutions+=source.choice_targets.size();
            require(descriptor(a,source),"published source-bound choice pointer drift");
            return false;
        }
        return false;
    }
    if(pc==0x13f444){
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
    if(pc==0x13f2e8){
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
        try{if(config.proportional)planned=plan_layout(t,slot+64);else preflight(t.replacement,ld8(slot+0x5e),t.version,ld16(slot+86));}catch(const std::exception &e){++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),e.what());return false;}
        if(config.heap_declined)return false;
        if(!config.guest_blob){std::string error;if(!ensure_external_text_blob(c,0x13f2e8,error)){
            ++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),error.c_str());return false;}}
        require(equal_owned(config.blob_proof,config.guest_blob,config.blob),"immutable text blob drift; cold process restart required");
        auto index=(slot-0xc3fb98)/480;auto pointer=config.guest_blob+t.blob_offset;
        if(config.proportional){
            pointer=config.guest_blob+std::uint32_t(config.blob.size())+index*kLayoutStride;
            require(span(pointer,kLayoutStride),"derived slot slice bound");
            for(unsigned i=0;i<kLayoutStride;++i)st8(pointer+i,i<planned.layout.size()?planned.layout[i]:0);
            planned.generation=selection.source.generation;planned.pointer=pointer;slots[index]=std::move(planned);
            st8(slot+0x5e,255); // admitted <=254 pairs per hard-break run; no native autowrap
        }else{slots[index].generation=selection.source.generation;slots[index].pointer=pointer;}
        // Fixed mode changes only s0; proportional also publishes this T+30=255.
        // Native next instruction stores the owned pointer, then
        // the original measure/preload/typewriter/draw/count consume this pointer.
        c.r[16].sd[0]=pointer;++stats.substitutions;
        // Event/44 selector 25 is the retail Nemo arrival, not an earlier
        // mention of the town. Report the validated publication, not a scanout.
        if(t.event==44&&t.ordinal==0&&!nemo_arrival_reported){
            nemo_arrival_reported=true;
            std::fputs("[at1-story] nemo-arrival source=Event/44.evd:dialogue/0 status=published\n",stderr);
        }
        return false;
    }
    if(pc!=0x131440||config.mode!=Mode::present||!config.guest_blob)return false;
    if(!span(c.r[4].w[0],2)||c.r[6].w[0]!=0)return false;
    auto pair=std::uint16_t(ld8(c.r[4].w[0])*256+ld8(c.r[4].w[0]+1));
    auto owned=glyph_index(pair);if(owned<0||(owned>=kRussianCount&&!config.virtual_ascii))return false;
    auto slot=c.r[5].w[0],ra=c.r[31].w[0];
    if(slot>=210||!guest_binding(c)||!equal_owned(config.font_proof,0x644ef0,config.font)||ra!=0x1313c4){++stats.refusals;return false;}
    const auto &tile=config.tiles[owned];
    const auto dst=kCache+0x100+(slot/21)*24*256+(slot%21)*12;
    if(!span(dst,23*256+12)){++stats.refusals;return false;}
    for(unsigned y=0;y<24;++y)for(unsigned x=0;x<12;++x)st8(dst+y*256+x,tile[y*12+x]);
    st8(kDirty,1);++stats.glyphs;
    auto budget=std::int64_t(c.budget)-2601;c.budget=std::int32_t(std::max(budget,std::int64_t(std::numeric_limits<std::int32_t>::min())));
    c.pc=ra;if(c.budget<0&&preempt(c))c.pc=ra|kUnwind;return true;
}
Counters counters(){return stats;}
} // namespace ps2::at1_text
