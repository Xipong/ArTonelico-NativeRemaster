#include "at1/wgpu_effect.hpp"
#include "at1/wgpu_hse.hpp"
#include "at1/motion_presenter.hpp"
#include "at1/wgpu_wave.hpp"
#include "../../../upstream/runtime/host/presentation.hpp"
#include "../../../upstream/runtime/runtime/src/render/gpu/scene_motion_output.hpp"
#ifdef AT1_MOTION_WITNESS_TEST
#include "../../../upstream/runtime/runtime/src/render/gpu/scene_motion_witness.hpp"
#endif
#include <at1/hal.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string_view>
#include <limits>
#include <vector>

#if defined(AT1_MOTION_TEST_WRAP_NEW)
#include <new>
namespace {
thread_local bool refuse_next_allocation{};
thread_local bool measure_source_allocations{};
thread_local std::size_t source_allocated{};
thread_local bool observe_motion_validation{};
thread_local unsigned motion_buffer_queries{};
}
extern "C" void *__real__Znwm(std::size_t);
extern "C" void *__wrap__Znwm(std::size_t bytes) {
    if(refuse_next_allocation) { refuse_next_allocation=false; throw std::bad_alloc(); }
    if (measure_source_allocations && bytes>=4096) source_allocated+=bytes;
    return __real__Znwm(bytes);
}
extern "C" std::uint64_t __real_at1HalBufferGetSize(At1HalBuffer);
extern "C" At1HalBufferUsage __real_at1HalBufferGetUsage(At1HalBuffer);
extern "C" std::uint64_t __wrap_at1HalBufferGetSize(At1HalBuffer buffer) {
    if (observe_motion_validation) ++motion_buffer_queries;
    return __real_at1HalBufferGetSize(buffer);
}
extern "C" At1HalBufferUsage __wrap_at1HalBufferGetUsage(At1HalBuffer buffer) {
    if (observe_motion_validation) ++motion_buffer_queries;
    return __real_at1HalBufferGetUsage(buffer);
}
#endif

namespace gpu = at1::wgpu_scene;
using Color = std::array<std::uint8_t,4>;

namespace {
constexpr std::uint32_t width=127, height=73, pitch=512;
constexpr Color blue{0,0,255,255}, green{0,255,0,255}, red{255,0,0,255};

struct Texture {
    At1HalTexture image;
    At1HalTextureView view;
    Texture(At1HalDevice device, At1HalTextureFormat format, At1HalTextureUsage usage,
            std::uint32_t w=width, std::uint32_t h=height) {
        auto d=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        d.size={w,h,1}; d.format=format; d.usage=usage;
        image=at1HalDeviceCreateTexture(device,&d); assert(image);
        view=at1HalTextureCreateView(image,nullptr); assert(view);
    }
    Texture(const Texture&)=delete;
    ~Texture() { at1HalTextureViewRelease(view); at1HalTextureRelease(image); }
};


void quad(std::vector<gpu::Vertex> &v, int left, int top, int right, int bottom, float depth, float alpha=1) {
    auto add=[&](int x,int y) {
        v.push_back({2.f*x/width-1,1-2.f*y/height,depth,
            x==left?0.f:1.f,y==top?0.f:1.f,1,1,1,alpha});
    };
    add(left,top); add(right,top); add(left,bottom);
    add(right,top); add(right,bottom); add(left,bottom);
}

At1HalBuffer buffer(At1HalDevice d, std::size_t bytes, At1HalBufferUsage usage) {
    auto bd=AT1_HAL_BUFFER_DESCRIPTOR_INIT; bd.size=bytes; bd.usage=usage;
    auto b=at1HalDeviceCreateBuffer(d,&bd); assert(b); return b;
}

std::vector<Color> readback(At1HalDevice device, At1HalQueue queue, const Texture &target,
                            const std::function<void(At1HalEncoder)> &record) {
    auto rb=buffer(device,pitch*height,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    auto enc=at1HalBeginEncoding(device,nullptr); assert(enc);
    record(enc);
    auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=target.image;
    auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb;
    dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=height;
    const At1HalExtent3D extent{width,height,1};
    at1HalEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
    auto commands=at1HalEncoderFinish(enc,nullptr); assert(commands);
    at1HalSubmit(queue,1,&commands);
    std::atomic_int mapped{0};
    auto cb=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.userdata1=&mapped;
    cb.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *p) {
        *static_cast<std::atomic_int*>(p)=s==At1HalMapAsyncStatus_Success?1:-1;
    };
    at1HalBufferMapAsync(rb,At1HalMapMode_Read,0,pitch*height,cb);
    while (!mapped.load()) at1HalDevicePoll(device,true,nullptr);
    assert(mapped.load()==1);
    const auto *bytes=static_cast<const Color*>(at1HalBufferGetConstMappedRange(rb,0,pitch*height)); assert(bytes);
    std::vector<Color> image;
    for (unsigned y=0;y<height;++y)
        image.insert(image.end(),bytes+y*(pitch/4),bytes+y*(pitch/4)+width);
    at1HalBufferUnmap(rb);
    at1HalBufferRelease(rb);
    at1HalCommandBufferRelease(commands); at1HalEncoderRelease(enc);
    return image;
}

std::vector<Color> render_scene(At1HalDevice device, At1HalQueue queue, const gpu::Painter &p,
                                const Texture &target, std::span<const gpu::Vertex> vertices,
                                std::span<const gpu::ScenePass> passes, const gpu::EffectPlan *effect=nullptr,
                                const std::function<void(At1HalEncoder)> &further = {}) {
    const auto vb=buffer(device,vertices.size_bytes(),At1HalBufferUsage_Vertex|At1HalBufferUsage_CopyDst);
    at1HalQueueWriteBuffer(queue,vb,0,vertices.data(),vertices.size_bytes());
    const auto image=readback(device,queue,target,[&](At1HalEncoder enc) {
        // A late invalid draw has not cleared the surface or begun a partial pass.
        const auto draws=passes.back().draws;
        if (!draws.empty()) {
            std::vector<gpu::Draw> broken(draws.begin(),draws.end());
            broken.push_back({draws.front().material,static_cast<std::uint32_t>(vertices.size()),3,gpu::Paint::solid});
            auto malformed=std::vector<gpu::ScenePass>(passes.begin(),passes.end());
            malformed.back().draws=broken;
            assert(!p.encode_ordered(enc,vb,vertices.size(),malformed));
        }
        assert(p.encode_ordered(enc,vb,vertices.size(),passes));
        if (effect) assert(effect->record(p,enc,vb));
        if (further) further(enc);
    });
    at1HalBufferRelease(vb);
    return image;
}

std::vector<Color> render(At1HalDevice device, At1HalQueue queue, const gpu::Painter &p,
                          const gpu::Pass &pass, const Texture &target,
                          std::span<const gpu::Vertex> vertices, std::span<const gpu::Draw> draws) {
    const gpu::ScenePass step{pass,draws};
    return render_scene(device,queue,p,target,vertices,std::span(&step,1));
}

void exercise(At1HalDevice device, At1HalQueue queue) {
    gpu::Painter standard; assert(standard.init(device));
    gpu::Painter p; assert(p.init(device,gpu::NearDepth::small,gpu::Interpolation::enabled));
    auto background=std::make_shared<gpu::ImageMaterial>();
    auto actor_material=std::make_shared<gpu::ImageMaterial>();
    auto foreground=std::make_shared<gpu::ImageMaterial>();
    auto &actor=*actor_material;
    const auto bytes=[](const Color &color) { return std::as_bytes(std::span(color)); };
    assert(!actor.upload(p.materials(),device,queue,2,1,bytes(red),false) && !actor.group());
    assert(background->upload(p.materials(),device,queue,1,1,bytes(blue),false));
    assert(actor.upload(p.materials(),device,queue,1,1,bytes(red),false));
    const auto original=actor.group();
    assert(!actor.upload(p.materials(),device,queue,1,1,bytes(blue),false) && actor.group()==original);
    assert(foreground->upload(p.materials(),device,queue,1,1,bytes(green),false));
    const Texture target(device,gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment|
                         At1HalTextureUsage_CopySrc|At1HalTextureUsage_TextureBinding);
    const Texture target2(device,gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
    constexpr std::int64_t end=16'666'667;
    constexpr gpu::PoseTarget layout{1,width,height}, replacement{2,width,height};
    const gpu::Pass pass{target.view,depth.view};
    auto parts=std::array<gpu::PosePart,3>{{{{1,1,1,0,6},background,gpu::Paint::solid},
        {{2,1,2,6,6},foreground,gpu::Paint::solid},{{3,1,3,12,6},actor_material,gpu::Paint::solid}}};
    const auto vertices=[](int x) {
        std::vector<gpu::Vertex> points;
        quad(points,0,0,width,height,0.8f);
        quad(points,38,26,42,44,0.1f); // drawn before the actor; only depth can keep it green
        quad(points,x,18,x+20,48,0.4f);
        return points;
    };
    const auto pixels_at=[](const std::vector<Color> &pixels, unsigned actor_x) {
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto expected=x>=38&&x<42&&y>=26&&y<44 ? green :
                x>=actor_x&&x<actor_x+20&&y>=18&&y<48 ? red : blue;
            assert(pixels[y*width+x]==expected);
        }
    };
    const auto deadline=[](std::int64_t slot) { return (slot*1'000'000'000+239)/240; };
    const auto record=[&](auto action) { return readback(device,queue,target,action); };
    auto malformed_pass=pass;malformed_pass.scissor={12,0,0,8};
    record([&](auto enc) {
        const std::array<gpu::ScenePass,2> passes{{{pass,{}},{malformed_pass,{}}}};
        assert(!standard.encode_ordered(enc,nullptr,0,passes));
        assert(standard.encode(enc,pass,nullptr,0,{})); // default scissor still clears normally
    });
#if defined(AT1_MOTION_TEST_WRAP_NEW)
    {
        // A large source remains renderable after the caller releases its
        // authored vertices; storage and upload choices belong to the owner.
        std::vector<gpu::Vertex> large;
        for (unsigned i=0;i<1000;++i) quad(large,16,18,36,48,0.4f);
        auto part=parts.back();
        part.identity.first=0;
        part.identity.count=large.size();
        gpu::ScenePlayback snapshots(device,end);
        measure_source_allocations=true;
        const auto ticket=snapshots.publish({1,1,0,layout,std::span(&part,1),large});
        measure_source_allocations=false;
        std::cout<<"CPU snapshot of "<<large.size()<<" vertices: "<<source_allocated<<" B"<<std::endl;
        assert(ticket);
        large.clear();large.shrink_to_fit();
        const auto pixels=record([&](auto enc){assert(ticket->record(p,enc,layout,pass));});
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
            assert(pixels[y*width+x]==(x>=16&&x<36&&y>=18&&y<48?red:Color{0,0,0,255}));
    }
#endif
    gpu::ScenePlayback::SourceTicket left, right;
    const std::weak_ptr<const gpu::ImageMaterial> retained_material=foreground;
    {
        gpu::ScenePlayback playback(device,end);
        // These temporaries expire at publication. The renderer owns the
        // authored arrays, material revisions and uploaded source vertices.
        left=playback.publish({1,1,0,layout,parts,vertices(16)});
        right=playback.publish({2,1,end,layout,parts,vertices(48)});
#if defined(AT1_MOTION_TEST_WRAP_NEW)
        const auto temporary=vertices(16);
        refuse_next_allocation=true;
        assert(!playback.publish({3,1,2*end,layout,parts,temporary}));
        assert(!refuse_next_allocation);
#endif
        assert(left && right && left->tick()==1 && right->time_ns()==end && right->target()==layout);
        assert(!playback.publish({2,1,2*end,layout,parts,vertices(16)}));
        auto bad_parts=parts;
        ++bad_parts.back().identity.first;
        assert(!playback.publish({3,1,2*end,layout,bad_parts,vertices(16)}));
        parts[1].material.reset(); foreground.reset();
        assert(!retained_material.expired());
        pixels_at(record([&](auto enc) {
            assert(!left->record(p,enc,layout,malformed_pass));
            assert(left->record(p,enc,layout,pass));
        }),16);
        pixels_at(record([&](auto enc) {
            assert(right->record(p,enc,layout,pass));
            assert(!playback.record_intermediate(deadline(5),p,enc,layout,pass)); // Off
        }),48);

        assert(playback.configure(240));
        assert(!playback.configure(239));
        pixels_at(record([&](auto enc) {
            assert(left->record(p,enc,layout,pass));
            assert(!playback.record_intermediate(end,p,enc,layout,pass)); // exact left endpoint
        }),16);
        for (unsigned j=1;j<=3;++j) {
            const auto now=deadline(4+j);
            pixels_at(record([&](auto enc) {
                assert(!playback.record_intermediate(now-1,p,enc,layout,pass));
                assert(!playback.record_intermediate(now,p,enc,replacement,pass));
                assert(!playback.record_intermediate(now,standard,enc,layout,pass)); // not opted in; no slot consumed
                auto malformed=pass;malformed.scissor={30,10,0,20};
                assert(!playback.record_intermediate(now,p,enc,layout,malformed)); // no full-target escape
                assert(playback.record_intermediate(now,p,enc,layout,pass));
                assert(!playback.record_intermediate(now,p,enc,layout,pass));
            }),16+8*j);
        }
        pixels_at(record([&](auto enc) {
            assert(right->record(p,enc,layout,pass));
            assert(!playback.record_intermediate(2*end,p,enc,layout,pass)); // endpoint, never duplicated
        }),48);

        parts[1].material=retained_material.lock();
        const auto cut=playback.publish({3,2,2*end,layout,parts,vertices(16)});
        assert(cut && cut->continuity()==2);
        const auto next=playback.publish({4,2,3*end,layout,parts,vertices(48)});
        assert(next);
        pixels_at(record([&](auto enc) {
            assert(cut->record(p,enc,layout,pass));
            assert(!playback.record_intermediate(deadline(9),p,enc,layout,pass)); // across camera cut
        }),16);
        assert(playback.configure(120));
        pixels_at(record([&](auto enc) {
            assert(playback.record_intermediate(2*end+25'000'000,p,enc,layout,pass));
        }),32); // resumes on the new 120 Hz grid, between two post-cut ticks

        const auto swapped=playback.publish({5,2,4*end,replacement,parts,vertices(16)});
        assert(swapped);
        const gpu::Pass new_target{target2.view,depth.view};
        pixels_at(readback(device,queue,target2,[&](auto enc) {
            assert(!next->record(p,enc,replacement,new_target));
            assert(swapped->record(p,enc,replacement,new_target));
            assert(!playback.record_intermediate(4*end+8'333'334,p,enc,replacement,new_target));
        }),16);
        playback.reset();
        assert(playback.publish({1,7,0,layout,parts,vertices(16)})); // explicit timeline rewind
        pixels_at(record([&](auto enc) {
            assert(right->record(p,enc,layout,pass));
            assert(!playback.record_intermediate(25'000'000,p,enc,layout,pass));
        }),48);
        playback.reset();
        assert(playback.configure(240));
        auto alternate=parts;
        alternate.back().paint=gpu::Paint::modulated_add_rgb;
        assert(!playback.publish({1,1,0,layout,alternate,vertices(16)})); // not a straight-color texture
        alternate=parts;
        alternate.back().policy.rgb_weight=257;
        assert(!playback.publish({1,1,0,layout,alternate,vertices(16)}));
        alternate=parts;
        alternate.back().policy.alpha.compare=gpu::AlphaCompare::never;
        assert(playback.publish({1,1,0,layout,parts,vertices(16)}));
        const auto discarded=playback.publish({2,1,end,layout,alternate,vertices(48)});
        assert(discarded);
        const auto result=record([&](auto enc) {
            assert(!playback.record_intermediate(deadline(5),p,enc,layout,pass)); // changed material policy
            assert(discarded->record(p,enc,layout,pass));
        });
        assert(result[35*width+52]==blue && result[35*width+40]==green);

        playback.reset();
        auto new_uv=vertices(48);
        new_uv.back().u=0.375f;
        auto invalid_uv=new_uv;
        invalid_uv.back().u=std::numeric_limits<float>::quiet_NaN();
        assert(playback.publish({1,1,0,layout,parts,vertices(16)}));
        assert(!playback.publish({2,1,end,layout,parts,invalid_uv}));
        const auto changed_uv=playback.publish({2,1,end,layout,parts,new_uv});
        assert(changed_uv);
        pixels_at(record([&](auto enc) {
            assert(!playback.record_intermediate(deadline(5),p,enc,layout,pass));
            assert(changed_uv->record(p,enc,layout,pass)); // changing UV only cuts interpolation
        }),48);

        playback.reset();
        auto distant=vertices(48);
        for (auto i=12u;i<distant.size();++i) {
            auto &v=distant[i]; v.x*=3.f; v.y*=3.f; v.z*=3.f; v.w=3.f;
        }
        auto invalid=distant; invalid.back().w=0;
        assert(!playback.publish({1,1,0,layout,parts,invalid}));
        assert(playback.publish({1,1,0,layout,parts,vertices(16)}));
        assert(playback.publish({2,1,end,layout,parts,distant}));
        // Interpolating after dividing by W would put these at 24,32,40.
        constexpr int expected_x[]{32,40,45};
        for (int j=0;j<3;++j) pixels_at(record([&](auto enc) {
            assert(playback.record_intermediate(deadline(5+j),p,enc,layout,pass));
        }),expected_x[j]);
    }
    // An authored indexed mesh reaches the same ordered scene renderer as
    // sprites. It crosses the near plane; only the right half survives.
    namespace authored_mesh = at1::effect_author;
    auto geometry=std::make_shared<authored_mesh::MeshGeometry>();
    for (int y:{18,48}) for (int x:{16,96}) {
        const float w=x==16 ? 1.f : 4.f;
        const float z=x==16 ? -.5f : .5f;
        geometry->vertices.push_back({{w*(2.f*x/width-1),w*(1-2.f*y/height),w*z,w},
                                      {x==16 ? 0.f : 1.f,y==18 ? 0.f : 1.f}});
    }
    geometry->indices={0,1,2,1,3,2, 0,1,4}; // invalid only in the excluded subset
    auto texture=std::make_shared<const authored_mesh::RgbaImage>(authored_mesh::RgbaImage{1,1,{red}});
    authored_mesh::Group near_mesh{{{{0,0,width,height}}},{{0,texture,1,false}},
                                   {authored_mesh::MeshDraw{0,0,geometry,0,6,{},{}}}};
    gpu::EffectRenderer renderer; assert(renderer.init(device,queue,gpu::NearDepth::small));
    const gpu::EffectTarget attachment{target.view,depth.view,nullptr,width,height,0xffffff};
    auto rejected=near_mesh;
    std::get<authored_mesh::MeshDraw>(rejected.passes[0]).count=9;
    assert(!renderer.prepare(rejected,attachment,{128,128,128}));
    const auto prepared=renderer.prepare(near_mesh,attachment,{128,128,128}); assert(prepared);
    const auto clipped=record([&](auto enc) {
        assert(p.encode(enc,pass,nullptr,0,{}));
        assert(renderer.record(enc,*prepared));
    });
    constexpr Color black{0,0,0,255};
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto expected=x>=56&&x<96&&y>=18&&y<48 ? red : black;
        assert(clipped[y*width+x]==expected);
    }

    // A triangle that crosses a clip plane remains a valid source and motion
    // pair. Clip the interpolated homogeneous geometry on the GPU; neither
    // drop the scene nor clamp the endpoint depths into the visible range.
    for (const bool far_plane : {false,true}) {
        const auto crossing=[&](int x,float z) {
            std::vector<gpu::Vertex> v;
            quad(v,x,18,x+80,48,z);
            for (auto &point:v)
                if (point.u==1.f) point.z+=1.f;
            return v;
        };
        const std::array<gpu::PosePart,1> moving{{{{1,1,1,0,6},actor_material,gpu::Paint::solid}}};
        gpu::ScenePlayback playback(device,20'000'000);
        assert(playback.configure(200));
        assert(playback.publish({1,1,0,layout,moving,crossing(16,far_plane?.5f:-.5f)}));
        assert(playback.publish({2,1,20'000'000,layout,moving,crossing(32,far_plane?.25f:-.25f)}));
        const auto motion=record([&](auto enc) {
            assert(playback.record_intermediate(30'000'000,p,enc,layout,pass));
        });
        const unsigned first=far_plane?24:54, last=far_plane?74:104;
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            assert(motion[y*width+x]==(x>=first&&x<last&&y>=18&&y<48?red:black));
    }
    parts={};
    assert(!retained_material.expired()); // only the two external source tickets own it
    pixels_at(record([&](auto enc) { assert(left->record(p,enc,layout,pass)); }),16);
    left.reset();
    pixels_at(record([&](auto enc) { assert(right->record(p,enc,layout,pass)); }),48);
    right.reset();
    assert(retained_material.expired());
    // Consume that exact native attachment in a second ordered pass; no
    // readback participates in producer-to-consumer transport.
    const auto image=p.create_material(device,target.view,false); assert(image);
    std::vector<gpu::Vertex> overlay; quad(overlay,0,0,width,height,0.2f,0.5f);
    const std::array<gpu::Draw,1> overlay_draw{{{image,0,6,gpu::Paint::source_over}}};
    const auto pixels=render(device,queue,p,{target2.view,depth.view,At1HalLoadOp_Clear,{1,1,1,1}},target2,overlay,overlay_draw);
    const auto r=pixels[35*width+52]; // red actor at right endpoint over white
    assert(r[0]==255 && std::abs(int(r[1])-128)<=1 && std::abs(int(r[2])-128)<=1 && r[3]==255);
    const auto b=pixels[35*width+20];
    assert(b[2]==255 && std::abs(int(b[0])-128)<=1 && std::abs(int(b[1])-128)<=1);
    at1HalBindGroupRelease(image);

    // Tune motion and depth independently. The moving near half of a
    // patterned additive draw writes depth without replacing target alpha;
    // its rejected half does not write depth. At .75 even the lit half has
    // crossed behind the blue cover. Both samples share the same endpoints.
    {
        const std::array<Color,2> pattern{{{255,128,16,128},{255,128,16,0}}};
        auto light=std::make_shared<gpu::ImageMaterial>();
        assert(light->upload(p.materials(),device,queue,2,1,std::as_bytes(std::span(pattern)),false,
                             gpu::ImageMaterial::Encoding::preserve_straight));
        const std::array<gpu::PosePart,2> layers{{
            {{1,1,1,0,6},light,gpu::Paint::modulated_add_rgb,
                {{gpu::AlphaCompare::equal,128},gpu::DepthWrite::enabled,128}},
            {{2,1,2,6,6},background,gpu::Paint::solid}}};
        const auto textured=[](int x,int y,float z) {
            std::vector<gpu::Vertex> v;
            quad(v,x,y,x+20,y+30,z);
            for (auto &point:v) point.r=0.5f;
            quad(v,16,30,64,44,0.5f);
            return v;
        };
        gpu::ScenePlayback playback(device,end);
        assert(playback.configure(240));
        assert(playback.publish({1,1,0,layout,layers,textured(16,14,0.1f)}));
        assert(playback.publish({2,1,end,layout,layers,textured(48,26,0.7f)}));
        const gpu::Pass alpha_pass{target.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0.25}};
        constexpr Color glow{63,64,8,64}, clear{0,0,0,64};
        const auto half=record([&](auto enc) {
            assert(playback.record_intermediate(deadline(6),p,enc,layout,alpha_pass));
        });
        assert(half[19*width+33]==clear && half[20*width+33]==glow);
        assert(half[24*width+33]==glow && half[24*width+43]==clear && half[24*width+29]==clear);
        assert(half[35*width+33]==glow && half[35*width+43]==blue);
        const auto three_quarters=record([&](auto enc) {
            assert(playback.record_intermediate(deadline(7),p,enc,layout,alpha_pass));
            playback.reset(); // even before Finish/Submit, the encoder keeps both sources alive
        });
        assert(three_quarters[22*width+43]==clear && three_quarters[23*width+43]==glow);
        assert(three_quarters[24*width+33]==clear && three_quarters[24*width+43]==glow);
        assert(three_quarters[35*width+43]==blue);
    }

    namespace wave = at1::effect_wave;
    const wave::Surface source{16,16,16,40,20,16,16};
    const gpu::PlaneTransform view_plane{-1,1,2.f/width,0,0,-2.f/height,0.4f};
    std::array<wave::Strip,16> strips;
    std::array<gpu::Vertex,16*6> mesh;
    const std::array<gpu::Draw,1> shaped{{{actor.group(),0,mesh.size(),gpu::Paint::solid}}};
    std::array<std::vector<Color>,2> output;
    for (unsigned i=0;i<2;++i) {
        const wave::Wave w{i ? wave::Axis::horizontal_bands : wave::Axis::vertical_bands,0,4,6};
        assert(wave::compose(source,w,strips));
        assert(gpu::project_wave(strips,view_plane,{1,1,1,1},mesh));
        output[i]=render(device,queue,p,{target2.view,depth.view},target2,mesh,shaped);
        assert(std::count(output[i].begin(),output[i].end(),red)==16*16);
    }
    assert(output[0]!=output[1]);

    // Compositing a translucent intermediate must not attenuate its RGB a
    // second time. Invisible RGB from the atlas must not bleed into edges.
    const std::array<Color,2> texels{{Color{255,0,0,128},Color{0,255,0,0}}};
    gpu::ImageMaterial translucent;
    assert(translucent.upload(p.materials(),device,queue,2,1,std::as_bytes(std::span(texels)),false));
    std::vector<gpu::Vertex> rectangle;
    quad(rectangle,0,0,width,height,0.5f);
    const std::array<gpu::Draw,1> layer{{{translucent.group(),0,6,gpu::Paint::source_over}}};
    const auto intermediate=render(device,queue,p,{target.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0}},target,rectangle,layer);
    const auto at=[](unsigned x,unsigned y) { return y*width+x; };
    assert((intermediate[at(12,11)]==Color{128,0,0,128}));
    assert((intermediate[at(112,11)]==Color{0,0,0,0}));
    const auto retained=p.create_material(device,target.view,false); assert(retained);
    const std::array<gpu::Draw,1> mix{{{retained,0,6,gpu::Paint::source_over}}};
    const std::array<gpu::ScenePass,2> composed_passes{{
        {{target.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0}},layer},
        {{target2.view,depth.view,At1HalLoadOp_Clear,{0,0,1,1}},mix}}};
    const auto composed=render_scene(device,queue,p,target2,rectangle,composed_passes);
    assert((composed[at(12,11)]==Color{128,0,127,255}));
    assert(composed[at(112,11)]==blue);
    at1HalBindGroupRelease(retained);
}

// A complete four-draw test scene, rendered using the real Painter. This
// fixture exercises the opaque seam, not the PLAYER's renderer capture.
class OrderedQuadReplay final : public gpu::MotionScene {
    struct Op {
        unsigned tag;
        int left, top, right, bottom;
        float depth;
        Color tint;
    };
public:
    OrderedQuadReplay(At1HalDevice device, const gpu::Painter &painter,
                     std::shared_ptr<const gpu::ImageMaterial> white, unsigned picture, int x, int overlay_x)
        : device_(device), painter_(painter), white_(std::move(white)), picture_(picture), ops_{{
            {0,2,0,width,height,0.8f,blue},
            {0,52,20,56,44,0.1f,green},
            {17,x,18,x+24,48,0.4f,red},
            {0,overlay_x,26,overlay_x+4,42,0.4f,{255,255,0,255}},
        }} {}

    mutable unsigned matches{};
    bool moves_to(const MotionScene &right) const noexcept override {
        ++matches;
        const auto *next=dynamic_cast<const OrderedQuadReplay *>(&right);
        return next && next->picture_==picture_+1 && white_==next->white_ &&
            ops_[2].tag==next->ops_[2].tag && ops_[2].left!=next->ops_[2].left;
    }

    bool record_to(const MotionScene &right, at1::scene_motion::Sample sample,
                   At1HalEncoder enc, const gpu::HeldSceneTarget &output) const override {
        assert(sample.offset_ns>0 && sample.offset_ns<sample.span_ns);
        const auto &next=dynamic_cast<const OrderedQuadReplay &>(right);
        assert(moves_to(next));
        return record(enc,output,&next,sample.alpha());
    }

    std::optional<gpu::MotionCamera> camera_at(const MotionScene &right,at1::scene_motion::Sample sample) const noexcept override {
        if (!moves_to(right)) return {};
        // A tagged value tests receipt lifetime independently of this screen
        // fixture's pixels. Production world-camera equivalence has its own
        // source/AOT and native shader differential fixtures.
        gpu::MotionCamera camera{17,9,picture_,picture_+1,{}};
        camera.world_to_screen[0]=float(sample.alpha());
        return camera;
    }

    bool record(At1HalEncoder enc, const gpu::HeldSceneTarget &output,
                const OrderedQuadReplay *next=nullptr, double alpha=0) const {
        std::vector<gpu::Vertex> vertices;
        std::array<gpu::Draw,4> draws;
        std::array<gpu::ScenePass,4> passes;
        const auto views=output.views();
        for (std::size_t i=0;i<ops_.size();++i) {
            const auto &op=ops_[i];
            const auto base=vertices.size();
            quad(vertices,op.left,op.top,op.right,op.bottom,op.depth);
            for (auto &v:std::span(vertices).subspan(base)) {
                if (next && op.tag) v.x+=float(2.0*(next->ops_[i].left-op.left)*alpha/width);
                v.r=op.tint[0]/255.f; v.g=op.tint[1]/255.f; v.b=op.tint[2]/255.f;
            }
            draws[i]={white_->group(),static_cast<std::uint32_t>(base),6,gpu::Paint::solid};
            passes[i]={{views.color,views.depth,i ? At1HalLoadOp_Load : At1HalLoadOp_Clear,{0,0,0,1}},
                       std::span(&draws[i],1)};
        }
        auto upload=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        upload.size=vertices.size()*sizeof(gpu::Vertex);
        upload.usage=At1HalBufferUsage_Vertex;
        upload.mappedAtCreation=true;
        const auto vb=at1HalDeviceCreateBuffer(device_,&upload); assert(vb);
        const auto data=at1HalBufferGetMappedRange(vb,0,upload.size); assert(data);
        std::memcpy(data,vertices.data(),upload.size);
        at1HalBufferUnmap(vb);
        const bool recorded=painter_.encode_ordered(enc,vb,vertices.size(),passes);
        at1HalBufferRelease(vb);
        return recorded;
    }

private:
    At1HalDevice device_;
    const gpu::Painter &painter_;
    std::shared_ptr<const gpu::ImageMaterial> white_;
    unsigned picture_;
    std::array<Op,4> ops_;
};

// Exercise the same pair-local scheduler the PLAYER calls from its window.
struct ScheduledFixtureSlot { std::int64_t deadline, expires; unsigned ordinal; };
std::array<ScheduledFixtureSlot,3> scheduled_fixture_slots(std::int64_t a,std::int64_t b) {
    using namespace std::chrono;
    namespace hp=host_presentation;
    const hp::Clock::time_point left{nanoseconds(a)},right{nanoseconds(b)};
    std::array<ScheduledFixtureSlot,3> slots{};
    for (unsigned i=0;i<slots.size();++i) {
        const auto window=hp::motion_window(240,left,right,left,left,i);
        assert(window.ordinal==i+1);
        slots[i]={duration_cast<nanoseconds>(window.deadline.time_since_epoch()).count(),
                  duration_cast<nanoseconds>(window.expires.time_since_epoch()).count(),window.ordinal};
    }
    return slots;
}

void ordered_replay_slots(At1HalDevice device, At1HalQueue queue) {
    constexpr gpu::PoseTarget layout{7,width,height};
    constexpr std::int64_t t0=20'000'000, span=16'666'667;
    const auto make_color=[&] { return Texture(device,gpu::Painter::color_format,
        At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc); };
    const auto make_depth=[&] { return Texture(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment); };
    const auto lc=make_color(),rc=make_color(),oc=make_color(),pc=make_color();
    const auto lz=make_depth(),rz=make_depth(),oz=make_depth(),pz=make_depth();
    const auto l=gpu::HeldSceneTarget::retain(layout,1,lc.image,lz.image,999);
    const auto r=gpu::HeldSceneTarget::retain(layout,2,rc.image,rz.image,999);
    const auto out=gpu::HeldSceneTarget::retain(layout,3,oc.image,oz.image,999);
    const auto spare=gpu::HeldSceneTarget::retain(layout,4,pc.image,pz.image,999);
    const auto alias=gpu::HeldSceneTarget::retain(layout,5,pc.image,lz.image,999);
    const auto wrong_source=gpu::HeldSceneTarget::retain(layout,2,rc.image,rz.image,999,0.5f);
    const auto wrong_scale=gpu::HeldSceneTarget::retain(layout,6,pc.image,pz.image,999,0.5f);
    assert(l && r && out && spare && alias && wrong_source && wrong_scale);
    const auto encoder=[&] { auto enc=at1HalBeginEncoding(device,nullptr); assert(enc); return enc; };
    const auto submit=[&](At1HalEncoder enc) {
        const auto cmd=at1HalEncoderFinish(enc,nullptr); assert(cmd);
        const auto index=at1HalSubmit(queue,1,&cmd); assert(index);
        at1HalCommandBufferRelease(cmd); at1HalEncoderRelease(enc);
        return gpu::MotionFence{1,index};
    };
    gpu::Painter painter; assert(painter.init(device));
    auto white=std::make_shared<gpu::ImageMaterial>();
    constexpr Color white_pixel{255,255,255,255}, black{0,0,0,255}, yellow{255,255,0,255};
    assert(white->upload(painter.materials(),device,queue,1,1,std::as_bytes(std::span(white_pixel)),false));
    const auto make=[&](unsigned picture,int x,int overlay_x) {
        return std::make_shared<const OrderedQuadReplay>(device,painter,white,picture,x,overlay_x);
    };
    const auto seal=[&](const auto &recipe,const auto &target,unsigned token) {
        const auto enc=encoder(); assert(recipe.record(enc,*target));
        return gpu::MotionSource{token,t0+(token-1)*span,submit(enc),target,0,{0,(token-1)*span}};
    };
    auto first=make(1,16,49), second=make(2,80,100);
    const auto a=seal(*first,l,1), b=seal(*second,r,2);
    at1HalDevicePoll(device,true,&b.sealed.index);
    gpu::MotionPresenter motion(device);
    const auto paired=[&] { return motion.paired(); };
    {
        // Both actual endpoints show the same image: the moving tagged
        // geometry remains outside the viewport. The source recipes still
        // differ, and their immutable color needs no duplicate allocation.
        const auto color=make_color(),depth=make_depth();
        const auto backing=gpu::HeldSceneTarget::retain(layout,11,color.image,depth.image,999);
        const auto source=gpu::HeldSceneTarget::retain_source(layout,11,color.image,999);
        const auto alias_output=gpu::HeldSceneTarget::retain(layout,12,color.image,pz.image,999);
        assert(backing && source && alias_output);
        const auto left=make(1,-100,100),right=make(2,-60,100);
        auto first_source=seal(*left,backing,1);
        first_source.target=source;
        auto second_source=first_source;
        second_source.token=2;second_source.deadline_ns+=span;second_source.timeline.time_ns+=span;
        second_source.sealed=submit(encoder()); // a new recipe, no color write
        at1HalDevicePoll(device,true,&second_source.sealed.index);
        const auto original=readback(device,queue,color,[](auto){});
        assert(motion.publish(first_source,left) && motion.publish(second_source,right) && paired());
        const auto [deadline,expires,ordinal]=scheduled_fixture_slots(t0,t0+span)[0];
        gpu::MotionSlot slot{&second_source,second_source.sealed,1,t0,deadline,deadline,expires,true,ordinal};
        const auto enc=encoder();
        assert(!motion.try_record(slot,enc,alias_output));
        const auto recorded=motion.try_record(slot,enc,out);
        assert(recorded);
        const auto fence=submit(enc);
        assert(motion.submitted(recorded,fence));
        at1HalDevicePoll(device,true,&fence.index);slot.completed=fence;
        assert(motion.take_ready(slot)==out);
        assert(readback(device,queue,oc,[](auto){})==original);
        assert(readback(device,queue,color,[](auto){})==original);
        motion.reset();
        // A writable endpoint sharing the same color is still rejected.
        second_source.target=backing;
        assert(motion.publish(first_source,left) && motion.publish(second_source,right) && !paired());
        motion.reset();
    }
    {
        const auto third=make(3,128,100);
        const auto c=seal(*third,spare,3);
        const auto skipped=first->matches, resumed=second->matches;
        assert(motion.publish(a,first));
        assert(motion.publish(b,second,false) && !paired() && first->matches==skipped);
        assert(motion.publish(c,third) && paired() && second->matches==resumed+1);
        motion.reset();
        at1HalDevicePoll(device,true,&c.sealed.index);
    }
    {
        auto c=seal(*second,r,3); // third transport token, second authored world state
        c.held[0]={2,a.deadline_ns+span,{a.timeline.epoch,a.timeline.time_ns+span},l->color()};
        for (const auto bad : {gpu::HeldWorldSource{}, // unproved skipped source
                               gpu::HeldWorldSource{2,c.held[0].deadline_ns,c.held[0].timeline,r->color()},
                               gpu::HeldWorldSource{1,c.held[0].deadline_ns,c.held[0].timeline,l->color()},
                               gpu::HeldWorldSource{2,c.deadline_ns,c.held[0].timeline,l->color()},
                               gpu::HeldWorldSource{2,c.held[0].deadline_ns,{1,c.held[0].timeline.time_ns},l->color()},
                               gpu::HeldWorldSource{2,c.held[0].deadline_ns,c.timeline,l->color()}}) {
            auto wrong=c;
            wrong.held[0]=bad;
            assert(motion.publish(a,first) && motion.publish(wrong,second) && !paired());
            motion.reset();
        }
        assert(motion.publish(a,first) && motion.publish(c,second) && paired());
        assert(!motion.arm_midpoint(c.held[0].deadline_ns,c.held[0].deadline_ns+1,c.held[0].deadline_ns+2));
        constexpr unsigned ordinal=2*at1::scene_motion::max_rate_hz/at1::scene_motion::nominal_source_rate_hz-1;
        const auto due=t0+30'555'556;
        gpu::MotionSlot slot{&c,c.sealed,1,t0,due,due,c.deadline_ns,true,ordinal};
        auto wrong=slot;
        wrong.shown_token=c.held[0].token;
        assert(!motion.can_prepare(wrong)); // HUD-only token is not a world receipt
        at1HalDevicePoll(device,true,&c.sealed.index);
        const auto enc=encoder();
        const auto recorded=motion.try_record(slot,enc,out);
        assert(recorded);
        const auto fence=submit(enc);
        assert(motion.submitted(recorded,fence) && !motion.take_ready(slot));
        at1HalDevicePoll(device,true,&fence.index);
        slot.completed=fence;
        assert(motion.take_ready(slot)==out);
        const auto sample=motion.claimed_sample(slot);
        assert(sample && sample->offset_ns==due-t0 && sample->span_ns==2*span);
        const auto image=readback(device,queue,oc,[](auto){});
        assert(image[30*width+74]==blue && image[30*width+75]==red && image[30*width+55]==green);
        motion.reset();
    }
    {
        auto d=seal(*second,r,4);
        d.held[0]={2,a.deadline_ns+span,{a.timeline.epoch,a.timeline.time_ns+span},l->color()};
        d.held[1]={3,a.deadline_ns+2*span,{a.timeline.epoch,a.timeline.time_ns+2*span},l->color()};
        for(unsigned missing=0;missing<d.held.size();++missing) {
            auto gap=d;gap.held[missing]={};
            assert(motion.publish(a,first) && motion.publish(gap,second) && !paired());motion.reset();
        }
        auto changed=d;changed.held[1].color=r->color();
        assert(motion.publish(a,first) && motion.publish(changed,second) && !paired());motion.reset();
        changed=d;changed.held[1].timeline.epoch++;
        assert(motion.publish(a,first) && motion.publish(changed,second) && !paired());motion.reset();
        assert(motion.publish(a,first) && motion.publish(d,second) && paired());motion.reset();
        changed=d;changed.timeline.time_ns=a.timeline.time_ns+at1::scene_motion::nominal_pair_limit_ns+1;
        assert(motion.publish(a,first) && motion.publish(changed,second) && !paired());motion.reset();
        at1HalDevicePoll(device,true,&d.sealed.index);
    }
    assert(motion.publish(a,first) && !paired());
    auto bad=b; bad.target=wrong_source;
    assert(motion.publish(bad,second) && !paired());
    motion.reset();
    assert(motion.publish(a,first));
    bad=b; bad.sealed=a.sealed;
    assert(motion.publish(bad,second) && !paired());
    motion.reset();
    assert(motion.publish(a,first) && motion.publish(b,second) && paired());
    assert(!motion.publish(b,second) && !paired()); // duplicate receipt cannot seed a pair
    assert(motion.publish(a,first) && motion.publish(b,second) && paired());
    const std::weak_ptr<const gpu::MotionScene> pinned_left=first, pinned_right=second;
    first.reset(); second.reset();
    assert(!pinned_left.expired() && !pinned_right.expired());
    const auto plan=scheduled_fixture_slots(a.deadline_ns,b.deadline_ns);
    auto done=b.sealed;
    gpu::MotionRecording last;
    for (unsigned i=0;i<2;++i) {
        const auto [deadline,expires,ordinal]=plan[i];
        assert(ordinal==i+1 && deadline==t0+(i+1)*4'166'667);
        gpu::MotionSlot slot{&b,done,1,t0,deadline-1,deadline,expires,true,ordinal,1};
        const auto enc=encoder();
        const auto &output=i ? spare : out;
        auto pending=slot; pending.completed=a.sealed;
        assert(motion.can_prepare(pending) && !motion.ready(pending));
        auto invalid=pending; ++invalid.completed.epoch;
        assert(!motion.try_record(invalid,enc,output));
        invalid=slot; invalid.shown_token=0;
        assert(!motion.try_record(invalid,enc,output));
        invalid=slot; invalid.deadline_ns=a.deadline_ns;
        assert(!motion.try_record(invalid,enc,output));
        assert(!motion.try_record(slot,nullptr,output));
        assert(!motion.try_record(slot,enc,wrong_scale) && !motion.try_record(slot,enc,alias));
        if (i) assert(!motion.try_record(slot,enc,out)); // the first bank is still pinned
        last=motion.try_record(slot,enc,output); assert(last);
        assert(!motion.claimed_camera(slot));
        const auto fence=submit(enc);
        assert(!motion.submitted(last,b.sealed) && motion.submitted(last,fence));
        assert(!motion.take_ready(slot));
        at1HalDevicePoll(device,true,&fence.index);
        slot.now_ns=deadline;
        assert(!motion.take_ready(slot)); // caller still only certifies older work
        assert(!motion.claimed_camera(slot));
        slot.completed=done=fence;
        assert(!motion.claimed_camera(slot)); // completion alone is not a displayed candidate
        assert(motion.take_ready(slot)==output && !motion.take_ready(slot));
        const auto camera=motion.claimed_camera(slot);
        assert(camera && camera->identity==17 && camera->generation==9 &&
            camera->left_sample==1 && camera->right_sample==2 &&
            camera->world_to_screen[0]==float(double(slot.deadline_ns-t0)/(b.deadline_ns-a.deadline_ns)));
        auto foreign_slot=slot;foreign_slot.ordinal=3;
        assert(!motion.claimed_camera(foreign_slot));
        const auto image=readback(device,queue,i ? pc : oc,[](auto){});
        const auto x0=32+i*16;
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto expected=x<2 ? black : x>=52&&x<56&&y>=20&&y<44 ? green :
                x>=49&&x<53&&y>=26&&y<42 ? yellow : x>=x0&&x<x0+24&&y>=18&&y<48 ? red : blue;
            assert(image[y*width+x]==expected);
        }
        slot.now_ns=expires;
        assert(!motion.eligible(slot));
    }
    motion.reset();
    assert(pinned_left.expired() && pinned_right.expired() && !motion.submitted(last,done));
    const auto still=make(2,16,49); // a real full picture, but no tagged draw moved
    const auto stationary_right=seal(*still,r,2);
    assert(motion.publish(a,make(1,16,49)) && motion.publish(stationary_right,still) && !paired());
    motion.reset();
    assert(!motion.publish(a,gpu::MotionScene::Lease{}) && !paired());

    // Transport can be slower than the authored source interval. A late
    // spare slot still samples its scheduled visual time, not a fixed half.
    // All endpoint and optional receipts use the actual queue.
    constexpr std::int64_t produced=1'000'000'000, slow=80'000'000, delay=8'000'000;
    const auto warm=make(1,8,49), from=make(2,16,49), to=make(3,80,100);
    auto seed=seal(*warm,spare,1);
    auto left=seal(*from,l,2);
    auto right=seal(*to,r,3);
    seed.produced_ns=produced; seed.deadline_ns=produced-4'000'000;
    left.produced_ns=produced+slow; left.deadline_ns=left.produced_ns-4'000'000;
    right.produced_ns=produced+2*slow; right.deadline_ns=right.produced_ns+12'000'000;
    assert(motion.publish(seed,warm) && motion.publish(left,from) && motion.paired());
    assert(motion.publish(right,to) && motion.paired());
    const auto midpoint=right.produced_ns+delay;
    assert(!motion.arm_midpoint(right.produced_ns,midpoint,right.deadline_ns+1));
    assert(motion.arm_midpoint(right.produced_ns,midpoint,midpoint+2'000'000));
    at1HalDevicePoll(device,true,&right.sealed.index);
    gpu::MotionSlot slot{&right,right.sealed,2,left.produced_ns+10'000'000,midpoint-6'000'000,
                         midpoint,midpoint+2'000'000,true,1,8'000'000};
    const auto enc=encoder();
    auto late=slot;late.now_ns=midpoint;
    assert(!motion.try_record(late,enc,out)); // do not catch up a missed preparation
    auto not_midpoint=slot;++not_midpoint.deadline_ns;
    assert(!motion.try_record(not_midpoint,enc,out));
    auto unshown=slot;unshown.shown_token=1;
    assert(!motion.try_record(unshown,enc,out));
    const auto recording=motion.try_record(slot,enc,out);
    const auto fence=submit(enc);
    assert(recording && motion.submitted(recording,fence));
    assert(!motion.take_ready(late)); // an index is not completion
    at1HalDevicePoll(device,true,&fence.index);
    late.completed=fence;
    assert(motion.take_ready(late)==out && !motion.take_ready(late));
    const auto rendered=readback(device,queue,oc,[](auto){});
    const auto sample=motion.claimed_sample(late);
    assert(sample && sample->span_ns==span && sample->offset_ns==15'972'223);
    assert(rendered[22*width+76]==blue && rendered[22*width+78]==red && rendered[22*width+52]==green);
}

class BankReplay final : public gpu::MotionScene {
    const gpu::Painter &painter_;
public:
    explicit BankReplay(const gpu::Painter &painter) : painter_(painter) {}
    bool moves_to(const MotionScene &right) const noexcept override { return &right!=this; }
    bool record_to(const MotionScene &,at1::scene_motion::Sample sample,
                   At1HalEncoder encoder,const gpu::HeldSceneTarget &target) const override {
        const auto views=target.views();
        return painter_.encode(encoder,{views.color,views.depth,At1HalLoadOp_Clear,{sample.alpha(),0,1,1}},
                               nullptr,0,{});
    }
};

void qhd_motion_bank_reuse(At1HalDevice device,At1HalQueue queue) {
    namespace hp=host_presentation;
    using namespace std::chrono;
    using Output=ps2::renderer::gpu::SceneMotionOutput;
    constexpr gpu::PoseTarget layout{7,3200,1800};
    constexpr unsigned slots=2*at1::scene_motion::max_rate_hz/at1::scene_motion::nominal_source_rate_hz-1;
    constexpr std::int64_t t0=20'000'000,interval=16'666'667;
    const Texture lc(device,gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment,layout.width,layout.height);
    const Texture rc(device,gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment,layout.width,layout.height);
    const Texture lz(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment,layout.width,layout.height);
    const Texture rz(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment,layout.width,layout.height);
    const auto l=gpu::HeldSceneTarget::retain(layout,1,lc.image,lz.image,999);
    const auto r=gpu::HeldSceneTarget::retain(layout,2,rc.image,rz.image,999);
    assert(l && r);
    gpu::Painter painter; assert(painter.init(device));
    const auto left=std::make_shared<const BankReplay>(painter);
    const auto right=std::make_shared<const BankReplay>(painter);
    const gpu::EffectRenderer unused_renderer;
    const auto enqueue=[&](At1HalCommandBuffer command) {
        return gpu::MotionFence{1,at1HalSubmit(queue,1,&command)};
    };
    const auto submit=[&](At1HalEncoder enc) {
        const Output::Commands command{at1HalEncoderFinish(enc,nullptr)};
        assert(command);
        return enqueue(command.get());
    };
    const auto seal=[&](const Output::Lease &target) {
        const Output::Encoder enc{at1HalBeginEncoding(device,nullptr)};
        const auto views=target->views();
        assert(enc && painter.encode(enc.get(),{views.color,views.depth,At1HalLoadOp_Clear,{0,0,0,1}},
                                     nullptr,0,{}));
        return submit(enc.get());
    };
    const gpu::MotionSource a{1,t0,seal(l),l,0,{0,t0}};
    const gpu::MotionSource b{3,t0+2*interval,seal(r),r,0,{0,t0+2*interval},
        {gpu::HeldWorldSource{2,t0+interval,{0,t0+interval},l->color()}}};
    at1HalDevicePoll(device,true,&b.sealed.index);
    auto done=b.sealed;

    auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.visibility=At1HalShaderStage_Fragment;
    entry.texture.sampleType=At1HalTextureSampleType_Float;
    entry.texture.viewDimension=At1HalTextureViewDimension_2D;
    auto descriptor=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    descriptor.entryCount=1; descriptor.entries=&entry;
    const auto bindings=at1HalDeviceCreateBindGroupLayout(device,&descriptor);
    const auto make_group=[&](At1HalTextureView view) {
        auto texture=AT1_HAL_BIND_GROUP_ENTRY_INIT; texture.textureView=view;
        auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout=bindings; desc.entryCount=1; desc.entries=&texture;
        return at1HalDeviceCreateBindGroup(device,&desc);
    };
    Output live(device);
    const auto publish=[&] {
        assert(live.publish(a,left) && live.publish(b,right) && live.paired());
        live.warm_banks((1u<<slots)-1,done,make_group);
    };
    publish();
    const hp::Clock::time_point first{nanoseconds(a.deadline_ns)},last{nanoseconds(b.deadline_ns)},
        held{nanoseconds(b.held[0].deadline_ns)};
    const auto slot_for=[&](unsigned ordinal) {
        const auto window=hp::motion_window(360,first,last,first,first,ordinal-1,held);
        assert(window.ordinal==ordinal);
        const auto due=duration_cast<nanoseconds>(window.deadline.time_since_epoch()).count();
        const auto expiry=duration_cast<nanoseconds>(window.expires.time_since_epoch()).count();
        return gpu::MotionSlot{&live.right(),done,a.token,t0,due,due,expiry,true,ordinal};
    };
    const auto record=[&](const gpu::MotionSlot &slot) {
        gpu::MotionFence draw;
        assert(live.record(slot,unused_renderer,[&](auto command){ return draw=enqueue(command); }));
        return draw;
    };
    const auto claim=[&](gpu::MotionSlot slot,gpu::MotionFence draw) {
        assert(!live.claim(slot)); // queue submission alone is insufficient
        at1HalDevicePoll(device,true,&draw.index);
        slot.completed=draw;
        auto output=live.claim(slot);
        assert(output && live.group(output) && live.eligible(slot));
        const auto sample=live.claimed_sample(slot);
        assert(sample && sample->offset_ns==slot.deadline_ns-t0 && sample->span_ns==2*interval);
        live.release_claim(slot);
        assert(!live.eligible(slot));
        return output;
    };

    // All eleven exact logical receipts fit in the three physical banks.
    // Every new output leaves the currently displayed bank available for
    // the acquire-expiry fallback, even once its reader is GPU-complete.
    Output::Lease visible;
    for (unsigned ordinal=1;ordinal<=slots;++ordinal) {
        auto slot=slot_for(ordinal);
        const auto draw=record(slot);
        auto target=claim(slot,draw);
        assert(target!=visible);
        visible=std::move(target);
        done=draw;
    }
    visible.reset();
    live.reset();
    publish();

    const auto first_slot=slot_for(1);
    const auto first_draw=record(first_slot);
    visible=claim(first_slot,first_draw);
    done=first_draw;
    const auto missed=slot_for(2); // submitted, but never acquired
    const auto missed_draw=record(missed);
    live.expire(missed.expires_ns);
    assert(!live.queued_draw(missed).index);
    {
        const auto canceled_slot=slot_for(3);
        const auto canceled=live.prepare(canceled_slot,unused_renderer,Output::max_chunks);
        assert(canceled && canceled.count==1 && canceled.target!=visible);
        live.expire(canceled_slot.expires_ns);
        assert(!live.can_record(slot_for(4))); // visible, unfinished draw, worker pin
        const Output::Commands unsubmitted{at1HalEncoderFinish(canceled.encoders.front().get(),nullptr)};
        assert(unsubmitted);
    } // finish worker drops the command before relinquishing the bank
    assert(live.can_record(slot_for(4)));

    // A real fallback reader sees exactly slot 1 after slot 2 changed a
    // different texture. Dropping the visible lease retains the reader's fence.
    const auto pixel=buffer(device,256,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    const Output::Encoder fallback{at1HalBeginEncoding(device,nullptr)};
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=visible->color();
    auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=pixel; to.layout.bytesPerRow=256;
    const At1HalExtent3D one{1,1,1};
    at1HalEncoderCopyTextureToBuffer(fallback.get(),&from,&to,&one);
    const auto reader=submit(fallback.get());
    assert(reader.index>missed_draw.index);
    live.consumed(visible,reader);
    live.consumed(visible,first_draw); // delayed receipt cannot regress the fence
    live.consumed(visible,{}); // a failed submission cannot clear the real reader
    {
        const auto pending_slot=slot_for(4);
        const auto pending=live.prepare(pending_slot,unused_renderer);
        assert(pending && pending.target!=visible);
        visible.reset();
        assert(!live.can_record(slot_for(5)));
        done=missed_draw;
        // The missed producer has retired, but the fallback reader is later.
        auto next=live.prepare(slot_for(5),unused_renderer);
        assert(next && next.target->color()!=from.texture);
        assert(!live.can_record(slot_for(6)));
        at1HalDevicePoll(device,true,&reader.index);
        done=reader;
        assert(live.can_record(slot_for(6)));
    }

    std::atomic_int mapped{};
    auto cb=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.userdata1=&mapped;
    cb.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void *context) {
        *static_cast<std::atomic_int*>(context)=status==At1HalMapAsyncStatus_Success ? 1 : -1;
    };
    at1HalBufferMapAsync(pixel,At1HalMapMode_Read,0,256,cb);
    while (!mapped.load()) at1HalDevicePoll(device,true,nullptr);
    assert(mapped.load()==1);
    const auto *rgba=static_cast<const Color*>(at1HalBufferGetConstMappedRange(pixel,0,256));
    const auto red_channel=std::lround(255.0*(first_slot.deadline_ns-t0)/(2*interval));
    assert((rgba && *rgba==Color{static_cast<std::uint8_t>(red_channel),0,255,255}));
    at1HalBufferUnmap(pixel);
    at1HalBufferRelease(pixel);
    at1HalBindGroupLayoutRelease(bindings);
    std::cout<<"QHD/125%: 11 logical motion slots in 3 banks, exact fallback pixel, worker and GPU reader leases\n";
}

void authored_motion_slots(At1HalDevice device,At1HalQueue queue) {
    namespace author=at1::effect_author;
    constexpr gpu::PoseTarget layout{7,width,height};
    constexpr std::int64_t t0=20'000'000, span=16'666'667;
    constexpr std::array<std::int64_t,4> offsets{4'166'667,8'333'334,12'500'000,span};
    constexpr std::array ids{gpu::AuthoredPart{3,1},gpu::AuthoredPart{1,1},gpu::AuthoredPart{2,1}};
    constexpr at1::hse_source::Opacity opacity{0,255,255};
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,queue,gpu::NearDepth::small,gpu::Interpolation::enabled));
    const auto rgba=[](Color c) {
        return std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{c}});
    };
    const auto red_image=rgba(red), green_image=rgba(green);
    const auto make=[&](int x) {
        author::Material opaque;
        opaque.depth_write=true;
        const auto rectangle=[&](std::uint16_t id,int left,int right,int z) {
            return author::ImageQuad{0,id,{{{left*16,18*16,z,0,0},{right*16,18*16,z,16,0},
                                            {left*16,48*16,z,0,16},{right*16,48*16,z,16,16}}},opaque,{}};
        };
        auto hidden=rectangle(2,0,12,100);
        hidden.scissor=author::Scissor{-24,20,-12,44};
        auto clipped=rectangle(2,48,56,300);
        clipped.scissor=author::Scissor{50,20,55,44};
        return author::Group{{{{0,0,width,height}}},{{1,red_image,1,false},{2,green_image,2,false}},
                             {author::Clear{0,{0,0,128,128}},hidden,clipped,rectangle(1,x,x+24,500)}};
    };
    const auto make_color=[&] { return Texture(device,gpu::Painter::color_format,
        At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst); };
    const auto make_depth=[&] { return Texture(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment); };
    const auto c0=make_color(),c1=make_color(),ca=make_color(),cb=make_color(),cc=make_color();
    const auto z0=make_depth(),z1=make_depth(),za=make_depth(),zb=make_depth(),zc=make_depth();
    const auto bank=[layout](unsigned generation,const Texture &color,const Texture &depth) {
        return gpu::HeldSceneTarget::retain(layout,generation,color.image,depth.image,999);
    };
    const auto left=bank(1,c0,z0),right=bank(2,c1,z1);
    const std::array banks{bank(3,ca,za),bank(4,cb,zb),bank(5,cc,zc)};
    const auto shared_depth=bank(6,cb,za);
    const std::array<const Texture *,3> pixels{&ca,&cb,&cc};
    assert(left && right && banks[0] && banks[1] && banks[2] && shared_depth);
    const auto submit=[&](At1HalEncoder enc) {
        const auto buffer=at1HalEncoderFinish(enc,nullptr);assert(buffer);
        const auto index=at1HalSubmit(queue,1,&buffer);assert(index);
        at1HalCommandBufferRelease(buffer);
        at1HalEncoderRelease(enc);
        return gpu::MotionFence{1,index};
    };
    gpu::Painter painter;assert(painter.init(device));
    const auto record_source=[&](const gpu::HeldSceneTarget::Lease &target,author::Group scene) {
        auto enc=at1HalBeginEncoding(device,nullptr);assert(enc);
        const auto views=target->views();
        assert(painter.encode(enc,{views.color,views.depth,At1HalLoadOp_Clear,{0,0,1,1}},nullptr,0,{}));
        scene.passes.erase(scene.passes.begin());
        assert(renderer.record(enc,scene,target->views(),opacity));
        return submit(enc);
    };
    const auto l=make(16),r=make(80);
    const gpu::MotionSource a{1,t0,record_source(left,l),left,t0-3'000'000,{0,t0}};
    const gpu::MotionSource b{2,t0+span,record_source(right,r),right,t0-1'000'000,{0,t0+span}};
    gpu::MotionPresenter motion(device);
    assert(!motion.paired());
    const auto ticket_a=motion.publish(a,renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},l,opacity);
    assert(ticket_a && ticket_a->time_ns()==t0 && !motion.paired());
    const auto ticket_b=motion.publish(b,renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},r,opacity);
    assert(ticket_b && ticket_b->time_ns()==t0+span && motion.paired());
    at1HalDevicePoll(device,true,&b.sealed.index);
    auto completed=b.sealed;
    gpu::MotionRecording previous;
    const auto plan=scheduled_fixture_slots(a.deadline_ns,b.deadline_ns);
    // Run the actual PLAYER output bank owner, not a second MotionPresenter
    // wrapper in the fixture. Every submission below goes to real WebGPU.
    {
        ps2::renderer::gpu::SceneMotionOutput live(device);
        const auto publish=[&] {
            assert(live.publish(a,renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},l,opacity));
            assert(live.publish(b,renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},r,opacity));
            assert(live.paired());
        };
        publish();
        auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.visibility=At1HalShaderStage_Fragment;
        entry.texture.sampleType=At1HalTextureSampleType_Float;
        entry.texture.viewDimension=At1HalTextureViewDimension_2D;
        auto descriptor=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        descriptor.entryCount=1; descriptor.entries=&entry;
        const auto bindings=at1HalDeviceCreateBindGroupLayout(device,&descriptor);
            const auto make_group=[&](At1HalTextureView view) {
            auto texture=AT1_HAL_BIND_GROUP_ENTRY_INIT;
            texture.textureView=view;
            auto desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            desc.layout=bindings; desc.entryCount=1; desc.entries=&texture;
                return at1HalDeviceCreateBindGroup(device,&desc);
        };
        live.warm_banks(1,completed,make_group);
        assert(live.paired());
        // A failed additional allocation leaves the first bank usable by
        // any offered ordinal. Prewarm only the requested capacity.
        live.warm_banks(0b11,completed,[&](At1HalTextureView) -> At1HalBindGroup { return nullptr; });
        assert(live.paired());
        for (const auto &window:plan) {
            const auto [deadline,expires,ordinal]=window;
            const gpu::MotionSlot slot{&live.right(),completed,1,t0,deadline,deadline,expires,true,ordinal};
            assert(live.can_record(slot));
        }
        live.warm_banks(0b111,completed,make_group);
        auto queue_exact=[&](At1HalCommandBuffer command) {
            return gpu::MotionFence{b.sealed.epoch,at1HalSubmit(queue,1,&command)};
        };
        auto done=completed;
        gpu::MotionFence last_reader;
        for (unsigned i=0;i<plan.size();++i) {
            const auto [deadline,expires,ordinal]=plan[i];
            gpu::MotionSlot slot{&live.right(),done,1,t0,deadline-1'000'000,deadline,expires,true,ordinal,1'000'000};
            auto unsupported=slot; unsupported.shown_token=0;
            assert(!live.can_record(unsupported)); // queued source isn't the first native ACK
            gpu::MotionFence drawing;
            assert(live.record(slot,renderer,[&](At1HalCommandBuffer cmd){ return drawing=queue_exact(cmd); }));
            assert(!live.record(slot,renderer,queue_exact)); // one encoder per ordinal
            slot.now_ns=deadline;
            assert(!live.claim(slot)); // index returned, completion not observed
            at1HalDevicePoll(device,true,&drawing.index);
            slot.completed=drawing;
            const auto output=live.claim(slot);
            assert(output && live.eligible(slot) && !live.claim(slot) && live.group(output));
            const auto consumer=at1HalBeginEncoding(device,nullptr);
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT, to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture=output->color(); to.texture=pixels[i]->image;
            const At1HalExtent3D extent{width,height,1};
            at1HalEncoderCopyTextureToTexture(consumer,&from,&to,&extent);
#ifdef AT1_MOTION_WITNESS_TEST
            ps2::renderer::gpu::SceneMotionWitness witness(i==0 && std::getenv("AT1_TEST_MOTION_WITNESS") ? "1,2" : "");
            const bool sampled=witness.requested(a.token,b.token);
            const auto sample=live.claimed_sample(slot);
            assert(sample && sample->offset_ns==offsets[i] && sample->span_ns==span);
            if (sampled) assert(witness.encode(device,consumer,{a.target->color(),output->color(),b.target->color()},
                1u<<20,a.token,b.token,ordinal,sample->offset_ns,sample->span_ns,true));
#endif
            last_reader=submit(consumer);
            live.consumed(output,last_reader);
            live.release_claim(slot);
#ifdef AT1_MOTION_WITNESS_TEST
            if (sampled) {
                // Offscreen: mock only the presentation receipt, not the
                // real rendered targets or GPU copies.
                witness.presented(At1HalStatus_Success);
                witness.finish(device);
            }
#endif
            slot.now_ns=expires;
            assert(!live.eligible(slot)); // acquisition would now select the original
            const auto result=readback(device,queue,*pixels[i],[](auto){});
            const auto x=16+16*int(i+1);
            assert(result[30*width+std::size_t(x)]==red);
            assert(result[30*width+std::size_t(x-1)]==blue);
            assert(result[30*width+52]==green);
            done=last_reader;
        }
        live.reset();
        publish();
        live.warm_banks(0b111,done,make_group);
        const auto [deadline,expires,ordinal]=plan.back();
        gpu::MotionSlot next{&live.right(),{done.epoch,last_reader.index-1},1,t0,deadline,deadline,expires,true,ordinal};
        assert(live.can_record(next)); // another bank is available while the old reader retires

        constexpr unsigned final_ordinal=at1::scene_motion::max_single_source_slots;
        constexpr auto offset_360=13'888'889; // fifth intermediate on the 360 Hz grid
        const auto due=t0+offset_360;
        gpu::MotionSlot fast{&live.right(),done,1,t0,due,due,b.deadline_ns,true,final_ordinal};
        live.warm_banks(1u<<(final_ordinal-1),done,make_group);
        assert(live.can_record(fast));
        gpu::MotionFence drawing;
        assert(live.record(fast,renderer,[&](At1HalCommandBuffer cmd){ return drawing=queue_exact(cmd); }));
        assert(!live.claim(fast));
        at1HalDevicePoll(device,true,&drawing.index);
        fast.completed=drawing;
        const auto output=live.claim(fast);
        const auto sample=live.claimed_sample(fast);
        assert(output && sample && sample->offset_ns==offset_360 && sample->span_ns==span);
        const auto rendered=readback(device,queue,ca,[&](At1HalEncoder encoder) {
            auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT, to=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture=output->color(); to.texture=ca.image;
            const At1HalExtent3D extent{width,height,1};
            at1HalEncoderCopyTextureToTexture(encoder,&from,&to,&extent);
        });
        assert(rendered[30*width+68]==blue && rendered[30*width+69]==red && rendered[30*width+52]==green);
        at1HalBindGroupLayoutRelease(bindings);
    }
#if defined(AT1_MOTION_TEST_WRAP_NEW)
    motion_buffer_queries=0;
#endif
    for (unsigned i=0;i<plan.size();++i) {
        const auto [deadline,expires,ordinal]=plan[i];
        assert(deadline==t0+offsets[i] && expires==t0+offsets[i+1] && ordinal==i+1);
        gpu::MotionSlot slot{&b,completed,1,t0,deadline,deadline,expires,true,ordinal};
        const auto enc=at1HalBeginEncoding(device,nullptr);assert(enc);
        auto bad=slot; bad.spare=false;
        assert(!motion.try_record(bad,renderer,enc,banks[i]));
        auto pending=slot; pending.completed=a.sealed;
        assert(motion.can_prepare(pending) && !motion.ready(pending));
        bad=pending; ++bad.completed.epoch;
        assert(!motion.try_record(bad,renderer,enc,banks[i]));
        bad=slot; bad.ordinal=at1::scene_motion::max_single_source_slots+1;
        assert(!motion.try_record(bad,renderer,enc,banks[i]));
        assert(!motion.try_record(slot,renderer,enc,right));
        if(i) {
            assert(!motion.try_record(slot,renderer,enc,banks[i-1])); // consumed, still pinned
            bad=slot; --bad.deadline_ns; // would overlap the previous window
            assert(!motion.try_record(bad,renderer,enc,banks[i]));
            bad=slot; --bad.ordinal;
            assert(!motion.try_record(bad,renderer,enc,banks[i]));
        }
        if(i==1)assert(!motion.try_record(slot,renderer,enc,shared_depth));
#if defined(AT1_MOTION_TEST_WRAP_NEW)
        observe_motion_validation=true;
#endif
        const auto rec=motion.try_record(slot,renderer,enc,banks[i]);
#if defined(AT1_MOTION_TEST_WRAP_NEW)
        observe_motion_validation=false;
#endif
        assert(rec && rec!=previous && !motion.try_record(slot,renderer,enc,banks[i]));
        const auto fence=submit(enc);
        assert(!motion.submitted(previous,fence));
        if(i==0) {
            // Two coordinators on the same GPU queue must not accept each
            // other's first receipt, even with identical source endpoints.
            gpu::MotionPresenter other(device);
            assert(other.publish(a,renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},l,opacity));
            assert(other.publish(b,renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},r,opacity));
            const auto enc2=at1HalBeginEncoding(device,nullptr);assert(enc2);
            const auto foreign=other.try_record(slot,renderer,enc2,banks[2]);assert(foreign);
            const auto fence2=submit(enc2);
            assert(!motion.submitted(foreign,fence2));
            assert(!other.submitted(rec,fence));
            assert(other.submitted(foreign,fence2));
            at1HalDevicePoll(device,true,&fence2.index);
        }
        assert(motion.submitted(rec,fence) && !motion.submitted(rec,fence));
        assert(!motion.take_ready(slot)); // not before the matching completion
        at1HalDevicePoll(device,true,&fence.index);
        slot.completed=completed=fence;
        bad=slot;bad.deadline_ns--;
        assert(!motion.take_ready(bad));
        assert(motion.take_ready(slot)==banks[i] && !motion.take_ready(slot));
        assert(motion.eligible(slot)); // recheck allowed after surface acquisition
        bad=slot;bad.now_ns=expires;
        assert(!motion.take_ready(bad) && !motion.eligible(slot));
        const auto result=readback(device,queue,*pixels[i],[](auto){});
        const auto cover=16+16*int(i+1);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const bool row=y>=18&&y<48;
            const auto expected=y>=20&&y<=44&&x>=50&&x<56 ? green : row&&int(x)>=cover&&int(x)<cover+24 ? red : blue;
            assert(result[y*width+x]==expected);
        }
        previous=rec;
    }
#if defined(AT1_MOTION_TEST_WRAP_NEW)
    std::cout<<"Motion buffer size/usage queries across three pixel-checked slots: "<<motion_buffer_queries<<std::endl;
#endif
    motion.reset();
    assert(!motion.submitted(previous,completed));
    // At 240/60 the next slot needs GPU work *before* its deadline, without
    // invalidating the previous slot, finishing inline, or presenting early.
    assert(motion.publish(a,renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},l,opacity));
    assert(motion.publish(b,renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},r,opacity));
    constexpr std::int64_t lead=1'000'000;
    gpu::MotionSlot early1{&b,completed,1,t0,t0+offsets[0]-lead,t0+offsets[0],t0+offsets[1],true,1,lead};
    gpu::MotionSlot early2{&b,completed,1,t0,t0+offsets[1]-lead,t0+offsets[1],t0+offsets[2],true,2,lead};
    const auto enc1=at1HalBeginEncoding(device,nullptr); assert(enc1);
    auto probe=early1; --probe.now_ns;
    assert(!motion.try_record(probe,renderer,enc1,banks[0]));
    probe=early1; probe.lead_ns=0;
    assert(!motion.try_record(probe,renderer,enc1,banks[0]));
    probe=early1; ++probe.now_ns; probe.shown_ns=probe.now_ns+1;
    assert(!motion.try_record(probe,renderer,enc1,banks[0]));
    assert(!motion.try_record(early1,renderer,nullptr,banks[0]));
    const auto r1=motion.try_record(early1,renderer,enc1,banks[0]); assert(r1);
    const auto f1=submit(enc1);
    const auto enc2=at1HalBeginEncoding(device,nullptr); assert(enc2);
    assert(!motion.try_record(early2,renderer,enc2,shared_depth));
    const auto r2=motion.try_record(early2,renderer,enc2,banks[1]); assert(r2);
    const auto f2=submit(enc2);
    at1HalDevicePoll(device,true,&f2.index);
    early1.completed=early2.completed=f2;
    // Delivery order of worker receipts does not change queue index order.
    assert(motion.submitted(r2,f2));
    assert(!motion.submitted(r1,f2));
    assert(motion.submitted(r1,f1));
    assert(!motion.eligible(early2) && !motion.take_ready(early2));
    early1.now_ns=early2.now_ns;
    assert(motion.take_ready(early1)==banks[0] && motion.eligible(early1));
    early2.now_ns=early2.deadline_ns;
    early1.now_ns=early2.now_ns;
    assert(!motion.eligible(early1) && !motion.take_ready(early1));
    assert(motion.take_ready(early2)==banks[1] && motion.eligible(early2));
    assert(!motion.take_ready(early2));
    const auto p1=readback(device,queue,ca,[](auto){});
    const auto p2=readback(device,queue,cb,[](auto){});
    assert(p1[30*width+40]==red && p2[30*width+40]==blue);
    assert(p1[30*width+67]==blue && p2[30*width+67]==red);
    assert(p1[30*width+52]==green && p2[30*width+52]==green);
    auto early3=early2;
    early3.ordinal=3; early3.deadline_ns=t0+offsets[2]; early3.expires_ns=b.deadline_ns;
    early3.now_ns=early3.deadline_ns-lead;
    const auto enc3=at1HalBeginEncoding(device,nullptr); assert(enc3);
    const auto r3=motion.try_record(early3,renderer,enc3,banks[2]); assert(r3);
    assert(!motion.submitted(r3,{})); // worker did not submit its encoder
    at1HalEncoderRelease(enc3);
    early3.now_ns=early3.deadline_ns;
    assert(!motion.eligible(early3) && !motion.take_ready(early3));
    completed=f2;
    motion.reset();
    // A late worker receipt for the retired pair cannot eat or replace the
    // next source. Keep the old output bank owned here independently.
    assert(motion.publish(a,renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},l,opacity));
    const auto original_b=motion.publish(b,renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},r,opacity);
    assert(original_b);
    gpu::MotionSlot retired{&b,completed,1,t0,t0+offsets[0],t0+offsets[0],t0+offsets[1],true,1};
    const auto late_enc=at1HalBeginEncoding(device,nullptr);assert(late_enc);
    assert(!motion.try_record(retired,renderer,late_enc,{})); // no spare bank; leave source available
    const auto late=motion.try_record(retired,renderer,late_enc,banks[0]);assert(late);
    const auto late_fence=submit(late_enc);
    const gpu::MotionSource c{3,t0+2*span,record_source(left,l),left,0,{0,t0+2*span}};
    assert(motion.publish(c,renderer,{3,1,t0+2*span,layout,ids,gpu::TargetCoverage::complete},l,opacity));
    at1HalDevicePoll(device,true,&c.sealed.index);
    retired.completed=c.sealed;
    assert(!motion.submitted(late,late_fence) && !motion.take_ready(retired));
    const auto shown=readback(device,queue,c1,[&](auto enc) { assert(original_b->record(renderer,enc,layout,right->views())); });
    assert(shown[30*width+90]==red && shown[30*width+52]==green);
    gpu::MotionSlot fresh{&c,c.sealed,2,t0+span,t0+span+offsets[0],t0+span+offsets[0],t0+span+offsets[1],true,1};
    const auto fresh_enc=at1HalBeginEncoding(device,nullptr);assert(fresh_enc);
    const auto next=motion.try_record(fresh,renderer,fresh_enc,banks[1]);assert(next && next!=late);
    const auto next_fence=submit(fresh_enc);
    assert(!motion.submitted(late,next_fence) && motion.submitted(next,next_fence));
    at1HalDevicePoll(device,true,&next_fence.index);
    fresh.completed=next_fence;
    assert(motion.take_ready(fresh)==banks[1]);
    // Per-pass scissor is part of correspondence, not just admission.
    // A changed clip still allows both original sources, never a midpoint.
    gpu::ScenePlayback clipping(device,span);
    auto changed=r;
    std::get<author::ImageQuad>(changed.passes[2]).scissor=author::Scissor{51,20,55,44};
    assert(clipping.configure(240));
    assert(clipping.publish_authored(renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},
                                     l,left->views(),opacity));
    const auto changed_right=clipping.publish_authored(renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},
                                     changed,right->views(),opacity);
    assert(changed_right);
    const auto changed_pixels=readback(device,queue,c1,[&](auto enc) {
        assert(!clipping.record_intermediate(t0+span+offsets[0],renderer,enc,layout,banks[0]->views()));
        assert(changed_right->record(renderer,enc,layout,right->views()));
    });
    assert(changed_pixels[30*width+50]==blue && changed_pixels[30*width+51]==green);
    // A clipped pass with the same image as its neighbor cannot silently
    // borrow the neighbor's author identity. Exchanging which draw is visible
    // leaves the same display pattern on one tick but still breaks the pair.
    auto exchanged=r;
    std::swap(exchanged.passes[1],exchanged.passes[2]);
    clipping.reset();
    assert(clipping.publish_authored(renderer,{1,1,t0,layout,ids,gpu::TargetCoverage::complete},
                                     l,left->views(),opacity));
    assert(clipping.publish_authored(renderer,{2,1,t0+span,layout,ids,gpu::TargetCoverage::complete},
                                     exchanged,right->views(),opacity));
    readback(device,queue,c1,[&](auto enc) {
        assert(!clipping.record_intermediate(t0+span+offsets[0],renderer,enc,layout,banks[0]->views()));
    });

    auto empty=r;
    empty.passes.resize(1);
    empty.images.clear();
    const auto clear=clipping.publish_authored(renderer,{3,1,t0+2*span,layout,{},gpu::TargetCoverage::complete},
                                                empty,right->views(),opacity);
    assert(clear);
    const auto clear_pixels=readback(device,queue,c1,[&](auto enc) {
        assert(clear->record(renderer,enc,layout,right->views()));
    });
    assert(std::ranges::all_of(clear_pixels,[](auto p) { return p==blue; }));
    std::cout<<"240 Hz engine gate: ordered scissors, clipped passes and three independent slots\n";
}

// Data from the installed archive, not a captured framebuffer. The camera
// and opacity choices below are fixture inputs, not recovered game state.
void retail_effect(At1HalDevice device,At1HalQueue queue,char **paths) {
    namespace source=at1::hse_source;
    namespace wave=at1::effect_wave;
    namespace hse=at1::hse_geometry;
    const auto read=[](const char *path) {
        std::ifstream in(path,std::ios::binary);
        assert(in);
        return std::vector<std::uint8_t>{std::istreambuf_iterator<char>(in),{}};
    };
    const auto slot_data=read(paths[2]);
    assert(slot_data.size()==64);
    std::array<std::int16_t,32> slots;
    for (unsigned i=0;i<slots.size();++i)
        slots[i]=static_cast<std::int16_t>(slot_data[2*i]|(unsigned(slot_data[2*i+1])<<8));
    gpu::Painter p; assert(p.init(device,gpu::NearDepth::large));
    gpu::ImageMaterial occluder;
    assert(occluder.upload(p.materials(),device,queue,1,1,std::as_bytes(std::span(green)),false));
    std::array<gpu::ImageMaterial,3> material;
    for (unsigned i=0;i<material.size();++i) {
        const auto indexed=source::tim8(read(paths[3+i])); assert(indexed);
        std::vector<source::Pixel> rgba(indexed->indices.size());
        assert(source::expand(*indexed,{0,255,255},rgba));
        assert(material[i].upload(p.materials(),device,queue,256,256,std::as_bytes(std::span(rgba)),false));
    }
    const Texture field(device,gpu::Painter::color_format,
                        At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopySrc);
    const Texture screen(device,gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
    const Texture field_depth(device,gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
    const auto retained=p.create_material(device,field.view,false); assert(retained);
    gpu::EffectRenderer effects; assert(effects.init(device,queue,gpu::NearDepth::large));
    const hse::Trig trig{nullptr,[](void *,float angle) noexcept -> std::optional<hse::SinCos> {
        return hse::SinCos{std::sin(angle),std::cos(angle)};
    }};
    std::vector<Color> last;
    for (unsigned i=0;i<2;++i) {
        const auto pose=source::pose(read(paths[i]),i?31:22,slots); assert(pose);
        std::vector<hse::Quad> quads(pose->parts.size());
        assert(hse::build(*pose,{},quads,trig));
        const gpu::PlaneTransform author{0,0,1.f/340,0,0,-1.f/200,0.4f};
        std::vector<gpu::Vertex> vertices(6*quads.size());
        std::vector<gpu::Draw> parts;
        for (unsigned j=0;j<quads.size();++j) {
            const unsigned first=j*6;
            const auto &q=quads[j];
            const unsigned image=q.image==3805?0:q.image==3806?1:q.image==3808?2:3;
            assert(image<material.size());
            assert(gpu::project_hse_quad(q,author,{1,1,1,1},std::span<gpu::Vertex,6>(vertices.data()+first,6)));
            parts.push_back({material[image].group(),first,6,gpu::Paint::source_over});
        }
        const gpu::Pass source_pass{field.view,field_depth.view,At1HalLoadOp_Clear,{0,0,0,0}};
        const auto basis=render(device,queue,p,source_pass,field,vertices,parts);
        const auto coverage=std::count_if(basis.begin(),basis.end(),[](Color c){return c[3]!=0;});
        assert(coverage>100 && coverage<width*height/2);

        const wave::Surface surface{width,height,128,0,0,width,height};
        const wave::Wave warp{i?wave::Axis::horizontal_bands:wave::Axis::vertical_bands,1.25,16,12};
        std::array<wave::Strip,128> strips;
        assert(wave::compose(surface,warp,strips));
        const auto first=static_cast<unsigned>(vertices.size());
        vertices.resize(first+6*strips.size());
        const gpu::PlaneTransform display{-1,1,2.f/width,0,0,-2.f/height,0.3f};
        assert(gpu::project_wave(strips,display,{1,1,1,1},std::span(vertices).subspan(first)));
        const std::array<gpu::Draw,1> composite{{{retained,first,6*strips.size(),gpu::Paint::source_over}}};
        const std::array<gpu::ScenePass,2> passes{{{source_pass,parts},
            {{screen.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0}},composite}}};
        const auto out=render_scene(device,queue,p,screen,vertices,passes);
        const auto warped=std::count_if(out.begin(),out.end(),[](Color c){return c[3]!=0;});
        assert(warped>100 && warped<width*height/2 && out!=basis && out!=last);

        namespace author_data=at1::effect_author;
        author_data::Group group;
        group.surfaces={{{0,0,width,height}},{{-340*16,-200*16,680,400}}};
        group.passes.emplace_back(author_data::Clear{1,{}});
        group.passes.emplace_back(author_data::HseDraw{1,std::make_shared<const source::Pose>(*pose),{},400,author_data::Material{},0,{}});
        const std::array<gpu::EffectTarget,2> targets{{
            {screen.view,depth.view,nullptr,width,height,999},
            {field.view,field_depth.view,retained,width,height,999}}};
        const std::array<gpu::EffectImage,3> images{{{3805,material[0].group()},
            {3806,material[1].group()},{3808,material[2].group()}}};
        for (unsigned j=0;j<images.size();++j) {
            auto indexed=source::tim8(read(paths[3+j])); assert(indexed);
            group.images.push_back({images[j].ordinal,std::make_shared<source::IndexedImage>(std::move(*indexed))});
        }
        author_data::SurfaceDraw wave;
        wave.source=1;
        wave.scissor=author_data::Scissor{1,1,width-2,height-2};
        for (const auto &s:strips) {
            const auto point=[](float x,float y,float u,float v) -> author_data::SpriteVertex {
                return {int(std::round(x*16)),int(std::round(y*16)),300,
                    int(std::round(u*16*680)),int(std::round(v*16*400))};
            };
            wave.sprites.push_back({{point(s.x0,s.y0,s.u0,s.v0),point(s.x1,s.y1,s.u1,s.v1)},false});
        }
        group.passes.emplace_back(wave);
        auto prepared=gpu::SceneRenderer::compile(group,targets,images,trig);
        assert(prepared);
        gpu::SceneRenderer resident(device,queue);
        assert(resident.prepare_instances(*prepared,p.materials()));
        const gpu::ScenePass clear{{screen.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0}}, {}};
        const auto from_group=render_scene(device,queue,p,screen,prepared->vertices,std::span(&clear,1),&*prepared);
        const auto compiled_coverage=std::count_if(from_group.begin(),from_group.end(),[](Color c){return c[3]!=0;});
        assert(std::abs(compiled_coverage-warped)<20);
        for (unsigned x=0;x<width;++x) assert(from_group[x][3]==0 && from_group[(height-1)*width+x][3]==0);
        auto wide_targets=targets;
        wide_targets[0].x_scale=.75f;
        auto wide=gpu::SceneRenderer::compile(group,wide_targets,images,trig);
        assert(wide&&resident.prepare_instances(*wide,p.materials()));
        const auto wide_pixels=render_scene(device,queue,p,screen,wide->vertices,std::span(&clear,1),&*wide);
        const auto wide_coverage=std::count_if(wide_pixels.begin(),wide_pixels.end(),[](Color c){return c[3]!=0;});
        assert(wide_coverage>0&&wide_coverage<compiled_coverage);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width/8;++x)
            assert(wide_pixels[y*width+x][3]==0&&wide_pixels[y*width+width-1-x][3]==0);
        const auto draw_effect=[&](source::Opacity opacity) {
            return render_scene(device,queue,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
                [&](At1HalEncoder e) { assert(effects.record(e,group,targets[0],opacity,trig)); });
        };
        const auto owned=draw_effect({0,255,255});
        assert(std::count_if(owned.begin(),owned.end(),[](Color c){return c[3]!=0;})>100);
        // Keep the prepared packet across a cache replacement and a different
        // temporary extent. Neither may retarget it or invalidate its atlas.
        auto retained_work=effects.prepare(group,targets[0],{0,255,255},trig);
        assert(retained_work);
        auto other=group;
        other.surfaces[1].clip.width/=2;
        other.surfaces[1].clip.height/=2;
        for (auto &sprite:std::get<author_data::SurfaceDraw>(other.passes.back()).sprites)
            for (auto &v:sprite.vertices) v.u16/=2,v.v16/=2;
        assert(effects.prepare(other,targets[0],{0,0,0},trig));
        const auto delayed=render_scene(device,queue,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
            [&](At1HalEncoder e) { assert(effects.record(e,*retained_work)); });
        assert(delayed==owned);
        effects.reset();
        assert(effects.init(device,queue,gpu::NearDepth::large));
        const auto refused=render_scene(device,queue,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
            [&](At1HalEncoder e) { assert(!effects.record(e,*retained_work)); });
        assert(std::ranges::all_of(refused,[](Color c){return c[3]==0;}));
        const auto hidden=draw_effect({0,0,0});
        assert(std::ranges::all_of(hidden,[](Color c){return c[3]==0;}));
        assert(draw_effect({0,255,255})==owned);
        std::swap(group.passes.front(),group.passes.back());
        assert(!gpu::SceneRenderer::compile(group,targets,images,trig)); // read before producer

        // Borrow an existing scene's color/depth without clearing either of
        // them. Deliberately draw the occluding geometry before the effect.
        const auto hit=std::find_if(out.begin(),out.end(),[](Color c){return c[3]!=0 && c!=green;});
        assert(hit!=out.end());
        const unsigned index=hit-out.begin(), x=index%width, y=index/width;
        const unsigned cover_first=vertices.size();
        quad(vertices,x,y,x+1,y+1,0.9f);
        const std::array<gpu::Draw,1> cover{{{occluder.group(),cover_first,6,gpu::Paint::solid}}};
        const std::array<gpu::ScenePass,3> layered{{{source_pass,parts},
            {{screen.view,depth.view,At1HalLoadOp_Clear,{0,0,0,0}},cover},
            {{screen.view,depth.view,At1HalLoadOp_Load},composite}}};
        const auto image=render_scene(device,queue,p,screen,vertices,layered);
        assert(image[index]==green);
        for (unsigned j=0;j<image.size();++j) if (j!=index) assert(image[j]==out[j]);

        std::cout<<"retail HSE: parts="<<quads.size()<<" source_coverage="<<coverage
                 <<" wave_coverage="<<warped<<'\n';
        last=out;
    }
    at1HalBindGroupRelease(retained);
}
#include "qhd_motion_bench.inc"
} // namespace

int main(int argc,char **argv) {
    assert(argc==1 || argc==2 || argc==7);
    auto instance=at1HalCreateContext(nullptr); assert(instance);
    At1HalAdapter adapter{};
    auto options=AT1_HAL_ADAPTER_OPTIONS_INIT;
#ifdef _WIN32
    options.backendType=At1HalBackendType_D3D12;
#else
    options.backendType=At1HalBackendType_Vulkan;
#endif
    adapter = at1HalSelectAdapter(instance,&options);
    assert(adapter);
    auto info=AT1_HAL_ADAPTER_INFO_INIT;
    assert(at1HalAdapterGetInfo(adapter,&info)==At1HalStatus_Success && info.backendType==options.backendType);
    std::cout<<"adapter "<<std::string_view(info.device.data,info.device.length)<<" backend="<<info.backendType<<'\n';
    at1HalAdapterInfoFreeMembers(info);
    At1HalDevice device{};
    auto desc=AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    const bool gpu_timestamps=argc==2 && std::string_view(argv[1])=="--bench-qhd-gpu";
    const At1HalFeatureName features[]={At1HalFeatureName_TimestampQuery,
        At1HalFeatureName_TimestampQueryInsideEncoders};
    if (gpu_timestamps) {
        for (const auto f:features) assert(at1HalAdapterHasFeature(adapter,f));
        desc.requiredFeatures=features; desc.requiredFeatureCount=std::size(features);
    }
    std::atomic_uint errors{};
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice*,At1HalErrorType,At1HalStringView v,void *p) {
        ++*static_cast<std::atomic_uint*>(p); std::cerr.write(v.data,v.length)<<'\n';
    };
    device = at1HalOpenDevice(adapter,&desc);
    assert(device);
    auto q=at1HalDeviceGetQueue(device); assert(q);
    if (gpu_timestamps || (argc==2 && std::string_view(argv[1])=="--bench-qhd")) benchmark_qhd_motion(device,q,gpu_timestamps);
    else {
        exercise(device,q);
        authored_motion_slots(device,q);
        ordered_replay_slots(device,q);
        qhd_motion_bank_reuse(device,q);
        if (argc==7) retail_effect(device,q,argv+1);
    }
    at1HalDevicePoll(device,true,nullptr);
    assert(!errors.load());
    at1HalQueueRelease(q); at1HalDeviceRelease(device); at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
    if (argc!=2)
        std::cout<<"Native WGPU: immutable source tickets, 240/120 Hz geometry and occlusion, Off/cut/target/reset controls; ordered texture reuse and both wave orientations\n";
}
