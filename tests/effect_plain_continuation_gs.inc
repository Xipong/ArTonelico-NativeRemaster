// Real GIF parsing and GS assembly of the source-produced packet stream.
#include <cassert>
#include <fstream>
int main(int argc,char **argv) {
    using namespace ps2;assert(argc==3);
    struct Result { unsigned long long draws{},clears{};gs::State state{};std::array<std::uint64_t,128> writes{}; };
    const auto run=[](const char *path) {
        std::ifstream file(path,std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
        assert(!bytes.empty() && bytes.size()%16==0);fresh(0);gs::g_primitives=0;
        gs::gpu::effect_draws=gs::gpu::effect_clears=gs::gpu::effect_transfers=0;
        std::fill_n(gs::g_writes,128,0u);gif::render(3,bytes.data(),unsigned(bytes.size()/16));
        assert(!gif::g_paths[3].active && gs::g_primitives==gs::gpu::effect_draws);
        assert(!gs::gpu::effect_transfers && !gs::image_qwords);
        Result out{gs::gpu::effect_draws,gs::gpu::effect_clears,gs::g_state,{}};
        std::copy_n(gs::g_writes,128,out.writes.begin());return out;
    };
    const auto before=run(argv[1]),after=run(argv[2]);
    assert(before.clears<=3 && before.draws>before.clears);
    assert(after.draws==0 && after.clears==0);
    assert(before.state.prim==after.state.prim && before.state.count==after.state.count);
    for (unsigned i:{4,5}) {
        assert(!after.writes[i]);assert(before.writes[i]+before.writes[i+8]==after.writes[i+8]);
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
    std::printf("plain/layered GS kicks=%llu -> %llu, clears=%llu -> %llu, inherited state preserved\n",
                before.draws,after.draws,before.clears,after.clears);
}
