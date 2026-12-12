#include "effect_test_device.hpp"

#include <cassert>
#include <cstdlib>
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
    // A mesh uploads vertices. A procedural sprite uploads only its vertex uniforms.
    if (refuse_vertex && (desc->usage & (At1VkBufferUsage_Vertex | At1VkBufferUsage_Uniform))) {
        ++effect_test::vertex_refusals;
        return nullptr;
    }
    return __real_at1VkDeviceCreateBuffer(device, desc);
}
}

namespace effect_test {
unsigned texture_refusals{}, vertex_refusals{};

Mismatches mismatches(const Readback &expected, const Readback &actual) {
    assert(expected.color.size() == actual.color.size() && expected.depth.size() == actual.depth.size());
    assert(expected.color.size() == expected.depth.size());
    Mismatches result;
    for (std::size_t i=0; i<expected.color.size(); ++i) {
        result.color += expected.color[i] != actual.color[i];
        result.depth += expected.depth[i] != actual.depth[i];
    }
    return result;
}

bool check_pixels(std::string_view family, unsigned index, bool wide, const Readback &background,
                  const Readback &expected, const Readback &actual) {
    if (expected != actual) {
        const auto [colors, depths] = mismatches(expected, actual);
        std::cerr << family << " readback case=" << index << " wide=" << wide << " rgba=" << colors
                  << " depth=" << depths << '\n';
        std::abort();
    }
    // The surrounding depth writer must survive every admitted effect.
    for (std::size_t i=0; i<background.depth.size(); ++i) if (background.depth[i]>0) {
        assert(actual.depth[i] == background.depth[i]);
        assert(actual.color[i] == background.color[i]);
    }
    return expected.color != background.color;
}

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
    auto info = AT1_VK_DEVICE_INFO_INIT;
    assert(at1VkDeviceGetInfo(device,&info)==At1VkStatus_Success);
    std::cout << label << " Vulkan: " << std::string_view(info.description.data,info.description.length) << '\n';
    assert(renderer.init(device,gpu::NearDepth::large));
    assert(clear.init(device,gpu::NearDepth::large));
}

At1VkEncoder EffectDevice::begin(const Attachment &target) {
    auto encoder = at1VkBeginEncoding(device);
    assert(encoder && clear.encode(encoder, {target.color, target.depth, At1VkLoadOp_Clear,
                                             {17/255., 31/255., 47/255., 1}}, nullptr, 0, {}));
    return encoder;
}

Readback EffectDevice::read(At1VkEncoder encoder, const Attachment &target) {
    vulkan_test::Owned<At1VkEncoder, at1VkEncoderRelease> owner(encoder);
    auto result = vulkan_test::read_attachments<Pixel>(device, encoder, target.width, target.height,
                                                      target.color, target.depth);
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
