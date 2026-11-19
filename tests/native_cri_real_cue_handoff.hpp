#pragma once

#include "native_cri_session.hpp"
#include "bozo/native/compiled_libraries.h"
#include <algorithm>
#include <cassert>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace cue_handoff {
inline int integer_mix(int value) {
    for (int gain : {32767, 32766, 32766}) {
        const auto product=std::int64_t(value)*gain;
        value=int(product>=0 ? product/32768 : -((-product+32767)/32768));
    }
    return value;
}

inline constexpr std::size_t cue_frames=2048, span_bytes=cue_frames*2;
using StereoPcm=std::array<std::int16_t,2*cue_frames>;
struct ReadySpan { std::uint32_t address, size; };
using ReadyPair=std::array<ReadySpan,2>;
struct QueueOwner { std::array<std::uint32_t,2> addresses; std::uint64_t epoch; };

template<class Accept, class Retire>
bool transfer_ready_pair(std::span<const std::uint8_t> ram, const ReadyPair &ready,
                         QueueOwner captured, QueueOwner active, Accept accept, Retire retire) {
    if(!captured.epoch||captured.epoch!=active.epoch||captured.addresses!=active.addresses)
        return false;
    for(std::size_t ch=0;ch<ready.size();++ch) {
        const auto [addr,n]=ready[ch];
        if(!addr||(addr&1)||addr!=active.addresses[ch]||n!=span_bytes||
           addr>ram.size()||n>ram.size()-addr) return false;
    }
    const auto l=std::uint64_t(ready[0].address),r=std::uint64_t(ready[1].address);
    if(l<r+span_bytes&&r<l+span_bytes)return false;
    StereoPcm pcm{};
    for(std::size_t f=0;f<cue_frames;++f)for(std::size_t ch=0;ch<ready.size();++ch) {
        const auto p=std::size_t(ready[ch].address)+f*2;
        const auto raw=std::uint16_t(ram[p]|(std::uint16_t(ram[p+1])<<8));
        pcm[f*2+ch]=std::bit_cast<std::int16_t>(raw);
    }
    if(!accept(pcm))return false;
    retire();
    return true;
}

// Isolated qualification only. Caller supplies actual decoded PCM and retires
// the original ready spans. No original IOP Queue/SIF owner is running here.
template<class ImageFactory, class ReleaseOriginal>
void qualify(ImageFactory image, std::span<std::uint8_t> ram,
             const ReadyPair &ready, QueueOwner owner,
             std::span<const std::int16_t> reference, ReleaseOriginal release_original) {
    using ps2::iop::native_cri::Session;
    using State=Session::SourceState;
    constexpr std::uint32_t status_ee=0x18000; // reserved solely by this fixture
    StereoPcm decoded{};
    assert(reference.size()==decoded.size());
    std::uint64_t clock=123456;
    auto session=std::make_shared<Session>(ram,[&]{return clock;});
    const auto start=[&] {
        session->start(image());
        session->initialize_outputs_48k();
    };
    start();
    std::vector<std::int16_t> captured, expected;
    for(auto sample:reference)expected.push_back(std::int16_t(integer_mix(sample)));
    assert(std::any_of(expected.begin(),expected.end(),[](auto v){return v!=0;}));
    std::array<std::int16_t,4096> scratch{};
    const auto step=[&] {
        clock+=6144u*64u;
        const auto frames=session->take_pcm(scratch);
        captured.insert(captured.end(),scratch.begin(),scratch.begin()+2*frames);
    };
    const auto expect_state=[&](State target) {
        for(unsigned ticks=0;ticks<128 && session->source_state()!=target;++ticks)step();
        assert(session->source_state()==target);
    };
    const auto advance=[&](unsigned ticks){for(unsigned n=0;n<ticks;++n)step();};
    const auto expect_complete_audio=[&] {
        const auto matched=std::search(captured.begin(),captured.end(),expected.begin(),expected.end());
        assert(matched!=captured.end() && (matched-captured.begin())%2==0);
        assert(std::all_of(captured.begin(),matched,[](auto v){return v==0;}));
        assert(std::all_of(matched+expected.size(),captured.end(),[](auto v){return v==0;}));
    };
    const auto begin=[&] {
        assert(session->source_state()==State::Idle);
        session->begin_stereo_pcm(decoded,status_ee);
        assert(session->source_state()==State::AwaitingStart);
        return session->source_token();
    };

    std::uint64_t first{};
    assert(transfer_ready_pair(ram,ready,owner,owner,[&](const StereoPcm &prepared) {
        decoded=prepared;
        // Synchronous stereo queue ownership precedes retiring original spans.
        // Start is acknowledged only when the actual module advances its clock.
        first=begin();
        return true;
    },release_original));
    expect_state(State::Playing);
    advance(128);
    assert((session->queued_source_bytes()==std::array<std::uint32_t,2>{0,0}));
    expect_complete_audio();
    session->request_stop_source();
    assert(!session->source_lease_active(first));
    expect_state(State::Idle);

    // Fresh source with the exact same cue bytes; gate only this source on
    // acknowledged original slot-1 commands (pause 1 / resume 0 at EE API).
    captured.clear();
    const auto paused_token=begin();
    assert(paused_token!=first);
    expect_state(State::Playing);
    assert(session->set_source_paused(paused_token,true));
    assert(session->source_state()==State::AwaitingControl);
    assert(!session->set_source_paused(paused_token,false));
    expect_state(State::Paused);
    advance(64); // already mixed output may drain after acknowledgement
    const auto paused_bytes=session->queued_source_bytes();
    assert(paused_bytes[0]>0 && paused_bytes[1]==paused_bytes[0]);
    const auto silent_from=captured.size();
    advance(64);
    assert(session->queued_source_bytes()==paused_bytes);
    assert(std::all_of(captured.begin()+silent_from,captured.end(),[](auto v){return v==0;}));
    assert(session->set_source_volume(paused_token,255));
    expect_state(State::Paused);
    assert(session->set_source_paused(paused_token,false));
    expect_state(State::Playing);
    advance(128);
    const auto without_silent_pairs=[](std::span<const std::int16_t> input) {
        std::vector<std::int16_t> output;
        for(std::size_t i=0;i<input.size();i+=2)
            if(input[i]||input[i+1])output.insert(output.end(),{input[i],input[i+1]});
        return output;
    };
    // Pause adds silence, but it may not reorder or duplicate audible pairs.
    // The uninterrupted pass above separately covers original silent pairs.
    assert(without_silent_pairs(captured)==without_silent_pairs(expected));
    assert(session->set_source_paused(paused_token,true));
    session->request_stop_source(); // serializes behind pending pause ACK
    assert(!session->source_lease_active(paused_token));
    expect_state(State::Idle);

    // Interrupt an active source with pending control, then reopen fresh. This
    // tests host reset/reopen, not restoration of an actual game save-state.
    captured.clear();
    const auto stale=begin();
    expect_state(State::Playing);
    assert(session->set_source_paused(stale,true));
    auto stale_control=session->control_handler();
    session->reset();
    assert(!session->ready() && !session->source_lease_active(stale));
    start();
    try { stale_control(0,0x1000,16,0x2000,16);assert(false); }
    catch(const std::runtime_error&) {}
    captured.clear();
    const auto reopened=begin();
    assert(reopened!=stale && !session->source_lease_active(stale));
    try { session->refill_stereo_pcm(stale,std::span<const std::int16_t>(decoded).first(512));assert(false); }
    catch(const std::logic_error&) {}
    expect_state(State::Playing);
    advance(128);
    expect_complete_audio();
    session->request_stop_source();
    expect_state(State::Idle);
    session->shutdown_outputs();
}
}
