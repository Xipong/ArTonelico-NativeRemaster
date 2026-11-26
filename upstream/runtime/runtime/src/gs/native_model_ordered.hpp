#pragma once

#include "at1_native_model_direct.hpp"
#include "at1_model_snapshot.hpp"
#include "../../../engine/include/at1/scene_transport.hpp"

namespace ps2::gs::native_model_ordered {
namespace transport=::at1::scene_transport;
namespace source=::ps2::at1_native_model_direct;
using Tag=::at1::model_transport::Tag;
using Snapshot=::at1::model_transport::Snapshot;
constexpr std::size_t capacity=32, max_bytes=128u<<10, max_packets=256;
inline transport::WorkPool<capacity,source::Draw> pending;
enum class Kind : std::uint32_t { begin=1,end=2,cancel=3 };
struct Marker {
    transport::Ticket ticket;
    Kind kind{};
    std::uint32_t blocked{};
};
static_assert(std::is_trivially_copyable_v<Marker>);
inline bool same(transport::Ticket a,transport::Ticket b) noexcept {
    return a.serial==b.serial && a.slot==b.slot;
}
inline void discard(transport::Ticket ticket) noexcept {
    (void)pending.consume(ticket,{},[](const auto &) noexcept {});
}

// EE source author and DMAC share a thread. Register the completed uncached
// Shape CALL, never an address guessed by the transport. Its immutable native
// work enters the bus only when channel 1 executes this exact outer CALL.
class Sender {
    struct Bound {
        Tag outer;
        std::unique_ptr<Snapshot> chain;
        source::Draw draw;
        transport::Stamp stamp;
        std::uint64_t owner{};
    };
    std::array<std::optional<Bound>,capacity> bound_;
    std::optional<Bound> running_;
    transport::Ticket ticket_{};
    std::size_t cursor_{},remaining_{},offset_{};
public:
    bool bind(Tag outer,std::unique_ptr<Snapshot> chain,source::Draw &&draw,
              transport::Stamp stamp,std::uint64_t owner) noexcept {
        if (!stamp || !owner || !chain || !chain->valid() || !chain->count() || draw.vertices.empty() ||
            outer.words[0]!=0x50000000 || outer.words[2] || outer.words[3] ||
            outer.words[1]!=chain->tag(0).address) return false;
        for (auto &b:bound_) if (b && (b->stamp!=stamp || b->outer.address==outer.address)) b.reset();
        for (auto &b:bound_) if (!b) {
            b.emplace(Bound{outer,std::move(chain),std::move(draw),stamp,owner});
            return true;
        }
        return false;
    }
    void forget(std::uint64_t owner) noexcept {
        for (auto &b:bound_) if (b && b->owner==owner) b.reset();
    }
    template<class Post>
    std::optional<Marker> tag(Tag actual,std::uint32_t chcr,bool mfifo,transport::Stamp stamp,Post &&post) noexcept {
        if (running_) {
            if (remaining_ || cursor_==running_->chain->count() ||
                actual!=running_->chain->tag(cursor_)) return cancel();
            remaining_=running_->chain->payload(cursor_).size(); offset_=0;
            ++cursor_;
            return {};
        }
        for (auto &b:bound_) {
            if (!b || b->outer.address!=actual.address) continue;
            // CHCR low bits retain CALL depth. Only ordinary source-chain,
            // TTE enabled, no IRQ termination or MFIFO can own this seam.
            if (b->outer!=actual || b->stamp!=stamp || (chcr&0xffcfu)!=0x145 || mfifo) {
                b.reset(); return {};
            }
            const auto result=pending.try_publish(stamp,std::move(b->draw),[&](const transport::Ticket &ticket) noexcept {
                const Marker marker{ticket,Kind::begin,0};
                if (!post(marker)) return false;
                ticket_=ticket; return true;
            });
            if (result==transport::Publish::queued) {
                running_=std::move(b); cursor_=remaining_=offset_=0;
            }
            b.reset(); return {};
        }
        return {};
    }
    std::optional<Marker> payload(std::uint32_t address,std::span<const std::uint8_t> bytes) noexcept {
        if (!running_) return {};
        if (!cursor_ || bytes.size()>remaining_ || address!=running_->chain->payload_address(cursor_-1)+offset_ ||
            std::memcmp(bytes.data(),running_->chain->payload(cursor_-1).data()+offset_,bytes.size())) return cancel();
        remaining_-=bytes.size(); offset_+=bytes.size(); return {};
    }
    // Called after TTE and payload have actually entered VIF. The source's
    // final FLUSH executes before its RET marker, including deferred MSCAL.
    std::optional<Marker> after_tag() noexcept {
        if (!running_ || remaining_ || cursor_!=running_->chain->count()) return {};
        const Marker end{ticket_,Kind::end,0};
        running_.reset(); ticket_={}; return end;
    }
    std::optional<Marker> cancel() noexcept {
        if (!running_) return {};
        const Marker cancelled{ticket_,Kind::cancel,0};
        running_.reset(); ticket_={}; return cancelled;
    }
    std::optional<Marker> reset() noexcept {
        for (auto &b:bound_) b.reset();
        return cancel();
    }
    bool active() const noexcept { return running_.has_value(); }
};
inline Sender sender;

struct Packet {
    unsigned path{};
    std::vector<std::uint8_t> bytes;
};

// A differential guard on the source-owned interval, not a native geometry
// decoder. Every position/color below must equal the already-authored native
// vertex. A foreign state write, split primitive, alternate VU family, ADC,
// IMAGE, or an extra/missing mesh refuses the entire replacement.
inline bool verify(std::span<Packet> packets,const source::Draw &draw,bool suppress=false) noexcept {
    enum class Step { opening_tag,opening_value,mesh_or_close,prim,mode,draw_tag,st,rgba,xyz,closing_value,done };
    Step step=Step::opening_tag;
    std::size_t vertex=0,part_left=0;
    for (auto &packet:packets) {
        if ((packet.path!=1 && packet.path!=2) || packet.bytes.size()%16) return false;
        for (std::size_t at=0;at<packet.bytes.size();at+=16) {
            auto *data=packet.bytes.data()+at;
            std::array<std::uint32_t,4> w; std::memcpy(w.data(),data,16);
            const auto lo=w[0]|(std::uint64_t(w[1])<<32), hi=w[2]|(std::uint64_t(w[3])<<32);
            switch (step) {
            case Step::opening_tag:
                if (packet.path!=2 || lo!=0x1000000000008001ull || hi!=14) return false;
                step=Step::opening_value; break;
            case Step::opening_value:
                if (packet.path!=2 || lo || hi!=0x1a) return false;
                step=Step::mesh_or_close; break;
            case Step::mesh_or_close:
                if (packet.path==2) {
                    if (vertex!=draw.vertices.size() || lo!=0x1000000000008001ull || hi!=14) return false;
                    step=Step::closing_value;
                } else {
                    if (vertex>=draw.vertices.size() || lo!=0x2000000000000001ull || hi!=0xee) return false;
                    step=Step::prim;
                }
                break;
            case Step::prim:
                if (packet.path!=1 || lo!=3 || hi) return false;
                step=Step::mode; break;
            case Step::mode:
                if (packet.path!=1 || (lo&~8ull)!=(draw.mode&~8u) || (lo&~0x48ull) || hi!=0x1b) return false;
                step=Step::draw_tag; break;
            case Step::draw_tag:
                part_left=w[0]&32767;
                if (packet.path!=1 || !part_left || part_left%3 || part_left>draw.vertices.size()-vertex ||
                    (lo&~0xffffull)!=0x3000000000000000ull || hi!=0x412) return false;
                step=Step::st; break;
            case Step::st:
                if (packet.path!=1) return false;
                step=Step::rgba; break; // untextured ST/Q are preserved verbatim
            case Step::rgba:
                if (packet.path!=1) return false;
                for (unsigned i=0;i<4;++i) if (w[i]!=draw.vertices[vertex].rgba[i]) return false;
                step=Step::xyz; break;
            case Step::xyz: {
                const auto &v=draw.vertices[vertex];
                if (packet.path!=1 || w[0]!=v.x16 || w[1]!=v.y16 || (w[2]>>4)!=v.z || (w[3]&0x8000)) return false;
                if (suppress) data[13]|=0x80; // ADC: retain FIFO/register/primitive side effects
                ++vertex; --part_left;
                step=part_left ? Step::st : Step::mesh_or_close; break;
            }
            case Step::closing_value:
                if (packet.path!=2 || lo!=1 || hi!=0x1a) return false;
                step=Step::done; break;
            case Step::done: return false;
            }
        }
    }
    return step==Step::done && vertex==draw.vertices.size();
}

// Sole render owner. On refusal/cancellation/foreign work the original bytes
// are replayed before that next operation. No old raster is dropped until the
// whole immutable native job has been accepted by the real target owner.
class Capture {
    transport::Ticket ticket_{};
    std::vector<Packet> packets_;
    std::size_t bytes_{};
public:
    bool active() const noexcept { return ticket_.serial!=0; }
    template<class Replay>
    void cancel(Replay &&replay) {
        if (!active()) return;
        discard(ticket_);
        for (const auto &p:packets_) replay(p);
        ticket_={}; packets_.clear(); bytes_=0;
    }
    template<class Replay>
    bool packet(unsigned path,const std::uint8_t *data,unsigned qwc,unsigned bytes,Replay &&replay) {
        if (!active()) return false;
        if ((path!=1 && path!=2) || bytes!=std::uint64_t(qwc)*16 || bytes>max_bytes-bytes_ || packets_.size()==max_packets) {
            cancel(replay); return false;
        }
        try { packets_.push_back({path,{data,data+bytes}}); bytes_+=bytes; return true; }
        catch (...) { cancel(replay); return false; }
    }
    template<class Stage,class Replay>
    void marker(Marker m,transport::Stamp stamp,bool boundary,Stage &&stage,Replay &&replay) {
        if (m.kind==Kind::begin) {
            const bool nested=active();
            cancel(replay);
            if (nested || m.blocked || !boundary || !m.ticket.serial) { discard(m.ticket); return; }
            ticket_=m.ticket; return;
        }
        if (!active() || !same(m.ticket,ticket_)) { discard(m.ticket); cancel(replay); return; }
        (void)pending.consume(ticket_,m.kind==Kind::end && !m.blocked && boundary ? stamp : transport::Stamp{},
            [&](const auto &work) {
                if (!verify(packets_,work.group) || !stage(work.group)) return;
                (void)verify(packets_,work.group,true);
            });
        for (const auto &p:packets_) replay(p);
        ticket_={}; packets_.clear(); bytes_=0;
    }
};
inline Capture capture;
} // namespace ps2::gs::native_model_ordered
