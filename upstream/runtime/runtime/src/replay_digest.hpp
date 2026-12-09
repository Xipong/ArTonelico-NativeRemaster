#pragma once

#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "payload_spool.hpp"
#include <variant>

#include <array>
#include <cstring>
#include <deque>
#include <string>
#include <utility>

namespace ps2::quick {

constexpr std::uint64_t kMul = 0x9E3779B97F4A7C15ull;

inline std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h = (h ^ v) * kMul;
    return h ^ (h >> 29);
}

// four independent lanes (a multiply each) so that a slice of memory costs a fraction of a millisecond
inline std::uint64_t hash_bytes(const void *data, std::size_t bytes) {
    const std::uint8_t *p = static_cast<const std::uint8_t *>(data);
    std::uint64_t h[4] = {1, 2, 3, 4};
    std::size_t i = 0;
    for (; i + 32 <= bytes; i += 32) {
        std::uint64_t w[4];
        std::memcpy(w, p + i, 32);
        for (int k = 0; k < 4; ++k) {
            h[k] = (h[k] ^ w[k]) * kMul;
            h[k] ^= h[k] >> 31;
        }
    }
    std::uint64_t r = bytes;
    for (; i < bytes; ++i) r = mix(r, p[i]);
    return mix(mix(mix(mix(r, h[0]), h[1]), h[2]), h[3]);
}

// Capture CPU terms on this exact VBlank. A pending device write can supply
// its immutable part of the RAM slice later, without reading a later EE state.
struct FrameDigest {
    std::uint64_t frame;
    std::array<std::uint64_t, 9> suffix;
    std::uint64_t ram_hash{};
    std::optional<OwnedRamSnapshot> snapshot;
    PayloadSpool::Snapshot storage;

    std::uint64_t finish() {
        if (snapshot) {
            snapshot->restore_cpu(storage);
            const auto bytes = snapshot->resolve();
            ram_hash = hash_bytes(bytes.data(), bytes.size());
        }
        auto digest = ram_hash;
        for (const auto term : suffix) digest = mix(digest, term);
        return digest;
    }
};

// Only the EE captures live RAM and registers. The returned observation
// owns every source byte needed by a later digest or spool writer.
inline FrameDigest capture_frame_digest(std::uint64_t frame,unsigned slices) {
    const auto size = kRamSize / slices;
    const auto address = static_cast<std::uint32_t>((frame % slices) * size);
    auto snapshot = snapshot_deferred_ram_region(address, size);
    const auto ram_hash = snapshot ? 0 : hash_bytes(ram_access_range(address, size), size);
    return FrameDigest{frame, {
        hash_bytes(g_spr, kScratchpadSize), hash_bytes(g_cpu.r, sizeof g_cpu.r),
        hash_bytes(&g_cpu.hi, sizeof g_cpu.hi), hash_bytes(&g_cpu.lo, sizeof g_cpu.lo),
        hash_bytes(g_cpu.f, sizeof g_cpu.f), g_cpu.sa, g_cpu.pc & ~kUnwind, now(), frame},
        ram_hash,std::move(snapshot),{}};
}

class DigestSequence {
    // While an older GPU result is outstanding, fully known frames only
    // need their final term and ordinal. Consecutive terms share one record.
    struct ReadyRun {
        std::uint64_t first;
        std::vector<std::uint64_t> terms;
        PayloadSpool::Snapshot storage;
        bool sealed{};
    };
    static constexpr std::size_t run_size=256;
    std::deque<std::variant<FrameDigest,ReadyRun>> pending_;
    PayloadSpool spool_;
    std::uint64_t chain_{};
    void emit_term(std::uint64_t frame,std::uint64_t term,auto &emit) {
        chain_=mix(chain_,term);
        emit(frame,chain_);
    }
    void append_ready(std::uint64_t frame,std::uint64_t term) {
        auto *run=std::get_if<ReadyRun>(&pending_.back());
        if(!run || run->sealed || run->first+run->terms.size()!=frame)
            run=&std::get<ReadyRun>(pending_.emplace_back(ReadyRun{frame,{},{},false}));
        run->terms.push_back(term);
        if(run->terms.size()==run_size) {
            run->storage=spool_.capture(run->terms,[](auto,auto write){write();});
            run->sealed=true;
        }
    }
    void append_sample(FrameDigest sample,auto &emit) {
        if(sample.snapshot && !sample.snapshot->ready()) {
            sample.storage=sample.snapshot->retain_cpu(spool_);
            pending_.emplace_back(std::move(sample));
        } else if(pending_.empty())emit_term(sample.frame,sample.finish(),emit);
        else append_ready(sample.frame,sample.finish());
    }
public:
    explicit DigestSequence(std::size_t resident_bytes=kRamSize)
        :spool_(resident_bytes,kRamSize) {}
    std::uint64_t chain() const {return chain_;}
    void drain(bool required,auto emit) {
        while(!pending_.empty()) {
            if(auto *sample=std::get_if<FrameDigest>(&pending_.front())) {
                if(!required && !sample->snapshot->ready())break;
                emit_term(sample->frame,sample->finish(),emit);
            } else {
                auto &run=std::get<ReadyRun>(pending_.front());
                run.storage.restore(run.terms);
                for(std::size_t i=0;i<run.terms.size();++i)emit_term(run.first+i,run.terms[i],emit);
            }
            pending_.pop_front();
        }
    }
    void accept(FrameDigest sample,auto emit) {
        if(!pending_.empty())drain(false,emit);
        append_sample(std::move(sample),emit);
    }
    void sample(std::uint64_t frame,unsigned slices,auto emit) {
        if(!pending_.empty())drain(false,emit);
        append_sample(capture_frame_digest(frame,slices),emit);
    }
    void reset() {
        pending_.clear();
        chain_ = 0;
    }
};

} // namespace ps2::quick
