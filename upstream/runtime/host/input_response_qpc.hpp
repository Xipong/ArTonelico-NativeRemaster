#pragma once

// Opt-in Windows QA. Only .cpp owners include this journal. It does not carry
// input or alter a receipt, phase, submission, timer, or GPU readback.
#ifdef _WIN32
#include <array>
#include <atomic>
#include "ps2/source_frame_range.hpp"
#include "ps2/os.hpp"
#include <cstdint>
#include <cstdio>

namespace at1_input_response {
using Number=unsigned long long;

inline const auto &range() {
    static const auto window=ps2::diagnostics::SourceFrameRange<512>::from_environment("AT1_INPUT_RESPONSE_TRACE");
    return window;
}
inline bool enabled() { return bool(range()); }
inline bool includes(std::uint64_t frame) { return range().includes(frame); }
using ps2::os::qpc;

// x/z values are f32 bits; host input coordinates are packed integer values.
enum Tag { mouse, dispatch, goal, sweep, world };
struct Record { Tag tag; std::array<Number,8> fields; };
struct Journal {
    std::array<Record,8192> records;
    std::atomic<unsigned> used{0};
    void add(Record record) {
        const auto at=used.fetch_add(1,std::memory_order_relaxed);
        if (at<records.size()) records[at]=record;
    }
    void dump(unsigned pid,std::uint64_t frequency) const {
        const auto length=used.load(std::memory_order_relaxed);
        if (!length || !frequency) return;
        std::fprintf(stderr,"[input-qa] pid=%u qpc_hz=%llu count=%u overflow=%u\n",
            pid,Number(frequency),length,unsigned(length>records.size()));
        constexpr const char *names[]{"sdl","dispatch","goal","sweep","world"};
        for (unsigned i=0;i<length && i<records.size();++i) {
            const auto &r=records[i];const auto &v=r.fields;
            std::fprintf(stderr,"[input-qa-%s] %llu %llu %llu %llu %llu %llu %llu %llu\n",
                names[r.tag],v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7]);
        }
    }
};
inline Journal &journal() { static Journal value;return value; }
inline void add(Tag tag,std::array<Number,8> data) {journal().add({tag,data});}
}
#endif
