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
// Source24 -> existing mixer16 only. Deterministic nearest-even conversion,
// no per-channel noise, resampling or extra playback cursor. int64 avoids
// abs(INT32_MIN), signed shifts and overflow at positive full-scale rounding.
std::int16_t mixer16(std::int32_t fullscale) {
    const auto wide=std::int64_t(fullscale),magnitude=wide<0?-wide:wide;
    auto rounded=magnitude/65536;const auto remainder=magnitude%65536;
    if(remainder>32768||(remainder==32768&&(rounded&1)))++rounded;
    const auto value=wide<0?-rounded:rounded;
    return static_cast<std::int16_t>(std::clamp<std::int64_t>(value,-32768,32767));
}
std::int16_t pcm24(const unsigned char* p) {
    const std::uint32_t raw=std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16);
    const auto signed24=raw&0x800000?std::int64_t(raw)-0x1000000:std::int64_t(raw);
    return mixer16(static_cast<std::int32_t>(signed24*256));
}
#include "native_lossless_reader.inc"

}
struct LosslessMusicCatalog::Impl {
    std::map<std::uint64_t,Source> sources;
    std::uint64_t clock{};
    bool source_bound_loops{};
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
    // add() admits precisely this PCM format. Return a value so future clear or
    // manifest reload cannot invalidate a caller's metadata snapshot.
    return TrackDescription{48000,2,it->second.playback_frames,it->second.loop,static_cast<std::uint16_t>(it->second.source_bits)};
}
std::vector<TrackEntry> LosslessMusicCatalog::tracks() const {
    std::vector<TrackEntry> result;result.reserve(impl_->sources.size());
    for(const auto &[identity,s]:impl_->sources)result.push_back({{std::uint32_t(identity>>32),std::uint32_t(identity)},
        {48000,2,s.playback_frames,s.loop,static_cast<std::uint16_t>(s.source_bits)}});
    return result;
}
bool LosslessMusicCatalog::source_bound_loops_enabled() const { return impl_->source_bound_loops; }
void LosslessMusicCatalog::clear() {
    if(revision_==std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("lossless catalog revision exhausted");
    impl_->sources.clear();impl_->source_bound_loops=false;++revision_;
}
bool LosslessMusicCatalog::add(TrackKey track,const std::filesystem::path& path,std::optional<FrameLoop> loop,std::optional<SourceWindow> window) {
    if(revision_==std::numeric_limits<std::uint64_t>::max()||impl_->sources.contains(key(track))) return false;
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
        impl_->sources.emplace(key(track),std::move(s));++revision_;return true;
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
    s.loop=loop;if(!s.remember(path))return false;impl_->sources.emplace(key(track),std::move(s));++revision_;return true;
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
bool LosslessMusicCatalog::replace(TrackKey track,std::uint64_t offset,std::span<std::int16_t> left,std::span<std::int16_t> right) {
    if(left.size()!=right.size()||left.empty()||left.size()>max_block_frames) return false;
    // Reject any overlap, including partially overlapping planar destinations.
    const auto l=reinterpret_cast<std::uintptr_t>(left.data()),r=reinterpret_cast<std::uintptr_t>(right.data());
    const auto bytes=left.size_bytes();
    if(l<r ? r-l<bytes : l-r<bytes) return false;
    auto it=impl_->sources.find(key(track));if(it==impl_->sources.end()) return false;
    auto& s=it->second;
    if(!s.loop&&(offset>s.playback_frames||left.size()>s.playback_frames-offset)) return false;
    if(!impl_->activate(s))return false;
    std::array<unsigned char,max_block_frames*6> raw;
    std::array<drflac_int16,max_block_frames*2> decoded;
    std::size_t done=0;
    // Map once, then advance inside the bounded source domain: UINT64_MAX
    // playback offsets cannot overflow when crossing a loop boundary.
    auto frame=offset;
    if(s.loop&&frame>=s.loop->end) frame=s.loop->begin+(frame-s.loop->begin)%(s.loop->end-s.loop->begin);
    while(done<left.size()) {
        const auto end=s.loop?s.loop->end:s.playback_frames;
        const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(left.size()-done,end-frame));
        if(!count) return false;
        if(s.flac) {
            if(!s.read_flac_cached(s.source_begin+frame,decoded.data()+done*2,count,s.source_begin+end)) return false;
        } else if(!s.read(s.data+(s.source_begin+frame)*s.frame_bytes(),raw.data()+done*s.frame_bytes(),count*s.frame_bytes())) return false;
        done+=count;frame+=count;
        if(s.loop&&frame==s.loop->end) frame=s.loop->begin;
    }
    for(std::size_t i=0;i<left.size();++i) {
        left[i]=s.flac?decoded[i*2]:s.source_bits==24?pcm24(raw.data()+i*6):std::bit_cast<std::int16_t>(le16(raw.data()+i*4));
        right[i]=s.flac?decoded[i*2+1]:s.source_bits==24?pcm24(raw.data()+i*6+3):std::bit_cast<std::int16_t>(le16(raw.data()+i*4+2));
    }
    return true;
}
}
