#include "at1/material_pipeline.hpp"
#include "at1/vulkan_scene.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>
#include <string_view>

namespace at1::vulkan_scene {
namespace {
constexpr At1VkStringView name(std::string_view value) { return {value.data(), value.size()}; }
constexpr At1VkBlendComponent blend(At1VkBlendFactor src, At1VkBlendFactor dst) {
    return {At1VkBlendOperation_Add, src, dst};
}

struct MaterialProgram {
    At1VkPipelineLayout layout;
    std::string_view fragment;
    At1VkRenderPipeline pipeline;
};

At1VkRenderPipeline pipeline(At1VkDevice device, At1VkShaderModule module,
                            At1VkPipelineLayout layout, Paint paint, NearDepth near_depth, bool depth_write,
                            bool sprite,bool paired_depth,std::vector<MaterialProgram> *programs,At1VkShaderModule local_color={}) {
    const bool solid = paint == Paint::solid;
    const bool coverage = reads_backdrop(paint);
    const bool rgb_only = samples_straight(paint) || coverage;
    const bool subtractive = paint == Paint::subtractive_rgb;
    constexpr auto one = At1VkBlendFactor_One;
    constexpr auto inverse = At1VkBlendFactor_OneMinusSrcAlpha;
    const At1VkBlendState alpha{subtractive ? At1VkBlendComponent{At1VkBlendOperation_ReverseSubtract,one,one} :
        blend(one, (paint==Paint::additive || paint==Paint::surface_additive || rgb_only) ? one : inverse),
        blend(one,paint==Paint::source_over_replace_alpha ? At1VkBlendFactor_Zero : inverse)};
    At1VkColorTargetState colors[]{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
    colors[0].format = MaterialPipeline::color_format;
    colors[0].blend = solid || coverage ? nullptr : &alpha;
    if (rgb_only) colors[0].writeMask = At1VkColorWriteMask_Red | At1VkColorWriteMask_Green | At1VkColorWriteMask_Blue;
    colors[1].format = At1VkTextureFormat_R32Uint;
    colors[1].writeMask = depth_write ? At1VkColorWriteMask_Red : At1VkColorWriteMask_None;
    auto depth = AT1_VK_DEPTH_STENCIL_STATE_INIT;
    depth.format = MaterialPipeline::depth_format;
    depth.depthCompare = near_depth==NearDepth::large ? At1VkCompareFunction_GreaterEqual : At1VkCompareFunction_LessEqual;
    depth.depthWriteEnabled = depth_write ? AT1_VK_TRUE : AT1_VK_FALSE;

    auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module = local_color ? local_color : module;
    fragment.entryPoint = name(paired_depth ? "fs_paired_depth" : paint==Paint::surface_source_over || paint==Paint::surface_additive ? "fs_surface" :
                              paint==Paint::nonzero_source_over_rgb ? "fs_nonzero_source_over_rgb" :
                              coverage ? "fs_coverage_source_over_rgb" : subtractive ? "fs_subtractive_rgb" :
                              rgb_only ? "fs_modulated_add_rgb" : "fs");
    fragment.targetCount = paired_depth ? 2 : 1;
    fragment.targets = colors;

    const std::array formats{At1VkTextureFormat_RGB32Float, At1VkTextureFormat_RG32Float,
                             At1VkTextureFormat_RGBA32Float, At1VkTextureFormat_R32Float};
    const std::array offsets{offsetof(Vertex,x), offsetof(Vertex,u), offsetof(Vertex,r), offsetof(Vertex,w)};
    At1VkVertexAttribute attributes[4];
    for (unsigned i = 0; i < formats.size(); ++i) {
        attributes[i] = AT1_VK_VERTEX_ATTRIBUTE_INIT;
        attributes[i].format = formats[i];
        attributes[i].offset = offsets[i];
        attributes[i].shaderLocation = i;
    }
    At1VkVertexBufferLayout vertices[]{AT1_VK_VERTEX_BUFFER_LAYOUT_INIT,AT1_VK_VERTEX_BUFFER_LAYOUT_INIT};
    vertices[0].stepMode = At1VkVertexStepMode_Vertex;
    vertices[0].arrayStride = sizeof(Vertex);
    vertices[0].attributeCount = sprite ? 2 : formats.size();
    vertices[0].attributes = attributes;
    auto desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.vertex.module = module;
    desc.vertex.entryPoint = name(sprite ? "vs_sprite" : "vs");
    desc.vertex.bufferCount = 1;
    desc.vertex.buffers = vertices;
    desc.primitive.topology = At1VkPrimitiveTopology_TriangleList;
    desc.primitive.cullMode = At1VkCullMode_None;
    desc.depthStencil = &depth;
    desc.fragment = &fragment;
    if (!programs) return at1VkDeviceCreateRenderPipeline(device,&desc);

    // Within each vertex family the entry and layout identify the shader and
    // attachment interface. Blend, write mask and depth policy are per draw.
    const std::string_view entry(fragment.entryPoint.data,fragment.entryPoint.length);
    const auto program=std::find_if(programs->begin(),programs->end(),[&](const MaterialProgram &p) {
        return p.layout==layout && p.fragment==entry;
    });
    if(program==programs->end()) {
        desc.nativeRaster=AT1_VK_TRUE;
        const auto first=at1VkDeviceCreateRenderPipeline(device,&desc);
        if(first)programs->push_back({layout,entry,first});
        return first;
    }
    At1VkRasterMaterialState state{};
    state.colors=colors;
    state.colorCount=fragment.targetCount;
    state.depthTestEnabled=AT1_VK_TRUE;
    state.depthWriteEnabled=depth.depthWriteEnabled;
    state.depthCompare=depth.depthCompare;
    return at1VkCreateRasterMaterial(program->pipeline,&state);
}
} // namespace

std::optional<ResolvedMaterial> resolve_material(const effect_author::Material &m) noexcept {
    if (!m.valid()) return {};
    constexpr std::array comparisons{AlphaCompare::always,AlphaCompare::never,AlphaCompare::less,
        AlphaCompare::less_equal,AlphaCompare::equal,AlphaCompare::greater_equal,
        AlphaCompare::greater,AlphaCompare::not_equal};
    constexpr std::array paints{Paint::source_over,Paint::additive,Paint::modulated_add_rgb,Paint::subtractive_rgb,
                                Paint::coverage_source_over_rgb,Paint::source_over_replace_alpha};
    auto paint=paints[static_cast<unsigned>(m.blend)];
    if (m.coverage==effect_author::Material::Coverage::nonzero_color_or_alpha) {
        if (m.uses_surface_coverage()) paint=Paint::nonzero_source_over_rgb;
        else paint=m.blend==effect_author::Material::Blend::additive ? Paint::surface_additive : Paint::surface_source_over;
    }
    return ResolvedMaterial{paint,
        {{comparisons[static_cast<unsigned>(m.alpha.compare)],m.alpha.reference},
         m.depth_write ? DepthWrite::enabled : DepthWrite::disabled,m.rgb_weight}};
}

MaterialPipeline::~MaterialPipeline() { reset(); }

void MaterialPipeline::reset() {
    for (auto *set : {&pipelines_, &sprite_pipelines_}) for (auto &variants : *set) for (auto &p : variants) {
        if (p) at1VkRenderPipelineRelease(p);
        p = nullptr;
    }
    for (auto &variants : paired_source_over_) for (auto &p : variants) {
        if (p) at1VkRenderPipelineRelease(p);
        p = nullptr;
    }
    for (auto &family : local_coverage_) for (auto &variants : family) for (auto &p : variants) {
        if (p) at1VkRenderPipelineRelease(p);
        p = nullptr;
    }
    if (local_color_) at1VkDescriptorSetLayoutRelease(local_color_);
    local_color_=nullptr;
    device_=nullptr;
    for (auto &s : samplers_) {
        if (s) at1VkSamplerRelease(s);
        s = nullptr;
    }
    if (materials_) at1VkDescriptorSetLayoutRelease(materials_);
    materials_ = nullptr;
    if(sprites_)at1VkDescriptorSetLayoutRelease(sprites_);
    sprites_=nullptr;
}

bool MaterialPipeline::init(At1VkDevice device, NearDepth depth, bool allow_local_color) {
    reset();
    if (!device || (depth!=NearDepth::small && depth!=NearDepth::large)) return false;
    depth_ = depth;
    At1VkDescriptorSetLayoutEntry entries[] = {AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    entries[0].visibility = entries[1].visibility = At1VkShaderStage_Fragment;
    entries[0].type = At1VkDescriptor_SampledImage;
    entries[1].binding = 1;
    entries[1].type = At1VkDescriptor_Sampler;
    auto material_desc = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    material_desc.entryCount = 2;
    material_desc.entries = entries;
    materials_ = at1VkDeviceCreateDescriptorSetLayout(device, &material_desc);
    if (!materials_) return false;
    for (unsigned i = 0; i < samplers_.size(); ++i) {
        auto sampler = AT1_VK_SAMPLER_DESCRIPTOR_INIT;
        sampler.magFilter = sampler.minFilter = i ? At1VkFilterMode_Linear : At1VkFilterMode_Nearest;
        samplers_[i] = at1VkDeviceCreateSampler(device, &sampler);
        if (!samplers_[i]) { reset(); return false; }
    }
    auto sprite_entry=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    sprite_entry.visibility=At1VkShaderStage_Vertex;sprite_entry.type=At1VkDescriptor_DynamicUniformBuffer;
    auto sprite_desc=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    sprite_desc.entryCount=1;sprite_desc.entries=&sprite_entry;
    sprites_=at1VkDeviceCreateDescriptorSetLayout(device,&sprite_desc);
    auto empty_desc=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    const auto empty=at1VkDeviceCreateDescriptorSetLayout(device,&empty_desc);
    if (!sprites_ || !empty) {
        if (empty) at1VkDescriptorSetLayoutRelease(empty);
        reset();
        return false;
    }
    const bool dynamic=at1VkDeviceHasFeature(device,At1VkFeatureName_DynamicColorState);
    const auto make_layout=[&](std::span<const At1VkDescriptorSetLayout> groups) {
        auto desc=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        if(dynamic)desc.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
        desc.descriptorSetLayouts=groups.data();
        desc.descriptorSetLayoutCount=groups.size();
        return at1VkDeviceCreatePipelineLayout(device,&desc);
    };
    const bool ordered_color=allow_local_color && at1VkDeviceHasFeature(device,At1VkFeatureName_OrderedColorAttachmentRead);
    if (ordered_color) {
        auto input=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        input.visibility=At1VkShaderStage_Fragment;
        input.type=At1VkDescriptor_InputAttachment;
        auto local_desc=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        local_desc.entryCount=1;
        local_desc.entries=&input;
        local_color_=at1VkDeviceCreateDescriptorSetLayout(device,&local_desc);
    }
    device_=device;
    const auto layout=make_layout(std::array{materials_});
    const auto coverage_layout=make_layout(std::array{materials_,materials_});
    // The sprite uniform keeps its group 2 shader slot. Ordinary sprite
    // entry points do not read group 1 and need no descriptor set there.
    const auto sprite_layout=make_layout(std::array{materials_,empty,sprites_});
    const auto sprite_coverage_layout=make_layout(std::array{materials_,materials_,sprites_});
    const auto local_layout=local_color_ ? make_layout(std::array{materials_,local_color_}) : nullptr;
    const auto sprite_local_layout=local_color_ ? make_layout(std::array{materials_,local_color_,sprites_}) : nullptr;
    at1VkDescriptorSetLayoutRelease(empty);
    const auto release_layouts=[&] {
        for (auto handle:{layout,coverage_layout,sprite_layout,sprite_coverage_layout,local_layout,sprite_local_layout})
            if (handle) at1VkPipelineLayoutRelease(handle);
    };
    if (!layout || !coverage_layout || !sprite_layout || !sprite_coverage_layout ||
        (ordered_color && (!local_layout || !sprite_local_layout))) {
        release_layouts();
        reset();
        return false;
    }
    const auto module = at1VkLoadShaderProgram(device,At1VkShaderProgram_Materials);
    const auto local_module=ordered_color ? at1VkLoadShaderProgram(device,At1VkShaderProgram_MaterialColorLocal) : nullptr;
    const auto create = [&](Pipelines &set, bool sprite) {
        std::vector<MaterialProgram> programs;
        auto *shared=dynamic ? &programs : nullptr;
        for (unsigned i=0;i<set.size();++i) {
            const auto paint=static_cast<Paint>(i);
            const auto bindings=reads_backdrop(paint)
                ? (sprite ? sprite_coverage_layout : coverage_layout) : (sprite ? sprite_layout : layout);
            for (unsigned write=0;write<set[i].size();++write) {
                auto &variant=set[i][write];
                variant=pipeline(device,module,bindings,paint,depth_,write!=0,sprite,false,shared);
                if(!variant)return false;
            }
        }
        if (local_module) {
            constexpr std::array coverage_paints{Paint::coverage_source_over_rgb,Paint::nonzero_source_over_rgb};
            for (unsigned kind=0;kind<coverage_paints.size();++kind) for (unsigned write=0;write<2;++write) {
                auto &variant=local_coverage_[sprite][kind][write];
                variant=pipeline(device,module,sprite ? sprite_local_layout : local_layout,coverage_paints[kind],
                                 depth_,write!=0,sprite,false,shared,local_module);
                if (!variant) return false;
            }
        }
        if(depth_==NearDepth::large) {
            for(unsigned write=0;write<2;++write) {
                auto &paired=paired_source_over_[sprite][write];
                paired=pipeline(device,module,sprite ? sprite_layout : layout,Paint::source_over,depth_,
                                write!=0,sprite,true,shared);
                if(!paired)return false;
            }
        }
        return true;
    };
    const bool ready = module && (!ordered_color || local_module) &&
        create(pipelines_,false) && create(sprite_pipelines_,true);
    if (local_module) at1VkShaderModuleRelease(local_module);
    if(module)at1VkShaderModuleRelease(module);
    release_layouts();
    if (!ready) reset();
    return ready;
}

At1VkDescriptorSet MaterialPipeline::create_material(At1VkDevice device,At1VkTexture texture,bool linear) const {
    if (!materials_ || !device || !texture) return nullptr;
    At1VkDescriptorSetEntry entries[] = {AT1_VK_DESCRIPTOR_SET_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].textureView = texture;
    entries[1].binding = 1;
    entries[1].sampler = samplers_[linear];
    auto desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout = materials_;
    desc.entryCount = 2;
    desc.entries = entries;
    return at1VkDeviceCreateDescriptorSet(device, &desc);
}

At1VkDescriptorSet MaterialPipeline::create_sprite(At1VkDevice device,At1VkBuffer buffer,std::uint64_t bytes) const {
    if(!sprites_ || !device || !buffer || bytes!=sizeof(SpriteState))return nullptr;
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.buffer=buffer;entry.size=bytes;
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=sprites_;desc.entryCount=1;desc.entries=&entry;
    return at1VkDeviceCreateDescriptorSet(device,&desc);
}

At1VkDescriptorSet MaterialPipeline::bind_local_color(At1VkTexture color) const {
    if (!local_color_ || !color || !(at1VkTextureGetUsage(color)&At1VkTextureUsage_InputAttachment)) return nullptr;
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    entry.textureView=color;
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    desc.layout=local_color_;
    desc.entryCount=1;
    desc.entries=&entry;
    return at1VkDeviceCreateDescriptorSet(device_,&desc);
}

At1VkRenderPipeline MaterialPipeline::select(Paint paint, const MaterialPolicy &policy,
                                            bool sprite,bool paired_depth,bool local_color) const noexcept {
    if (paint >= Paint::count || !policy.valid()) return nullptr;
    if (paired_depth) return paint==Paint::source_over ?
        paired_source_over_[sprite][policy.writes_depth(paint)] : nullptr;
    if (local_color) return reads_backdrop(paint) ?
        local_coverage_[sprite][paint==Paint::nonzero_source_over_rgb][policy.writes_depth(paint)] : nullptr;
    const auto &set = sprite ? sprite_pipelines_ : pipelines_;
    return set[static_cast<unsigned>(paint)][policy.writes_depth(paint)];
}

} // namespace at1::vulkan_scene
