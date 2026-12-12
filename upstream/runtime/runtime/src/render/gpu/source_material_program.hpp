#pragma once

#include "native_raster_state.hpp"
#include <algorithm>
#include <bit>

namespace ps2::renderer::material_program {

struct Program {
    std::array<std::uint32_t,gpu::hw::kSceneRasterWords> setup{};
    std::uint32_t mip_policy{},mip_top{};

    // The compiler already discards policies with no levels or filter
    // change. Fixed nonpositive LOD always uses the magnification filter.
    bool selects_mip() const noexcept {
        const auto bias=(mip_policy>>16)&0xfffu;
        return mip_policy && (!(mip_policy&1u) || (bias && bias<0x800u));
    }
};

inline std::uint32_t mip_top(std::uint32_t policy) noexcept {
    if(!policy)return 0;
    const auto maximum=std::min((policy>>1)&7u,6u),mode=(policy>>5)&7u;
    if(!maximum || mode<2)return 0;
    if(policy&1u) {
        const auto bias=int(((policy>>16)&0xfffu)^0x800u)-0x800;
        if(bias<=0)return 0;
        return std::min((unsigned(bias)+((mode&1u) ? 15u : 8u))/16u,maximum);
    }
    return maximum;
}

// The shader reads one sampler policy. Level images are owned by the texture.
inline std::uint32_t sampler_policy(std::uint64_t tex1) noexcept {
    const auto maximum=std::min(unsigned((tex1>>2)&7u),6u);
    const auto mag=unsigned((tex1>>5)&1u),min=unsigned((tex1>>6)&7u);
    if (mag==unsigned(min==1 || min>=4) && (!maximum || min<2)) return 0;
    const auto scale=unsigned((tex1>>19)&3u),bias=unsigned((tex1>>32)&0xfffu);
    return 0x80000000u|unsigned(tex1&1u)|(maximum<<1)|(mag<<4)|(min<<5)|(scale<<8)|(bias<<16);
}

template<class State,class Context>
inline Program base_program(const State &state,std::uint64_t attr,const Context &c) noexcept {
    using R=gpu::hw::SceneRasterState;
    const auto tex0=c.tex0,test=c.test,wrap=c.clamp;
    Program program;
    auto &w=program.setup;

    // Attribute bits 3..6 and the three TEST enables are contiguous in both formats.
    w[R::draw_flags]=unsigned((attr>>3)&15u) | unsigned((attr>>4)&16u) |
        unsigned((c.zbuf>>27)&32u) | unsigned((test&1u)<<6) | unsigned((test>>7)&0x380u) |
        unsigned((state.pabe&1u)<<10) | unsigned((state.colclamp&1u)<<11) |
        unsigned((c.fba&1u)<<12) | unsigned((tex0>>21)&8192u) |
        unsigned((c.tex1&32u)<<9) | unsigned(state.texa&32768u);
    w[R::target_width]=c.native_width;
    w[R::color_psm]=unsigned((c.frame>>24)&63u);
    w[R::color_write_mask]=unsigned(c.frame>>32);
    const auto depth=0x30u|unsigned((c.zbuf>>24)&15u);
    w[R::depth_psm]=depth;
    w[R::maximum_depth]=depth==0x31 ? 0xffffffu : depth==0x32 || depth==0x3a ? 65535u : UINT32_MAX;
    w[R::test_blend_sample_modes]=unsigned((test>>1)&7u)|(unsigned((test>>12)&3u)<<4)|
        (unsigned((test>>17)&3u)<<8)|(unsigned(c.alpha&255u)<<12)|
        (unsigned((tex0>>35)&3u)<<20)|(unsigned(wrap&15u)<<24)|
        (unsigned(state.scanmsk&3u)<<28);
    w[R::alpha_reference]=unsigned((test>>4)&255u);
    w[R::scissor_x]=unsigned(c.scissor)&0x07ff07ffu;
    w[R::scissor_y]=unsigned(c.scissor>>32)&0x07ff07ffu;
    w[R::texture_psm]=unsigned((tex0>>20)&63u);
    w[R::texture_log2_extent]=std::min(unsigned((tex0>>26)&15u),10u)|
        (std::min(unsigned((tex0>>30)&15u),10u)<<8);
    w[R::palette_offset]=unsigned((tex0>>51)&15u);
    w[R::palette_flags]=unsigned((tex0>>56)&31u);
    w[R::wrap_x]=unsigned((wrap>>4)&1023u)|(unsigned((wrap>>14)&1023u)<<16);
    w[R::wrap_y]=unsigned((wrap>>24)&1023u)|(unsigned((wrap>>34)&1023u)<<16);
    w[R::fog_rgb]=unsigned(state.fogcol&0xffffffu);
    w[R::texture_color_mask]=UINT32_MAX;
    if (attr&16u) {
        program.mip_policy=sampler_policy(c.tex1);
        program.mip_top=mip_top(program.mip_policy);
    }
    return program;
}

// FIX and TEXA's two alpha values are direct shader parameters. Varying
// them does not create another program. AEM still changes raster flags.
class Compiler {
    using Key=std::array<std::uint64_t,10>;
    struct Entry {
        Key key{UINT64_MAX}; // texture selectors cannot occupy the full word
        Program program;
    };
    static constexpr unsigned index_bits=7;
    std::array<Entry,1u<<index_bits> entries_{};
    Entry *last_{};

public:
    Compiler()=default;
    Compiler(const Compiler &)=delete;
    Compiler &operator=(const Compiler &)=delete;

    template<class State,class Context>
    const Program &acquire(const State &state,std::uint64_t attr,const Context &c) noexcept {
        const Key key{
            c.tex0&((0x1ffffull<<20)|(15ull<<51)|(31ull<<56)),
            c.tex1&(1ull|(127ull<<2)|(3ull<<19)|(0xfffull<<32)),
            c.clamp&0xfffffffffffULL, c.scissor&0x07ff07ff07ff07ffULL,
            c.alpha&255u,c.test&0x7ffffu,c.frame&0xffffffff3f000000ULL,
            c.zbuf&0x10f000000ULL,
            (std::uint64_t(c.native_width)<<32)|(state.fogcol&0xffffffu),
            (attr&0x178u)|(state.texa&32768u)|((state.scanmsk&3u)<<16)|
                ((state.pabe&1u)<<18)|((state.colclamp&1u)<<19)|((c.fba&1u)<<21)
        };
        auto *entry=last_;
        if(!entry || entry->key!=key) {
            std::uint64_t hash=0;
            for(auto word:key)hash=std::rotl(hash,9)^word;
            entry=&entries_[(hash*0x9e3779b97f4a7c15ull)>>(64-index_bits)];
            if(entry->key!=key) {
                entry->key=key;
                entry->program=base_program(state,attr,c);
            }
            last_=entry;
        }
        auto &w=entry->program.setup;
        w[gpu::hw::SceneRasterState::blend_fixed_alpha]=unsigned((c.alpha>>32)&255u);
        w[gpu::hw::SceneRasterState::texture_alpha]=unsigned(state.texa&255u)|(unsigned((state.texa>>24)&0xff00u));
        return entry->program;
    }
};

} // namespace ps2::renderer::material_program
