#pragma once

#include "ps2/cpu.hpp"
#include "gif.hpp"
#include "queue.hpp"

#include <algorithm>
#include <array>
#include <cassert>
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

    void discard() noexcept { id = used = messages = 0; }

    template<class Render>
    void replay(Render &&render) {
        id = 0;
        unsigned offset = 0;
        for (unsigned i=0; i<messages; ++i) {
            render(3, reinterpret_cast<const std::uint8_t *>(bytes.data()+offset), lengths[i]);
            offset += lengths[i];
        }
        discard();
    }

    // Only authenticated complete ranges may be retired. A refused range
    // and all bytes around a retired range keep their original fragments.
    template<class Range, class Render, class Retire>
    void replay_retiring(unsigned ranges, Range &&bounds, Render &&render, Retire &&retire) {
        unsigned offset=0, index=0;
        bool skip=false;
        replay([&](int path,const std::uint8_t *data,unsigned count) {
            while (count && index<ranges) {
                const auto [begin,end]=bounds(index);
                assert(offset<end);
                if (offset==begin) skip=retire(index);
                const auto limit=offset<begin ? begin : end;
                const auto run=std::min(count,limit-offset);
                if (offset<begin || !skip) render(path,data,run);
                offset+=run;
                if (offset==end) ++index;
                data+=std::size_t(run)*16;
                count-=run;
            }
            if (count) {
                render(path,data,count);
                offset+=count;
            }
        });
        assert(index==ranges);
    }

    template<class Render, class Retire>
    void replay_retiring_sprites(std::span<const unsigned> offsets, Render &&render, Retire &&retire) {
        replay_retiring(static_cast<unsigned>(offsets.size()),[&](unsigned index) {
            const auto begin=offsets[index];
            return std::array{begin,begin+gif::packed_image_sprite_qwc};
        },render,[&](unsigned index) {retire(index); return true;});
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
