#include "at1/vulkan_scene.hpp"
#include "vulkan_offscreen.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

namespace scene = at1::vulkan_scene;
using Color = std::array<std::uint8_t,4>;
using scene::AlphaCompare;
using scene::DepthWrite;
using scene::NearDepth;
using scene::Paint;


namespace {
constexpr unsigned width=24, height=12, pitch=256;
constexpr Color blue{0,0,255,255}, green{0,255,0,255}, yellow{255,255,0,255};
constexpr std::array<Color,4> texels{{{255,0,0,0},{255,0,0,64},{255,0,0,128},{255,0,0,192}}};

struct Target {
    At1VkTexture texture;
    At1VkTexture view;
    Target(At1VkDevice device, At1VkTextureFormat format, At1VkTextureUsage usage) {
        auto desc=At1VkTextureDescriptor{};
        desc.size={width,height,1}; desc.format=format; desc.usage=usage;
        texture=at1VkDeviceCreateTexture(device,&desc); assert(texture);
        view=at1VkTextureAddRef(texture); assert(view);
    }
    Target(const Target &)=delete;
    ~Target() { at1VkTextureRelease(view); at1VkTextureRelease(texture); }
};

At1VkBuffer buffer(At1VkDevice device, std::uint64_t bytes, At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
    auto desc=At1VkBufferDescriptor{}; desc.size=bytes; desc.usage=usage;desc.memory=memory;
    const auto result=at1VkDeviceCreateBuffer(device,&desc); assert(result);
    return result;
}

void quad(std::vector<scene::Vertex> &vertices, unsigned top, unsigned bottom, float z, float opacity=1) {
    const auto y=[](unsigned v) { return 1.f-2.f*v/height; };
    const std::array<scene::Vertex,4> corners{{
        {-1,y(top),z,0,0,1,1,1,opacity},{1,y(top),z,1,0,1,1,1,opacity},
        {-1,y(bottom),z,0,1,1,1,1,opacity},{1,y(bottom),z,1,1,1,1,1,opacity},
    }};
    for (auto i:{0,1,2,1,3,2}) vertices.push_back(corners[i]);
}

void exercise(At1VkDevice device, NearDepth near, bool perspective) {
    scene::Painter painter; assert(painter.init(device,near));
    scene::ImageMaterial back, front, subject, probe;
    const auto upload=[&](scene::ImageMaterial &material, const Color &color) {
        assert(material.upload(painter.materials(),device,1,1,std::as_bytes(std::span(color)),false));
    };
    upload(back,blue); upload(front,yellow); upload(probe,green);
    assert(subject.upload(painter.materials(),device,texels.size(),1,std::as_bytes(std::span(texels)),false));
    const Target target(device,scene::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TransferSrc);
    const Target depth(device,scene::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    const auto z=[near](float near_small) { return near==NearDepth::small ? near_small : 1.f-near_small; };
    std::vector<scene::Vertex> vertices;
    quad(vertices,0,height,z(.75f));
    quad(vertices,8,height,z(.125f));
    quad(vertices,0,height,z(.25f),.5f); // shaded alpha bytes: 0, 32, 64, 96
    if (perspective) for (unsigned i=12;i<18;++i) {
        auto &v=vertices[i];
        v.w = v.u==0 ? 1.f : 4.f;
        v.x *= v.w; v.y *= v.w; v.z *= v.w;
    }
    quad(vertices,4,height,z(.5f));
    const auto vb=buffer(device,vertices.size()*sizeof(scene::Vertex),At1VkBufferUsage_Vertex|At1VkBufferUsage_TransferDst);
    const auto rb=buffer(device,pitch*height,At1VkBufferUsage_TransferDst,At1VkMemory_Readback);
    at1VkUploadBuffer(device,vb,0,vertices.data(),vertices.size()*sizeof(scene::Vertex));
    const std::vector<scene::Draw> seed{{back.group(),0,6},{front.group(),6,6}};
    const scene::Draw after{probe.group(),18,6};

    // The top row band observes color before the later probe can touch it. The
    // middle band observes depth via that probe; the last has a nearer occluder
    // already in depth and must remain unchanged even with subject writes off.
    const auto run=[&](Paint paint, scene::MaterialPolicy policy, unsigned accepted, bool writes_depth,
                       bool refusal_control=false) {
        const scene::Draw draw{subject.group(),12,6,paint,policy};
        auto one=draw, two=draw;
        one.count=two.count=3; two.first+=3;
        const std::vector effect{one,two,after};
        const std::array<scene::ScenePass,2> passes{{
            {{target.view,depth.view},seed},
            {{target.view,depth.view,At1VkLoadOp_Load},effect},
        }};
        const auto encoder=at1VkBeginEncoding(device); assert(encoder);
        assert(painter.encode_ordered(encoder,vb,vertices.size(),passes));
        if (refusal_control) {
            auto late=passes;
            late[0].target.clear={1,0,1,1};
            late[0].draws={};
            late[1].draws={draw};
            auto &invalid=late[1].draws.front();
            invalid.policy.alpha.compare=static_cast<AlphaCompare>(255);
            assert(!painter.encode_ordered(encoder,vb,vertices.size(),late));
            invalid=draw;
            invalid.policy.depth_write=static_cast<DepthWrite>(255);
            assert(!painter.encode_ordered(encoder,vb,vertices.size(),late));

            invalid=draw;
            const auto copy_only=buffer(device,vertices.size()*sizeof(scene::Vertex),At1VkBufferUsage_TransferDst);
            assert(!painter.encode_ordered(encoder,copy_only,vertices.size(),late));
            at1VkBufferRelease(copy_only);
        }
        vulkan_test::copy_to_buffer(encoder,target.texture,rb,{width,height,1},{0,pitch/4,height});
        const auto submission=vulkan_test::submit_commands(device,encoder);
        const auto *pixels=reinterpret_cast<const Color *>(vulkan_test::readback_data(device,rb,pitch*height,submission));
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const double screen_u=(x+.5)/width;
            const double sample_u=perspective ? (screen_u/4)/(1-screen_u+screen_u/4) : screen_u;
            const unsigned slot=static_cast<unsigned>(sample_u*texels.size());
            const std::uint8_t a=texels[slot][3]/2;
            const Color shaded=paint==Paint::solid ? Color{a,0,0,a} :
                paint==Paint::source_over ? Color{a,0,std::uint8_t(255-a),255} : Color{a,0,255,255};
            const bool pass=(accepted & (1u<<slot))!=0;
            const auto expected=y>=8 ? yellow : y>=4 ? (pass && writes_depth ? shaded : green) :
                pass ? shaded : blue;
            if (pixels[y*pitch/4+x]!=expected) {
                std::cerr<<"color/depth mismatch at "<<x<<','<<y<<" compare="<<unsigned(policy.alpha.compare)
                         <<" reference="<<unsigned(policy.alpha.reference)<<" paint="<<unsigned(paint)
                         <<" depth write="<<unsigned(policy.depth_write)<<'\n';
                for (auto c:pixels[y*pitch/4+x]) std::cerr<<unsigned(c)<<' ';
                std::cerr<<" != ";
                for (auto c:expected) std::cerr<<unsigned(c)<<' ';
                std::cerr<<'\n';
                std::abort();
            }
        }
 at1VkEncoderRelease(encoder);
    };

    const std::array comparisons{
        std::pair{AlphaCompare::always,0b1111u}, std::pair{AlphaCompare::never,0b0000u},
        std::pair{AlphaCompare::less,0b0011u}, std::pair{AlphaCompare::less_equal,0b0111u},
        std::pair{AlphaCompare::equal,0b0100u}, std::pair{AlphaCompare::greater_equal,0b1100u},
        std::pair{AlphaCompare::greater,0b1000u}, std::pair{AlphaCompare::not_equal,0b1011u},
    };
    for (const auto &[compare,expected]:comparisons)
        run(Paint::solid,{{compare,64},DepthWrite::enabled},expected,true);
    run(Paint::solid,{{AlphaCompare::equal,32},DepthWrite::disabled},0b0010,false);
    run(Paint::solid,{},0b1111,true);
    run(Paint::source_over,{},0b1111,false);
    run(Paint::additive,{},0b1111,false);
    for (const auto paint:{Paint::source_over,Paint::additive})
        run(paint,{{AlphaCompare::greater_equal,64},DepthWrite::enabled},0b1100,true);
    run(Paint::solid,{{AlphaCompare::greater,0}},0b1110,true,true);
    at1VkBufferRelease(rb); at1VkBufferRelease(vb);
}
void exercise_image_identity(At1VkDevice device) {
    namespace input=at1::scene_input;
    scene::Painter painter;
    assert(painter.init(device,NearDepth::small));
    scene::TextureResourceManager manager(painter.materials(),device);
    assert(manager.ready());
    const auto rgba=std::make_shared<input::RgbaImage>(input::RgbaImage{1,1,{{128,96,64,128}}});
    input::Image image{1,input::Image::Rgba{rgba},1,false};
    const auto acquire=[&](const input::Image &candidate,input::Opacity opacity={}) {
        std::array<std::shared_ptr<scene::ImageMaterial>,1> result{};
        assert(manager.acquire(std::span(&candidate,1),opacity,result));
        return result[0];
    };
    const auto first=acquire(image);
    assert(acquire(image,{1,2,3})==first); // RGBA owns its alpha
    auto changed=image;changed.linear=true;
    assert(acquire(changed)!=first);
    changed=image;changed.sampling=input::Image::Sampling::straight_alpha128;
    assert(acquire(changed)!=first);
    manager.reset();
    const auto oldest=acquire(image);
    changed=image;++changed.generation;
    const auto second=acquire(changed);
    for(std::size_t i=2;i<manager.max_images;++i) {
        changed.generation=i+1;
        assert(acquire(changed)!=oldest);
    }
    assert(acquire(image)==oldest); // refresh older entry
    changed.generation=manager.max_images+1;
    assert(acquire(changed)!=second);
    assert(acquire(image)==oldest);
    changed.generation=2;
    assert(acquire(changed)!=second); // retained external reference is valid but evicted
}
void exercise_shared_profiles(At1VkDevice device) {
    scene::Painter stock, extended;
    assert(stock.init(device,NearDepth::small));
    assert(extended.init(device,NearDepth::small,true,{true,true,true,8}));
    scene::MaterialPolicy mask; mask.channels=1;
    assert(!stock.materials().accepts(Paint::solid,mask));
    assert(extended.materials().accepts(Paint::solid,mask));
    assert(!stock.materials().accepts(Paint::masked_reflection,{}));
    assert(extended.materials().select(Paint::masked_reflection,{}));
    assert(extended.materials().select(Paint::solid,{},false,false,false,true));
    // Deliberate high-frequency coordinates require level 2 (green), while
    // the same base-level upload is red. Both use the production Painter.
    std::array<Color,21> chain{};
    for (unsigned i=0;i<16;++i) chain[i]={255,0,0,255};
    for (unsigned i=16;i<20;++i) chain[i]=blue;
    chain[20]=green;
    scene::ImageMaterial base,mips;
    assert(base.upload(stock.materials(),device,4,4,std::as_bytes(std::span(chain).first(16)),true));
    assert(mips.upload(extended.materials(),device,4,4,std::as_bytes(std::span(chain)),true,
                      scene::ImageMaterial::Encoding::already_premultiplied,3,3));
    scene::ImageMaterial invalid;
    assert(!invalid.upload(extended.materials(),device,4,4,std::as_bytes(std::span(chain).first(20)),true,
                          scene::ImageMaterial::Encoding::already_premultiplied,3,3));
    const Target target(device,scene::Painter::color_format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TransferSrc);
    const Target depth(device,scene::Painter::depth_format,At1VkTextureUsage_DepthStencilAttachment);
    std::vector<scene::Vertex> v;quad(v,0,height,.5f);
    for(auto &vertex:v) {vertex.u*=128;vertex.v*=128;}
    auto vb=buffer(device,v.size()*sizeof(scene::Vertex),At1VkBufferUsage_Vertex|At1VkBufferUsage_TransferDst);
    assert(at1VkUploadBuffer(device,vb,0,v.data(),v.size()*sizeof(scene::Vertex)));
    auto rb=buffer(device,pitch*height,At1VkBufferUsage_TransferDst,At1VkMemory_Readback);
    const auto run=[&](scene::Painter &p,const scene::ImageMaterial &material,Color expected){
        auto encoder=at1VkBeginEncoding(device);assert(encoder);
        assert(p.encode(encoder,{target.view,depth.view},vb,v.size(),{{material.group(),0,6}}));
        vulkan_test::copy_to_buffer(encoder,target.texture,rb,{width,height,1},{0,pitch/4,height});
        auto submission=vulkan_test::submit_commands(device,encoder);
        const auto *pixels=reinterpret_cast<const Color *>(vulkan_test::readback_data(device,rb,pitch*height,submission));
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)assert(pixels[y*pitch/4+x]==expected);
        at1VkEncoderRelease(encoder);
    };
    run(stock,base,Color{255,0,0,255});run(extended,mips,green);
    // The adapter publishes a model pose rather than baking world vertices
    // on the CPU. The same renderer must project and sample the mip chain.
    scene::ModelSample pose{};
    for(auto *t:{&pose.left,&pose.right}) {
        for(unsigned i=0;i<4;++i)t->matrix[i][i]=1.f;
        t->viewport={1,1,0,0};t->depth={1,0,1,0};
    }
    auto pb=buffer(device,sizeof(pose),At1VkBufferUsage_Uniform|At1VkBufferUsage_TransferDst);
    assert(at1VkUploadBuffer(device,pb,0,&pose,sizeof(pose)));
    auto group=extended.materials().create_parameters(pb,sizeof(pose));assert(group);
    struct {
        std::array<ps2::mesh::ModelVertex,6> vertices;
        std::array<std::uint32_t,6> indices;
    } local{};
    assert(v.size()==local.vertices.size());
    for(unsigned i=0;i<v.size();++i) {
        const auto &point=v[i];
        local.vertices[i]={point.x,point.y,point.z,point.u,point.v,255,255,255,255};
        local.indices[i]=i;
    }
    auto mesh=buffer(device,sizeof local,At1VkBufferUsage_Vertex|At1VkBufferUsage_Index|At1VkBufferUsage_TransferDst);
    assert(at1VkUploadBuffer(device,mesh,0,&local,sizeof local));
    scene::Draw model{mips.group(),offsetof(decltype(local),indices)/sizeof(std::uint32_t),6};
    model.model={std::shared_ptr<At1VkBufferImpl>(mesh,at1VkBufferRelease),
                 {std::shared_ptr<At1VkDescriptorSetImpl>(group,at1VkDescriptorSetRelease),0}};
    auto encoder=at1VkBeginEncoding(device);assert(encoder);
    assert(!stock.encode(encoder,{target.view,depth.view},nullptr,0,{model}));
    assert(extended.encode(encoder,{target.view,depth.view},nullptr,0,{model}));
    vulkan_test::copy_to_buffer(encoder,target.texture,rb,{width,height,1},{0,pitch/4,height});
    auto submission=vulkan_test::submit_commands(device,encoder);
    const auto *pixels=reinterpret_cast<const Color *>(vulkan_test::readback_data(device,rb,pitch*height,submission));
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)assert(pixels[y*pitch/4+x]==green);
    at1VkEncoderRelease(encoder);at1VkBufferRelease(pb);

    at1VkBufferRelease(rb);at1VkBufferRelease(vb);
    std::cout<<"Shared native profiles: gated extended materials and actual mip-level readback\n";
}
} // namespace

int main() {
    const vulkan_test::DiagnosticDevice context;
    const auto device=context.device.get();
    auto info=At1VkDeviceInfo{};
    assert(at1VkDeviceGetInfo(device,&info)==At1VkStatus_Success);
    std::cout<<"Vulkan: "<<std::string_view(info.device.data,info.device.length)<<std::endl;
    for (const auto near:{NearDepth::small,NearDepth::large})
        for (const bool perspective:{false,true}) exercise(device,near,perspective);
    exercise_image_identity(device);
    exercise_shared_profiles(device);
    at1VkDevicePoll(device,true,nullptr);
    assert(!context.errors.load());
    std::cout<<"Native Painter: perspective-correct UV, all alpha comparisons, independent color/depth effects, both depth conventions, and legacy paint defaults\n";
}
