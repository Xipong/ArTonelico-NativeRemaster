#include "effect_test_device.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <utility>

namespace {
bool refuse_texture{}, refuse_vertex{};
}

extern "C" {
At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice, const At1VkTextureDescriptor *);
At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice device, const At1VkTextureDescriptor *desc) {
    if (std::exchange(refuse_texture, false)) {
        ++effect_test::texture_refusals;
        return nullptr;
    }
    return __real_at1VkDeviceCreateTexture(device, desc);
}
At1VkBuffer __real_at1VkDeviceCreateBuffer(At1VkDevice, const At1VkBufferDescriptor *);
At1VkBuffer __wrap_at1VkDeviceCreateBuffer(At1VkDevice device, const At1VkBufferDescriptor *desc) {
    if (refuse_vertex && (desc->usage & At1VkBufferUsage_Vertex)) {
        ++effect_test::vertex_refusals;
        return nullptr;
    }
    return __real_at1VkDeviceCreateBuffer(device, desc);
}
}

namespace effect_test {
unsigned texture_refusals{}, vertex_refusals{};

Attachment::Attachment(At1VkDevice device, unsigned w, unsigned h, At1VkTextureUsage extra_color_usage)
    : width(w), height(h) {
    auto desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {w, h, 1};
    desc.usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc | extra_color_usage;
    desc.format = gpu::Painter::color_format;
    color = at1VkDeviceCreateTexture(device, &desc);
    desc.usage = At1VkTextureUsage_DepthStencilAttachment | At1VkTextureUsage_CopySrc;
    desc.format = gpu::Painter::depth_format;
    depth = at1VkDeviceCreateTexture(device, &desc);
    assert(color && depth);
}

Attachment::~Attachment() {
    at1VkTextureRelease(color);
    at1VkTextureRelease(depth);
}

EffectDevice::EffectDevice(std::string_view label) {
    instance = at1VkCreateInstance(nullptr);
    assert(instance);

    auto desc = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.userdata1 = &errors;
    desc.uncapturedErrorCallbackInfo.callback = [](At1VkDevice, At1VkErrorType, At1VkStringView message, void *p) {
        ++*static_cast<std::atomic_uint *>(p);
        std::cerr.write(message.data,message.length) << '\n';
    };
    device = at1VkCreateDevice(instance,&desc);
    assert(device);
    auto info = AT1_VK_DEVICE_INFO_INIT;
    assert(at1VkDeviceGetInfo(device,&info)==At1VkStatus_Success);
    std::cout << label << " Vulkan: " << std::string_view(info.description.data,info.description.length) << '\n';
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
}

EffectDevice::~EffectDevice() {
    renderer.reset();
    clear.reset();
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
}

At1VkEncoder EffectDevice::begin(const Attachment &target) {
    auto encoder = at1VkBeginEncoding(device);
    assert(encoder && clear.encode(encoder, {target.color, target.depth, At1VkLoadOp_Clear,
                                             {17/255., 31/255., 47/255., 1}}, nullptr, 0, {}));
    return encoder;
}

Readback EffectDevice::read(At1VkEncoder encoder, const Attachment &target) {
    static_assert(sizeof(Pixel) == 4 && sizeof(float) == 4);
    const auto pitch = (target.width * 4 + 255) & ~255u;
    const std::uint64_t plane = std::uint64_t(pitch)*target.height;
    auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size = plane*2;
    desc.usage = At1VkBufferUsage_CopyDst;
    desc.memory = At1VkMemory_Readback;
    const auto buffer = at1VkDeviceCreateBuffer(device,&desc);
    assert(buffer);
    auto src = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    src.texture = target.color;
    dst.buffer = buffer;
    dst.layout.bytesPerRow = pitch;
    const At1VkExtent3D extent{target.width,target.height,1};
    at1VkEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    src.texture = target.depth;
    src.aspect = At1VkTextureAspect_DepthOnly;
    dst.layout.offset = plane;
    at1VkEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    const auto commands = at1VkEncoderFinish(encoder);
    assert(commands);
    const auto producing = at1VkSubmit(device, 1, &commands);
    assert(producing && at1VkDevicePoll(device,true,&producing));
    assert(at1VkBufferInvalidate(buffer,0,desc.size));
    const auto *raw = static_cast<const std::byte *>(at1VkBufferHostPointer(buffer));
    assert(raw);
    Readback result;
    result.color.resize(std::size_t(target.width)*target.height);
    result.depth.resize(result.color.size());
    for (unsigned y=0;y<target.height;++y) {
        const auto offset = std::size_t(y) * target.width;
        const auto *row = raw + std::size_t(y) * pitch;
        std::memcpy(result.color.data() + offset, row, target.width * sizeof(Pixel));
        std::memcpy(result.depth.data() + offset, row + plane, target.width * sizeof(float));
    }
    at1VkBufferRelease(buffer);
    at1VkCommandBufferRelease(commands);
    at1VkEncoderRelease(encoder);
    assert(errors.load()==0);
    return result;
}

// Surround the effect with ordinary scene work, including an opaque depth
// blocker. This detects a lost load, unordered composite or depth reset.
model::Group EffectDevice::marker(const model::ClipTransform &clip,int center,int depth) {
    model::Group group;
    group.surfaces.push_back({clip});
    auto white = std::make_shared<model::RgbaImage>(model::RgbaImage{1,1,{{255,255,255,255}}});
    group.images.push_back({60000,model::Image::Rgba{white}});
    const auto vertex = [&](int x,int y) {
        return model::SpriteVertex{clip.x16+16*x,clip.y16+16*y,depth,8,8};
    };
    group.passes.emplace_back(model::ImageQuad{0,60000,
        {vertex(center-3,0),vertex(center+3,0),vertex(center-3,clip.height),vertex(center+3,clip.height)},
        {{0,1,0,1},model::Material::Blend::source_over,{},true},{}});
    return group;
}

void EffectDevice::check_refusal(const model::Group &group, const gpu::EffectTarget &destination,
                                 bool fail_texture, bool fail_vertex) {
    // A fresh owner makes the intended allocation unavoidable.
    gpu::EffectRenderer refusing;
    assert(refusing.init(device,gpu::NearDepth::large));
    const auto old_textures = texture_refusals, old_vertices = vertex_refusals;
    refuse_texture = fail_texture;
    refuse_vertex = fail_vertex;
    const auto work = refusing.prepare(group,destination,{0,255,255});
    assert(!work && !refuse_texture);
    assert(!fail_texture || texture_refusals==old_textures+1);
    assert(!fail_vertex || vertex_refusals>old_vertices);
    refuse_vertex = false;
}
}
