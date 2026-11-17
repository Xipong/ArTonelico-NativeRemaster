#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

// Dormant source-ownership transport. No production source currently arms it.
// A manifest is NOT an ownership proof: only a reviewed source seam that proved
// exclusive job ownership may call prepare(). Never infer ownership from TADR.
namespace at1::model_transport {
constexpr std::size_t max_tags = 256;
constexpr std::uint32_t max_vertices = 4096;
struct Scope {
    std::uint64_t serial{}, frame{}, owner{}, lifetime{}, preview{}, tadr{};
    bool operator==(const Scope&) const = default;
};
struct Tag {
    std::uint32_t address{};
    std::array<std::uint32_t,4> words{};
    bool operator==(const Tag&) const = default;
};
enum class Kind : std::uint32_t { begin=1, end=2, cancel=3 };
struct Marker { Scope scope{}; Kind kind{}; std::uint32_t reserved{}; };
static_assert(sizeof(Marker)==56 && std::is_trivially_copyable_v<Marker>);
inline bool valid_scope(const Scope& s) noexcept {
    return s.serial && s.frame && s.owner && s.lifetime && s.preview &&
           s.tadr >= 16 && s.tadr < (32u<<20) && !(s.tadr&15);
}

// EE/DMAC-thread only. Survives pause/resume; the caller finishes it ONLY at
// actual DMA completion, after the existing VIF-idle/flush message was queued.
class Sender {
public:
    bool prepare(Scope scope, std::span<const Tag> tags, bool exclusive_jobs_proven) noexcept {
        if (armed_ || running_ || !exclusive_jobs_proven || tags.empty() || tags.size()>max_tags || serial_==UINT64_MAX) return false;
        scope.serial=serial_+1;
        if (!valid_scope(scope) || tags.front().address!=scope.tadr) return false;
        for (const auto& t:tags) {
            if (t.address<16 || t.address>(32u<<20)-16 || (t.address&15) || (t.words[1]&0x80000000u)) return false;
        }
        ++serial_; scope_=scope; count_=tags.size(); cursor_=0;
        for(std::size_t i=0;i<count_;++i) tags_[i]=tags[i];
        armed_=true; return true;
    }
    std::optional<Marker> start(std::uint32_t tadr,std::uint32_t chcr,bool mfifo) noexcept {
        if(running_) return cancel();
        if(!armed_) return {};
        armed_=false;
        if(mfifo || chcr!=0x145 || tadr!=scope_.tadr) { clear(); return {}; }
        running_=true; return Marker{scope_,Kind::begin};
    }
    std::optional<Marker> tag(const Tag& value) noexcept {
        if(!running_) return {};
        if(cursor_==count_ || !(tags_[cursor_]==value)) return cancel();
        ++cursor_; return {};
    }
    std::optional<Marker> finish() noexcept {
        if(!running_) { clear(); return {}; }
        const Marker m{scope_,cursor_==count_?Kind::end:Kind::cancel};
        clear(); return m;
    }
    std::optional<Marker> cancel() noexcept {
        std::optional<Marker> m;
        if(running_) m=Marker{scope_,Kind::cancel};
        clear(); return m;
    }
    bool pending() const noexcept { return armed_ || running_; }
    bool running() const noexcept { return running_; }
private:
    void clear() noexcept { armed_=running_=false; count_=cursor_=0; scope_={}; }
    std::array<Tag,max_tags> tags_{};
    Scope scope_{};
    std::uint64_t serial_{};
    std::size_t count_{},cursor_{};
    bool armed_{},running_{};
};

struct Receipt { Scope scope{}; std::uint32_t vertices{}; };
// Render-thread only, diagnostic receipt, NOT pointer/occlusion admission.
// Carryover primitive vertices and foreign PATH draws poison the whole scope.
class Receiver {
public:
    void marker(const Marker& m,unsigned carried_vertices) noexcept {
        receipt_.reset();
        if(m.reserved || !valid_scope(m.scope)) { reset(); return; }
        if(m.kind==Kind::begin) {
            const bool nested=active_;
            active_=false;
            if(m.scope.serial<=last_serial_ || m.scope.frame<=presented_) return;
            last_serial_=m.scope.serial;
            scope_=m.scope; vertices_=0; path_=0;
            active_=true; poisoned_=nested || carried_vertices!=0;
            return;
        }
        if(!active_ || !(scope_==m.scope)) { reset(); return; }
        if(m.kind==Kind::end && !poisoned_ && !carried_vertices && vertices_) receipt_=Receipt{scope_,vertices_};
        active_=false; poisoned_=false; scope_={}; vertices_=0;
    }
    void packet(unsigned path) noexcept { path_=path; if(active_ && path!=1) poisoned_=true; }
    void primitive(unsigned vertices) noexcept {
        if(!active_) return;
        if(path_!=1 || !vertices || vertices>3 || vertices_>max_vertices-vertices) { poisoned_=true; return; }
        vertices_+=vertices;
    }
    void present(std::uint64_t frame) noexcept { if(frame>presented_) presented_=frame; poison(); }
    void poison() noexcept { if(active_) poisoned_=true; receipt_.reset(); }
    void reset() noexcept { active_=poisoned_=false; scope_={}; vertices_=0; path_=0; receipt_.reset(); }
    bool active() const noexcept { return active_; }
    const std::optional<Receipt>& receipt() const noexcept { return receipt_; }
private:
    Scope scope_{};
    std::uint64_t last_serial_{},presented_{};
    std::uint32_t vertices_{},path_{};
    bool active_{},poisoned_{};
    std::optional<Receipt> receipt_{};
};
// These objects have disjoint thread ownership. No receipt is read from EE.
inline Sender sender;
inline Receiver receiver;
}
