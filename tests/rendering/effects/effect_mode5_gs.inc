// Actual production GIF parser/GS assembler on the mode-5 retail output.
// This boundary counts draws and verifies GS state; it is not a rasterizer.
#include <cassert>
#include <fstream>
int main(int argc,char **argv) {
    using namespace ps2;
    assert(argc==3);
    struct Result {
        unsigned long long draws{},clears{};
        gs::State state{};
        std::array<std::uint64_t,128> writes{};
        std::vector<std::array<std::uint64_t,6>> materials;
    };
    const auto run=[](const char *path) {
        std::ifstream in(path,std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
        assert(!bytes.empty() && bytes.size()%16==0);
        fresh(0);gs::g_primitives=0;
        gs::gpu::effect_draws=gs::gpu::effect_clears=gs::gpu::effect_transfers=0;
        gs::gpu::effect_materials.clear();std::fill_n(gs::g_writes,128,0u);
        gif::render(3,bytes.data(),unsigned(bytes.size()/16));
        assert(!gif::g_paths[3].active && gs::g_primitives==gs::gpu::effect_draws);
        assert(!gs::gpu::effect_transfers && !gs::image_qwords);
        Result out{gs::gpu::effect_draws,gs::gpu::effect_clears,gs::g_state,{},gs::gpu::effect_materials};
        std::copy_n(gs::g_writes,128,out.writes.begin());return out;
    };
    const auto before=run(argv[1]),after=run(argv[2]);
    assert(before.clears==2 && before.draws>before.clears);
    assert(after.draws==0 && after.clears==0 && after.materials.empty());
    assert(before.state.prim==after.state.prim && before.state.count==after.state.count);
    for (unsigned i:{4,5}) {
        assert(after.writes[i]==0);
        assert(before.writes[i]+before.writes[i+8]==after.writes[i+8]);
    }
    for (unsigned i=0;i<128;++i) {
        if (i==4 || i==5 || i==12 || i==13) continue;
        assert(before.writes[i]==after.writes[i]);
    }
    for (unsigned i=0;i<2;++i) {
        const auto &a=before.state.ctx[i],&b=after.state.ctx[i];
        assert(a.frame==b.frame && a.zbuf==b.zbuf && a.test==b.test && a.alpha==b.alpha);
        assert(a.scissor==b.scissor && a.xyoffset==b.xyoffset && a.tex0==b.tex0);
    }
    bool additive=false,source_over=false;
    for (const auto &m:before.materials) {
        if ((m[5]&0x3fffu)!=0x3800) continue; // this fixture's authored temporary
        additive|=m[4]==0x8000000048ULL;
        source_over|=m[4]==0x8000000044ULL;
    }
    assert(additive && source_over); // ordered original wave + ordinary consumers
    std::printf("mode5 original GS kicks=%llu -> %llu, clears=%llu -> %llu, state_writes_preserved=1\n",
                before.draws,after.draws,before.clears,after.clears);
}
