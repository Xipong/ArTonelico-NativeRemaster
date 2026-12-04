#include "vulkan_offscreen.hpp"
#include "at1_window_ui.hpp"

#include <array>
#include <map>

namespace {
using namespace vulkan_test;

struct WindowProbe {
    Gpu gpu;
    Owned<At1VkDescriptorSetLayout, at1VkDescriptorSetLayoutRelease> layout;
    Owned<At1VkPipelineLayout, at1VkPipelineLayoutRelease> pipeline_layout;
    std::map<std::pair<std::string, At1VkTextureFormat>,
             Owned<At1VkRenderPipeline, at1VkRenderPipelineRelease>> pipelines;

    explicit WindowProbe(const char *backend) : gpu(backend) {
        std::array<At1VkDescriptorSetLayoutEntry, 3> entries;
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            entries[i] = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
            entries[i].binding = i;
            entries[i].visibility = i == 2 ? At1VkShaderStage_Fragment
                : At1VkShaderStage_Vertex | At1VkShaderStage_Fragment;
            entries[i].kind = i ? At1VkBinding_ReadOnlyStorageBuffer
                : At1VkBinding_UniformBuffer;
        }
        entries[0].minBindingSize = 16;
        auto binds = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        binds.entryCount = entries.size();
        binds.entries = entries.data();
        layout.reset(at1VkDeviceCreateDescriptorSetLayout(gpu.device.get(), &binds));
        require(bool(layout), "window UI bind group layout");
        const auto bind_group = layout.get();
        auto desc = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        desc.descriptorSetLayoutCount = 1;
        desc.descriptorSetLayouts = &bind_group;
        pipeline_layout.reset(at1VkDeviceCreatePipelineLayout(gpu.device.get(), &desc));
        require(bool(pipeline_layout), "window UI pipeline layout");
    }

    At1VkRenderPipeline pipeline(const char *shader, At1VkTextureFormat format) {
        auto [entry, inserted] = pipelines.try_emplace({shader, format});
        if (inserted) {
            auto shader_desc = AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
            shader_desc.code = text(shader);
            Owned<At1VkShaderModule, at1VkShaderModuleRelease> module(
                at1VkCompileShader(gpu.device.get(), &shader_desc));
            require(bool(module), "compile window UI shader");
            auto blend = AT1_VK_BLEND_STATE_INIT;
            blend.color = {At1VkBlendOperation_Add, At1VkBlendFactor_SrcAlpha,
                           At1VkBlendFactor_OneMinusSrcAlpha};
            blend.alpha = {At1VkBlendOperation_Add, At1VkBlendFactor_One,
                           At1VkBlendFactor_OneMinusSrcAlpha};
            auto color = AT1_VK_COLOR_TARGET_STATE_INIT;
            color.format = format;
            color.blend = &blend;
            auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
            fragment.module = module.get();
            fragment.entryPoint = text("fs");
            fragment.targetCount = 1;
            fragment.targets = &color;
            auto desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
            desc.layout = pipeline_layout.get();
            desc.vertex.module = module.get();
            desc.vertex.entryPoint = text("vs");
            desc.fragment = &fragment;
            desc.primitive.topology = At1VkPrimitiveTopology_TriangleList;
            entry->second.reset(at1VkDeviceCreateRenderPipeline(gpu.device.get(), &desc));
        }
        require(bool(entry->second), "window UI pipeline");
        return entry->second.get();
    }

    void draw(const char *shader, bool bgra, const float *surface, unsigned width, unsigned height,
              const void *draws, std::size_t draw_bytes, const void *atlas, std::size_t atlas_bytes,
              const std::uint32_t *scissor, std::uint32_t first_instance, std::uint8_t *out) {
        constexpr auto draw_size = sizeof(at1::window_ui::Draw);
        require(draw_bytes && draw_bytes % draw_size == 0, "window UI draw packet byte count");
        const auto format = bgra ? At1VkTextureFormat_BGRA8Unorm : At1VkTextureFormat_RGBA8Unorm;
        const auto render = pipeline(shader, format);
        const std::array buffers{
            gpu.buffer(4 * sizeof(float), At1VkBufferUsage_Uniform, surface),
            gpu.buffer(draw_bytes, At1VkBufferUsage_Storage, draws),
            gpu.buffer(atlas_bytes, At1VkBufferUsage_Storage, atlas),
        };
        std::array<At1VkDescriptorSetEntry, 3> entries;
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            entries[i] = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
            entries[i].binding = i;
            entries[i].buffer = buffers[i].get();
        }
        auto binds = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        binds.layout = layout.get();
        binds.entryCount = entries.size();
        binds.entries = entries.data();
        const Owned<At1VkDescriptorSet, at1VkDescriptorSetRelease> group(
            at1VkDeviceCreateDescriptorSet(gpu.device.get(), &binds));
        require(bool(group), "window UI bind group");
        auto target = gpu.texture({width, height, 1}, format,
            At1VkTextureUsage_RenderAttachment | At1VkTextureUsage_CopySrc);
        const Owned<At1VkTextureView, at1VkTextureViewRelease> view(
            at1VkTextureCreateView(target.get()));
        const Owned<At1VkEncoder, at1VkEncoderRelease> encoder(at1VkBeginEncoding(gpu.device.get()));
        require(view && encoder, "window UI target view and encoder");
        auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view.get();
        color.loadOp = At1VkLoadOp_Clear;
        color.storeOp = At1VkStoreOp_Store;
        auto pass_desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;
        pass_desc.colorAttachments = &color;
        {
            const Owned<At1VkRenderPass, at1VkRenderPassRelease> pass(
                at1VkEncoderBeginRenderPass(encoder.get(), &pass_desc));
            require(bool(pass), "window UI render pass");
            at1VkRenderPassSetPipeline(pass.get(), render);
            at1VkRenderPassSetDescriptorSet(pass.get(), 0, group.get(), 0, nullptr);
            if (scissor)
                at1VkRenderPassSetScissorRect(pass.get(), scissor[0], scissor[1], scissor[2], scissor[3]);
            at1VkRenderPassDraw(pass.get(), 6, draw_bytes / draw_size, 0, first_instance);
            at1VkRenderPassEnd(pass.get());
        }
        gpu.read_texture(encoder.get(), target.get(), width, height, out);
    }
};

std::string error;
}

extern "C" {
WindowProbe *window_open(const char *backend) {
    try { return new WindowProbe(backend); }
    catch (const std::exception &e) { error = e.what(); return nullptr; }
}
void window_close(WindowProbe *probe) { delete probe; }
const char *window_adapter(WindowProbe *probe) { return probe->gpu.name.c_str(); }
const char *window_error() { return error.c_str(); }
int window_read(WindowProbe *probe, const char *shader, int bgra,
                const float *surface, unsigned width, unsigned height,
                const void *draws, std::size_t draw_bytes, const void *atlas, std::size_t atlas_bytes,
                const std::uint32_t *scissor, std::uint32_t first_instance, std::uint8_t *out) {
    try {
        probe->draw(shader, bgra != 0, surface, width, height, draws, draw_bytes, atlas, atlas_bytes,
                    scissor, first_instance, out);
        return 1;
    } catch (const std::exception &e) {
        error = e.what();
        return 0;
    }
}
}
