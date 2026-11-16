#include "native_cri_session.hpp"
#include "native_lossless_music.hpp"
#include "cri_adxi_descriptor.hpp" // generated privately, never a repository fixture
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
#include <algorithm>
#include <cstdlib>

int main(int argc,char**argv) {
    assert(argc==3);
    ps2::iop::native_music::LosslessMusicCatalog catalog;
    assert(catalog.load_manifest(argv[2]));
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(file),{}};
    assert(image.size()==0x16200);
    std::vector<uint8_t> ram(32u<<20);
    uint64_t clock=123456;
    using ps2::iop::native_cri::Session;
    auto session=std::make_shared<Session>(ram,[&]{return clock;});
    auto invalid=descriptor(image); invalid.bytes[0]^=1;
    try{session->start(std::move(invalid));assert(false);}catch(const std::invalid_argument&){}
    assert(!session->ready());
    invalid=descriptor(image); invalid.imports[0].ordinal^=1;
    try{session->start(std::move(invalid));assert(false);}catch(const std::invalid_argument&){}
    session->start(descriptor(image));
    assert(session->ready());
    const auto calls=session->native_calls();
    auto rpc=session->control_handler();
    for(unsigned i=0;i<16;++i)ram[0x100+i]=uint8_t(i*7+1);
    assert(rpc(0,0x100,16,0x200,16));
    assert(std::equal(ram.begin()+0x100,ram.begin()+0x110,ram.begin()+0x200));
    ++clock;
    assert(rpc(1,0x100,16,0x300,16));
    assert(std::equal(ram.begin()+0x100,ram.begin()+0x110,ram.begin()+0x300));
    assert(session->native_calls()>calls);
    try{rpc(2,0x100,16,0x400,16);assert(false);}catch(const std::invalid_argument&){}
    assert(session->ready());
    try{rpc(0,0x1ffffff,16,0x400,16);assert(false);}catch(const std::out_of_range&){}
    assert(session->ready());
    try{session->open_transport(0,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(1,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    const auto transport=session->open_transport(15,0x1000,256);
    assert(transport.payload_bytes()==192 && session->transport_count()==1);
    try{session->open_transport(15,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x1000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x2001,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x2000,0);assert(false);}catch(const std::invalid_argument&){}
    auto other=std::make_shared<Session>(ram,[&]{return clock;});
    other->start(descriptor(image));
    const auto other_transport=other->open_transport(15,0x3000,256);
    assert(!other->close_transport(transport) && other->transport_count()==1);
    assert(!session->close_transport(other_transport) && session->transport_count()==1);
    assert(other->close_transport(other_transport));
    other.reset();
    assert(session->close_transport(transport));assert(!session->close_transport(transport));
    assert(session->transport_count()==0);
    const auto reopened=session->open_transport(15,0x1000,256);
    assert(session->transport_count()==1);
    session->reset();assert(!session->ready());
    assert(session->transport_count()==0 && !session->close_transport(reopened));
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    const auto output_origin=clock;
    session->start(descriptor(image));assert(session->ready());
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    rpc=session->control_handler();
    assert(rpc(0,0x100,16,0x200,16));
    session->initialize_outputs_48k();
    auto output=session->advance_outputs();
    assert(output.playing[0] || output.playing[1]);
    try{session->initialize_outputs_48k();assert(false);}catch(const std::logic_error&){}
    try{session->start_output(2);assert(false);}catch(const std::invalid_argument&){}
    const auto before_frames=output.frames,before_halves=output.halves;
    const auto before_native=session->native_calls();
    for(unsigned step=0;step<12;++step){clock+=6144u*128u;output=session->advance_outputs();}
    std::cerr<<"PCM frames "<<before_frames<<" -> "<<output.frames<<" halves "<<before_halves<<" -> "<<output.halves<<" offset "<<output.byte_offset[0]<<","<<output.byte_offset[1]<<" playing "<<output.playing[0]<<","<<output.playing[1]<<"\n";
    // Initialization charged 10 native frames before the EE clock caught up.
    // The final count is absolute since the host origin, not an additional delta.
    assert(output.frames==(clock-output_origin)/6144u && output.halves-before_halves>=2);
    assert(session->native_calls()>before_native);
    std::vector<int16_t> pcm(4096,-123);
    const auto frames=session->take_pcm(pcm);
    assert(frames>=1535 && frames<=2048);
    assert(std::all_of(pcm.begin(),pcm.begin()+frames*2,[](auto sample){return sample==0;}));
    session->start_output(1);output=session->advance_outputs();assert(output.playing[0] && output.playing[1]);
    session->stop_output(0);session->stop_output(1);
    output=session->advance_outputs();assert(!output.playing[0] && !output.playing[1]);
    session->start_output(0);output=session->advance_outputs();assert(output.playing[0]);
    session->stop_output(0);session->shutdown_outputs();
    session->initialize_outputs_48k();
    std::vector<int16_t> tone(2048);
    for(unsigned i=0;i<tone.size();++i)tone[i]=(i%64<32)?12000:-12000;
    try{session->begin_mono_pcm(std::span<const int16_t>(tone.data(),33),0x4000);assert(false);}catch(const std::invalid_argument&){}
    try{session->begin_mono_pcm(tone,0x1ffffc0);assert(false);}catch(const std::out_of_range&){}
    session->take_pcm(pcm); // discard prior silence before source qualification
    session->begin_mono_pcm(tone,0x4000);
    assert(session->mono_state()==Session::SourceState::AwaitingStart);
    try{session->begin_mono_pcm(tone,0x8000);assert(false);}catch(const std::logic_error&){}
    std::size_t nonzero=0;
    for(unsigned step=0;step<128;++step) {
        clock+=6144u*64u;
        const auto received=session->take_pcm(pcm);
        nonzero+=std::count_if(pcm.begin(),pcm.begin()+received*2,[](auto sample){return sample!=0;});
    }
    assert(session->mono_state()==Session::SourceState::Playing);
    assert(session->queued_mono_bytes()==0 && nonzero==4096);
    std::cout<<"typed mono source: "<<nonzero<<" nonzero samples, queue drained\n";
    session->request_stop_mono();
    try{session->shutdown_outputs();assert(false);}catch(const std::logic_error&){}
    for(unsigned step=0;step<32 && session->mono_state()!=Session::SourceState::Idle;++step) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->mono_state()==Session::SourceState::Idle);
    // Qualify the smallest allowed 256-sample source, not only the maximum.
    session->take_pcm(pcm);nonzero=0;
    session->begin_mono_pcm(std::span<const int16_t>(tone.data(),256),0x4000);
    for(unsigned step=0;step<64;++step) {
        clock+=6144u*64u;const auto received=session->take_pcm(pcm);
        nonzero+=std::count_if(pcm.begin(),pcm.begin()+received*2,[](auto sample){return sample!=0;});
    }
    assert(nonzero==512 && session->queued_mono_bytes()==0);
    session->request_stop_mono();
    for(unsigned step=0;step<32 && session->mono_state()!=Session::SourceState::Idle;++step) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->mono_state()==Session::SourceState::Idle);
    // Reopen and cancel before start acknowledgement; the stop waits for start.
    session->begin_mono_pcm(tone,0x4000);session->request_stop_mono();
    for(unsigned step=0;step<64 && session->mono_state()!=Session::SourceState::Idle;++step) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->mono_state()==Session::SourceState::Idle);
    // Actual two-channel native path. Anti-phase must not collapse to mono.
    auto stereo_case=[&](unsigned count,unsigned silent_channel) {
        std::vector<int16_t> stereo(count*2);
        for(unsigned frame=0;frame<count;++frame) {
            const int16_t left=(frame%64<32)?12000:-12000;
            stereo[frame*2]=silent_channel==1?0:left;
            stereo[frame*2+1]=silent_channel==2?0:int16_t(-left);
        }
        session->stop_output(0);session->start_output(0); // isolate phase fixture from cancelled previous cue tail
        session->take_pcm(pcm);
        if(count==2048 && silent_channel==0) {
            const auto callsBefore=session->native_calls();
            assert(!session->begin_lossless_pcm(catalog,{0,999},0,2048,0x4000));
            assert(!session->begin_lossless_pcm(catalog,{0,17},2048,2048,0x4000));
            assert(session->native_calls()==callsBefore && session->source_state()==Session::SourceState::Idle);
            assert(session->begin_lossless_pcm(catalog,{0,17},0,2048,0x4000));
        } else session->begin_stereo_pcm(stereo,0x4000);
        std::size_t nz_left=0,nz_right=0;int max_sum=0,max_amplitude=0;
        std::int64_t cross=0,left_energy=0,right_energy=0;
        std::vector<int16_t> audible;
        for(unsigned step=0;step<128;++step) {
            clock+=6144u*64u;const auto received=session->take_pcm(pcm);
            for(std::size_t frame=0;frame<received;++frame) {
                const int left=pcm[frame*2],right=pcm[frame*2+1];
                nz_left+=left!=0;nz_right+=right!=0;
                max_sum=std::max(max_sum,std::abs(left+right));
                max_amplitude=std::max(max_amplitude,std::max(std::abs(left),std::abs(right)));
                if(left||right){audible.push_back(left);audible.push_back(right);}
                cross+=std::int64_t(left)*right;left_energy+=std::int64_t(left)*left;right_energy+=std::int64_t(right)*right;
            }
        }
        const auto queued=session->queued_source_bytes();
        assert(queued[0]==0 && queued[1]==0 && max_amplitude==12000);
        assert(nz_left==(silent_channel==1?0:count));
        assert(nz_right==(silent_channel==2?0:count));
        assert(audible.size()==stereo.size());
        // Actual pinned native integer mixer applies three positive-side LSBs
        // of attenuation at this amplitude, but no crossfeed or time shift.
        for(std::size_t sample=0;sample<stereo.size();++sample)
            assert(audible[sample]==(stereo[sample]>0?11997:stereo[sample]));
        if(silent_channel==1)assert(left_energy==0);
        else if(silent_channel==2)assert(right_energy==0);
        else assert(cross<0 && max_sum==3 && left_energy>0 && right_energy>0);
        std::cout<<"stereo frames="<<count<<" silentChannel="<<silent_channel<<" nonzero="<<nz_left<<","<<nz_right
                 <<" peak="<<max_amplitude<<" max(L+R)="<<max_sum<<"\n";
        try{session->queued_mono_bytes();assert(false);}catch(const std::logic_error&){}
        session->request_stop_source();
        for(unsigned step=0;step<32 && session->source_state()!=Session::SourceState::Idle;++step) {
            clock+=6144u*64u;session->take_pcm(pcm);
        }
        assert(session->source_state()==Session::SourceState::Idle);
    };
    std::vector<int16_t> malformed_stereo(513);
    try{session->begin_stereo_pcm(malformed_stereo,0x4000);assert(false);}catch(const std::invalid_argument&){}
    stereo_case(2048,0);stereo_case(256,0);stereo_case(256,2);stereo_case(256,1);
    std::vector<int16_t> stereo_pending(512,12000);
    session->begin_stereo_pcm(stereo_pending,0x4000);session->request_stop_source();
    for(unsigned step=0;step<64 && session->source_state()!=Session::SourceState::Idle;++step) {
        clock+=6144u*64u;session->take_pcm(pcm);
    }
    assert(session->source_state()==Session::SourceState::Idle);
    // Reset with an active source and pending command/audio completions.
    session->begin_stereo_pcm(stereo_pending,0x4000);
    clock+=6144u*512u;
    session->advance_outputs(); // crosses a half; reset owns any deferred completion
    session->reset();assert(!session->ready());
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    session->start(descriptor(image));
    session->initialize_outputs_48k();
    session->stop_output(0);session->stop_output(1);
    session->shutdown_outputs();
    rpc=session->control_handler();
    --clock;
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::invalid_argument&){}
    assert(!session->ready());
    session.reset();
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    std::cout<<"real CRI startup, SIF echo, owned transport, native PCM silence/half callbacks/stop/restart, bounds, lifecycle PASS\n";
}
