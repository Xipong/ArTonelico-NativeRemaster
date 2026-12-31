#include "native_lossless_music.hpp"
#include "ps2/utf8.hpp"
#include "ps2/wave_pcm.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <string>
#include <limits>
#include <stdexcept>
#include <map>

#define DR_FLAC_IMPLEMENTATION
#include "vendor/dr_flac.h"

namespace ps2::iop::native_music {
namespace {
#include "native_lossless_reader.inc"

}
struct LosslessMusicCatalog::Impl {
    std::map<TrackKey, Source> sources;
    // Map nodes stay put for the lifetime of this catalog. Keep only the open
    // readers in recency order so changing tracks never scans the full pack.
    std::vector<Source*> readers;

    Impl() { readers.reserve(max_open_sources); }

    void close(Source &s) {
        std::erase(readers, &s);
        s.close();
    }

    bool activate(Source &s) {
        if (!readers.empty() && readers.back() == &s) return true;
        if (!std::erase(readers, &s)) {
            if (readers.size() == max_open_sources) close(*readers.front());
            if (!s.reopen()) return false;
        }
        readers.push_back(&s);
        return true;
    }
};
LosslessMusicCatalog::LosslessMusicCatalog():impl_(std::make_unique<Impl>()) {}
LosslessMusicCatalog::~LosslessMusicCatalog()=default;
std::size_t LosslessMusicCatalog::active_reader_count() const {return impl_->readers.size();}
std::optional<TrackDescription> LosslessMusicCatalog::describe(TrackKey track) const {
    const auto it=impl_->sources.find(track);
    if(it==impl_->sources.end()) return std::nullopt;
    return it->second.description();
}
std::vector<TrackEntry> LosslessMusicCatalog::tracks() const {
    std::vector<TrackEntry> result;result.reserve(impl_->sources.size());
    for (const auto &[track, source] : impl_->sources) result.push_back({track, source.description()});
    return result;
}
bool LosslessMusicCatalog::add(TrackKey track,const std::filesystem::path& path,std::optional<FrameLoop> loop,std::optional<SourceWindow> window) {
    if(impl_->sources.contains(track)) return false;
    Source s; s.file.open(path,std::ios::binary|std::ios::ate);
    if(!s.file) return false;
    auto size=s.file.tellg(); if(size<12) return false;
    std::array<unsigned char,12> header{};
    if(!s.read(0,header.data(),header.size())) return false;
    const auto publish = [&] {
        if (!s.remember(path)) return false;
        return impl_->sources.emplace(track, std::move(s)).second;
    };
    if(!std::memcmp(header.data(),"fLaC",4)) {
        if(!s.open_flac()) return false;
        s.source_bits=s.flac->bitsPerSample;
        s.frames=s.flac->totalPCMFrameCount;
        if(!s.select_window(window,loop))return false;
        // Bounded setup only: decode/validate the first physical FLAC frame.
        // Later CRC/truncation failures are reported transactionally at read,
        // never concealed by the decoder's default damaged-frame skipping.
        std::array<drflac_int16,2> first{};
        if(!s.read_flac(0,first.data(),1)||!drflac_seek_to_pcm_frame(s.flac.get(),0))return false;
        s.is_flac=true;
        return publish();
    }
    const auto pcm = audio::wave::parse_stereo_pcm(header, static_cast<std::uint64_t>(size),
        [&](std::uint64_t at, unsigned char *dst, std::size_t n) { return s.read(at, dst, n); });
    if (!pcm || pcm->sample_rate != 48000) return false;
    s.source_bits = pcm->bits;
    s.data = pcm->data_offset;
    s.frames = pcm->frames;
    return s.select_window(window,loop) && publish();
}
#include "native_lossless_manifest.inc"
bool LosslessMusicCatalog::verify_pcm(TrackKey track,std::uint64_t *verified) {
    if(verified)*verified=0;
    auto it=impl_->sources.find(track);if(it==impl_->sources.end())return false;
    auto &s=it->second;
    impl_->close(s); // recheck file identity/size/time even if previously active
    struct Close {
        Impl &catalog;
        Source &source;
        ~Close() { catalog.close(source); }
    } close{*impl_,s};
    if(!impl_->activate(s))return false;
    std::array<unsigned char,max_block_frames*6> raw;
    std::array<drflac_int16,max_block_frames*2> decoded;
    for(std::uint64_t offset=0;offset<s.playback_frames;) {
        const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(max_block_frames,s.playback_frames-offset));
        const auto at=s.source_begin+offset;
        if(s.flac ? !s.read_flac(at,decoded.data(),count) : !s.read(s.data+at*s.frame_bytes(),raw.data(),count*s.frame_bytes()))return false;
        offset+=count;if(verified)*verified=offset;
    }
    return true;
}
bool LosslessMusicCatalog::replace(TrackKey track,std::uint64_t offset,std::span<std::int16_t> left,std::span<std::int16_t> right) const {
    if(left.size()!=right.size()||left.empty()||left.size()>max_block_frames) return false;
    // Reject any overlap, including partially overlapping planar destinations.
    const auto l=reinterpret_cast<std::uintptr_t>(left.data()),r=reinterpret_cast<std::uintptr_t>(right.data());
    const auto bytes=left.size_bytes();
    if(l<r ? r-l<bytes : l-r<bytes) return false;
    std::array<std::int16_t,max_block_frames*2> scratch;
    if (!read_interleaved(track,offset,std::span(scratch).first(2*left.size()))) return false;
    for (std::size_t i=0;i<left.size();++i) {
        left[i]=scratch[2*i];
        right[i]=scratch[2*i+1];
    }
    return true;
}

bool LosslessMusicCatalog::read_interleaved(TrackKey track, std::uint64_t offset,
                                            std::span<std::int16_t> samples) const {
    if (samples.empty() || samples.size()%2 || samples.size()>max_block_frames*2) return false;
    const auto frames = samples.size()/2;
    const auto it = impl_->sources.find(track);
    if (it == impl_->sources.end()) return false;
    auto &s = it->second;
    if (!s.loop && (offset > s.playback_frames || frames > s.playback_frames-offset)) return false;
    if (!impl_->activate(s)) return false;
    // Map once before advancing within the source window to avoid overflow
    // even when the supplied playback offset is UINT64_MAX.
    auto frame = offset;
    if (s.loop && frame >= s.loop->end)
        frame = s.loop->begin + (frame-s.loop->begin)%(s.loop->end-s.loop->begin);
    while (!samples.empty()) {
        const auto end = s.loop ? s.loop->end : s.playback_frames;
        const auto count = std::min<std::size_t>(samples.size()/2, end-frame);
        const auto at = s.source_begin + frame;
        auto chunk = samples.first(count*2);
        if (s.flac) {
            if (!s.read_flac_cached(at,chunk.data(),count,s.source_begin+end)) return false;
        } else if (s.source_bits == 16 && std::endian::native == std::endian::little) {
            if (!s.read(s.data + at*4,reinterpret_cast<unsigned char *>(chunk.data()),chunk.size_bytes())) return false;
        } else {
            std::array<unsigned char,max_block_frames*6> raw;
            const auto bytes = std::span(raw).first(count*s.frame_bytes());
            if (!s.read(s.data + at*s.frame_bytes(),bytes.data(),bytes.size()) ||
                !audio::wave::decode_stereo(s.source_bits, bytes, chunk)) return false;
        }
        samples = samples.subspan(chunk.size());
        frame += count;
        if (s.loop && frame == end) frame=s.loop->begin;
    }
    return true;
}
}
