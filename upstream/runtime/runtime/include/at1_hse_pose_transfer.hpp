#pragma once

#include "at1_hse_pose_cut.hpp"

namespace ps2::at1_hse_pose_transfer {
namespace cut = at1_hse_pose_cut;
namespace scene = ::at1::scene_transport;

// Issued by the scene owner for an exact writable color+depth attachment.
// Neither coordinate chart, guest frame number nor framebuffer address is an ID.
struct Target {
    scene::Stamp stamp{};
    std::uint64_t color{}, depth{}, writes{};
    explicit operator bool() const noexcept { return stamp && color && depth && writes; }
    bool operator==(const Target &) const = default;
};
struct Position {
    Target target{};
    cut::Owner owner{};
    std::uint64_t invocation{}, transfer{};
    std::uint32_t bank{}, prefix{}, extent{};
    explicit operator bool() const noexcept {
        return target && owner && invocation && transfer && bank && extent && prefix<extent;
    }
    bool operator==(const Position &) const = default;
};

// The envelope is routed with its actual normal DMA handoff. The relay may
// revoke eligibility (e.g. its own held work), but must still deliver the
// original bytes at that same handoff. The author and renderer never read
// each other's writable memory.
struct Marker {
    scene::Ticket ticket{};
    Position position{};
};
static_assert(std::is_trivially_copyable_v<Marker>);

struct Flush {
    cut::Owner owner{};
    std::uint64_t sequence{};
    std::uint32_t bank{};
};

// Bound to the ordinary bank rollover and end-of-draw DMA-send call sites.
// A generic DMA address match, or a later flush of a reused bank, cannot
// acquire this witness. Deferred calls across this syscall stay original.
class FlushSite {
    inline static thread_local FlushSite *current_{};
    inline static thread_local std::uint64_t sequence_{};
    FlushSite *prior_=current_;
    Flush token_{};
    std::size_t extent_{};
public:
    explicit FlushSite(const Cpu &cpu) noexcept {
        current_=this;
        constexpr std::uint32_t writer=0xae0000-5696;
        const auto ra=cpu.r[31].d[0];
        if (!cut::dispatch_session || prior_ || sequence_==UINT64_MAX ||
            cpu.r[16].d[0]!=writer || (ra!=0x1069ccu && ra!=0x106a90u)) return;
        const auto owner=cut::dispatch_session->capture_owner(cpu);
        const auto bank=cpu.r[5].w[0];
        const auto qwc=cpu.r[6].w[0];
        if (!owner || cpu.r[5].d[0]!=bank || cpu.r[6].d[0]!=qwc ||
            !bank || (bank&15u) || !qwc || qwc>512 || bank>=kRamSize || 16*qwc>kRamSize-bank ||
            ld32(writer+4)!=bank || ld32(writer)!=bank+16*qwc) return;
        token_={owner,++sequence_,bank}; extent_=16*qwc;
    }
    ~FlushSite() { current_=prior_; }
    FlushSite(const FlushSite &)=delete;
    FlushSite &operator=(const FlushSite &)=delete;

    static Flush take(std::uint32_t bank,std::size_t extent,bool normal) noexcept {
        if (!current_) return {};
        const auto token=std::exchange(current_->token_,{});
        return normal && bank==token.bank && extent==current_->extent_ ? token : Flush{};
    }
};

class Feed {
public:
    static constexpr std::size_t max_bytes=8192;
    using ReadTarget = std::optional<cut::Source> (*)(void *, const Cpu &) noexcept;

private:
    void *context_{};
    ReadTarget read_{};
    Target target_{};
    scene::Stamp stamp_{};
    cut::Key key_{};
    cut::Owner owner_{};
    cut::Group group_;
    std::uint32_t first_{}, last_{};
    std::array<cut::Append,127> appends_{};
    std::array<std::uint8_t,max_bytes> originals_{};
    unsigned count_{};
    bool complete_{};
    std::uint64_t observed_order_{};
    std::uint64_t observed_flush_{};

    static auto read(void *p,const Cpu &cpu) noexcept -> std::optional<cut::Source> {
        auto &f=*static_cast<Feed *>(p);
        if (!f.stamp_ || !f.read_) return {};
        auto source=f.read_(f.context_,cpu);
        if (!source || source->target!=f.stamp_ || !source->scene.draw_order) return {};
        return source;
    }
    static bool observe(void *p,const cut::Key &key,const cut::Append &a) noexcept {
        auto &f=*static_cast<Feed *>(p);
        // No sorting or filling gaps: this class is one uninterrupted run
        // of complete producer appends, all emitted in a single transfer.
        if (f.observed_order_!=key.order) {
            f.clear();
            f.observed_order_=key.order;
        }
        const auto first=f.first_ ? f.first_ : a.address;
        const auto end=std::uint64_t(a.address)+a.bytes;
        if (key.target!=f.stamp_ || (f.count_ && a.address!=f.last_) ||
            f.count_>=f.appends_.size() || a.address<first || end-first>max_bytes) {
            f.clear();
            return false;
        }
        f.first_=first;
        f.last_=static_cast<std::uint32_t>(end);
        f.appends_[f.count_++]=a;
        std::memcpy(f.originals_.data()+a.address-first,PS2_RAM+a.address,a.bytes);
        return true;
    }
    static void capture(void *p,const cut::Key &key,cut::Owner owner,cut::Group &&group,
                        std::span<const cut::Append> parts,cut::Completed proof) noexcept {
        auto &f=*static_cast<Feed *>(p);
        if (!f.count_ || f.count_!=parts.size() || proof.axis+proof.rotated!=parts.size() ||
            group.passes.size()!=parts.size() || key.target!=f.stamp_) {
            f.clear();
            return;
        }
        f.key_=key;
        f.owner_=owner;
        f.group_=std::move(group);
        f.complete_=true;
    }
    cut::Session session_;

    void clear() noexcept {
        group_={}; key_={}; owner_={}; first_=last_=count_=0; complete_=false; observed_order_=0;
    }

public:
    Feed(void *context, ReadTarget read_target, const cut::binding::assets::Session &assets,
         cut::binding::geom::Trig trig={}) noexcept
        : context_(context), read_(read_target), session_({this,read,nullptr,nullptr,&assets,trig,capture,observe}) {}

    // A producer may run through several authenticated EE dispatches with
    // the same target. A resize, a different target or an aborted handoff
    // revokes provisional data before any original byte can be retired.
    void target(Target value) noexcept {
        if (value!=target_) cancel();
        target_=value;
        stamp_=value.stamp;
    }
    void shadow_stamp(scene::Stamp stamp) noexcept {
        if (stamp!=stamp_) cancel();
        target_={};
        stamp_=stamp;
    }
    cut::Session &session() noexcept { return session_; }
    void cancel() noexcept { clear(); session_.cancel_capture(); }

    // Called for stores bypassing this writer as well as ordinary EE stores.
    // Provenance is not byte equality: a same-bytes rewrite is a new owner.
    void wrote(std::uint32_t address,std::size_t length) noexcept {
        if (count_ && length && address<last_ && std::uint64_t(address)+length>first_) cancel();
    }

    // Only the authenticated normal flush may call this, before its payload
    // is published. A split transfer, older incarnation, target/layout change
    // or interleaved bank owner is terminal. The original handoff stays intact.
    // Post must copy both byte spans and the marker before returning true;
    // false means it published neither the order marker nor any bytes.
private:
    bool certify(Flush flush,std::span<const std::uint8_t> original) noexcept {
        const auto new_flush=flush.sequence>observed_flush_;
        if (new_flush) observed_flush_=flush.sequence;
        const auto end=std::uint64_t(flush.bank)+original.size();
        if (!new_flush || !complete_ || !stamp_ || flush.owner!=owner_ || !flush.bank || (flush.bank&15u) ||
            original.size()>max_bytes || (original.size()&15u) || end>kRamSize ||
            first_<flush.bank || last_>end ||
            std::memcmp(original.data()+first_-flush.bank,originals_.data(),last_-first_)) {
            cancel();
            return false;
        }
        return true;
    }

public:
    // No alternate legacy bytes are made on this route. The acknowledged
    // position identifies author order; it does not certify main-scene writes.
    template<class Post>
    bool handoff_shadow(Flush flush,std::span<const std::uint8_t> original,Post &&post) noexcept {
        if (target_ || !certify(flush,original)) return false;
        const auto recorded=post(stamp_,key_.order,flush.sequence,first_-flush.bank,last_-first_,std::move(group_));
        cancel();
        return recorded;
    }
    template<std::size_t N,class Post>
    [[nodiscard]] bool handoff(Flush flush,std::span<const std::uint8_t> original,
                               scene::WorkPool<N> &pool,Post &&post) noexcept {
        if (!target_ || !certify(flush,original)) return false;
        const Position pos{target_,owner_,key_.order,flush.sequence,flush.bank,first_-flush.bank,
                           static_cast<std::uint32_t>(original.size())};
        // Build the alternative only from exact, witnessed source operands.
        // This does not decode commands, nor change the original guest bank.
        std::array<std::uint8_t,max_bytes> state;
        std::memcpy(state.data(),original.data(),original.size());
        for (const auto &a:std::span(appends_).first(count_))
            std::memcpy(state.data()+a.address-pos.bank+8,&a.state_only,sizeof a.state_only);
        const auto status=pool.try_publish(pos.target.stamp,std::move(group_),[&](const scene::Ticket &t) noexcept {
            return post(Marker{t,pos},original,std::span<const std::uint8_t>(state).first(original.size()));
        });
        cancel();
        return status==scene::Publish::queued;
    }
};

// The owner reports the actual position *after* recording the original
// prefix. It must establish that this prefix ended at a PATH boundary and
// that the current render target is authoritative for this write. Merely
// observing a queue admission, matching Stamp, or non-null attachment fails.
// The delivery functions consume ordered immutable bytes synchronously.
// Native may refuse only before appending anything to the target.
template<std::size_t N,class Prefix,class At,class Native,class Legacy>
bool receive(scene::WorkPool<N> &pool,Marker marker,std::span<const std::uint8_t> original,
             std::span<const std::uint8_t> state,Prefix &&prefix,At &&at,
             Native &&native,Legacy &&legacy) {
    const auto &pos=marker.position;
    if (!pos || pos.extent!=original.size() || original.size()!=state.size() ||
        original.size()>Feed::max_bytes || (pos.prefix&15u) || (pos.extent&15u)) {
        (void)pool.consume(marker.ticket,{},[](const auto &) noexcept {});
        legacy(original);
        return false;
    }
    prefix(original.first(pos.prefix));
    const auto current=at();
    bool admitted=false;
    (void)pool.consume(marker.ticket,current==pos ? current.target.stamp : scene::Stamp{},[&](const scene::Work &work) {
        admitted=native(current.target,work.group);
    });
    legacy((admitted ? state : original).subspan(pos.prefix));
    return admitted;
}
} // namespace ps2::at1_hse_pose_transfer
