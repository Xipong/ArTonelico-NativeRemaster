#pragma once

#include "at1_hse_pose_binding.hpp"
#include "../../engine/include/at1/scene_transport.hpp"
#include "ps2/memory.hpp"
#include <exception>

namespace ps2::at1_hse_pose_cut {
namespace binding = at1_hse_pose_binding;
using Stamp = ::at1::scene_transport::Stamp;
using Group = ::at1::effect_author::Group;
using Opacity = ::at1::hse_source::Opacity;

// Generation must identify this kernel thread incarnation, not a recyclable
// thread index. machine changes at reset/load; handlers cannot acquire a cut.
struct Owner {
    std::uint64_t machine{}, guest{};
    bool handler{};
    bool operator==(const Owner &) const = default;
    explicit operator bool() const noexcept { return machine && guest && !handler; }
};
struct Source {
    Stamp target;
    binding::native::Scene scene;
};
struct Key {
    Stamp target;
    std::uint64_t order;
    Opacity opacity;
};
struct Completed { unsigned axis{}, rotated{}, resumes{}; };
struct Append {
    std::uint32_t address{}, bytes{};
    std::uint64_t original{}, state_only{};
};

// Read/commit are synchronous, non-reentrant and must not change EE state.
// commit (early substitution) is for the existing isolated proof: a true
// result owns the group irrevocably, including across yields. A bus enqueue
// or stage_for_cutover's ready flag cannot satisfy that contract in the game.
// For real producer ordering, defer substitution to capture's DMA handoff.
// The scheduler must keep source inputs valid; this state is not serializable.
struct Feed {
    void *context{};
    std::optional<Source> (*read)(void *, const Cpu &) noexcept{};
    bool (*commit)(void *, const Key &, Group &&) noexcept{};
    void (*complete)(void *, const Key &, Completed) noexcept{};
    const binding::assets::Session *assets{};
    binding::geom::Trig trig{};
    // Deferred admission: every original writer still stores original bytes.
    void (*capture)(void *, const Key &, Owner, Group &&, std::span<const Append>, Completed) noexcept{};
    bool (*observe)(void *, const Key &, const Append &) noexcept{};
};

class Dispatch;
class Session {
    friend class Dispatch;
    struct Part {
        std::uint32_t address;
        std::uint16_t image;
        bool rotated;
    };
    struct Continuation {
        std::uint32_t pc{}, sp{};
        std::uint64_t ra{};
        bool matches(const Cpu &c) const noexcept {
            return pc && pc==(c.pc&~kUnwind) && sp==c.r[29].d[0] && ra==c.r[31].d[0];
        }
    };
    struct Transaction {
        const Cpu *cpu{};
        Owner owner{};
        Key slot{};
        std::uint32_t stack{}, caller{}, actor{};
        Continuation next{};
        Completed proof{};
        std::array<Part,127> parts{};
        unsigned count{}, cursor{};
        std::array<Append,127> appended{};
        unsigned observed{};
        Group group{};
    };
    Feed feed_;
    Transaction tx_{};
    Stamp last_target_{};
    std::uint64_t last_order_{};
    const Cpu *cpu_{};
    Owner owner_{};
    bool active_{}; // authorized current dispatch slice of tx_

    static constexpr std::uint32_t writer=0xae0000-5696;
    static constexpr std::uint64_t axis_header=0x60bb400000008001ull, axis_regs=0xffffffffff434316ull;
    static constexpr std::uint64_t quad_header=0xa0ba400000008001ull, quad_regs=0xffffff4343434316ull;
    static constexpr std::uint32_t leaf_stack=144;
    static bool matches_code() noexcept {
        return ld64(0xa76df0)==axis_header && ld64(0xa76df8)==quad_header && ld64(0xa76e00)==quad_regs;
    }
    static constexpr std::uint64_t no_kick(std::uint64_t regs,unsigned count) noexcept {
        for (unsigned i=0;i<count;++i) if (((regs>>(4*i))&15)==4) regs|=std::uint64_t{8}<<(4*i);
        return regs; // XYZF3 still updates the original vertex assembler
    }
    bool in_frame(const Cpu &c) const noexcept {
        // Different guest/nested frames must never inherit another's cut.
        return tx_.cpu==&c && cpu_==&c && owner_==tx_.owner && c.r[29].d[0]==tx_.stack;
    }
    void abandon() noexcept { tx_={}; active_=false; }
    void require_frame(const Cpu &c) const noexcept {
        // Post-commit drift is an invariant failure, not permission for a
        // duplicate native + legacy draw. Pre-commit refusals are ordinary.
        if (!active_ || c.r[18].d[0]!=tx_.actor || ld64(tx_.stack+120)!=tx_.caller) std::terminate();
    }

public:
    explicit Session(Feed feed) noexcept : feed_(feed) {}
    Session(const Session &)=delete;
    Session &operator=(const Session &)=delete;
    bool pending() const noexcept { return tx_.cpu!=nullptr; }
    void cancel_capture() noexcept { if (feed_.capture) abandon(); }
    Owner capture_owner(const Cpu &cpu) const noexcept {
        return feed_.capture && cpu_==&cpu ? owner_ : Owner{};
    }

    void begin(const Cpu &c) noexcept {
        if (pending() || cpu_!=&c || !owner_ || !feed_.read || (!feed_.commit && !feed_.capture) || !feed_.assets || !matches_code()) return;
        const auto source=feed_.read(feed_.context,c);
        if (!source || !source->target ||
            (source->target==last_target_ && source->scene.draw_order<=last_order_)) return;
        auto input=binding::bind_entry(c,{PS2_RAM,kRamSize},source->scene,*feed_.assets,feed_.trig);
        if (!input.value) return;
        auto &value=*input.value;
        Transaction candidate{};
        candidate.cpu=&c;
        candidate.owner=owner_;
        candidate.slot={source->target,value.draw_order,value.opacity};
        candidate.stack=c.r[29].w[0]-leaf_stack;
        candidate.caller=value.caller;
        candidate.actor=value.actor;
        const auto table=ld32(value.actor+8);
        const auto payload=ld32(table+20u*value.animation+4)-12;
        const auto turn=static_cast<std::int16_t>(ld16(value.actor+132));
        for (const auto &part:value.pose.parts) {
            const auto turn_in_circle=(part.rotation+turn)%4096;
            candidate.parts[candidate.count++]={payload+part.offset,part.image,turn_in_circle!=0 && turn_in_circle!=4095};
        }
        if (feed_.capture) candidate.group=std::move(value.group);
        else if (!feed_.commit(feed_.context,candidate.slot,std::move(value.group))) return;
        tx_=std::move(candidate);
        last_target_=tx_.slot.target;
        last_order_=tx_.slot.order;
        active_=true;
    }

    [[nodiscard]] std::uint64_t regs(const Cpu &c,std::uint64_t original,bool rotated) noexcept {
        if (!in_frame(c)) return original;
        if (feed_.capture && (!active_ || c.r[18].d[0]!=tx_.actor || ld64(tx_.stack+120)!=tx_.caller ||
            tx_.cursor!=tx_.observed)) { abandon(); return original; }
        require_frame(c);
        if (tx_.cursor>=tx_.count) {
            if (feed_.capture) { abandon(); return original; }
            std::terminate();
        }
        const auto &part=tx_.parts[tx_.cursor];
        const auto at=c.r[13].d[0];
        const auto bytes=rotated?176u:112u;
        if (part.rotated!=rotated || c.r[19].d[0]!=part.address || c.r[rotated?17:22].d[0]!=part.image ||
            !at || (at&15) || at>kRamSize-bytes || ld32(writer)!=at+bytes ||
            ld64(static_cast<std::uint32_t>(at))!=(rotated?quad_header:axis_header) || original!=(rotated?quad_regs:axis_regs)) {
            if (feed_.capture) { abandon(); return original; }
            std::terminate();
        }
        const auto state_only=no_kick(original,rotated?10:6);
        if (feed_.capture) tx_.appended[tx_.cursor]={static_cast<std::uint32_t>(at),bytes,original,state_only};
        ++tx_.cursor;
        ++(rotated ? tx_.proof.rotated : tx_.proof.axis);
        return feed_.capture ? original : state_only;
    }

    // Immediately after all stores for this part and before the loop yield.
    void appended(const Cpu &c) noexcept {
        if (!feed_.capture || !in_frame(c) || tx_.cursor==tx_.observed) return;
        const auto part=tx_.appended[tx_.observed];
        if (!active_ || tx_.cursor!=tx_.observed+1 || ld64(part.address+8)!=part.original ||
            (feed_.observe && !feed_.observe(feed_.context,tx_.slot,part))) { abandon(); return; }
        ++tx_.observed;
    }

    // At 0x126ee4, after the last style restore and before restoring $s2.
    void finish(const Cpu &c) noexcept {
        if (!in_frame(c)) return;
        if (feed_.capture) {
            if (active_ && c.r[18].d[0]==tx_.actor && ld64(tx_.stack+120)==tx_.caller &&
                tx_.cursor==tx_.count && tx_.observed==tx_.count)
                feed_.capture(feed_.context,tx_.slot,tx_.owner,std::move(tx_.group),
                    std::span(tx_.appended).first(tx_.count),tx_.proof);
            abandon();
            return;
        }
        require_frame(c);
        if (tx_.cursor!=tx_.count) std::terminate();
        const auto slot=tx_.slot;
        const auto proof=tx_.proof;
        tx_={};
        active_=false;
        if (feed_.complete) feed_.complete(feed_.context,slot,proof);
    }
};

inline thread_local Session *dispatch_session{};

// The EE owner uses one scope around each actual top-level dispatch, including
// the first. Store the original resulting PC/SP/full RA before interrupts or
// another guest may edit the shared Cpu. Nested/handler scopes stay legacy.
class Dispatch {
    Session *previous_=dispatch_session;
    Session *session_{};
public:
    Dispatch(Session &session,const Cpu &c,Owner owner) noexcept {
        dispatch_session=nullptr;
        if (session.pending() && session.feed_.capture &&
            (previous_ || !owner || owner!=session.tx_.owner || !session.tx_.next.matches(c)))
            session.abandon(); // anything other than an exact resumed slice can alter source inputs
        if (!owner || previous_ || session.cpu_) return;
        session_=&session;
        dispatch_session=session_;
        auto &s=*session_;
        s.cpu_=&c; s.owner_=owner;
        s.active_=s.tx_.cpu==&c && s.tx_.owner==owner && s.tx_.next.matches(c);
        if (s.active_) ++s.tx_.proof.resumes;
    }
    ~Dispatch() {
        if (session_) {
            auto &s=*session_;
            if (s.pending() && s.active_) {
                const auto &c=*s.cpu_;
                s.tx_.next={c.pc&~kUnwind,c.r[29].w[0],c.r[31].d[0]};
                // A caller return without the completion hook cannot become
                // a new active receipt or silently fall back to legacy.
                if (!s.tx_.next.pc || c.r[29].d[0]>kRamSize || s.tx_.next.sp>s.tx_.stack || s.tx_.next.pc==s.tx_.caller) {
                    if (s.feed_.capture) s.abandon();
                    else std::terminate();
                }
            }
            s.active_=false; s.cpu_=nullptr; s.owner_={};
        }
        dispatch_session=previous_;
    }
    Dispatch(const Dispatch &)=delete;
    Dispatch &operator=(const Dispatch &)=delete;
};

inline void entry(const Cpu &c) noexcept { if (dispatch_session) dispatch_session->begin(c); }
inline void completion(const Cpu &c) noexcept { if (dispatch_session) dispatch_session->finish(c); }
inline void appended(const Cpu &c) noexcept { if (dispatch_session) dispatch_session->appended(c); }
[[nodiscard]] inline std::uint64_t regs(const Cpu &c,std::uint64_t raw,bool rotated) noexcept {
    return dispatch_session ? dispatch_session->regs(c,raw,rotated) : raw;
}
} // namespace ps2::at1_hse_pose_cut
