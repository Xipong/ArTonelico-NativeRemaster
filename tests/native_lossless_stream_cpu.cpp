#include "native_lossless_stream.hpp"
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
        std::cout<<"whole WAV frames="<<count<<" exact stereo order, EOF and tail PASS\n";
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
    assert(stream.begin({0,13213},0x4000));
    catalog.clear();stream.pump();assert(stream.state()==native_music::LosslessStream::State::Failed);
    for(unsigned i=0;i<64 && session->source_state()!=native_cri::Session::SourceState::Idle;++i) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->source_state()==native_cri::Session::SourceState::Idle);
    assert(catalog.load_manifest(argv[2]));assert(stream.begin({0,13213},0x4000));
    session->reset();stream.pump();
    assert(stream.state()==native_music::LosslessStream::State::LostLease);
}
