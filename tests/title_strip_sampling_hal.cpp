#include "hal_offscreen.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

namespace {
using namespace hal_test;
using U32 = std::uint32_t;
using View = Owned<At1HalTextureView, at1HalTextureViewRelease>;
using Group = Owned<At1HalDescriptorSet, at1HalDescriptorSetRelease>;
constexpr unsigned strip_width = 640, strip_height = 32, strips = 14;
constexpr unsigned source_height = strip_height * strips, pitch = 1024;

struct Vertex {
    float x, y, z;
    float r, g, b, a;
    float s, t, q;
    float fog;
    U32 setup;
};

U32 picture(unsigned x, unsigned y) {
    return ((x * 3 + y * 7) % 200 + 20)
        | ((x * 2 + y * 11) % 211 + 10) << 8
        | ((x * 5 + y * 3) % 199 + 30) << 16
        | 128u << 24;
}

struct Probe {
    Gpu gpu{"vulkan"};
    Owned<At1HalRenderPipeline, at1HalRenderPipelineRelease> pipeline;
    Owned<At1HalDescriptorSetLayout, at1HalDescriptorSetLayoutRelease> layout;
    std::array<std::array<View, strips>, 2> source;
    std::array<Owned<At1HalSampler, at1HalSamplerRelease>,2> samplers;
    View dummy_color, dummy_depth;

    explicit Probe(std::string_view shader) {
        auto source_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        source_desc.code = text(shader);
        const Owned<At1HalShaderModule, at1HalShaderModuleRelease> module(
            at1HalCompileShader(gpu.device.get(), &source_desc));
        require(bool(module), "compile shipping scene shader");

        constexpr std::array<At1HalVertexFormat, 6> formats{
            At1HalVertexFormat_Float32x2, At1HalVertexFormat_Float32, At1HalVertexFormat_Float32x4,
            At1HalVertexFormat_Float32x3, At1HalVertexFormat_Float32, At1HalVertexFormat_Uint32,
        };
        constexpr std::array offsets{
            offsetof(Vertex,x), offsetof(Vertex,z), offsetof(Vertex,r),
            offsetof(Vertex,s), offsetof(Vertex,fog), offsetof(Vertex,setup),
        };
        std::array<At1HalVertexAttribute, formats.size()> attributes;
        for (unsigned i = 0; i < attributes.size(); ++i) {
            attributes[i] = AT1_HAL_VERTEX_ATTRIBUTE_INIT;
            attributes[i].format = formats[i];
            attributes[i].offset = offsets[i];
            attributes[i].shaderLocation = i;
        }
        auto vertices = AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT;
        vertices.stepMode = At1HalVertexStepMode_Vertex;
        vertices.arrayStride = sizeof(Vertex);
        vertices.attributeCount = attributes.size();
        vertices.attributes = attributes.data();
        std::array colors{AT1_HAL_COLOR_TARGET_STATE_INIT, AT1_HAL_COLOR_TARGET_STATE_INIT};
        colors[0].format = At1HalTextureFormat_RGBA8Unorm;
        colors[1].format = At1HalTextureFormat_R32Uint;
        colors[1].writeMask = At1HalColorWriteMask_None;
        auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
        fragment.module = module.get();
        fragment.entryPoint = text("fs");
        fragment.targetCount = colors.size();
        fragment.targets = colors.data();
        auto desc = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module = module.get();
        desc.vertex.entryPoint = text("vs");
        desc.vertex.bufferCount = 1;
        desc.vertex.buffers = &vertices;
        desc.fragment = &fragment;
        desc.primitive.topology = At1HalPrimitiveTopology_TriangleList;
        constexpr std::array<unsigned,7> numbers{0,2,4,5,6,7,8};
        std::array<At1HalDescriptorSetLayoutEntry,numbers.size()> bindings;
        for(unsigned i=0;i<bindings.size();++i) {
            bindings[i]=AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
            bindings[i].binding=numbers[i];bindings[i].visibility=At1HalShaderStage_Fragment;
        }
        bindings[0].visibility=At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
        bindings[0].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
        bindings[1].visibility=At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
        bindings[1].buffer.type=At1HalBufferBindingType_Uniform;
        for(unsigned i : {2u,4u,5u,6u}) {
            bindings[i].texture.sampleType=i==6 ? At1HalTextureSampleType_Uint : At1HalTextureSampleType_Float;
            bindings[i].texture.viewDimension=At1HalTextureViewDimension_2D;
        }
        bindings[3].sampler.type=At1HalSamplerBindingType_Filtering;
        auto group_descriptor=AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        group_descriptor.entryCount=bindings.size();group_descriptor.entries=bindings.data();
        layout.reset(at1HalDeviceCreateDescriptorSetLayout(gpu.device.get(),&group_descriptor));
        require(bool(layout), "scene bind group layout");
        const auto group_layout=layout.get();
        auto layout_descriptor=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout_descriptor.descriptorSetLayoutCount=1;layout_descriptor.descriptorSetLayouts=&group_layout;
        layout_descriptor.pushConstantBytes=AT1_HAL_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
        const Owned<At1HalPipelineLayout,at1HalPipelineLayoutRelease> pipeline_layout(
            at1HalDeviceCreatePipelineLayout(gpu.device.get(),&layout_descriptor));
        require(bool(pipeline_layout), "scene pipeline layout");
        desc.layout=pipeline_layout.get();desc.nativeRaster=true;
        pipeline.reset(at1HalDeviceCreateRenderPipeline(gpu.device.get(), &desc));
        require(bool(pipeline), "create shipping scene pipeline");
        for(unsigned clamp=0;clamp<samplers.size();++clamp) {
            auto sampler_descriptor=AT1_HAL_SAMPLER_DESCRIPTOR_INIT;
            sampler_descriptor.magFilter=sampler_descriptor.minFilter=At1HalFilterMode_Linear;
            sampler_descriptor.addressModeU=sampler_descriptor.addressModeV=
                clamp ? At1HalAddressMode_ClampToEdge : At1HalAddressMode_Repeat;
            samplers[clamp].reset(at1HalDeviceCreateSampler(gpu.device.get(),&sampler_descriptor));
            require(bool(samplers[clamp]), "native decoded strip sampler");
        }

        const auto color = gpu.texture({1,1,1}, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_TextureBinding);
        const auto depth = gpu.texture({1,1,1}, At1HalTextureFormat_R32Uint, At1HalTextureUsage_TextureBinding);
        dummy_color.reset(at1HalTextureCreateView(color.get(), nullptr));
        dummy_depth.reset(at1HalTextureCreateView(depth.get(), nullptr));
        require(dummy_color && dummy_depth, "scene unused attachments");

        for (unsigned padded = 0; padded < 2; ++padded) {
            const unsigned rows = padded ? 64 : strip_height;
            std::vector<U32> words(pitch * rows);
            for (unsigned strip = 0; strip < strips; ++strip) {
                for (unsigned y = 0; y < rows; ++y)
                    for (unsigned x = 0; x < pitch; ++x)
                        words[y * pitch + x] = !padded && x >= strip_width ? 0x8000ff00u
                            : picture(std::min(x, strip_width - 1),
                                      strip * strip_height + (y == 63 ? 0 : std::min(y, strip_height - 1)));
                const At1HalExtent3D extent{pitch,rows,1};
                const auto texture=gpu.texture(extent,At1HalTextureFormat_RGBA8Unorm,
                    At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst);
                auto destination=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;destination.texture=texture.get();
                const At1HalTexelCopyBufferLayout image_layout{0,pitch*4,rows};
                at1HalUploadTexture(gpu.device.get(),&destination,words.data(),words.size()*sizeof(U32),
                    &image_layout,&extent);
                source[padded][strip].reset(at1HalTextureCreateView(texture.get(),nullptr));
                require(bool(source[padded][strip]), "native decoded strip view");
            }
        }
    }

    std::vector<U32> render(unsigned width, unsigned height, bool linear, bool clamp,
                            bool mirrored, bool clipped, bool bounded, bool padded) const {
        std::array<U32,60> setup{};
        setup[0] = 2048u | 2u | 16u | 8192u | (linear ? 16384u : 0u);
        setup[7] = (1u << 20) | (clamp ? (1u << 24) | (1u << 26) : 0u);
        setup[14] = 1; // CT24
        setup[15] = 10 | ((padded ? 6u : 5u) << 8);
        setup[20] = 128;
        if (bounded) {
            setup[41] = 32;
            setup[42] = (strip_width - 1) << 16;
            setup[43] = (strip_height - 1) << 16;
        }
        const std::array<float,4> viewport{strip_width, source_height, float(height), 1.f};
        const auto setup_buffer = gpu.buffer(sizeof setup, At1HalBufferUsage_Storage, setup.data());
        const auto viewport_buffer = gpu.buffer(sizeof viewport, At1HalBufferUsage_Uniform, viewport.data());
        std::array<Group, strips> groups;
        std::vector<Vertex> vertices;
        vertices.reserve(strips * 6);
        for (unsigned strip = 0; strip < strips; ++strip) {
            const float top = float(strip * strip_height);
            const float v_start = mirrored ? 504.f : 8.f;
            const float v_end = mirrored ? -8.f : 520.f;
            const Vertex a{0.f,top,0.f,128,128,128,128,8.f,v_start,1.f,0,0};
            const Vertex b{strip_width,top,0.f,128,128,128,128,10248.f,v_start,1.f,0,0};
            const Vertex c{0.f,top+strip_height,0.f,128,128,128,128,8.f,v_end,1.f,0,0};
            const Vertex d{strip_width,top+strip_height,0.f,128,128,128,128,10248.f,v_end,1.f,0,0};
            vertices.insert(vertices.end(), {a,b,c,c,b,d});
            constexpr std::array<unsigned,7> bindings{0,2,4,5,6,7,8};
            std::array<At1HalDescriptorSetEntry,bindings.size()> entries;
            for (unsigned i = 0; i < entries.size(); ++i) {
                entries[i] = AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT;
                entries[i].binding = bindings[i];
            }
            entries[0].buffer = setup_buffer.get();
            entries[1].buffer = viewport_buffer.get();
            entries[2].textureView = source[padded][strip].get();
            entries[3].sampler = samplers[clamp].get();
            entries[4].textureView = dummy_color.get();
            entries[5].textureView = dummy_color.get();
            entries[6].textureView = dummy_depth.get();
            auto desc = AT1_HAL_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout = layout.get();
            desc.entryCount = entries.size();
            desc.entries = entries.data();
            groups[strip].reset(at1HalDeviceCreateDescriptorSet(gpu.device.get(), &desc));
            require(bool(groups[strip]), "scene bind group");
        }
        const auto vertex = gpu.buffer(vertices.size() * sizeof(Vertex), At1HalBufferUsage_Vertex, vertices.data());
        const auto color = gpu.texture({width,height,1}, At1HalTextureFormat_RGBA8Unorm,
            At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
        const auto depth = gpu.texture({width,height,1}, At1HalTextureFormat_R32Uint, At1HalTextureUsage_RenderAttachment);
        const View color_view(at1HalTextureCreateView(color.get(), nullptr));
        const View depth_view(at1HalTextureCreateView(depth.get(), nullptr));
        const Owned<At1HalEncoder, at1HalEncoderRelease> encoder(at1HalBeginEncoding(gpu.device.get()));
        require(color_view && depth_view && encoder, "scene output views and encoder");
        std::array attachments{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT, AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        attachments[0].view = color_view.get();
        attachments[0].loadOp = At1HalLoadOp_Clear;
        attachments[0].storeOp = At1HalStoreOp_Store;
        attachments[0].clearValue = {0,0,0,1};
        attachments[1].view = depth_view.get();
        attachments[1].loadOp = At1HalLoadOp_Clear;
        attachments[1].storeOp = At1HalStoreOp_Discard;
        auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachmentCount = attachments.size();
        desc.colorAttachments = attachments.data();
        {
            const Owned<At1HalRenderPass, at1HalRenderPassRelease> pass(
                at1HalEncoderBeginRenderPass(encoder.get(), &desc));
            require(bool(pass), "begin scene render pass");
            at1HalRenderPassSetPipeline(pass.get(), pipeline.get());
            if (clipped) at1HalRenderPassSetScissorRect(pass.get(), 17*2, 5*2, (612-17)*2, (443-5)*2);
            at1HalRenderPassSetVertexBuffer(pass.get(), 0, vertex.get(), 0, AT1_HAL_WHOLE_SIZE);
            for (unsigned strip = 0; strip < strips; ++strip) {
                at1HalRenderPassSetDescriptorSet(pass.get(), 0, groups[strip].get(), 0, nullptr);
                at1HalRenderPassDraw(pass.get(), 6, 1, strip * 6, 0);
            }
            at1HalRenderPassEnd(pass.get());
        }
        std::vector<U32> output(std::size_t(width) * height);
        gpu.read_texture(encoder.get(), color.get(), width, height, reinterpret_cast<std::uint8_t *>(output.data()));
        return output;
    }
};

void check(const Probe &probe, unsigned width, unsigned height, bool linear, bool clamp,
           bool mirrored = false, bool clipped = false) {
    const auto before = probe.render(width, height, linear, clamp, mirrored, clipped, false, false);
    const auto after = probe.render(width, height, linear, clamp, mirrored, clipped, true, false);
    const auto expected = probe.render(width, height, linear, clamp, mirrored, clipped, false, true);
    const auto difference = std::mismatch(after.begin(), after.end(), expected.begin());
    if (difference.first != after.end()) {
        const auto index = difference.first - after.begin();
        std::cerr << "reference mismatch at " << index % width << ',' << index / width << ": "
                  << std::hex << *difference.first << " != " << *difference.second << '\n';
        throw std::runtime_error("strip differs from independently padded scene texture");
    }
    unsigned bad_before = 0;
    constexpr double edge = 1.0 / 64;
    for (unsigned y = 0; y < height; ++y) {
        const double logical_y = (y + .5) * source_height / height;
        const double local = std::fmod(logical_y, strip_height);
        for (unsigned x = 0; x < width; ++x) {
            const auto index = std::size_t(y) * width + x;
            const bool changed = before[index] != after[index];
            bad_before += changed;
            const double logical_x = (x + .5) * strip_width / width;
            if (logical_x < strip_width-1-edge && local > edge && local < strip_height-1-edge)
                require(!changed, "strip sampling changed in the interior");
            if (clipped && (x < 34 || x >= 1224 || y < 10 || y >= 886))
                require(after[index] == 0xff000000u, "strip draw escaped scissor");
        }
    }
    require(bad_before > 100, "unbounded negative control did not expose the poison edge");
    std::cout << "{\"extent\":[" << width << ',' << height << "],\"linear\":" << linear
        << ",\"clamp\":" << clamp << ",\"mirrored_v\":" << mirrored << ",\"scissor\":" << clipped
        << ",\"pixels\":" << after.size() << ",\"bad_pixels_before\":" << bad_before
        << ",\"bad_pixels_after\":0,\"max_rgba_error_after\":0,\"interior_byte_identical\":true}\n";
}
}

int main(int argc, char **argv) try {
    require(argc == 2, "expected path to shipping scene WGSL");
    std::ifstream source(argv[1]);
    const std::string shader{std::istreambuf_iterator<char>(source), {}};
    require(source.is_open() && !shader.empty(), "read scene WGSL");
    const Probe probe(shader);
    std::cout << probe.gpu.name << '\n' << std::boolalpha;
    for (const auto [w,h] : {std::array{1924u,1436u},std::array{2557u,1439u}})
        for (bool linear : {false,true})
            for (bool clamp : {false,true})
                check(probe,w,h,linear,clamp);
    for (bool linear : {false,true}) check(probe,1280,896,linear,false,true,true);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
