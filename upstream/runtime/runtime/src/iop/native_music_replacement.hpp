#pragma once
#include "native_music_source.hpp"
#include "at1_audio_contract.hpp"

namespace ps2::iop::native_music {
// Connect a native PCM source to the existing, source-qualified game hook.
// The source and this object must outlive the registered callback. Configure or
// replace only with EE stopped; calls belong to the serialized producer owner.
class GamePcmReplacement final {
public:
    explicit GamePcmReplacement(PcmSource &source,bool allow_source_bound_loops=false)
        : source_(source),revision_(source.revision()),allow_loops_(allow_source_bound_loops) {}
    GamePcmReplacement(const GamePcmReplacement &)=delete;
    GamePcmReplacement &operator=(const GamePcmReplacement &)=delete;

    // Output spans are the adapter's staging storage, never guest PCM. The
    // adapter alone commits successful reads. Source edits during a read revoke
    // this binding; no old cue may silently continue in the new revision.
    bool provide(const at1_native_music::ReplacementRequest &request) noexcept {
        try {
            if(source_.revision()!=revision_ || request.archive!=0)return false;
            const TrackKey key{request.archive,request.member};
            const auto info=source_.describe(key);
            if(source_.revision()!=revision_ || !info || !valid_stereo_source(*info) ||
               info->sample_rate!=request.sample_rate || info->frame_count!=request.total_frames ||
               (info->loop ? (!allow_loops_ || info->loop->begin!=request.loop_begin || info->loop->end!=request.loop_end)
                           : (request.loop_begin || request.loop_end)))return false;
            if(request.phase==at1_native_music::ReplacementPhase::Header)
                return !request.original_header.empty(); // the adapter validates the retail header
            if(request.phase!=at1_native_music::ReplacementPhase::Pcm || request.left.empty() ||
               request.left.size()!=request.right.size() || request.left.size()>PcmSource::max_block_frames)return false;
            const auto left=reinterpret_cast<std::uintptr_t>(request.left.data());
            const auto right=reinterpret_cast<std::uintptr_t>(request.right.data());
            if(left<right ? right-left<request.left.size_bytes() : left-right<request.left.size_bytes())return false;
            if(!info->loop && (request.frame_offset>info->frame_count ||
                              request.left.size()>info->frame_count-request.frame_offset))return false;
            return source_.replace(key,request.frame_offset,request.left,request.right) &&
                   source_.revision()==revision_;
        } catch(...) { return false; }
    }
    static bool callback(void *context,const at1_native_music::ReplacementRequest &request) noexcept {
        return context && static_cast<GamePcmReplacement *>(context)->provide(request);
    }
private:
    PcmSource &source_;
    const std::uint64_t revision_;
    const bool allow_loops_;
};
}
