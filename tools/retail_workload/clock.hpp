#pragma once
#include "../../../native/at1_sha256.hpp"
#include <atomic>
#include <chrono>
#include <time.h>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace at1::workload_clock {
inline void fail(const char *message) {
    std::fprintf(stderr, "[game-clock-replay] %s\n", message);
    std::fflush(stderr);
    std::abort();
}
// Only CPU consumed on the calling thread counts against wait4 process time.
// Keep the source clock and its wake deadline intact on both arms.
inline std::atomic<unsigned long long> limiter_cpu_ns{};
struct LimiterWait {
    static unsigned long long now() {
        timespec value{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &value)) fail("cannot read thread CPU clock");
        return static_cast<unsigned long long>(value.tv_sec) * 1000000000ull + value.tv_nsec;
    }
    unsigned long long start = now();
    ~LimiterWait() { limiter_cpu_ns.fetch_add(now() - start, std::memory_order_relaxed); }
};

// Each row identifies one real output acknowledged by the original Vulkan presenter.
struct Image {
    unsigned long long source, epoch;
    long long game_ns;
};
struct Images {
    std::vector<Image> schedule;
    std::size_t i = 0;
    bool active = false;
    Images() {
        if (const auto *name = std::getenv("AT1_TEST_VISUAL_REPLAY")) {
            active = true;
            auto *f = std::fopen(name, "r");
            if (!f) fail("cannot open recorded image clock");
            Image row{};
            int fields;
            while ((fields = std::fscanf(f, "%llu %llu %lld", &row.source, &row.epoch, &row.game_ns)) == 3) {
                if (!schedule.empty() && row.source < schedule.back().source) fail("source clock decreased");
                schedule.push_back(row);
            }
            if (fields != EOF || std::ferror(f) || schedule.empty()) fail("invalid recorded image clock");
            std::fclose(f);
        }
    }
    bool due(unsigned long long source) const {
        if (!active || i == schedule.size()) return false;
        if (schedule[i].source < source) fail("recorded source was missed");
        return schedule[i].source == source;
    }
    void finish() const {
        if (active && i != schedule.size()) fail("incomplete recorded presents");
        if (active) std::fprintf(stderr, "[game-clock-replay] matched_present_count=%zu\n", i);
    }
};
inline std::atomic<unsigned long long> wsi_acquired{}, wsi_presented{}, wsi_returned{};
// SurfaceWorker owns one acquisition until Present or an explicit return.
// Keep its identity through take_image()/discard(), so an unrecorded return
// cannot be confused with a missing displayed image or counted twice.
struct WsiAcquisition {
    unsigned long long id{};
    const void *texture{};
    void acquired(const void *image) {
        if (id || texture) fail("WSI acquisition replaced before retirement");
        if (image) { texture = image; id = ++wsi_acquired; }
    }
    void require(const void *image) const {
        if (!id || !image || image != texture) fail("WSI retirement has no matching acquisition");
    }
    void presented(const void *image, bool success) {
        require(image);
        if (success) ++wsi_presented;
        id = 0; texture = nullptr;
    }
    void returned(const void *image, const char *phase, const char *reason) {
        require(image);
        const auto ordinal = ++wsi_returned;
        std::fprintf(stderr, "[workload-wsi-return] return=%llu acquisition=%llu phase=%s reason=%s\n",
                     ordinal, id, phase, reason);
        id = 0; texture = nullptr;
    }
};
inline Images &images() { static Images clock; return clock; }

// Replay the order and timestamps of SPU pushes, EE frame observations, and
// SDL requests. The real producer and device callback continue to own their work.
struct AudioEvent {
    char kind;
    unsigned units;
    double now;
    unsigned long long checksum;
};
struct Audio {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<AudioEvent> events;
    std::size_t i = 0;
    const char *record = std::getenv("AT1_TEST_AUDIO_RECORD");
    const char *replay = std::getenv("AT1_TEST_AUDIO_REPLAY");
    bool checksum = std::getenv("AT1_TEST_AUDIO_VALIDATE") != nullptr;
    bool closing = false;
    unsigned long long delivered = 0;
    ::at1::identity::Sha256 stream_digest, producer_digest;
    Audio() {
        if (record && replay) fail("conflicting audio clocks");
        if (replay) {
            auto *f = std::fopen(replay, "r");
            if (!f) fail("cannot open recorded audio clock");
            AudioEvent e{};
            int fields;
            while ((fields = std::fscanf(f, " %c %u %la %llx", &e.kind, &e.units, &e.now, &e.checksum)) == 4) {
                if (e.kind != 'P' && e.kind != 'F' && e.kind != 'W' && e.kind != 'C') fail("unknown audio callback kind");
                events.push_back(e);
            }
            if (fields != EOF || std::ferror(f) || events.empty()) fail("invalid recorded audio clock");
            std::fclose(f);
        }
    }
    template<class F> void event(char kind, unsigned units, double now, unsigned char *pcm, F action, const void *spu_pcm = nullptr) {
        if (!record && !replay) { action(now); return; }
        std::unique_lock lock(mutex);
        if (replay) {
            const bool ready = changed.wait_for(lock, std::chrono::minutes(3), [&]{
                return closing || i == events.size() || events[i].kind == kind;
            });
            if (!ready) fail("timed out awaiting recorded audio event");
            if (i == events.size() || closing) {
                if (kind != 'C') fail("extra guest sound event");
                // The device may request another block after the last recorded one.
                // Wait until shutdown to avoid manufacturing callbacks during rest of the run.
                if (!changed.wait_for(lock, std::chrono::minutes(3), [&]{ return closing; }))
                    fail("device callback did not reach shutdown");
                std::memset(pcm, 0, units);
                return;
            }
            if (units != events[i].units) fail("audio block length differs");
            now = events[i].now;
        }
        action(now);
        unsigned long long hash = 0;
        if (kind == 'C') delivered += units;
        if ((record || checksum) && (kind == 'P' || kind == 'C')) {
            const unsigned char *bytes = kind == 'P' ? static_cast<const unsigned char *>(spu_pcm) : pcm;
            const std::size_t size = kind == 'P' ? std::size_t(units) * 4 : units;
            if (!bytes || !size) fail("missing actual PCM block");
            (kind == 'P' ? producer_digest : stream_digest).update({bytes, size});
            hash = 14695981039346656037ULL;
            for (std::size_t j=0; j<size; ++j) hash = (hash ^ bytes[j]) * 1099511628211ULL;
        }
        if (record) events.push_back({kind, units, now, hash});
        if (replay && checksum && hash != events[i].checksum) {
            std::fprintf(stderr,"[game-clock-replay] event=%zu kind=%c units=%u expected=%016llx actual=%016llx\n",
                         i,kind,units,events[i].checksum,hash);
            fail(kind == 'P' ? "emulated source PCM differs" : "rendered device PCM differs");
        }
        ++i;
        lock.unlock(); changed.notify_all();
    }
    void before_close() {
        if (!replay) return;
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock,std::chrono::minutes(3),[&]{return i == events.size();}))
            fail("native audio output did not deliver complete recording");
        closing = true;
        changed.notify_all();
    }
    void finish() const {
        if (record) {
            auto *f = std::fopen(record, "wx");
            if (!f) fail("cannot persist recorded audio clock");
            for (auto e : events) std::fprintf(f,"%c %u %a %llx\n",e.kind,e.units,e.now,e.checksum);
            if (std::fclose(f) != 0) fail("failed to save audio clock");
        }
        if (checksum || record) {
            std::fputs("[game-clock-replay] spu_pcm_sha256=", stderr);
            for (auto byte : producer_digest.finish()) std::fprintf(stderr, "%02x", unsigned(byte));
            std::fputc('\n', stderr);
            std::fputs("[game-clock-replay] pcm_sha256=", stderr);
            for (auto byte : stream_digest.finish()) std::fprintf(stderr, "%02x", unsigned(byte));
            std::fputc('\n', stderr);
        }
        if (replay || record)
            std::fprintf(stderr,"[game-clock-replay] audio_events=%zu delivered_bytes=%llu checked=%u\n",i,delivered,unsigned(checksum || record));
    }
};
inline Audio &audio() { static Audio clock; return clock; }
}

namespace host_window {
inline auto &audio_clock() { return ::at1::workload_clock::audio(); }
}
