#include "native_pc_material.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace pc=ps2::renderer::gpu::hw::pc_material;
namespace {
using Raster=std::array<std::uint32_t,40>;
using Color=std::array<unsigned,4>;
void require(bool ok,const char *message) {
    if (!ok) {std::fprintf(stderr,"FAIL %s\n",message);std::abort();}
}
Raster material(unsigned equation=0x44,unsigned fail=1,unsigned test=5,unsigned format=1) {
    Raster result{};
    result[0]=2048u|8u|64u|512u;
    result[3]=format;result[6]=0x32;
    result[7]=(equation<<12)|(2u<<8)|(fail<<4)|test;
    result[8]=128;result[9]=128;
    return result;
}
struct Pixel {Color color;unsigned depth;};
constexpr pc::Inputs byte_source(pc::AlphaRange alpha={},bool dual=false) {
    return {alpha,dual,pc::RgbRange::bytes};
}

// CPU model of the hardware boundary, consuming the compiled public draw
// plan. This deliberately does no GS material decoding. GPU fixtures cover
// the corresponding shader/pipeline implementation separately.
Pixel draw(const pc::Material &m,Pixel target,Color source,unsigned depth) {
    require(m.hardware(),"a destination effect was submitted as hardware material");
    for (unsigned index=0;index<m.pass_count;++index) {
        const auto &pass=m.passes[index];
        const auto covered=pc::passes_alpha(m.alpha,source[3],m.reference);
        if ((pass.gate==pc::Gate::passed && !covered) ||
            (pass.gate==pc::Gate::failed && covered)) continue;
        if ((m.depth==pc::DepthCompare::greater_equal && depth<target.depth) ||
            (m.depth==pc::DepthCompare::greater && depth<=target.depth)) continue;
        const auto factor=[&](pc::Factor f) {
            const auto alpha=std::min(source[3]/128.0,1.0),fixed=std::min(m.fixed/128.0,1.0);
            switch (f) {
            case pc::Factor::zero:return 0.;
            case pc::Factor::one:return 1.;
            case pc::Factor::source_alpha:return alpha;
            case pc::Factor::inverse_source_alpha:return 1.-alpha;
            case pc::Factor::constant:return fixed;
            case pc::Factor::inverse_constant:return 1.-fixed;
            }
            std::abort();
        };
        for (unsigned channel=0;channel<4;++channel) if (pass.color_mask&(1u<<channel)) {
            if (!covered && (channel==3 ? pass.conditional_alpha : pass.conditional_color)) continue;
            if (channel==3) target.color[3]=source[3]&255u;
            else {
                double rgb=source[channel]/255.;
                const double weight=m.source_weight ? source[3]/128. : m.fixed/128.;
                if (m.premultiply==pc::Premultiply::weight) rgb*=weight;
                if (m.premultiply==pc::Premultiply::inverse_weight) rgb*=1.-weight;
                const double a=std::clamp(rgb,0.,1.)*factor(m.source);
                const double b=target.color[channel]/255.*factor(m.destination);
                const auto color=m.operation==pc::Operation::add ? a+b :
                    m.operation==pc::Operation::subtract ? a-b : b-a;
                target.color[channel]=unsigned(std::lround(std::clamp(color,0.,1.)*255.));
            }
        }
        if (pass.depth_write) target.depth=depth;
    }
    return target;
}
void expect(Pixel actual,Color color,unsigned depth,const char *message) {
    require(actual.color==color && actual.depth==depth,message);
}

void coverage_and_order() {
    const Pixel initial{{30,80,160,40},4};
    for (bool dual:{false,true}) {
        auto setup=material(0x44,1,5,0);
        auto m=pc::compile(setup.data(),byte_source({0,128,true},dual));
        expect(draw(m,initial,{200,40,80,64},8),{115,60,120,64},4,
               "translucent fringe must blend without occluding later geometry");
        expect(draw(m,initial,{200,40,80,128},8),{200,40,80,128},8,
               "opaque core must write color and depth together");
        expect(draw(m,initial,{200,40,80,128},3),initial.color,4,
               "occluded core must not write either plane");

        auto sequence=draw(m,initial,{200,40,80,64},8);
        sequence=draw(m,sequence,{60,100,140,128},6);
        expect(sequence,{60,100,140,128},6,
               "core/fringe splitting changed authored primitive order");
        sequence=draw(m,initial,{60,100,140,128},8);
        sequence=draw(m,sequence,{200,40,80,64},6);
        expect(sequence,{60,100,140,128},8,"translucency bypassed hardware occlusion");

        setup[7]=(setup[7]&~0x300u)|(3u<<8);
        m=pc::compile(setup.data(),byte_source({0,128,true},dual));
        expect(draw(m,initial,{200,40,80,128},8),{200,40,80,128},8,
               "separate alpha output was lost after a strict depth write");
        expect(draw(m,initial,{200,40,80,128},4),initial.color,4,
               "equal depth must reject both RGB and raw alpha under GREATER");
    }
    for (unsigned fail=0;fail<4;++fail) {
        const auto setup=material(0x44,fail,5,0);
        const auto m=pc::compile(setup.data(),byte_source({0,128,true},true));
        const auto actual=draw(m,initial,{200,40,80,64},8);
        if (fail==0) expect(actual,initial.color,4,"cutout failure wrote a target");
        if (fail==1) expect(actual,{115,60,120,64},4,"FB_ONLY changed depth");
        if (fail==2) expect(actual,initial.color,8,"depth-only coverage changed color");
        if (fail==3) expect(actual,{115,60,120,40},4,"RGB_ONLY changed alpha or depth");
    }
    std::puts("PASS core/fringe ordering, strict depth and independent raw alpha");
}

void all_coverage_comparisons() {
    const Pixel initial{{30,80,160,40},4};
    for (bool dual:{false,true})
    for (unsigned comparison=0;comparison<8;++comparison)
    for (unsigned fail=0;fail<4;++fail)
    for (unsigned alpha:{0u,63u,64u,65u,128u}) {
        auto setup=material(0x44,fail,comparison,0);setup[8]=64;
        const auto unknown=pc::compile(setup.data(),byte_source({0,128,true},dual));
        const auto bounded=pc::compile(setup.data(),byte_source(pc::AlphaRange::constant(alpha),dual));
        const auto a=draw(unknown,initial,{200,40,80,alpha},8);
        const auto b=draw(bounded,initial,{200,40,80,alpha},8);
        require(a.color==b.color && a.depth==b.depth,"proved opacity bounds changed observable coverage");
    }
    auto setup=material(0x44,1,5,0);
    setup[0]|=32; // Conditional alpha no longer controls a depth write.
    const auto m=pc::compile(setup.data(),byte_source({0,128,true}));
    expect(draw(m,initial,{200,40,80,64},8),{115,60,120,64},4,
           "read-only depth lost the material's translucent color");
    std::puts("PASS all alpha comparisons and bound-dependent simplification");
}

void blend_arithmetic() {
    const Pixel initial{{30,80,160,40},4};
    auto setup=material();setup[0]&=~64u;
    for (unsigned alpha=0;alpha<=128;++alpha) {
        const auto m=pc::compile(setup.data(),byte_source({0,128,true},true));
        const auto actual=draw(m,initial,{200,40,80,alpha},8);
        for (unsigned channel=0;channel<3;++channel) {
            const unsigned source=Color{200,40,80,alpha}[channel];
            // Independent signed source-over formula. Hardware rounding is
            // permitted to choose the adjacent byte, never a new equation.
            const auto expected=int(initial.color[channel])+int(std::floor(
                (int(source)-int(initial.color[channel]))*double(alpha)/128.));
            require(std::abs(int(actual.color[channel])-expected)<=1,"normal opacity exceeded one blend rounding level");
        }
        require(actual.color[3]==40,"RGB-only target overwrote destination alpha");
    }
    for (unsigned alpha:{0u,64u,128u,192u,255u}) {
        setup=material(0x48,0,1); // Cs*As + Cd, including source gain above one.
        auto m=pc::compile(setup.data(),byte_source({0,255,true}));
        require(m.hardware(),"additive source gain unnecessarily requires destination sampling");
        const auto sum=draw(m,initial,{200,40,80,alpha},8);
        setup=material(0x42,0,1); // Cd - Cs*As.
        m=pc::compile(setup.data(),byte_source({0,255,true}));
        require(m.hardware(),"subtractive source gain unnecessarily requires destination sampling");
        const auto difference=draw(m,initial,{200,40,80,alpha},8);
        for (unsigned channel=0;channel<3;++channel) {
            const double source=Color{200,40,80,alpha}[channel]*double(alpha)/128.;
            const auto add=unsigned(std::lround(std::clamp(initial.color[channel]+source,0.,255.)));
            const auto sub=unsigned(std::lround(std::clamp(initial.color[channel]-source,0.,255.)));
            require(sum.color[channel]==add && difference.color[channel]==sub,
                    "source gain was clamped before its authored additive/subtractive effect");
        }
    }
    setup=material(0x64,0,1);setup[9]=64; // constant half-opacity
    expect(draw(pc::compile(setup.data(),byte_source()),initial,{200,40,80,255},8),{115,60,120,40},8,
           "fixed opacity was mistaken for a source alpha bound");
    setup=material(0x54,0,1); // Destination-alpha interpolation on an RGB24 target is opaque.
    expect(draw(pc::compile(setup.data(),byte_source()),initial,{200,40,80,64},8),{200,40,80,40},8,
           "RGB24's implicit opacity was interpreted as sampled destination alpha");
    std::puts("PASS source-over rounding, overbright add/subtract and constant opacity");
}

void extended_source_color() {
    const Pixel initial{{30,200,80,40},4};
    for (bool dual:{false,true}) for (unsigned equation:{0x44u,0x01u}) {
        auto setup=material(equation,0,1,0);
        setup[7]=(setup[7]&~0x300u)|(3u<<8); // Alpha must precede a strict depth write.
        const auto m=pc::compile(setup.data(),{{0,128,true},dual,pc::RgbRange::nonnegative});
        for (unsigned alpha=0;alpha<=128;++alpha) {
            const Color source{400,16,508,alpha};
            const auto actual=draw(m,initial,source,8);
            for (unsigned channel=0;channel<3;++channel) {
                const double s=source[channel],d=initial.color[channel];
                // Evaluate the source equation in byte space, with its one
                // final clamp. No fragment-output normalization appears here.
                const auto mixed=equation==0x44u ? d+(s-d)*alpha/128. : s+(d-s)*alpha/128.;
                const auto expected=int(std::clamp(std::floor(mixed),0.,255.));
                require(std::abs(int(actual.color[channel])-expected)<=1,
                        "extended source was saturated before its opacity contribution");
            }
            require(actual.color[3]==alpha && actual.depth==8,
                    "extended source lost raw alpha or strict hardware depth");
        }
        expect(draw(m,{{0,0,0,40},4},{400,0,0,64},8),{200,0,0,64},8,
               "source 400 at half opacity must contribute 200 before attachment clamp");
    }
    for (unsigned equation:{0x64u,0x21u}) for (unsigned fixed=0;fixed<=128;++fixed) {
        auto setup=material(equation,0,1,0);setup[9]=fixed;
        const auto m=pc::compile(setup.data(),{{},false,pc::RgbRange::nonnegative});
        const Color source{400,16,508,255};
        const auto actual=draw(m,initial,source,8);
        for (unsigned channel=0;channel<3;++channel) {
            const double s=source[channel],d=initial.color[channel];
            const auto mixed=equation==0x64u ? d+(s-d)*fixed/128. : s+(d-s)*fixed/128.;
            const auto expected=int(std::clamp(std::floor(mixed),0.,255.));
            require(std::abs(int(actual.color[channel])-expected)<=1,
                    "constant interpolation clamped extended source too early");
        }
        require(actual.color[3]==255,"constant interpolation replaced raw alpha with its weight");
    }
    auto setup=material(0x84,0,1); // (Cs-Cd)*As, without a destination addend.
    require(pc::compile(setup.data(),{{0,128,true},false,pc::RgbRange::nonnegative}).effect==
            pc::Effect::extended_difference,"extended difference lost its destination dependency");
    expect(draw(pc::compile(setup.data(),byte_source({0,128,true})),
                {{80,200,40,40},4},{200,40,240,64},8),{60,0,100,40},8,
           "byte-bounded difference changed its signed subtraction");
    setup=material(0x44,0,1);
    require(pc::compile(setup.data(),{{0,128,true},false,pc::RgbRange::unknown}).effect==
            pc::Effect::unbounded_color,"unproved fog source became nonnegative attachment blending");

    require(pc::shaded_rgb(setup.data(),255,0x80808080u,true)==pc::RgbRange::bytes,
            "neutral instance tint should retain byte-bounded RGB");
    require(pc::shaded_rgb(setup.data(),255,0x808080c9u,true)==pc::RgbRange::nonnegative,
            "untextured instance tint lost its extended source interval");
    require(pc::shaded_rgb(setup.data(),128,0xffffffffu,true)==pc::RgbRange::bytes,
            "clipped floor color should remain byte-bounded after tint");
    setup[0]|=2u|4u;
    require(pc::shaded_rgb(setup.data(),255,0xffffffffu,true)==pc::RgbRange::bytes,
            "texturing must clamp RGB before convex fog");
    require(pc::shaded_rgb(setup.data(),255,0xffffffffu,false)==pc::RgbRange::unknown,
            "texture clamp does not bound extrapolated fog");
    std::puts("PASS extended source interpolation, raw alpha and explicit difference/fog effects");
}

void effects_are_explicit() {
    auto setup=material();
    require(pc::compile(setup.data(),byte_source({0,192,true},true)).effect==pc::Effect::extrapolated_blend,
            "signed source-over extrapolation was silently clamped");
    require(pc::compile(setup.data()).effect==pc::Effect::extrapolated_blend,
            "unknown model alpha was assumed to be ordinary opacity");
    setup=material(0x54,1,5,0);
    require(pc::compile(setup.data(),byte_source({0,128,true},true)).effect==pc::Effect::destination_alpha,
            "destination opacity lost its explicit dependency");
    setup=material();setup[4]=0x0f;
    require(pc::compile(setup.data(),byte_source({0,128,true},true)).effect==pc::Effect::channel_bits,
            "partial channel preservation became a whole-channel mask");
    setup=material();setup[0]&=~2048u;
    require(pc::compile(setup.data(),byte_source({0,128,true},true)).effect==pc::Effect::color_wrap,
            "color wrapping was silently replaced by saturation");
    setup=material();setup[0]|=128u;
    require(pc::compile(setup.data(),byte_source({0,128,true},true)).effect==pc::Effect::destination_test,
            "destination coverage lost its explicit dependency");
    setup=material(0,0,1,0); // Cancelled A-B does not inspect destination alpha.
    setup[7]|=1u<<16;
    expect(draw(pc::compile(setup.data()),{{30,80,160,40},4},{200,40,80,255},8),
           {200,40,80,255},8,"cancelled factor retained an artificial destination dependency");
    std::puts("PASS required destination effects remain explicit");
}

void source_alpha_bounds() {
    auto s=material();s[0]|=2u|8192u;
    auto bound=pc::shaded_alpha(s.data(),{0,128,true},{128,128,true},128);
    require(bound==pc::AlphaRange{0,128,true},"ordinary palette opacity bound");
    bound=pc::shaded_alpha(s.data(),{0,128,true},{128,128,true},192);
    require(bound==pc::AlphaRange{0,192,true},"instance fade above one lost its extrapolation");
    bound=pc::shaded_alpha(s.data(),{0,255,true},{0,255,true},255);
    require(bound==pc::AlphaRange{0,255,true},"modulate byte clamp was not included");
    s[7]|=2u<<20;
    bound=pc::shaded_alpha(s.data(),{0,128,true},{64,128,true},128);
    require(bound==pc::AlphaRange{63,255,true},"highlight alpha must add before clamping and retain raster slack");
    s[7]=(s[7]&~(3u<<20))|(1u<<20);
    bound=pc::shaded_alpha(s.data(),{0,128,true},{},255);
    require(bound==pc::AlphaRange{0,128,true},"decal opacity should not depend on unknown model color");
    s[7]&=~(3u<<20);
    require(!pc::shaded_alpha(s.data(),{0,128,true},{},128).known,
            "model-generated alpha was given a fabricated bound");
    s[0]&=~8192u;
    require(pc::shaded_alpha(s.data(),{0,128,true},{128,128,true},192)==pc::AlphaRange::constant(192),
            "RGB-only texture incorrectly bounded vertex opacity");
    std::puts("PASS immutable source opacity and instance tint bounds");
}

void exhaustive_alpha_proofs() {
    // Independent scalar comparisons: no calls to the compiler's predicate
    // when evaluating the expected decision for each possible byte threshold.
    const auto compare=[](unsigned mode,unsigned a,unsigned ref) {
        switch(mode) {
        case 0:return false;case 1:return true;case 2:return a<ref;
        case 3:return a<=ref;case 4:return a==ref;case 5:return a>=ref;
        case 6:return a>ref;default:return a!=ref;
        }
    };
    for(const auto range:{pc::AlphaRange{0,255,true},pc::AlphaRange{128,128,true},
                         pc::AlphaRange{32,128,true},pc::AlphaRange{127,129,true},
                         pc::AlphaRange{256,508,true}})
        for(unsigned mode=0;mode<8;++mode)for(unsigned ref=0;ref<256;++ref) {
            const auto outcome=pc::coverage(pc::AlphaCompare(mode),ref,range);
            for(unsigned a=range.minimum;a<=range.maximum;++a)
                require(outcome==-1 || bool(outcome)==compare(mode,a,ref),
                        "coverage proof disagrees with a possible shaded alpha");
        }
    auto s=material();s[0]|=2u|8192u;
    // All four TFX modes with flat byte attributes: tint is exactly byte/128.
    for(unsigned mode=0;mode<4;++mode) {
        s[7]=(s[7]&~(3u<<20))|(mode<<20);
        for(unsigned vertex=0;vertex<256;vertex+=17)
            for(unsigned texel=0;texel<256;texel+=17)
                for(unsigned tint=0;tint<256;++tint) {
                    const auto v=vertex*tint/128;
                    const auto expected=mode==0 ? std::min(v*texel/128,255u) :
                        mode==2 ? std::min(v+texel,255u) : texel;
                    require(pc::shaded_alpha(s.data(),pc::AlphaRange::constant(texel),
                        pc::AlphaRange::constant(vertex),tint)==pc::AlphaRange::constant(expected),
                        "flat alpha proof differs from scalar TFX shading");
                }
        for(unsigned tint=0;tint<256;++tint) {
            const auto range=pc::shaded_alpha(s.data(),{11,137,true},{31,129,true},tint);
            for(unsigned step=0;step<=64;++step) {
                const auto v=unsigned((31.f+98.f*float(step)/64.f)*float(tint)/128.f);
                const auto texel=unsigned(11.f+126.f*float(64-step)/64.f+.5f);
                const auto actual=mode==0 ? std::min(v*texel/128,255u) :
                    mode==2 ? std::min(v+texel,255u) : texel;
                require(range.known && actual>=range.minimum && actual<=range.maximum,
                        "varying interpolated alpha escaped its proof");
            }
        }
    }
    s[0]&=~(2u|8192u);
    const auto varying=pc::shaded_alpha(s.data(),{},{64,128,true},128);
    require(varying==pc::AlphaRange{63,129,true},"varying raster lost its conservative threshold guard");
    require(pc::coverage(pc::AlphaCompare::greater_equal,64,varying)==-1 &&
            pc::coverage(pc::AlphaCompare::less_equal,128,varying)==-1,
            "raster endpoint rounding removed a conditional coverage gate");
    require(pc::shaded_alpha(s.data(),{},pc::AlphaRange::constant(64),128)==pc::AlphaRange::constant(64),
            "exact flat alpha unnecessarily lost specialization");
    std::puts("PASS exhaustive scalar TFX and all alpha comparison thresholds");
}

void model_opacity() {
    const Pixel initial{{30,80,160,40},4};
    auto setup=material(0x44,0,1,0);
    for (const float source:{64.f,128.f}) for (const float multiplier:{0.f,.5f,1.f}) {
        const auto bound=pc::model_alpha(source,source,multiplier);
        const auto alpha=unsigned(source*multiplier);
        const auto plan=pc::compile(setup.data(),byte_source(bound,true));
        const auto actual=draw(plan,initial,{200,40,80,alpha},8);
        for (unsigned c=0;c<3;++c) {
            const auto s=Color{200,40,80,alpha}[c];
            const auto expected=unsigned(std::lround((s*double(alpha)+initial.color[c]*(128.-alpha))/128.));
            require(actual.color[c]==expected,"model lighting/fade opacity changed its native blend");
        }
        require(actual.color[3]==alpha && actual.depth==8,"model opacity lost raw alpha or depth");
    }
    require(pc::model_alpha(-1.f,128.f)==pc::AlphaRange::bytes(),"negative model opacity assumed ordinary fade");
    require(pc::model_alpha(128.f,256.f)==pc::AlphaRange::bytes(),"wrapped model opacity lost its packed domain");
    require(pc::model_alpha(128.f,128.f,2.f)==pc::AlphaRange::bytes(),"model gain above the byte range was clamped");
    require(pc::model_alpha(64.f,128.f,.5f)==pc::AlphaRange{32,64,true},"model fade interval excludes a shaded value");
    std::puts("PASS model source opacity, instance fades and wrapped-range refusal");
}
void resident_material_proof() {
    auto setup=material(0x44,0,6,0);
    setup[0]|=64u;
    setup[8]=64;
    const auto proof=[&](pc::AlphaRange a,bool dual=true,pc::RgbRange rgb=pc::RgbRange::bytes) {
        return pc::prove(setup.data(),{a,dual,rgb});
    };
    const auto low=proof(pc::AlphaRange::constant(10));
    for (unsigned a=0;a<64;++a) {
        const auto inputs=byte_source(pc::AlphaRange::constant(a),true);
        require(proof(inputs.source_alpha)==low,"fade within one coverage domain invalidated PSOs");
        require(pc::compile(setup.data(),inputs)==pc::compile_proven(setup.data(),low),
                "resident proof changed material intent");
    }
    const auto high=proof(pc::AlphaRange::constant(64));
    require(high!=proof(pc::AlphaRange::constant(65)),"strict alpha threshold was lost");
    require(proof(pc::AlphaRange::constant(128))!=proof(pc::AlphaRange::constant(129)),
            "source-weight extrapolation boundary was lost");
    require(proof({0,128,true})!=proof(pc::AlphaRange::constant(128)),
            "mixed coverage collapsed to all-pass");
    require(proof(pc::AlphaRange::constant(100),false)!=proof(pc::AlphaRange::constant(100)),
            "dual-source capability was lost");
    require(proof(pc::AlphaRange::constant(100),true,pc::RgbRange::unknown)!=proof(pc::AlphaRange::constant(100)),
            "RGB proof was lost");
    std::puts("PASS resident PSO proof reuses stable fade domains");
}
}
int main() {
    resident_material_proof();
    coverage_and_order();all_coverage_comparisons();blend_arithmetic();
    extended_source_color();effects_are_explicit();source_alpha_bounds();exhaustive_alpha_proofs();model_opacity();
}
