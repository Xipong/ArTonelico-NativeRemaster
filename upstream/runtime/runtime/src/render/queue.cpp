#include "queue.hpp"
#include <bit>
#include <stdexcept>
#include <utility>
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <ctime>

#if defined(__linux__)
#include <ctime>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../../../host/simulation_wait.hpp"
#else
#include <chrono>
#include <thread>
#endif

namespace ps2::renderer::queue {

#ifdef _WIN32
struct Ring::DeadlineWait {
    host_simulation::DeadlineTimer timer;
    HANDLE wake = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    ~DeadlineWait() { if (wake) CloseHandle(wake); }
};
Ring::Ring() = default;
Ring::~Ring() = default;
#endif

namespace {


Ring g_render;
thread_local Role g_role = Role::Emulation;

// PS2_QUEUE_STATS=1 prints, every 2 s how the native handoff behaves.
struct QStats {
    std::atomic<std::uint64_t> posts{0}, publishes{0}, bytes{0}, sleeps{0}, sleep_us{0}, notifies{0}, full_waits{0}, full_us{0};
    std::uint64_t last_print = 0;
};
QStats g_qs;
bool qs_on() { static const bool on = std::getenv("PS2_QUEUE_STATS") != nullptr; return on; }
std::uint64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

#if defined(__linux__)
void futex_wait(std::atomic<std::uint32_t> &word, std::uint32_t seen, int timeout_ms) {
    timespec limit{timeout_ms / 1000, static_cast<long>(timeout_ms % 1000) * 1000000L};
    syscall(SYS_futex, reinterpret_cast<std::uint32_t *>(&word), FUTEX_WAIT_PRIVATE, seen, timeout_ms < 0 ? nullptr : &limit, nullptr, 0);
}

void futex_wake(std::atomic<std::uint32_t> &word, int count) {
    syscall(SYS_futex, reinterpret_cast<std::uint32_t *>(&word), FUTEX_WAKE_PRIVATE, count, nullptr, nullptr, 0);
}
#elif defined(_WIN32)
void futex_wait(std::atomic<std::uint32_t> &word, std::uint32_t seen, int timeout_ms) {
    WaitOnAddress(&word, &seen, sizeof seen, timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms));
}

void futex_wake(std::atomic<std::uint32_t> &word, int count) {
    if (count == 1) WakeByAddressSingle(&word);
    else WakeByAddressAll(&word);
}
#endif

// Each ring-private ticket has one dedicated owner waiting on it. Keep
// broadcast behavior for the public completion-ticket API below.
void notify_ring_waiter(std::atomic<std::uint32_t> &word) {
#if defined(__linux__) || defined(_WIN32)
    futex_wake(word, 1);
#else
    word.notify_one();
#endif
}

}


void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen) {
#if defined(__linux__) || defined(_WIN32)
    futex_wait(value, seen, -1);
#else
    value.wait(seen);
#endif
}

void notify(std::atomic<std::uint32_t> &value) {
#if defined(__linux__) || defined(_WIN32)
    futex_wake(value, INT_MAX);
#else
    value.notify_all();
#endif
}

Ring &render() { return g_render; }
Role &role() { return g_role; }

bool active() { return g_render.active(); }

void Ring::start(std::size_t slots, bool elastic) {
    if (!std::has_single_bit(slots) || active())
        throw std::logic_error("render queue requires a fresh power-of-two admission limit");
    commands_.start(std::min(slots, std::size_t{128}));
    source_history_.start(std::min(slots, std::size_t{64}));
    elastic_ = elastic;
    capacity_ = slots;
}

template<bool WaitForSpace, bool Defer>
bool Ring::put(Message message) {
    if (!active()) return false;
    if constexpr (!WaitForSpace) {
        if (write_ - tail_seen_ >= capacity_) [[unlikely]] {
            tail_seen_ = tail_.load(std::memory_order_acquire);
            if (write_ - tail_seen_ >= capacity_) return false;
        }
    } else if (!elastic_ && write_ - tail_seen_ >= capacity_) [[unlikely]] {
        tail_seen_ = tail_.load(std::memory_order_acquire);
        if (write_ - tail_seen_ >= capacity_)
            wait_for_space(write_ - capacity_ + 1);
    }
    // All fallible storage preparation precedes committing a new page.
    auto *extended=message.header.bytes>Slot::inline_size ? prepare_extended(write_) : nullptr;
    auto &slot = commands_.producer_at(write_);
    slot.extended=extended;
    slot.operand=std::exchange(prepared_,nullptr);
    slot.clock = producer_clock_;
    slot.header = message.header;
    if (message.header.bytes) std::memcpy(slot.bytes(), message.data, message.header.bytes);
    ++write_;
    ++producer_position_;
    if (this == &g_render && qs_on()) {
        g_qs.posts.fetch_add(1, std::memory_order_relaxed);
        g_qs.bytes.fetch_add(sizeof(Header) + message.header.bytes, std::memory_order_relaxed);
    }
    if constexpr (!Defer) {
        if (!holding_ || write_ - published_ >= kBatchMessages) publish();
    }
    return true;
}

void Ring::post(Message message) {
    if (!put<true>(message)) throw std::logic_error("render queue has not started");
}

bool Ring::try_post(Message message,Admission admission) noexcept {
    // A new page can allocate even below the admission limit. Refusal must
    // not publish anything, including on allocation failure. On an elastic
    // journal the required put never enters wait_for_space.
    try { return elastic_ && admission==Admission::owned ? put<true>(message) : put<false>(message); }
    catch (const std::bad_alloc &) { return false; }
}

Ring::HeldMarker Ring::try_hold_owned(Message message) noexcept {
    try {
        if(!(elastic_ ? put<true,true>(message) : put<false,true>(message)))return {};
    } catch(const std::bad_alloc &) {return {};}
    hold();
    return {write_,commands_.producer_cursor()};
}

std::uint64_t Ring::defer_post(Message message) {
    return put<true, true>(message) ? write_ : 0;
}

bool Ring::replace_deferred(std::uint64_t receipt,Message message) noexcept {
    if(!can_extend(receipt))return false;
    auto &slot=commands_.producer_existing(receipt-1);
    if(slot.header.bytes)return false;
    if(message.header.bytes>Slot::inline_size) {
        try {slot.extended=prepare_extended(receipt-1);}
        catch(const std::bad_alloc &) {return false;}
    }
    slot.header=message.header;
    if(message.header.bytes)std::memcpy(slot.bytes(),message.data,message.header.bytes);
    if(this==&g_render && qs_on())g_qs.bytes.fetch_add(message.header.bytes,std::memory_order_relaxed);
    return true;
}

void Ring::publish_vblank(std::uint32_t frame) {
    if (!active()) throw std::logic_error("render queue has not started");
    flush();
    // The frame can jump at restore. Publish its independent refresh count
    // with it. Odd revisions denote the short interval between field writes.
    producer_clock_.revision+=2;
    producer_clock_.frame=frame;
    ++producer_position_;
    clock_.store(producer_clock_.revision-1,std::memory_order_seq_cst);
    clock_frame_.store(frame,std::memory_order_seq_cst);
    clock_.store(producer_clock_.revision,std::memory_order_seq_cst);
    wake();
}

void Ring::seal(std::unique_ptr<Picture> picture) {
    if (!active() || !picture) throw std::logic_error("invalid source seal");
    // Reserve independently of the consumer. Even an idle work journal
    // can have many exact source observations at the same prefix.
    auto &slot = source_history_.producer_at(sealed_pictures_);
    flush();
    picture->after_work = write_;
    picture->clock = producer_clock_;
    slot = std::move(picture);
    ++producer_position_;
    pictures_.store(++sealed_pictures_, std::memory_order_release);
    wake();
}

bool Ring::append_image_retirement(std::uint64_t receipt,std::uint64_t object) noexcept {
    if (!can_extend(receipt)) return false;
    auto &slot=commands_.producer_existing(receipt-1);
    const auto prior=slot.header.bytes;
    const auto total=prior+sizeof object;
    if (slot.header.type!=kImageRetire || total>Message::max_payload) return false;
    if(prior<=Slot::inline_size && total>Slot::inline_size) {
        try {slot.extended=prepare_extended(receipt-1);}
        catch(const std::bad_alloc &) {return false;}
        std::memcpy(slot.extended,slot.small.data(),prior);
    }
    slot.header.bytes=static_cast<std::uint32_t>(total);
    std::memcpy(slot.bytes()+prior,&object,sizeof object);
    if (this==&g_render && qs_on()) g_qs.bytes.fetch_add(sizeof object,std::memory_order_relaxed);
    return true;
}

void Ring::publish() {
    if (this == &g_render && qs_on()) g_qs.publishes.fetch_add(1, std::memory_order_relaxed);
    published_ = write_;
    head_.store(write_, std::memory_order_seq_cst);
    if (consumer_waiting_.load(std::memory_order_seq_cst)) [[unlikely]] {
        if (const auto waiting = consumer_waiting_.exchange(0)) {
            posted_.fetch_add(1);
            if (this == &g_render && qs_on()) g_qs.notifies.fetch_add(1, std::memory_order_relaxed);
            notify_consumer(waiting);
        }
    }
}

// The ring is full: publish what is written (the consumer must see it to make room) and sleep until the tail reaches `until_tail`.
// The consumer checks producer_waiting_ after each pop with a plain load (no fence there), and with a seq_cst one whenever it finds the
// ring empty or goes to sleep; a wake missed between the two costs at most the 1 ms the sleep is bounded by, and needs the whole ring
// unread.
void Ring::wait_for_space(std::uint64_t until_tail) {
    const char *route = this != &g_render ? "private-ring" :
        g_role == Role::Emulation ? "ee-to-render" : "render-loopback";
    const hitch_history::Scope pressure("producer-backpressure", route, 0, until_tail, write_);
    const bool stats = this == &g_render && qs_on();
    const bool trace = tail_trace::defer_slow_steps();
    const auto begin = stats || trace ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (write_ != published_) publish();
    for (;;) {
        const std::uint32_t seen = freed_.load(std::memory_order_acquire);
        producer_waiting_.store(1, std::memory_order_seq_cst);
        tail_seen_ = tail_.load(std::memory_order_seq_cst);
        if (tail_seen_ >= until_tail) break;
#if defined(__linux__) || defined(_WIN32)
        futex_wait(freed_, seen, 1);
#else
        (void)seen;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
#endif
    }
    producer_waiting_.store(0, std::memory_order_relaxed);
    if (!stats && !trace) return;
    const auto end = tail_trace::Clock::now();
    if (stats) {
        auto &q = g_qs;
        q.full_waits.fetch_add(1);
        q.full_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(end-begin).count());
    }
    if (trace && end-begin >= std::chrono::milliseconds(1)) {
        // Producer pressure is not a source frame or GPU execution interval.
        // Correlate its monotonic interval with frame ACKs after capture.
        tail_trace::slow_journal().add("producer-backpressure",route,0,0,0,begin,end);
    }
}

void Ring::wake_producer() {
    if (producer_waiting_.exchange(0)) {
        freed_.fetch_add(1);
        notify_ring_waiter(freed_);
    }
}

bool Ring::peek(Header &header, const std::uint8_t *&payload) {
    if (!active()) return false;
    if (!serving_clock_ && !serving_picture_) {
        Clock clock{clock_seen_,0};
        if (read_ == head_seen_) {
            // Acquire the trailing clock before looking for ordered work. If the
            // clock was produced later than a command, that command is visible.
            const auto revision=clock_.load(std::memory_order_seq_cst);
            if(revision!=clock_seen_ && !(revision&1)) {
                const auto frame=clock_frame_.load(std::memory_order_seq_cst);
                if(clock_.load(std::memory_order_seq_cst)==revision)clock={revision,frame};
            }
            head_seen_ = head_.load(std::memory_order_acquire);
        }
        // A head that includes work after a source synchronizes with its
        // publication as well. Sources at this prefix precede the next slot.
        Picture *picture = nullptr;
        if (consumed_pictures_ != pictures_.load(std::memory_order_acquire)) {
            auto *next = source_history_.consumer_at(consumed_pictures_).get();
            if (next->after_work == read_) picture = next;
        }
        if (picture) clock = picture->clock;
        else if (read_ != head_seen_) clock = commands_.consumer_at(read_).clock;
        // No renderer command or source could observe a clock between this
        // prefix and its predecessor. Only the latest edge needs to flush it.
        // A flush that already started retains the exact edge across retries.
        if (clock.revision != clock_seen_) serving_clock_ = clock;
        else serving_picture_ = picture;
    }
    if (serving_clock_) {
        header = {kVblank, 0, serving_clock_->frame, 0};
        payload = nullptr;
        return true;
    }
    if (serving_picture_) {
        header = serving_picture_->header;
        payload = nullptr;
        return true;
    }
    if (read_ == head_seen_) {
        if (producer_waiting_.load(std::memory_order_relaxed)) [[unlikely]] wake_producer();
        return false;
    }
    auto &slot = commands_.consumer_at(read_);
    header = slot.header;
    payload = slot.bytes();
    return true;
}

void Ring::pop() {
    ++consumer_position_;
    if (serving_clock_) {
        clock_seen_ = serving_clock_->revision;
        serving_clock_.reset();
        clock_done_.store(clock_seen_, std::memory_order_release);
        return;
    }
    if (serving_picture_) {
        source_history_.consumer_at(consumed_pictures_).reset();
        serving_picture_ = nullptr;
        pictures_done_.store(++consumed_pictures_, std::memory_order_release);
        return;
    }
    // Retire transport ownership at the marker, even at an idle page tail.
    // A partial delivery still owns its cell until it actually calls pop().
    if(auto *cell=commands_.consumer_at(read_).operand)commands_.retire_operand(cell);
    ++read_;
    tail_.store(read_, std::memory_order_release);
    if (producer_waiting_.load(std::memory_order_relaxed)) [[unlikely]] wake_producer();
}

void Ring::wake() {
    posted_.fetch_add(1);
    if (const auto waiting = consumer_waiting_.exchange(0)) notify_consumer(waiting);
}

void Ring::notify_consumer([[maybe_unused]] std::uint32_t waiting) {
#ifdef _WIN32
    if (waiting == 2) {
        // The consumer initialized this persistent handle before publishing
        // the precise-wait flag. Its acquire exchange owns this notification.
        SetEvent(deadline_wait_->wake);
        return;
    }
#endif
    notify_ring_waiter(posted_);
}

bool Ring::wait_for_deadline(std::chrono::steady_clock::time_point deadline,
                             std::uint32_t seen, bool held_marker, [[maybe_unused]] bool passive) {
    using Clock = std::chrono::steady_clock;
    if (wake_ticket() != seen || Clock::now() >= deadline) return true;
#ifdef _WIN32
    // Allocate once on the consumer, never on the producer or per message.
    if (!deadline_wait_) deadline_wait_ = std::make_unique<DeadlineWait>();
    if (!deadline_wait_->wake || !deadline_wait_->timer.available()) return false;
    // Reset before arming and checking the ticket. A signal between the
    // caller's observation and arming is caught below; one after it sets the
    // event. An old timer signal is replaced by SetWaitableTimer.
    ResetEvent(deadline_wait_->wake);
#elif !defined(__linux__)
    (void)held_marker;
    return false;
#endif
    consumer_waiting_.store(2,std::memory_order_seq_cst);
    if (producer_waiting_.load(std::memory_order_seq_cst)) wake_producer();
    head_seen_ = head_.load(std::memory_order_seq_cst);
    const auto interrupted = [&] {
        return wake_ticket()!=seen || (!held_marker && (head_seen_!=read_ || boundary_pending()));
    };
    bool supported = true;
    if (!interrupted()) {
        const bool stats = this == &g_render && qs_on();
        const auto begin = stats ? now_us() : 0;
#ifdef _WIN32
        if (passive) {
            using TimerTick = std::chrono::duration<std::int64_t,std::ratio<1,10'000'000>>;
            const auto remaining=std::chrono::ceil<TimerTick>(deadline-Clock::now()).count();
            if (remaining>0) supported=deadline_wait_->timer.block(remaining,deadline_wait_->wake);
        } else {
            const auto nanoseconds = [](Clock::time_point value) {
                return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count());
            };
            supported = host_simulation::try_wait_for_deadline(nanoseconds(deadline),1'000'000'000,
                [&] { return nanoseconds(Clock::now()); },
                [&](std::int64_t duration) { return deadline_wait_->timer.block(duration,deadline_wait_->wake); },
                [] { YieldProcessor(); },interrupted);
        }
#elif defined(__linux__)
        const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-Clock::now()).count();
        if (remaining>0) {
            const timespec timeout{static_cast<time_t>(remaining/1'000'000'000),static_cast<long>(remaining%1'000'000'000)};
            syscall(SYS_futex,reinterpret_cast<std::uint32_t *>(&posted_),FUTEX_WAIT_PRIVATE,seen,&timeout,nullptr,0);
        }
#endif
        if (stats) {
            auto &q = g_qs;
            q.sleeps.fetch_add(1,std::memory_order_relaxed);
            q.sleep_us.fetch_add(now_us()-begin,std::memory_order_relaxed);
        }
    }
    consumer_waiting_.store(0,std::memory_order_relaxed);
    return supported;
}

// Looking for new work for a few microseconds before going to sleep: a sleep and the wake-up of the other thread are two system calls
// PS2_SPIN_US=<n> sets how long to spin. The default is 0 (off).
static int spin_us() {
    static const int us = [] {
        const char *text = std::getenv("PS2_SPIN_US");
        return text ? std::atoi(text) : 0;
    }();
    return us;
}

void Ring::wait_for_work(int timeout_ms) {
    wait_for_work(timeout_ms,wake_ticket());
}

void Ring::wait_for_work(int timeout_ms, std::uint32_t seen) {
    if (wake_ticket() != seen) return;
#if (defined(__linux__) || defined(_WIN32))
    if (const int us = spin_us(); us > 0) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
        do {
            if (head_.load(std::memory_order_acquire) != read_ || boundary_pending()) return;
            for (int i = 0; i < 16; ++i) {
#if defined(__x86_64__) || defined(_M_X64)
                __builtin_ia32_pause();
#endif
            }
        } while (std::chrono::steady_clock::now() < until);
    }
#endif
    // The other half of the pair in publish(): the flag store and the head load are seq_cst, so either the producer sees the flag
    // and wakes this thread, or this sees its new head and does not sleep.
    consumer_waiting_.store(1, std::memory_order_seq_cst);
    if (producer_waiting_.load(std::memory_order_seq_cst)) wake_producer();
    head_seen_ = head_.load(std::memory_order_seq_cst);
    if (head_seen_ != read_ || boundary_pending() || wake_ticket() != seen) {
        consumer_waiting_.store(0, std::memory_order_relaxed);
        return;
    }
#if defined(__linux__) || defined(_WIN32)
    if (this == &g_render && qs_on()) {
        QStats &q = g_qs;
        const std::uint64_t t0 = now_us();
        futex_wait(posted_, seen, timeout_ms);
        const std::uint64_t t1 = now_us();
        q.sleeps.fetch_add(1);
        q.sleep_us.fetch_add(t1 - t0);
        if (t1 - q.last_print > 2000000) {
            if (q.last_print) std::fprintf(stderr, "[queue render] per second: posts %llu (published %llu times), MB %.1f, consumer sleeps %llu (%.0f ms asleep), wakes sent %llu, producer stalls %llu (%.0f ms)\n",
                (unsigned long long)(q.posts.exchange(0) / 2), (unsigned long long)(q.publishes.exchange(0) / 2), q.bytes.exchange(0) / 2.0 / 1048576.0, (unsigned long long)(q.sleeps.exchange(0) / 2), q.sleep_us.exchange(0) / 2000.0, (unsigned long long)(q.notifies.exchange(0) / 2), (unsigned long long)(q.full_waits.exchange(0) / 2), q.full_us.exchange(0) / 2000.0);
            q.last_print = t1;
        }
    } else {
        futex_wait(posted_, seen, timeout_ms);
    }
#else
    (void)seen;
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 1)));
#endif
    consumer_waiting_.store(0, std::memory_order_relaxed);   // awake (woken, timed out or never asleep): no wake needed until the next sleep
}

}

#include "ps2/hitch.hpp"

namespace ps2::hitch {

double thread_cpu_ms() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0.0;
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e4;
#elif defined(CLOCK_THREAD_CPUTIME_ID)
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) return 0.0;
    return static_cast<double>(time.tv_sec) * 1000.0 + static_cast<double>(time.tv_nsec) / 1e6;
#else
    return 0.0;
#endif
}

}  // namespace ps2::hitch
