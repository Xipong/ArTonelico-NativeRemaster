#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace ps2::renderer::queue {

enum Type : std::uint32_t { kWrap, kReset, kSoftReset, kVblank, kPresent, kState, kFlush, kNativeUi, kAuthoredScene, kWorldScene, kWorldRetire, kWorldUvResolve, kNativeDialogue, kNativeCapture };

enum class Role { Emulation, Render };

struct Header {
    std::uint32_t type, bytes, arg0, arg1;
};

// A ring of messages from one producer thread to one consumer thread. The producer writes a message and
// publishes it by moving the head; the consumer reads it in place and gives its space back by moving the tail after its work.
// Each side keeps its own copy of the other side's position and reads the shared one only when its copy says the ring is full
// (producer) or empty (consumer), so a message costs no cache-line transfer beyond the data and the head itself. A sleeping consumer
// (or a producer waiting for space) is woken through a flag the other side checks after each publish (a Dekker pair of seq_cst
// operations: one locked instruction per publish, none per pop).
class Ring {
public:
#ifdef _WIN32
    Ring();
    ~Ring();
#endif
    void start(std::size_t capacity);
    bool active() const { return capacity_ != 0; }
    bool empty() const { return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire); }  // everything published is done (a message is popped after its work)
    void post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes);
    // Reserve the ordered marker for a producer-owned run. Its payload can
    // be extended only while the marker remains the newest unpublished write.
    [[nodiscard]] std::uint64_t defer_post(Type type, std::uint32_t arg0, std::uint32_t arg1,
                                          const void *data, std::uint32_t bytes);
    bool can_extend(std::uint64_t receipt) const noexcept {
        return receipt && receipt==write_ && receipt!=published_;
    }
    void finish_deferred(std::uint64_t receipt) {
        if (can_extend(receipt) && (!holding_ || write_ - published_ >= kBatchBytes)) publish();
    }
    // Two required ranges become one owned payload, including on the spill
    // path. Unlike a diagnostic trailer the second range cannot be dropped.
    [[nodiscard]] bool post_split(Type type, std::uint32_t arg0, std::uint32_t arg1,
                                  const void *first, std::uint32_t first_bytes,
                                  const void *second, std::uint32_t second_bytes);
    // Optional inline work: never spill or wait for space. Refusal leaves the
    // current batch unpublished and does not reserve a message.
    [[nodiscard]] bool try_post(Type type, std::uint32_t arg0, std::uint32_t arg1,
                                const void *data, std::uint32_t bytes) noexcept;
    // A single nonblocking reservation for two required source ranges.
    [[nodiscard]] bool try_post_split(Type type, std::uint32_t arg0, std::uint32_t arg1,
                                      const void *first, std::uint32_t first_bytes,
                                      const void *second, std::uint32_t second_bytes) noexcept;
    // One item, with an optional bounded trailer (up to two borrowed ranges).
    // If adding it would spill, post only the original payload.
    void post_with_trailer(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes,
                           const void *trailer, std::uint32_t trailer_bytes,
                           const void *records=nullptr, std::uint32_t records_bytes=0);
    // A batch on the producer side: posts after hold() are written at once but published together, at flush() (or when kBatchBytes
    // have gathered, or before the producer waits for space). Only the producer calls these; a ring nobody holds publishes every post.
    void hold() { holding_ = true; }
    void flush() {
        holding_ = false;
        if (write_ != published_) publish();
    }
    bool peek(Header &header, const std::uint8_t *&payload);
    void pop(const Header &header);
    // Take before checking external work. Unlike ring publication, wake()
    // does not change head_; the ticket carries it through to the wait.
    std::uint32_t wake_ticket() const { return posted_.load(std::memory_order_acquire); }
    bool producer_waiting_for_space() const { return producer_waiting_.load(std::memory_order_acquire)!=0; }
    void wait_for_work(int timeout_ms);
    void wait_for_work(int timeout_ms, std::uint32_t observed_wake);
    // One precise render-owner wait, interrupted by the same wake ticket as
    // ordinary work. A held marker may stay in the ring until its source turn.
    // False means no precise native wait is available; no message is consumed.
    bool wait_for_deadline(std::chrono::steady_clock::time_point deadline,
                           std::uint32_t observed_wake, bool held_marker, bool passive);
    void wake();

    static constexpr std::uint64_t kBatchBytes = 16u << 10;
    // A message whose data is more than a quarter of the ring goes through the heap: the ring carries only its header and a pointer to a
    // copy, which pop() frees. So every message in the ring takes at most a quarter of it, and the
    // producer's wait for space always ends (a message over half the ring could wait for a tail that never comes).
    static constexpr std::uint32_t kSpilled = 0x80000000u;

private:
    template<unsigned Segments=1, bool WaitForSpace=true, bool Defer=false>
    bool put(const Header &header, const void *data, std::uint32_t ring_bytes,
             const void *trailer=nullptr, std::uint32_t trailer_bytes=0,
             const void *records=nullptr, std::uint32_t records_bytes=0);
    void note_post(Type type, std::uint32_t bytes);
    void post_spilled(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes,
                      const void *second = nullptr, std::uint32_t second_bytes = 0);
    void publish();
    void wait_for_space(std::uint64_t until_tail);
    void wake_producer();
    void notify_consumer(std::uint32_t waiting);
#ifdef _WIN32
    struct DeadlineWait;
    std::unique_ptr<DeadlineWait> deadline_wait_;
#endif

    std::unique_ptr<std::uint8_t[]> buffer_;
    std::uint64_t capacity_ = 0, mask_ = 0, spill_above_ = 0;
    // the producer's own line: where it writes next, what it last published, the tail it last read
    alignas(64) std::uint64_t write_ = 0, published_ = 0, tail_seen_ = 0;
    bool holding_ = false;
    // the consumer's own line: where it reads next, the head it last read
    alignas(64) std::uint64_t read_ = 0, head_seen_ = 0;
    std::uint8_t *spilled_ = nullptr;   // the heap copy of the message peek() returned last, freed by pop()
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    // The consumer's sleep: 1 selects the ordinary ticket wait, 2 a precise
    // deadline/event wait. Both use the same posted_ ticket and wake protocol.
    alignas(64) std::atomic<std::uint32_t> posted_{0}, consumer_waiting_{0};
    // the producer's sleep when the ring is full: on freed_ after setting producer_waiting_; read by the consumer after each pop
    alignas(64) std::atomic<std::uint32_t> freed_{0}, producer_waiting_{0};
};

Ring &render();
Role &role();
bool active();
void post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes);

// Publish the command and every preceding write before a control boundary or wait.
void post_boundary(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes);

void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen);
void notify(std::atomic<std::uint32_t> &value);

}

