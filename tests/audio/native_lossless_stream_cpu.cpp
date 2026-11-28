#include "native_lossless_stream.hpp"
#include "native_cri_session.hpp"
#include "native_lossless_music.hpp"
#include "native_game_music_control.hpp"
#include "cri_adxi_descriptor.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <iostream>
#include <vector>
using namespace ps2::iop;
int main(int argc,char**argv) {
    assert(argc==3);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<std::uint8_t> image{std::istreambuf_iterator<char>(file),{}};
    std::vector<std::uint8_t> ram(32u<<20);
    std::uint64_t clock=0;
    auto session=std::make_shared<native_cri::Session>(ram,[&]{return clock;});
    session->start(descriptor(image));session->initialize_outputs_48k();
    native_music::LosslessMusicCatalog catalog;
    assert(catalog.load_manifest(argv[2]));
    native_music::LosslessStream stream(*session,catalog);
    assert(!stream.begin({0,999},0x4000));
    std::vector<std::int16_t> pcm(32768),audible;
    for(const unsigned count:{1u,255u,13213u}) {
        session->stop_output(0);session->start_output(0);session->take_pcm(pcm);
        assert(stream.begin({0,count},0x4000));
        audible.clear();
        for(unsigned step=0;step<512;++step) {
            clock+=6144u*64u;
            auto received=session->take_pcm(pcm);
            for(std::size_t i=0;i<received;++i) {
                if(pcm[i*2]||pcm[i*2+1]) {
                    audible.push_back(pcm[i*2]);audible.push_back(pcm[i*2+1]);
                } else if(!audible.empty() && audible.size()<count*2) {
                    assert(false && "unexpected silence gap inside a finite track");
                }
            }
            stream.pump();
        }
        assert(stream.state()==native_music::LosslessStream::State::Complete);
        assert(stream.submitted_frames()==count);
        assert(audible.size()==count*2);
        for(unsigned i=0;i<count;++i) {
            assert(audible[i*2]==(i%64<32?11997:-12000));
            assert(audible[i*2+1]==(i%64<32?-12000:11997));
        }
        std::cout<<"whole lossless frames="<<count<<" exact stereo order, EOF and tail PASS\n";
    }
    session->stop_output(0);session->start_output(0);session->take_pcm(pcm);
    assert(stream.begin({0,77},0x4000));
    std::size_t loopPlayed=0;bool stopped=false;
    for(unsigned step=0;step<512;++step) {
        clock+=6144u*64u;const auto received=session->take_pcm(pcm);
        for(std::size_t i=0;i<received;++i) {
            if(pcm[i*2]||pcm[i*2+1]) {
                const auto frame=loopPlayed<255?loopPlayed:64+(loopPlayed-64)%191;
                assert(pcm[i*2]==(frame%64<32?11997:-12000));
                assert(pcm[i*2+1]==(frame%64<32?-12000:11997));
                ++loopPlayed;
            } else if(loopPlayed && !stopped)assert(false && "loop source underrun");
        }
        if(!stopped && loopPlayed>=10000){stream.stop();stopped=true;}
        stream.pump();
    }
    assert(stopped && loopPlayed>=10000 && stream.state()==native_music::LosslessStream::State::Complete);
    std::cout<<"whole WAV intro/191-frame loop, continuity and explicit stop PASS\n";
    using GameControl=native_music::GameMusicControl;
    using Result=GameControl::Result;using Control=GameControl::Control;
    // Control the actual file-stream consumer, not a detached Session-only cue.
    for(const unsigned track:{13213u,77u}) {
        session->stop_output(0);session->start_output(0);session->take_pcm(pcm);
        assert(stream.begin({0,track},0x4000));
        GameControl binding(stream);
        assert(!binding.bind(0x10000,1,{0,999}));
        assert(!binding.bind(0,1,{0,track})&&!binding.bind(0x10000,0,{0,track}));
        assert(binding.bind(0x10000,1,{0,track}));
        assert(!binding.bind(0x20000,2,{0,track}));
        const auto untouched=session->native_calls();
        assert(binding.apply(0x20000,1,Control::Stop)==Result::NotMatched);
        assert(binding.apply(0x10000,2,Control::Stop)==Result::NotMatched);
        assert(session->native_calls()==untouched);
        assert(binding.apply(0x10000,1,Control::Pause)==Result::Retry);
        std::size_t played=0;
        auto advance=[&] {
            clock+=6144u*64u;const auto received=session->take_pcm(pcm);
            for(std::size_t i=0;i<received;++i)if(pcm[2*i]||pcm[2*i+1]) {
                const auto frame=track==77 && played>=255?64+(played-64)%191:played;
                assert(pcm[2*i]==(frame%64<32?11997:-12000));
                assert(pcm[2*i+1]==(frame%64<32?-12000:11997));++played;
            }
            stream.pump();
        };
        for(unsigned n=0;n<64;++n)advance();
        assert(binding.apply(0x10000,1,Control::Pause)==Result::Applied&&stream.pause_requested());
        const auto submitted=stream.submitted_frames();
        for(unsigned n=0;n<128;++n)advance();
        const auto settled=played;
        for(unsigned n=0;n<64;++n)advance();
        assert(played==settled&&stream.submitted_frames()==submitted);
        assert(stream.set_volume(255));
        assert(binding.apply(0x10000,1,Control::Resume)==Result::Retry); // pending volume ACK is not overwritten
        for(unsigned n=0;n<64;++n)advance();
        assert(played==settled&&stream.submitted_frames()==submitted);
        assert(binding.apply(0x10000,1,Control::Resume)==Result::Applied&&!stream.pause_requested());
        for(unsigned n=0;n<512;++n)advance();
        if(track==13213)assert(played==13213&&stream.state()==native_music::LosslessStream::State::Complete);
        else {
            assert(played>10000&&stream.state()==native_music::LosslessStream::State::Streaming);
            assert(binding.apply(0x10000,1,Control::Pause)==Result::Applied);
            assert(binding.apply(0x10000,1,Control::Stop)==Result::Applied);
            assert(binding.apply(0x10000,1,Control::Resume)==Result::NotMatched);
            for(unsigned n=0;n<64;++n)advance();
            assert(stream.state()==native_music::LosslessStream::State::Complete);
        }
        assert(!stream.set_paused(true)&&!stream.set_volume(255));
        std::cout<<"whole source "<<track<<" pause/gain/resume and retained frame/loop position PASS\n";
    }
    // External session owner may revoke while start or volume ACK is pending.
    GameControl stale_binding(stream);
    for(unsigned phase=0;phase<3;++phase) {
        assert(stream.begin({0,13213},0x4000));
        if(phase==0)assert(stale_binding.bind(0x11000,8,{0,13213}));
        if(phase==1) {
            const auto calls=session->native_calls();
            assert(stale_binding.apply(0x11000,8,Control::Stop)==Result::LostSource);
            assert(session->native_calls()==calls); // never stops the new cue
        }
        if(phase) {
            for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Playing;++i) {
                clock+=6144u*64u;session->take_pcm(pcm);
            }
            assert(session->source_state()==native_cri::Session::SourceState::Playing);
            if(phase==2)assert(stream.set_volume(200));
        }
        session->request_stop_source();
        const auto cursor=stream.submitted_frames(),calls=session->native_calls();
        stream.pump();
        assert(stream.state()==native_music::LosslessStream::State::LostLease);
        assert(stream.submitted_frames()==cursor&&session->native_calls()==calls);
        assert(!stream.set_paused(true)&&!stream.set_volume(255));stream.stop();stream.pump();
        assert(session->native_calls()==calls);
        for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Idle;++i) {
            clock+=6144u*64u;session->take_pcm(pcm);
        }
        assert(session->source_state()==native_cri::Session::SourceState::Idle);
    }
    assert(stream.begin({0,13213},0x4000));
    for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Playing;++i) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(stream.set_paused(true));
    catalog.clear();stream.pump();assert(stream.state()==native_music::LosslessStream::State::Failed);
    for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Idle;++i) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->source_state()==native_cri::Session::SourceState::Idle);
    assert(catalog.load_manifest(argv[2]));assert(stream.begin({0,13213},0x4000));
    for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Playing;++i) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(stream.set_paused(true));
    session->reset();stream.pump();
    assert(stream.state()==native_music::LosslessStream::State::LostLease);
}
