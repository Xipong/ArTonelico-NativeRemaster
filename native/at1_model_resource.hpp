#pragma once
#include "at1_model_sha256.hpp"
#include <cstring>
#include <optional>
#include <string_view>

// EE-thread-only diagnostic resource lifetime. No production source hooks yet;
// an extent receipt is not callback/DMA ownership, occlusion or input admission.
namespace at1::model_resource {
enum class Asset : std::uint8_t { red, green, blue, purple };
struct OriginalIdentity {
    static std::optional<Asset> identify(std::span<const std::uint8_t> bytes) noexcept {
        if(bytes.size()!=17456)return {};
        constexpr std::array<std::string_view,4> hashes{
            "ff2401197869a0ea5da04d67e64df4a3cbddbd8bc866648c7964eb7552910fd2",
            "140ed5f8ad9055136536ed7f3e7087804d0d1ce44f051ec733edc64e07930f1c",
            "05d033974aba0192d0529a5fc818c1eacda2de30b716d55638e6eef5a705ab71",
            "2aa0f4fee30fa2079b7fd559a8f3041447ebfa1de2583de4fd6c1673760970ef"};
        const auto actual=detail::sha256(bytes);
        constexpr auto nibble=[](char c){return unsigned(c<='9'?c-'0':c-'a'+10);};
        for(unsigned i=0;i<hashes.size();++i){bool match=true;for(unsigned j=0;j<32;++j)
            if(actual[j]!=(nibble(hashes[i][2*j])*16+nibble(hashes[i][2*j+1])))match=false;
            if(match)return static_cast<Asset>(i);}
        return {};
    }
};
struct Epoch {std::uint32_t owner{};std::uint64_t lifetime{};bool operator==(const Epoch&)const=default;};
struct Token {std::uint32_t object{};std::uint64_t generation{};bool operator==(const Token&)const=default;};
struct Extent {Token token{};std::uint32_t base{},size{};Asset asset{};};
namespace detail {
template<class Identity> class BasicLedger {
public:
    bool bind(Epoch epoch) noexcept {
        clear();epoch_={};
        if(!epoch.lifetime || epoch.owner<16 || epoch.owner>(32u<<20)-73584)return false;
        epoch_=epoch;return true;
    }
    std::optional<Token> begin(std::uint32_t object) noexcept {
        auto*s=slot(object);if(!s)return {};
        *s={};if(serial_==UINT64_MAX)return {};
        s->extent.token={object,++serial_};s->stage=Stage::constructing;
        return s->extent.token;
    }
    bool loaded(Token t,std::uint32_t base,std::uint32_t size,std::span<const std::uint8_t> ram) noexcept {
        auto*s=matching(t);if(!s)return false;
        if(s->stage!=Stage::constructing || !range(ram,base,size) || size>1048576 || size<32){*s={};return false;}
        // A model must not alias its owning object's fields or another tracked
        // allocation; sharing/reuse needs a different proven ownership contract.
        if(overlap(base,size,epoch_.owner,73584u)){*s={};return false;}
        for(const auto&other:slots_)if(&other!=s && other.stage!=Stage::empty && other.extent.size &&
            overlap(base,size,other.extent.base,other.extent.size)){*s={};return false;}
        const auto asset=Identity::identify(ram.subspan(base,size));
        if(!asset){*s={};return false;}
        s->extent.base=base;s->extent.size=size;s->extent.asset=*asset;s->stage=Stage::loaded;return true;
    }
    bool ready(Token t,std::span<const std::uint8_t> ram) noexcept {
        auto*s=matching(t);if(!s)return false;
        if(s->stage!=Stage::loaded || !live_fields(s->extent,ram)){*s={};return false;}
        s->stage=Stage::ready;return true;
    }
    std::optional<Extent> lookup(std::uint32_t object,Epoch current,std::span<const std::uint8_t> ram) const noexcept {
        const auto*s=slot(object);
        if(!(current==epoch_) || !s || s->stage!=Stage::ready || !live_fields(s->extent,ram))return {};
        return s->extent;
    }
    // Diagnostic authenticated load provenance, not a ready resource receipt.
    std::optional<Extent> constructing(Token t,Epoch current)const noexcept {
        const auto*s=slot(t.object);if(current!=epoch_||!s||s->stage!=Stage::loaded||s->extent.token!=t)return {};return s->extent;
    }
    void retire(std::uint32_t object) noexcept {if(auto*s=slot(object))*s={};}
    void freed(std::uint32_t base) noexcept {
        // Before loader completion the extent is unknown. Any observed free
        // revokes that pending token rather than guessing allocation ownership.
        for(auto&s:slots_)if(s.stage==Stage::constructing ||
            (s.stage!=Stage::empty && s.extent.size && base>=s.extent.base && base-s.extent.base<s.extent.size))s={};
    }
    void clear() noexcept {for(auto&s:slots_)s={};epoch_={};} // Never rewind generation.
private:
    enum class Stage {empty,constructing,loaded,ready};
    struct Slot {Extent extent{};Stage stage=Stage::empty;};
    static bool range(std::span<const std::uint8_t> ram,std::uint32_t a,std::uint32_t n) noexcept{return ram.size()==(32u<<20)&&a>=16&&a<=ram.size()&&n<=ram.size()-a;}
    static std::uint32_t word(std::span<const std::uint8_t> ram,std::uint32_t a) noexcept{std::uint32_t v{};if(range(ram,a,4))std::memcpy(&v,ram.data()+a,4);return v;}
    static bool overlap(std::uint32_t a,std::uint32_t n,std::uint32_t b,std::uint32_t m) noexcept{return std::uint64_t(a)<std::uint64_t(b)+m&&std::uint64_t(b)<std::uint64_t(a)+n;}
    static bool live_fields(const Extent&e,std::span<const std::uint8_t> ram) noexcept {
        const auto o=e.token.object,root=word(ram,o);
        return range(ram,o,608)&&range(ram,e.base,e.size)&&word(ram,o+76)==e.base&&word(ram,o+88)==1&&word(ram,o+596)!=0&&
               !(root&15)&&root>=e.base&&std::uint64_t(root)+32<=std::uint64_t(e.base)+e.size;
    }
    const Slot*slot(std::uint32_t object)const noexcept{
        if(!epoch_.lifetime)return nullptr;const auto first=epoch_.owner+70880u;
        if(object<first || (object-first)%608 || (object-first)/608>=4)return nullptr;
        return &slots_[(object-first)/608];
    }
    Slot*slot(std::uint32_t object)noexcept{return const_cast<Slot*>(static_cast<const BasicLedger*>(this)->slot(object));}
    Slot*matching(Token t)noexcept{auto*s=slot(t.object);return s&&t.generation&&s->extent.token==t?s:nullptr;}
    std::array<Slot,4> slots_{};Epoch epoch_{};std::uint64_t serial_{};
};
}
using Ledger=detail::BasicLedger<OriginalIdentity>;
}

