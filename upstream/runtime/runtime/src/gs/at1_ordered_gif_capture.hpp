#pragma once

#include "ps2/cpu.hpp"
#include "queue.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace ps2::gs {

// One render-queue owner can stage a contiguous PATH3 window. The original
// message boundaries matter to GIF and to diagnostics, even when a validator
// can read the bytes as one stream. Nothing is suppressed by the buffer.
template<unsigned MaxQwc, unsigned MaxMessages = 4096>
struct OrderedGifCapture {
    std::uint64_t id{};
    unsigned used{}, messages{};
    std::array<Reg128, MaxQwc> bytes;
    std::array<unsigned, MaxMessages> lengths;

    std::span<const Reg128> stream() const { return std::span(bytes).first(used); }

    bool append(const std::uint8_t *data, unsigned qwc, unsigned size) {
        if (!data || !qwc || qwc > bytes.size()-used || qwc != size/16 || (size&15u) || messages == lengths.size()) return false;
        std::memcpy(bytes.data()+used, data, size);
        used += qwc;
        lengths[messages++] = qwc;
        return true;
    }

    template<class Render>
    void replay(Render &&render) {
        id = 0;
        unsigned offset = 0;
        for (unsigned i=0; i<messages; ++i) {
            render(3, reinterpret_cast<const std::uint8_t *>(bytes.data()+offset), lengths[i]);
            offset += lengths[i];
        }
        used = messages = 0;
    }

    // A matching controller message is handled by the caller. All other
    // events (including malformed/overflowing PATH3) see the original prefix
    // before they run. The caller still owns and delivers the current event.
    template<class Render>
    bool stage(const queue::Header &h, const std::uint8_t *payload, bool own_control, Render &&render) {
        if (!id || own_control) return false;
        if (h.type == queue::kGif && h.arg0 == 3 && append(payload,h.arg1,h.bytes)) return true;
        replay(render);
        return false;
    }
};

}
