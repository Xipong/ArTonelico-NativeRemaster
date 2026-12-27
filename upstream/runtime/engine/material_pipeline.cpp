#include "at1/material_pipeline.hpp"
#include "at1/vulkan_scene.hpp"

#include <cstddef>
#include <initializer_list>
#include <string_view>

namespace at1::vulkan_scene {
namespace {
constexpr At1VkStringView name(std::string_view value) { return {value.data(), value.size()}; }
constexpr At1VkBlendComponent blend(At1VkBlendFactor src, At1VkBlendFactor dst) {
    return {At1VkBlendOperation_Add, src, dst};
}

At1VkRenderPipeline pipeline(At1VkDevice device, At1VkShaderModule module,
                            At1VkPipelineLayout layout, Paint paint, NearDepth near_depth, bool depth_write,
                            unsigned stream,bool paired_depth,std::string_view entry,At1VkRenderPipeline *program,
                            At1VkShaderModule local_color,const MaterialPolicy *style=nullptr) {
    const bool solid = paint == Paint::solid;
    const bool coverage = reads_backdrop(paint);
    const bool rgb_only = samples_straight(paint) || (coverage && paint!=Paint::masked_reflection);
    const bool subtractive = paint == Paint::subtractive_rgb;
    constexpr auto one = At1VkBlendFactor_One;
    constexpr auto inverse = At1VkBlendFactor_OneMinusSrcAlpha;
    const At1VkBlendState alpha{subtractive ? At1VkBlendComponent{At1VkBlendOperation_ReverseSubtract,one,one} :
        paint==Paint::destination_alpha_add ? blend(At1VkBlendFactor_DstAlpha,one) :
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
    if (style) {
        colors[0].writeMask &= style->channels;
        if (style->depth_test!=At1VkCompareFunction_Undefined) depth.depthCompare=style->depth_test;
    }
    depth.depthWriteEnabled = depth_write ? AT1_VK_TRUE : AT1_VK_FALSE;

    if (program && *program) {
        At1VkRasterMaterialState state{};
        state.colors=colors;
        state.colorCount=paired_depth ? 2 : 1;
        state.depthTestEnabled=AT1_VK_TRUE;
        state.depthWriteEnabled=depth.depthWriteEnabled;
        state.depthCompare=depth.depthCompare;
        return at1VkCreateRasterMaterial(*program,&state);
    }

    auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module = local_color ? local_color : module;
    fragment.entryPoint = name(entry);
    fragment.targetCount = paired_depth ? 2 : 1;
    fragment.targets = colors;

    constexpr At1VkVertexAttribute attributes[]{
        {At1VkTextureFormat_RGB32Float,offsetof(Vertex,x),0},
        {At1VkTextureFormat_RG32Float,offsetof(Vertex,u),1},
        {At1VkTextureFormat_RGBA32Float,offsetof(Vertex,r),2},
        {At1VkTextureFormat_R32Float,offsetof(Vertex,w),3},
    };
    const At1VkVertexBufferLayout vertices{At1VkVertexStepMode_Vertex,sizeof(Vertex),std::size(attributes),attributes};
    auto desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.layout = layout;
    desc.vertex.module = module;
    desc.vertex.entryPoint = name(stream==2 ? "vs_model" : stream==1 ? "vs_sprite" : "vs");
    if (stream!=1) {
        desc.vertex.bufferCount = 1;
        desc.vertex.buffers = &vertices;
    }
    desc.depthStencil = &depth;
    desc.fragment = &fragment;
    desc.nativeRaster = program!=nullptr;
    const auto result=at1VkDeviceCreateRenderPipeline(device,&desc);
    if (program) *program=result;
    return result;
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
    for (auto [key,p] : mesh_states_) if(p)at1VkRenderPipelineRelease(p);
    mesh_states_.clear();
    if(mesh_module_)at1VkShaderModuleRelease(mesh_module_);
    if(mesh_layout_)at1VkPipelineLayoutRelease(mesh_layout_);
    mesh_module_=nullptr;
    mesh_layout_=nullptr;
    for (auto &family : pipelines_) for (auto &variants : family) for (auto &p : variants) {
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
    return init(device,depth,allow_local_color,{});
}
bool MaterialPipeline::init(At1VkDevice device, NearDepth depth, bool allow_local_color, MaterialProfile profile) {
    reset();
    if (!profile.anisotropy || profile.anisotropy>16 || (!profile.mip_and_wrap && profile.anisotropy!=1)) return false;
    profile_=profile;
    if (!device || (depth!=NearDepth::small && depth!=NearDepth::large)) return false;
    depth_ = depth;
    const auto bindings=[&](std::initializer_list<At1VkDescriptorSetLayoutEntry> entries) {
        const At1VkDescriptorSetLayoutDescriptor desc{AT1_VK_STRING_VIEW_INIT,entries.size(),entries.begin()};
        return at1VkDeviceCreateDescriptorSetLayout(device,&desc);
    };
    materials_=bindings({
        {0,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage},
        {1,At1VkShaderStage_Fragment,At1VkDescriptor_Sampler},
    });
    if (!materials_) return false;
    for (unsigned i = 0; i < (profile_.mip_and_wrap ? samplers_.size() : 2u); ++i) {
        auto sampler = AT1_VK_SAMPLER_DESCRIPTOR_INIT;
        const bool mip=i>=8;
        const unsigned wrap=mip ? i-8 : i/2;
        sampler.magFilter = sampler.minFilter = (mip || (i&1)) ? At1VkFilterMode_Linear : At1VkFilterMode_Nearest;
        if(wrap&1) sampler.addressModeU=At1VkAddressMode_Repeat;
        if(wrap&2) sampler.addressModeV=At1VkAddressMode_Repeat;
        if(mip) {
            sampler.mipmapFilter=At1VkMipmapFilterMode_Linear;
            sampler.maxAnisotropy=profile_.anisotropy;
        }
        samplers_[i] = at1VkDeviceCreateSampler(device, &sampler);
        if (!samplers_[i] && mip) {
            sampler.maxAnisotropy=1;
            samplers_[i]=at1VkDeviceCreateSampler(device,&sampler);
        }
        if (!samplers_[i]) { reset(); return false; }
    }
    const bool dynamic=at1VkDeviceHasFeature(device,At1VkFeatureName_DynamicColorState);
    const bool ordered_color=allow_local_color && at1VkDeviceHasFeature(device,At1VkFeatureName_OrderedColorAttachmentRead);
    sprites_=bindings({{0,At1VkShaderStage_Vertex,At1VkDescriptor_DynamicUniformBuffer}});
    if (ordered_color)
        local_color_=bindings({{0,At1VkShaderStage_Fragment,At1VkDescriptor_InputAttachment}});
    if (!sprites_ || (ordered_color && !local_color_)) {
        reset();
        return false;
    }
    device_=device;
    // The encoder binds only statically consumed sets. Meshes and sprites
    // can share the same prefix across paints; only live input changes set 1.
    const auto make_layout=[&](At1VkDescriptorSetLayout backdrop) {
        const At1VkDescriptorSetLayout groups[]{materials_,backdrop,sprites_};
        auto desc=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        if(dynamic)desc.pushConstantBytes=AT1_VK_RASTER_PARAMETER_WORDS*sizeof(std::uint32_t);
        desc.descriptorSetLayouts=groups;
        desc.descriptorSetLayoutCount=std::size(groups);
        return at1VkDeviceCreatePipelineLayout(device,&desc);
    };
    const auto layout=make_layout(materials_);
    const auto local_layout=ordered_color ? make_layout(local_color_) : nullptr;
    const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_Materials);
    const auto local_module=ordered_color ? at1VkLoadShaderProgram(device,At1VkShaderProgram_MaterialColorLocal) : nullptr;
    const auto create = [&](unsigned stream) {
        // Each group has one shader and attachment interface. A dynamic
        // device compiles it once, then varies only blend and depth policy.
        const auto group=[&](std::string_view entry,std::initializer_list<Paint> paints,
                             unsigned special=0) {
            const bool local=special==local_coverage || special==local_nonzero || special==local_reflection;
            At1VkRenderPipeline program{};
            for (const auto paint:paints) {
                auto &variants=pipelines_[stream][special ? special : static_cast<unsigned>(paint)];
                for (unsigned write=0;write<variants.size();++write) {
                    variants[write]=pipeline(device,module,local ? local_layout : layout,paint,depth_,write!=0,
                        stream,special==paired_source_over,entry,dynamic ? &program : nullptr,local ? local_module : nullptr);
                    if (!variants[write])return false;
                }
            }
            return true;
        };
        const bool primary=profile_.extended_blending ?
            group("fs_camera",{Paint::solid,Paint::source_over,Paint::additive,Paint::source_over_replace_alpha,Paint::destination_alpha_add}) :
            group("fs",{Paint::solid,Paint::source_over,Paint::additive,Paint::source_over_replace_alpha});
        return primary && (!profile_.extended_blending || (group("fs_grade",{Paint::grade}) &&
            group("fs_reflection",{Paint::masked_reflection}))) &&
            group("fs_modulated_add_rgb",{Paint::modulated_add_rgb}) &&
            group("fs_subtractive_rgb",{Paint::subtractive_rgb}) &&
            group("fs_coverage_source_over_rgb",{Paint::coverage_source_over_rgb}) &&
            group("fs_nonzero_source_over_rgb",{Paint::nonzero_source_over_rgb}) &&
            group("fs_surface",{Paint::surface_source_over,Paint::surface_additive}) &&
            (!ordered_color || ((!profile_.extended_blending || group("fs_reflection",{Paint::masked_reflection},local_reflection)) &&
                                group("fs_coverage_source_over_rgb",{Paint::coverage_source_over_rgb},local_coverage) &&
                                group("fs_nonzero_source_over_rgb",{Paint::nonzero_source_over_rgb},local_nonzero))) &&
            (depth_!=NearDepth::large || group("fs_paired_depth",{Paint::source_over},paired_source_over));
    };
    const bool ready=layout && module && (!ordered_color || (local_layout && local_module)) &&
        create(0) && create(1) && (!profile_.object_space_vertices || create(2));
    if(local_module)at1VkShaderModuleRelease(local_module);
    mesh_module_=module;
    if(local_layout)at1VkPipelineLayoutRelease(local_layout);
    mesh_layout_=layout;
    if(!ready)reset();
    return ready;
}

At1VkDescriptorSet MaterialPipeline::create_material(At1VkDevice device,At1VkTexture texture,bool linear,unsigned repeat_axes) const {
    if (!materials_ || !device || !texture || repeat_axes>3 || (repeat_axes && !profile_.mip_and_wrap)) return nullptr;
    const auto index=profile_.mip_and_wrap && linear && at1VkTextureGetMipLevelCount(texture)>1 ? 8+repeat_axes : repeat_axes*2+linear;
    const At1VkDescriptorSetEntry entries[]{
        {0,nullptr,0,AT1_VK_WHOLE_SIZE,nullptr,texture},
        {1,nullptr,0,AT1_VK_WHOLE_SIZE,samplers_[index],nullptr},
    };
    const At1VkDescriptorSetDescriptor desc{AT1_VK_STRING_VIEW_INIT,materials_,std::size(entries),entries};
    return at1VkDeviceCreateDescriptorSet(device,&desc);
}

At1VkDescriptorSet MaterialPipeline::create_sprite(At1VkBuffer buffer) const {
    return create_parameters(buffer,sprite_uniform_bytes);
}
At1VkDescriptorSet MaterialPipeline::create_parameters(At1VkBuffer buffer,std::size_t bytes) const {
    if(!sprites_ || !buffer)return nullptr;
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.buffer=buffer;entry.size=bytes;
    auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=sprites_;desc.entryCount=1;desc.entries=&entry;
    return at1VkDeviceCreateDescriptorSet(device_,&desc);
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

bool MaterialPipeline::accepts(Paint paint,const MaterialPolicy &policy,bool model,bool local_color) const noexcept {
    if (paint >= Paint::count || !policy.valid() || (model && !profile_.object_space_vertices)) return false;
    if (!profile_.extended_blending && (paint==Paint::grade || paint==Paint::destination_alpha_add || paint==Paint::masked_reflection ||
            policy.straight || policy.constant_mix || policy.channels!=15 || policy.depth_test!=At1VkCompareFunction_Undefined)) return false;
    if (paint==Paint::grade && local_color) return false;
    return true;
}

At1VkRenderPipeline MaterialPipeline::select(Paint paint, const MaterialPolicy &policy,
                                            bool sprite,bool paired_depth,bool local_color,bool model) const noexcept {
    if (!accepts(paint,policy,model,local_color)) return nullptr;
    const unsigned stream=model ? 2 : unsigned(sprite);
    unsigned slot=static_cast<unsigned>(paint);
    if (paired_depth) {
        if (paint!=Paint::source_over) return nullptr;
        slot=paired_source_over;
    } else if (local_color) {
        if (!reads_backdrop(paint)) return nullptr;
        slot=paint==Paint::masked_reflection ? local_reflection :
             paint==Paint::nonzero_source_over_rgb ? local_nonzero : local_coverage;
    }
    const bool write=policy.writes_depth(paint);
    if (policy.channels==15 && policy.depth_test==At1VkCompareFunction_Undefined) return pipelines_[stream][slot][write];
    if (sprite || paired_depth || local_color || (samples_surface(paint) && paint!=Paint::grade) || samples_straight(paint)) return nullptr;
    const auto test=policy.depth_test==At1VkCompareFunction_Undefined?8u:unsigned(policy.depth_test);
    const unsigned key=(stream<<24)|(slot<<9)|(write<<8)|(test<<4)|policy.channels;
    // The source recorder and the visual recorder share the lazy mesh variants.
    std::lock_guard lock(mesh_mutex_);
    auto [it,inserted]=mesh_states_.try_emplace(key,nullptr);
    if (inserted) {
        auto program=pipelines_[stream][slot][write];
        const bool dynamic=at1VkDeviceHasFeature(device_,At1VkFeatureName_DynamicColorState);
        it->second=pipeline(device_,mesh_module_,mesh_layout_,paint,depth_,write,stream,false,paint==Paint::grade?"fs_grade":profile_.extended_blending?"fs_camera":"fs",
                            dynamic?&program:nullptr,nullptr,&policy);
    }
    return it->second;
}

} // namespace at1::vulkan_scene
