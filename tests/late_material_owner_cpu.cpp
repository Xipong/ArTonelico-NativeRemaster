#include "at1_late_material_owner.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/memory.hpp"
#include "gs/queue.hpp"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <string>

namespace ps2 {
std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on = false;
std::uint32_t g_watch_base, g_watch_end;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
std::uint64_t slow_ld64(std::uint32_t) { std::abort(); }
void slow_st64(std::uint32_t, std::uint64_t) { std::abort(); }
std::uint64_t frame_count() { return 33150; }
namespace at1_pipe_material_census {
void observe_material(const Cpu &c, std::uint32_t pc, std::uint32_t d, std::uint32_t a, std::uint64_t v) {
    namespace own = at1_late_material_owner;
    const auto lease = own::image(d)==263 ? own::Lease{9,31443,0x45670,0x123ab8} : own::Lease{};
    own::store(c,frame_count(),pc,d,a,v,lease);
}
}
}
namespace at1::native_ui::packet_consumer { void invalidate() { std::abort(); } }
namespace ps2 {
namespace own = at1_late_material_owner;
namespace q = gs::queue;
#include "late_owner_walk.inc"
void authored_store(Cpu &c) {
#include "late_owner_writer.inc"
}
struct Sink {
    unsigned path=3, writes{};
    void tag(const Path &,const Reg128 &) {}
    static bool runs(std::uint64_t regs,std::uint32_t n) {
        for (unsigned i=0;i<n;++i) if (((regs>>(4*i))&15u)==14) return false;
        return true;
    }
    void packed_run(const std::uint8_t *,unsigned n,std::uint64_t,unsigned,unsigned) { writes+=n; }
    void packed(unsigned,const Reg128 &) { ++writes; }
    void reglist(unsigned,std::uint64_t) { ++writes; }
    void image(const std::uint8_t *,unsigned) { std::abort(); }
};
}
int main() {
    using namespace ps2;
    constexpr auto descriptor = own::descriptors+263*own::stride;
    constexpr auto a = 0x1000u;
    constexpr std::uint64_t tex0 = 0x20059205dd30b780;
    assert(own::focus(tex0) && !own::focus(tex0 ^ (1ull<<20)));
    st64(descriptor+32,tex0);
    Cpu c{}; c.r[14].w[0]=descriptor; c.r[13].w[0]=a; c.r[31].w[0]=0x179bc4;
    st64(a,0x1000000000008001); st64(a+8,6); // actual PACKED TEX0
    authored_store(c);
    std::memcpy(g_ram+a+32,g_ram+a,32); // byte-identical neighbouring packet, NOT same owner
    q::Ring vu, render;
    vu.start(4096); render.start(4096);
    vu.post(q::kGif,3,4,g_ram+a,64);
    q::Header h; const std::uint8_t *payload;
    q::role()=q::Role::Vu;
    assert(vu.peek(h,payload)); assert(vu.peek(h,payload)); // peeking is not popping
    render.post(q::kGif,3,4,payload,64);
    vu.pop(h);
    q::role()=q::Role::Render;
    assert(render.peek(h,payload));
    tail_trace::source_frame=33150;
    Path path{}; Sink sink{};
    walk(path,payload,4,sink);
    render.pop(h);
    assert(sink.writes==2 && !path.active);

    // Byte-identical overlap invalidates the old writer before transport.
    q::role()=q::Role::Emulation;
    st64(a+16,tex0);
    st64(a,0x1000000000008001); st64(a+8,14); st64(a+24,6); // actual A+D
    render.post(q::kGif,3,2,g_ram+a,32);
    q::role()=q::Role::Render;
    assert(render.peek(h,payload));
    walk(path,payload,2,sink); render.pop(h);
    assert(sink.writes==3 && !path.active);

    // REGLIST receives genuine descriptor with a different storage location.
    q::role()=q::Role::Emulation;
    c.r[13].w[0] = a+64;
    st64(a+64,0x1400000000008001); st64(a+72,7);
    authored_store(c);
    render.post(q::kGif,3,2,g_ram+a+64,32);
    q::role()=q::Role::Render;
    assert(render.peek(h,payload)); walk(path,payload,2,sink); render.pop(h);
    assert(sink.writes==4 && !path.active);

    // Same packed TEX0, same packet location, but the *executed load* reads
    // a different descriptor. Do not import the old ID or its source lease.
    q::role()=q::Role::Emulation;
    c.r[14].w[0] = descriptor+own::stride*4;
    st64(c.r[14].w[0]+32,tex0);
    authored_store(c);
    render.post(q::kGif,3,2,g_ram+a+64,32);
    q::role()=q::Role::Render;
    assert(render.peek(h,payload)); walk(path,payload,2,sink); render.pop(h);
    assert(sink.writes==5 && !path.active);
    std::puts("real AOT operand, both queue copies and all original GIF TEX0 encodings preserved");
}
