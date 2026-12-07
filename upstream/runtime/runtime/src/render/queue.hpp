#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>

namespace ps2::renderer::queue {

enum Type : std::uint32_t { kReset, kSoftReset, kVblank, kPresent, kState, kFlush, kNativeUi, kAuthoredScene, kWorldScene, kWorldRetire, kNativeDialogue, kNativeCapture, kImageRetire, kRestoreDisplay, kScreenPrimitive, kTypeCount };

enum class Role { Emulation, Render };

struct Header {
    std::uint32_t type, bytes, arg0, arg1;
};

// Large scene resources travel in owner-held work streams. The ring carries
// their tickets, requests, or the source timing and display picture for Present.
struct Message {
    static constexpr std::size_t max_payload = 96; // dialogue ticket including the presented geometry
    Header header;
    const void *data{};

    Message(Type type, std::uint32_t arg0, std::uint32_t arg1)
        : header{type, 0, arg0, arg1} {}
    template<class T>
    Message(Type type, std::uint32_t arg0, std::uint32_t arg1, const T &payload)
        : header{type, sizeof(T), arg0, arg1}, data(&payload) {
        static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= max_payload);
    }
};

// A ring of messages from one producer thread to one consumer thread. The producer writes a message and
// publishes it by moving the head; the consumer reads it in place and gives its space back by moving the tail after its work.
// Each side keeps its own copy of the other side's position and reads the shared one only when its copy says the ring is full
// (producer) or empty (consumer), so a message costs no cache-line transfer beyond the data and the head itself. A sleeping consumer
// (or a producer waiting for space) is woken through a flag the other side checks after each publish (a Dekker pair of seq_cst
// operations: one locked instruction per publish, none per pop).
class Ring {
    struct Clock {
        std::uint64_t revision{};
        std::uint32_t frame{};
    };
public:
#ifdef _WIN32
    Ring();
    ~Ring();
#endif
    void start(std::size_t slots = 4096);
    bool active() const { return capacity_ != 0; }
    std::size_t capacity() const noexcept { return capacity_; }
    // Side storage indexed by the FIFO shares its publication and retirement.
    // The producer must fill the reserved slot before publishing the marker.
    std::size_t deferred_slot(std::uint64_t receipt) const noexcept { return (receipt-1)&mask_; }
    std::size_t front_slot() const noexcept { return read_&mask_; }
    std::uint64_t front_sequence() const noexcept { return consumer_position_; }
    bool empty() const {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire) &&
               clock_.load(std::memory_order_acquire) == clock_done_.load(std::memory_order_acquire) &&
               pictures_.load(std::memory_order_acquire) == pictures_done_.load(std::memory_order_acquire);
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
        Picture(std::uint32_t frame, std::uint32_t flags) : header{kPresent, 0, frame, flags} {}
        virtual ~Picture() = default;
        const Header header;
    private:
        friend class Ring;
        Clock clock;
    };
    void seal(std::unique_ptr<Picture> picture);
    Picture *front_picture() const noexcept {
        return serving_picture_ ? serving_picture_ : buffer_[read_ & mask_].picture.get();
    }
    void post(Message message);
    // Reserve the ordered marker for a producer-owned run. Its payload can
    // be extended only while the marker remains the newest unpublished write.
    [[nodiscard]] std::uint64_t defer_post(Message message);
    bool can_extend(std::uint64_t receipt) const noexcept {
        return receipt && receipt==write_ && receipt!=published_;
    }
    // Relabel the newest empty, unpublished marker and optionally attach a payload.
    [[nodiscard]] bool replace_deferred(std::uint64_t receipt,Message message) noexcept;
    // Append an object ID to the newest producer-owned retirement marker.
    bool append_image_retirement(std::uint64_t receipt,std::uint64_t object) noexcept;
    void finish_deferred(std::uint64_t receipt) {
        if (can_extend(receipt) && (!holding_ || write_ - published_ >= kBatchMessages)) publish();
    }
    // A refused reservation leaves the current batch unpublished.
    [[nodiscard]] bool try_post(Message message) noexcept;
    void post_boundary(Message message) { post(message); flush(); }
    // A batch on the producer side: posts after hold() are written at once but published together, at flush() (or when kBatchMessages
    // have gathered, or before the producer waits for space). Only the producer calls these; a ring nobody holds publishes every post.
    void hold() { holding_ = true; }
    void flush() {
        holding_ = false;
        if (write_ != published_) publish();
    }
    bool peek(Header &header, const std::uint8_t *&payload);
    void pop();
    // Take before checking external work. Unlike ring publication, wake()
    // does not change head_; the ticket carries it through to the wait.
    std::uint32_t wake_ticket() const { return posted_.load(std::memory_order_acquire); }
    void wait_for_work(int timeout_ms);
    void wait_for_work(int timeout_ms, std::uint32_t observed_wake);
    // One precise render-owner wait, interrupted by the same wake ticket as
    // ordinary work. A held marker may stay in the ring until its source turn.
    // False means no precise native wait is available; no message is consumed.
    bool wait_for_deadline(std::chrono::steady_clock::time_point deadline,
                           std::uint32_t observed_wake, bool held_marker, bool passive);
    void wake();

private:
    static constexpr std::uint64_t kBatchMessages = 512;
    struct Slot {
        std::unique_ptr<Picture> picture;
        Clock clock;
        Header header;
        std::array<std::uint8_t, Message::max_payload> payload;
    };
    template<bool WaitForSpace, bool Defer = false>
    bool put(Message message);
    void publish();
    bool boundary_pending() const noexcept {
        if (!active()) return false;
        const auto revision=clock_.load(std::memory_order_acquire);
        return (!(revision&1) && revision!=clock_seen_) ||
               gaps_[read_gap_].picture.load(std::memory_order_acquire);
    }
    void wait_for_space(std::uint64_t until_tail);
    void wake_producer();
    void notify_consumer(std::uint32_t waiting);
#ifdef _WIN32
    struct DeadlineWait;
    std::unique_ptr<DeadlineWait> deadline_wait_;
#endif

    struct Gap {
        std::atomic<Picture *> picture{nullptr};
        ~Gap() { delete picture.load(std::memory_order_relaxed); }
    };
    // N occupied commands have N+1 distinct prefix positions, including both
    // endpoints. Only a published seal allocates its camera and HUD payload.
    std::unique_ptr<Gap[]> gaps_;
    std::unique_ptr<Slot[]> buffer_;
    std::uint64_t capacity_ = 0, mask_ = 0;
    // the producer's own line: where it writes next, what it last published, the tail it last read
    alignas(64) std::uint64_t write_ = 0, published_ = 0, tail_seen_ = 0;
    Clock producer_clock_;
    std::uint64_t sealed_pictures_ = 0, producer_position_ = 0;
    std::size_t write_gap_ = 0;
    bool holding_ = false;
    // the consumer's own line: where it reads next, the head it last read
    alignas(64) std::uint64_t read_ = 0, head_seen_ = 0;
    std::uint64_t clock_seen_ = 0, consumed_pictures_ = 0, consumer_position_ = 0;
    std::optional<Clock> serving_clock_;
    std::size_t read_gap_ = 0;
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
void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen);
void notify(std::atomic<std::uint32_t> &value);

}

