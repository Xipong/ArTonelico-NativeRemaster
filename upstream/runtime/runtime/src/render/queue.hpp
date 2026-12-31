#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <mutex>
#include <vector>
#include <type_traits>
#include <utility>
#include <stdexcept>
#include "render/ordered_pages.hpp"

namespace ps2::renderer::queue {

enum Type : std::uint32_t { kReset, kSoftReset, kVblank, kPresent, kState, kNativeUi, kAuthoredScene, kWorldScene, kWorldRetire, kNativeDialogue, kNativeCapture, kImageRetire, kRestoreDisplay, kScreenPrimitive, kProfileBoundary, kWorldEpoch, kReportPicture, kTypeCount };

enum class Role { Emulation, Render };

struct Header {
    Type type;
    std::uint32_t arg0, arg1;
};

// One ordered release can include a run of consecutive object IDs.
struct ImageRetirements {
    std::array<std::uint64_t,12> objects;
    unsigned count{};
    bool append(std::uint64_t id) noexcept {
        if (count==objects.size()) return false;
        objects[count++]=id;
        return true;
    }
};

// Ordered SPSC journal. The live renderer uses elastic storage for required
// commands; capacity remains the admission limit of optional posts. Bounded mode
// is retained for explicitly bounded clients. Publication and retirement
// use the same head/tail protocol regardless of the storage policy.
class Ring {
    struct Slot;
    struct Clock {
        std::uint64_t revision{};
        std::uint32_t frame{};
    };
public:
    using Operand=OrderedPages<Slot>::Operand;
#ifdef _WIN32
    Ring();
    ~Ring();
#endif
    void start(std::size_t slots = 4096, bool elastic = false);
    bool active() const { return capacity_ != 0; }
    std::size_t capacity() const noexcept { return capacity_; }
    // Side storage is owned by the same page as its marker, not a second
    // ring indexed modulo a capacity. Prepare before reserving a marker so an
    // allocation failure cannot publish an operand-less command.
    template<class T>
    T &prepare_operand() {
        if (!active()) throw std::logic_error("render queue has not started");
        if(auto *value=prepared_.get<T>())return *value;
        // A refused optional operation can leave a private reservation.
        // Replacing its type never changes the previous published frontier.
        prepared_.cancel();
        prepared_=commands_.append_operand<T>(write_);
        return *prepared_.get<T>();
    }
    template<class T>
    T &deferred_operand(std::uint64_t receipt) noexcept {
        assert(can_extend(receipt));
        auto *value=commands_.producer_existing(receipt-1).operand.get<T>();
        assert(value);
        return *value;
    }
    template<class T>
    T *front_operand_if() noexcept {
        return commands_.consumer_at(read_).operand.get<T>();
    }
    template<class T>
    T &front_operand() noexcept {
        auto *value=front_operand_if<T>();
        assert(value);
        return *value;
    }
    std::uint64_t front_sequence() const noexcept { return consumer_position_; }
    // Command indices exclude independently compressed VBlanks and source seals.
    std::uint64_t consumed_work() const noexcept { return read_; } // consumer only
    std::uint64_t producer_work_end() const noexcept { return write_; } // producer only
    bool empty() const {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire) &&
               clock_.load(std::memory_order_acquire) == clock_done_.load(std::memory_order_acquire) &&
               pictures_.load(std::memory_order_acquire) == pictures_done_.load(std::memory_order_acquire);
    }
    // Render owner only. Count exact published seals, not frame IDs (which
    // may restart after a load), and never inspect producer-private storage.
    std::uint64_t consumed_pictures() const noexcept { return consumed_pictures_; }
    std::uint64_t pending_pictures() const noexcept {
        return pictures_.load(std::memory_order_acquire) - consumed_pictures_;
    }
    // Absolute journal ordinals are independent of frame tokens (load/repeat).
    std::uint64_t next_picture() const noexcept { return sealed_pictures_+1; } // producer
    // A synchronous reader can arrive before the next seal, including while
    // WSI is stopped. It must wake and run independently of visual demand.
    bool observation_pending() const noexcept {
        return observation_.load(std::memory_order_acquire)>read_;
    }
    // A turn is mutable only on EE until publication. A real observer or a
    // selected scene owns its exact data through the last graphics retry.
    struct Revision {
        enum Phase { open, reading, retiring, compact };
        std::atomic<Phase> phase{open};
        // Also report overwrites of a selected writer. Only its reader knows
        // whether that writer is still entirely behind the scanout boundary.
        std::atomic<std::uint64_t> replaced_at{UINT64_MAX};
        std::uint64_t ordinal{};
        virtual ~Revision()=default;
        virtual void release_visuals()=0;
        Phase acquire() noexcept {
            Phase expected=open;
            if(phase.compare_exchange_strong(expected,reading,std::memory_order_acquire))return reading;
            return expected;
        }
    };
    void use_live_scene() noexcept {live_=true;} // before starting either owner
    bool live_scene() const noexcept {return live_;}
    void observe_scene() noexcept { banks_={};writing_=nullptr; }
    Revision *writing_scene() noexcept {return writing_;}
    void write_scene(std::uint64_t lifetime,unsigned bank,std::shared_ptr<Revision> revision) {
        if(lifetime!=lifetime_ || !revision)observe_scene();
        lifetime_=lifetime;
        if(!revision)return;
        auto &previous=banks_.at(bank);
        if(previous)replaced_.push_back(std::move(previous));
        revision->ordinal=next_picture();
        writing_=revision.get();
        previous=std::move(revision);
    }
    // Serialize only the choice of frontier with the producer's swap.
    // No draw, material decoding or resource destruction runs under the lock.
    std::uint64_t pin_latest() {
        std::lock_guard lock(selection_);
        return pinned_=pictures_.load(std::memory_order_acquire);
    }
    // Producer only. Includes held messages that the consumer cannot see yet.
    std::uint64_t producer_position() const noexcept { return producer_position_; }
    // The game clock closes the current work prefix. Every subsequent operation
    // inherits the clock, even if all command slots were occupied at the edge.
    void publish_vblank(std::uint32_t frame);
    // The render owner applies one frontier flush and preserves each elapsed
    // interval for consumers with per-refresh budgets.
    std::uint64_t vblank_intervals() const noexcept {
        return serving_clock_ ? (serving_clock_->revision-clock_seen_)/2 : 1;
    }

    // A source seal observes the ordered work prefix at the current write
    // position. It has its own lifetime until the renderer finishes that source.
    struct Picture {
        Picture(std::uint32_t frame, std::uint32_t flags) : header{kPresent, frame, flags} {}
        virtual ~Picture() = default;
        const Header header;
    private:
        friend class Ring;
        Clock clock;
        std::uint64_t after_work{};
    };
    void seal(std::unique_ptr<Picture> picture);
    Picture *front_picture() const noexcept {
        return serving_picture_;
    }
    // Consumer only. A selected color can precede its independent writer
    // suffix. Keep the work cursor unchanged through all retries of the seal.
    template<class Independent>
    void select_before_writer(Header &header,std::uint64_t through,Independent independent) {
        if(through!=consumed_pictures_+1 || through>pictures_.load(std::memory_order_acquire))return;
        auto *next=source_history_.consumer_at(consumed_pictures_).get();
        if(next->clock.revision==clock_seen_ && independent(*next,next->after_work)) {
            serving_picture_=next;
            header=next->header;
        }
    }
    void post(Header message);
    // Reserve the ordered marker for a producer-owned run. Its payload can
    // be extended only while the marker remains the newest unpublished write.
    [[nodiscard]] std::uint64_t defer_post(Header message);
    bool can_extend(std::uint64_t receipt) const noexcept {
        return receipt && receipt==write_ && receipt!=published_;
    }
    // Retype the newest unpublished scalar marker without reserving another
    // sequence or storing the largest possible operand in every cell.
    // A following refused/prepared operand is private and is canceled before
    // changing pools, so the old operand is still the last cell of its type.
    // Allocation failure preserves the old committed marker and its value.
    template<class T>
    [[nodiscard]] bool replace_deferred_operand(std::uint64_t receipt,Header message,T &&value) {
        using U=std::decay_t<T>;
        static_assert(std::is_nothrow_assignable_v<U &,T &&>);
        if(!can_extend(receipt))return false;
        auto &slot=commands_.producer_existing(receipt-1);
        if(auto *existing=slot.operand.get<U>()) {
            *existing=std::forward<T>(value);
        } else {
            prepared_.cancel();
            auto next=commands_.append_operand<U>(receipt-1);
            *next.template get<U>()=std::forward<T>(value);
            slot.operand.cancel();
            slot.operand=next;
        }
        slot.header=message;
        return true;
    }
    void finish_deferred(std::uint64_t receipt) {
        if (can_extend(receipt) && (!holding_ || write_ - published_ >= kBatchMessages)) publish();
    }
    enum class Admission { optional, owned };
    // A refused reservation leaves the current batch unpublished. Work that
    // already holds its own admission can use the elastic required journal
    // without borrowing the optional slot limit. Neither path waits here.
    [[nodiscard]] bool try_post(Header message,Admission admission=Admission::optional) noexcept;
    struct HeldMarker {
        std::uint64_t sequence{};
        OrderedPages<Slot>::Cursor cursor{};
    };
    // Start a short speculative batch. If another operation flushes, seals,
    // or exceeds the normal 512-message boundary, its default fallback is final.
    HeldMarker try_hold_owned(Header message) noexcept;
    bool unpublished(HeldMarker marker) const noexcept {
        return marker.sequence>published_ && marker.sequence<=write_;
    }
    template<class Visit>
    bool all_after_operands(HeldMarker marker,Visit visit) const {
        return unpublished(marker) && commands_.all(marker.cursor,marker.sequence,write_,[&](const Slot &slot) {
            return visit(slot.header,slot.operand);
        });
    }
    void post_boundary(Header message) { post(message); flush(); }
    // A batch on the producer side: posts after hold() are written at once but published together, at flush() (or when kBatchMessages
    // have gathered, or before the producer waits for space). Only the producer calls these; a ring nobody holds publishes every post.
    void hold() { holding_ = true; }
    void flush() {
        holding_ = false;
        if (write_ != published_) publish();
    }
    bool peek(Header &header);
    // After peek(), inspect only acquired contiguous work in this page.
    // A picture or clock edge can separate even two adjacent command cells.
    // No acknowledgement until the caller finishes work and pops each cell.
    template<class T,class Visit>
    unsigned visit_front_run(Type type,Visit visit) {
        assert(!serving_clock_ && !serving_picture_ && read_<head_seen_);
        auto end=std::min(head_seen_,commands_.consumer_page_end());
        if(consumed_pictures_!=pictures_.load(std::memory_order_acquire))
            end=std::min(end,source_history_.consumer_at(consumed_pictures_)->after_work);
        unsigned count=0;
        for(auto index=read_;index<end;++index) {
            const auto &slot=commands_.consumer_at(index);
            if(slot.clock.revision!=clock_seen_ || slot.header.type!=type)break;
            const auto *operand=slot.operand.get<T>();
            assert(operand);
            if(!visit(slot.header,*operand))break;
            ++count;
        }
        return count;
    }
    void pop();
    // Take before checking external work. Unlike ring publication, wake()
    // does not change head_; the ticket carries it through to the wait.
    std::uint32_t wake_ticket() const { return posted_.load(std::memory_order_acquire); }
    void wait_for_work(int timeout_ms, std::uint32_t observed_wake);
    // One precise render-owner wait, interrupted by the same wake ticket as
    // ordinary work. A held marker may stay in the ring until its source turn.
    // False means no precise native wait is available; no message is consumed.
    bool wait_for_deadline(std::chrono::steady_clock::time_point deadline,
                           std::uint32_t observed_wake, bool held_marker);
    void wake();

private:
    static constexpr std::uint64_t kBatchMessages = 512;
    struct Slot {
        Clock clock;
        Operand operand;
        Header header;
    };
    template<bool WaitForSpace, bool Defer = false>
    bool put(Header message);
    void publish();
    bool boundary_pending() const noexcept {
        if (!active()) return false;
        const auto revision=clock_.load(std::memory_order_acquire);
        return (!(revision&1) && revision!=clock_seen_) ||
               pictures_.load(std::memory_order_acquire)!=consumed_pictures_;
    }
    void await_tail(std::uint64_t until_tail);
    void wait_for_space(std::uint64_t until_tail);
    void wake_producer();
    void notify_consumer(std::uint32_t waiting);
#ifdef _WIN32
    struct DeadlineWait;
    std::unique_ptr<DeadlineWait> deadline_wait_;
#endif

    // Exact source observations may share one work frontier but remain
    // distinct receipts. Both journals reclaim fully consumed pages.
    OrderedPages<std::unique_ptr<Picture>> source_history_;
    OrderedPages<Slot> commands_;
    std::uint64_t capacity_ = 0;
    bool elastic_ = false;
    // the producer's own line: where it writes next, what it last published, the tail it last read
    alignas(64) std::uint64_t write_ = 0, published_ = 0, tail_seen_ = 0;
    Clock producer_clock_;
    Operand prepared_;
    std::uint64_t sealed_pictures_ = 0, producer_position_ = 0;
    bool holding_ = false;
    bool live_{};
    std::mutex selection_;
    std::uint64_t pinned_{},lifetime_{};
    Revision *writing_{};
    std::vector<std::shared_ptr<Revision>> replaced_;
    std::array<std::shared_ptr<Revision>,2> banks_;
    std::atomic<std::uint64_t> observation_{};
    // the consumer's own line: where it reads next, the head it last read
    alignas(64) std::uint64_t read_ = 0, head_seen_ = 0;
    std::uint64_t clock_seen_ = 0, consumed_pictures_ = 0, consumer_position_ = 0;
    std::optional<Clock> serving_clock_;
    Picture *serving_picture_ = nullptr;
    alignas(64) std::atomic<std::uint64_t> head_{0}, clock_{0}, pictures_{0};
    std::atomic<std::uint32_t> clock_frame_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0}, clock_done_{0}, pictures_done_{0};
    // The consumer's sleep: 1 selects the ordinary ticket wait, 2 a precise
    // deadline/event wait. Both use the same posted_ ticket and wake protocol.
    alignas(64) std::atomic<std::uint32_t> posted_{0}, consumer_waiting_{0};
    // the producer's sleep when the ring is full: on freed_ after setting producer_waiting_; read by the consumer after each pop
    alignas(64) std::atomic<std::uint32_t> freed_{0}, producer_waiting_{0};
};

Ring &render();
Role &role();
bool active();
inline bool producing() { return active() && role()==Role::Emulation; }

}

