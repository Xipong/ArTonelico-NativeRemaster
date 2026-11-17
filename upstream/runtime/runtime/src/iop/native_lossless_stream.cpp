#include "native_lossless_stream.hpp"
#include "native_cri_session.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace ps2::iop::native_music {
LosslessStream::LosslessStream(native_cri::Session &session,PcmSource &source)
    : session_(session),source_(source) {}
bool LosslessStream::owns_source() {
    if(!session_.ready() || session_.source_state()==native_cri::Session::SourceState::Idle ||
       session_.source_token()!=token_ ||
       (state_!=State::Stopping && !session_.source_lease_active(token_))) {
        block_.discard();state_=State::LostLease;return false;
    }
    return true;
}
bool LosslessStream::begin(TrackKey key,std::uint32_t status_ee) {
    if(state_==State::Streaming || state_==State::Draining || state_==State::Stopping)
        throw std::logic_error("lossless stream still owns a source");
    block_.discard(); // a new start never reuses a previous, uncommitted attempt
    const auto revision=source_.revision();
    std::optional<TrackDescription> metadata;
    try{metadata=source_.describe(key);}catch(...){return false;}
    if(source_.revision()!=revision || !metadata || !valid_stereo_source(*metadata))return false;
    const auto frames=metadata->loop?2048u:static_cast<std::uint32_t>(std::min<std::uint64_t>(2048,metadata->frame_count));
    if(!block_.prepare(source_,revision,key,0,frames,2048))return false;
    try{session_.begin_stereo_pcm(block_.samples(),status_ee);}
    catch(...){block_.discard();throw;}
    block_.discard();
    key_=key;paused_=false;source_revision_=revision;total_=metadata->frame_count;looping_=metadata->loop.has_value();
    token_=session_.source_token();cursor_=frames;
    state_=!looping_ && cursor_==total_?State::Draining:State::Streaming;
    return true;
}
std::optional<LosslessStream::Identity> LosslessStream::source_identity() const {
    if((state_!=State::Streaming && state_!=State::Draining) ||
       !session_.source_lease_active(token_) || source_.revision()!=source_revision_)return {};
    return Identity{key_,token_,source_revision_};
}
bool LosslessStream::controls_available() {
    if(state_!=State::Streaming && state_!=State::Draining)return false;
    if(!owns_source())return false;
    if(source_.revision()!=source_revision_) {
        block_.discard();session_.request_stop_source();state_=State::Failed;return false;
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
    block_.discard();session_.request_stop_source();state_=State::Stopping;
}
void LosslessStream::pump() {
    if(state_==State::Stopping) {
        if(!session_.ready()){state_=State::LostLease;return;}
        if(session_.source_state()==native_cri::Session::SourceState::Idle){state_=State::Complete;return;}
        owns_source();return;
    }
    if(state_!=State::Streaming && state_!=State::Draining)return;
    if(!owns_source())return;
    if(source_.revision()!=source_revision_) {
        block_.discard();session_.request_stop_source();state_=State::Failed;return;
    }
    if(paused_)return; // no file I/O or cursor movement while the source is gated
    if(state_==State::Draining) {
        const auto queued=session_.queued_source_bytes();
        if(!queued[0]&&!queued[1])stop();
        return;
    }
    const auto frames=looping_?256u:static_cast<std::uint32_t>(std::min<std::uint64_t>(256,total_-cursor_));
    if(cursor_>std::numeric_limits<std::uint64_t>::max()-frames ||
       !block_.prepare(source_,source_revision_,key_,cursor_,frames,256)) {
        // No invented fallback position: stop only our own source. The caller
        // decides how to recover from a file disappearing during active playback.
        block_.discard();session_.request_stop_source();state_=State::Failed;return;
    }
    if(!session_.refill_stereo_pcm(token_,block_.samples()))return;
    cursor_+=frames;block_.discard();
    if(!looping_ && cursor_==total_)state_=State::Draining;
}
}
