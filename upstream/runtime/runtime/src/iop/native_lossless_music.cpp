#include "native_lossless_music.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <fstream>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <string>
#include <limits>
#include <stdexcept>
#include <map>

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
#include "vendor/dr_flac.h"

namespace ps2::iop::native_music {
namespace {
std::uint32_t le32(const unsigned char* p) { return p[0]|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24); }
std::uint16_t le16(const unsigned char* p) { return p[0]|(std::uint16_t(p[1])<<8); }
bool tag(const unsigned char* p,const char* s) { return p[0]==s[0]&&p[1]==s[1]&&p[2]==s[2]&&p[3]==s[3]; }
std::uint64_t key(TrackKey k) { return (std::uint64_t(k.archive)<<32)|k.member; }
// PCM24 and FLAC both provide a left-aligned signed sample. Round its low
// word to nearest even in the same signed domain, including negative ties.
std::int16_t mixer16(std::int32_t fullscale) {
    const auto high = fullscale >> 16;
    const auto low = static_cast<std::uint16_t>(fullscale);
    const int increment = (low + 0x7fff + (high & 1)) >> 16;
    return static_cast<std::int16_t>(std::min(high + increment, 32767));
}
std::int16_t pcm24(const unsigned char* p) {
    const auto aligned = (std::uint32_t(p[0]) << 8) | (std::uint32_t(p[1]) << 16) |
                         (std::uint32_t(p[2]) << 24);
    return mixer16(std::bit_cast<std::int32_t>(aligned));
}
#include "native_lossless_reader.inc"

}
struct LosslessMusicCatalog::Impl {
    std::map<std::uint64_t,Source> sources;
    std::uint64_t clock{};
    std::size_t open_count() const {std::size_t n=0;for(const auto &[key,s]:sources){(void)key;n+=s.opened();}return n;}
    bool activate(Source &s) {
        if(!s.opened()) {
            if(open_count()>=LosslessMusicCatalog::max_open_sources){
                Source *oldest=nullptr;
                for(auto &[key,item]:sources){(void)key;if(item.opened()&&(!oldest||item.used<oldest->used))oldest=&item;}
                if(!oldest)return false;
                oldest->close();
            }
            if(!s.reopen())return false;
        }
        if(clock==std::numeric_limits<std::uint64_t>::max()){for(auto &[key,item]:sources){(void)key;item.used=0;}clock=0;}
        s.used=++clock;return true;
    }
};
LosslessMusicCatalog::LosslessMusicCatalog():impl_(std::make_unique<Impl>()) {}
LosslessMusicCatalog::~LosslessMusicCatalog()=default;
std::size_t LosslessMusicCatalog::active_reader_count() const {return impl_->open_count();}
std::optional<TrackDescription> LosslessMusicCatalog::describe(TrackKey track) const {
    const auto it=impl_->sources.find(key(track));
    if(it==impl_->sources.end()) return std::nullopt;
    // add() admits precisely this PCM format. Return a value so a subsequent
    // manifest reload cannot invalidate a caller's metadata snapshot.
    return TrackDescription{48000,2,it->second.playback_frames,it->second.loop,static_cast<std::uint16_t>(it->second.source_bits)};
}
std::vector<TrackEntry> LosslessMusicCatalog::tracks() const {
    std::vector<TrackEntry> result;result.reserve(impl_->sources.size());
    for(const auto &[identity,s]:impl_->sources)result.push_back({{std::uint32_t(identity>>32),std::uint32_t(identity)},
        {48000,2,s.playback_frames,s.loop,static_cast<std::uint16_t>(s.source_bits)}});
    return result;
}
bool LosslessMusicCatalog::add(TrackKey track,const std::filesystem::path& path,std::optional<FrameLoop> loop,std::optional<SourceWindow> window) {
    if(impl_->sources.contains(key(track))) return false;
    Source s; s.file.open(path,std::ios::binary|std::ios::ate);
    if(!s.file) return false;
    auto size=s.file.tellg(); if(size<12) return false;
    std::array<unsigned char,40> b{};
    if(!s.read(0,b.data(),12)) return false;
    if(tag(b.data(),"fLaC")) {
#ifdef _WIN32
        s.flac.reset(drflac_open_file_w(path.c_str(),nullptr));
#else
        s.flac.reset(drflac_open_file(path.c_str(),nullptr));
#endif
        if(!s.flac||s.flac->channels!=2||s.flac->sampleRate!=48000||
           (s.flac->bitsPerSample!=16&&s.flac->bitsPerSample!=24)||!s.flac->totalPCMFrameCount) return false;
        s.source_bits=s.flac->bitsPerSample;
        s.frames=s.flac->totalPCMFrameCount;
        if(!s.select_window(window,loop))return false;
        // Bounded setup only: decode/validate the first physical FLAC frame.
        // Later CRC/truncation failures are reported transactionally at read,
        // never concealed by the decoder's default damaged-frame skipping.
        std::array<drflac_int16,2> first{};
        if(!s.read_flac(0,first.data(),1)||!drflac_seek_to_pcm_frame(s.flac.get(),0))return false;
        s.is_flac=true;s.loop=loop;if(!s.remember(path))return false;
        impl_->sources.emplace(key(track),std::move(s));return true;
    }
    if(!tag(b.data(),"RIFF")||!tag(b.data()+8,"WAVE")) return false;
    const std::uint64_t end=std::uint64_t(le32(b.data()+4))+8;
    if(end<12||end>static_cast<std::uint64_t>(size)) return false;
    bool fmt=false,data=false;std::uint64_t data_bytes=0;
    for(std::uint64_t pos=12;pos<end;) {
        if(end-pos<8||!s.read(pos,b.data(),8)) return false;
        const auto length=le32(b.data()+4);
        const auto next=pos+8+std::uint64_t(length)+(length&1);
        if(next>end) return false;
        if(tag(b.data(),"fmt ")) {
            if(fmt||length<16||!s.read(pos+8,b.data(),16)) return false;
            s.source_bits=le16(b.data()+14);
            if((s.source_bits!=16&&s.source_bits!=24)||le16(b.data()+2)!=2||le32(b.data()+4)!=48000||
               le32(b.data()+8)!=48000*s.frame_bytes()||le16(b.data()+12)!=s.frame_bytes()) return false;
            if(le16(b.data())!=1) {
                // WAVE_FORMAT_EXTENSIBLE, exact integer PCM16/24 FL/FR only.
                // Never silently reinterpret float, surround or padded precision.
                constexpr std::array<unsigned char,16> pcm_guid{1,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
                if(le16(b.data())!=0xfffe||length<40||!s.read(pos+24,b.data()+16,24)||
                   le16(b.data()+16)<22||le16(b.data()+16)>length-18||
                   le16(b.data()+18)!=s.source_bits||le32(b.data()+20)!=3||
                   !std::equal(pcm_guid.begin(),pcm_guid.end(),b.begin()+24))return false;
            }
            fmt=true;
        } else if(tag(b.data(),"data")) {
            if(data||length==0) return false;
            data=true;s.data=pos+8;data_bytes=length;
        }
        pos=next;
    }
    if(!fmt||!data||data_bytes%s.frame_bytes()) return false;
    s.frames=data_bytes/s.frame_bytes();
    if(!s.select_window(window,loop))return false;
    s.loop=loop;if(!s.remember(path))return false;impl_->sources.emplace(key(track),std::move(s));return true;
}
#include "native_lossless_manifest.inc"
bool LosslessMusicCatalog::verify_pcm(TrackKey track,std::uint64_t *verified) {
    if(verified)*verified=0;
    auto it=impl_->sources.find(key(track));if(it==impl_->sources.end())return false;
    auto &s=it->second;
    s.close(); // recheck file identity/size/time even if previously active
    struct Close {Source &source;~Close(){source.close();}} close{s};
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
    const auto it = impl_->sources.find(key(track));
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
            if (!s.read(s.data + at*s.frame_bytes(),raw.data(),count*s.frame_bytes())) return false;
            for (std::size_t i=0;i<chunk.size();++i)
                chunk[i] = s.source_bits == 24 ? pcm24(raw.data()+i*3) : std::bit_cast<std::int16_t>(le16(raw.data()+i*2));
        }
        samples = samples.subspan(chunk.size());
        frame += count;
        if (s.loop && frame == end) frame=s.loop->begin;
    }
    return true;
}
}
