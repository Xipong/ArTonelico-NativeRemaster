// Exercise the production stream scheduler with a deterministic transport double.
// This does not qualify CRI/IRX/mixer behavior; the retail Session fixture does.
#include "native_lossless_stream.hpp"
#include "native_cri_session.hpp"
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace ps2::iop;
namespace fixture {
struct Transport {
    bool ready=true,full=true,reject_begin=true,stopped=false;
    unsigned begins=0,attempts=0,accepted=0,stops=0;
    std::uint64_t token=0;
    native_cri::Session::SourceState state=native_cri::Session::SourceState::Idle;
    std::vector<std::int16_t> published;
};
Transport *transport;
}
namespace ps2::iop::native_cri {
struct Session::Impl : fixture::Transport {};
Session::Session(std::span<std::uint8_t>,Clock):impl_(std::make_unique<Impl>()){fixture::transport=impl_.get();}
Session::~Session()=default;
bool Session::ready() const{return impl_->ready;}
Session::SourceState Session::source_state() const{return impl_->state;}
std::uint64_t Session::source_token() const{return impl_->token;}
bool Session::source_lease_active(std::uint64_t token) const{return ready()&&source_state()!=SourceState::Idle&&!impl_->stopped&&token==impl_->token;}
void Session::begin_stereo_pcm(std::span<const std::int16_t> pcm,std::uint32_t) {
    ++impl_->begins;if(impl_->reject_begin)throw std::runtime_error("transport rejects start");
    assert(source_state()==SourceState::Idle&&pcm.size()==4096);
    impl_->published.assign(pcm.begin(),pcm.end());impl_->stopped=false;++impl_->token;impl_->state=SourceState::Playing;
}
bool Session::refill_stereo_pcm(std::uint64_t token,std::span<const std::int16_t> pcm) {
    assert(source_lease_active(token)&&pcm.size()==512);++impl_->attempts;
    if(impl_->full)return false;
    impl_->published.insert(impl_->published.end(),pcm.begin(),pcm.end());++impl_->accepted;return true;
}
void Session::request_stop_source(){assert(source_state()!=SourceState::Idle);impl_->stopped=true;impl_->state=SourceState::AwaitingStop;++impl_->stops;}
bool Session::set_source_paused(std::uint64_t token,bool paused){assert(source_lease_active(token));impl_->state=paused?SourceState::Paused:SourceState::Playing;return true;}
bool Session::set_source_volume(std::uint64_t token,std::uint32_t){assert(source_lease_active(token));return true;}
std::array<std::uint32_t,2> Session::queued_source_bytes(){return {0,0};}
}
namespace {
struct Source final : native_music::PcmSource {
    mutable std::uint64_t epoch=1;
    std::uint64_t frames=3000;
    unsigned reads=0;
    bool edit_description=false,edit_read=false,throw_read=false;
    std::uint64_t revision() const noexcept override{return epoch;}
    std::optional<native_music::TrackDescription> describe(native_music::TrackKey) const override {
        if(edit_description)++epoch;
        return native_music::TrackDescription{48000,2,frames,{},16};
    }
    bool replace(native_music::TrackKey,std::uint64_t at,std::span<std::int16_t> left,std::span<std::int16_t> right) override {
        ++reads;for(std::size_t i=0;i<left.size();++i){left[i]=std::int16_t(at+i+1);right[i]=-left[i];}
        if(edit_read)++epoch;
        if(throw_read)throw std::runtime_error("decoder failed");
        return true;
    }
};
}
int main() {
    native_cri::Session session({},[]{return 0;});Source source;
    native_music::LosslessStream stream(session,source);auto &transport=*fixture::transport;
    try{stream.begin({0,17},0x4000);assert(false);}catch(const std::runtime_error&){}
    assert(source.reads==1&&stream.state()==native_music::LosslessStream::State::Idle);
    transport.reject_begin=false;assert(stream.begin({0,17},0x4000));
    assert(source.reads==2&&stream.submitted_frames()==2048); // new attempt rereads
    for(unsigned n=0;n<1000;++n)stream.pump();
    assert(source.reads==3&&transport.attempts==1000&&transport.accepted==0&&stream.submitted_frames()==2048);
    assert(stream.set_paused(true));stream.pump();assert(source.reads==3&&transport.attempts==1000);
    assert(stream.set_paused(false));transport.full=false;stream.pump();
    assert(source.reads==3&&transport.accepted==1&&stream.submitted_frames()==2304);
    for(unsigned frame=0;frame<2304;++frame)assert(transport.published[frame*2]==int(frame+1)&&transport.published[frame*2+1]==-int(frame+1));
    transport.full=true;stream.pump();assert(source.reads==4);
    ++source.epoch;stream.pump();
    assert(stream.state()==native_music::LosslessStream::State::Failed&&transport.stops==1&&transport.accepted==1);
    transport.state=native_cri::Session::SourceState::Idle;
    source.edit_description=true;assert(!stream.begin({0,17},0x4000));source.edit_description=false;
    source.edit_read=true;assert(!stream.begin({0,17},0x4000));source.edit_read=false;
    assert(transport.begins==2); // both changed sources rejected before native start
    source.frames=1;assert(stream.begin({0,17},0x4000));
    assert(stream.submitted_frames()==1&&transport.published[0]==1&&transport.published[1]==-1);
    for(unsigned i=2;i<4096;++i)assert(transport.published[i]==0);
    stream.pump();assert(stream.state()==native_music::LosslessStream::State::Stopping);
    transport.state=native_cri::Session::SourceState::Idle;stream.pump();
    assert(stream.state()==native_music::LosslessStream::State::Complete);
    source.frames=3000;assert(stream.begin({0,17},0x4000));source.throw_read=true;stream.pump();
    assert(stream.state()==native_music::LosslessStream::State::Failed&&transport.stops==3);
    std::cout<<"native stream scheduler: rejected start, backpressure, pause, revocation and EOF PASS\n";
}
