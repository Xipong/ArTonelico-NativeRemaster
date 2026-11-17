#include "native_lossless_stream.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace ps2::iop::native_music {
LosslessStream::LosslessStream(native_cri::Session &session,LosslessMusicCatalog &catalog)
    : session_(session),catalog_(catalog) {}
bool LosslessStream::read(std::uint32_t valid,std::uint32_t padded) {
    if(!valid || !catalog_.replace(key_,cursor_,std::span(left_).first(valid),std::span(right_).first(valid)))return false;
    for(std::uint32_t i=0;i<valid;++i){pcm_[i*2]=left_[i];pcm_[i*2+1]=right_[i];}
    std::fill(pcm_.begin()+valid*2,pcm_.begin()+padded*2,0);
    return true;
}
bool LosslessStream::owns_source() {
    if(!session_.ready() || session_.source_state()==native_cri::Session::SourceState::Idle ||
       session_.source_token()!=token_ ||
       (state_!=State::Stopping && !session_.source_lease_active(token_))) {
        state_=State::LostLease;return false;
    }
    return true;
}
bool LosslessStream::begin(TrackKey key,std::uint32_t status_ee) {
    if(state_==State::Streaming || state_==State::Draining || state_==State::Stopping)
        throw std::logic_error("lossless stream still owns a source");
    const auto metadata=catalog_.describe(key);
    if(!metadata || metadata->sample_rate!=48000 || metadata->channels!=2 || !metadata->frame_count)return false;
    key_=key;cursor_=0;paused_=false;catalog_revision_=catalog_.revision();total_=metadata->frame_count;looping_=metadata->loop.has_value();
    const auto frames=looping_?2048u:static_cast<std::uint32_t>(std::min<std::uint64_t>(2048,total_));
    if(!read(frames,2048))return false;
    session_.begin_stereo_pcm(pcm_,status_ee);
    token_=session_.source_token();cursor_=frames;
    state_=!looping_ && cursor_==total_?State::Draining:State::Streaming;
    return true;
}
std::optional<LosslessStream::Identity> LosslessStream::source_identity() const {
    if((state_!=State::Streaming && state_!=State::Draining) ||
       !session_.source_lease_active(token_) || catalog_.revision()!=catalog_revision_)return {};
    return Identity{key_,token_,catalog_revision_};
}
bool LosslessStream::controls_available() {
    if(state_!=State::Streaming && state_!=State::Draining)return false;
    if(!owns_source())return false;
    if(catalog_.revision()!=catalog_revision_) {
        session_.request_stop_source();state_=State::Failed;return false;
    }
    return true;
}
bool LosslessStream::set_paused(bool paused) {
    if(!controls_available() || !session_.set_source_paused(token_,paused))return false;
    paused_=paused;return true;
}
bool LosslessStream::set_volume(std::uint32_t gain) {
    return controls_available() && session_.set_source_volume(token_,gain);
}
void LosslessStream::stop() {
    if(state_!=State::Streaming && state_!=State::Draining)return;
    if(!owns_source())return;
    session_.request_stop_source();state_=State::Stopping;
}
void LosslessStream::pump() {
    if(state_==State::Stopping) {
        if(!session_.ready()){state_=State::LostLease;return;}
        if(session_.source_state()==native_cri::Session::SourceState::Idle){state_=State::Complete;return;}
        owns_source();return;
    }
    if(state_!=State::Streaming && state_!=State::Draining)return;
    if(!owns_source())return;
    if(catalog_.revision()!=catalog_revision_) {
        session_.request_stop_source();state_=State::Failed;return;
    }
    if(paused_)return; // no file I/O or cursor movement while the source is gated
    if(state_==State::Draining) {
        const auto queued=session_.queued_source_bytes();
        if(!queued[0]&&!queued[1])stop();
        return;
    }
    const auto frames=looping_?256u:static_cast<std::uint32_t>(std::min<std::uint64_t>(256,total_-cursor_));
    if(cursor_>std::numeric_limits<std::uint64_t>::max()-frames || !read(frames,256)) {
        // No invented fallback position: stop only our own source. The caller
        // decides how to recover from a file disappearing during active playback.
        session_.request_stop_source();state_=State::Failed;return;
    }
    if(!session_.refill_stereo_pcm(token_,std::span(pcm_).first(512)))return;
    cursor_+=frames;
    if(!looping_ && cursor_==total_)state_=State::Draining;
}
}
