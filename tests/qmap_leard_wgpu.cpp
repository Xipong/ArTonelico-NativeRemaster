// Headless retail Qmap consumer replay. The separate writer fixture exercises
// the original AOT producer and packet transport; here the inputs to the draw
// consumer are the archived effective registers/vertices and decoded material.
#include "gs/gpu/gpu.cpp"
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2::gs { void build_tables(); }
namespace ps2::gs::gpu {
namespace {
using U = std::uint32_t;
constexpr U scale = 3, samples = scale * scale;
constexpr U atlas_width = 256, tbp = 0x2fc0, tbw = 4;
constexpr U fbp = 4480, fbw = 10;
struct Rect { U x, y, w, h; };
// Capture footprint in logical GS pixels (not in final drawable coordinates).
constexpr Rect rois[] = {{128,95,92,80}, {380,205,64,76}};
struct Draw { State state; std::array<Vertex,3> vertices; };

void require(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}

Draw read_draw(std::istream &in) {
    Draw packet{};
    auto &s = packet.state;
    auto &c = s.ctx[0];
    auto &v = packet.vertices;
    in >> s.prim >> c.xyoffset >> c.scissor >> c.tex0 >> c.tex1 >> c.clamp >> c.alpha >> c.test >> c.frame
       >> c.zbuf >> s.texa >> s.pabe >> c.fba >> s.colclamp >> s.scanmsk;
    require(bool(in) && (s.prim & 519) == 4 && (c.tex0 & 0x3fffu) == tbp &&
            (c.frame & 511u) * 32 == fbp, "captured Qmap triangle state");
    for (auto &p : v) {
        U r{},g{},b{},a{},f{},sbits{},tbits{},qbits{};
        in >> p.x >> p.y >> p.z >> p.u >> p.v >> r >> g >> b >> a >> sbits >> tbits >> qbits >> f;
        require(bool(in), "captured Qmap vertex");
        p.r=r; p.g=g; p.b=b; p.a=a; p.f=f;
        p.s=std::bit_cast<float>(sbits); p.t=std::bit_cast<float>(tbits); p.q=std::bit_cast<float>(qbits);
    }
    s.prmodecont = 1;
    return packet;
}

template<class F> void visit_roi(F &&f) {
    for (const auto &r : rois)
        for (U y=r.y; y<r.y+r.h; ++y)
            for (U x=r.x; x<r.x+r.w; ++x)
                f(std::size_t(address32(fbp,fbw,x,y)/4)*samples);
}

int replay(char **args) {
    build_tables();
    require(init(Mode::primary) && g_scale == scale && atlas_dma::consumer && !g_pc_scene,
            "offscreen 3x compatibility raster and production atlas consumer");
    // Depth starts at zero: the archived probe recorded only destination color.
    // The stock render must match the actual captured result before using this seed.
    std::ifstream asset(args[1],std::ios::binary), trace(args[2]);
    std::vector<std::uint8_t> indices(atlas_width*atlas_width);
    std::array<U,512> palette{};
    std::vector<U> seed(std::size_t(kMemorySize/4)*samples);
    asset.read(reinterpret_cast<char*>(indices.data()),indices.size());
    asset.read(reinterpret_cast<char*>(palette.data()),256*sizeof(U));
    visit_roi([&](std::size_t word) { asset.read(reinterpret_cast<char*>(&seed[word]),samples*sizeof(U)); });
    require(bool(asset), "decoded atlas, CLUT and captured color seed");
    atlas_dma::Cell cell{}, neighbour{};
    trace >> cell.left >> cell.top >> cell.right >> cell.bottom
          >> neighbour.left >> neighbour.top >> neighbour.right >> neighbour.bottom;
    const Draw first = read_draw(trace), second = read_draw(trace), other = read_draw(trace);
    for (U y=0; y<atlas_width; ++y) for (U x=0; x<atlas_width; ++x) {
        const auto a=hd_locate(19,tbp,tbw,x,y);
        const U mask=255u<<a.shift, index=U(indices[y*atlas_width+x])<<a.shift;
        for (U j=0; j<samples; ++j) {
            auto &word=seed[a.word*samples+j];
            word=(word&~mask)|index;
        }
    }
    wgpuQueueWriteBuffer(g_queue,g_clut,0,palette.data(),sizeof(palette));
    g_clut_slot=0;
    auto kick = [&](Draw p, const atlas_dma::Cell *owner, bool point = false) {
        if (point) p.state.ctx[0].tex1=0;
        ++g_setup_generation;
        if (owner) atlas_dma::consumer(p.state,p.vertices.data(),3,*owner);
        else draw(p.state,p.vertices.data(),3);
    };
    std::ofstream pixels(args[3],std::ios::binary);
    for (U mode=0; mode<9; ++mode) {
        wgpuQueueWriteBuffer(g_queue,g_vram,0,seed.data(),seed.size()*sizeof(U));
        switch (mode) {
        case 0: kick(first,nullptr); break;
        case 1: kick(first,&cell); break;
        case 2: kick(first,nullptr); kick(second,nullptr); break;
        case 3: kick(first,&cell); kick(second,&cell); break;
        case 4: kick(first,nullptr,true); break;
        case 5: kick(first,&cell,true); break;
        case 6: kick(first,&neighbour); break;
        case 7: kick(first,nullptr); kick(other,nullptr); break;
        case 8: kick(first,nullptr); kick(other,&cell); break;
        }
        std::vector<U> color, clut;
        U actual_scale{};
        read_state(color,actual_scale,clut);
        require(actual_scale==scale && color.size()==seed.size(), "actual compatibility VRAM readback");
        visit_roi([&](std::size_t word) { pixels.write(reinterpret_cast<const char*>(&color[word]),samples*sizeof(U)); });
    }
    require(bool(pixels), "write replay readback");
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu

int main(int argc, char **argv) {
    try { return argc == 4 ? ps2::gs::gpu::replay(argv) : 2; }
    catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
