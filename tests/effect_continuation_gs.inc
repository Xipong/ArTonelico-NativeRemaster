// Replay the exact AOT output in the existing extracted production GIF and
// GS CPU assembly witness. The draw callback is a recorder, never a GPU.
#include <cassert>
#include <fstream>
int main(int argc,char **argv) {
    using namespace ps2;
    assert(argc==4);
    struct Result {
        unsigned long long draws{}, clears{};
        gs::State gs_state{};
        std::array<std::uint64_t,128> writes{};
    };
    auto test=[&](const char *path) {
        std::ifstream in(path,std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
        assert(!bytes.empty() && bytes.size()%16==0);
        fresh(0);
        gs::g_primitives=0;
        gs::gpu::effect_draws=gs::gpu::effect_clears=gs::gpu::effect_transfers=0;
        std::fill_n(gs::g_writes,128,0u);
        gif::render(3,bytes.data(),unsigned(bytes.size()/16));
        assert(!gif::g_paths[3].active && gs::g_primitives==gs::gpu::effect_draws);
        assert(gs::gpu::effect_transfers==0 && gs::image_qwords==0);
        Result result{gs::gpu::effect_draws,gs::gpu::effect_clears,gs::g_state,{}};
        std::copy_n(gs::g_writes,128,result.writes.begin());
        return result;
    };
    const auto before=test(argv[1]), after=test(argv[2]);
    std::printf("retail effect kicks=%llu -> %llu, target clears=%llu -> %llu\n",
        before.draws,after.draws,before.clears,after.clears);
    assert(before.clears==3 && before.draws>before.clears);
    assert(after.draws==0 && after.clears==0);
    assert(before.gs_state.count==after.gs_state.count && before.gs_state.prim==after.gs_state.prim);
    for (unsigned i : {4,5}) {
        assert(after.writes[i]==0);
        assert(before.writes[i]+before.writes[i+8]==after.writes[i+8]);
    }
    for (unsigned i=0;i<128;++i) {
        if (i==4 || i==5 || i==12 || i==13) continue;
        assert(before.writes[i]==after.writes[i]);
    }
    for (unsigned i=0;i<2;++i) {
        const auto &a=before.gs_state.ctx[i], &b=after.gs_state.ctx[i];
        assert(a.frame==b.frame && a.zbuf==b.zbuf && a.test==b.test && a.alpha==b.alpha);
        assert(a.scissor==b.scissor && a.xyoffset==b.xyoffset && a.tex0==b.tex0);
    }
    const auto pre_store=test(argv[3]);
    std::printf("pre-store cut kicks=%llu target clears=%llu\n",pre_store.draws,pre_store.clears);
    assert(pre_store.draws==0 && pre_store.clears==0);
    bool retained_texture_state=true;
    for (unsigned i=0;i<2;++i) {
        const auto &a=before.gs_state.ctx[i], &b=pre_store.gs_state.ctx[i];
        assert(a.frame==b.frame && a.zbuf==b.zbuf && a.test==b.test && a.alpha==b.alpha);
        retained_texture_state&=a.tex0==b.tex0;
    }
    assert(!retained_texture_state); // early removal discards a nonlocal TEX0 write
}
