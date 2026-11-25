#pragma once

#include "at1_fmv_frame.hpp"

namespace ps2::gs::at1_fmv {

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
