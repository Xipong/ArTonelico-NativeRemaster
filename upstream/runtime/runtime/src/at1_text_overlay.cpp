#include "at1_text_overlay.hpp"
#include "at1_text_source.hpp"
#include "at1_text_heap.hpp"
#include "at1_text_flow.hpp"
#include "at1_font_raster.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "at1_story_controls.hpp"
#include "at1_utf8.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "ps2/text_guest_heap.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#endif

namespace ps2::at1_text {
namespace {
using Bytes = std::vector<std::uint8_t>;
using Hash = std::array<std::uint8_t, 32>;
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
constexpr int kRussianCount=66,kAsciiCount=95,kEllipsisIndex=kRussianCount+kAsciiCount,kGlyphCount=kEllipsisIndex+1;
constexpr std::uint16_t kEllipsisPair=0xf0a0; // private U+E05F wire code, never authored PUA
// U+E000..E05E strict CP932 F040..F09F, skipping the invalid trail 7F.
constexpr std::uint16_t ascii_pair(unsigned i){return std::uint16_t(0xf040+i+(i>=63));}
int ascii_index(std::uint16_t pair){return pair>=0xf040&&pair<=0xf09f&&pair!=0xf07f?int(pair-0xf040-(pair>0xf07f)):-1;}
int glyph_index(std::uint16_t pair){
    if(pair==kEllipsisPair)return kEllipsisIndex;
    auto ru=std::find(std::begin(kRussian),std::end(kRussian),pair);
    if(ru!=std::end(kRussian))return int(ru-std::begin(kRussian));
    auto i=ascii_index(pair);return i<0?-1:kRussianCount+i;
}
char32_t glyph_scalar(int i){return i==kEllipsisIndex?U'…':i<kRussianCount?scalar(i):char32_t(0x20+i-kRussianCount);}
// Small streaming SHA-256: no platform provider/SDK dependency. Inputs remain private.
struct Sha {
    std::uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::uint8_t tail[64]{}; std::size_t used{}; std::uint64_t size{};
    static std::uint32_t ro(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const std::uint8_t *p) {
        static constexpr std::uint32_t k[] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        std::uint32_t w[64];
        for (int i=0;i<16;++i) w[i]=(std::uint32_t(p[4*i])<<24)|(std::uint32_t(p[4*i+1])<<16)|(std::uint32_t(p[4*i+2])<<8)|p[4*i+3];
        for (int i=16;i<64;++i) w[i]=w[i-16]+(ro(w[i-15],7)^ro(w[i-15],18)^(w[i-15]>>3))+w[i-7]+(ro(w[i-2],17)^ro(w[i-2],19)^(w[i-2]>>10));
        auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],v=h[7];
        for(int i=0;i<64;++i) {
            auto t=v+(ro(e,6)^ro(e,11)^ro(e,25))+((e&f)^(~e&g))+k[i]+w[i];
            auto u=(ro(a,2)^ro(a,13)^ro(a,22))+((a&b)^(a&c)^(b&c));
            v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    }
    void add(const std::uint8_t *p, std::size_t n) {
        size+=n;
        while(n) { auto take=std::min(n,64-used);std::memcpy(tail+used,p,take);used+=take;p+=take;n-=take;
            if(used==64){block(tail);used=0;} }
    }
    Hash finish() {
        const auto bits=size*8; const std::uint8_t one=0x80,zero=0; add(&one,1);
        while(used!=56) add(&zero,1);
        std::uint8_t b[8];for(int i=0;i<8;++i)b[7-i]=std::uint8_t(bits>>(i*8));add(b,8);
        Hash out{};for(int i=0;i<32;++i)out[i]=std::uint8_t(h[i/4]>>(24-8*(i%4)));return out;
    }
};
Hash hash(const std::uint8_t *p,std::size_t n){Sha s;s.add(p,n);return s.finish();}
Hash unhex(const char *s) {
    Hash h{};for(int i=0;i<32;++i){auto v=[](char c){return c<='9'?c-'0':c-'a'+10;};h[i]=std::uint8_t(v(s[2*i])*16+v(s[2*i+1]));}return h;
}
void require(bool yes,const char *s){if(!yes)throw std::runtime_error(s);}
Bytes read_source(const SourceReader &source,std::uint64_t offset,std::size_t size) {
    require(source.read && offset<=source.size && size<=source.size-offset,"source slice bound");
    Bytes bytes(size);require(source.read(offset,bytes),"source input read failed");return bytes;
}
Hash source_hash(const SourceReader &source) {
    require(source.read && source.size>0 && source.size<=(8ull<<30),"source size/reader bound");
    // Verify the ENTIRE same source on every requested cold boot, without a
    // persistent trust cache. Windows' SHA provider avoids a scalar 1.3GB loop.
#ifdef _WIN32
    struct NativeHash {
        BCRYPT_ALG_HANDLE algorithm{};BCRYPT_HASH_HANDLE hash{};Bytes object;
        ~NativeHash(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);}
    } native;
    require(BCryptOpenAlgorithmProvider(&native.algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"CNG SHA256 provider failed");
    ULONG object_size=0,digest_size=0,written=0;
    require(BCryptGetProperty(native.algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&object_size),sizeof object_size,&written,0)>=0&&written==sizeof object_size&&object_size>0&&object_size<=(1u<<20),"CNG SHA256 object bound");
    require(BCryptGetProperty(native.algorithm,BCRYPT_HASH_LENGTH,reinterpret_cast<PUCHAR>(&digest_size),sizeof digest_size,&written,0)>=0&&written==sizeof digest_size&&digest_size==32,"CNG SHA256 digest bound");
    native.object.resize(object_size);
    require(BCryptCreateHash(native.algorithm,&native.hash,native.object.data(),object_size,nullptr,0,0)>=0,"CNG SHA256 create failed");
#else
    Sha hash;
#endif
    // Heap storage avoids the Windows thread's small default stack. A split
    // RPK scan keeps one member open while feeding bounded chunks to CNG.
    Bytes buffer(1u << 20);
    std::uint64_t consumed = 0;
    const SourceChunkSink consume = [&](std::span<const std::uint8_t> bytes) {
        require(!bytes.empty() && bytes.size() <= buffer.size() && bytes.size() <= source.size - consumed,
                "source scan byte count drift");
#ifdef _WIN32
        require(BCryptHashData(native.hash,const_cast<PUCHAR>(bytes.data()),static_cast<ULONG>(bytes.size()),0)>=0,"CNG SHA256 update failed");
#else
        hash.add(bytes.data(),bytes.size());
#endif
        consumed += bytes.size();
    };
    if (source.scan) {
        source.scan(buffer, consume);
    } else {
        while (consumed < source.size) {
            const auto size = std::size_t(std::min<std::uint64_t>(buffer.size(), source.size - consumed));
            require(source.read(consumed, std::span(buffer).first(size)), "source input read failed");
            consume(std::span<const std::uint8_t>(buffer).first(size));
        }
    }
    require(consumed == source.size, "incomplete source scan");
#ifdef _WIN32
    Hash result{};require(BCryptFinishHash(native.hash,result.data(),ULONG(result.size()),0)>=0,"CNG SHA256 finish failed");return result;
#else
    return hash.finish();
#endif
}
Bytes read_file(const std::filesystem::path &p,std::size_t bound) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);require(bool(f),"cannot open package/ELF");auto n=f.tellg();
    require(n>=0 && std::uint64_t(n)<=bound,"package/ELF size bound");Bytes b{ };b.resize(std::size_t(n));f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()),n);require(bool(f),"truncated package/ELF");return b;
}
std::uint32_t word(const Bytes &b,std::size_t p) {
    require(p<=b.size() && b.size()-p>=4,"truncated source word");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
struct Reader {
    const Bytes &b;std::size_t p{};
    Bytes take(std::size_t n){require(p<=b.size() && n<=b.size()-p,"truncated package");Bytes v(b.begin()+p,b.begin()+p+n);p+=n;return v;}
    std::uint32_t u32(){auto v=word(b,p);p+=4;return v;}
    Hash sha(){auto v=take(32);Hash h;std::copy(v.begin(),v.end(),h.begin());return h;}
};
struct Record {std::uint32_t offset,length;std::array<std::uint32_t,5> h;};
struct Choice {std::uint32_t group,option,offset,length;};
struct Target {
    std::uint32_t event{},ordinal{},offset{},source_length{},blob_offset{};unsigned version=2;
    Bytes evd,replacement; std::vector<Record> records; std::array<std::uint32_t,2> vm{};
    bool virtual_ascii{}; // additive V2 domain; no reinterpretation of original pairs
    std::vector<Choice> choices; std::vector<std::uint32_t> choice_counts;
    bool is_choice() const {return (ordinal&0x80000000u)!=0;}
    unsigned group() const {return (ordinal>>16)&0x7fffu;}
    unsigned option() const {return ordinal&0xffffu;}
    std::string id() const { return "Event/"+std::to_string(event)+".evd:"+(is_choice()?"choice/"+std::to_string(group())+"/"+std::to_string(option()):"dialogue/"+std::to_string(ordinal)); }
};
struct Config {
    Mode mode{}; Bytes font,blob; std::vector<Target> targets;
    std::array<Tile,kGlyphCount> tiles{}; std::array<NativeGlyphMetrics,kGlyphCount> metrics{}; NativeGlyphMetrics blank{};
    std::uint32_t guest_blob{}; bool heap_declined{},proportional{},virtual_ascii{};
    std::vector<std::pair<std::uint32_t,std::uint32_t>> external_ranges;
};
Config config; Counters stats; bool attempted{}, cold_only{};
struct Pending {bool used{};std::uint32_t event{},desc{},raw{},sp{};std::uint64_t generation{};};
struct Active {bool used{};std::uint32_t event{},desc{},raw{},records{};std::uint64_t generation{};bool translated_choices{};};
void retire(Active &value){if(value.used)at1_ui_text::unbind_external(value.generation);value={};}
std::array<Pending,16> pending{}; std::array<Active,16> active{}; std::uint64_t generation{};
struct Selection {bool used{};std::size_t target{};Active source{};std::uint32_t sp{};};
Selection selected;
constexpr std::uint32_t kLayoutStride=4112;
struct Slot {
    std::uint64_t generation{};std::uint32_t pointer{};bool metric{};
    std::uint16_t d{},h{},v{};Bytes layout;
    std::vector<std::uint32_t> offsets,advances;
};
std::array<Slot,5> slots{};
bool span(std::uint32_t a,std::size_t n){return a>=0x100000 && a<kRamSize && n<=kRamSize-a;}
bool overlap(std::uint32_t a,std::size_t n,std::uint32_t b,std::size_t m){return std::uint64_t(a)<std::uint64_t(b)+m && std::uint64_t(b)<std::uint64_t(a)+n;}
bool equal_guest(std::uint32_t p,const Bytes &b){if(!span(p,b.size()))return false;for(std::size_t i=0;i<b.size();++i)if(ld8(p+std::uint32_t(i))!=b[i])return false;return true;}
constexpr std::uint16_t kKinsoku[] = {0x8141,0x8142,0x8166,0x8168,0x816a,0x816c,0x816e,0x8170,0x8172,0x8174,0x8176,0x8178,0x817a,0x8148,0x8149};
std::size_t control(const Bytes &b,std::size_t p,unsigned version=2) {
    auto token=at1_story_controls::parse(b,p,version);
    require(bool(token),"unsupported geometry/control before measurement");return token.consumed;
}
unsigned preflight(const Bytes &b,unsigned columns,unsigned version=2,unsigned d=352) {
    require(columns>0&&columns<=255,"native columns bound");
    require(!b.empty()&&b.back()==0&&std::find(b.begin(),b.end()-1,0)==b.end()-1,"target NUL contract");
    unsigned glyphs=0,line=0,col=0;
    auto ordinary=[&](std::size_t next){
        ++glyphs;++col;auto pair=next+1<b.size()?unsigned(b[next])*256+b[next+1]:0;
        if(col>=columns&&pair!=0x4352&&std::find(std::begin(kKinsoku),std::end(kKinsoku),pair)==std::end(kKinsoku)){++line;col=0;}
        require(glyphs<=255,"native uint8 glyph capacity 255 exceeded");
        require(line<20,"native line capacity 20 exceeded (index 20)");
    };
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){
            require(i+2<b.size()&&((b[i]>=0x81&&b[i]<=0x9f)||(b[i]>=0xe0&&b[i]<=0xfc))&&b[i+1]>=0x40&&b[i+1]<=0xfc&&b[i+1]!=0x7f,"ordinary native pair");
            i+=2;ordinary(i);
        }else{
            auto token=at1_story_controls::parse(b,i,version);require(bool(token),"unsupported geometry/control before measurement");
            using Kind=at1_story_controls::Kind;
            if(token.kind==Kind::newline){++line;col=0;}
            else if(token.kind==Kind::image){require(d>0,"native image D bound");col+=token.width_fixed/d;} // no immediate wrap
            else if(token.kind==Kind::legacy_ascii)for(unsigned n=0;n<token.ordinary_pairs;++n)ordinary(i+(n+1)*2);
            i+=token.consumed;
        }
        require(line<20,"native line capacity 20 exceeded (index 20)");
    }
    return line;
}
std::vector<Bytes> tokens(const Bytes &b,bool target,unsigned version=2) {
    std::vector<Bytes> out;
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]>=128){require(i+2<b.size(),"source pair bound");i+=2;continue;}
        if(!target){auto at=i;while(i+1<b.size()&&b[i]<128)++i;
            Bytes run(b.begin()+at,b.begin()+i);
            for(std::size_t j=0;j<run.size();){auto n=control(run,j,version);out.emplace_back(run.begin()+j,run.begin()+j+n);j+=n;}
        }else{auto n=control(b,i,version);out.emplace_back(b.begin()+i,b.begin()+i+n);i+=n;}
    }
    return out;
}
void validate_target(Target &c,const Bytes &font) {
    for(std::size_t k=0;k+1<font.size();k+=2)
        require(ascii_index(std::uint16_t(font[k]*256+font[k+1]))<0&&std::uint16_t(font[k]*256+font[k+1])!=kEllipsisPair,"virtual ASCII collision with bound main FontList (including punctuation)");
    c.virtual_ascii=false;
    Bytes original(c.evd.begin()+c.offset,c.evd.begin()+c.offset+c.source_length);
    preflight(c.replacement,13,c.version);
    auto src=tokens(original,false,c.version),dst=tokens(c.replacement,true,c.version);std::size_t j=0;
    for(auto &v:dst){if(j<src.size() && v==src[j])++j;else require(v==Bytes{'C','R'},"protected source controls changed");}
    require(j==src.size(),"protected source controls missing");
    for(std::size_t i=0;i+1<c.replacement.size();){
        if(c.replacement[i]<128){i+=control(c.replacement,i,c.version);continue;}
        std::uint16_t pair=std::uint16_t(c.replacement[i]*256+c.replacement[i+1]);
        bool owned=glyph_index(pair)>=0,found=false;
        c.virtual_ascii=c.virtual_ascii||ascii_index(pair)>=0||pair==kEllipsisPair;
        for(std::size_t k=0;k+1<font.size();k+=2)if(font[k]==c.replacement[i]&&font[k+1]==c.replacement[i+1])found=true;
        require(owned||found,"unsupported target glyph");i+=2;
    }
}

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
unsigned apply_edits(Target &target,const RecordEdits &edits,const Bytes &font) {
    Bytes edited;
    const auto &original=target.replacement;
    auto pair_at=[&](std::size_t at) { return std::uint16_t(original[at]*256+original[at+1]); };
    auto mutable_at=[&](std::size_t at) {
        return at+1<original.size() && original[at]>=0x80 && editable_pair(pair_at(at));
    };
    unsigned part=0, changed=0;
    std::size_t first_changed_line=0;
    auto edit=edits.begin();
    for(std::size_t at=0;at+1<original.size();) {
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
bool descriptor(const Active &p,const Target &c) {
    if(!span(p.desc,0x332)||!equal_guest(p.raw,c.evd)||!span(p.records,c.records.size()*24)||ld32(p.desc)!=c.records.size()||ld32(p.desc+4)!=p.records)return false;
    if(overlap(p.raw,c.evd.size(),p.desc,0x332)||overlap(p.raw,c.evd.size(),p.records,c.records.size()*24)||overlap(p.desc,0x332,p.records,c.records.size()*24))return false;
    for(std::size_t i=0;i<c.records.size();++i){auto &r=c.records[i];auto a=p.records+std::uint32_t(i)*24;
        if(ld16(a)!=std::uint16_t(r.h[0])||ld32(a+4)!=r.h[1]||ld32(a+8)!=r.h[2]||ld32(a+12)!=r.h[3]||ld16(a+16)!=std::uint16_t(r.h[4])||ld8(a+18)!=std::uint8_t(r.h[4]>>16)||ld32(a+20)!=p.raw+r.offset)return false;
    }
    for(int i=0;i<2;++i)if(ld32(p.desc+8+i*4)!=p.raw+c.vm[i])return false;
    if(ld16(p.desc+0x330)!=c.choice_counts.size())return false;
    for(auto &v:c.choices){
        auto expected=p.raw+v.offset;
        if(p.translated_choices&&config.guest_blob)for(const auto &target:config.targets)
            if(target.event==p.event&&target.is_choice()&&target.group()==v.group&&target.option()==v.option)
                expected=config.guest_blob+target.blob_offset;
        if(ld32(p.desc+16+v.group*40+v.option*4)!=expected)return false;
    }
    for(std::size_t g=0;g<c.choice_counts.size();++g)if(ld32(p.desc+16+std::uint32_t(g)*40+c.choice_counts[g]*4)!=0)return false;
    return true;
}
Slot plan_layout(const Target &target,std::uint32_t text) {
    Slot s;s.metric=true;s.d=ld16(text+22);s.h=ld16(text+24);s.v=ld16(text+28);
    require(s.d&&s.h&&ld16(text+26)==0&&(ld32(text+4)&15)==0&&ld16(text+174)==100&&ld16(text+176)==100,"proportional requires positive D/H, left alignment, zero gap and 100% scale");
    const auto width=std::uint64_t(ld8(text+30))*s.d;
    require(width&&width<=65535,"proportional native width bound");
    // Source adaptation ends at measured tokens. Flow itself never reads RAM.
    std::vector<::at1::text_flow::Token> measured;unsigned max_height=s.h;
    const auto &b=target.replacement;
    for(std::size_t i=0;i+1<b.size();){
        if(b[i]<128){
            auto token=at1_story_controls::parse(b,i,target.version);require(bool(token),"unsupported geometry/control before measurement");
            using Kind=at1_story_controls::Kind;
            if(token.kind==Kind::newline){measured.push_back({std::uint32_t(i),token.consumed,0,0,0,0,false,false,true});}
            else if(token.kind==Kind::legacy_ascii){
                // CS30 is TWO original ordinary fallback positions. Keep the
                // four-byte source span in one word; neither position is owned.
                for(unsigned n=0;n<token.ordinary_pairs;++n)
                    measured.push_back({std::uint32_t(i+n*2),2,s.d,s.d,1,1,true,false,false,false,n!=0,n+1<token.ordinary_pairs});
            }else if(token.kind==Kind::image){
                const auto descriptor=token.descriptor;
                require(ld32(0x58dfc8+token.parameter*4)==descriptor&&ld16(descriptor+10)*16u==token.width_fixed&&ld16(descriptor+12)*16u==token.height_fixed,"source-bound native image descriptor drift");
                max_height=std::max(max_height,unsigned(token.height_fixed));
                measured.push_back({std::uint32_t(i),token.consumed,token.width_fixed,token.width_fixed,std::uint32_t(token.width_fixed)/s.d,0,false});
            }else if(token.kind==Kind::spacing){
                measured.push_back({std::uint32_t(i),token.consumed,token.parameter,0,0,0,false});
            }else measured.push_back({std::uint32_t(i),token.consumed,0,0,0,0,false});
            i+=token.consumed;continue;
        }
        auto pair=unsigned(b[i])*256+b[i+1];NativeGlyphMetrics metric{24,24};
        auto owned=glyph_index(std::uint16_t(pair));
        if(owned>=0)metric=config.metrics[owned];
        else if(pair==0x8140&&!target.virtual_ascii)metric=config.blank;
        require(metric.advance>0&&metric.advance<=24&&metric.ink_right>=0&&metric.ink_right<=24,"proportional glyph metric bound");
        auto advance=std::uint32_t(std::uint64_t(metric.advance)*s.d/24);
        auto ink=std::uint32_t((std::uint64_t(metric.ink_right)*s.d+23)/24);
        require(advance>0,"proportional quantized advance is zero");
        const bool space=pair==ascii_pair(0)||pair==0x8140;
        const auto ch=owned<0?char32_t{}:glyph_scalar(owned);
        const bool close=std::find(std::begin(kKinsoku),std::end(kKinsoku),pair)!=std::end(kKinsoku) ||
            (ch && std::u32string_view(U",.!?:;%)]}>").find(ch)!=std::u32string_view::npos);
        constexpr std::uint16_t openings[]={0x8165,0x8167,0x8169,0x816b,0x816d,0x816f,0x8171,0x8173,0x8175,0x8177,0x8179};
        const bool open=std::find(std::begin(openings),std::end(openings),pair)!=std::end(openings) ||
            (ch && std::u32string_view(U"([{<").find(ch)!=std::u32string_view::npos);
        measured.push_back({std::uint32_t(i),2,advance,ink,1,1,true,space,false,space,close,open});i+=2;
    }
    ::at1::text_flow::Layout planned;
    const auto error=::at1::text_flow::plan(b,measured,std::uint32_t(width),planned);
    require(error==::at1::text_flow::Error::none,::at1::text_flow::message(error));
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
            !ld16(text+26)&&!(ld32(text+4)&15)&&ld8(text+30)==255&&ld16(text+174)==100&&ld16(text+176)==100&&ld16(context+60)==100&&c.r[15].w[0]==s.d,
            "published proportional slot geometry/consumer drift; terminate session");
    auto pointer=ld32(context+36);
    require(pointer>=s.pointer,"proportional current pointer underflow");auto offset=pointer-s.pointer;
    auto at=std::lower_bound(s.offsets.begin(),s.offsets.end(),offset);
    require(at!=s.offsets.end()&&*at==offset&&equal_guest(s.pointer,s.layout),"proportional slot generation/token/blob drift; terminate session");
    c.r[15].sd[0]=s.advances[at-s.offsets.begin()];return false;
}
// Final common-balloon presentation owner, AFTER native anchor/smoothing,
// name minimum-height and tail placement, BEFORE list draw/pointer capture.
// Move the complete native composition, never a text-only overlay or viewport.
bool fit_dialogue_balloon(Cpu &c) {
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
            equal_guest(owned.pointer,owned.layout),"published dialogue safe-area binding drift; terminate session");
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
        include(std::int16_t(ld16(rec+4)),std::int16_t(ld16(rec+6)),ld16(resource+10),ld16(resource+12));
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
    return false;
}
void parse_source(Target &c) {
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
    if(c.is_choice()){
        auto found=std::find_if(c.choices.begin(),c.choices.end(),[&](const auto &v){return v.group==c.group()&&v.option==c.option();});
        require(found!=c.choices.end()&&found->offset==c.offset&&found->length==c.source_length,"choice target span identity drift");
    }else{
        require(c.ordinal<c.records.size(),"target ordinal bound");auto &r=c.records[c.ordinal];
        require(r.offset==c.offset && r.length==c.source_length,"target span identity drift");
    }
}
} // namespace

std::uint16_t russian_cp932(char32_t c){int i=russian_index(c);return i<0?0:kRussian[i];}
std::uint16_t translated_ascii_cp932(char32_t c){return c>=0x20&&c<=0x7e?ascii_pair(unsigned(c-0x20)):0;}
std::uint16_t translated_glyph_cp932(char32_t c){return c==U'…'?kEllipsisPair:c>=0x20&&c<=0x7e?translated_ascii_cp932(c):russian_cp932(c);}
char32_t translated_glyph_scalar(std::uint16_t pair){auto i=glyph_index(pair);return i<0?0:glyph_scalar(i);}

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
bool rasterize_russian(char32_t c,Tile &out,std::string &error){return rasterize_russian(c,NativeFontConfig{{},"Arial",400,22,20},out,error);}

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
        const bool v3=std::memcmp(magic.data(),"AT1RU03\0",8)==0;
        require(v3||std::memcmp(magic.data(),"AT1RU02\0",8)==0,"package format");
        require(r.sha()==unhex(kElf)&&r.sha()==unhex(kRpk)&&r.sha()==unhex(kIndex),"package retail binding drift");
        require(!elf.empty() && elf.size()<=(16u<<20),"ELF size bound");
        Bytes elf_bytes(elf.begin(),elf.end());require(hash(elf_bytes.data(),elf_bytes.size())==unhex(kElf),"actual ELF hash drift");
        const auto binding_started=std::chrono::steady_clock::now();
        require(source_hash(rpk)==unhex(kRpk),"actual RPK hash drift");
        std::fprintf(stderr,"[at1-text-bind] rpk_sha256_ms=%llu bytes=%llu reader=%s\n",
            static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-binding_started).count()),
            static_cast<unsigned long long>(rpk.size), rpk.scan ? "sequential" : "positioned");
        Config next;next.mode=mode;next.proportional=font.proportional;auto count=r.u32();require(count<=4096,"target count bound");
        unsigned edited_parts=0,edited_records=0;
        next.font=Bytes(elf_bytes.begin()+0x545ef0,elf_bytes.begin()+0x545ef0+4558);
        for(unsigned ti=0;ti<count;++ti){
            Target t;t.version=v3?3:2;t.event=r.u32();t.ordinal=r.u32();t.offset=r.u32();t.source_length=r.u32();auto len=r.u32(),evdlen=r.u32();auto evdhash=r.sha(),sourcehash=r.sha();
            try {
                require(t.event<=0x7fffffff&&evdlen<=(1u<<20)&&len>0&&len<=4096,"package field bound");
                require(v3||!t.is_choice(),"choice target requires package V3");
                t.evd=r.take(evdlen);t.replacement=r.take(len);parse_source(t);
                require(hash(t.evd.data(),t.evd.size())==evdhash&&hash(t.evd.data()+t.offset,t.source_length)==sourcehash,"source identity hash drift");
                for(auto &old:next.targets)if(t.event==old.event){require(t.ordinal!=old.ordinal,"duplicate target identity");require(t.evd==old.evd,"same resource source drift");}
                std::string name="Event/"+std::to_string(t.event)+".evd";bool found=false;
                for(unsigned i=0;i<2805;++i){std::size_t at=0x2e7d88+i*12;auto ptr=word(elf_bytes,at);require(ptr>=0x100000&&ptr-0xff000<elf_bytes.size(),"ELF index pointer bound");
                    std::size_t off=ptr-0xff000;if(off+name.size()+1>elf_bytes.size()||std::memcmp(elf_bytes.data()+off,name.c_str(),name.size()+1))continue;
                    require(!found,"duplicate source event index");found=true;require(word(elf_bytes,at+8)==t.evd.size(),"RPK event size drift");
                    auto actual=read_source(rpk,std::uint64_t(word(elf_bytes,at+4))*2048,t.evd.size());
                    require(actual==t.evd,"actual RPK EVD source drift");
                }
                require(found,"event number absent from ELF index");validate_target(t,next.font);
                if(auto edit=edits.find(t.id());edit!=edits.end()) {
                    const auto changed=apply_edits(t,edit->second,next.font);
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
    for(auto &v:active)if(v.used){auto &bound=*std::find_if(config.targets.begin(),config.targets.end(),[&](auto &x){return x.event==v.event;});
        protected_spans.push_back({v.desc,0x332});protected_spans.push_back({v.raw,std::uint32_t(bound.evd.size())});protected_spans.push_back({v.records,std::uint32_t(bound.records.size()*24)});}
    std::uint32_t base=0;
    if(!kernel::allocate_text_blob(c,pc,std::uint32_t(config.blob.size()+(config.proportional?5*kLayoutStride:0)),protected_spans,base,error)){
        if(error.find("exhausted")!=std::string::npos||error.find("one attempt")!=std::string::npos)config.heap_declined=true;
        return false;
    }
    require(span(base,config.blob.size())&&(base&15)==0,"checked heap returned invalid blob");
    for(std::size_t i=0;i<config.blob.size();++i)st8(base+std::uint32_t(i),config.blob[i]);
    config.guest_blob=base;return true;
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
    std::span<const std::uint8_t> replacement,std::uint32_t &published,std::string &error){
    published=0;error.clear();const auto slot=c.r[17].w[0];
    if(config.mode!=Mode::present||!config.proportional||!guest_binding(c)||ld32(0x13f2e8)!=0xae300040||
       slot<0xc3fb98||slot>=0xc404f8||(slot-0xc3fb98)%480||c.r[16].w[0]!=slot+244||
       c.r[30].w[0]!=source||!span(c.r[29].w[0],112)||original.empty()||original.size()>234||
       original.back()!=0||!span(source,original.size())||!std::equal(original.begin(),original.end(),g_ram+source)||
       !std::equal(original.begin(),original.end(),g_ram+slot+244)){
        error="UI dialogue copy/slot/source/geometry binding refused";return false;
    }
    Target target;target.version=4;target.evd.assign(original.begin(),original.end());
    target.source_length=std::uint32_t(original.size());target.replacement.assign(replacement.begin(),replacement.end());
    Slot planned;
    try{validate_target(target,config.font);planned=plan_layout(target,slot+64);}
    catch(const std::exception &e){error=e.what();return false;}
    // From this point, never catch a fatal partial allocator execution.
    if(!ensure_external_text_blob(c,0x13f2e8,error))return false;
    require(equal_guest(config.guest_blob,config.blob),"immutable UI dialogue pool drift; cold process restart required");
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

bool observe(Cpu &c,std::uint32_t pc) {
    if(pc==0x13f2e8){const auto slot=c.r[17].w[0];
        if(slot>=0xc3fb98&&slot<0xc404f8&&(slot-0xc3fb98)%480==0)slots[(slot-0xc3fb98)/480]={};}
    if(at1_ui_text::observe(c,pc))return true;
    if(config.targets.empty())return false;
    if(pc==0x1401e0)return fit_dialogue_balloon(c);
    if(pc==0x1321d4||pc==0x132cd8)return metric_advance(c,pc);
    if(pc==0x195d74){
        ++stats.parser_entries;auto desc=c.r[5].w[0],raw=c.r[6].w[0];selected={};
        auto it=std::find_if(config.targets.begin(),config.targets.end(),[&](auto &t){return t.event==c.r[4].w[0];});
        // A parser entry is a new generation even if ALL bytes/addresses match.
        // Unknown resource size: conservatively expire all source associations
        // (published slot pointers remain owned/immutable). Known resources use
        // FULL spans, including cross-aliases; start-address equality is not enough.
        const bool unknown=it==config.targets.end();
        const auto raw_size=unknown?std::size_t(0):it->evd.size();
        auto incoming=[&](std::uint32_t p,std::size_t n){return unknown||overlap(desc,0x332,p,n)||overlap(raw,raw_size,p,n);};
        for(auto &a:active)if(a.used){auto &t=*std::find_if(config.targets.begin(),config.targets.end(),[&](auto &v){return v.event==a.event;});
            if(incoming(a.desc,0x332)||incoming(a.raw,t.evd.size())||incoming(a.records,t.records.size()*24))retire(a);}
        for(auto &p:pending)if(p.used){auto &t=*std::find_if(config.targets.begin(),config.targets.end(),[&](auto &v){return v.event==p.event;});
            if(incoming(p.desc,0x332)||incoming(p.raw,t.evd.size()))p={};}
        if(unknown)return false;
        if(!guest_binding(c)||!span(desc,0x332)||!span(raw,it->evd.size())||c.r[29].w[0]<304){++stats.refusals;return false;}
        for(auto &p:pending)if(!p.used){p={true,it->event,desc,raw,c.r[29].w[0],++generation};return false;}
        ++stats.refusals;return false;
    }
    if(pc==0x196014){
        for(auto &p:pending)if(p.used&&p.desc==c.r[18].w[0]&&p.raw==c.r[16].w[0]&&std::uint64_t(c.r[29].w[0])+304==p.sp){
            auto witness=p;p={};auto &t=*std::find_if(config.targets.begin(),config.targets.end(),[&](auto &v){return v.event==witness.event;});
            Active a{true,witness.event,witness.desc,witness.raw,span(witness.desc,8)?ld32(witness.desc+4):0,witness.generation};
            for(auto &old:active)if(old.used){auto &bound=*std::find_if(config.targets.begin(),config.targets.end(),[&](auto &v){return v.event==old.event;});
                if(overlap(a.records,t.records.size()*24,old.desc,0x332)||overlap(a.records,t.records.size()*24,old.raw,bound.evd.size())||overlap(a.records,t.records.size()*24,old.records,bound.records.size()*24))retire(old);}
            if(!guest_binding(c)||!equal_guest(0x644ef0,config.font)||!descriptor(a,t)){++stats.refusals;return false;}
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
            auto source=std::find_if(config.targets.begin(),config.targets.end(),[&](const auto &t){return t.event==a.event;});
            if(source==config.targets.end()||group>=source->choice_counts.size())return false;
            if(!descriptor(a,*source)){retire(a);++stats.refusals;return false;}
            if(a.translated_choices||!span(a.desc,1111)||ld8(a.desc+1110)!=0)return false;
            std::vector<const Target*> labels;
            for(const auto &t:config.targets)if(t.event==a.event&&t.is_choice()){
                // The native selector owns ordinal/result and original NULLs;
                // translate only its validated text pointers, never its options.
                if(t.group()>=source->choice_counts.size()||t.option()>=source->choice_counts[t.group()])return false;
                labels.push_back(&t);
            }
            if(labels.empty())return false;
            std::string error;if(!ensure_external_text_blob(c,pc,error)){++stats.refusals;return false;}
            require(equal_guest(config.guest_blob,config.blob),"immutable choice text blob drift; cold process restart required");
            if(at1_ui_text::state_requires_cold_boot())for(const auto *t:labels){
                auto original=std::span<const std::uint8_t>(t->evd).subspan(t->offset,t->source_length);
                require(at1_ui_text::bind_external(a.generation,a.raw+t->offset,original,config.guest_blob+t->blob_offset,t->replacement,error),error.c_str());
            }
            for(const auto *t:labels)st32(a.desc+16+t->group()*40+t->option()*4,config.guest_blob+t->blob_offset);
            a.translated_choices=true;stats.substitutions+=labels.size();
            require(descriptor(a,*source),"published source-bound choice pointer drift");
            return false;
        }
        return false;
    }
    if(pc==0x13f444){
        selected={};
        for(auto &a:active)if(a.used)for(std::size_t i=0;i<config.targets.size();++i){auto &t=config.targets[i];
            if(!t.is_choice()&&a.event==t.event&&c.r[4].w[0]==a.records+t.ordinal*24){
                if(guest_binding(c)&&descriptor(a,t)){selected={true,i,a,c.r[29].w[0]};++stats.dialogues;}
                else{retire(a);++stats.refusals;}return false;
            }
        }
        return false;
    }
    if(pc==0x13f2e8){
        auto slot=c.r[17].w[0];
        auto selection=selected;selected={};if(!selection.used||config.mode!=Mode::present)return false;
        auto &t=config.targets[selection.target];
        bool live=std::any_of(active.begin(),active.end(),[&](auto &v){return v.used&&v.desc==selection.source.desc&&v.generation==selection.source.generation;});
        // 13f444 frame32 + setup frame112 (verified generated prologues).
        if(!live||!guest_binding(c)||!descriptor(selection.source,t)||c.r[30].w[0]!=selection.source.raw+t.offset||
           slot<0xc3fb98||slot>=0xc404f8||(slot-0xc3fb98)%480||c.r[16].w[0]!=slot+244||
           !span(c.r[29].w[0],112)||std::uint64_t(c.r[29].w[0])+144!=selection.sp||
           !equal_guest(slot+244,Bytes(t.evd.begin()+t.offset,t.evd.begin()+t.offset+t.source_length))){++stats.refusals;return false;}
        Slot planned;
        try{if(config.proportional)planned=plan_layout(t,slot+64);else preflight(t.replacement,ld8(slot+0x5e),t.version,ld16(slot+86));}catch(const std::exception &e){++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),e.what());return false;}
        if(config.heap_declined)return false;
        if(!config.guest_blob){std::string error;if(!ensure_external_text_blob(c,0x13f2e8,error)){
            ++stats.refusals;std::fprintf(stderr,"[at1-text] %s: %s\n",t.id().c_str(),error.c_str());return false;}}
        require(equal_guest(config.guest_blob,config.blob),"immutable text blob drift; cold process restart required");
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
        c.r[16].sd[0]=pointer;++stats.substitutions;return false;
    }
    if(pc!=0x131440||config.mode!=Mode::present||!config.guest_blob)return false;
    if(!span(c.r[4].w[0],2)||c.r[6].w[0]!=0)return false;
    auto pair=std::uint16_t(ld8(c.r[4].w[0])*256+ld8(c.r[4].w[0]+1));
    auto owned=glyph_index(pair);if(owned<0||(owned>=kRussianCount&&!config.virtual_ascii))return false;
    auto slot=c.r[5].w[0],ra=c.r[31].w[0];
    if(slot>=210||!guest_binding(c)||!equal_guest(0x644ef0,config.font)||ra!=0x1313c4){++stats.refusals;return false;}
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
