#include "native_cri_session.hpp"
#include "native_lossless_music.hpp"
#include <array>
#include <stdexcept>

namespace ps2::iop::native_cri {
bool Session::begin_lossless_pcm(native_music::LosslessMusicCatalog &catalog,
                                native_music::TrackKey key, std::uint64_t frame_offset,
                                std::uint32_t frames, std::uint32_t status_ee) {
    // File reads are completed before any native queue/transport mutation. The
    // catalog delivers stereo PCM16/48k (including converted PCM24 files).
    // This is an explicit bounded producer, not a track identity/clock inference.
    if(frames<256 || frames>2048 || frames%256)
        throw std::invalid_argument("native lossless source frame geometry");
    std::array<std::int16_t,2048> left{},right{};
    if(!catalog.replace(key,frame_offset,std::span(left).first(frames),std::span(right).first(frames)))
        return false;
    std::array<std::int16_t,4096> interleaved{};
    for(std::size_t i=0;i<frames;++i) {
        interleaved[i*2]=left[i];interleaved[i*2+1]=right[i];
    }
    begin_stereo_pcm(std::span(interleaved).first(frames*2),status_ee);
    return true;
}

bool Session::refill_lossless_pcm(std::uint64_t token,native_music::LosslessMusicCatalog &catalog,
                                  native_music::TrackKey key,std::uint64_t frame_offset) {
    return try_refill_lossless_pcm(token,catalog,key,frame_offset)==FileRefillResult::Accepted;
}

Session::FileRefillResult Session::try_refill_lossless_pcm(std::uint64_t token,
        native_music::LosslessMusicCatalog &catalog,native_music::TrackKey key,std::uint64_t frame_offset) {
    require_stereo_source(token);
    const auto description=catalog.describe(key);
    if(!description)return FileRefillResult::MissingSource;
    if(!description->loop) {
        if(frame_offset>=description->frame_count)return FileRefillResult::EndOfSource;
        if(description->frame_count-frame_offset<256)return FileRefillResult::PartialTail;
    }
    // Bounded producer I/O only. Original channel reservation/publication remains
    // the sole authority for backpressure and the atomic L/R queue commit.
    std::array<std::int16_t,256> left{},right{};
    if(!catalog.replace(key,frame_offset,left,right))return FileRefillResult::ReadFailure;
    std::array<std::int16_t,512> interleaved{};
    for(std::size_t i=0;i<left.size();++i){interleaved[2*i]=left[i];interleaved[2*i+1]=right[i];}
    return refill_stereo_pcm(token,interleaved)?FileRefillResult::Accepted:FileRefillResult::Backpressure;
}
}
