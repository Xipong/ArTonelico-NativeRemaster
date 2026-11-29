#pragma once

#include "at1_fmv_frame.hpp"

namespace ps2::gs::at1_fmv {

// The opening, the blocking 320x224 rolls and M000_010 share the
// 0x14D3D0 CT32 CNT/CNT/REFE writer. M000_010 enters through the VM poll.
struct MovieColumnDma {
    static constexpr unsigned extent=160, first_roll=85, last_roll=source::vm_record;
    static constexpr bool supports(unsigned record) {
        return record==35 || (record>=first_roll && record<=last_roll);
    }
    static constexpr unsigned payload_bytes(unsigned record) { return geometry(record).strip_size(); }
    static constexpr unsigned qwc(unsigned record) { return payload_bytes(record)/16; }
    static constexpr std::uint64_t reg(unsigned record) {
        return 16ull|(std::uint64_t(geometry(record).decoded_height())<<32);
    }
    static constexpr std::uint64_t image_tag(unsigned count) {
        return (2ull<<58)|0x8000u|count;
    }
    struct Source { std::uint64_t lease{}; unsigned block{}; std::uint16_t column{}, record{}; };
    static_assert(sizeof(Source)==16);

    static bool valid(const Source &s,unsigned bytes) {
        return s.lease && s.block<=0x3fffu && supports(s.record) &&
            s.column<geometry(s.record).strips() && bytes==payload_bytes(s.record);
    }
    static std::optional<Source> metadata(const std::uint8_t *wire,unsigned bytes) {
        Source source;
        if (!wire || bytes<sizeof source) return {};
        std::memcpy(&source,wire,sizeof source);
        if (!valid(source,bytes-sizeof source)) return {};
        return source;
    }

    static constexpr std::uint64_t buf(unsigned block) { return (std::uint64_t(block)<<32)|(1ull<<48); }
    static std::optional<std::span<const std::uint8_t>> inspect(std::span<const std::uint8_t> ram,unsigned tadr,
        unsigned ref,Source metadata,unsigned &madr) {
        if (!supports(metadata.record)) return {};
        const auto bytes=payload_bytes(metadata.record), count=qwc(metadata.record);
        const auto chain=at1_fmv::source::physical(tadr);
        if ((chain|ref)&15u || chain>ram.size() || extent>ram.size()-chain ||
            ref>ram.size() || bytes>ram.size()-ref || !valid(metadata,bytes)) return {};
        const auto read=[&](unsigned off) { std::uint64_t value; std::memcpy(&value,ram.data()+chain+off,8); return value; };
        const auto same=[&](unsigned off,std::uint64_t low,std::uint64_t high) {
            return read(off)==low && read(off+8)==high;
        };
        const auto end=read(144);
        const auto raw_ref=unsigned(end>>32);
        if (read(0)!=0x10000003u || read(64)!=0x10000004u ||
            !same(16,0x1000000000000002ull,0xe) || !same(32,buf(metadata.block),0x50) ||
            !same(48,reg(metadata.record),0x52) || !same(80,0x1000000000000002ull,0xe) ||
            !same(96,0,0x51) || !same(112,0,0x53) || !same(128,image_tag(count),0) ||
            unsigned(end)!=count || at1_fmv::source::physical(raw_ref)!=ref) return {};
        madr=raw_ref+bytes;
        return ram.subspan(ref,bytes);
    }

    template<class Emit>
    static void replay(Source source,std::span<const std::uint8_t> pixels,Emit emit) {
        const auto q=[](std::uint64_t lo,std::uint64_t hi) {Reg128 r{};r.d[0]=lo;r.d[1]=hi;return r;};
        const std::array first{q(0x1000000000000002ull,0xe),q(buf(source.block),0x50),q(reg(source.record),0x52)};
        const auto count=qwc(source.record);
        const std::array second{q(0x1000000000000002ull,0xe),q(0,0x51),q(0,0x53),q(image_tag(count),0)};
        emit(reinterpret_cast<const std::uint8_t *>(first.data()),3u);
        emit(reinterpret_cast<const std::uint8_t *>(second.data()),4u);
        emit(pixels.data(),count);
    }
};
class RollDmaScope {
    bool armed_{};
public:
    explicit RollDmaScope(const Cpu &);
    ~RollDmaScope();
    RollDmaScope(const RollDmaScope &)=delete;
};
bool offer_roll_dma(unsigned chain,unsigned &madr);

// Source-bound calls; ordinary DMA/GIF paths and guest registers are not
// replaced. The first hook precedes the original upload, the second owns
// the actual descriptor/decoded source, and the third follows both syncs.
void arm(const Cpu &cpu);
void ready(const Cpu &cpu);
void finish(const Cpu &cpu);

enum class Playback { player, original };

constexpr bool use_whole_frame(unsigned record, Playback playback) {
    const auto *movie=retail_movie(record);
    return playback != Playback::original && movie && !movie->subtitle_only;
}

inline unsigned first_upload_candidate(std::span<const std::uint8_t> ram, const Cpu &cpu, Playback playback) {
    using namespace source;
    const auto loop = physical(cpu.r[30].w[0]);
    const auto object = physical(cpu.r[19].w[0]);
    if (playback == Playback::original || cpu.r[17].w[0] || !loop || !object || ((loop|object)&15u) ||
        std::uint64_t(loop)+208u > ram.size() || std::uint64_t(object)+420u > ram.size()) return 0;
    const auto word = [&](std::uint32_t addr) {
        std::uint32_t result;
        std::memcpy(&result,ram.data()+addr,4);
        return result;
    };
    const auto *movie = supported_movie(ram,loop,object,word(loop+192));
    if (!movie) return 0;
    const auto g = movie->geometry;
    return word(loop+152)==draw_return &&
           word(loop+160)==ready_return &&
           word(object+204)==std::uint32_t(movie->loop) && !word(object+208) &&
           word(object+212)<=unsigned(movie->alternate_audio) &&
           word(object+412)==g.scale_bits() && word(object+416)==g.scale_bits() &&
           word(object+68)==g.decoded_width() && word(object+72)==g.decoded_height() ? movie->record : 0;
}

// EE-thread lease across AOT yield/resume; no state is serialized. The render
// owner invalidates the id before servicing any unrelated ordered event.
struct SourceLease {
    const Cpu *cpu{};
    std::uint32_t loop{}, sp{}, record{};
    std::uint64_t id{};
    std::optional<Frame> frame;

    bool matches(const Cpu &c) const {
        return cpu==&c && c.r[30].w[0]==loop && c.r[29].w[0]==sp;
    }
    void begin(const Cpu &c, std::uint64_t token, unsigned expected_record) {
        cpu=&c; loop=c.r[30].w[0]; sp=c.r[29].w[0]; id=token; record=expected_record; frame.reset();
    }
    void observe(std::span<const std::uint8_t> ram, const Cpu &c) {
        if (matches(c) && !c.r[17].w[0]) {
            frame=capture_before_submit(ram,c);
            if (frame && frame->record != record) frame.reset();
        }
    }
};

}
