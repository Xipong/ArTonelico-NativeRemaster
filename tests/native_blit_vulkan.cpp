#include "vulkan_offscreen.hpp"
#include "native_pipeline_layout.hpp"
#include "../upstream/runtime/runtime/include/ps2/presentation_blit.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
using namespace ps2::native_video;
using namespace vulkan_test;

struct BlitProbe : Gpu {
    std::unique_ptr<vulkan_test::NativePipelineLayout> layout;
    Owned<At1VkRenderPipeline, at1VkRenderPipelineRelease> pipeline;
    Owned<At1VkRenderPipeline, at1VkRenderPipelineRelease> native_size, area, double_area;
    Owned<At1VkSampler, at1VkSamplerRelease> point_sampler;
    At1VkTextureFormat output_format;
    explicit BlitProbe(At1VkTextureFormat format=At1VkTextureFormat_RGBA8Unorm)
        : Gpu("vulkan"),output_format(format) {
        Owned<At1VkShaderModule, at1VkShaderModuleRelease> module(
            at1VkLoadShaderProgram(device.get(), At1VkShaderProgram_Blit));
        require(bool(module), "load shipping blit program");
        auto color = AT1_VK_COLOR_TARGET_STATE_INIT;
        color.format = output_format;
        auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module = module.get();
        fragment.entryPoint = text("fs");
        fragment.targetCount = 1;
        fragment.targets = &color;
        auto pipeline_desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipeline_desc.vertex.module = module.get();
        pipeline_desc.vertex.entryPoint = text("vs");
        pipeline_desc.fragment = &fragment;
        pipeline_desc.primitive.topology = At1VkPrimitiveTopology_TriangleList;
        layout.reset(new vulkan_test::NativePipelineLayout(device.get(),{{
            vulkan_test::binding(0,At1VkDescriptor_Sampler),
            vulkan_test::binding(1,At1VkDescriptor_UniformBuffer),
            vulkan_test::binding(2,At1VkDescriptor_SampledImage)}}));
        pipeline_desc.layout=layout->value;
        pipeline.reset(at1VkDeviceCreateRenderPipeline(device.get(), &pipeline_desc));
        fragment.entryPoint = text("fs_native_size");
        native_size.reset(at1VkDeviceCreateRenderPipeline(device.get(), &pipeline_desc));
        fragment.entryPoint = text("fs_double_area");
        double_area.reset(at1VkDeviceCreateRenderPipeline(device.get(), &pipeline_desc));
        pipeline_desc.vertex.entryPoint = text("vs_area");
        fragment.entryPoint = text("fs_area");
        area.reset(at1VkDeviceCreateRenderPipeline(device.get(), &pipeline_desc));
        auto sampler = AT1_VK_SAMPLER_DESCRIPTOR_INIT;
        sampler.minFilter = sampler.magFilter = At1VkFilterMode_Nearest;
        sampler.addressModeU = sampler.addressModeV = At1VkAddressMode_ClampToEdge;
        point_sampler.reset(at1VkDeviceCreateSampler(device.get(), &sampler));
        require(pipeline && native_size && area && double_area && point_sampler, "blit programs or sampler unavailable");
    }

    void render(const void *fields, const BlitParams &params,
                const std::uint32_t *scissor, const std::uint32_t *drawable, std::uint8_t *out, bool general) {
        const auto sw = params.source_width, sh = params.source_height;
        const auto w=params.target_width,h=params.target_height;
        const std::size_t field_bytes = std::size_t(sw) * sh * 4;
        const At1VkExtent3D size{drawable ? drawable[0] : w, drawable ? drawable[1] : h, 1};
        require(size.width >= w && size.height >= h,"viewport outside test drawable");
        const auto uniform=blit_uniform(params);
        auto params_gpu = buffer(sizeof uniform, At1VkBufferUsage_Uniform, &uniform);
        const At1VkExtent3D source_size{sw,sh,1};
        auto uploaded=texture(source_size, At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding);
        auto destination=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture=uploaded.get();
        const At1VkTexelCopyBufferLayout rows{0,sw*4,sh};
        at1VkUploadTexture(device.get(),&destination,fields,field_bytes,&rows,&source_size);
        Owned<At1VkTexture,at1VkTextureRelease> source_view(at1VkTextureAddRef(uploaded.get()));
        require(bool(source_view),"blit input view");
        std::array<At1VkDescriptorSetEntry,3> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                                                       AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=1;entries[0].buffer=params_gpu.get();
        entries[1].binding=2;entries[1].textureView=source_view.get();
        entries[2].binding=0;entries[2].sampler=point_sampler.get();
        auto group_desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        group_desc.layout = layout->groups[0];
        group_desc.entryCount = entries.size();
        group_desc.entries = entries.data();
        Owned<At1VkDescriptorSet, at1VkDescriptorSetRelease> group(
            at1VkDeviceCreateDescriptorSet(device.get(), &group_desc));
        require(bool(group), "blit bind group creation");

        auto target = texture(size, output_format, At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
        Owned<At1VkTexture, at1VkTextureRelease> target_view(
            at1VkTextureAddRef(target.get()));
        Owned<At1VkEncoder, at1VkEncoderRelease> encoder(at1VkBeginEncoding(device.get()));
        require(target_view && encoder, "offscreen blit view and encoder");
        auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target_view.get();
        color.loadOp = At1VkLoadOp_Clear;
        color.storeOp = At1VkStoreOp_Store;
        auto desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachments = &color;
        desc.colorAttachmentCount = 1;
        {
            const auto pass = at1VkEncoderBeginRenderPass(encoder.get(), &desc);
            require(bool(pass), "begin blit pass");
            if (drawable)
                at1VkRenderPassSetViewport(pass,float((size.width-w)/2),float((size.height-h)/2),float(w),float(h),0.f,1.f);
            const bool unorm8=output_format==At1VkTextureFormat_RGBA8Unorm || output_format==At1VkTextureFormat_BGRA8Unorm;
            const auto mode=general ? BlitPipeline::general : params.pipeline(unorm8,size.width,size.height);
            at1VkRenderPassSetPipeline(pass, mode==BlitPipeline::point_sample ? native_size.get() :
                mode==BlitPipeline::fractional_area ? area.get() :
                mode==BlitPipeline::double_area ? double_area.get() : pipeline.get());
            at1VkRenderPassSetDescriptorSet(pass, 0, group.get(), 0, nullptr);
            if (scissor)
                at1VkRenderPassSetScissorRect(pass, scissor[0], scissor[1], scissor[2], scissor[3]);
            at1VkRenderPassDraw(pass, 3, 1, 0, 0);
            at1VkRenderPassEnd(pass);
        }

        read_texture(encoder.get(), target.get(), size.width, size.height, out);
    }
};

std::string error;
}

extern "C" {
BlitProbe *blit_open_format(int bgra, int srgb) {
    try { return new BlitProbe(srgb ? (bgra ? At1VkTextureFormat_BGRA8UnormSrgb : At1VkTextureFormat_RGBA8UnormSrgb)
                                    : (bgra ? At1VkTextureFormat_BGRA8Unorm : At1VkTextureFormat_RGBA8Unorm)); }
    catch (const std::exception &e) { error = e.what(); return nullptr; }
}
BlitProbe *blit_open() { return blit_open_format(0,0); }
void blit_close(BlitProbe *probe) { delete probe; }
const char *blit_adapter(BlitProbe *probe) { return probe->name.c_str(); }
const char *blit_error() { return error.c_str(); }
// Invoke exactly the production projection, then compare the affected pixels
// with an independent full-frame render in the Python probe.
int blit_project_region(const BlitParams *params, const std::uint32_t *source,
                        std::uint32_t *scissor) {
    const auto crop=project_affected_region(*params,{source[0],source[1],source[2],source[3]},
        {0,0,params->target_width,params->target_height});
    const auto rect=crop.rect.array();
    std::copy(rect.begin(),rect.end(),scissor);
    if (!crop.bounded()) return 0;
    return crop.draws() ? 2 : 1;
}
int blit_read(BlitProbe *probe, const void *fields, const BlitParams *params,
              const std::uint32_t *scissor, const std::uint32_t *drawable, std::uint8_t *out, int general) {
    try { probe->render(fields, *params, scissor, drawable, out, general != 0); return 1; }
    catch (const std::exception &e) { error = e.what(); return 0; }
}
}
