#pragma once
#include "native_music_source.hpp"
#include <algorithm>
#include <array>

namespace ps2::iop::native_music {
// One bounded producer block, retained until the transport accepts both channels.
// A queue retry reuses these samples; it must not reread or decode the same frame.
class StereoSourceBlock final {
public:
    static constexpr std::size_t capacity=2048;
    bool prepare(PcmSource &source,std::uint64_t revision,TrackKey key,
                 std::uint64_t offset,std::size_t valid,std::size_t padded) noexcept {
        if(source.revision()!=revision || !valid || valid>padded || padded>capacity) {
            discard();return false;
        }
        if(ready_ && source_==&source && revision_==revision && key_.archive==key.archive &&
           key_.member==key.member && offset_==offset && valid_==valid && padded_==padded)return true;
        discard();
        try {
            if(!source.replace(key,offset,std::span(left_).first(valid),std::span(right_).first(valid)) ||
               source.revision()!=revision)return false;
        } catch(...) {return false;}
        for(std::size_t i=0;i<valid;++i){pcm_[i*2]=left_[i];pcm_[i*2+1]=right_[i];}
        std::fill(pcm_.begin()+valid*2,pcm_.begin()+padded*2,0);
        source_=&source;revision_=revision;key_=key;offset_=offset;valid_=valid;padded_=padded;ready_=true;
        return true;
    }
    std::span<const std::int16_t> samples() const {
        return ready_?std::span<const std::int16_t>(pcm_).first(padded_*2):std::span<const std::int16_t>{};
    }
    void discard() noexcept {ready_=false;source_=nullptr;valid_=padded_=0;}
private:
    const PcmSource *source_{};
    TrackKey key_{};
    std::uint64_t revision_{},offset_{};
    std::size_t valid_{},padded_{};
    bool ready_{};
    std::array<std::int16_t,capacity> left_{},right_{};
    std::array<std::int16_t,capacity*2> pcm_{};
};
}
