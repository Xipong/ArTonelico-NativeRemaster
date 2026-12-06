#include <at1/vulkan.h>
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
template<auto Release>
struct ReleaseHandle {
    template<class T> void operator()(T *handle) const { Release(handle); }
};

template<class Handle, auto Release>
using Owned = std::unique_ptr<std::remove_pointer_t<Handle>, ReleaseHandle<Release>>;

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

At1VkStringView text(std::string_view value) {
    return {value.data(), value.size()};
}

struct BlitProbe {
    Owned<At1VkInstance, at1VkInstanceRelease> context;
    Owned<At1VkDevice, at1VkDeviceRelease> device;
    std::unique_ptr<vulkan_test::NativePipelineLayout> layout;
    Owned<At1VkRenderPipeline, at1VkRenderPipelineRelease> pipeline;
    Owned<At1VkRenderPipeline, at1VkRenderPipelineRelease> native_size, area;
    Owned<At1VkSampler, at1VkSamplerRelease> point_sampler;
    std::string name;

    explicit BlitProbe(const char *shader) {
        context.reset(at1VkCreateInstance(nullptr));
        require(bool(context), "cannot initialize Vulkan");
        auto desc = AT1_VK_DEVICE_DESCRIPTOR_INIT;
        desc.preference = At1VkDevicePreference_LowPower;
        device.reset(at1VkCreateDevice(context.get(), &desc));
        require(bool(device), "create Vulkan device");
        auto info = AT1_VK_DEVICE_INFO_INIT;
        require(at1VkDeviceGetInfo(device.get(), &info) == At1VkStatus_Success, "device identity");
        name.assign(info.device.data, info.device.length);

        auto module_desc = AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.code = text(shader);
        Owned<At1VkShaderModule, at1VkShaderModuleRelease> module(
            at1VkCompileShader(device.get(), &module_desc));
        require(bool(module), "blit shader compilation failed");
        auto color = AT1_VK_COLOR_TARGET_STATE_INIT;
        color.format = At1VkTextureFormat_RGBA8Unorm;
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
        pipeline_desc.vertex.entryPoint = text("vs_area");
        fragment.entryPoint = text("fs_area");
        area.reset(at1VkDeviceCreateRenderPipeline(device.get(), &pipeline_desc));
        auto sampler = AT1_VK_SAMPLER_DESCRIPTOR_INIT;
        sampler.minFilter = sampler.magFilter = At1VkFilterMode_Nearest;
        sampler.addressModeU = sampler.addressModeV = At1VkAddressMode_ClampToEdge;
        point_sampler.reset(at1VkDeviceCreateSampler(device.get(), &sampler));
        require(pipeline && native_size && area && point_sampler, "blit programs or sampler unavailable");
    }

    Owned<At1VkTexture, at1VkTextureRelease> texture(At1VkExtent3D size, At1VkTextureUsage usage) {
        auto desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.format = At1VkTextureFormat_RGBA8Unorm;
        Owned<At1VkTexture, at1VkTextureRelease> handle(at1VkDeviceCreateTexture(device.get(), &desc));
        require(bool(handle), "texture allocation failed");
        return handle;
    }

    Owned<At1VkBuffer, at1VkBufferRelease> buffer(std::size_t size, At1VkBufferUsage usage,
                                                    const void *data = nullptr,At1VkMemory memory=At1VkMemory_Device) {
        auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = usage;
        desc.memory=data ? At1VkMemory_Upload : memory;
        Owned<At1VkBuffer, at1VkBufferRelease> handle(at1VkDeviceCreateBuffer(device.get(), &desc));
        require(bool(handle), "buffer allocation failed");
        if (data) {
            auto *mapped = at1VkBufferHostPointer(handle.get());
            require(mapped, "map blit input");
            std::memcpy(mapped, data, size);
            require(at1VkBufferFlush(handle.get(),0,size),"publish blit input");
        }
        return handle;
    }

    void render(const void *fields, const BlitParams &params,
                const std::uint32_t *scissor, std::uint8_t *out, bool general) {
        const auto sw = params.source_width, sh = params.source_height;
        const auto w=params.target_width,h=params.target_height;
        const std::size_t field_bytes = std::size_t(sw) * sh * 4;
        const At1VkExtent3D size{w, h, 1};
        const auto uniform=blit_uniform(params);
        auto params_gpu = buffer(sizeof uniform, At1VkBufferUsage_Uniform, &uniform);
        const At1VkExtent3D source_size{sw,sh,1};
        auto uploaded=texture(source_size,At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding);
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

        auto target = texture(size, At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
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
            const auto mode=general ? BlitPipeline::general : params.pipeline();
            at1VkRenderPassSetPipeline(pass, mode==BlitPipeline::native_size ? native_size.get() :
                mode==BlitPipeline::fractional_area ? area.get() : pipeline.get());
            at1VkRenderPassSetDescriptorSet(pass, 0, group.get(), 0, nullptr);
            if (scissor)
                at1VkRenderPassSetScissorRect(pass, scissor[0], scissor[1], scissor[2], scissor[3]);
            at1VkRenderPassDraw(pass, 3, 1, 0, 0);
            at1VkRenderPassEnd(pass);
        }

        const std::uint32_t row = w * 4;
        const std::uint32_t pitch = (row + 255) & ~255u;
        const std::size_t bytes = std::size_t(pitch) * h;
        auto readback = buffer(bytes,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
        auto src = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = target.get();
        auto dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = readback.get();
        dst.layout = {0, pitch, h};
        at1VkEncoderCopyTextureToBuffer(encoder.get(), &src, &dst, &size);
        Owned<At1VkCommandBuffer, at1VkCommandBufferRelease> commands(at1VkEncoderFinish(encoder.get()));
        require(bool(commands), "finish blit pass and copy");
        const auto recorded = commands.get();
        const auto producing=at1VkSubmit(device.get(),1,&recorded);
        require(producing!=0,"submit blit");
        at1VkDevicePoll(device.get(),true,&producing);
        require(at1VkBufferInvalidate(readback.get(),0,bytes),"invalidate blit readback");
        const auto *data=static_cast<const std::uint8_t *>(at1VkBufferHostPointer(readback.get()));
        require(data, "read blit results");
        for (std::uint32_t y = 0; y < h; ++y)
            std::memcpy(out + std::size_t(row) * y, data + std::size_t(pitch) * y, row);
    }
};

std::string error;
}

extern "C" {
BlitProbe *blit_open(const char *shader) {
    try { return new BlitProbe(shader); }
    catch (const std::exception &e) { error = e.what(); return nullptr; }
}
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
              const std::uint32_t *scissor, std::uint8_t *out, int general) {
    try { probe->render(fields, *params, scissor, out, general != 0); return 1; }
    catch (const std::exception &e) { error = e.what(); return 0; }
}
}
