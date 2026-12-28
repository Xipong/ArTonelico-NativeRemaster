#pragma once

#include "replay_digest.hpp"
#include "replay_journal.hpp"
#include "replay_queue.hpp"

namespace ps2::quick {

// A v1 checkpoint may need an outstanding device write. Reserve its position
// before accepting the observation, then resolve it in the original order.
class DeferredReplayWriter {
    const bool seekable_;
    ReplayJournal journal_;
    DigestSequence digests_;

public:
    explicit DeferredReplayWriter(bool seekable) : seekable_(seekable) {}

    void write(std::FILE *file,std::optional<FrameDigest> &sample,const std::string &text,
               std::optional<ReplayDrain> flush) {
        const auto emit=[&](std::uint64_t frame,std::uint64_t chain) {
            if(frame%kCheckEvery==0 && !journal_.complete(file,frame,replay_checkpoint(chain)))
                replay_io_error("update checkpoint in");
        };
        if(sample) {
            journal_.buffer+=text;
            if(sample->frame%kCheckEvery==0)journal_.checkpoint(sample->frame);
            digests_.accept(std::move(*sample),emit);
        }
        if(flush) {
            digests_.drain(*flush==ReplayDrain::required,emit);
            if(!sample)journal_.buffer+=text;
            if(!journal_.flush(file,seekable_))replay_io_error("write");
        }
    }
};

using AsyncReplayRecord=ReplayQueue<FrameDigest,DeferredReplayWriter>;

} // namespace ps2::quick
