struct FlacCloser { void operator()(drflac* p) const { drflac_close(p); } };
struct Source {
    std::ifstream file;
    std::unique_ptr<drflac,FlacCloser> flac;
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
    bool open_flac() {
        auto *stream = file.rdbuf();
        if (stream->pubseekpos(0, std::ios::in) == std::streampos(-1)) return false;
        const auto read = [](void *user, void *out, std::size_t count) -> std::size_t {
            return static_cast<std::filebuf *>(user)->sgetn(static_cast<char *>(out), count);
        };
        const auto seek = [](void *user, int offset, drflac_seek_origin origin) -> drflac_bool32 {
            auto direction = std::ios::beg;
            if (origin == DRFLAC_SEEK_CUR) direction = std::ios::cur;
            if (origin == DRFLAC_SEEK_END) direction = std::ios::end;
            return static_cast<std::filebuf *>(user)->pubseekoff(offset, direction, std::ios::in) != std::streampos(-1);
        };
        const auto tell = [](void *user, drflac_int64 *offset) -> drflac_bool32 {
            *offset = static_cast<std::filebuf *>(user)->pubseekoff(0, std::ios::cur, std::ios::in);
            return *offset >= 0;
        };
        flac.reset(drflac_open(read, seek, tell, stream));
        return flac && flac->channels == 2 && flac->sampleRate == 48000;
    }
    bool reopen() {
        std::error_code ec;
        if(std::filesystem::canonical(path,ec)!=path||ec)return false;
        if(std::filesystem::file_size(path,ec)!=physical_bytes||ec)return false;
        if(std::filesystem::last_write_time(path,ec)!=modified||ec)return false;
        file.open(path, std::ios::binary);
        if (!file || (is_flac && (!open_flac() || flac->bitsPerSample != source_bits || flac->totalPCMFrameCount != frames))) {
            close();
            return false;
        }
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