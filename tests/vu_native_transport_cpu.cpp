// Receiver test: Message construction is controlled; original VU authentication
// has its own private fixture. GPU draw_impl and unrelated image/CLUT/signal
// effects are boundaries. Ring, dispatch, GIF and GS vertex ownership are real.
#include "at1_vu_visibility.hpp"
#include "at1_model_transport.hpp"
#include "at1_scene_provenance.hpp"
#include "at1_native_ui.hpp"
#include "at1_native_packets.hpp"
#include "at1_hud_packets.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

namespace vv = at1::vu_visibility;
using ps2::Reg128;
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::cerr << "check " << __LINE__ << ": " #x "\n"; std::abort(); } } while (0)

namespace ps2::gs {
State g_state{};
unsigned g_writes[128]{}, g_primitives{}, g_setup_generation{};
const char *g_gsseq = nullptr;
bool hardware = true;
bool gpu_on() { return hardware; }
struct Draw { State state{}; std::array<Vertex,3> vertices{}; int count{}; bool native{}; };
std::vector<Draw> draws;
std::vector<std::uint8_t> images;
unsigned signal_calls{}, transfer_calls{}, clut_calls{}, trace_calls{};
namespace trace {
bool g_any = false;
bool draw(State &, int) { ++trace_calls; return true; }
void transfer(const State &, std::uint64_t) {}
}
namespace gpu {
bool g_pc_scene = true;
void draw_impl(const State &s, const Vertex *v, int count, bool native) {
    CHECK(count >= 1 && count <= 3);
    Draw out{};
    std::memcpy(&out.state, &s, sizeof s);
    std::memcpy(out.vertices.data(), v, count * sizeof(Vertex));
    out.count = count; out.native = native;
    draws.push_back(out);
}
void texflush() {}
void image_begin(const State &) {}
void local_copy(const State &) {}
/* ACTUAL_GPU */
}
struct Transfer { bool active{}; };
Transfer g_transfer{};
unsigned g_carried{};
bool trace_display() { return false; }
void load_clut(std::uint64_t) { ++clut_calls; }
void download_source(const State &) {}
void feed_image(const std::uint8_t *data, std::size_t bytes) { images.insert(images.end(), data, data + bytes); }
void write_image(const std::uint8_t *data, std::uint32_t qwc) { feed_image(data, std::size_t(qwc) * 16); }
void signal(std::uint32_t, std::uint64_t) { ++signal_calls; }
void note_transfer(std::uint32_t, std::uint64_t) { ++transfer_calls; }
static void write_packed_generic(std::uint32_t, const Reg128 &);
/* ACTUAL_GS */
}

namespace ps2::gif {
/* ACTUAL_WALK */
Path g_paths[4], g_scan[4];
std::uint64_t g_tags[4][4]{}, g_last_tag[4][2]{};
struct Odd { unsigned count{}; };
Odd g_missing[4], g_runaway[4];
bool exists(std::uint32_t reg) { return reg < 128; } // diagnostics only
void note(Odd &o, int, std::uint32_t, char, std::uint32_t) { ++o.count; }
constexpr int kEndPacket = 0x100;
struct Held {
    bool masked = false, mid_packet = false, flowing = false;
    std::uint64_t left = 0;
    bool eop = false;
    std::vector<std::uint8_t> data;
} g_held;
/* ACTUAL_SINK */
void render(int, const std::uint8_t *, std::uint32_t);
void transfer(int, const std::uint8_t *, std::uint32_t);
void render_vu_visibility(const vv::Message &);
/* ACTUAL_TRANSPORT */
}

namespace ps2 {
bool consume_vu(gs::queue::Ring &ring) {
    gs::queue::Header h{}; const std::uint8_t *payload = nullptr;
    if (!ring.peek(h, payload)) return false;
    switch (h.type) {
    /* ACTUAL_VU_CASE */
    case gs::queue::kGif: gif::transfer(static_cast<int>(h.arg0), payload, h.arg1); break;
    default: CHECK(false);
    }
    ring.pop(h); return true;
}
namespace gs {
bool consume_render(queue::Ring &ring) {
    queue::Header h{}; const std::uint8_t *payload = nullptr;
    if (!ring.peek(h, payload)) return false;
    switch (h.type) {
    /* ACTUAL_RENDER_CASE */
    case queue::kGif: gif::render(static_cast<int>(h.arg0), payload, h.arg1); break;
    default: CHECK(false);
    }
    ring.pop(h); return true;
}
}
}

using namespace ps2;
struct FixtureOptions {
    unsigned carried{}, primitive = 4, partial_path{};
    bool trace{}, sequence{}, native_scene = true, hardware = true;
    unsigned offset0 = 1728 * 16, offset1 = 1728 * 16;
};
void reset(const FixtureOptions &o = {}) {
    std::memset(&gs::g_state, 0, sizeof gs::g_state);
    gs::g_state.prim = o.primitive;
    gs::g_state.prmodecont = 1;
    gs::g_state.ctx[0].xyoffset = o.offset0 | (std::uint64_t(1824 * 16) << 32);
    gs::g_state.ctx[1].xyoffset = o.offset1 | (std::uint64_t(1824 * 16) << 32);
    gs::g_state.fog = std::uint64_t(37) << 56;
    gs::g_state.count = o.carried;
    for (unsigned i = 0; i < 3; ++i) {
        gs::g_state.queue[i].x = 60000 + i;
        gs::g_state.queue[i].y = 61000 + i;
        gs::g_state.queue[i].z = 0xfedc0000 + i;
    }
    for (unsigned i = 0; i < 512; ++i) gs::g_state.clut[i] = 0x10203040u + i;
    std::fill(std::begin(gs::g_writes), std::end(gs::g_writes), 0);
    gs::g_primitives = gs::g_setup_generation = gs::trace_calls = 0;
    gs::signal_calls = gs::transfer_calls = gs::clut_calls = 0;
    gs::draws.clear(); gs::images.clear();
    gs::g_gsseq = o.sequence ? "trace-boundary" : nullptr;
    gs::trace::g_any = o.trace; gs::gpu::g_pc_scene = o.native_scene; gs::hardware = o.hardware;
    for (auto &p : gif::g_paths) p = {};
    for (auto &p : gif::g_scan) p = {};
    std::memset(gif::g_tags, 0, sizeof gif::g_tags);
    std::memset(gif::g_last_tag, 0, sizeof gif::g_last_tag);
    gif::g_held = {};
    if (o.partial_path) {
        auto &p = gif::g_paths[o.partial_path];
        p.active = true; p.flg = 2; p.nloop = 1024;
    }
}
struct Result {
    gs::State state{};
    std::array<unsigned,128> writes{};
    unsigned primitives{}, setup{}, traced{}, cluts{}, signals{}, transfers{};
    std::vector<gs::Draw> canonical, native;
    std::vector<std::uint8_t> images;
};
Result result() {
    Result r;
    std::memcpy(&r.state, &gs::g_state, sizeof r.state);
    std::copy(std::begin(gs::g_writes), std::end(gs::g_writes), r.writes.begin());
    r.primitives = gs::g_primitives; r.setup = gs::g_setup_generation; r.traced = gs::trace_calls;
    r.cluts = gs::clut_calls; r.signals = gs::signal_calls; r.transfers = gs::transfer_calls;
    r.images = gs::images;
    for (const auto &d : gs::draws) (d.native ? r.native : r.canonical).push_back(d);
    return r;
}
void same_canonical(const Result &a, const Result &b) {
    CHECK(!std::memcmp(&a.state, &b.state, sizeof a.state));
    CHECK(a.writes == b.writes && a.primitives == b.primitives && a.setup == b.setup);
    CHECK(a.traced == b.traced && a.cluts == b.cluts && a.signals == b.signals && a.transfers == b.transfers);
    CHECK(a.images == b.images && a.canonical.size() == b.canonical.size());
    for (unsigned i = 0; i < a.canonical.size(); ++i) {
        CHECK(a.canonical[i].count == b.canonical[i].count);
        CHECK(!std::memcmp(&a.canonical[i].state, &b.canonical[i].state, sizeof(gs::State)));
        CHECK(!std::memcmp(a.canonical[i].vertices.data(), b.canonical[i].vertices.data(), sizeof a.canonical[i].vertices));
    }
}
std::uint64_t serial = 1;
void put(vv::Message &m, unsigned index, Reg128 q) {
    CHECK(index < vv::kMaxQwc);
    std::memcpy(m.stream.data() + 16 * index, &q, sizeof q);
}
Reg128 get(const vv::Message &m, unsigned index) {
    Reg128 q{}; CHECK(index < vv::kMaxQwc);
    std::memcpy(&q, m.stream.data() + 16 * index, sizeof q); return q;
}
vv::Message message(unsigned prim = 4, unsigned xyz = 5, bool pre = true, bool slow = false) {
    vv::Message m{}; m.serial = serial++; m.epoch = 10;
    const unsigned nreg = slow ? 4 : 3;
    m.qwc = 1 + 6 * nreg;
    Reg128 tag{};
    tag.d[0] = 6u | 32768u | (std::uint64_t(pre) << 46) | (std::uint64_t(prim) << 47) | (std::uint64_t(nreg) << 60);
    tag.d[1] = 2u | (1u << 4) | (xyz << 8) | (slow ? (14u << 12) : 0u);
    put(m, 0, tag);
    for (unsigned i = 0; i < 6; ++i) {
        Reg128 st{}, rgba{}, vertex{}, ad{};
        st.f[0] = .25f * (i + 1); st.f[1] = .125f * (i + 1); st.f[2] = 1.f + .125f * i;
        rgba.w[0] = 10 + i; rgba.w[1] = 20 + i; rgba.w[2] = 30 + i; rgba.w[3] = 120 + i;
        vertex.w[0] = 1728 * 16 - 512 + i * 32;
        vertex.w[1] = 1824 * 16 + 300 + i * 48;
        vertex.w[2] = xyz == 4 ? ((1234 + i) << 4) : (1234 + i);
        vertex.w[3] = (i == 5 ? 0u : 32768u) | (xyz == 4 ? (unsigned(40 + i) << 4) : 0u);
        const unsigned at = 1 + i * nreg;
        put(m, at, st); put(m, at + 1, rgba); put(m, at + 2, vertex);
        if (slow) { ad.d[1] = 0x7f; put(m, at + 3, ad); }
        if (i == 2 || i == 3) m.allow_native[at + 2] = 1;
    }
    CHECK(vv::valid_message(m)); return m;
}
Result baseline(const vv::Message &m, const FixtureOptions &o = {}) {
    reset(o);
    if (m.qwc <= vv::kMaxQwc) gif::render(1, m.stream.data(), m.qwc);
    return result();
}
Result compare(vv::Message &m, unsigned native, const FixtureOptions &o = {}) {
    auto bytes = m;
    const auto expected = baseline(m, o);
    reset(o); gif::render_vu_visibility(m);
    const auto observed = result();
    same_canonical(expected, observed);
    CHECK(observed.native.size() == native);
    CHECK(!std::memcmp(&bytes, &m, sizeof m));
    return observed;
}
void compare_rejected(vv::Message m) {
    CHECK(!vv::valid_message(m)); compare(m, 0);
}
void check_delivered(gs::queue::Ring &ring, const vv::Message &m) {
    gs::queue::Header h{}; const std::uint8_t *payload = nullptr;
    CHECK(ring.peek(h, payload));
    CHECK(h.type == gs::queue::kGifVuVisibility && h.bytes == sizeof m && h.arg0 == 1 && h.arg1 == m.qwc);
    CHECK(!std::memcmp(payload, &m, sizeof m));
}

int main() {
    // Real GS assembly, both XYZ encodings and all triangle topologies. Native
    // draws retain complete source vertices, material state and source order.
    for (unsigned prim : {3u,4u,5u}) for (unsigned xyz : {4u,5u}) {
        auto m = message(prim, xyz);
        auto r = compare(m, prim == 3 ? 1 : 2);
        CHECK(r.primitives == 1 && r.canonical.size() == 1);
        for (unsigned draw = 0; draw < r.native.size(); ++draw) {
            const auto &d = r.native[draw]; CHECK(d.count == 3 && (d.state.prim & 7u) == prim);
            for (unsigned i = 0; i < 3; ++i) {
                unsigned source = i;
                if (draw && prim == 4) ++source;
                if (draw && prim == 5 && i) ++source;
                CHECK(d.vertices[i].x == 1728 * 16 - 512 + source * 32);
                CHECK(d.vertices[i].y == 1824 * 16 + 300 + source * 48);
                CHECK(d.vertices[i].z == 1234 + source && d.vertices[i].r == 10 + source);
                CHECK(d.vertices[i].g == 20 + source && d.vertices[i].b == 30 + source && d.vertices[i].a == 120 + source);
                CHECK(d.vertices[i].s == .25f * (source + 1) && d.vertices[i].t == .125f * (source + 1));
                CHECK(d.vertices[i].q == 1.f + .125f * source && d.vertices[i].u == 0 && d.vertices[i].v == 0);
                CHECK(d.vertices[i].f == (xyz == 4 ? 40 + source : 37));
            }
        }
    }
    for (unsigned prim : {0u,1u,2u,6u,7u}) { auto m = message(prim); compare(m, 0); }
    for (unsigned mode = 0; mode < 5; ++mode) {
        FixtureOptions o;
        if (mode == 0) o.trace = true;
        if (mode == 1) o.sequence = true;
        if (mode == 2) o.native_scene = false;
        if (mode == 3) o.hardware = false;
        if (mode == 4) o.offset0 += 16;
        auto m = message(); compare(m, 0, o);
    }
    { FixtureOptions o; o.offset0 += 16; auto m = message(4 | 512); compare(m, 2, o); }
    // Foreign carried vertices require a real PRE/PRIM reset. A clean empty
    // queue is also a valid owner; a metadata claim never changes GS state.
    { FixtureOptions o; o.carried = 2; auto m = message(4,5,false); compare(m, 0, o); }
    { FixtureOptions o; o.carried = 2; auto m = message(); compare(m, 2, o); }
    { auto m = message(4,5,false); compare(m, 2); }
    { auto m = message(4,5,true,true); compare(m, 0); }
    for (unsigned format : {1u,2u}) {
        // A prior PRE cannot carry permission across REGLIST or image data.
        auto m = message(4,5,false); auto original = m;
        m.stream.fill(0); m.allow_native.fill(0); m.qwc += 3;
        Reg128 pre{}, tag{}, data{};
        pre.d[0] = (std::uint64_t(1) << 46) | (std::uint64_t(4) << 47) | (std::uint64_t(1) << 60);
        tag.d[0] = 1u | (std::uint64_t(format) << 58) | (std::uint64_t(1) << 60); tag.d[1] = 15;
        put(m,0,pre); put(m,1,tag); put(m,2,data);
        std::memcpy(m.stream.data()+48,original.stream.data(),original.qwc*16);
        for(unsigned i=0;i<original.qwc;++i)m.allow_native[i+3]=original.allow_native[i];
        CHECK(vv::valid_message(m)); compare(m,0);
    }
    { auto m = message(3); m.allow_native.fill(0); m.allow_native[3] = 1; CHECK(vv::valid_message(m)); compare(m, 0); }
    { auto m = message(); FixtureOptions o; o.carried=2;
      const auto source=get(m,18); CHECK(!(source.w[3]&32768));
      reset(o);gs::write_packed(5,source);const auto expected=result();
      reset(o);gs::write_packed_vu(5,source,true);same_canonical(expected,result());
      CHECK(result().native.empty()&&result().canonical.size()==1); }
    // Identical bytes at a different address have no permission.
    { auto m = message(); const auto expected = baseline(m); reset();
      gif::GsSink sink{1}; sink.vu_visibility = &m; sink.vu_vertices_owned = true;
      auto foreign = m.stream; gif::walk(gif::g_paths[1], foreign.data(), m.qwc, sink);
      same_canonical(expected, result()); CHECK(result().native.empty()); }
    // Explicit PACKED PRIM inside a packet also retires a carried strip.
    { auto m = message(4,5,false); auto original = m; m.stream.fill(0); m.allow_native.fill(0); m.qwc += 2;
      Reg128 tag{}, prim{}; tag.d[0] = 1u | (std::uint64_t(1) << 60); prim.d[0] = 4;
      put(m,0,tag); put(m,1,prim);
      std::memcpy(m.stream.data()+32, original.stream.data(), original.qwc*16);
      for (unsigned i=0;i<original.qwc;++i) m.allow_native[i+2]=original.allow_native[i];
      CHECK(vv::valid_message(m)); FixtureOptions o; o.carried=2; compare(m,2,o); }
    // Permission belongs to the actual XYZ qword with original ADC=1.
    for (unsigned variant=0; variant<13; ++variant) {
        auto m=message();
        if(variant==0)m.serial=0;
        if(variant==1)m.epoch=0;
        if(variant==2)m.reserved=1;
        if(variant==3)m.qwc=0;
        if(variant==4)m.allow_native[9]=2;
        if(variant==5)m.allow_native[m.qwc]=1;
        if(variant==6)m.allow_native[0]=1;
        if(variant==7)m.allow_native[1]=1;
        if(variant==8)m.allow_native[2]=1;
        if(variant==9)m.allow_native[18]=1;
        if(variant==10)--m.qwc;
        if(variant==11){auto q=get(m,0);q.d[0]&=~std::uint64_t(32768);put(m,0,q);}
        if(variant==12)++m.qwc;
        compare_rejected(m);
    }
    { auto m=message();m.qwc=vv::kMaxQwc+1;compare_rejected(m); }
    // Every fragment split falls through the original walker; no receipt
    // combines the fragments into an extra draw.
    { const auto full=message(); const auto expected=baseline(full);
      for(unsigned split=1;split<full.qwc;++split) {
        auto first=full,second=full;first.qwc=split;second.qwc=full.qwc-split;
        first.allow_native.fill(0);second.allow_native.fill(0);second.stream.fill(0);
        for(unsigned i=0;i<split;++i)first.allow_native[i]=full.allow_native[i];
        std::memcpy(second.stream.data(),full.stream.data()+split*16,second.qwc*16);
        for(unsigned i=0;i<second.qwc;++i)second.allow_native[i]=full.allow_native[split+i];
        CHECK(!vv::valid_message(first)&&!vv::valid_message(second));
        reset();gif::render_vu_visibility(first);gif::render_vu_visibility(second);
        same_canonical(expected,result());CHECK(result().native.empty());
      }
    }
    for(unsigned path=1;path<4;++path){FixtureOptions o;o.partial_path=path;auto m=message();compare(m,0,o);}
    { auto m=message();compare(m,2);compare(m,0); // replay still executes original bytes once
      m.serial=serial++;m.epoch=9;compare(m,0);
      m.serial=1;m.epoch=11;compare(m,0);
      m.serial=serial++;m.epoch=11;compare(m,2); }
    // Synchronous producer ownership, followed by the real render queue and
    // finally both production queue owners. Mutating a caller after post never
    // changes the receipt or byte stream delivered by the ring.
    { auto m=message();m.epoch=12;const auto expected=baseline(m);reset();gif::transfer_vu_visibility(m);
      same_canonical(expected,result());CHECK(result().native.size()==2); }
    gs::queue::render().start(65536);gs::queue::role()=gs::queue::Role::Emulation;
    { auto m=message();m.epoch=12;const auto pristine=m;const auto expected=baseline(m);reset();
      gif::transfer_vu_visibility(m);m={};check_delivered(gs::queue::render(),pristine);
      gs::queue::role()=gs::queue::Role::Render;CHECK(gs::consume_render(gs::queue::render()));
      same_canonical(expected,result());CHECK(result().native.size()==2); }
    gs::queue::vu().start(65536);gs::queue::role()=gs::queue::Role::Emulation;
    { auto m=message();m.epoch=12;const auto pristine=m;const auto expected=baseline(m);reset();
      gif::transfer_vu_visibility(m);m={};check_delivered(gs::queue::vu(),pristine);
      gs::queue::role()=gs::queue::Role::Vu;CHECK(consume_vu(gs::queue::vu()));
      check_delivered(gs::queue::render(),pristine);
      gs::queue::role()=gs::queue::Role::Render;CHECK(gs::consume_render(gs::queue::render()));
      same_canonical(expected,result());CHECK(result().native.size()==2); }
    { auto m=message();m.epoch=12;const auto pristine=m;const auto expected=baseline(m);reset();
      gs::queue::role()=gs::queue::Role::Vu;gif::transfer_vu_visibility(m);m.stream.fill(255);m.allow_native.fill(0);
      check_delivered(gs::queue::render(),pristine);gs::queue::role()=gs::queue::Role::Render;
      CHECK(gs::consume_render(gs::queue::render()));same_canonical(expected,result());CHECK(result().native.size()==2); }
    // Full-sized inline payload and spilled payload both make owned copies.
    for(unsigned capacity:{65536u,262144u}) {
      gs::queue::Ring ring;ring.start(capacity);auto m=message(),pristine=m;
      ring.post(gs::queue::kGifVuVisibility,1,m.qwc,&m,sizeof m);m={};check_delivered(ring,pristine);
      gs::queue::Header h{};const std::uint8_t *p=nullptr;CHECK(ring.peek(h,p));ring.pop(h);CHECK(ring.empty());
    }
    // A wrong path/qword envelope loses its permission while bounded original
    // PATH1 bytes continue once through the actual per-owner fallback branch.
    for(unsigned owner=0;owner<2;++owner)for(unsigned field=0;field<2;++field) {
      auto m=message();m.epoch=13;const auto expected=baseline(m);reset();
      const auto path=field==0?2u:1u,qwc=field==1?m.qwc+1:m.qwc;
      if(!owner) {
        gs::queue::render().post(gs::queue::kGifVuVisibility,path,qwc,&m,sizeof m);
        CHECK(gs::consume_render(gs::queue::render()));
      } else {
        gs::queue::vu().post(gs::queue::kGifVuVisibility,path,qwc,&m,sizeof m);
        gs::queue::role()=gs::queue::Role::Vu;CHECK(consume_vu(gs::queue::vu()));
        gs::queue::Header h{};const std::uint8_t*p=nullptr;CHECK(gs::queue::render().peek(h,p));
        CHECK(h.type==gs::queue::kGif&&h.arg0==1&&h.arg1==m.qwc&&h.bytes==m.qwc*16);
        CHECK(!std::memcmp(p,m.stream.data(),h.bytes));
        gs::queue::role()=gs::queue::Role::Render;CHECK(gs::consume_render(gs::queue::render()));
      }
      same_canonical(expected,result());CHECK(result().native.empty());
    }
    // Truncated queue envelopes are never read as complete receipts.
    { auto m=message();reset();const auto expected=result();
      gs::queue::render().post(gs::queue::kGifVuVisibility,1,m.qwc,&m,sizeof m-1);
      CHECK(gs::consume_render(gs::queue::render()));same_canonical(expected,result());CHECK(result().native.empty());
      gs::queue::vu().post(gs::queue::kGifVuVisibility,1,m.qwc,&m,sizeof m-1);
      CHECK(consume_vu(gs::queue::vu()));CHECK(gs::queue::render().empty()); }
    std::cout << "PASS native VU transport: " << checks << " checks; actual rings/dispatch/GIF/GS/GPU wrappers, exact canonical state and ADC path; synthetic receipt and draw_impl boundaries, not gameplay\n";
}
