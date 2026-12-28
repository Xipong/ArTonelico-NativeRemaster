#pragma once

#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "replay_terms.hpp"
#include "payload_spool.hpp"
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ps2::quick {

// Capture CPU terms on this exact VBlank. A pending device write can supply
// its immutable part of the RAM slice later, without reading a later EE state.
struct FrameDigest {
    std::uint64_t frame;
    ReplayTerms suffix;
    std::uint64_t ram_hash{};
    std::optional<OwnedRamSnapshot> snapshot;
    PayloadSpool::Snapshot storage;

    std::size_t retained_bytes() const noexcept {return snapshot ? snapshot->retained_bytes() : 0;}

    std::uint64_t finish() {
        if (snapshot) {
            snapshot->restore_cpu(storage);
            const auto bytes = snapshot->resolve();
            ram_hash = hash_bytes(bytes.data(), bytes.size());
        }
        return finish_replay_digest(ram_hash,suffix);
    }
};

// Only the EE captures live RAM and registers. The returned observation
// owns every source byte needed by a later digest or spool writer.
inline FrameDigest capture_frame_digest(std::uint64_t frame) {
    constexpr auto size = kRamSize / kSlices;
    const auto address = static_cast<std::uint32_t>((frame % kSlices) * size);
    auto snapshot = snapshot_deferred_ram_region(address, size);
    const auto ram_hash = snapshot ? 0 : hash_bytes(ram_access_range(address, size), size);
    return FrameDigest{frame,capture_replay_terms(g_cpu,{g_spr,kScratchpadSize},now(),frame),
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
            run->storage=spool_.capture(run->terms);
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
    void sample(std::uint64_t frame,auto emit) {
        accept(capture_frame_digest(frame),emit);
    }
    void reset() {
        pending_.clear();
        chain_ = 0;
    }
};

} // namespace ps2::quick
