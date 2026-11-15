#pragma once

// Private, measurement-only. No guest data, paths, pixels or env contents logged.
// PS2_READBACK_PROFILE=first:last: decimal inclusive EE frames, at most 64.
// FIFO kVblank labels render work; async/post tokens retain their origin frame.
// n/sum/min/max per metric. *_ns are overlapping WALL intervals, NOT CPU/GPU
// time: in particular EE post-wake, render exact, GPU wait and post job overlap.
// map_observed_ns is MapAsync -> first render observation, not callback latency.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace ps2::gs::readback_profile {
constexpr unsigned kFrames = 64, kLanes = 3;
enum Lane : unsigned { EE, Render, Post };
struct Config { std::uint64_t first = 0, last = 0; bool on = false; };
inline Config parse(const char *text) {
    Config c;
    if (!text || !*text) return c;
    auto number = [](const char *&p, std::uint64_t &n) {
        const char *begin = p;
        while (*p >= '0' && *p <= '9') {
            const unsigned digit = static_cast<unsigned>(*p++ - '0');
            if (n > (std::numeric_limits<std::uint32_t>::max() - digit) / 10) return false;
            n = n * 10 + digit;
        }
        return p != begin;
    };
    if (!number(text, c.first) || *text++ != ':' || !number(text, c.last) || *text ||
        c.last < c.first || c.last - c.first >= kFrames) return {};
    c.on = true;
    return c;
}
inline const Config config = [] {
    const char *text = std::getenv("PS2_READBACK_PROFILE");
    const Config c = parse(text);
    if (text && *text && !c.on)
        std::fprintf(stderr, "[readback-profile] invalid interval: decimal first:last, inclusive, <=64 frames, uint32 bounds; disabled\n");
    return c;
}();

#define RB_METRICS(X) \
    X(ee_read) X(qwords) X(fifo_bytes) X(ee_external) X(ee_direct) X(ee_depth) X(ee_cache_hit) X(ee_barrier) \
    X(ee_post_wake_ns) X(render_download) X(render_async_refresh) X(render_external) \
    X(render_source_ns) X(render_exact_ns) X(render_pack_ns) X(packed_bytes) X(render_notify_ns) \
    X(source) X(source_useful_bytes) X(source_psm) X(source_width) X(source_height) \
    X(range_first) X(range_bytes) X(source_invalid_full) X(source_sync) X(source_async) X(exact_fallback) \
    X(gpu_sync) X(gpu_async_attempt) X(gpu_async_accept) X(gpu_async_busy) X(gpu_bytes) X(gpu_offset) \
    X(resolve_words) X(gpu_scale) X(submit_mode) X(submit_posted) X(queue_submit) X(profile_route) X(serial) X(finish_missing) X(finish_serial_mismatch) \
    X(async_map_failure) X(async_finish_success) X(sync_null_map) X(async_null_map) X(sync_map_failure) \
    X(page_cache_hit_sync) X(page_cache_hit_async) X(page_cache_miss) X(page_cache_refused) X(page_cache_insert) \
    X(physical_maps) X(physical_map_bytes) \
    X(gpu_prepare_ns) X(gpu_drain_before_ns) X(submit_drain_ns) X(gpu_submit_ns) X(gpu_drain_after_ns) \
    X(sync_map_wait_ns) X(async_wait_ns) X(map_observed_ns) X(copy_unmap_ns) X(pump_ns) \
    X(post_job_ns) X(post_writes_ns) X(finish_submit_ns) X(post_poll_ns)
enum Metric {
#define RB_ENUM(name) name,
    RB_METRICS(RB_ENUM)
#undef RB_ENUM
    kMetrics
};
inline constexpr const char *names[] = {
#define RB_NAME(name) #name,
    RB_METRICS(RB_NAME)
#undef RB_NAME
};
#undef RB_METRICS
struct Value {
    std::atomic<std::uint64_t> n{0}, sum{0}, min{~std::uint64_t{0}}, max{0};
};
struct Row { std::array<Value, kMetrics> values; };
struct Frame { std::array<Row, kLanes> lanes; };
inline std::array<Frame, kFrames> frames;
inline std::array<std::atomic<bool>, kLanes> flushed{};
inline thread_local std::uint64_t render_frame = 0;
struct Token { Row *row = nullptr; std::uint64_t frame = 0; explicit operator bool() const { return row != nullptr; } };
inline Token token(std::uint64_t frame, Lane lane) {
    if (!config.on || frame < config.first || frame > config.last) return {};
    return {&frames[frame - config.first].lanes[lane], frame};
}
inline Token render_token() { return config.on ? token(render_frame, Render) : Token{}; }
inline Token post_token(Token from) { return from ? token(from.frame, Post) : Token{}; }
inline void add(Token t, Metric metric, std::uint64_t value = 1) {
    if (!t) return;
    auto &v = t.row->values[metric];
    v.n.fetch_add(1, std::memory_order_relaxed);
    v.sum.fetch_add(value, std::memory_order_relaxed);
    auto low = v.min.load(std::memory_order_relaxed);
    while (value < low && !v.min.compare_exchange_weak(low, value, std::memory_order_relaxed)) {}
    auto high = v.max.load(std::memory_order_relaxed);
    while (value > high && !v.max.compare_exchange_weak(high, value, std::memory_order_relaxed)) {}
}
inline std::uint64_t clock_ns(Token t) {
    if (!t) return 0;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline void elapsed(Token t, Metric metric, std::uint64_t from) {
    if (t) add(t, metric, clock_ns(t) - from);
}
struct Scope {
    Token t; Metric metric; std::uint64_t from;
    Scope(Token t, Metric metric) : t(t), metric(metric), from(clock_ns(t)) {}
    ~Scope() { elapsed(t, metric, from); }
};
// No locks/fences/drains are added to the emulated pipeline. Atomics only make
// a session-stop snapshot safe if the owner has not reached its FIFO boundary.
inline void flush(Lane lane, const char *reason) {
    if (!config.on) return;
    if (flushed[lane].exchange(true)) return;
    const char *owner = lane == EE ? "ee" : lane == Render ? "render" : "post";
    for (std::uint64_t f = config.first; f <= config.last; ++f) {
        const auto &row = frames[f - config.first].lanes[lane];
        // Build one bounded row before I/O: no per-request output or new
        // pipeline mutex, and one fprintf keeps profiler rows from interleaving.
        std::array<char, kMetrics * 128 + 192> line{};
        std::size_t used = static_cast<std::size_t>(std::snprintf(line.data(), line.size(),
            "[readback-profile] frame=%llu owner=%s values=n/sum/min/max", static_cast<unsigned long long>(f), owner));
        for (unsigned m = 0; m < kMetrics; ++m) {
            const auto &v = row.values[m];
            const auto n = v.n.load(std::memory_order_relaxed);
            if (!n) continue;
            const int wrote = std::snprintf(line.data() + used, line.size() - used, " %s=%llu/%llu/%llu/%llu", names[m], static_cast<unsigned long long>(n),
                static_cast<unsigned long long>(v.sum.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(v.min.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(v.max.load(std::memory_order_relaxed)));
            if (wrote < 0 || static_cast<std::size_t>(wrote) >= line.size() - used) break;
            used += static_cast<std::size_t>(wrote);
        }
        std::fprintf(stderr, "%s\n", line.data());
    }
    std::fprintf(stderr, "[readback-profile] terminal owner=%s reason=%s interval=%llu:%llu wall_ns_overlap_not_cpu_or_gpu=1 map_ready=render_observation_upper_bound\n",
        owner, reason, static_cast<unsigned long long>(config.first), static_cast<unsigned long long>(config.last));
    std::fflush(stderr);
}
inline void ee_boundary(std::uint64_t frame) {
    if (config.on && frame > config.last) flush(EE, "interval_complete");
}
inline void render_boundary(std::uint64_t frame) {
    if (!config.on) return;
    render_frame = frame;
    if (frame > config.last) { flush(Render, "fifo_interval_complete"); flush(Post, "fifo_interval_complete"); }
}
inline void session_stop() {
    // May precede outstanding render work: explicitly a partial snapshot, not
    // proof of completed maps. The normal interval FIFO flush is authoritative.
    flush(EE, "session_stop_snapshot"); flush(Render, "session_stop_snapshot"); flush(Post, "session_stop_snapshot");
}
} // namespace ps2::gs::readback_profile
