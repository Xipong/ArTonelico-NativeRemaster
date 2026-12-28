#include "native_pc_material.hpp"
#include "ps2/native_raster_state.hpp"
#include "scene_snapshot_batch.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace pc=ps2::renderer::gpu::hw::pc_material;
namespace {
using Raster=ps2::renderer::gpu::hw::SceneRasterState;
constexpr unsigned fog_enabled=1u<<2, blend_enabled=1u<<3, depth_read_only=1u<<5,
    source_alpha_test=1u<<6, destination_alpha_test=1u<<7, depth_test=1u<<9,
    per_pixel_blend=1u<<10, clamp_color=1u<<11, texture_alpha=1u<<13;
using Color=std::array<unsigned,4>;
void require(bool ok,const char *message) {
    if (!ok) {std::fprintf(stderr,"FAIL %s\n",message);std::abort();}
}
Raster material(unsigned equation=0x44,unsigned fail=1,unsigned test=5,unsigned format=1) {
    Raster result{};
    result[Raster::draw_flags]=clamp_color|blend_enabled|source_alpha_test|depth_test;
    result[Raster::color_psm]=format;result[Raster::depth_psm]=0x32;
    result[Raster::test_blend_sample_modes]=(equation<<12)|(2u<<8)|(fail<<4)|test;
    result[Raster::alpha_reference]=128;result[Raster::blend_fixed_alpha]=128;
    return result;
}
struct Pixel {Color color;unsigned depth;};
constexpr pc::Inputs byte_source(pc::AlphaRange alpha={},bool dual=false) {
    return {alpha,dual,pc::RgbRange::bytes};
}

// CPU model of the hardware boundary, consuming the compiled public draw
// plan. This deliberately does no GS material decoding. GPU fixtures cover
// the corresponding shader/pipeline implementation separately.
Pixel draw(const pc::Material &m,Pixel target,Color source,unsigned depth,unsigned *alpha_tests=nullptr) {
    require(m.hardware(),"a destination effect was submitted as hardware material");
    for (unsigned index=0;index<m.pass_count;++index) {
        const auto &pass=m.passes[index];
        if (alpha_tests && pass.gate!=pc::Gate::all) ++*alpha_tests;
        const auto covered=pass.gate==pc::Gate::all || pc::passes_alpha(m.alpha,source[3],m.reference);
        if ((pass.gate==pc::Gate::passed && !covered) ||
            (pass.gate==pc::Gate::failed && covered)) continue;
        if ((m.depth==pc::DepthCompare::greater_equal && depth<target.depth) ||
            (m.depth==pc::DepthCompare::greater && depth<=target.depth)) continue;
        const bool depth_only=pass.gate==pc::Gate::color_or_depth && !covered;
        const auto weight_alpha=depth_only ? 0u : source[3];
        const auto factor=[&](pc::Factor f) {
            const auto alpha=std::min(weight_alpha/128.0,1.0),fixed=std::min(m.fixed/128.0,1.0);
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
            if (channel==3) target.color[3]=source[3]&255u;
            else {
                double rgb=depth_only ? 0. : source[channel]/255.;
                const double weight=m.source_weight ? weight_alpha/128. : m.fixed/128.;
                if (m.premultiply==pc::Premultiply::weight) rgb*=weight;
                if (m.premultiply==pc::Premultiply::inverse_weight) rgb*=1.-weight;
                if (m.premultiply==pc::Premultiply::floor_product) rgb=std::floor(rgb*255.*weight)/255.;
                if (m.premultiply==pc::Premultiply::ceil_product) rgb=std::ceil(rgb*255.*weight)/255.;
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
void ordered_rgb_depth() {
    auto setup=material();
    setup[Raster::alpha_reference]=64;
    const auto compile=[](const Raster &s,unsigned hi=128) {
        return pc::compile(s.data(),byte_source({0,hi,true},true));
    };
    const auto m=compile(setup);
    require(m.framebuffer_coverage() && m.interlock_source_over(),"mixed RGB24 GEQUAL admission");
    for(unsigned a:{0u,63u,64u,65u,128u})for(unsigned z:{6u,7u,8u}) {
        const Pixel initial{{12,76,108,31},7};
        const Color source{148,204,236,a};
        auto expected=initial;
        if(z>=initial.depth) {
            for(unsigned c=0;c<3;++c)
                expected.color[c]=(source[c]*a+initial.color[c]*(128-a)+64)/128;
            if(a>=64)expected.depth=z;
        }
        const auto actual=draw(m,initial,source,z);
        require(actual.color==expected.color && actual.depth==expected.depth,"ordered RGB24 blend and depth gate");
    }
    setup[Raster::test_blend_sample_modes]|=1u<<8;
    require(!compile(setup).interlock_source_over(),"strict depth cannot use the GEQUAL shortcut");
    require(!compile(material(0x44,2)).framebuffer_coverage(),"depth-only failure is not framebuffer coverage");
    require(!compile(material(0x44,1,5,0)).framebuffer_coverage(),"raw alpha writes require the general plan");
    require(!compile(material(),255).hardware(),"overbright alpha requires the destination effect");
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

        setup[Raster::test_blend_sample_modes]=(setup[Raster::test_blend_sample_modes]&~0x300u)|(3u<<8);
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

// The GS ATEST bit patterns define these truth values in the source material.
bool authored_alpha_test(unsigned mode,unsigned value,unsigned reference) {
    constexpr unsigned less=1u,equal=2u,greater=4u;
    constexpr std::array truth{0u,less|equal|greater,less,less|equal,equal,
                              equal|greater,greater,less|greater};
    const auto relation=value<reference ? less : value==reference ? equal : greater;
    return (truth[mode]&relation)!=0;
}

void all_coverage_comparisons() {
    constexpr Pixel initial{{30,80,160,40},4};
    constexpr unsigned reference=64;
    constexpr unsigned rgba32=0,rgb24=1;
    for (unsigned format:{rgba32,rgb24}) for (bool dual:{false,true})
    for (unsigned comparison=0;comparison<8;++comparison)
    for (unsigned fail=0;fail<4;++fail)
    for (bool depth_write:{false,true}) for (bool strict:{false,true}) {
        auto setup=material(0x44,fail,comparison,format);
        setup[Raster::alpha_reference]=reference;
        if (!depth_write) setup[Raster::draw_flags]|=depth_read_only;
        if (strict) setup[Raster::test_blend_sample_modes]|=1u<<8;
        const auto mixed=pc::compile(setup.data(),byte_source({0,128,true},dual));
        for (unsigned alpha=0;alpha<=128;++alpha) {
            const Color source{200,40,80,alpha};
            const auto flat=pc::compile(setup.data(),byte_source(pc::AlphaRange::constant(alpha),dual));
            const bool passes=authored_alpha_test(comparison,alpha,reference);
            for (unsigned depth:{initial.depth-1,initial.depth,initial.depth+1}) {
                auto expected=initial;
                const bool valid_depth=depth>initial.depth || (!strict && depth==initial.depth);
                const bool blends=valid_depth && (passes || fail==1 || fail==3);
                if (valid_depth) {
                    if (blends) {
                        for (unsigned c=0;c<3;++c) {
                            const unsigned weighted=source[c]*alpha+initial.color[c]*(128-alpha);
                            expected.color[c]=(weighted+64)/128;
                        }
                    }
                    if (format==rgba32 && (passes || fail==1)) expected.color[3]=alpha;
                    if (depth_write && (passes || fail==2)) expected.depth=depth;
                }
                for (const auto *plan:{&mixed,&flat}) {
                    const auto actual=draw(*plan,initial,source,depth);
                    // Native RGB blending can round a UNORM tie in either
                    // direction. Untouched RGB, coverage, alpha and Z are exact.
                    bool matched=actual.depth==expected.depth && actual.color[3]==expected.color[3];
                    for (unsigned c=0;c<3;++c)
                        matched &= std::abs(int(actual.color[c])-int(expected.color[c]))<=int(blends);
                    if (!matched) {
                        std::fprintf(stderr,"format=%u dual=%u ATST=%u AFAIL=%u ZWRITE=%u strict=%u "
                            "alpha=%u z=%u mixed=%u\n",format,unsigned(dual),comparison,fail,
                            unsigned(depth_write),unsigned(strict),alpha,depth,unsigned(plan==&mixed));
                        require(false,"alpha coverage disagrees with authored RGBA/depth");
                    }
                }
            }
        }
    }
    std::puts("PASS all alpha comparisons, attachment masks and equal-depth coverage");
}

void blend_arithmetic() {
    const Pixel initial{{30,80,160,40},4};
    auto setup=material();setup[Raster::draw_flags]&=~source_alpha_test;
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
            const int product=int(Color{200,40,80,alpha}[channel]*alpha);
            const auto add=unsigned(std::min(255,int(initial.color[channel])+product/128));
            const auto sub=unsigned(std::max(0,int(initial.color[channel])-(product+127)/128));
            require(sum.color[channel]==add && difference.color[channel]==sub,
                    "source gain was clamped before its authored additive/subtractive effect");
        }
    }
    setup=material(0x64,0,1);setup[Raster::blend_fixed_alpha]=64; // constant half-opacity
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
        setup[Raster::test_blend_sample_modes]=(setup[Raster::test_blend_sample_modes]&~0x300u)|(3u<<8); // Alpha must precede a strict depth write.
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
        auto setup=material(equation,0,1,0);setup[Raster::blend_fixed_alpha]=fixed;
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
    require(!pc::compile(setup.data(),{{0,128,true},false,pc::RgbRange::nonnegative}).hardware(),"extended difference lost its destination dependency");
    expect(draw(pc::compile(setup.data(),byte_source({0,128,true})),
                {{80,200,40,40},4},{200,40,240,64},8),{60,0,100,40},8,
           "byte-bounded difference changed its signed subtraction");
    setup=material(0x44,0,1);
    require(!pc::compile(setup.data(),{{0,128,true},false,pc::RgbRange::unknown}).hardware(),"unproved fog source became nonnegative attachment blending");

    auto difference=material(0x84,0,1);
    const auto fixed_function_difference=[&](unsigned vertex_limit,unsigned tint,bool bounded_fog) {
        const auto color=pc::shaded_rgb(pc::decode(difference.data()),vertex_limit,tint,bounded_fog);
        return pc::compile(difference.data(),{{0,128,true},false,color}).hardware();
    };
    require(fixed_function_difference(255,0x80808080u,true),
            "neutral tint needlessly lost ordinary attachment subtraction");
    require(!fixed_function_difference(255,0x808080c9u,true),
            "untextured overbright tint would saturate before subtraction");
    require(fixed_function_difference(128,0xffffffffu,true),
            "bounded clipped floor lost ordinary attachment subtraction");
    difference[Raster::draw_flags]|=Raster::texturing|fog_enabled;
    require(fixed_function_difference(255,0xffffffffu,true),
            "texture clamp and bounded fog failed to admit attachment subtraction");
    require(!fixed_function_difference(255,0xffffffffu,false),
            "extrapolated fog was assumed bounded by the texture clamp");
    std::puts("PASS extended source interpolation, raw alpha and explicit difference/fog effects");
}

void effects_are_explicit() {
    auto setup=material();
    require(!pc::compile(setup.data(),byte_source({0,192,true},true)).hardware(),
            "signed source-over extrapolation was silently clamped");
    require(!pc::compile(setup.data()).hardware(),
            "unknown model alpha was assumed to be ordinary opacity");
    for (unsigned fail:{0u,1u,2u,3u}) {
        setup=material(0x44,fail,3);
        setup[Raster::alpha_reference]=fail==1 || fail==3 ? 128u : 129u;
        require(!pc::compile(setup.data(),byte_source({0,255,true})).hardware(),
                "a fragment using extended RGB weight was treated as bounded");
    }
    setup=material(0x54,1,5,0);
    require(!pc::compile(setup.data(),byte_source({0,128,true},true)).hardware(),
            "destination opacity lost its explicit dependency");
    setup=material();setup[Raster::color_write_mask]=0x0f;
    require(!pc::compile(setup.data(),byte_source({0,128,true},true)).hardware(),
            "partial channel preservation became a whole-channel mask");
    setup=material();setup[Raster::draw_flags]&=~clamp_color;
    require(!pc::compile(setup.data(),byte_source({0,128,true},true)).hardware(),
            "color wrapping was silently replaced by saturation");
    setup=material();setup[Raster::draw_flags]|=destination_alpha_test;
    require(!pc::compile(setup.data(),byte_source({0,128,true},true)).hardware(),
            "destination coverage lost its explicit dependency");
    setup=material(0x44,1,5,0);
    setup[Raster::draw_flags]|=per_pixel_blend;
    require(!pc::compile(setup.data(),byte_source({32,128,true})).hardware(),
            "PABE can overwrite or blend RGB according to the incoming alpha bit");
    setup=material(0,0,1,0); // Cancelled A-B does not inspect destination alpha.
    setup[Raster::test_blend_sample_modes]|=1u<<16;
    expect(draw(pc::compile(setup.data()),{{30,80,160,40},4},{200,40,80,255},8),
           {200,40,80,255},8,"cancelled factor retained an artificial destination dependency");
    std::puts("PASS required destination effects remain explicit");
}

void source_alpha_bounds() {
    auto setup=material();
    setup[Raster::draw_flags]|=Raster::texturing|texture_alpha;
    const auto palette=pc::AlphaRange{0,128,true};
    const auto vertex=pc::AlphaRange::constant(128);
    for (unsigned tint:{0u,64u,128u,192u,255u}) {
        const auto bound=pc::shaded_alpha(pc::decode(setup.data()),palette,vertex,tint);
        require(bound.known && bound.minimum==0 && bound.maximum>=tint,
                "palette modulation omitted a reachable opacity");
        if (tint<=128)
            require(pc::compile(setup.data(),byte_source(bound)).hardware(),
                    "ordinary palette opacity lost its native blend");
    }

    setup[Raster::test_blend_sample_modes]|=1u<<20; // DECAL alpha comes from the texture.
    const auto decal=pc::shaded_alpha(pc::decode(setup.data()),palette,{},255);
    require(pc::compile(setup.data(),byte_source(decal)).hardware(),
            "a known DECAL palette became dependent on model opacity");

    setup[Raster::test_blend_sample_modes]&=~(3u<<20);
    const auto unknown=pc::shaded_alpha(pc::decode(setup.data()),palette,{},128);
    require(!pc::compile(setup.data(),byte_source(unknown)).hardware(),
            "unbounded model alpha was admitted as bounded MODULATE blending");

    setup[Raster::draw_flags]&=~texture_alpha;
    const auto rgb_only=pc::shaded_alpha(pc::decode(setup.data()),palette,vertex,192);
    require(!pc::compile(setup.data(),byte_source(rgb_only)).hardware(),
            "RGB-only texture incorrectly bounded the authored fade");
    std::puts("PASS palette, texture function and model opacity admission");
}

void exhaustive_alpha_proofs() {
    for(const auto range:{pc::AlphaRange{0,255,true},pc::AlphaRange{128,128,true},
                         pc::AlphaRange{32,128,true},pc::AlphaRange{127,129,true},
                         pc::AlphaRange{256,508,true}})
        for(unsigned mode=0;mode<8;++mode)for(unsigned ref=0;ref<256;++ref) {
            const auto outcome=pc::coverage(pc::AlphaCompare(mode),ref,range);
            for(unsigned a=range.minimum;a<=range.maximum;++a)
                require(outcome==-1 || bool(outcome)==authored_alpha_test(mode,a,ref),
                        "coverage proof disagrees with a possible shaded alpha");
        }
    auto s=material();s[Raster::draw_flags]|=Raster::texturing|texture_alpha;
    const auto sample_alpha=[](unsigned mode,unsigned vertex,unsigned texel) {
        if (mode==0) return std::min(vertex*texel/128,255u);
        if (mode==2) return std::min(vertex+texel,255u);
        return texel;
    };
    for(unsigned mode=0;mode<4;++mode) {
        s[Raster::test_blend_sample_modes]=(s[Raster::test_blend_sample_modes]&~(3u<<20))|(mode<<20);
        for(unsigned vertex=0;vertex<256;vertex+=17)
            for(unsigned texel=0;texel<256;texel+=17)
                for(unsigned tint=0;tint<256;++tint) {
                    const auto alpha=sample_alpha(mode,vertex*tint/128,texel);
                    const auto bound=pc::shaded_alpha(pc::decode(s.data()),pc::AlphaRange::constant(texel),
                        pc::AlphaRange::constant(vertex),tint);
                    require(bound.known && alpha>=bound.minimum && alpha<=bound.maximum,
                            "flat alpha proof excludes scalar TFX shading");
                }
        constexpr unsigned texture_lo=11,texture_hi=137,vertex_lo=31,vertex_hi=129,subdivisions=8;
        for(unsigned tint=0;tint<256;++tint) {
            const auto range=pc::shaded_alpha(pc::decode(s.data()),{texture_lo,texture_hi,true},{vertex_lo,vertex_hi,true},tint);
            for(unsigned x=0;x<=subdivisions;++x) for(unsigned y=0;y<=subdivisions;++y) {
                const auto vertex=std::lerp(double(vertex_lo),double(vertex_hi),double(x)/subdivisions);
                const auto v=unsigned(vertex*tint/128.);
                const auto texel=unsigned(std::lround(std::lerp(double(texture_lo),double(texture_hi),
                                                              double(y)/subdivisions)));
                const auto actual=sample_alpha(mode,v,texel);
                require(range.known && actual>=range.minimum && actual<=range.maximum,
                        "independent texture and raster interpolation escaped the opacity proof");
            }
        }
    }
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
    // Crossing a packed-byte boundary can produce both ends of the range.
    // Accept any bound that covers the values the model can actually store.
    for (auto transform:{std::array{-1.f,128.f,1.f},std::array{128.f,256.f,1.f},
                        std::array{64.f,128.f,2.f},std::array{64.f,128.f,.5f}}) {
        const auto bound=pc::model_alpha(transform[0],transform[1],transform[2]);
        for (auto input=int(transform[0]);input<=int(transform[1]);++input) {
            const auto packed=unsigned(int(input*transform[2]))&255u;
            require(!bound.known || (packed>=bound.minimum && packed<=bound.maximum),
                    "model fade proof excluded a stored alpha value");
        }
    }
    std::puts("PASS model source opacity, instance fades and wrapped-range refusal");
}
void mixed_coverage_changes_only_authored_channels() {
    constexpr Pixel initial{{30,80,160,40},4};
    constexpr unsigned reference=64;
    const auto source_over=[](Color dst,Color src,bool replace_alpha) {
        for (unsigned c=0;c<3;++c)
            dst[c]=unsigned(std::lround((dst[c]*(128.-src[3])+src[c]*double(src[3]))/128.));
        if (replace_alpha) dst[3]=src[3];
        return dst;
    };
    for (bool dual:{false,true}) for (unsigned format:{0u,1u}) {
        auto setup=material(0x44,2,6,format);
        if (format==0) setup[Raster::color_write_mask]=0xff000000u;
        setup[Raster::test_blend_sample_modes]=(setup[Raster::test_blend_sample_modes]&~0x300u)|(3u<<8); // strictly greater D32
        setup[Raster::alpha_reference]=reference;
        const auto mixed=pc::compile(setup.data(),byte_source({0,128,true},dual));
        for (unsigned alpha:{0u,reference-1,reference,reference+1,128u}) {
            const Color source{200,40,80,alpha};
            const auto expected=alpha>reference ? source_over(initial.color,source,false) : initial.color;
            const auto exact=pc::compile(setup.data(),byte_source(pc::AlphaRange::constant(alpha),dual));
            expect(draw(mixed,initial,source,8),expected,8,"ZB_ONLY mixed coverage changed rejected RGB or lost accepted writes");
            expect(draw(exact,initial,source,8),expected,8,"ZB_ONLY uniform coverage changed depth or writable channels");
            expect(draw(mixed,initial,source,4),initial.color,4,"ZB_ONLY rejected strict depth changed the target");
        }
    }

    for (unsigned fail:{0u,2u}) for (unsigned mode:{2u,3u,4u}) {
        auto setup=material(0x44,fail,mode,1);
        setup[Raster::alpha_reference]=mode==2 ? 129u : 128u;
        const auto mixed=pc::compile(setup.data(),byte_source({0,508,true}));
        for (unsigned alpha:{0u,64u,127u,128u,129u,255u,256u,508u}) {
            const Color source{200,40,80,alpha};
            const bool accepted=mode==4 ? alpha==128 : alpha<=128;
            const auto expected=accepted ? source_over(initial.color,source,false) : initial.color;
            const auto depth=accepted || fail==2 ? 8u : initial.depth;
            const auto exact=pc::compile(setup.data(),byte_source(pc::AlphaRange::constant(alpha)));
            expect(draw(mixed,initial,source,8),expected,depth,
                   "rejected extended opacity must not extrapolate accepted RGB");
            expect(draw(exact,initial,source,8),expected,depth,
                   "uniform extended opacity changed the authored coverage result");
        }
    }

    auto setup=material(0x44,3,6,0);
    setup[Raster::draw_flags]|=depth_read_only|Raster::texturing|texture_alpha;
    setup[Raster::test_blend_sample_modes]=(setup[Raster::test_blend_sample_modes]&~0x300u)|(3u<<8);
    setup[Raster::alpha_reference]=reference;
    constexpr Color passed{200,40,80,reference+1},failed{40,160,24,reference};
    for (bool dual:{false,true}) {
        const auto rgb_only=pc::compile(setup.data(),byte_source({0,128,true},dual));
        unsigned tests=0;
        auto observed=draw(rgb_only,initial,passed,8,&tests);
        if (!dual) require(tests==1 && rgb_only.exact_texel_filter,
                           "RGB_ONLY needs exact filtering but only the alpha write tests coverage");
        observed=draw(rgb_only,observed,failed,6);
        expect(observed,source_over(source_over(initial.color,passed,true),failed,false),4,
               "RGB_ONLY fringe changed the prior stored alpha or the order of its RGB contribution");
        expect(draw(rgb_only,observed,passed,4),observed.color,4,
               "Read-only GREATER rejected coverage changed writable channels");
    }
    std::puts("PASS mixed coverage preserves rejected RGB, stored alpha, and strict D32");
}

void authored_material_pose_requirements() {
    // The resource can define output channels and depth on its own. Pose
    // ranges are required only when they can affect the compiled contract.
    constexpr auto unknown=pc::Inputs{};
    for (unsigned format:{0u,1u,2u}) for (unsigned equation=0;equation<256;++equation)
    for (unsigned alpha=0;alpha<8;++alpha) for (unsigned fail=0;fail<4;++fail)
    for (unsigned mask:{0u,0xffu,0x0fu,0x00ffffffu,0xff000000u,0xffffffffu})
    for (unsigned fixed:{0u,64u,255u}) {
        auto setup=material(equation,fail,alpha,format);
        setup[Raster::color_write_mask]=mask;
        setup[Raster::blend_fixed_alpha]=fixed;
        const auto source=pc::decode(setup.data());
        for (auto inputs:{unknown,byte_source(pc::AlphaRange::constant(0),true),
                         byte_source(pc::AlphaRange::constant(128),true),
                         byte_source({129u,255u,true},false)}) {
            auto gated=inputs;
            if (!source.needs_opacity()) gated.source_alpha={};
            if (!source.needs_rgb()) gated.source_rgb=pc::RgbRange::unknown;
            const auto planned=pc::compile(source,inputs);
            require(pc::compile(source,gated)==planned,"authored material lost pose-dependent coverage or color");
            if (!source.pose_dependent())
                require(pc::compile(source)==planned,"pose-independent material compiles to a different contract");
        }
    }

    auto setup=material();
    setup[Raster::draw_flags]&=~(blend_enabled|source_alpha_test);
    const auto opaque=pc::compile(pc::decode(setup.data()));
    constexpr Pixel target{{30,80,160,40},4};
    expect(draw(opaque,target,{200,40,80,220},8),{200,40,80,40},8,
           "recipe compiled at admission lost opaque color or depth");
    expect(draw(opaque,target,{200,40,80,0},2),target.color,target.depth,
           "recipe compiled at admission ignored depth rejection");
    std::puts("PASS authored material separates persistent raster state from pose-dependent coverage");
}

void sparse_snapshot_damage() {
    namespace batch=ps2::renderer::gpu::hw::scene_snapshot_batch;
    // A row of isolated marks and a remote cursor. The only necessary
    // extra work at capacity is the two-pixel gap between two marks.
    batch::DisjointRects damage;
    constexpr unsigned marks=8;
    for (unsigned i=0;i<marks;++i) damage.include({i*10,0,8,8});
    require(!damage.try_include({248,120,8,8}) && damage.area()==marks*64,
            "a tight publication must split before padding unrelated pixels");
    damage.include({248,120,8,8});
    require(damage.area()<=9*64+2*8,"one extra mark expanded replay across unrelated pixels");

    // Repeated compaction and overlapping edits must never run a blend twice.
    std::array<unsigned char,256*128> required{},painted{};
    const auto visit=[](batch::Rect box,auto pixel) {
        for (auto y=box.y;y<box.y+box.h;++y)
            for (auto x=box.x;x<box.x+box.w;++x) pixel(y*256+x);
    };
    for (unsigned i=0;i<marks;++i) visit({i*10,0,8,8},[&](unsigned at){required[at]=1;});
    visit({248,120,8,8},[&](unsigned at){required[at]=1;});
    for (unsigned i=0;i<36;++i) {
        const batch::Rect box{(i*53)%240,(i*17)%112,16,16};
        damage.include(box);
        visit(box,[&](unsigned at){required[at]=1;});
        painted.fill(0);
        damage.clip({0,0,256,128},[&](batch::Rect part){
            visit(part,[&](unsigned at){require(!painted[at]++,"overlap blended a pixel twice");});
        });
        for (unsigned at=0;at<painted.size();++at)
            require(!required[at] || painted[at],"sparse compaction lost a changed pixel");
    }
}

void rejected_depth_does_not_read_color() {
    constexpr Pixel initial{{30,80,160,40},4};
    constexpr Color rejected{200,40,80,192};
    auto setup=material(0x54,2,2,0); // Cs/Cd interpolation uses destination alpha if RGB is written.
    setup[Raster::test_blend_sample_modes]=(setup[Raster::test_blend_sample_modes]&~0x300u)|(3u<<8);
    const auto alpha=byte_source(pc::AlphaRange::constant(rejected[3]));
    const auto verify=[&] {
        const auto depth_only=pc::compile(setup.data(),alpha);
        expect(draw(depth_only,initial,rejected,8),initial.color,8,"ZB_ONLY must write depth without composing color");
        expect(draw(depth_only,initial,rejected,4),initial.color,4,"Depth-only GREATER accepted equal depth");
    };
    verify();
    setup[Raster::draw_flags]|=per_pixel_blend;
    verify();
    setup[Raster::color_write_mask]=0x0000000fu;
    verify();
    setup[Raster::draw_flags]&=~clamp_color;
    verify();
    setup[Raster::draw_flags]|=destination_alpha_test;
    require(!pc::compile(setup.data(),alpha).hardware(),
            "ZB_ONLY incorrectly bypassed the destination alpha test");

    setup=material(0x54,3,5,0);
    setup[Raster::draw_flags]=(setup[Raster::draw_flags]&~clamp_color)|depth_read_only|per_pixel_blend;
    setup[Raster::color_write_mask]=0x00ffffffu;
    expect(draw(pc::compile(setup.data(),alpha),initial,rejected,8),{30,80,160,rejected[3]},4,
           "Alpha-only composition must store raw opacity without RGB blending");
    setup[Raster::draw_flags]|=Raster::texturing|texture_alpha;
    const auto sampled=pc::compile(setup.data(),alpha);
    require(sampled.hardware() && sampled.exact_texel_filter,
            "bypassing RGB must preserve exact PABE alpha sampling");
    std::puts("PASS rejected depth ignores color math and preserves destination tests");
}
}
int main() {
    ordered_rgb_depth();
    mixed_coverage_changes_only_authored_channels();
    rejected_depth_does_not_read_color();
    sparse_snapshot_damage();
    authored_material_pose_requirements();
    coverage_and_order();all_coverage_comparisons();blend_arithmetic();
    extended_source_color();effects_are_explicit();source_alpha_bounds();exhaustive_alpha_proofs();model_opacity();
}
