#include "native_music_replacement.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace ps2::iop::native_music;
using namespace ps2::at1_native_music;

// An extension-provided source; no catalog, file, CPU or CRI instance is needed.
struct MemorySource final : PcmSource {
    mutable std::uint64_t epoch=1;
    TrackDescription description{48000,2,96,{},16};
    unsigned reads=0;
    bool mutate_description=false,mutate_read=false,throw_read=false;
    std::uint64_t revision() const noexcept override {return epoch;}
    std::optional<TrackDescription> describe(TrackKey key) const override {
        if(mutate_description)++epoch;
        return key.member==17?std::optional(description):std::nullopt;
    }
    bool replace(TrackKey,std::uint64_t offset,std::span<std::int16_t> left,std::span<std::int16_t> right) override {
        ++reads;
        if(throw_read)throw std::runtime_error("native source read failed");
        for(std::size_t i=0;i<left.size();++i) {
            auto frame=offset+i;
            if(description.loop && frame>=description.loop->end)
                frame=description.loop->begin+(frame-description.loop->begin)%(description.loop->end-description.loop->begin);
            left[i]=std::int16_t(frame+1);right[i]=-left[i];
        }
        if(mutate_read)++epoch;
        return true;
    }
};

int main() {
    std::array<std::uint8_t,24> header{};
    std::array<std::int16_t,32> left{},right{};
    MemorySource source;
    GamePcmReplacement provider(source);
    ReplacementRequest request{ReplacementPhase::Header,0,17,48000,96,0,header,{},{},0,0};
    assert(provider.provide(request) && source.reads==0);
    request.original_header={};assert(!provider.provide(request));request.original_header=header;
    request.phase=ReplacementPhase::Pcm;request.left=left;request.right=right;request.frame_offset=32;
    assert(GamePcmReplacement::callback(&provider,request));
    for(unsigned i=0;i<32;++i)assert(left[i]==int(i+33)&&right[i]==-int(i+33));
    assert(!GamePcmReplacement::callback(nullptr,request));
    const auto reads=source.reads;
    auto wrong=request;wrong.archive=1;assert(!provider.provide(wrong));
    wrong=request;wrong.member=18;assert(!provider.provide(wrong));
    wrong=request;wrong.total_frames=95;assert(!provider.provide(wrong));
    wrong=request;wrong.sample_rate=44100;assert(!provider.provide(wrong));
    wrong=request;wrong.loop_end=96;assert(!provider.provide(wrong));
    wrong=request;wrong.right=std::span(right).first(31);assert(!provider.provide(wrong));
    wrong=request;wrong.right=left;assert(!provider.provide(wrong));
    wrong=request;wrong.frame_offset=65;assert(!provider.provide(wrong));
    wrong=request;wrong.frame_offset=std::numeric_limits<std::uint64_t>::max();assert(!provider.provide(wrong));
    wrong=request;wrong.phase=static_cast<ReplacementPhase>(99);assert(!provider.provide(wrong));
    assert(source.reads==reads);
    source.description.loop=FrameLoop{32,64};request.loop_begin=32;request.loop_end=64;
    assert(!provider.provide(request));
    GamePcmReplacement looping(source,true);request.frame_offset=64;
    assert(looping.provide(request));
    for(unsigned i=0;i<32;++i)assert(left[i]==int(i+33)&&right[i]==-int(i+33));
    source.description.loop=FrameLoop{64,32};assert(!looping.provide(request));
    source.description.loop=FrameLoop{32,97};assert(!looping.provide(request));
    source.description.loop=FrameLoop{32,64};
    source.throw_read=true;assert(!looping.provide(request));source.throw_read=false;
    source.mutate_read=true;assert(!looping.provide(request));source.mutate_read=false;
    const auto revoked_reads=source.reads;
    assert(!looping.provide(request)&&source.reads==revoked_reads);
    GamePcmReplacement fresh(source,true);assert(fresh.provide(request));
    source.mutate_description=true;assert(!fresh.provide(request));
    assert(source.reads==revoked_reads+1);
    std::cout<<"native PCM source: game admission, stereo frames, loop bounds and revision revocation PASS\n";
}
