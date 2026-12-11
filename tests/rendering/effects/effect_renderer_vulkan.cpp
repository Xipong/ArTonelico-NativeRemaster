#include "at1/vulkan_effect.hpp"
#include "at1/effect_trig.hpp"
#include "../../vulkan_offscreen.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
#include <latch>
#include <limits>
#include <set>
#include <string_view>
#include <thread>

namespace author = at1::effect_author;
namespace gpu = at1::vulkan_scene;
namespace {
constexpr unsigned side=8;
constexpr std::int64_t tick_ns=ps2::scene_source::nominal_tick_ns;
using Pixel = at1::hse_source::Pixel;
constexpr Pixel red{255,0,0,255},blue{0,0,255,255};
struct Texture {
    At1VkTexture texture{};
    At1VkTexture view{};
    Texture(At1VkDevice d, At1VkTextureFormat format, At1VkTextureUsage usage,unsigned extent=side) {
        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size={extent,extent,1}; desc.format=format; desc.usage=usage;
        texture=at1VkDeviceCreateTexture(d,&desc); assert(texture);
        if (usage&(At1VkTextureUsage_TextureBinding|At1VkTextureUsage_StorageBinding|At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_DepthStencilAttachment)) {
            view=at1VkTextureAddRef(texture); assert(view);
        }
    }
    ~Texture() { at1VkTextureRelease(view); at1VkTextureRelease(texture); }
};

auto group() {
    author::Group g;
    g.surfaces={{{0,0,side,side}},{{0,0,side,side}}};
    auto pixels=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{red}});
    g.images.push_back({7,author::Image::Rgba{pixels},1,false});
    g.passes.emplace_back(author::Clear{1,{}});
    const auto edge=16*static_cast<int>(side);
    const std::array<author::SpriteVertex,4> corners{{{0,0,1,0,0},{edge,0,1,16,0},
        {0,edge,1,0,16},{edge,edge,1,16,16}}};
    g.passes.emplace_back(author::ImageQuad{1,7,corners,{}, {}});
    author::SurfaceDraw composite{};
    composite.source=1;
    composite.sprites.push_back({{{{0,0,1,0,0},{edge,edge,1,edge,edge}}},false});
    g.passes.emplace_back(std::move(composite));
    return g;
}

void read_pixels(At1VkDevice device,const Texture &color,At1VkEncoder encoder,
                 Pixel left=red,Pixel right=red,const Texture *depth=nullptr,std::array<float,2> z={},
                 std::optional<Pixel> last_column={},std::span<const Pixel> exact={}) {
    const auto pixels = vulkan_test::read_attachments<Pixel>(device, encoder, side, side, color.texture,
                                                            depth ? depth->texture : nullptr);
    for (unsigned y=0;y<side;++y) for (unsigned x=0;x<side;++x) {
        const auto i=y*side+x;
        const auto expected=!exact.empty() ? exact[i] :
            (last_column && x==side-1) ? *last_column : x<side/2 ? left : right;
        assert(pixels.color[i]==expected);
        if (depth) assert(pixels.depth[i]==z[x>=side/2]);
    }
}

void exercise_effect_chart_change(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget full{color.view,depth.view,nullptr,side,side,255};
    auto narrowed=full;narrowed.x_scale=0.5f;

    auto source=group();source.owner=150;source.lifetime=2;source.generation=11;
    source.visual_epoch=3;source.time_ns=0;
    const auto first=renderer.prepare(source,full,{});assert(first);
    source.time_ns=tick_ns;
    source.images.front().pixels=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{blue}});
    ++source.images.front().generation;
    const auto second=renderer.prepare(source,narrowed,{});assert(second);
    const auto verify=[&](const gpu::EffectRenderer::Recording &recording,const gpu::EffectTarget &chart,
                          std::int64_t time,Pixel expected_color,unsigned margin) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(encoder,recording,time,chart));
        std::array<Pixel,side*side> expected;expected.fill({0,0,0,255});
        for(unsigned y=0;y<side;++y)for(unsigned x=margin;x<side-margin;++x)
            expected[y*side+x]=expected_color;
        read_pixels(device,color,encoder,{}, {},nullptr,{}, {},expected);
        at1VkEncoderRelease(encoder);
    };
    verify(*second,narrowed,tick_ns/2,red,2);
    verify(*second,narrowed,tick_ns,blue,2);
    verify(*first,full,0,red,0);
    const auto encoder=at1VkBeginEncoding(device);assert(encoder);
    const char *invariant{};
    assert(!renderer.record_at(encoder,*first,0,narrowed,{},{},&invariant));
    assert(invariant && std::string_view(invariant)=="Sampled effect chart differs from its publication");
    at1VkEncoderRelease(encoder);
}

void exercise_image_ordinals(At1VkDevice device) {
    gpu::Painter painter;assert(painter.init(device,gpu::NearDepth::large));
    gpu::TextureResourceManager resources(painter.materials(),device);
    gpu::SceneRenderer renderer(device);
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    const auto tex=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{red}});
    const auto wider=std::make_shared<author::RgbaImage>(author::RgbaImage{2,1,{blue,red}});
    const std::array<author::Image,2> pair{{{0,author::Image::Rgba{tex},1,false},{1,author::Image::Rgba{wider},1,false}}};
    std::array<std::shared_ptr<gpu::ImageMaterial>,2> materials;
    assert(resources.acquire(pair,{},materials));
    for(bool shuffled:{false,true}) {
        author::Group group;group.surfaces.push_back({{0,0,side,side}});
        std::array<gpu::EffectImage,256> prepared;
        for(unsigned i=0;i<256;++i) {
            const unsigned j=shuffled?(i*53u)%256u:i;
            group.images.push_back({static_cast<std::uint16_t>(j*257u),author::Image::Rgba{j==255?wider:tex},1,false});
            prepared[i]={static_cast<std::uint16_t>(j*257u),materials[j==255]->group()};
        }
        group.passes.emplace_back(author::Clear{});
        for(unsigned half=0;half<2;++half) {
            const int l=16*side*half/2,r=16*side*(half+1)/2;
            const std::array<author::SpriteVertex,4> corners{{{l,0,1,0,0},{r,0,1,16,0},
                {l,16*side,1,0,16},{r,16*side,1,16,16}}};
            group.passes.emplace_back(author::ImageQuad{0,static_cast<std::uint16_t>(half?0:65535),corners,{},{}});
        }
        std::array<std::size_t,2> indices{};
        auto plan=gpu::SceneRenderer::compile_direct(group,std::span(&target,1),prepared,indices);assert(plan);
        assert(renderer.prepare_instances(*plan,painter.materials()));
        const auto size=plan->vertices.size()*sizeof(gpu::Vertex);
        auto bd=AT1_VK_BUFFER_DESCRIPTOR_INIT;bd.size=size;bd.usage=At1VkBufferUsage_Vertex;bd.memory=At1VkMemory_Upload;
        const auto vertices=at1VkDeviceCreateBuffer(device,&bd);assert(vertices);
        std::memcpy(at1VkBufferHostPointer(vertices),plan->vertices.data(),size);at1VkBufferFlush(vertices,0,bd.size);
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(plan->record(painter,encoder,vertices));
        read_pixels(device,color,encoder,blue,red);
        at1VkEncoderRelease(encoder);at1VkBufferRelease(vertices);
        auto missing=group;
        std::get<author::ImageQuad>(missing.passes.back()).image=65534;
        assert(!gpu::SceneRenderer::compile_direct(missing,std::span(&target,1),prepared,indices));
        auto duplicate=group;duplicate.images.back().ordinal=duplicate.images.front().ordinal;
        assert(!gpu::SceneRenderer::compile_direct(duplicate,std::span(&target,1),prepared,indices));
    }
}

void exercise_world_aperture(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,gpu::NearDepth::large));
    gpu::Painter clear;
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const auto tex=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{red}});
    constexpr Pixel black{0,0,0,255};
    for (const auto scale:{1.f,.75f}) for (const bool explicit_clip:{false,true}) {
        author::Group g;
        g.surfaces.push_back({{0,0,side,side}});
        g.images.push_back({7,author::Image::Rgba{tex},1,false});

        constexpr int lo=16*side/2, hi=16*(side+2), bottom=16*side;
        const std::array<author::SpriteVertex,4> corners{{{lo,0,1,0,0},{hi,0,1,16,0},
            {lo,bottom,1,0,16},{hi,bottom,1,16,16}}};
        // A scene-space rectangle follows the projection; an absent rectangle
        // means the physical attachment. Do not widen explicit UI scissors.
        g.passes.emplace_back(author::ImageQuad{0,7,corners,{},
            explicit_clip ? std::optional{author::Scissor{0,0,side-1,side-1}} : std::nullopt});
        const auto encoder=at1VkBeginEncoding(device); assert(encoder);
        assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record(encoder,g,{color.view,depth.view,nullptr,side,side,0xffffu,scale},{}));
        read_pixels(device,color,encoder,black,red,nullptr,{},(explicit_clip && scale<1) ? black : red);
        at1VkEncoderRelease(encoder);
    }
}

void exercise(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,gpu::NearDepth::large));

    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,0xffffu};
    const auto source=group();
    const auto work=renderer.prepare(source,target,{});
    assert(work);
    assert(!renderer.init(nullptr,gpu::NearDepth::large));
    assert(renderer.init(device,gpu::NearDepth::large));

    const auto next=renderer.prepare(source,target,{});
    assert(next);
    auto direct=source;
    direct.surfaces.resize(1);
    auto quad=std::get<author::ImageQuad>(source.passes[1]);
    quad.target=0;
    direct.passes={quad};
    const auto gap=renderer.prepare(direct,target,{});
    assert(gap);
    const auto after_gap=renderer.prepare(source,target,{});
    assert(after_gap);
    const auto encoder=at1VkBeginEncoding(device); assert(encoder);
    assert(renderer.record(encoder,*work)); // acquired before reconfirming the owner
    assert(renderer.record(encoder,*gap));
    assert(renderer.record(encoder,*after_gap));
    read_pixels(device,color,encoder);
    at1VkEncoderRelease(encoder);

    const auto fresh=at1VkBeginEncoding(device); assert(fresh);
    assert(renderer.init(device,gpu::NearDepth::small));
    assert(!renderer.record(fresh,*work));
    const auto changed=renderer.prepare(source,target,{});
    assert(changed);
    renderer.reset();
    assert(renderer.init(device,gpu::NearDepth::small));
    assert(!renderer.record(fresh,*changed));
    at1VkEncoderRelease(fresh);
}

void exercise_internal_coverage_snapshot(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};

    auto source=group();
    source.surfaces.push_back(source.surfaces.front());
    auto compose=std::get<author::SurfaceDraw>(source.passes.back());
    auto finish=compose;
    source.passes.pop_back();
    source.passes.emplace_back(author::Clear{2,{0,0,64,255},true});
    compose.target=2;
    compose.material.blend=author::Material::Blend::coverage_source_over_rgb;
    compose.material.tint={0,1,0,0.5f};
    // The first attempted quad clips away; the two visible, overlapping
    // quads still need separate copies to accumulate over the blue base.
    auto clipped=compose;
    clipped.scissor=author::Scissor{1,0,side-1,side-1};
    for (auto &v:clipped.sprites.front().vertices) v.x16-=3*16*side;
    source.passes.emplace_back(std::move(clipped));
    compose.sprites.push_back(compose.sprites.front());
    source.passes.emplace_back(std::move(compose));
    finish.source=2;
    source.passes.emplace_back(std::move(finish));

    const auto first=renderer.prepare(source,target,{0,255,255});
    assert(first);

    const auto warm=renderer.prepare(source,target,{0,255,255});
    assert(warm); // internal snapshot uses its owning surface binding
    const auto encoder=at1VkBeginEncoding(device); assert(encoder);
    assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{}},nullptr,0,{}));
    assert(renderer.record(encoder,*warm));
    const Pixel expected{0,191,16,255};
    read_pixels(device,color,encoder,expected,expected);

    std::cout<<"overlapping coverage samples preserve expected RGBA pixels"<<std::endl;

    at1VkEncoderRelease(encoder);
}

void exercise_typed_material(At1VkDevice device) {
    constexpr Pixel black{0,0,0,255};
    using Material = author::Material;
    using enum Material::AlphaCompare;
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};

    auto source=group();
    auto behind=std::get<author::ImageQuad>(source.passes[1]);
    behind.target=0;
    const auto surface=std::get<author::SurfaceDraw>(source.passes[2]);
    source.passes.resize(1); // retain the offscreen clear
    const auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->indices.resize(atlas->width*atlas->height,1);
    atlas->palette[1]=0x7fff;
    source.images.push_back({8,author::Image::Indexed{atlas}});
    constexpr Pixel indexed_red{248,0,0,255};
    const auto hse=[&](int x,std::uint16_t width,int z,Material material) {
        auto pose=std::make_shared<at1::hse_source::Pose>();
        author::HseDraw draw{1,pose,{{0,-8}},z,material,0,{}};
        pose->parts.push_back({.image=8,.width=width,.height=side,.x=static_cast<std::int16_t>(128+x),
            .y=128,.x_scale=4096,.y_scale=4096});
        source.passes.emplace_back(std::move(draw));
    };
    hse(0,side/2,100,{{0.5f,0,0,0.5f},Material::Blend::source_over,{equal,128},true});
    hse(side/2,side/2,100,{{0.5f,0,0,0.5f},Material::Blend::source_over,{equal,129},true});
    hse(0,side,50,{{0,1,0,1}}); // the accepted left half must already have written depth
    source.passes.emplace_back(surface);
    source.passes.emplace_back(behind); // lower z than the composite; draws only where the composite discarded
    auto &composite=std::get<author::SurfaceDraw>(source.passes[4]);
    for (auto &v:composite.sprites[0].vertices) v.z=80;
    composite.material={{1,0.5f,1,1},Material::Blend::additive,{greater_equal,128},true};

    const auto run=[&](Pixel left,Pixel right) {
        const auto work=renderer.prepare(source,target,{0,255,255});
        assert(work);
        const auto retained=renderer.prepare(source,target,{0,255,255});
        assert(retained);
        assert(!work->scene_local_at(0));
        const auto encoder=at1VkBeginEncoding(device); assert(encoder);
        assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{0,0,32/255.,1}},nullptr,0,{}));
        assert(renderer.record(encoder,*work));
        read_pixels(device,color,encoder,left,right);
        at1VkEncoderRelease(encoder);
    };
    run({62,0,32,255},{0,124,32,255}); // tint, alpha test, additive RGB, and depth writes
    composite.material.alpha.compare=greater;
    run(red,{0,124,32,255}); // left now fails alpha and cannot block the red draw behind it

    for (const auto malformed:{author::Scissor{5,0,4,7},author::Scissor{0,5,7,4}}) {
        composite.scissor=malformed;
        assert(!renderer.prepare(source,target,{0,255,255}));
    }
    composite.scissor=author::Scissor{side,0,side+1,side-1}; // valid, entirely outside the target
    run(red,red);
    composite.scissor.reset();

    composite.material.tint[0]=std::numeric_limits<float>::quiet_NaN();
    assert(!renderer.prepare(source,target,{0,255,255}));
    composite.material.tint[0]=1;
    auto &hse_material=std::get<author::HseDraw>(source.passes[1]).material;
    hse_material.blend=static_cast<Material::Blend>(255);
    assert(!renderer.prepare(source,target,{0,255,255}));
    hse_material.blend=Material::Blend::source_over;
    hse_material.alpha.compare=static_cast<Material::AlphaCompare>(255);
    assert(!renderer.prepare(source,target,{0,255,255}));

    // Every output uses the same immutable unit mesh. The independent
    // expected mask comes from authored translation at the requested time.
    author::Group resident;
    resident.owner=0x1234;resident.lifetime=7;resident.generation=11;
    resident.visual_epoch=1;resident.time_ns=0;
    resident.surfaces.push_back({{0,0,side,side}});
    resident.images.push_back({8,author::Image::Indexed{atlas},1});
    auto pose=std::make_shared<at1::hse_source::Pose>();
    author::HseDraw moving{0,pose,{{-64,-8}},100,{{1,0,0,1}},0,{}};
    pose->parts.push_back({.offset=28,.image=8,.width=side/2,.height=side,
        .x=128,.y=128,.x_scale=4096,.y_scale=4096});
    resident.passes.emplace_back(moving);
    auto first_group=std::make_shared<const author::Group>(resident);
    const auto *passes=first_group->passes.data();
    const auto left=renderer.prepare_owned(first_group,target,{0,255,255});assert(left);
    assert(left->authored_group()==first_group);
    first_group.reset();
    assert(left->authored_group()->passes.data()==passes);
    std::get<author::HseDraw>(resident.passes.front()).transform.origin.x16=64;
    resident.time_ns=tick_ns/2;
    bool rejected=false;
    assert(!renderer.admit_owned(std::make_shared<const author::Group>(resident),target,{0,255,255},{},
        [](void *checked,std::shared_ptr<const gpu::EffectRenderer::Recording>) {
            *static_cast<bool *>(checked)=true;
            return false;
        },&rejected));
    assert(rejected); // Available resources alone do not authorize a new endpoint.
    auto next_epoch=resident;
    ++next_epoch.visual_epoch;
    bool threw=false;
    try {
        renderer.admit_owned(std::make_shared<const author::Group>(next_epoch),target,{0,255,255},{},
            [](void *,std::shared_ptr<const gpu::EffectRenderer::Recording>)->bool { throw std::bad_alloc(); },nullptr);
    } catch(const std::bad_alloc &) { threw=true; }
    assert(threw); // A fallible append also cannot replace the old epoch/history.
    resident.time_ns=tick_ns;
    std::shared_ptr<const gpu::EffectRenderer::Recording> right;
    assert(renderer.admit_owned(std::make_shared<const author::Group>(resident),target,{0,255,255},{},
        [](void *dst,std::shared_ptr<const gpu::EffectRenderer::Recording> work) {
            *static_cast<std::shared_ptr<const gpu::EffectRenderer::Recording> *>(dst)=std::move(work);
            return true;
        },&right));
    assert(right);
    assert(right->scene_local_at(tick_ns));
    assert(right->same_scene_sample(tick_ns+1,*right,tick_ns));
    assert(!right->same_scene_sample(tick_ns/2,*right,tick_ns/4));
    assert(!right->same_scene_sample(tick_ns,*left,0));
    const Texture sampled_color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture sampled_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget sampled{sampled_color.view,sampled_depth.view,nullptr,side,side,255};
    for(unsigned step=0;step<=4;++step) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{sampled.color,sampled.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(encoder,*right,step*tick_ns/4,sampled));
        std::array<Pixel,side*side> expected;
        const int first=-4+int(step)*2;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x)
            expected[y*side+x]=int(x)>=first && int(x)<first+4 ? indexed_red : black;
        read_pixels(device,sampled_color,encoder,indexed_red,indexed_red,nullptr,{}, {},expected);
        at1VkEncoderRelease(encoder);
    }

    const auto unchanged=renderer.prepare(resident,target,{0,255,255});assert(unchanged);
    resident.generation=12;
    resident.time_ns=2*tick_ns;
    const auto reused=renderer.prepare(resident,target,{0,255,255});assert(reused);

    // A 90-degree world billboard uses its authored source charts at both
    // endpoints and moves through the independently expected screen rows.
    author::ImageQuad projected{0,8,{},{{1,0,0,1}}, {}};
    projected.source.emplace(author::ImageQuad::Source{});auto &world=*projected.source;
    world.x={4,0,-4,0};world.y={4,2,0,0};world.uv16={0,0,64,128};world.billboard=true;
    for(unsigned i=0;i<4;++i)world.model[i][i]=world.view[i][i]=world.projection[i][i]=1;
    world.projection[3][2]=100;
    world.authored_clip=world.projection;
    resident.passes={projected};
    resident.time_ns=3*tick_ns;
    const auto billboard_left=renderer.prepare(resident,target,{0,255,255});assert(billboard_left);
    world.model[3][1]=4;
    (*world.authored_clip)[3][1]=4;
    resident.passes={projected};
    resident.time_ns=4*tick_ns;
    const auto billboard_right=renderer.prepare(resident,target,{0,255,255});assert(billboard_right);
    std::array<Pixel,side*side> expected;
    for(unsigned step=0;step<=4;++step) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{sampled.color,sampled.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(encoder,*billboard_right,3*tick_ns+step*tick_ns/4,sampled));
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x)
            expected[y*side+x]=y>=2+step && y<6+step ? indexed_red : black;
        read_pixels(device,sampled_color,encoder,indexed_red,indexed_red,nullptr,{}, {},expected);
        at1VkEncoderRelease(encoder);
    }

    author::Group waving;waving.owner=0xfeed;waving.lifetime=7;waving.generation=13;
    waving.visual_epoch=1;waving.time_ns=0;
    waving.surfaces={{{0,0,side,side}},{{0,0,256,256}}};
    waving.passes.emplace_back(author::Clear{1,{128,0,0,128}});
    author::SurfaceDraw wave;wave.source=1;wave.resident.emplace(author::SurfaceDraw::Source{});
    auto &parameters=*wave.resident;parameters.horizontal=true;
    parameters.box={2,0,4,8};parameters.wave={-.5f,.001f,8,8};
    for(unsigned i=0;i<4;++i)parameters.transform.model[i][i]=parameters.transform.view[i][i]=parameters.transform.projection[i][i]=1;
    parameters.transform.projection[3][2]=100;
    waving.passes.emplace_back(wave);
    const auto wave_left=renderer.prepare(waving,target,{0,255,255});assert(wave_left);
    std::get<author::SurfaceDraw>(waving.passes.back()).resident->wave[0]=.5f;
    waving.time_ns=tick_ns;
    const auto wave_right=renderer.prepare(waving,target,{0,255,255});assert(wave_right);
    std::set<std::array<Pixel,side*side>> unique;
    for(unsigned step=0;step<=4;++step) {
        const auto sample_encoder=at1VkBeginEncoding(device);assert(sample_encoder);
        assert(clear.encode(sample_encoder,{sampled.color,sampled.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(sample_encoder,*wave_right,step*tick_ns/4,sampled));

        std::uint32_t fcr{};
        const auto word=[](float value){return std::bit_cast<std::uint32_t>(value);};
        for(unsigned y=0;y<side;++y) {
            const auto angle=ps2::fp::ee::add(fcr,word(-.5f+step*.25f),
                ps2::fp::ee::mul(fcr,word(float(int(y)-128)),word(.001f)));
            const auto offset=std::bit_cast<float>(ps2::fp::ee::mul(fcr,word(8.f),word(std::sin(std::bit_cast<float>(angle)))));
            const int first=2+int(offset);
            for(unsigned x=0;x<side;++x)expected[y*side+x]=int(x)>=first && int(x)<first+4 ? red : black;
        }
        unique.insert(expected);
        read_pixels(device,sampled_color,sample_encoder,red,red,nullptr,{}, {},expected);
        at1VkEncoderRelease(sample_encoder);
    }
    assert(unique.size()==5);
    const auto held_wave=renderer.prepare(waving,target,{0,255,255});assert(held_wave);

    // Keep the exact source chart while only the wave phase changes.
    ++waving.owner;
    waving.time_ns=0;
    auto &fixed=*std::get<author::SurfaceDraw>(waving.passes.back()).resident;
    fixed.transform.authored_clip=fixed.transform.projection;
    auto &shift=(*fixed.transform.authored_clip)[3][0];
    shift=std::numeric_limits<float>::quiet_NaN();
    assert(!renderer.prepare(waving,target,{0,255,255}));
    shift=2;
    fixed.wave[2]=0;
    assert(renderer.prepare(waving,target,{0,255,255}));
    waving.time_ns=tick_ns;
    fixed.wave[0]=1.f;
    const auto shifted=renderer.prepare(waving,target,{0,255,255});
    assert(shifted);
    for(const auto time:{tick_ns/2,tick_ns}) {
        const auto encoder=at1VkBeginEncoding(device);
        assert(encoder);
        assert(clear.encode(encoder,{sampled.color,sampled.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(encoder,*shifted,time,sampled));
        read_pixels(device,sampled_color,encoder,black,red);
        at1VkEncoderRelease(encoder);
    }
    std::cout<<"resident HSE/wave: five sampled poses match independent pixel masks\n";
}

void exercise_sprite_publication(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    constexpr Pixel black{0,0,0,255},indexed_red{248,0,0,255},indexed_green{0,248,0,255};
    const auto usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    const Texture original_color(device,gpu::Painter::color_format,usage);
    const Texture original_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const Texture current_color(device,gpu::Painter::color_format,usage);
    const Texture current_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const Texture sample_color(device,gpu::Painter::color_format,usage);
    const Texture sample_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget original{original_color.view,original_depth.view,nullptr,side,side,255};
    const gpu::EffectTarget current{current_color.view,current_depth.view,nullptr,side,side,255};
    const gpu::EffectTarget sample{sample_color.view,sample_depth.view,nullptr,side,side,255};
    author::Group source;
    source.owner=0xcafe;source.lifetime=71;source.generation=1;
    source.visual_epoch=1;source.time_ns=0;
    source.surfaces.push_back({{0,0,side,side}});
    const auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->indices.resize(atlas->width*atlas->height,1);
    atlas->palette[1]=0x7fff;
    source.images.push_back({8,author::Image::Indexed{atlas},1});
    auto pose=std::make_shared<at1::hse_source::Pose>();
    for (unsigned part=0;part<127;++part)
        pose->parts.push_back({.offset=28+part*28,.image=8,.width=1,.height=side,
            .x=128,.y=128,.x_scale=4096,.y_scale=4096});
    for (unsigned author=0;author<6;++author) {
        const std::array<float,4> tint=author%2 ? std::array{0.f,1.f,0.f,1.f} : std::array{1.f,0.f,0.f,1.f};
        source.passes.emplace_back(author::HseDraw{0,pose,{{int(author)*16,-8}},100,{tint},0,{}});
    }
    const auto prepare=[&] {
        auto result=renderer.prepare(source,original,{0,255,255});
        return result;
    };
    const auto begin=[&](gpu::EffectTarget target) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{target.color,target.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        return encoder;
    };
    const auto expected=[=](unsigned first) {
        std::array<Pixel,side*side> pixels;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x)
            pixels[y*side+x]=x>=first && x<first+6 ? ((x-first)%2 ? indexed_green : indexed_red) : black;
        return pixels;
    };
    // More than one uniform page of independently identified sprites. Keep
    // their commands unsubmitted while subsequent originals and samples
    // append new parameters; no published range may be overwritten.
    const auto left=prepare();assert(left);
    const auto old_encoder=begin(original);
    assert(renderer.record(old_encoder,*left));
    for (auto &pass:source.passes) std::get<author::HseDraw>(pass).transform.origin.x16+=32;
    source.time_ns=tick_ns;
    const auto right=prepare();assert(right);
    const auto new_encoder=begin(current);
    assert(renderer.record_at(new_encoder,*right,tick_ns,current));
    const auto sample_encoder=begin(sample);
    assert(renderer.record_at(sample_encoder,*right,tick_ns/2,sample));
    // Cancel a repeated phase, then retry it against a different output.
    // Its immutable pose must survive both cancellation and later originals.
    const auto canceled=begin(sample);
    assert(renderer.record_at(canceled,*right,tick_ns/2,sample));
    at1VkEncoderRelease(canceled);
    const auto retry_encoder=begin(current);
    assert(renderer.record_at(retry_encoder,*right,tick_ns/2,current));
    assert(prepare());

    ++source.lifetime;
    source.time_ns=2*tick_ns;
    const auto recovered=prepare();assert(recovered);
    const auto recovered_encoder=begin(original);
    assert(renderer.record(recovered_encoder,*recovered));
    renderer.reset(); // recorded commands retain the exact ranges after reset

    read_pixels(device,original_color,old_encoder,{}, {},nullptr,{}, {},expected(0));
    read_pixels(device,current_color,new_encoder,{}, {},nullptr,{}, {},expected(2));
    read_pixels(device,sample_color,sample_encoder,{}, {},nullptr,{}, {},expected(1));
    read_pixels(device,current_color,retry_encoder,{}, {},nullptr,{}, {},expected(1));
    read_pixels(device,original_color,recovered_encoder,{}, {},nullptr,{}, {},expected(2));
    for (const auto encoder:{old_encoder,new_encoder,sample_encoder,retry_encoder,recovered_encoder}) at1VkEncoderRelease(encoder);
    std::cout<<"PASS retained sprite pixels across sampling, cancellation and reset\n";
}

void exercise_sprite_identity(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    constexpr Pixel black{0,0,0,255},indexed_red{248,0,0,255},indexed_green{0,248,0,255},indexed_blue{0,0,248,255};
    constexpr auto birth=10*tick_ns;
    author::Group source;
    source.owner=0xf00d;source.lifetime=73;source.generation=1;
    source.visual_epoch=1;source.time_ns=birth;
    source.surfaces.push_back({{0,0,side,side}});
    auto red_atlas=std::make_shared<at1::hse_source::IndexedImage>();
    red_atlas->indices.resize(red_atlas->width*red_atlas->height,1);red_atlas->palette[1]=0x001f;
    auto green_atlas=std::make_shared<at1::hse_source::IndexedImage>(*red_atlas);green_atlas->palette[1]=0x03e0;
    source.images={{8,author::Image::Indexed{red_atlas},1},{9,author::Image::Indexed{green_atlas},1}};
    const auto left_pose=std::make_shared<at1::hse_source::Pose>();
    left_pose->parts={{.offset=84,.image=8,.width=2,.height=side,.x=128,.y=128,.x_scale=4096,.y_scale=4096},
                      {.offset=28,.image=9,.width=2,.height=side,.x=132,.y=128,.x_scale=4096,.y_scale=4096}};
    source.passes.emplace_back(author::HseDraw{0,left_pose,{{0,-8}},100,{},0,{}});
    const auto prepare=[&](const std::shared_ptr<const at1::hse_source::Pose> &pose,unsigned tick) {
        std::get<author::HseDraw>(source.passes.front()).pose=pose;
        source.time_ns=birth+tick*tick_ns;
        return renderer.prepare(source,target,{0,255,255});
    };
    struct Part { unsigned first; Pixel color; };
    const auto verify=[&](const gpu::EffectRenderer::Recording &recording,std::int64_t time,
                         std::initializer_list<Part> parts) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{target.color,target.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(renderer.record_at(encoder,recording,time,target));
        std::array<Pixel,side*side> expected;expected.fill(black);
        for(const auto part:parts)for(unsigned y=0;y<side;++y)
            for(unsigned x=part.first;x<std::min(part.first+2,side);++x)expected[y*side+x]=part.color;
        read_pixels(device,color,encoder,{}, {},nullptr,{}, {},expected);
        at1VkEncoderRelease(encoder);
    };
    const auto left=prepare(left_pose,0);assert(left);
    verify(*left,birth-1,{}); // no part exists before its authored birth
    verify(*left,birth,{{0,indexed_red},{4,indexed_green}});
    const auto active_key=left->content_key();
    verify(*left,birth-1,{});
    assert(left->content_key()!=active_key);
    verify(*left,birth,{{0,indexed_red},{4,indexed_green}});
    assert(left->content_key()==active_key);

    auto right_pose=std::make_shared<at1::hse_source::Pose>(*left_pose);
    right_pose->parts[0].x+=2;right_pose->parts[1].x-=2;
    std::ranges::reverse(right_pose->parts);
    const auto right=prepare(right_pose,1);assert(right);
    // Part offsets own the numeric channels; the old resource plan still
    // supplies its exact material and draw order before the event boundary.
    verify(*right,birth+tick_ns/2,{{1,indexed_red},{3,indexed_green}});
    verify(*right,birth+tick_ns,{{2,indexed_green},{2,indexed_red}});

    auto missing=std::make_shared<at1::hse_source::Pose>(*right_pose);
    missing->parts.erase(missing->parts.begin());missing->parts.front().x=132;
    const auto partial=prepare(missing,2);assert(partial);
    verify(*partial,birth+tick_ns+tick_ns/2,{{2,indexed_green},{3,indexed_red}});
    verify(*partial,birth+2*tick_ns,{{4,indexed_red}});

    auto added=std::make_shared<at1::hse_source::Pose>(*missing);
    auto fresh=left_pose->parts.back();fresh.offset=56;fresh.x=128;added->parts.push_back(fresh);
    const auto born=prepare(added,3);assert(born);
    verify(*born,birth+2*tick_ns+tick_ns/2,{{4,indexed_red}});
    verify(*born,birth+3*tick_ns,{{4,indexed_red},{0,indexed_green}});

    auto blue_atlas=std::make_shared<at1::hse_source::IndexedImage>(*red_atlas);blue_atlas->palette[1]=0x7c00;
    source.images.front()={8,author::Image::Indexed{blue_atlas},2};
    const auto recolored=prepare(added,4);assert(recolored);
    verify(*recolored,birth+3*tick_ns+tick_ns/2,{{4,indexed_red},{0,indexed_green}});
    verify(*recolored,birth+4*tick_ns,{{4,indexed_blue},{0,indexed_green}});

    const auto retired=prepare(missing,5);assert(retired);
    added->parts.back().x=134;
    const auto reborn=prepare(added,6);assert(reborn);
    // Reusing a part offset after a gap does not pull the old part toward
    // its next birth. Both prior numeric intervals remain renderable.
    verify(*reborn,birth+4*tick_ns+tick_ns/2,{{4,indexed_blue},{0,indexed_green}});
    verify(*reborn,birth+5*tick_ns+tick_ns/2,{{4,indexed_blue}});
    verify(*reborn,birth+6*tick_ns,{{4,indexed_blue},{6,indexed_green}});
    verify(*left,birth,{{0,indexed_red},{4,indexed_green}}); // immutable old resource lease

    auto duplicate=std::make_shared<at1::hse_source::Pose>(*added);
    duplicate->parts.back().offset=duplicate->parts.front().offset;
    assert(!prepare(duplicate,6)); // an authored identity names one owner
    verify(*reborn,birth+6*tick_ns,{{4,indexed_blue},{6,indexed_green}});

    author::Group projected;
    projected.owner=0xf01d;projected.lifetime=73;projected.generation=1;projected.visual_epoch=2;
    projected.surfaces.push_back({{0,0,side,side}});
    projected.images={{8,author::Image::Indexed{red_atlas},1},{9,author::Image::Indexed{green_atlas},1}};
    const auto part=[&](unsigned image,unsigned offset,float first) {
        author::ImageQuad draw;draw.image=image;
        draw.motion_part=(0x485345ull<<32)|offset;draw.motion_lifetime=17;
        auto &state=draw.source.emplace(author::ImageQuad::Source{});state.x={first+1,1,0,0};state.y={4,0,4,0};state.uv16={0,0,32,128};
        for(unsigned i=0;i<4;++i)state.model[i][i]=state.view[i][i]=state.projection[i][i]=1;
        state.projection[3][2]=100;state.authored_clip=state.projection;
        return draw;
    };
    auto projected_red=part(8,84,0),projected_green=part(9,28,4);
    projected.passes={projected_red,projected_green};projected.time_ns=0;
    const auto projected_start=renderer.prepare(projected,target,{0,255,255});assert(projected_start);
    // One-shot passes have no right to publish a new timeline, even if a
    // local HSE part and owner happen to match a live actor.
    auto overlay=projected;
    overlay.visual_epoch=0;
    overlay.time_ns=-1;
    overlay.passes={part(8,84,6)};
    const auto one_shot=renderer.prepare(overlay,target,{0,255,255});
    assert(one_shot && one_shot->same_scene_sample(0,*one_shot,tick_ns));
    verify(*one_shot,0,{{6,indexed_red}});
    overlay.visual_epoch=projected.visual_epoch;
    overlay.generation=0;
    overlay.time_ns=tick_ns/2;
    assert(renderer.prepare(overlay,target,{0,255,255}));
    projected_red.source->model[3][0]=2;(*projected_red.source->authored_clip)[3][0]=2;
    projected_green.source->model[3][0]=-2;(*projected_green.source->authored_clip)[3][0]=-2;
    projected.passes={projected_green,projected_red};projected.time_ns=tick_ns;
    const auto projected_move=renderer.prepare(projected,target,{0,255,255});assert(projected_move);
    verify(*projected_move,tick_ns/2,{{1,indexed_red},{3,indexed_green}});
    verify(*one_shot,tick_ns,{{6,indexed_red}});
    projected_red.source->model[3][0]=4;(*projected_red.source->authored_clip)[3][0]=4;
    projected.passes={projected_red};projected.time_ns=2*tick_ns;
    const auto projected_cut=renderer.prepare(projected,target,{0,255,255});assert(projected_cut);
    verify(*projected_cut,tick_ns+tick_ns/2,{{2,indexed_green},{3,indexed_red}});
    verify(*projected_cut,2*tick_ns,{{4,indexed_red}});
    projected_red.motion_lifetime=18;
    projected_red.source->model[3][0]=6;(*projected_red.source->authored_clip)[3][0]=6;
    projected.passes={projected_red};projected.time_ns=3*tick_ns;
    const auto projected_reset=renderer.prepare(projected,target,{0,255,255});assert(projected_reset);
    verify(*projected_reset,2*tick_ns+tick_ns/2,{{4,indexed_red}});
    verify(*projected_reset,3*tick_ns,{{6,indexed_red}});
    // A layered effect can display the same HSE record several times.
    // Motion follows its layer, while overlap follows the current pass order.
    ++projected.owner;
    projected_red=part(8,84,0);
    projected_green=part(9,84,4);
    projected_red.source->motion_layer=1;
    projected_green.source->motion_layer=2;
    projected.passes={projected_red,projected_green};
    projected.time_ns=0;
    const auto layered=renderer.prepare(projected,target,{0,255,255});
    assert(layered);
    projected_red.source->model[3][0]=2;
    (*projected_red.source->authored_clip)[3][0]=2;
    projected_green.source->model[3][0]=-2;
    (*projected_green.source->authored_clip)[3][0]=-2;
    projected.passes={projected_green,projected_red};
    projected.time_ns=tick_ns;
    const auto overlap=renderer.prepare(projected,target,{0,255,255});
    assert(overlap);
    verify(*overlap,tick_ns/2,{{1,indexed_red},{3,indexed_green}});
    verify(*overlap,tick_ns,{{2,indexed_green},{2,indexed_red}});
    projected.passes={projected_red,projected_red};
    assert(!renderer.prepare(projected,target,{0,255,255}));

    // Eight layers of 16 parts and a middle pose exceed 128 physical
    // quads but remain just nine authored draws.
    projected.passes.clear();
    for(unsigned layer=1;layer<=9;++layer) {
        for(unsigned i=0;i<16;++i) {
            auto quad=part(8,12+i*28,0);
            quad.source->motion_layer=layer;
            projected.passes.emplace_back(std::move(quad));
        }
    }
    projected.time_ns=2*tick_ns;
    assert(renderer.prepare(projected,target,{0,255,255}));
    for(auto &pass:projected.passes)std::get<author::ImageQuad>(pass).source->motion_layer=0;
    assert(!projected.valid_pass_count());
    std::cout<<"sprite owner events: exact birth, retirement, reordering and atlas activation pixels\n";
}

void exercise_arbitrary_output(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    constexpr Pixel black{0,0,0,255},indexed_red{248,0,0,255};
    auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->indices.resize(atlas->width*atlas->height,1);atlas->palette[1]=0x001f;
    auto pose=std::make_shared<at1::hse_source::Pose>();
    pose->parts.push_back({.offset=28,.image=8,.width=2,.height=side,.x=128,.y=128,.x_scale=4096,.y_scale=4096});
    unsigned outputs=0;
    for(const unsigned hz:{70,117,170}) {
        author::Group source;
        source.owner=hz;source.lifetime=1;source.generation=1;source.visual_epoch=hz;
        source.surfaces.push_back({{0,0,side,side}});
        source.images.push_back({8,author::Image::Indexed{atlas},1});
        source.passes.emplace_back(author::HseDraw{0,pose,{{0,-8}},100,{},0,{}});
        unsigned tick=0;
        std::unique_ptr<gpu::EffectRenderer::Recording> latest;
        const auto publish=[&] {
            source.time_ns=tick*1'000'000'000ll/60;
            // Exactly half a pixel per EE tick: 30 pixels per game second.
            std::get<author::HseDraw>(source.passes.front()).transform.origin.x16=8*int(tick);
            latest=renderer.prepare(source,target,{0,255,255});assert(latest);
        };
        publish();
        for(unsigned output=0;output<=hz/10;++output) {
            const auto time=output*1'000'000'000ll/hz;
            // Production can publish its next state before its paced host
            // deadline. Exercise the complete two-tick numeric history.
            while(source.time_ns<time+tick_ns) {++tick;publish();}
            const auto authored_tick=tick;
            const auto encoder=at1VkBeginEncoding(device);assert(encoder);
            assert(clear.encode(encoder,{target.color,target.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
            assert(renderer.record_at(encoder,*latest,time,target));
            assert(tick==authored_tick);
            // A translated axis-aligned sprite follows fractional visual
            // coordinates between exact source endpoints.
            const double first=30.0*double(time)/1e9;
            std::array<Pixel,side*side> expected;
            for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x)
                expected[y*side+x]=double(x)+.5>=first && double(x)+.5<first+2 ? indexed_red : black;
            read_pixels(device,color,encoder,{}, {},nullptr,{}, {},expected);
            at1VkEncoderRelease(encoder);++outputs;
        }
    }
    std::cout<<"arbitrary output: "<<outputs<<" Vulkan readbacks at 70/117/170 Hz against 60 Hz author\n";
}

void exercise_subpixel_hse_translation(At1VkDevice device) {
    // Magnify the logical chart so the old 1/16-pixel source grid is visible
    // in the readback. Two adjacent parts must translate as one silhouette.
    constexpr unsigned scale=32,extent=side*scale;
    constexpr Pixel black{0,0,0,255},indexed_red{248,0,0,255},indexed_green{0,248,0,255};
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const auto usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    const Texture color(device,gpu::Painter::color_format,usage,extent);
    const Texture depth(device,gpu::Painter::depth_format,
        At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc,extent);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,extent,extent,255};
    auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->indices.resize(atlas->width*atlas->height,1);atlas->palette[1]=0x001f;
    auto green=std::make_shared<at1::hse_source::IndexedImage>(*atlas);green->palette[1]=0x03e0;
    auto pose=std::make_shared<at1::hse_source::Pose>();
    pose->parts={{.offset=28,.image=8,.width=2,.height=side,.x=128,.y=128,.x_scale=4096,.y_scale=4096},
                 {.offset=36,.image=9,.width=2,.height=side,.x=130,.y=128,.x_scale=4096,.y_scale=4096}};
    author::Group source;
    source.owner=0xcafe32;source.lifetime=1;source.generation=1;source.visual_epoch=1;source.time_ns=0;
    source.surfaces.push_back({{0,0,side,side}});
    source.images={{8,author::Image::Indexed{atlas},1},{9,author::Image::Indexed{green},1}};
    author::Material material;material.depth_write=true;
    source.passes.emplace_back(author::HseDraw{0,pose,{{32,-8}},100,material,0,{}});
    const auto left=renderer.prepare(source,target,{0,255,255});assert(left);
    std::get<author::HseDraw>(source.passes.front()).transform.origin.x16=34;
    source.time_ns=tick_ns;
    const auto right=renderer.prepare(source,target,{0,255,255});assert(right);
    const auto render=[&](const gpu::EffectRenderer::Recording &recording,std::optional<std::int64_t> time) {
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(clear.encode(encoder,{target.color,target.depth,At1VkLoadOp_Clear,{0,0,0,1}},nullptr,0,{}));
        assert(time ? renderer.record_at(encoder,recording,*time,target) : renderer.record(encoder,recording));
        auto result=vulkan_test::read_attachments<Pixel>(device,encoder,extent,extent,color.texture,depth.texture);
        at1VkEncoderRelease(encoder);
        return result;
    };
    const auto original_left=render(*left,{}),original_right=render(*right,{});
    const auto uncovered=original_left.depth[0],covered=original_left.depth[2*scale];
    assert(uncovered!=covered);
    for(unsigned phase=0;phase<=4;++phase) {
        const auto result=render(*right,phase*tick_ns/4);
        const auto first=2*scale+phase,split=first+2*scale,last=split+2*scale;
        for(unsigned y=0;y<extent;++y)for(unsigned x=0;x<extent;++x) {
            const auto i=y*extent+x;
            const auto expected=x<first || x>=last ? black : x<split ? indexed_red : indexed_green;
            if(result.color[i]!=expected || result.depth[i]!=(x>=first && x<last ? covered : uncovered)) {
                std::cerr<<"subpixel HSE phase="<<phase<<" x="<<x<<" y="<<y
                    <<" actual RGBA="<<unsigned(result.color[i][0])<<','<<unsigned(result.color[i][1])
                    <<','<<unsigned(result.color[i][2])<<','<<unsigned(result.color[i][3])
                    <<" expected RGBA="<<unsigned(expected[0])<<','<<unsigned(expected[1])
                    <<','<<unsigned(expected[2])<<','<<unsigned(expected[3])
                    <<" actual depth="<<result.depth[i]<<" expected depth="
                    <<(x>=first && x<last ? covered : uncovered)<<'\n';
                throw std::runtime_error("subpixel HSE translation differs from independent coverage");
            }
        }
        if(phase==0)assert(result.color==original_left.color && result.depth==original_left.depth);
        if(phase==4)assert(result.color==original_right.color && result.depth==original_right.depth);
    }
    std::cout<<"subpixel HSE translation: five RGBA/depth phases, exact endpoints, no shared-edge gap\n";
}

void exercise_resident_working_set(At1VkDevice device) {
    gpu::Painter painter;
    assert(painter.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    constexpr std::array<gpu::Vertex,6> quad{{{-1,-1,1,0,0,1,1,1,1},{1,-1,1,1,0,1,1,1,1},
        {-1,1,1,0,1,1,1,1,1},{1,-1,1,1,0,1,1,1,1},{1,1,1,1,1,1,1,1,1},{-1,1,1,0,1,1,1,1,1}}};
    auto bd=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    bd.size=sizeof(quad);bd.usage=At1VkBufferUsage_Vertex;bd.memory=At1VkMemory_Upload;
    const auto vertices=at1VkDeviceCreateBuffer(device,&bd);assert(vertices);
    std::copy(quad.begin(),quad.end(),static_cast<gpu::Vertex *>(at1VkBufferHostPointer(vertices)));
    at1VkBufferFlush(vertices,0,bd.size);
    const auto render=[&](const auto &material,Pixel expected) {
        const gpu::Draw draw{material->group(),0,6,gpu::Paint::solid,{}};
        const auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(painter.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{}},vertices,6,std::span(&draw,1)));
        read_pixels(device,color,encoder,expected,expected);
        at1VkEncoderRelease(encoder);
    };
    for (const auto [count,extent]:std::array<std::array<unsigned,2>,2>{{{64,1},{8,1024}}}) {
        gpu::TextureResourceManager resources(painter.materials(),device);
        const auto pixel=[](unsigned i) {return Pixel{static_cast<std::uint8_t>(1+3*i),static_cast<std::uint8_t>(128+i),5,255};};
        const auto image=[&](unsigned i) {
            auto p=std::make_shared<author::RgbaImage>();p->width=p->height=extent;
            p->pixels.resize(std::size_t(extent)*extent,pixel(i));
            return author::Image{static_cast<std::uint16_t>(65535u-263u*i),author::Image::Rgba{p},1,false};
        };
        std::vector<author::Image> initial;
        for (unsigned i=0;i<count;++i) initial.push_back(image(i));
        std::vector<std::shared_ptr<gpu::ImageMaterial>> previous(count),current(count);
        assert(resources.acquire(initial,{},previous));
        std::vector<author::Image> next{image(count)};
        next.insert(next.end(),initial.begin(),initial.end()-1);
        assert(resources.acquire(next,{},current));
        // Malformed requests cannot publish a partial new result or churn the
        // cache, even when their first image would otherwise be a miss.
        auto invalid=next;invalid[0]=image(count+1);invalid.back().ordinal=invalid[0].ordinal;
        const auto accepted=current;
        assert(!resources.acquire(invalid,{},current) && current==accepted);
        resources.reset();
        render(previous.back(),pixel(count-1)); // evicted source still lives in its recording
        render(current.front(),pixel(count));
        render(current.back(),pixel(count-2));
    }
    at1VkBufferRelease(vertices);

}

void exercise_indexed_upload(At1VkDevice device) {
    namespace src=at1::hse_source;
    gpu::Painter painter;
    assert(painter.init(device,gpu::NearDepth::large));
    gpu::TextureResourceManager resources(painter.materials(),device);
    auto atlas=std::make_shared<src::IndexedImage>();
    for (unsigned i=0;i<atlas->palette.size();++i)
        atlas->palette[i]=(i&31)|(((i*7)&31)<<5)|(((i*13)&31)<<10)|((i&32)?0x8000:0);
    atlas->palette[0]=0;
    atlas->palette[1]=0x8000;
    atlas->indices.resize(atlas->width*atlas->height);
    for (unsigned i=0;i<atlas->indices.size();++i) atlas->indices[i]=i%256;
    std::array<author::Image,1> images{{{7,author::Image::Indexed{atlas},1,false}}};
    std::array<std::shared_ptr<gpu::ImageMaterial>,1> output;
    std::vector<Pixel> straight(atlas->indices.size());
    std::shared_ptr<gpu::ImageMaterial> previous;
    for (const src::Opacity opacity: {src::Opacity{0,255,255},{9,141,73},{255,0,1},{0,128,254}}) {
        for (const bool linear:{false,true}) {
            images[0].linear=linear;
            assert(resources.acquire(images,opacity,output));
            assert(output[0]);
            // Real upload via the previous straight-RGBA conversion path is
            // the oracle, including rounding and transparent colored texels.
            assert(src::expand(*atlas,opacity,straight));
            gpu::ImageMaterial reference;
            assert(reference.upload(painter.materials(),device,atlas->width,atlas->height,
                                    std::as_bytes(std::span(straight)),linear));
            for (unsigned i=0;i<static_cast<unsigned>(gpu::Paint::count);++i)
                assert(output[0]->supports(static_cast<gpu::Paint>(i))==reference.supports(static_cast<gpu::Paint>(i)));
            previous=output[0];
            assert(resources.acquire(images,opacity,output));
            assert(output[0]);
        }
    }
    ++images[0].generation;
    assert(resources.acquire(images,{0,128,254},output));
    resources.reset();
    assert(previous->supports(gpu::Paint::solid));
    assert(resources.acquire(images,{0,128,254},output));
    gpu::ImageMaterial invalid;
    assert(!invalid.upload(painter.materials(),device,atlas->width,atlas->height,
                           std::as_bytes(std::span(straight)),false,static_cast<gpu::ImageMaterial::Encoding>(255)));
    assert(!invalid.group());

    // Exercise the actual EffectRenderer consumer and an older Recording
    // after another opacity is cached. Double premultiplication changes RGB;
    // retained material ownership must also preserve each recording's alpha.
    atlas=std::make_shared<src::IndexedImage>();
    atlas->palette[1]=0xffff; atlas->palette[2]=0x03e0;
    atlas->indices.resize(atlas->width*atlas->height);
    for (unsigned i=0;i<atlas->indices.size();++i) atlas->indices[i]=i%atlas->width<128?1:2;
    auto source=group();
    source.images[0].pixels=author::Image::Indexed{atlas};
    auto draw=std::get<author::ImageQuad>(source.passes[1]);
    draw.target=0;
    draw.material.blend=author::Material::Blend::source_over;
    for (auto &v:draw.vertices) { v.u16*=atlas->width; v.v16*=atlas->height; }
    source.passes={draw};
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    const auto first=renderer.prepare(source,target,{0,141,73}); assert(first);
    source.images[0].linear=true;
    const auto second=renderer.prepare(source,target,{0,127,191}); assert(second);
    const auto render=[&](const auto &work,Pixel left,Pixel right) {
        const auto encoder=at1VkBeginEncoding(device); assert(encoder);
        assert(painter.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{0,0,0,0}},nullptr,0,{}));
        assert(renderer.record(encoder,*work));
        read_pixels(device,color,encoder,left,right);
        at1VkEncoderRelease(encoder);
    };
    render(second,{186,186,186,191},{0,124,0,127});
    render(first,{71,71,71,73},{0,137,0,141});
    std::cout<<"TIM8 upload: exact previous bytes, shared sampler texels, opacity/revision identity, retained recordings and Vulkan pixels passed\n";
}

void exercise_shared_texture_budget(At1VkDevice device) {
    gpu::Painter painter;assert(painter.init(device,gpu::NearDepth::large));
    gpu::TextureResourceManager resources(painter.materials(),device);
    // Eight RGBA textures fill 32 MiB exactly. A second sampler does not
    // consume another 4 MiB, but has its own binding and LRU entry.
    const auto image=[](unsigned ordinal) {
        auto data=std::make_shared<author::RgbaImage>();
        data->width=data->height=1024;
        data->pixels.resize(1024u*1024u,Pixel{0,128,255,255});
        return author::Image{static_cast<std::uint16_t>(ordinal),author::Image::Rgba{data},1,false};
    };
    std::vector<author::Image> full{image(0)};
    auto linear=full[0];linear.ordinal=1;linear.linear=true;
    full.push_back(linear);
    for(unsigned i=2;i<9;++i)full.push_back(image(i));
    std::array<std::shared_ptr<gpu::ImageMaterial>,9> warm;
    assert(resources.acquire(full,{},warm));

    auto ninth=image(9);
    std::array<std::shared_ptr<gpu::ImageMaterial>,1> selected;
    // A genuinely ninth distinct texture cannot fit an admission batch.
    auto over=full;over[1]=ninth;
    const auto preserve=warm;
    assert(!resources.acquire(over,{},warm) && warm==preserve);
    // A single additional texture fits only after both older sampler bindings
    // of the first one are evicted. Evicting just one frees no physical bytes.
    assert(resources.acquire(std::span(&ninth,1),{},selected));
    assert(resources.acquire(std::span(&full[2],1),{},selected));
    assert(resources.acquire(std::span(&full[1],1),{},selected));
    std::cout<<"shared texture budget: 8 textures with 9 bindings; last-binding eviction passed\n";
}

void exercise_sampler_images(At1VkDevice device) {
    gpu::Painter painter;assert(painter.init(device,gpu::NearDepth::large));
    gpu::TextureResourceManager resources(painter.materials(),device);
    auto pixels=std::make_shared<author::RgbaImage>(author::RgbaImage{2,1,{{255,0,0,255},{0,0,255,255}}});
    std::array<author::Image,2> images{{{7,author::Image::Rgba{pixels},1,false},
                                      {8,author::Image::Rgba{pixels},1,true}}};
    std::array<std::shared_ptr<gpu::ImageMaterial>,2> sampled;
    assert(resources.acquire(images,{},sampled));

    // Generation and straight/premultiplied semantics still invalidate the
    // texels. Sharing a sampler binding must never reuse either stale version.
    auto changed=images[0];++changed.generation;
    changed.pixels=author::Image::Rgba{std::make_shared<author::RgbaImage>(author::RgbaImage{2,1,{{0,255,0,255},{0,255,0,255}}})};
    std::array<std::shared_ptr<gpu::ImageMaterial>,1> other;
    assert(resources.acquire(std::span(&changed,1),{},other));
    const auto revision=other[0];
    changed=images[0];changed.sampling=author::Image::Sampling::straight_alpha128;
    assert(resources.acquire(std::span(&changed,1),{},other));
    assert(!other[0]->supports(gpu::Paint::solid));
    // Force both sampler cache entries out, then release the owner cache.
    // Their independently retained texture must remain available to draws.
    std::vector<author::Image> pressure;
    for (unsigned i=0;i<64;++i) {
        auto p=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{0,255,0,255}}});
        pressure.push_back({static_cast<std::uint16_t>(i),author::Image::Rgba{p},1,false});
    }
    std::array<std::shared_ptr<gpu::ImageMaterial>,64> unused;
    assert(resources.acquire(pressure,{},unused));
    resources.reset();
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    constexpr std::array<gpu::Vertex,6> quad{{{-1,-1,1,.375f,.5f,1,1,1,1},{1,-1,1,.375f,.5f,1,1,1,1},
        {-1,1,1,.375f,.5f,1,1,1,1},{1,-1,1,.375f,.5f,1,1,1,1},{1,1,1,.375f,.5f,1,1,1,1},{-1,1,1,.375f,.5f,1,1,1,1}}};
    auto bd=AT1_VK_BUFFER_DESCRIPTOR_INIT;bd.size=sizeof(quad);bd.usage=At1VkBufferUsage_Vertex;bd.memory=At1VkMemory_Upload;
    const auto vertices=at1VkDeviceCreateBuffer(device,&bd);assert(vertices);
    std::copy(quad.begin(),quad.end(),static_cast<gpu::Vertex *>(at1VkBufferHostPointer(vertices)));
    at1VkBufferFlush(vertices,0,bd.size);
    for (unsigned linear=0;linear<2;++linear) {
        gpu::ImageMaterial reference;
        assert(reference.upload(painter.materials(),device,2,1,std::as_bytes(std::span(pixels->pixels)),linear));
        const auto expected=linear ? Pixel{191,0,64,255} : Pixel{255,0,0,255};
        for (const auto material:{sampled[linear]->group(),reference.group()}) {
            const gpu::Draw draw{material,0,6,gpu::Paint::solid,{}};
            const auto encoder=at1VkBeginEncoding(device);assert(encoder);
            assert(painter.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{}},vertices,6,std::span(&draw,1)));
            read_pixels(device,color,encoder,expected,expected);
            at1VkEncoderRelease(encoder);
        }
        sampled[linear].reset();
    }
    const gpu::Draw revised{revision->group(),0,6,gpu::Paint::solid,{}};
    const auto encoder=at1VkBeginEncoding(device);assert(encoder);
    assert(painter.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{}},vertices,6,std::span(&revised,1)));
    read_pixels(device,color,encoder,Pixel{0,255,0,255},Pixel{0,255,0,255});
    at1VkEncoderRelease(encoder);
    at1VkBufferRelease(vertices);
}

void exercise_recording_batch(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc);
    const Texture other_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
    const auto make_draw=[&](int w,int z,std::array<float,4> tint,bool write,
                             std::optional<author::Scissor> scissor={}) {
        auto g=group();
        g.surfaces.resize(1);
        g.images[0].pixels=author::Image::Rgba{white};
        auto q=std::get<author::ImageQuad>(g.passes[1]);
        q.target=0;
        for (auto &v:q.vertices) { v.x16=v.x16 ? w*16 : 0; v.z=z; }
        q.material={tint,author::Material::Blend::additive,{},write};
        q.scissor=scissor;
        g.passes={q};
        return g;
    };

    const auto first=renderer.prepare(make_draw(side/2,128,{1,0,0,1},true),target,{});
    const auto second=renderer.prepare(make_draw(side,64,{0,1,0,1},true),target,{});
    const auto third=renderer.prepare(make_draw(side,192,{0,0,1,1},false,author::Scissor{side/2,0,side-1,side-1}),target,{});
    assert(first && second && third);
    const std::array sequence{first.get(),second.get(),third.get()};
    for (bool batched:{false,true}) {
        const auto encoder=at1VkBeginEncoding(device); assert(encoder);
        assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
            if (batched) assert(renderer.record_batch(encoder,sequence));
        else for (auto *recording:sequence) assert(renderer.record(encoder,*recording));
         // changing scissor is a boundary
        // Left would contain green if the order, depth retention or vertex
        // buffer handoff changed; blue must affect only the right scissor.
        read_pixels(device,color,encoder,red,{0,255,255,255},&depth,{.5f,.25f});
        at1VkEncoderRelease(encoder);
    }

     // neither single nor batch recording revalidates
    // Consecutive draw recordings sharing a pass and exact immutable
    // range need one binding. A different offset on the same page, and
    // reopening a render pass, each require another binding.
    for(bool repeated:{true,false}) {
        const auto batch_encoder=at1VkBeginEncoding(device);assert(batch_encoder);
        assert(clear.encode(batch_encoder,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
        std::array<const gpu::EffectRenderer::Recording *,8> replicas;
        replicas.fill(second.get());
        if(!repeated)replicas[4]=first.get();
        assert(renderer.record_batch(batch_encoder,replicas));

        assert(renderer.record(batch_encoder,*second));

        const Pixel want_left=repeated?Pixel{0,255,0,255}:Pixel{255,255,0,255};
        read_pixels(device,color,batch_encoder,want_left,{0,255,0,255},&depth,{repeated?.25f:.5f,.25f});
        at1VkEncoderRelease(batch_encoder);
    }

     // including exact-range reuse and offset changes

    const auto main_image=renderer.prepare(make_draw(side,224,{0,1,0,1},false),target,{});
    const auto composite=renderer.prepare(group(),target,{});
    auto write_only=group();
    write_only.passes.pop_back(); // same cached intermediate, with a fresh authored clear in each group
    const auto clears=renderer.prepare(write_only,target,{});
    assert(main_image && composite && clears);
    const std::array repeated_clear{clears.get(),clears.get()};
    const std::array after_surface{composite.get(),main_image.get()};
    const auto encoder=at1VkBeginEncoding(device); assert(encoder);
    assert(!renderer.record_batch(encoder,{}));
    std::array<const gpu::EffectRenderer::Recording *,gpu::EffectRenderer::max_recordings+1> over_limit;
    over_limit.fill(first.get());
    assert(!renderer.record_batch(encoder,over_limit));
    const std::array<const gpu::EffectRenderer::Recording *,2> missing{first.get(),nullptr};
    assert(!renderer.record_batch(encoder,missing));

    assert(renderer.record_batch(encoder,repeated_clear));
    assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
    assert(renderer.record_batch(encoder,after_surface));
     // two clears above, external clear, intermediate clear+write, sample, independent load
    read_pixels(device,color,encoder,{255,255,0,255},{255,255,0,255});
    at1VkEncoderRelease(encoder);

    // Color identity alone is insufficient: a new depth view with the
    // same extent must let the far draw pass on the previously blocked half.
    auto different=target;
    different.depth=other_depth.view;
    const auto different_view=renderer.prepare(make_draw(side,64,{0,1,0,1},true),different,{});
    assert(different_view);
    const auto changed=at1VkBeginEncoding(device); assert(changed);
    assert(clear.encode(changed,{color.view,other_depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
    assert(clear.encode(changed,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));

    const std::array different_targets{first.get(),different_view.get()};
    assert(renderer.record_batch(changed,different_targets));
    read_pixels(device,color,changed,{255,255,0,255},{0,255,0,255});
    at1VkEncoderRelease(changed);
    std::cout<<"ordered color/depth fixture: exact scissor, target and surface pixels\n";
}

void exercise_straight_sampling(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    author::Group native;
    native.surfaces={{{0,0,side,side}}};
    const auto image=std::make_shared<author::RgbaImage>(author::RgbaImage{2,1,{{200,40,80,0},{24,120,80,224}}});
    native.images.push_back({7,author::Image::Rgba{image},1,true,author::Image::Sampling::straight_alpha128});
    const auto quad=[](unsigned x,unsigned end,std::uint16_t weight) {
        const auto v=[](unsigned x,unsigned y) { return author::SpriteVertex{int(x*16),int(y*16),1,16,8}; };
        return author::ImageQuad{0,7,{v(x,0),v(end,0),v(x,side),v(end,side)},
            author::Material::from_alpha128_tint({128,128,128,192},author::Material::Blend::modulated_add_rgb,weight),{}};
    };
    native.passes.emplace_back(quad(0,side/2,255));
    native.passes.emplace_back(quad(side/2,side,128)); // same material binding; distinct draw policy
    const auto work=renderer.prepare(native,target,{});
    assert(work);
    auto incompatible=native;
    incompatible.images[0].sampling=author::Image::Sampling::premultiplied;
    assert(!renderer.prepare(incompatible,target,{}));
    std::get<author::ImageQuad>(incompatible.passes[0]).material={{1,1,1,1},author::Material::Blend::additive};
    assert(!renderer.prepare(incompatible,target,{})); // second raw blend still cannot use its image
    const auto encoder=at1VkBeginEncoding(device); assert(encoder);
    gpu::Painter clear;
    assert(clear.init(device,gpu::NearDepth::large));
    assert(clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear,{11/255.,13/255.,17/255.,31/255.}},nullptr,0,{}));
    assert(renderer.record(encoder,*work));
    // Linear midpoint raw RGB=(112,80,80), shaded A=112*192/128=168.
    // A from the transparent texel is zero; its red remains in the filter.
    const auto expected=[](unsigned factor) {
        const auto contribution=[&](unsigned c,unsigned d) { return std::uint8_t(d+(c*factor/256)*168/128); };
        return Pixel{contribution(112,11),contribution(80,13),contribution(80,17),31};
    };
    read_pixels(device,color,encoder,expected(255),expected(128));
    at1VkEncoderRelease(encoder);

    // Both quads sample straight RGB even when opacity is less than one.
    // Subtractive strength is a material value, not a second texture lookup
    // or a function of the texel alpha. Alpha still governs the alpha test.
    auto subtractive=native;
    for (auto &pass:subtractive.passes) {
        auto &material=std::get<author::ImageQuad>(pass).material;
        material.blend=author::Material::Blend::subtractive_rgb;
        material.rgb_weight=128;
    }
    std::get<author::ImageQuad>(subtractive.passes[1]).material.alpha={author::Material::AlphaCompare::greater,168};
    const auto subtract=renderer.prepare(subtractive,target,{});
    assert(subtract);
    auto invalid=subtractive;
    invalid.images.front().sampling=author::Image::Sampling::premultiplied;
    assert(!renderer.prepare(invalid,target,{}));
    const auto darken=at1VkBeginEncoding(device); assert(darken);
    assert(clear.encode(darken,{color.view,depth.view,At1VkLoadOp_Clear,{130/255.,90/255.,30/255.,200/255.}},nullptr,0,{}));
    assert(renderer.record(darken,*subtract));
    read_pixels(device,color,darken,{74,50,0,200},{130,90,30,200});
    at1VkEncoderRelease(darken);
}

void exercise_vertex_stream(At1VkDevice device) {
    gpu::EffectRenderer renderer;
    gpu::Painter clear;
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture snapshot(device,gpu::Painter::color_format,At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    const auto white=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
    auto left=group();
    left.surfaces.resize(1);
    left.images[0].pixels=author::Image::Rgba{white};
    auto quad=std::get<author::ImageQuad>(left.passes[1]);
    quad.target=0;
    quad.material.tint={1,0,0,1};
    for (auto &v:quad.vertices) v.x16/=2;
    left.passes={quad};
    auto right=left;
    quad.material.tint={0,1,0,1};
    for (auto &v:quad.vertices) v.x16+=side*8;
    right.passes={quad};
    const auto begin=[&] {
        const auto encoder=at1VkBeginEncoding(device);
        assert(encoder && clear.encode(encoder,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
        return encoder;
    };
    constexpr Pixel black{0,0,0,255}, green{0,255,0,255};
    constexpr unsigned count=300;
    auto retained=renderer.prepare(left,target,{});
    auto early=renderer.prepare(right,target,{});
    assert(retained && early);
    const auto old=begin(), concurrent=begin();
    assert(renderer.record(old,*early) && renderer.record(concurrent,*early));

    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT, to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=color.texture; to.texture=snapshot.texture;
    const At1VkExtent3D area{side,side,1};
    at1VkEncoderCopyTextureToTexture(old,&from,&to,&area);
    assert(clear.encode(old,{color.view,depth.view,At1VkLoadOp_Clear},nullptr,0,{}));
    early.reset(); // no recording owns this range while later allocations and queue submission proceed
    std::latch later_writes{1};
    std::thread submitter([&] {
        later_writes.wait();
        read_pixels(device,color,concurrent,black,green);
        at1VkEncoderRelease(concurrent);
    });
    // Prepare distinguishable geometry before signaling the submitter, then
    // keep preparing while it finishes and submits retained work.
    std::unique_ptr<gpu::EffectRenderer::Recording> last;
    for (unsigned i=2;i<count;++i) {
        auto changing=i==count-1 ? right : left;
        if (i!=count-1) std::get<author::ImageQuad>(changing.passes.front()).material.tint[2]=float(i)/count;
        last=renderer.prepare(changing,target,{});
        assert(last);
        if (i==2) later_writes.count_down();
    }
    submitter.join();
    const auto batch=begin();
    const std::array ordered{retained.get(),last.get()};
    assert(renderer.record_batch(batch,ordered));

    // A new generation cannot record old handles, but may coexist with
    // previously encoded work, including after its CPU owners are released.
    renderer.reset();
    assert(renderer.init(device,gpu::NearDepth::large));
    const auto fresh=begin();
    assert(!renderer.record(fresh,*retained) && !renderer.record_batch(fresh,ordered));
    retained.reset();
    last.reset();
    const auto fresh_left=renderer.prepare(left,target,{});
    assert(fresh_left && renderer.record(fresh,*fresh_left));
    const auto next=renderer.prepare(right,target,{});
    assert(next && renderer.record(fresh,*next));

    auto large=left;
    large.passes.assign(35,left.passes.front()); // 8,400 bytes: exceeds the small-recording budget
    const auto oversize=renderer.prepare(large,target,{});
    assert(oversize);
    const auto large_encoder=begin();
    assert(renderer.record(large_encoder,*oversize));

    read_pixels(device,snapshot,old,black,green);
    read_pixels(device,color,batch,red,green);
    read_pixels(device,color,fresh,red,green);
    read_pixels(device,color,large_encoder,red,black);
    for (const auto encoder:{old,batch,fresh,large_encoder}) at1VkEncoderRelease(encoder);
}
} // namespace

#ifdef CLOCK_THREAD_CPUTIME_ID
void benchmark_effect_publication(At1VkDevice device,unsigned groups,unsigned parts,unsigned warmup,unsigned samples) {
    assert(groups && groups<=256 && parts && parts<=32 && warmup>=3 && samples && samples<=1000);
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,gpu::NearDepth::large));
    const Texture color(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,side,side,255};
    auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->indices.resize(atlas->width*atlas->height,1);
    atlas->palette[1]=0x001f;
    auto pose=std::make_shared<at1::hse_source::Pose>();
    for(unsigned i=0;i<parts;++i)
        pose->parts.push_back({.offset=28+unsigned(i*8),.image=8,.width=2,.height=side,
            .x=128,.y=128,.x_scale=4096,.y_scale=4096});
    author::Group source;
    source.lifetime=source.generation=source.visual_epoch=1;
    source.surfaces.push_back({{0,0,side,side}});
    source.images.push_back({8,author::Image::Indexed{atlas},1});
    source.passes.emplace_back(author::HseDraw{0,pose,{{0,-8}},100,{},0,{}});
    const auto cpu=[] {
        timespec t{};assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)==0);
        return std::int64_t(t.tv_sec)*1'000'000'000+t.tv_nsec;
    };
    for(unsigned tick=0;tick<warmup+samples;++tick) {
        const auto begin_cpu=cpu();
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<groups;++i) {
            source.owner=i+1;
            source.time_ns=tick*tick_ns+i*100;
            std::get<author::HseDraw>(source.passes.front()).transform.origin.x16=(tick%3)*8;
            const auto held=renderer.prepare(source,target,{0,255,255});
            assert(held);
        }
        const auto wall=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
        const auto used=double(cpu()-begin_cpu)/1000.;
        if(tick>=warmup)std::printf("EFFECT_PUBLISH groups=%u parts=%u wall_us=%.3f cpu_us=%.3f\n",groups,parts,wall,used);
    }
}
#endif

int main([[maybe_unused]] int argc,[[maybe_unused]] char **argv) {
    const vulkan_test::DiagnosticDevice context;
    const auto device=context.device.get();
    auto info=AT1_VK_DEVICE_INFO_INIT;
    assert(at1VkDeviceGetInfo(device,&info)==At1VkStatus_Success);
    std::cout<<"Vulkan adapter: "<<std::string_view(info.description.data,info.description.length)<<'\n';
#ifdef CLOCK_THREAD_CPUTIME_ID
    if(argc==6 && std::string_view(argv[1])=="owner-bench") {
        benchmark_effect_publication(device,std::stoul(argv[2]),std::stoul(argv[3]),
            std::stoul(argv[4]),std::stoul(argv[5]));
        at1VkDevicePoll(device,true,nullptr);assert(!context.errors.load());
        return 0;
    }
#endif
    exercise(device);
    exercise_typed_material(device);
    exercise_sprite_publication(device);
    exercise_sprite_identity(device);
    exercise_arbitrary_output(device);
    exercise_subpixel_hse_translation(device);
    exercise_internal_coverage_snapshot(device);
    exercise_resident_working_set(device);
    exercise_sampler_images(device);
    exercise_shared_texture_budget(device);
    exercise_indexed_upload(device);
    exercise_recording_batch(device);
    exercise_straight_sampling(device);
    exercise_world_aperture(device);
    exercise_effect_chart_change(device);
    exercise_image_ordinals(device);
    exercise_vertex_stream(device);
    at1VkDevicePoll(device,true,nullptr);
    assert(!context.errors.load());
}
