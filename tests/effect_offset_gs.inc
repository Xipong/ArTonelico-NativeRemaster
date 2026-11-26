#include <cassert>
#include <fstream>
#include "effect_offset_pixels.inc"
int main(int argc,char **argv) {
    using namespace ps2;assert(argc>1);
    struct Result {
        std::uint64_t draws{};
        gs::State state{};
        std::array<std::uint64_t,128> writes{};
    };
    const auto run=[](const std::vector<std::uint8_t> &bytes) {
        assert(!bytes.empty() && bytes.size()%16==0);fresh(0);gs::g_primitives=0;
        std::fill_n(gs::g_writes,128,0u);
        gs::gpu::offset_materials.clear();gs::gpu::offset_primitives.clear();
        gif::render(3,bytes.data(),unsigned(bytes.size()/16));
        assert(!gif::g_paths[3].active && !gs::image_qwords);
        assert(gs::g_primitives==gs::gpu::offset_primitives.size());
        Result out{gs::g_primitives,gs::g_state,{}};
        std::copy_n(gs::g_writes,128,out.writes.begin());return out;
    };
    unsigned checked=0,retired=0;
    for (int file_index=1;file_index<argc;++file_index) {
        std::ifstream file(argv[file_index],std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
        const auto original=run(bytes);
        unsigned masked=0;
        for (const auto &state:gs::gpu::offset_materials) {
            const auto [prim,frame,zbuf,test,alpha,tex0,tex1,clamp,texa]=state;
            if (!(test&(1ull<<14))) continue;
            ++masked;
            assert((test&(3ull<<14))==(3ull<<14));
            assert(test==0x3c000); // DATE=DATM=1, depth ALWAYS, no alpha test
            assert(zbuf==0x102000028ull); // saved scene depth has write mask set
            assert(alpha==0x8000000044ull); // (Cs-Cd)*As/128+Cd, replacement alpha
            assert(((frame>>24)&63)==2); // CT16 scratch, including destination alpha bit
            assert(!(frame>>32)); // all RGBA channels are writable
            assert((prim&0x17)==0x16 && ((tex0>>20)&63)==19);
            assert(((tex0>>34)&7)==1); // TCC RGBA, MODULATE
            assert((clamp&15)==0); // repeating U/V
            assert(tex1==0 || tex1==0x60); // flags[14] bracket selects filtering
            assert(texa==0x8000008080ull); // AEM=1, both palette alpha choices=128
        }
        assert(masked==1);++checked;
        offset_reference::write(argv[file_index],gs::gpu::offset_primitives);
        const auto path=std::string(argv[file_index]);
        const auto cut_path=path.substr(0,path.size()-std::string("-original.gif.bin").size())+"-cut.gif.bin";
        std::ifstream cut_file(cut_path,std::ios::binary);
        if (!cut_file) continue;
        const std::vector<std::uint8_t> cut_bytes((std::istreambuf_iterator<char>(cut_file)),{});
        assert(cut_bytes.size()==bytes.size());
        const auto cut=run(cut_bytes);
        assert(original.draws>3 && cut.draws==0); // clear, HSE, overlay and final surface consumer
        assert(original.state.prim==cut.state.prim && original.state.count==cut.state.count);
        assert(original.state.texa==cut.state.texa && original.state.rgbaq==cut.state.rgbaq);
        assert(original.state.st==cut.state.st && original.state.uv==cut.state.uv);
        for (unsigned i:{4,5}) {
            assert(!cut.writes[i]);assert(original.writes[i]+original.writes[i+8]==cut.writes[i+8]);
        }
        for (unsigned i=0;i<128;++i) {
            if (i==4 || i==5 || i==12 || i==13) continue;
            assert(original.writes[i]==cut.writes[i]);
        }
        // Context contains only register words, so this includes the full
        // inherited frame/depth/test/alpha/UV/filter state without padding.
        assert(std::memcmp(original.state.ctx,cut.state.ctx,sizeof original.state.ctx)==0);
        ++retired;
    }
    assert(checked==240 && retired==24);
    std::printf("offset original GS material witnesses: %u, zero-kick retirement witnesses: %u\n",checked,retired);
}
