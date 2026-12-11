#pragma once

#include "native_raster_state.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace ps2::renderer::material_program {

// Only values read by the raster/mip compiler enter this identity. Source
// addresses, publication epochs, target identities and vertex XY offsets
// belong to other owners and cannot invalidate a material program.
struct Input {
    enum Word : unsigned {texture,filter,wrap,scissor,blend,test,color,depth,texture_alpha,dither,extent_fog,policy};
    std::array<std::uint64_t,12> words{};
    bool operator==(const Input &) const = default;
    bool same_except_color_scalars(const Input &other) const noexcept {
        return std::equal(words.begin(),words.begin()+blend,other.words.begin()) &&
            (words[blend]&255u)==(other.words[blend]&255u) &&
            std::equal(words.begin()+test,words.begin()+texture_alpha,other.words.begin()+test) &&
            (words[texture_alpha]&32768u)==(other.words[texture_alpha]&32768u) &&
            std::equal(words.begin()+dither,words.end(),other.words.begin()+dither);
    }

    template<class State,class Context>
    static Input capture(const State &state,std::uint64_t attr,const Context &context) noexcept {
        Input input;
        auto &w=input.words;
        w[texture]=context.tex0&((0x1ffffull<<20)|(15ull<<51)|(31ull<<56));
        w[filter]=context.tex1&(1ull|(127ull<<2)|(3ull<<19)|(0xfffull<<32));
        w[wrap]=context.clamp&0xfffffffffffULL;
        w[scissor]=context.scissor&0x07ff07ff07ff07ffULL;
        w[blend]=context.alpha&0xff000000ffULL;
        w[test]=context.test&0x7ffffu;
        w[color]=context.frame&0xffffffff3f000000ULL;
        w[depth]=context.zbuf&0x10f000000ULL;
        w[texture_alpha]=state.texa&0xff000080ffULL;
        w[dither]=(state.dthe&1u) ? state.dimx&0x7777777777777777ULL : 0;
        w[extent_fog]=(std::uint64_t(context.native_width)<<32)|(state.fogcol&0xffffffu);
        w[policy]=(attr&0x178u)|((state.scanmsk&3u)<<16)|((state.pabe&1u)<<18)|
            ((state.colclamp&1u)<<19)|((state.dthe&1u)<<20)|((context.fba&1u)<<21);
        return input;
    }
};

struct Program {
    std::array<std::uint32_t,gpu::hw::kSceneRasterWords> setup{};
    std::array<std::uint32_t,gpu::hw::kSceneMipWords> mip{};
    std::uint32_t flags{},mip_top{};
    std::uint64_t serial{};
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

inline void write_fixed_alpha(Program &program,std::uint64_t blend) noexcept {
    auto &word=program.setup[gpu::hw::SceneRasterState::blend_fixed_alpha_dither];
    word=(word&~255u)|unsigned((blend>>32)&255u);
}
inline void write_texture_alpha(Program &program,std::uint64_t alpha) noexcept {
    program.setup[gpu::hw::SceneRasterState::texture_alpha]=unsigned(alpha&255u)|
        (unsigned((alpha>>32)&255u)<<8);
}

// Update only operand groups whose authors changed. The same compiler serves
// first admission and a cold material transition; even a stream of unique FIX
// or TEXA values does not repack stable DIMX, scissor or mip operands.
inline unsigned update(Program &program,const Input &input,const Input *previous=nullptr) noexcept {
    using I=Input;
    using R=gpu::hw::SceneRasterState;
    const auto &v=input.words;
    const auto change=[&](I::Word word) {return previous ? v[word]^previous->words[word] : UINT64_MAX;};
    const auto attr=v[I::policy],tex0=v[I::texture],tex1=v[I::filter],test=v[I::test];
    auto &w=program.setup;
    unsigned groups=0;
    if((change(I::policy)&0x3c0178u) || (change(I::depth)&(1ull<<32)) ||
       (change(I::test)&0x1c001u) || (change(I::texture)&(1ull<<34)) ||
       (change(I::filter)&32u) || (change(I::texture_alpha)&32768u)) {
        std::uint32_t flags=0;
        if(attr&0x8u)flags|=1u;
        if(attr&0x10u)flags|=2u;
        if(attr&0x20u)flags|=4u;
        if(attr&0x40u)flags|=8u;
        if(attr&0x100u)flags|=16u;
        if((v[I::depth]>>32)&1u)flags|=32u;
        if(test&1u)flags|=64u;
        if((test>>14)&1u)flags|=128u;
        if((test>>15)&1u)flags|=256u;
        if((test>>16)&1u)flags|=512u;
        if(attr&(1u<<18))flags|=1024u;
        if(attr&(1u<<19))flags|=2048u;
        if(attr&(1u<<21))flags|=4096u;
        if((tex0>>34)&1u)flags|=8192u;
        if((tex1>>5)&1u)flags|=16384u;
        if((v[I::texture_alpha]>>15)&1u)flags|=32768u;
        if(attr&(1u<<20))flags|=65536u;
        program.flags=flags;w[R::draw_flags]=flags;++groups;
    }
    if(change(I::extent_fog)) {
        w[R::target_width]=unsigned(v[I::extent_fog]>>32);
        w[R::fog_rgb]=unsigned(v[I::extent_fog]&0xffffffu);++groups;
    }
    if(change(I::color)) {
        w[R::color_psm]=unsigned((v[I::color]>>24)&63u);
        w[R::color_write_mask]=unsigned(v[I::color]>>32);++groups;
    }
    if(change(I::depth)&(15ull<<24)) {
        const auto format=0x30u|unsigned((v[I::depth]>>24)&15u);
        w[R::depth_psm]=format;
        w[R::maximum_depth]=format==0x31 ? 0xffffffu : format==0x32 || format==0x3a ? 65535u : UINT32_MAX;
        ++groups;
    }
    if((change(I::test)&0x6300eu) || (change(I::blend)&255u) || (change(I::texture)&(3ull<<35)) ||
       (change(I::wrap)&15u) || (change(I::policy)&0x30000u)) {
        w[R::test_blend_sample_modes]=unsigned((test>>1)&7u)|(unsigned((test>>12)&3u)<<4)|
            (unsigned((test>>17)&3u)<<8)|(unsigned(v[I::blend]&255u)<<12)|
            (unsigned((tex0>>35)&3u)<<20)|(unsigned(v[I::wrap]&15u)<<24)|
            (unsigned((attr>>16)&3u)<<28);++groups;
    }
    if(change(I::test)&0xff0u) {
        w[R::alpha_reference_dither]=(w[R::alpha_reference_dither]&~255u)|unsigned((test>>4)&255u);++groups;
    }
    if(change(I::blend)&(255ull<<32)) {
        write_fixed_alpha(program,v[I::blend]);++groups;
    }
    if(change(I::dither) || (change(I::policy)&(1u<<20))) {
        w[R::alpha_reference_dither]&=255u;w[R::blend_fixed_alpha_dither]&=255u;
        if(attr&(1u<<20))for(unsigned cell=0;cell<16;++cell)
            w[R::alpha_reference_dither+cell/8]|=unsigned((v[I::dither]>>(cell*4))&7u)<<(8+(cell%8)*3);
        ++groups;
    }
    if(change(I::scissor)) {
        w[R::scissor_x]=unsigned(v[I::scissor]);w[R::scissor_y]=unsigned(v[I::scissor]>>32);++groups;
    }
    if(change(I::texture)&((0x3fffull<<20)|(15ull<<51)|(31ull<<56))) {
        w[R::texture_psm]=unsigned((tex0>>20)&63u);
        w[R::texture_log2_extent]=std::min(unsigned((tex0>>26)&15u),10u)|
            (std::min(unsigned((tex0>>30)&15u),10u)<<8);
        w[R::palette_offset]=unsigned((tex0>>51)&15u);w[R::palette_flags]=unsigned((tex0>>56)&31u);++groups;
    }
    if(change(I::wrap)&~15ull) {
        w[R::wrap_x]=unsigned((v[I::wrap]>>4)&1023u)|(unsigned((v[I::wrap]>>14)&1023u)<<16);
        w[R::wrap_y]=unsigned((v[I::wrap]>>24)&1023u)|(unsigned((v[I::wrap]>>34)&1023u)<<16);++groups;
    }
    if(change(I::texture_alpha)&0xff000000ffULL) {
        write_texture_alpha(program,v[I::texture_alpha]);++groups;
    }
    if(change(I::filter) || (change(I::policy)&16u)) {
        program.mip[0]=0;
        if(attr&16u) {
            const auto fixed=unsigned(tex1&1u),maximum=std::min(unsigned((tex1>>2)&7u),6u);
            const auto mag=unsigned((tex1>>5)&1u),min=unsigned((tex1>>6)&7u);
            const auto scale=unsigned((tex1>>19)&3u),bias=unsigned((tex1>>32)&0xfffu);
            const bool linear=min==1 || min>=4,levels=maximum>0 && min>=2;
            if(mag!=unsigned(linear) || levels)
                program.mip[0]=0x80000000u|fixed|(maximum<<1)|(mag<<4)|(min<<5)|(scale<<8)|(bias<<16);
        }
        program.mip_top=mip_top(program.mip[0]);++groups;
    }
    w[R::texture_color_mask]=UINT32_MAX;
    return groups;
}

inline Program compile(const Input &input) noexcept {
    Program program;
    update(program,input);
    return program;
}

// A fixed resident table makes repeated admission allocation-free. The last
// program is the common path; interleaved Screen/World/HUD material values
// share the same bounded table. Exact input equality guards every lookup.
class Compiler {
    struct Entry {Input input;Program program;std::uint64_t signature{},basis{};};
    struct Set {std::array<Entry,2> ways;unsigned victim{};};
    static constexpr unsigned slots=128;
    std::array<Set,slots> entries_{};
    Entry *last_{};
    std::uint64_t next_serial_{1},compilations_{},reuses_{},groups_{};
    static std::uint64_t basis(const Input &input) noexcept {
        std::uint64_t hash=0x9e3779b97f4a7c15ULL;
        for(auto word:input.words)hash=std::rotl(hash,9)^word;
        return hash;
    }
    static std::uint64_t signature(std::uint64_t hash) noexcept {
        hash^=hash>>32;hash*=0xbf58476d1ce4e5b9ULL;hash^=hash>>32;
        return hash;
    }
public:
    struct Work {std::uint64_t compiled,reused,operand_groups;};
    Work work() const noexcept {return {compilations_,reuses_,groups_};}
    Compiler()=default;
    Compiler(const Compiler &)=delete;
    Compiler &operator=(const Compiler &)=delete;
    const Program &acquire(const Input &input) {
        if(last_ && last_->input==input) {++reuses_;return last_->program;}
        if(!next_serial_)throw std::overflow_error("Native material identity exhausted");
        const bool scalar=last_ && input.same_except_color_scalars(last_->input);
        // The hash fold is linear before its final mixer. A FIX/TEXA-only
        // change updates those two terms instead of folding stable authors.
        const auto key=scalar ? last_->basis^
            std::rotl(input.words[Input::blend]^last_->input.words[Input::blend],63)^
            std::rotl(input.words[Input::texture_alpha]^last_->input.words[Input::texture_alpha],27) : basis(input);
        const auto hash=signature(key);
        auto &set=entries_[hash&(slots-1)];
        for(unsigned i=0;i<set.ways.size();++i) {
            auto &entry=set.ways[i];
            if(entry.program.serial && entry.signature==hash && entry.input==input) {
                ++reuses_;last_=&entry;set.victim=i^1u;return entry.program;
            }
        }
        auto next=last_ ? last_->program : Program{};
        if(scalar) {
            if(input.words[Input::blend]!=last_->input.words[Input::blend]) {
                write_fixed_alpha(next,input.words[Input::blend]);++groups_;
            }
            if(input.words[Input::texture_alpha]!=last_->input.words[Input::texture_alpha]) {
                write_texture_alpha(next,input.words[Input::texture_alpha]);++groups_;
            }
        } else groups_+=update(next,input,last_ ? &last_->input : nullptr);
        next.serial=next_serial_++;
        auto &entry=set.ways[set.victim];set.victim^=1u;
        entry.input=input;entry.program=next;entry.signature=hash;entry.basis=key;
        ++compilations_;last_=&entry;
        return entry.program;
    }
    template<class State,class Context>
    const Program &acquire(const State &state,std::uint64_t attr,const Context &context) {
        return acquire(Input::capture(state,attr,context));
    }
};

} // namespace ps2::renderer::material_program
