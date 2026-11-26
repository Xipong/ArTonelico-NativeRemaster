#pragma once

#include "../../engine/include/at1/effect_recipe.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <source_location>
#include <span>
#include <utility>

namespace ps2::at1_effect_author {
namespace model = ::at1::effect_author;
namespace hse = ::at1::hse_source;

struct Feed {
    void *context{};
    // Return an owned decoded TIM8 for the original actor image ordinal. Null
    // means unavailable: the entire group is dropped. No lookup by VRAM address.
    std::shared_ptr<const hse::IndexedImage> (*image)(void *, std::uint16_t) noexcept{};
    // Publish a whole group by ownership transfer, never a request to skip GIF.
    void (*publish)(void *, model::Group &&) noexcept{};
    model::ClipTransform scene{1728*16, 1824*16, 640, 448};
    void (*refuse)(void *, const char *, unsigned) noexcept{};
    // At the pinned 0x17f244 JAL, before entering the retail author. Separate
    // from post-author diagnostics; a callback cannot acknowledge a skip.
    void (*before_mode17)(void *, const Cpu &) noexcept{};
    // The vertical dispatcher has its own pinned 0x17f1a0 call boundary.
    void (*before_mode5)(void *, const Cpu &) noexcept{};
};

namespace detail {
inline std::span<const std::uint8_t> bytes(std::uint64_t address, std::size_t count) noexcept {
    if (!address || address > kRamSize || count > kRamSize-address) return {};
    return {PS2_RAM+address, count};
}
template<class T> inline T read(std::uint64_t address) noexcept {
    T value{};
    if (const auto data=bytes(address,sizeof(T)); !data.empty())
        std::memcpy(&value,data.data(),sizeof(T));
    return value;
}
inline ::at1::effect_recipe::SourceMaterial material(std::uint32_t actor) noexcept {
    return {read<std::array<std::uint8_t,4>>(actor+116),read<std::uint8_t>(actor+131),read<std::uint8_t>(actor+130)};
}
inline std::optional<hse::Pose> pose(std::uint32_t actor) {
    const auto animation=read<std::int16_t>(actor+124), cel=read<std::int16_t>(actor+126);
    if (animation<0 || cel<0) return {};
    const auto table=read<std::uint32_t>(actor+8);
    const auto descriptor=std::uint64_t(table)+20u*animation;
    if (!table || bytes(descriptor,20).empty()) return {};
    const auto cels=read<std::uint8_t>(descriptor);
    if (cel>=cels) return {};
    const auto commands=read<std::uint32_t>(descriptor+4);
    if (commands<12) return {};
    const auto start=commands-12;
    const auto header=bytes(start,12);
    if (header.empty() || header[3]!=cels) return {};
    const unsigned commands_count=header[8]|(unsigned(header[9])<<8), groups=header[4];
    if (!groups || groups>127 || commands_count>128 || cels>commands_count) return {};
    const auto aligned=[](unsigned n) { return (n+3)&~3u; };
    const unsigned counts_at=12+aligned(commands_count*10), parts_at=counts_at+aligned(groups);
    const auto counts=bytes(start+counts_at,groups);
    // The retail loader can copy the count table into its runtime descriptor
    // arena while leaving command and part payloads at the original source.
    const auto live_counts=bytes(read<std::uint32_t>(descriptor+12),groups);
    const auto group=read<std::uint16_t>(commands+10u*cel);
    if (counts.empty() || group>=groups || !std::ranges::equal(counts,live_counts)) return {};
    const auto parts=read<std::uint32_t>(descriptor+16);
    if (!parts || bytes(parts,4u*groups).empty()) return {};
    unsigned total=0;
    for (unsigned i=0;i<groups;++i) {
        if (i==group && read<std::uint32_t>(parts+4u*i)!=start+parts_at+28u*total) return {};
        total+=counts[i];
    }
    return hse::pose(bytes(start,parts_at+28u*total),cel,read<std::array<std::int16_t,32>>(actor+52));
}

struct Capture {
    Feed feed;
    model::Group group;
    std::uint32_t branch_sp{}, branch_end_pc{}, author_sp{}, author_exit{}, allocation{};
    model::SurfaceId current_surface{};
    bool failed{};
    bool texture_alpha_override{};
    std::uint32_t paint_actor{};
    struct Draw {
        std::uint32_t stage{}, return_pc{};
        int count{-1};
        bool quad{};
        model::SurfaceDraw value;
        std::optional<model::Material> material;
    };
    std::optional<Draw> draw;
    std::optional<model::Scissor> scissor;

    void reset() noexcept {
        group={}; branch_sp=branch_end_pc=author_sp=author_exit=allocation=0;
        current_surface=0; paint_actor=0; failed=false; texture_alpha_override=false; draw.reset(); scissor.reset();
    }

    bool plain_family() const noexcept {
        return branch_end_pc==0x17f190 || branch_end_pc==0x17f214 || branch_end_pc==0x17f234;
    }

    void hse_draw(std::uint32_t actor, std::uint32_t projection=0) {
        if (bytes(actor,152).empty()) { failed=true; return; }
        const auto raw=material(actor);
        const auto x_scale=read<float>(actor+140), y_scale=read<float>(actor+144);
        if (!raw.rgba[3] || !x_scale || !y_scale || read<std::int16_t>(actor+124)<0) return;
        const auto mat=raw.resolve();
        if (!mat || !std::isfinite(x_scale) || !std::isfinite(y_scale)) { failed=true; return; }
        auto source=pose(actor);
        if (!source) { failed=true; return; }
        const auto flags=read<std::uint32_t>(actor+148);
        const auto x=read<std::int16_t>(actor+12), y=read<std::int16_t>(actor+14);
        const auto origin=(flags&16) || projection ? ::at1::hse_geometry::Origin{x,y}
                                                    : ::at1::hse_geometry::origin_2d(x,y);
        const bool offscreen=paint_actor==actor;
        if (offscreen && !current_surface) { failed=true; return; }
        model::HseDraw pass{offscreen ? current_surface : 0,std::move(*source),
            {origin,x_scale,y_scale,read<std::int16_t>(actor+132),bool(flags&2),bool(flags&4)},
            read<std::int32_t>(actor+16),*mat,read<std::uint8_t>(actor+122),{}};
        if (offscreen && plain_family()) {
            // The original scratch paint blends RGB and stores each part's
            // alpha, including zero, independently of the RGB equation.
            pass.material.blend=model::Material::Blend::source_over_replace_alpha;
            pass.material.depth_compare=model::Material::DepthCompare::always;
        }
        if (projection) {
            if (bytes(projection,272).empty()) { failed=true; return; }
            pass.projection=model::HseDraw::Projection{read<std::array<float,16>>(projection+208),
                                                       read<std::array<float,16>>(projection+16)};
        }
        for (const auto &part:pass.pose.parts) {
            if (std::any_of(group.images.begin(),group.images.end(),[&](const auto &img) { return img.ordinal==part.image; })) continue;
            auto image=feed.image(feed.context,part.image);
            if (!image || image->indices.size()!=hse::IndexedImage::width*hse::IndexedImage::height) {
                failed=true; return;
            }
            model::Image resource{part.image,std::move(image)};
            if (plain_family()) {
                // Read the source's sampler shadow after its dispatcher
                // bracket, independently of the native recipe's flags.
                const auto filter=read<std::uint32_t>(0xc26520+40);
                if (filter>1) { failed=true; return; }
                resource.linear=filter!=0;
                resource.address=model::Image::Address::repeat;
                resource.sampling=model::Image::Sampling::straight_coverage;
                resource.precision=model::Image::Precision::rgb5;
            }
            group.images.push_back(std::move(resource));
        }
        group.passes.emplace_back(std::move(pass));
    }
};
inline thread_local Capture *active{};

template<class F> inline void record(F &&f,
    std::source_location site=std::source_location::current()) noexcept {
    auto *s=active;
    if (!s || !s->branch_end_pc || s->failed) return;
    try { f(*s); } catch (...) { s->failed=true; }
    if (s->failed && s->feed.refuse) s->feed.refuse(s->feed.context,site.function_name(),site.line());
}
inline model::SpriteVertex vertex(std::uint32_t xy, std::uint32_t uv) noexcept {
    return {read<std::int32_t>(xy),read<std::int32_t>(xy+4),read<std::int32_t>(xy+8),
            read<std::int32_t>(uv),read<std::int32_t>(uv+4)};
}
} // namespace detail

// Install on the EE author thread for the intended runtime/session lifetime.
// Destroy on that same thread; nested scopes restore the previous capture.
class ScopedCapture {
public:
    explicit ScopedCapture(Feed feed) : capture_{}, previous_(detail::active) {
        capture_.feed=feed;
        detail::active=feed.before_mode17 || feed.before_mode5 || (feed.image && feed.publish) ? &capture_ : nullptr;
    }
    ~ScopedCapture() { detail::active=previous_; }
    ScopedCapture(const ScopedCapture &)=delete;
    ScopedCapture &operator=(const ScopedCapture &)=delete;
private:
    detail::Capture capture_;
    detail::Capture *previous_;
};

inline void branch_begin(const Cpu &c, unsigned mode) noexcept {
    auto *s=detail::active;
    if (!s) return;
    s->reset();
    const auto owner=c.r[16].w[0];
    if (detail::bytes(owner,264).empty() || detail::read<std::uint32_t>(owner+20)!=mode) {
        if (s->feed.refuse) s->feed.refuse(s->feed.context,"branch-owner",0);
        return;
    }
    const bool wave=::at1::effect_recipe::wave_mode(mode,detail::read<std::uint32_t>(owner+24));
    const bool plain=mode==0 || mode==6 || mode==7;
    const bool layered=mode==1 || mode==2 || mode==8 || mode==9 || mode==11 ||
        (mode>=13 && mode<=16) || (mode>=33 && mode<=35) ||
        (mode==10 && detail::read<std::uint32_t>(owner+24)>=2);
    if (!wave && !plain && !layered && mode!=5) {
        if (s->feed.refuse) s->feed.refuse(s->feed.context,"branch-owner",0);
        return;
    }
    if (mode==17 && s->feed.before_mode17) s->feed.before_mode17(s->feed.context,c);
    if (mode==5 && s->feed.before_mode5) s->feed.before_mode5(s->feed.context,c);
    if (!s->feed.image || !s->feed.publish) return;
    s->branch_end_pc=wave ? 0x17f24c : mode==5 ? 0x17f1a8 : layered ? 0x17f234 :
        mode==0 ? 0x17f190 : 0x17f214;
    s->branch_sp=c.r[29].w[0];
    detail::record([](auto &d) {
        model::Surface surface{d.feed.scene};
        if (d.plain_family()) {
            switch (detail::read<std::int16_t>(0xade9c0+60)) {
            case 0: surface.encoding=model::Surface::Encoding::rgba8_alpha128; break;
            case 1: surface.encoding=model::Surface::Encoding::rgb8; break;
            case 2: case 10: surface.encoding=model::Surface::Encoding::rgb5a1; break;
            default: d.failed=true; return;
            }
        }
        d.group.surfaces.push_back(surface);
    });
}
// The source-bound call at 0x17f244 is shared by several initialized modes.
// Keep the real mode identity; the diagnostic mode-17 callback remains strict.
inline void wave_begin(const Cpu &c) noexcept {
    const auto owner=c.r[16].w[0];
    if (detail::bytes(owner,264).empty()) {
        branch_begin(c,~0u);
        return;
    }
    const auto mode=detail::read<std::uint32_t>(owner+20);
    const auto subtype=detail::read<std::uint32_t>(owner+24);
    branch_begin(c,::at1::effect_recipe::wave_mode(mode,subtype) ? mode : ~0u);
}
// Read-only capture of the direct and layered dispatch branches. These
// boundaries observe the actual source calls, including live alpha changes;
// they never admit native work or suppress an original writer.
inline void plain_begin(const Cpu &c) noexcept {
    const auto owner=c.r[16].w[0];
    branch_begin(c,detail::bytes(owner,264).empty() ? ~0u : detail::read<std::uint32_t>(owner+20));
}
inline void branch_end(const Cpu &c, unsigned pc) noexcept {
    auto *s=detail::active;
    if (!s || s->branch_end_pc!=pc || s->branch_sp!=c.r[29].w[0]) return;
    auto group=std::move(s->group);
    const bool complete=!s->failed && !s->author_sp && !s->paint_actor && !s->draw && !group.passes.empty();
    const auto feed=s->feed;
    s->reset();
    if (complete) feed.publish(feed.context,std::move(group));
}

inline void author_begin(const Cpu &c, bool wrapper) noexcept {
    detail::record([&](auto &s) {
        if (s.author_sp || c.r[29].w[0]<128) { s.failed=true; return; }
        const auto ra=c.r[31].w[0];
        if (wrapper ? (ra!=0x17e7ac && ra!=0x17ea60 && ra!=0x17ec84 && ra!=0x17f030 &&
                       ra!=0x17e2d4 && ra!=0x17e5dc) :
                      (ra!=0x17e8b4 && ra!=0x17f190 && ra!=0x17f214 && ra!=0x17e41c)) {
            s.failed=true; return;
        }
        s.author_sp=c.r[29].w[0]-128;
        s.author_exit=wrapper ? 0x17b1a4 : 0x179e6c;
        s.texture_alpha_override=wrapper && c.r[7].sd[0]==-1;
    });
}
inline void author_end(const Cpu &c, unsigned pc) noexcept {
    detail::record([&](auto &s) {
        if (s.author_exit!=pc || s.author_sp!=c.r[29].w[0] || s.draw || s.paint_actor) { s.failed=true; return; }
        s.author_sp=s.author_exit=s.allocation=s.current_surface=0;
        s.texture_alpha_override=false;
        s.scissor.reset();
    });
}
inline void clear_surface(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        const auto sp=c.r[29].w[0], ra=c.r[31].w[0], gp=c.r[28].w[0];
        if (!s.author_sp || s.author_sp!=sp || (ra!=0x17ad00 && ra!=0x179b38) || s.current_surface) { s.failed=true; return; }
        const int w=detail::read<std::int16_t>(gp-26614), h=detail::read<std::int16_t>(gp-26612);
        if (w<=0 || w>1024 || h<=0 || h>1024 || c.r[5].w[0]>=65535) { s.failed=true; return; }
        s.allocation=c.r[5].w[0];
        s.current_surface=static_cast<model::SurfaceId>(s.group.surfaces.size());
        s.group.surfaces.push_back({{(2048-w/2)*16,(2048-h/2)*16,std::uint16_t(w),std::uint16_t(h)}});
        if (s.plain_family()) s.group.surfaces.back().encoding=model::Surface::Encoding::rgb5a1;
        s.group.passes.emplace_back(model::Clear{s.current_surface,{}});
    });
}
inline void paint(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        if (!s.current_surface || c.r[29].w[0]!=s.author_sp || s.paint_actor) { s.failed=true; return; }
        s.paint_actor=c.r[16].w[0]; // delay slot passes s0 at both JAL sites
        if (!s.paint_actor) s.failed=true;
    });
}
inline void paint_end(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        if (!s.paint_actor || s.author_sp!=c.r[29].w[0]) { s.failed=true; return; }
        s.paint_actor=0;
    });
}
inline void hse_draw(const Cpu &c, bool projected) noexcept {
    detail::record([&](auto &s) {
        if (!s.author_sp) { s.failed=true; return; }
        s.hse_draw(c.r[projected ? 5 : 4].w[0],projected ? c.r[4].w[0] : 0);
    });
}
inline void scissor(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        if (c.r[29].w[0]!=s.author_sp) { s.failed=true; return; }
        const auto gp=c.r[28].w[0];
        if (detail::read<std::int16_t>(gp-26608)) {
            const auto left=std::max<int>(detail::read<std::int16_t>(gp-26606),detail::read<std::int32_t>(gp-32076));
            const auto top=std::max<int>(detail::read<std::int16_t>(gp-26604),detail::read<std::int32_t>(gp-32072));
            const auto right=std::min<int>(detail::read<std::int16_t>(gp-26602),detail::read<std::int32_t>(gp-32068));
            const auto bottom=std::min<int>(detail::read<std::int16_t>(gp-26600),detail::read<std::int32_t>(gp-32064));
            if (left<0 || top<0 || right<left || bottom<top || right>32767 || bottom>32767) {
                s.failed=true; return;
            }
            s.scissor=model::Scissor{std::int16_t(left),std::int16_t(top),std::int16_t(right),std::int16_t(bottom)};
        }
    });
}

// -1 is an ordinary surface sprite; 0/1 select the two band axes.
inline void draw_begin(const Cpu &c, int axis) noexcept {
    detail::record([&](auto &s) {
        const auto tex=c.r[6].d[0];
        if (!s.current_surface || (tex&0x3fff)!=s.allocation || s.draw || s.paint_actor) { s.failed=true; return; }
        const auto actor=c.r[5].w[0];
        const auto sp=c.r[29].w[0];
        if (detail::bytes(actor,152).empty() || sp<208) { s.failed=true; return; }
        auto &draw=s.draw.emplace(detail::Capture::Draw{});
        draw.stage=sp-(axis<0 ? 112 : 208);
        draw.return_pc=c.r[31].w[0];
        draw.value.source=s.current_surface;
        if (s.plain_family()) {
            draw.value.linear=detail::read<std::uint32_t>(0xc26520+40)!=0;
            draw.value.address=model::Image::Address::repeat;
        }
        draw.material=detail::material(actor).resolve();
        if (s.texture_alpha_override) {
            // 0x17ae6c saves this actor's original alpha in s7 before
            // writing RGBA(128,128,128,255) and supplying the alpha to TEXA.
            if (c.r[23].d[0]>255) { s.failed=true; return; }
            draw.material=model::Material{{1,1,1,c.r[23].w[0]/128.f},
                model::Material::Blend::coverage_source_over_rgb};
        }
        if (draw.material && s.plain_family()) {
            draw.material->coverage=model::Material::Coverage::nonzero_color_or_alpha;
            if (!s.texture_alpha_override) draw.material->blend=
                draw.material->blend==model::Material::Blend::additive ?
                model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha;
        }
        draw.value.scissor=s.scissor;
        if (axis<0) { draw.count=1; return; }
        draw.value.wave=model::SurfaceDraw::Wave{
            axis ? ::at1::effect_wave::Axis::horizontal_bands : ::at1::effect_wave::Axis::vertical_bands,
            c.r[7].sw[0],c.r[8].sw[0],c.r[9].sw[0],detail::read<std::int16_t>(actor+12),
            detail::read<std::int16_t>(actor+14),detail::read<std::int32_t>(actor+16),
            detail::read<float>(actor+140),detail::read<float>(actor+144),bool(detail::read<std::uint32_t>(actor+148)&32)};
    });
}
inline void wave_count(const Cpu &c, unsigned axis) noexcept {
    detail::record([&](auto &s) {
        if (!s.draw || s.draw->stage!=c.r[29].w[0] || !s.draw->value.wave) { s.failed=true; return; }
        const auto count=c.r[axis ? 17 : 18].sw[0];
        if (count>8192) { s.failed=true; return; }
        s.draw->count=std::max(0,count);
        s.draw->value.sprites.reserve(s.draw->count);
    });
}
inline void sprite(const Cpu &c, bool projected) noexcept {
    detail::record([&](auto &s) {
        if (!s.draw) return;
        const auto sp=c.r[29].w[0];
        const auto stage=c.r[projected ? 17 : 5].w[0];
        const auto ra=projected ? detail::read<std::uint32_t>(sp+104) : c.r[31].w[0];
        if (stage!=s.draw->stage || (projected ? (ra!=0x17be5c && ra!=0x17c274 && ra!=0x17b62c) :
                                                  (ra!=0x17bef0 && ra!=0x17c308 && ra!=0x17b6c0))) return;
        auto &draw=*s.draw;
        if (draw.count<0 || draw.value.sprites.size()>=std::size_t(draw.count)) { s.failed=true; return; }
        const bool culled=projected && c.r[2].d[0]!=0;
        const auto xy=projected && !culled ? sp+16 : stage+32;
        const auto stride=projected && !culled ? 16 : 32;
        draw.value.sprites.push_back({{detail::vertex(xy,stage+16),detail::vertex(xy+stride,stage+48)},culled});
    });
}
inline void draw_end(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        if (!s.draw || s.draw->stage!=c.r[29].w[0] ||
            s.draw->return_pc!=detail::read<std::uint32_t>(s.draw->stage+(s.draw->value.wave ? 168 : 96)) || s.draw->count<0 ||
            s.draw->value.sprites.size()!=std::size_t(s.draw->count)) { s.failed=true; return; }
        if (s.draw->count) {
            if (!s.draw->material) { s.failed=true; return; }
            s.draw->value.material=*s.draw->material;
            s.group.passes.emplace_back(std::move(s.draw->value));
        }
        s.draw.reset();
    });
}
inline void quad_begin(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        const auto sp=c.r[29].w[0], actor=c.r[16].w[0];
        if (!s.current_surface || (c.r[18].d[0]&0x3fff)!=s.allocation || s.draw ||
            s.paint_actor || detail::bytes(actor,152).empty()) { s.failed=true; return; }
        auto &draw=s.draw.emplace(detail::Capture::Draw{});
        draw.stage=sp;
        draw.return_pc=detail::read<std::uint32_t>(sp+184);
        draw.quad=true;
        draw.value.source=s.current_surface;
        if (s.plain_family()) {
            draw.value.linear=detail::read<std::uint32_t>(0xc26520+40)!=0;
            draw.value.address=model::Image::Address::repeat;
        }
        draw.material=detail::material(actor).resolve();
        if (s.texture_alpha_override) {
            if (c.r[23].d[0]>255) { s.failed=true; return; }
            draw.material=model::Material{{1,1,1,c.r[23].w[0]/128.f},
                model::Material::Blend::coverage_source_over_rgb};
        }
        if (draw.material && s.plain_family()) {
            draw.material->coverage=model::Material::Coverage::nonzero_color_or_alpha;
            if (!s.texture_alpha_override) draw.material->blend=
                draw.material->blend==model::Material::Blend::additive ?
                model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha;
        }
        draw.value.scissor=s.scissor;
    });
}
inline void quad(const Cpu &c, bool projected) noexcept {
    detail::record([&](auto &s) {
        if (!s.draw || !s.draw->quad) return;
        const auto sp=c.r[29].w[0];
        const auto stage=c.r[projected ? 19 : 5].w[0];
        const auto ra=projected ? detail::read<std::uint32_t>(sp+144) : c.r[31].w[0];
        if (stage!=s.draw->stage || ra!=(projected ? 0x17b9e0 : 0x17bb0c)) return;
        const bool culled=projected && c.r[2].d[0]!=0;
        if (projected && !culled && c.r[16].w[0]!=3) return;
        if (!s.draw->value.quads.empty()) { s.failed=true; return; }
        model::SurfaceDraw::Quad sample{};
        sample.culled=culled;
        const auto xy=projected && !culled ? sp+16 : stage+80;
        for (unsigned i=0;i<4;++i) sample.vertices[i]=detail::vertex(xy+16*i,stage+16*(i+1));
        s.draw->value.quads.push_back(sample);
    });
}
inline void quad_end(const Cpu &c) noexcept {
    detail::record([&](auto &s) {
        // The zero-degree path has already completed the nested sprite.
        if (!s.draw) return;
        if (!s.draw->quad || s.draw->stage!=c.r[29].w[0] ||
            s.draw->return_pc!=detail::read<std::uint32_t>(s.draw->stage+184) ||
            s.draw->value.quads.size()!=1 || !s.draw->material) { s.failed=true; return; }
        s.draw->value.material=*s.draw->material;
        s.group.passes.emplace_back(std::move(s.draw->value));
        s.draw.reset();
    });
}
inline void unsupported(const Cpu &) noexcept {
    detail::record([](auto &s) { s.failed=true; });
}
} // namespace ps2::at1_effect_author
