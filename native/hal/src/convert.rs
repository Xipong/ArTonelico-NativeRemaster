//! Translation of the renderer's compact descriptors into native Vulkan values.
use crate::ffi;
use ash::vk;

macro_rules! texture_formats {
    ($($abi:ident => $native:ident),* $(,)?) => {
        pub(crate) fn format(value: u32) -> Option<vk::Format> {
            match value { $(ffi::$abi => Some(vk::Format::$native),)* _ => None }
        }
        pub(crate) fn format_c(value: vk::Format) -> u32 {
            match value { $(vk::Format::$native => ffi::$abi,)* _ => ffi::At1HalTextureFormat_Undefined }
        }
    };
}
texture_formats! {
    At1HalTextureFormat_R8Unorm => R8_UNORM,
    At1HalTextureFormat_R8Uint => R8_UINT,
    At1HalTextureFormat_R16Uint => R16_UINT,
    At1HalTextureFormat_R16Float => R16_SFLOAT,
    At1HalTextureFormat_RG8Unorm => R8G8_UNORM,
    At1HalTextureFormat_R32Uint => R32_UINT,
    At1HalTextureFormat_RGBA8Unorm => R8G8B8A8_UNORM,
    At1HalTextureFormat_RGBA8UnormSrgb => R8G8B8A8_SRGB,
    At1HalTextureFormat_BGRA8Unorm => B8G8R8A8_UNORM,
    At1HalTextureFormat_BGRA8UnormSrgb => B8G8R8A8_SRGB,
    At1HalTextureFormat_RG32Float => R32G32_SFLOAT,
    At1HalTextureFormat_RG32Uint => R32G32_UINT,
    At1HalTextureFormat_RGBA16Float => R16G16B16A16_SFLOAT,
    At1HalTextureFormat_RGBA32Float => R32G32B32A32_SFLOAT,
    At1HalTextureFormat_RGBA32Uint => R32G32B32A32_UINT,
    At1HalTextureFormat_Depth16Unorm => D16_UNORM,
    At1HalTextureFormat_Depth24PlusStencil8 => D24_UNORM_S8_UINT,
    At1HalTextureFormat_Depth32Float => D32_SFLOAT,
    At1HalTextureFormat_Depth32FloatStencil8 => D32_SFLOAT_S8_UINT,
    At1HalTextureFormat_BC1RGBAUnorm => BC1_RGBA_UNORM_BLOCK,
    At1HalTextureFormat_BC2RGBAUnorm => BC2_UNORM_BLOCK,
    At1HalTextureFormat_BC3RGBAUnorm => BC3_UNORM_BLOCK,
}

pub(crate) fn aspects(format: vk::Format) -> vk::ImageAspectFlags {
    match format {
        vk::Format::D16_UNORM | vk::Format::D32_SFLOAT => vk::ImageAspectFlags::DEPTH,
        vk::Format::D24_UNORM_S8_UINT | vk::Format::D32_SFLOAT_S8_UINT => {
            vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL
        }
        _ => vk::ImageAspectFlags::COLOR,
    }
}

/// Width, height and byte size of one storage block. Depth/stencil copies select
/// their aspect separately; D32S8's depth plane is a four-byte float.
pub(crate) fn block_info(format: vk::Format) -> (u32, u32, u32) {
    match format {
        vk::Format::BC1_RGBA_UNORM_BLOCK => (4, 4, 8),
        vk::Format::BC2_UNORM_BLOCK | vk::Format::BC3_UNORM_BLOCK => (4, 4, 16),
        vk::Format::R8_UNORM | vk::Format::R8_UINT => (1, 1, 1),
        vk::Format::R16_UINT
        | vk::Format::R16_SFLOAT
        | vk::Format::R8G8_UNORM
        | vk::Format::D16_UNORM => (1, 1, 2),
        vk::Format::R32G32_SFLOAT | vk::Format::R32G32_UINT | vk::Format::R16G16B16A16_SFLOAT => {
            (1, 1, 8)
        }
        vk::Format::R32G32B32A32_SFLOAT | vk::Format::R32G32B32A32_UINT => (1, 1, 16),
        _ => (1, 1, 4),
    }
}

pub(crate) fn buffer_usage(usage: u64) -> vk::BufferUsageFlags {
    let mut result = vk::BufferUsageFlags::empty();
    for (flag, native) in [
        (
            ffi::At1HalBufferUsage_CopySrc,
            vk::BufferUsageFlags::TRANSFER_SRC,
        ),
        (
            ffi::At1HalBufferUsage_CopyDst,
            vk::BufferUsageFlags::TRANSFER_DST,
        ),
        (
            ffi::At1HalBufferUsage_Index,
            vk::BufferUsageFlags::INDEX_BUFFER,
        ),
        (
            ffi::At1HalBufferUsage_Vertex,
            vk::BufferUsageFlags::VERTEX_BUFFER,
        ),
        (
            ffi::At1HalBufferUsage_Uniform,
            vk::BufferUsageFlags::UNIFORM_BUFFER,
        ),
        (
            ffi::At1HalBufferUsage_Storage,
            vk::BufferUsageFlags::STORAGE_BUFFER,
        ),
        (
            ffi::At1HalBufferUsage_Indirect,
            vk::BufferUsageFlags::INDIRECT_BUFFER,
        ),
    ] {
        if usage & flag != 0 {
            result |= native;
        }
    }
    result
}

/// RenderAttachment is color by default; resource creation substitutes the
/// depth/stencil flag after inspecting the actual VkFormat.
pub(crate) fn texture_usage(usage: u64) -> vk::ImageUsageFlags {
    let mut result = vk::ImageUsageFlags::empty();
    for (flag, native) in [
        (
            ffi::At1HalTextureUsage_CopySrc,
            vk::ImageUsageFlags::TRANSFER_SRC,
        ),
        (
            ffi::At1HalTextureUsage_CopyDst,
            vk::ImageUsageFlags::TRANSFER_DST,
        ),
        (
            ffi::At1HalTextureUsage_TextureBinding,
            vk::ImageUsageFlags::SAMPLED,
        ),
        (
            ffi::At1HalTextureUsage_StorageBinding,
            vk::ImageUsageFlags::STORAGE,
        ),
        (
            ffi::At1HalTextureUsage_RenderAttachment,
            vk::ImageUsageFlags::COLOR_ATTACHMENT,
        ),
    ] {
        if usage & flag != 0 {
            result |= native;
        }
    }
    result
}

pub(crate) fn compare(value: u32) -> vk::CompareOp {
    match value {
        ffi::At1HalCompareFunction_Never => vk::CompareOp::NEVER,
        ffi::At1HalCompareFunction_Less => vk::CompareOp::LESS,
        ffi::At1HalCompareFunction_Equal => vk::CompareOp::EQUAL,
        ffi::At1HalCompareFunction_LessEqual => vk::CompareOp::LESS_OR_EQUAL,
        ffi::At1HalCompareFunction_Greater => vk::CompareOp::GREATER,
        ffi::At1HalCompareFunction_NotEqual => vk::CompareOp::NOT_EQUAL,
        ffi::At1HalCompareFunction_GreaterEqual => vk::CompareOp::GREATER_OR_EQUAL,
        _ => vk::CompareOp::ALWAYS,
    }
}

fn blend_factor(value: u32, default: vk::BlendFactor, alpha: bool) -> vk::BlendFactor {
    match value {
        ffi::At1HalBlendFactor_Zero => vk::BlendFactor::ZERO,
        ffi::At1HalBlendFactor_One => vk::BlendFactor::ONE,
        ffi::At1HalBlendFactor_Src => vk::BlendFactor::SRC_COLOR,
        ffi::At1HalBlendFactor_OneMinusSrc => vk::BlendFactor::ONE_MINUS_SRC_COLOR,
        ffi::At1HalBlendFactor_SrcAlpha => vk::BlendFactor::SRC_ALPHA,
        ffi::At1HalBlendFactor_OneMinusSrcAlpha => vk::BlendFactor::ONE_MINUS_SRC_ALPHA,
        ffi::At1HalBlendFactor_Dst => vk::BlendFactor::DST_COLOR,
        ffi::At1HalBlendFactor_OneMinusDst => vk::BlendFactor::ONE_MINUS_DST_COLOR,
        ffi::At1HalBlendFactor_DstAlpha => vk::BlendFactor::DST_ALPHA,
        ffi::At1HalBlendFactor_OneMinusDstAlpha => vk::BlendFactor::ONE_MINUS_DST_ALPHA,
        ffi::At1HalBlendFactor_SrcAlphaSaturated => vk::BlendFactor::SRC_ALPHA_SATURATE,
        ffi::At1HalBlendFactor_Constant => {
            if alpha {
                vk::BlendFactor::CONSTANT_ALPHA
            } else {
                vk::BlendFactor::CONSTANT_COLOR
            }
        }
        ffi::At1HalBlendFactor_OneMinusConstant => {
            if alpha {
                vk::BlendFactor::ONE_MINUS_CONSTANT_ALPHA
            } else {
                vk::BlendFactor::ONE_MINUS_CONSTANT_COLOR
            }
        }
        ffi::At1HalBlendFactor_Src1 => vk::BlendFactor::SRC1_COLOR,
        ffi::At1HalBlendFactor_OneMinusSrc1 => vk::BlendFactor::ONE_MINUS_SRC1_COLOR,
        ffi::At1HalBlendFactor_Src1Alpha => vk::BlendFactor::SRC1_ALPHA,
        ffi::At1HalBlendFactor_OneMinusSrc1Alpha => vk::BlendFactor::ONE_MINUS_SRC1_ALPHA,
        _ => default,
    }
}
fn blend_op(value: u32) -> vk::BlendOp {
    match value {
        ffi::At1HalBlendOperation_Subtract => vk::BlendOp::SUBTRACT,
        ffi::At1HalBlendOperation_ReverseSubtract => vk::BlendOp::REVERSE_SUBTRACT,
        ffi::At1HalBlendOperation_Min => vk::BlendOp::MIN,
        ffi::At1HalBlendOperation_Max => vk::BlendOp::MAX,
        _ => vk::BlendOp::ADD,
    }
}
pub(crate) fn color_blend(
    target: &ffi::At1HalColorTargetState,
) -> vk::PipelineColorBlendAttachmentState {
    let mut state = vk::PipelineColorBlendAttachmentState::default()
        .color_write_mask(vk::ColorComponentFlags::from_raw(target.writeMask as u32));
    if let Some(blend) = unsafe { target.blend.as_ref() } {
        state = state
            .blend_enable(true)
            .src_color_blend_factor(blend_factor(
                blend.color.srcFactor,
                vk::BlendFactor::ONE,
                false,
            ))
            .dst_color_blend_factor(blend_factor(
                blend.color.dstFactor,
                vk::BlendFactor::ZERO,
                false,
            ))
            .color_blend_op(blend_op(blend.color.operation))
            .src_alpha_blend_factor(blend_factor(
                blend.alpha.srcFactor,
                vk::BlendFactor::ONE,
                true,
            ))
            .dst_alpha_blend_factor(blend_factor(
                blend.alpha.dstFactor,
                vk::BlendFactor::ZERO,
                true,
            ))
            .alpha_blend_op(blend_op(blend.alpha.operation));
    }
    state
}

pub(crate) fn topology(value: u32) -> vk::PrimitiveTopology {
    match value {
        ffi::At1HalPrimitiveTopology_PointList => vk::PrimitiveTopology::POINT_LIST,
        ffi::At1HalPrimitiveTopology_LineList => vk::PrimitiveTopology::LINE_LIST,
        ffi::At1HalPrimitiveTopology_LineStrip => vk::PrimitiveTopology::LINE_STRIP,
        ffi::At1HalPrimitiveTopology_TriangleStrip => vk::PrimitiveTopology::TRIANGLE_STRIP,
        _ => vk::PrimitiveTopology::TRIANGLE_LIST,
    }
}
fn stencil_op(value: u32) -> vk::StencilOp {
    match value {
        ffi::At1HalStencilOperation_Zero => vk::StencilOp::ZERO,
        ffi::At1HalStencilOperation_Replace => vk::StencilOp::REPLACE,
        ffi::At1HalStencilOperation_Invert => vk::StencilOp::INVERT,
        ffi::At1HalStencilOperation_IncrementClamp => vk::StencilOp::INCREMENT_AND_CLAMP,
        ffi::At1HalStencilOperation_DecrementClamp => vk::StencilOp::DECREMENT_AND_CLAMP,
        ffi::At1HalStencilOperation_IncrementWrap => vk::StencilOp::INCREMENT_AND_WRAP,
        ffi::At1HalStencilOperation_DecrementWrap => vk::StencilOp::DECREMENT_AND_WRAP,
        _ => vk::StencilOp::KEEP,
    }
}
pub(crate) fn stencil_face(
    value: &ffi::At1HalStencilFaceState,
    read: u32,
    write: u32,
) -> vk::StencilOpState {
    vk::StencilOpState::default()
        .fail_op(stencil_op(value.failOp))
        .pass_op(stencil_op(value.passOp))
        .depth_fail_op(stencil_op(value.depthFailOp))
        .compare_op(compare(value.compare))
        .compare_mask(read)
        .write_mask(write)
}
pub(crate) fn vertex_format(value: u32) -> Option<vk::Format> {
    Some(match value {
        ffi::At1HalVertexFormat_Float32 => vk::Format::R32_SFLOAT,
        ffi::At1HalVertexFormat_Float32x2 => vk::Format::R32G32_SFLOAT,
        ffi::At1HalVertexFormat_Float32x3 => vk::Format::R32G32B32_SFLOAT,
        ffi::At1HalVertexFormat_Float32x4 => vk::Format::R32G32B32A32_SFLOAT,
        ffi::At1HalVertexFormat_Uint32 => vk::Format::R32_UINT,
        _ => return None,
    })
}
pub(crate) fn shader_stages(value: u64) -> vk::ShaderStageFlags {
    let mut result = vk::ShaderStageFlags::empty();
    if value & ffi::At1HalShaderStage_Vertex != 0 {
        result |= vk::ShaderStageFlags::VERTEX;
    }
    if value & ffi::At1HalShaderStage_Fragment != 0 {
        result |= vk::ShaderStageFlags::FRAGMENT;
    }
    if value & ffi::At1HalShaderStage_Compute != 0 {
        result |= vk::ShaderStageFlags::COMPUTE;
    }
    result
}
pub(crate) fn pipeline_stages(value: u64) -> vk::PipelineStageFlags2 {
    let mut result = vk::PipelineStageFlags2::empty();
    if value & ffi::At1HalShaderStage_Vertex != 0 {
        result |= vk::PipelineStageFlags2::VERTEX_SHADER;
    }
    if value & ffi::At1HalShaderStage_Fragment != 0 {
        result |= vk::PipelineStageFlags2::FRAGMENT_SHADER;
    }
    if value & ffi::At1HalShaderStage_Compute != 0 {
        result |= vk::PipelineStageFlags2::COMPUTE_SHADER;
    }
    result
}

pub(crate) fn descriptor_type(
    entry: &ffi::At1HalDescriptorSetLayoutEntry,
) -> Result<vk::DescriptorType, String> {
    if entry.buffer.type_ != ffi::At1HalBufferBindingType_BindingNotUsed {
        return Ok(
            match (entry.buffer.type_, entry.buffer.hasDynamicOffset != 0) {
                (
                    ffi::At1HalBufferBindingType_Uniform | ffi::At1HalBufferBindingType_Undefined,
                    false,
                ) => vk::DescriptorType::UNIFORM_BUFFER,
                (
                    ffi::At1HalBufferBindingType_Uniform | ffi::At1HalBufferBindingType_Undefined,
                    true,
                ) => vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC,
                (
                    ffi::At1HalBufferBindingType_Storage
                    | ffi::At1HalBufferBindingType_ReadOnlyStorage,
                    false,
                ) => vk::DescriptorType::STORAGE_BUFFER,
                (
                    ffi::At1HalBufferBindingType_Storage
                    | ffi::At1HalBufferBindingType_ReadOnlyStorage,
                    true,
                ) => vk::DescriptorType::STORAGE_BUFFER_DYNAMIC,
                _ => return Err("unsupported buffer binding type".into()),
            },
        );
    }
    if entry.sampler.type_ != ffi::At1HalSamplerBindingType_BindingNotUsed {
        return Ok(vk::DescriptorType::SAMPLER);
    }
    if entry.texture.sampleType != ffi::At1HalTextureSampleType_BindingNotUsed {
        return Ok(vk::DescriptorType::SAMPLED_IMAGE);
    }
    if entry.storageTexture.access != ffi::At1HalStorageTextureAccess_BindingNotUsed {
        return Ok(vk::DescriptorType::STORAGE_IMAGE);
    }
    Err(format!("binding {} has no resource type", entry.binding))
}
