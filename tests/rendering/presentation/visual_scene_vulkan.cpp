#include "visual_scene_output.hpp"
#include "at1/vulkan_hse.hpp"
#include "at1/vulkan_wave.hpp"
#include "../../vulkan_offscreen.hpp"
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace gpu = at1::vulkan_scene;
using Color = std::array<std::uint8_t,4>;

namespace {
constexpr std::uint32_t width=127, height=73;
constexpr Color blue{0,0,255,255}, green{0,255,0,255}, red{255,0,0,255};

struct Texture {
    At1VkTexture image;
    At1VkTexture view;
    Texture(At1VkDevice device, At1VkTextureFormat format, At1VkTextureUsage usage,
            std::uint32_t w=width, std::uint32_t h=height) {
        auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        d.size={w,h,1}; d.format=format; d.usage=usage;
        image=at1VkDeviceCreateTexture(device,&d); assert(image);
        view=at1VkTextureAddRef(image); assert(view);
    }
    Texture(const Texture&)=delete;
    ~Texture() { at1VkTextureRelease(view); at1VkTextureRelease(image); }
};


void quad(std::vector<gpu::Vertex> &v, int left, int top, int right, int bottom, float depth, float alpha=1) {
    auto add=[&](int x,int y) {
        v.push_back({2.f*x/width-1,1-2.f*y/height,depth,
            x==left?0.f:1.f,y==top?0.f:1.f,1,1,1,alpha});
    };
    add(left,top); add(right,top); add(left,bottom);
    add(right,top); add(right,bottom); add(left,bottom);
}

At1VkBuffer buffer(At1VkDevice d, std::size_t bytes, At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
    auto bd=AT1_VK_BUFFER_DESCRIPTOR_INIT; bd.size=bytes; bd.usage=usage; bd.memory=memory;
    auto b=at1VkDeviceCreateBuffer(d,&bd); assert(b); return b;
}

std::vector<Color> readback(At1VkDevice device, At1VkTexture target,
                            const std::function<void(At1VkEncoder)> &record) {
    vulkan_test::Owned<At1VkEncoder, at1VkEncoderRelease> encoder(at1VkBeginEncoding(device));
    vulkan_test::require(bool(encoder), "create fixture readback encoder");
    record(encoder.get());
    return vulkan_test::read_attachments<Color>(device, encoder.get(), width, height, target).color;
}

std::vector<Color> render_scene(At1VkDevice device,  const gpu::Painter &p,
                                const Texture &target, std::span<const gpu::Vertex> vertices,
                                std::span<const gpu::ScenePass> passes, const gpu::EffectPlan *effect=nullptr,
                                const std::function<void(At1VkEncoder)> &further = {}) {
    const auto vb=buffer(device,vertices.size_bytes(),At1VkBufferUsage_Vertex|At1VkBufferUsage_CopyDst);
    at1VkUploadBuffer(device,vb,0,vertices.data(),vertices.size_bytes());
    const auto image=readback(device,target.image,[&](At1VkEncoder enc) {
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
    at1VkBufferRelease(vb);
    return image;
}

std::vector<Color> render(At1VkDevice device,  const gpu::Painter &p,
                          const gpu::Pass &pass, const Texture &target,
                          std::span<const gpu::Vertex> vertices, std::span<const gpu::Draw> draws) {
    const gpu::ScenePass step{pass,draws};
    return render_scene(device,p,target,vertices,std::span(&step,1));
}

void target_leases(At1VkDevice device) {
    gpu::Painter painter;assert(painter.init(device));
    gpu::ImageMaterial material;
    assert(material.upload(painter.materials(),device,1,1,std::as_bytes(std::span(red)),false));
    constexpr gpu::VisualLayout layout{1,width,height};
    gpu::VisualTarget::Lease owned,alias,independent;
    {
        const Texture color(device,gpu::Painter::color_format,
            At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_TextureBinding);
        const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
        const Texture other_color(device,gpu::Painter::color_format,
            At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_TextureBinding);
        const Texture other_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
        owned=gpu::VisualTarget::retain(layout,1,color.image,depth.image,0xffffff);
        alias=gpu::VisualTarget::retain(layout,2,color.image,other_depth.image,0xffffff);
        independent=gpu::VisualTarget::retain(layout,3,other_color.image,other_depth.image,0xffffff);
        assert(owned && alias && independent);
        assert(!owned->disjoint(*alias) && owned->disjoint(*independent));
        const auto invalid_target=[&](gpu::VisualLayout chart,float projection,std::string_view invariant) {
            try {
                gpu::VisualTarget::retain(chart,4,color.image,depth.image,0xffffff,projection);
            } catch(const std::invalid_argument &error) {
                return std::string_view(error.what()).find(invariant)!=std::string_view::npos;
            }
            return false;
        };
        assert(invalid_target({1,width+1,height},1,"color attachment: image extent mismatch"));
        assert(invalid_target(layout,0,"color attachment: invalid projection scale"));
    }
    // All producer handles are gone. The leased target remains writable and
    // independent of the next output target until its final reader releases it.
    std::vector<gpu::Vertex> vertices;
    quad(vertices,16,18,36,48,.4f);
    const auto vb=buffer(device,vertices.size()*sizeof(gpu::Vertex),
        At1VkBufferUsage_Vertex|At1VkBufferUsage_CopyDst);
    at1VkUploadBuffer(device,vb,0,vertices.data(),vertices.size()*sizeof(gpu::Vertex));
    const std::array<gpu::Draw,1> draws{{{material.group(),0,6,gpu::Paint::solid}}};
    const auto record=[&](const gpu::VisualTarget &target) {
        const auto views=target.views();
        const gpu::ScenePass pass{{views.color,views.depth,At1VkLoadOp_Clear,{0,0,1,1}},draws};
        return readback(device,target.color(),[&](At1VkEncoder encoder) {
            assert(painter.encode_ordered(encoder,vb,vertices.size(),std::span(&pass,1)));
        });
    };
    const auto first=record(*owned);
    const auto next=record(*independent);
    assert(first==next);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        assert(first[y*width+x]==(x>=16 && x<36 && y>=18 && y<48 ? red : blue));
    owned.reset();
    const auto retained=readback(device,alias->color(),[](At1VkEncoder){});
    assert(retained==first);
    at1VkBufferRelease(vb);
    std::cout<<"PASS visual targets: exact pixels, retained resource lifetime, independent outputs and alias rejection.\n";
}

void repeated_visual_output(At1VkDevice device) {
    struct TimedClear : gpu::VisualScene {
        mutable unsigned incremental{};
        const gpu::VisualTarget *reusable_target{};
        std::int64_t reusable_time{};
        std::optional<gpu::VisualReuse> reuse_recording(const gpu::VisualScene &previous,
                const gpu::VisualTarget &target,std::int64_t time) const override {
            if (&previous==this && &target==reusable_target && time==reusable_time)
                return gpu::VisualReuse{99,{}};
            return {};
        }
        bool reusable_recording(const gpu::VisualTarget &) const noexcept override { return true; }
        bool record_over(const gpu::VisualScene &,std::int64_t time,At1VkEncoder encoder,
                const gpu::VisualTarget &output) const override {
            ++incremental;
            return record_at(time,encoder,output);
        }
        bool record_at(std::int64_t time, At1VkEncoder encoder, const gpu::VisualTarget &output) const override {
            auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view=output.views().color;
            color.loadOp=At1VkLoadOp_Clear;
            color.storeOp=At1VkStoreOp_Store;
            color.clearValue={time==1 ? 1. : 0.,time==2 ? 1. : 0.,time==3 ? 1. : 0.,1.};
            auto pass_info=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            pass_info.colorAttachmentCount=1;
            pass_info.colorAttachments=&color;
            auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_info);
            if (!pass) return false;
            at1VkRenderPassEnd(pass);
            return true;
        }
    };
    using Output=ps2::renderer::gpu::VisualSceneOutput;
    Output output(device,2);
    Texture source(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|
        At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc);
    auto source_target=gpu::VisualTarget::retain_source({1,width,height},1,source.image,0xffffff);
    auto binding=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    binding.visibility=At1VkShaderStage_Fragment;
    binding.type=At1VkDescriptor_SampledImage;
    auto layout_info=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    layout_info.entryCount=1;
    layout_info.entries=&binding;
    auto layout=at1VkDeviceCreateDescriptorSetLayout(device,&layout_info);
    assert(layout);
    unsigned created=0;
    const auto group=[&](At1VkTexture view) {
        ++created;
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.textureView=view;
        auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout=layout;
        desc.entryCount=1;
        desc.entries=&entry;
        return at1VkDeviceCreateDescriptorSet(device,&desc);
    };
    // A chart can be published from a temporary bank lease. No visual
    // output samples that bank, even when two display images are in flight.
    std::weak_ptr<const gpu::VisualTarget> bank;
    auto timed=std::make_shared<TimedClear>();
    {
        auto temporary=gpu::VisualTarget::retain_source({1,width,height},1,source.image,0xffffff);
        bank=temporary;
        output.publish({},ps2::renderer::gpu::VisualPublication{.target=temporary,.scene=timed});
    }
    assert(bank.expired());

    const auto render=[&](Output::Slot &slot, int time,Output::Reservation reserved={}) {
        auto encoder=at1VkBeginEncoding(device);
        assert(encoder);
        const bool incremental=reserved.target!=nullptr;
        // A reservation can know more than the retired queue ledger.
        const auto image=output.sample(incremental ? reserved : Output::Reservation{&slot},
            {7,incremental ? 0 : at1VkDeviceGetCompletedSubmissionIndex(device)},time,incremental,encoder,time);
        assert(image.recording.slot==&slot && !image.reused);
        auto commands=at1VkEncoderFinish(encoder);
        assert(commands);
        auto index=at1VkSubmit(device,1,&commands);
        assert(index);
        output.submitted(image.recording,{7,index});
        at1VkCommandBufferRelease(commands);
        at1VkEncoderRelease(encoder);
        return index;
    };
    const auto reserve=[&](gpu::VisualFence completed) {
        const auto reservation=output.reserve(completed,group);
        return reservation ? reservation->target : nullptr;
    };
    // Keep the observed completion prefix fixed until both images are in flight.
    auto first=reserve({7,0});
    assert(first && created==1 && first->target->disjoint(*source_target));
    auto first_index=render(*first,1);
    auto second=reserve({7,0});
    assert(second && created==2 && second->target->disjoint(*first->target));
    render(*second,2);
    assert(!reserve({7,0}));
    // A fixed sample can read a busy slot in queue order without reserving
    // either of the two writable images.
    timed->reusable_target=first->target.get();
    timed->reusable_time=1;
    output.publish({},Output::Publication{.target=source_target,.scene=timed,.fixed_sample_ns=1});
    assert(!output.reserve({7,0},group,false));
    const auto held=output.reserve({7,0},group,true);
    assert(held && !held->target && created==2);
    const auto same=output.sample(*held,{7,0},1,true,nullptr,4);
    assert(same.reused && same.recording.slot==first && same.sample.content==99);
    // Neither a different authored sample nor a different queue epoch
    // may use the proof to bypass capacity.
    output.publish({},Output::Publication{.target=source_target,.scene=timed,.fixed_sample_ns=3});
    assert(!output.reserve({7,0},group,true));
    output.publish({},Output::Publication{.target=source_target,.scene=timed,.fixed_sample_ns=1});
    assert(!output.reserve({8,0},group,true));
    timed->reusable_target=nullptr;
    output.publish({},Output::Publication{.target=source_target,.scene=timed});
    const auto pixels=[&](const Output::Slot &slot, Color expected) {
        auto image=readback(device,slot.target->color(),[](At1VkEncoder){});
        assert(std::ranges::all_of(image,[expected](Color value){return value==expected;}));
    };
    pixels(*first,red);
    pixels(*second,green);
    assert(at1VkDevicePoll(device,true,&first_index));
    const auto reserved=output.reserve({7,first_index},group);
    assert(reserved && reserved->target==first && created==2);
    render(*reserved->target,3,*reserved);
    assert(timed->incremental==1);
    pixels(*reserved->target,blue);
    pixels(*second,green);
    output.reset();
    assert(!output.scene() && !reserve({7,first_index}));

    const auto physical=readback(device,source.image,[&](At1VkEncoder encoder) {
        assert(TimedClear{}.record_at(2,encoder,*source_target));
    });
    assert(std::ranges::all_of(physical,[](Color pixel) { return pixel==green; }));
    // A non-raster source receipt is conditional, not a direct publication.
    // Once its fixed sample is proven it needs only the physical color lease.
    timed->reusable_target=source_target.get();
    timed->reusable_time=2;
    output.publish({source.image,source_target,1,71,true},
        Output::Publication{.target=source_target,.scene=timed,.fixed_sample_ns=2,
                            .source_recording=source_target});
    assert(output.needs_sample() && !output.reserve({7,0},group,false));
    const auto source_only=output.reserve({7,0},group,true);
    assert(source_only && !source_only->target);
    const auto from_source=output.sample(*source_only,{7,0},2,true,nullptr,5);
    assert(from_source.source_pixels && from_source.reused && !from_source.recording.slot &&
           from_source.recording.source_seal && from_source.sample.content==99);
    output.reset();
    // The source seal is a native read permission, separate from the Vulkan
    // target. A selected image keeps it even if FIFO publishes another scene
    // while the deferred visual commands are still awaiting admission.
    // Simulate an overloaded display: publish many different immutable
    // bank seals without reserving any output. Their leases are still
    // delivered and retired in order, but no sampling descriptor is made.
    Texture alternate(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|
        At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc);
    const auto before_unsampled=created;
    std::weak_ptr<unsigned> previous;
    for(unsigned n=0;n<512;++n) {
        auto owner=std::make_shared<unsigned>(n);
        auto retired=previous;
        output.publish({n%2 ? source.image : alternate.image,owner,n+1,n+1},{});
        assert(retired.expired() && output.has_source() && !output.needs_sample());
        previous=owner;
    }
    assert(created==before_unsampled && !previous.expired());
    auto seal=std::make_shared<unsigned>(1);
    std::weak_ptr<unsigned> reader=seal;
    output.publish({source.image,seal,1,71},{});
    assert(previous.expired() && created==before_unsampled);
    seal.reset();
    const auto direct=output.reserve({7,0},group);
    assert(direct && !direct->target && !output.needs_sample() && created==before_unsampled+1);
    auto sampled=output.sample(*direct,{7,0},19,true,nullptr,4);
    assert(sampled.source_pixels && sampled.group && !sampled.reused && !sampled.time_ns);
    const auto descriptors=created;
    const auto newer=std::make_shared<unsigned>(2);
    output.publish({source.image,newer,2,72},{});
    const auto repeated=output.sample(*output.reserve({7,0},group),{7,0},20,true,nullptr,5);
    assert(repeated.group==sampled.group && repeated.generation==2 && created==descriptors);
    output.discard_selection();
    assert(!output.has_selection() && !reserve({7,first_index}) && !reader.expired());
    output.publish({},Output::Publication{.target=source_target,.scene=std::make_shared<TimedClear>()});
    assert(output.has_selection() && !output.has_source() && output.needs_sample() && !reader.expired());
    output.submitted(sampled.recording,{7,first_index});
    sampled.recording={};
    assert(reader.expired());
    at1VkDescriptorSetLayoutRelease(layout);
    std::cout<<"PASS visual output: bounded in-flight images, completion reuse, exact timed colors and source seals through delayed admission.\n";
}

// Data from the installed archive, not a captured framebuffer. The camera
// and opacity choices below are fixture inputs, not recovered game state.
void retail_effect(At1VkDevice device,char **paths) {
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
    assert(occluder.upload(p.materials(),device,1,1,std::as_bytes(std::span(green)),false));
    std::array<gpu::ImageMaterial,3> material;
    for (unsigned i=0;i<material.size();++i) {
        const auto indexed=source::tim8(read(paths[3+i])); assert(indexed);
        std::vector<source::Pixel> rgba(indexed->indices.size());
        assert(source::expand(*indexed,{0,255,255},rgba));
        assert(material[i].upload(p.materials(),device,256,256,std::as_bytes(std::span(rgba)),false));
    }
    const Texture field(device,gpu::Painter::color_format,
                        At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc);
    const Texture screen(device,gpu::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const Texture field_depth(device,gpu::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const auto retained=p.create_material(device,field.view,false); assert(retained);
    gpu::EffectRenderer effects; assert(effects.init(device,gpu::NearDepth::large));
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
        const gpu::Pass source_pass{field.view,field_depth.view,At1VkLoadOp_Clear,{0,0,0,0}};
        const auto basis=render(device,p,source_pass,field,vertices,parts);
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
            {{screen.view,depth.view,At1VkLoadOp_Clear,{0,0,0,0}},composite}}};
        const auto out=render_scene(device,p,screen,vertices,passes);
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
        gpu::SceneRenderer resident(device);
        assert(resident.prepare_instances(*prepared,p.materials()));
        const gpu::ScenePass clear{{screen.view,depth.view,At1VkLoadOp_Clear,{0,0,0,0}}, {}};
        const auto from_group=render_scene(device,p,screen,prepared->vertices,std::span(&clear,1),&*prepared);
        const auto compiled_coverage=std::count_if(from_group.begin(),from_group.end(),[](Color c){return c[3]!=0;});
        assert(std::abs(compiled_coverage-warped)<20);
        for (unsigned x=0;x<width;++x) assert(from_group[x][3]==0 && from_group[(height-1)*width+x][3]==0);
        auto wide_targets=targets;
        wide_targets[0].x_scale=.75f;
        auto wide=gpu::SceneRenderer::compile(group,wide_targets,images,trig);
        assert(wide&&resident.prepare_instances(*wide,p.materials()));
        const auto wide_pixels=render_scene(device,p,screen,wide->vertices,std::span(&clear,1),&*wide);
        const auto wide_coverage=std::count_if(wide_pixels.begin(),wide_pixels.end(),[](Color c){return c[3]!=0;});
        assert(wide_coverage>0&&wide_coverage<compiled_coverage);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width/8;++x)
            assert(wide_pixels[y*width+x][3]==0&&wide_pixels[y*width+width-1-x][3]==0);
        const auto draw_effect=[&](source::Opacity opacity) {
            return render_scene(device,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
                [&](At1VkEncoder e) { assert(effects.record(e,group,targets[0],opacity,trig)); });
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
        const auto delayed=render_scene(device,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
            [&](At1VkEncoder e) { assert(effects.record(e,*retained_work)); });
        assert(delayed==owned);
        effects.reset();
        assert(effects.init(device,gpu::NearDepth::large));
        const auto refused=render_scene(device,p,screen,prepared->vertices,std::span(&clear,1),nullptr,
            [&](At1VkEncoder e) { assert(!effects.record(e,*retained_work)); });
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
            {{screen.view,depth.view,At1VkLoadOp_Clear,{0,0,0,0}},cover},
            {{screen.view,depth.view,At1VkLoadOp_Load},composite}}};
        const auto image=render_scene(device,p,screen,vertices,layered);
        assert(image[index]==green);
        for (unsigned j=0;j<image.size();++j) if (j!=index) assert(image[j]==out[j]);

        std::cout<<"retail HSE: parts="<<quads.size()<<" source_coverage="<<coverage
                 <<" wave_coverage="<<warped<<'\n';
        last=out;
    }
    at1VkDescriptorSetRelease(retained);
}
} // namespace

int main(int argc,char **argv) {
    assert(argc==1 || argc==7);
    auto instance_desc=AT1_VK_INSTANCE_DESCRIPTOR_INIT;
    instance_desc.flags=At1VkInstanceFlag_Validation;
    const auto instance=at1VkCreateInstance(&instance_desc);assert(instance);
    std::atomic_uint errors{};
    auto descriptor=AT1_VK_DEVICE_DESCRIPTOR_INIT;
    descriptor.uncapturedErrorCallbackInfo.userdata1=&errors;
    descriptor.uncapturedErrorCallbackInfo.callback=[](At1VkDevice,At1VkErrorType,At1VkStringView text,void *p) {
        ++*static_cast<std::atomic_uint*>(p);std::cerr.write(text.data,text.length)<<'\n';
    };
    const auto device=at1VkCreateDevice(instance,&descriptor);assert(device);
    target_leases(device);
    repeated_visual_output(device);
    if(argc==7)retail_effect(device,argv+1);
    at1VkDevicePoll(device,true,nullptr);assert(!errors.load());
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
}
