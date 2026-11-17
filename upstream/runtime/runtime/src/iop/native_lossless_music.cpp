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
// Bound the bytes actually read, not only a racy pre-open filesystem size.
// A Windows UTF-8 BOM is accepted only at the first header, never inside paths.
enum class ManifestLine { line, end, row_limit, total_limit, read_error };
ManifestLine manifest_line(std::istream& input,std::string& line,std::size_t& consumed) {
    line.clear();char ch;
    while(input.get(ch)) {
        if(++consumed>1024*1024)return ManifestLine::total_limit;
        if(ch=='\n') {
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            return line.size()>4096?ManifestLine::row_limit:ManifestLine::line;
        }
        if(line.size()>=4097)return ManifestLine::row_limit;
        line.push_back(ch);
    }
    if(input.bad()||!input.eof())return ManifestLine::read_error;
    if(line.empty())return ManifestLine::end;
    if(line.back()=='\r')line.pop_back();
    return line.size()>4096?ManifestLine::row_limit:ManifestLine::line;
}
bool manifest_utf8(std::string_view text) {
    for(std::size_t i=0;i<text.size();) {
        const auto first=static_cast<unsigned char>(text[i++]);
        if(!first)return false;
        if(first<128)continue;
        unsigned count;std::uint32_t value,minimum;
        if(first>=0xc2&&first<=0xdf){count=1;value=first&31;minimum=0x80;}
        else if(first>=0xe0&&first<=0xef){count=2;value=first&15;minimum=0x800;}
        else if(first>=0xf0&&first<=0xf4){count=3;value=first&7;minimum=0x10000;}
        else return false;
        if(count>text.size()-i)return false;
        while(count--){const auto byte=static_cast<unsigned char>(text[i++]);if((byte&0xc0)!=0x80)return false;value=(value<<6)|(byte&63);}
        if(value<minimum||value>0x10ffff||(value>=0xd800&&value<=0xdfff))return false;
    }
    return true;
}
struct FlacCloser { void operator()(drflac* p) const { drflac_close(p); } };
struct Source {
    std::unique_ptr<drflac,FlacCloser> flac;
    std::ifstream file;
    std::optional<std::uint64_t> next_read_offset;
    std::uint64_t data=0, frames=0, source_begin=0, playback_frames=0;
    bool select_window(std::optional<SourceWindow> window, std::optional<FrameLoop> requested_loop) {
        const auto begin=window?window->begin:0, end=window?window->end:frames;
        if(begin>=end||end>frames)return false;
        source_begin=begin;playback_frames=end-begin;
        if(requested_loop&&(requested_loop->begin>=requested_loop->end||requested_loop->end>playback_frames))return false;
        loop=requested_loop;return true;
    }
    std::optional<FrameLoop> loop;
    std::filesystem::path path;
    std::filesystem::file_time_type modified{};
    std::uintmax_t physical_bytes{};
    std::uint64_t used{};
    bool is_flac{};
    unsigned source_bits=16;
    unsigned frame_bytes() const {return source_bits==24?6:4;}
    // Allocate only for active FLAC readers (catalog caps them at four).
    // Two pages keep independent cue cursors from repeatedly seeking one decoder.
    static constexpr std::size_t cache_frames=4096;
    struct PcmPage {std::uint64_t first{};std::size_t count{};std::array<drflac_int16,cache_frames*2> pcm;};
    std::unique_ptr<std::array<PcmPage,2>> pcm_cache;
    unsigned cache_next{};
    bool opened() const {return bool(flac)||file.is_open();}
    void close() {pcm_cache.reset();cache_next=0;next_read_offset.reset();flac.reset();if(file.is_open())file.close();file.clear();}
    bool remember(const std::filesystem::path &input) {
        std::error_code ec;path=std::filesystem::canonical(input,ec);if(ec)return false;
        physical_bytes=std::filesystem::file_size(path,ec);if(ec)return false;
        modified=std::filesystem::last_write_time(path,ec);if(ec)return false;
        close();return true;
    }
    bool reopen() {
        std::error_code ec;
        if(std::filesystem::canonical(path,ec)!=path||ec)return false;
        if(std::filesystem::file_size(path,ec)!=physical_bytes||ec)return false;
        if(std::filesystem::last_write_time(path,ec)!=modified||ec)return false;
        if(is_flac) {
#ifdef _WIN32
            flac.reset(drflac_open_file_w(path.c_str(),nullptr));
#else
            flac.reset(drflac_open_file(path.c_str(),nullptr));
#endif
            if(!flac||flac->channels!=2||flac->sampleRate!=48000||flac->bitsPerSample!=source_bits||flac->totalPCMFrameCount!=frames){close();return false;}
        } else {file.open(path,std::ios::binary);if(!file){close();return false;}}
        return true;
    }

    bool read(std::uint64_t at,unsigned char* dst,std::size_t size) {
        // ADX consumers often request only 32 PCM frames. Seeking for every
        // contiguous request discards ifstream read-ahead and reissues tiny I/O.
        // Keep the stream buffer until a real source-window/loop/seek jump.
        if(at>static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())||
           size>static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())||
           size>std::numeric_limits<std::uint64_t>::max()-at){next_read_offset.reset();return false;}
        if(!next_read_offset||*next_read_offset!=at) {
            file.clear();file.seekg(static_cast<std::streamoff>(at));
            if(!file){next_read_offset.reset();return false;}
        }
        if(!file.read(reinterpret_cast<char*>(dst),static_cast<std::streamsize>(size))) {
            next_read_offset.reset();return false;
        }
        next_read_offset=at+size;return true;
    }
    bool flac_position(std::uint64_t expected) const {
        const auto &frame=flac->currentFLACFrame;const auto &header=frame.header;
        const auto size=header.blockSizeInPCMFrames;
        const auto first=header.pcmFrameNumber?header.pcmFrameNumber:
            std::uint64_t(header.flacFrameNumber)*flac->maxBlockSizeInPCMFrames;
        return size && size<=flac->maxBlockSizeInPCMFrames && frame.pcmFramesRemaining<=size &&
            header.bitsPerSample==source_bits && header.sampleRate==48000 &&
            (header.channelAssignment==1 || (header.channelAssignment>=8 && header.channelAssignment<=10)) &&
            first<=frames && size<=frames-first &&
            first+size-frame.pcmFramesRemaining==expected && flac->currentPCMFrame==expected;
    }
    bool read_flac(std::uint64_t at,drflac_int16* output,std::size_t count) {
        if(at>frames || count>frames-at ||
           (flac->currentPCMFrame!=at&&!drflac_seek_to_pcm_frame(flac.get(),at)))return false;
        std::size_t done=0;
        while(done<count) {
            const auto remaining=flac->currentFLACFrame.pcmFramesRemaining;
            if(remaining && !flac_position(at+done))return false;
            // Load one sample when crossing a FLAC frame boundary, then verify
            // the physical frame number before accepting it. dr_flac may skip
            // bad-CRC frames: a logical read count alone would silently shift PCM.
            const auto n=remaining?std::min<std::size_t>({count-done,remaining,source_bits==24?std::size_t(1024):count-done}):1;
            if(source_bits==16) {
                if(drflac_read_pcm_frames_s16(flac.get(),n,output+done*2)!=n)return false;
            } else {
                std::array<drflac_int32,2048> wide;
                if(drflac_read_pcm_frames_s32(flac.get(),n,wide.data())!=n)return false;
                for(std::size_t i=0;i<n*2;++i)output[done*2+i]=mixer16(wide[i]);
            }
            if(!flac_position(at+done+n))return false;
            done+=n;
        }
        return true;
    }
    bool read_flac_cached(std::uint64_t at,drflac_int16* output,std::size_t count,std::uint64_t end) {
        if(at<source_begin||end>frames||at>end||count>end-at)return false;
        if(!pcm_cache)pcm_cache=std::make_unique<std::array<PcmPage,2>>();
        while(count) {
            PcmPage *page=nullptr;
            for(unsigned i=0;i<2;++i) {
                auto &candidate=(*pcm_cache)[i];
                if(candidate.count&&at>=candidate.first&&at-candidate.first<candidate.count) {
                    page=&candidate;cache_next=1-i;break;
                }
            }
            if(!page) {
                page=&(*pcm_cache)[cache_next];cache_next=1-cache_next;page->count=0;
                page->first=at-(at-source_begin)%cache_frames;
                const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(cache_frames,end-page->first));
                // No speculative read outside the selected source/loop domain.
                // A corrupt fill is never marked valid or copied to caller PCM.
                if(!read_flac(page->first,page->pcm.data(),n))return false;
                page->count=n;
            }
            const auto offset=static_cast<std::size_t>(at-page->first);
            const auto n=std::min(count,page->count-offset);
            std::copy_n(page->pcm.data()+offset*2,n*2,output);
            output+=n*2;at+=n;count-=n;
        }
        return true;
    }
};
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
void LosslessMusicCatalog::clear() {
    if(revision_==std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("lossless catalog revision exhausted");
    impl_->sources.clear();++revision_;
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
bool LosslessMusicCatalog::load_manifest(const std::filesystem::path& manifest,std::string *error) {
    if(error)error->clear();
    std::size_t line_number=0;
    const auto fail=[&](const char *why){if(error)*error="line "+std::to_string(line_number)+": "+why;return false;};
    if(revision_==std::numeric_limits<std::uint64_t>::max())return fail("catalog revision exhausted");
    std::error_code ec;
    const auto bytes=std::filesystem::file_size(manifest,ec);
    if(ec||bytes>1024*1024)return fail("manifest inaccessible or larger than 1 MiB");
    auto root=std::filesystem::canonical(manifest,ec).parent_path();
    if(ec)return fail("manifest path cannot be resolved");
    std::ifstream input(manifest,std::ios::binary);
    std::string line;std::size_t consumed=0;
    auto status=manifest_line(input,line,consumed);
    if(status!=ManifestLine::line)return fail("manifest header is empty, unreadable or oversized");
    ++line_number;
    if(line.starts_with("\xef\xbb\xbf"))line.erase(0,3);
    const bool v2=line=="AT1_LOSSLESS_MUSIC_V2";
    if(!v2&&line!="AT1_LOSSLESS_MUSIC_V1")return fail("expected AT1_LOSSLESS_MUSIC_V1 or V2 header (UTF-8, optional BOM)");
    LosslessMusicCatalog pending;
    std::size_t count=0;
    auto number=[](const std::string& text,auto& out) {
        const auto result=std::from_chars(text.data(),text.data()+text.size(),out);
        return result.ec==std::errc{}&&result.ptr==text.data()+text.size();
    };
    while((status=manifest_line(input,line,consumed))==ManifestLine::line) {
        ++line_number;
        if(line.size()>4096||line.find('\0')!=std::string::npos)return fail("row exceeds 4096 bytes or contains NUL");
        if(line.empty()||line[0]=='#')continue;
        if(++count>4096)return fail("manifest exceeds 4096 tracks");
        std::istringstream fields(line);
        std::string a,m,name,begin,end,source_begin,source_end,extra;
        if(!(fields>>a>>m>>std::quoted(name)>>begin>>end)||
           (v2&&!(fields>>source_begin>>source_end))||(fields>>extra))
            return fail("expected archive member quoted-relative-path loop-begin loop-end; V2 additionally requires source-begin source-end");
        std::optional<SourceWindow> window;
        if(v2&&(source_begin!="-"||source_end!="-")) {
            SourceWindow range{};
            if(!number(source_begin,range.begin)||!number(source_end,range.end))return fail("source window must be unsigned frame numbers or both dash markers");
            window=range;
        }
        TrackKey track{};
        if(!number(a,track.archive)||!number(m,track.member)||name.empty())return fail("invalid unsigned 32-bit track identity or empty path");
        if(!manifest_utf8(name))return fail("source path is not valid UTF-8");
        std::filesystem::path relative;
        try{relative=std::filesystem::path(std::u8string(name.begin(),name.end()));}catch(const std::exception&){return fail("source path is not valid UTF-8");}
        if(relative.is_absolute()||relative.has_root_name())return fail("source path must be relative");
        for(const auto& component:relative)if(component=="..")return fail("parent path traversal is forbidden");
        const auto resolved=std::filesystem::canonical(root/relative,ec);
        if(ec)return fail("source file is missing or inaccessible");
        auto rit=root.begin(),pit=resolved.begin();
        for(;rit!=root.end();++rit,++pit)if(pit==resolved.end()||*pit!=*rit)return fail("source resolves outside pack directory");
        std::optional<FrameLoop> loop;
        if(begin!="-"||end!="-") {
            FrameLoop range{};
            if(!number(begin,range.begin)||!number(end,range.end))return fail("loop points must both be unsigned frame numbers or both '-' ");
            loop=range;
        }
        if(pending.describe(track))return fail("duplicate archive/member identity");
        if(!pending.add(track,resolved,loop,window))return fail("invalid source, window or loop bounds; expected PCM16/24 stereo 48000-Hz WAV/FLAC");
    }
    if(status!=ManifestLine::end) {
        ++line_number;
        if(status==ManifestLine::row_limit)return fail("row exceeds 4096 bytes");
        if(status==ManifestLine::total_limit)return fail("manifest exceeds 1 MiB while reading");
        return fail("manifest read failed");
    }
    if(!count)return fail("manifest contains no tracks");
    impl_.swap(pending.impl_);++revision_;return true;
}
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
