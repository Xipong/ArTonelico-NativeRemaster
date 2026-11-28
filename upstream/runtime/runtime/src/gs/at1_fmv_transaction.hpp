#pragma once

#include "at1_fmv_whole_frame.hpp"
#include "gpu/at1_hd_textures.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <memory>
#include <utility>

namespace ps2::gs::at1_fmv {

inline constexpr unsigned image_qwc = strip_bytes / 16;
inline constexpr unsigned draw_qwc = 9;
inline constexpr unsigned packed_draw_qwc = draw_qwc - 2; // TEXFLUSH precedes the draw
inline constexpr std::uint64_t draw_graphics_tag = 0x60ab400000008001ull;
inline constexpr std::uint64_t draw_graphics_regs = 0xffffffffff535361ull;
inline constexpr unsigned upload_header_qwc = 7;
inline constexpr unsigned transaction_qwc = strip_count * (upload_header_qwc + image_qwc + draw_qwc);
inline constexpr char material_key[] = "at1/fmv/whole-ct32";

struct PacketWitness {
    std::uint64_t tex0;
    std::array<Vertex, 2> first;
};

struct Refusal {
    const char *stage = "lease";
    std::size_t qword{};
    std::uint64_t actual[2]{}, expected[2]{};
};

// The pinned producer emits two A+D tags from 0x14D078, followed by one
// IMAGE tag and its DMA payload. 0x10DE48/0x111844 then write the TEXFLUSH
// and PRE/PRIM sprite. The whole N=40 stream must match, not just the tag
// shape or the first rectangle. Extra registers (including ALPHA/FINISH)
// have no role here and abort the transaction; replay retains them.
inline std::optional<PacketWitness> qualify(std::span<const Reg128> stream, const Frame &frame, Refusal *why = nullptr) {
    if (why) why->stage = "extent";
    const auto g = geometry(frame.record);
    if (!g.scale) return {};
    const auto w = g.decoded_width(), h = g.decoded_height(), payload = g.strip_size()/16;
    const auto stride = upload_header_qwc + payload + draw_qwc;
    if (stream.size() != g.strips()*stride || frame.pixels.size() != w*h || frame.tbp > 0x3fffu ||
        frame.x > 65535u-width*16 || frame.y > 65535u-height*16) return {};
    const auto same = [&](const Reg128 &q, std::uint64_t lo, std::uint64_t hi) {
        if (q.d[0] == lo && q.d[1] == hi) return true;
        if (why) *why = {"packet",std::size_t(&q-stream.data()),{q.d[0],q.d[1]},{lo,hi}};
        return false;
    };
    constexpr auto ad = 1ull<<60;
    constexpr auto row_bytes = strip_width*sizeof(std::uint32_t);
    const std::uint64_t colors0 = (frame.rgba&255u) | (std::uint64_t((frame.rgba>>8)&255u)<<32);
    const std::uint64_t colors1 = ((frame.rgba>>16)&255u) | (std::uint64_t(frame.rgba>>24)<<32);
    const auto tex0 = stream[upload_header_qwc + payload + 4].d[0];
    for (unsigned i=0; i<g.strips(); ++i) {
        const auto *q = stream.data() + stride*i;
        if (!same(q[0],ad|2u,0xe) || !same(q[1],(std::uint64_t(frame.tbp)<<32)|(1ull<<48),0x50) ||
            !same(q[2],strip_width|(std::uint64_t(h)<<32),0x52) || !same(q[3],ad|2u,0xe) ||
            !same(q[4],0,0x51) || !same(q[5],0,0x53) || !same(q[6],(2ull<<58)|0x8000u|payload,0)) return {};
        const auto *pixels = reinterpret_cast<const std::uint8_t *>(q+upload_header_qwc);
        for (unsigned y=0; y<h; ++y)
            if (std::memcmp(pixels+y*row_bytes,frame.pixels.data()+y*w+i*strip_width,row_bytes)) {
                if (why) *why = {"image",stride*i+upload_header_qwc+y*row_bytes/16};
                return {};
            }
        q += upload_header_qwc + payload;
        const auto x = frame.x+i*g.strip_dx(), phase=g.phase();
        if (!same(q[0],ad|0x8001u,0xe) || !same(q[1],0,0x3f) || !same(q[2],draw_graphics_tag,draw_graphics_regs) ||
            !same(q[3],colors0,colors1) || !same(q[4],tex0,0) || !same(q[5],phase|(std::uint64_t(phase)<<32),0) ||
            !same(q[6],x|(std::uint64_t(frame.y)<<32),0) || !same(q[7],(strip_width*16+phase)|(std::uint64_t(h*16+phase)<<32),0) ||
            !same(q[8],(x+g.strip_dx())|(std::uint64_t(frame.y+height*16)<<32),0)) return {};
    }
    std::array<Vertex, 2> v{};
    for (auto &p:v) {
        p.x=frame.x; p.y=frame.y; p.q=1.0f; p.u=p.v=g.phase();
        p.r=std::uint8_t(frame.rgba); p.g=std::uint8_t(frame.rgba>>8);
        p.b=std::uint8_t(frame.rgba>>16); p.a=std::uint8_t(frame.rgba>>24);
    }
    v[1].x+=g.strip_dx(); v[1].y+=height*16;
    v[1].u+=strip_width*16; v[1].v+=h*16;
    return PacketWitness{tex0,v};
}

// Keep at most the last distinct complete image. A different playhead or
// modulation can reuse an identical decoded RGBA payload, but changed alpha
// or a single changed pixel cannot. No digest collision can alter pixels.
struct FrameMaterial {
    std::shared_ptr<const at1::hd::Image> last;
    std::shared_ptr<const at1::hd::Image> take(Frame &frame) try {
        const auto g = geometry(frame.record);
        if (!g.scale || frame.pixels.size()!=g.decoded_width()*g.decoded_height()) return {};
        if (last && last->width==g.decoded_width() && last->height==g.decoded_height() && last->blocks == frame.pixels) {
            frame.pixels.clear();
            return last;
        }
        auto image = std::make_shared<at1::hd::Image>();
        image->key = material_key;
        image->width = g.decoded_width();
        image->height = g.decoded_height();
        image->format = 4;
        image->blocks = std::move(frame.pixels);
        frame.pixels.clear();
        return last = std::move(image);
    } catch (const std::bad_alloc &) { return {}; }
};

struct PreparedFrame {
    std::shared_ptr<const at1::hd::Image> image;
    Geometry geometry;
    std::uint64_t tex0, rgbaq;
    std::array<Vertex, 2> first;

    std::array<Vertex, 2> strip_vertices(unsigned strip) const {
        auto vertices = first;
        for (auto &vertex : vertices) vertex.x += strip * geometry.strip_dx();
        return vertices;
    }
};

inline std::optional<PreparedFrame> prepare(std::span<const Reg128> stream, Frame &frame, const State &inherited,
                                            FrameMaterial &materials, Refusal *why = nullptr) {
    auto packet = qualify(stream, frame, why);
    if (!packet) return {};
    State state = inherited;
    state.prim = 0x156;
    state.ctx[0].tex0 = packet->tex0;
    // CLD and Z writes remain ordered against the compatible scratch uploads.
    if (!expand(frame,state,packet->first)) {
        if (why) *why = {"draw-state",0,{packet->tex0,0},{}};
        return {};
    }
    for (auto &vertex : packet->first) {
        vertex.s = std::bit_cast<float>(std::uint32_t(inherited.st));
        vertex.t = std::bit_cast<float>(std::uint32_t(inherited.st >> 32));
        vertex.f = std::uint8_t(inherited.fog >> 56);
    }
    if (frame.subtitle_track) {
        const auto g = geometry(frame.record);
        subtitles::apply(*frame.subtitle_track,frame.record,frame.source_picture,frame.source_rate,
                         g.decoded_width(),g.decoded_height(),frame.pixels,retail_movie(frame.record)->card_outline);
    }
    if (why) why->stage = "material";
    if (auto image = materials.take(frame)) {
        const auto rgbaq = frame.rgba | (std::uint64_t{0x3f800000} << 32);
        return PreparedFrame{std::move(image),geometry(frame.record),packet->tex0,rgbaq,packet->first};
    }
    return {};
}

// The caller proved the complete transaction. Preserve every original
// fragment of the transfer/TEXFLUSH prefix, but retire each complete sprite
// at its original ordered boundary without submitting its payload to GIF.
template<class Capture, class Render, class Draw>
void deliver(Capture &capture, const PreparedFrame &frame, Render &&render, Draw &&draw) {
    const auto stride = upload_header_qwc + frame.geometry.strip_size()/16 + draw_qwc;
    const auto draw_start = stride - packed_draw_qwc;
    unsigned absolute = 0;
    capture.replay([&](int path, const std::uint8_t *data, unsigned qwc) {
        while (qwc) {
            const auto local = absolute % stride;
            const bool transfer = local < draw_start;
            const auto run = std::min(qwc, (transfer ? draw_start : stride) - local);
            if (transfer) render(path, data, run);
            else if (local == draw_start) draw(frame, absolute / stride);
            absolute += run;
            data += std::size_t(run) * 16;
            qwc -= run;
        }
    });
    assert(absolute == frame.geometry.strips() * stride);
}

template<class Capture, class Render, class Draw>
bool commit(Capture &capture, std::uint64_t id, Frame *frame, const State &inherited, FrameMaterial &materials,
            bool ready, Render &&render, Draw &&draw, Refusal *why = nullptr) {
    if (!id || capture.id != id) return false;
    if (why && (!ready || !frame)) why->stage = !ready ? "owner" : "frame";
    if (ready && frame) if (auto replacement = prepare(capture.stream(), *frame, inherited, materials, why)) {
        deliver(capture, *replacement, render, draw);
        return true;
    }
    capture.replay(render);
    return false;
}

}
