//! Translation of the renderer's compact descriptors into native Vulkan values.
use crate::ffi;
use ash::vk;

macro_rules! texture_formats {
    ($($abi:ident => $native:ident),* $(,)?) => {
        pub(crate) fn format(value: u32) -> Option<vk::Format> {
            match value { $(ffi::$abi => Some(vk::Format::$native),)* _ => None }
        }
        pub(crate) fn format_c(value: vk::Format) -> u32 {
            match value { $(vk::Format::$native => ffi::$abi,)* _ => ffi::At1VkTextureFormat_Undefined }
        }
    };
}
texture_formats! {
    At1VkTextureFormat_R8Unorm => R8_UNORM,
    At1VkTextureFormat_R8Uint => R8_UINT,
    At1VkTextureFormat_R16Uint => R16_UINT,
    At1VkTextureFormat_R16Float => R16_SFLOAT,
    At1VkTextureFormat_RG8Unorm => R8G8_UNORM,
    At1VkTextureFormat_R32Uint => R32_UINT,
    At1VkTextureFormat_RGBA8Unorm => R8G8B8A8_UNORM,
    At1VkTextureFormat_RGBA8UnormSrgb => R8G8B8A8_SRGB,
    At1VkTextureFormat_BGRA8Unorm => B8G8R8A8_UNORM,
    At1VkTextureFormat_BGRA8UnormSrgb => B8G8R8A8_SRGB,
    At1VkTextureFormat_RG32Float => R32G32_SFLOAT,
    At1VkTextureFormat_RG32Uint => R32G32_UINT,
    At1VkTextureFormat_RGBA16Float => R16G16B16A16_SFLOAT,
    At1VkTextureFormat_RGBA32Float => R32G32B32A32_SFLOAT,
    At1VkTextureFormat_RGBA32Uint => R32G32B32A32_UINT,
    At1VkTextureFormat_Depth16Unorm => D16_UNORM,
    At1VkTextureFormat_Depth24PlusStencil8 => D24_UNORM_S8_UINT,
    At1VkTextureFormat_Depth32Float => D32_SFLOAT,
    At1VkTextureFormat_Depth32FloatStencil8 => D32_SFLOAT_S8_UINT,
    At1VkTextureFormat_BC1RGBAUnorm => BC1_RGBA_UNORM_BLOCK,
    At1VkTextureFormat_BC2RGBAUnorm => BC2_UNORM_BLOCK,
    At1VkTextureFormat_BC3RGBAUnorm => BC3_UNORM_BLOCK,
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

pub(crate) fn compare(value: u32) -> vk::CompareOp {
    match value {
        ffi::At1VkCompareFunction_Never => vk::CompareOp::NEVER,
        ffi::At1VkCompareFunction_Less => vk::CompareOp::LESS,
        ffi::At1VkCompareFunction_Equal => vk::CompareOp::EQUAL,
        ffi::At1VkCompareFunction_LessEqual => vk::CompareOp::LESS_OR_EQUAL,
        ffi::At1VkCompareFunction_Greater => vk::CompareOp::GREATER,
        ffi::At1VkCompareFunction_NotEqual => vk::CompareOp::NOT_EQUAL,
        ffi::At1VkCompareFunction_GreaterEqual => vk::CompareOp::GREATER_OR_EQUAL,
        _ => vk::CompareOp::ALWAYS,
    }
}

fn blend_factor(value: u32, default: vk::BlendFactor, alpha: bool) -> vk::BlendFactor {
    match value {
        ffi::At1VkBlendFactor_Zero => vk::BlendFactor::ZERO,
        ffi::At1VkBlendFactor_One => vk::BlendFactor::ONE,
        ffi::At1VkBlendFactor_Src => vk::BlendFactor::SRC_COLOR,
        ffi::At1VkBlendFactor_OneMinusSrc => vk::BlendFactor::ONE_MINUS_SRC_COLOR,
        ffi::At1VkBlendFactor_SrcAlpha => vk::BlendFactor::SRC_ALPHA,
        ffi::At1VkBlendFactor_OneMinusSrcAlpha => vk::BlendFactor::ONE_MINUS_SRC_ALPHA,
        ffi::At1VkBlendFactor_Dst => vk::BlendFactor::DST_COLOR,
        ffi::At1VkBlendFactor_OneMinusDst => vk::BlendFactor::ONE_MINUS_DST_COLOR,
        ffi::At1VkBlendFactor_DstAlpha => vk::BlendFactor::DST_ALPHA,
        ffi::At1VkBlendFactor_OneMinusDstAlpha => vk::BlendFactor::ONE_MINUS_DST_ALPHA,
        ffi::At1VkBlendFactor_SrcAlphaSaturated => vk::BlendFactor::SRC_ALPHA_SATURATE,
        ffi::At1VkBlendFactor_Constant => {
            if alpha {
                vk::BlendFactor::CONSTANT_ALPHA
            } else {
                vk::BlendFactor::CONSTANT_COLOR
            }
        }
        ffi::At1VkBlendFactor_OneMinusConstant => {
            if alpha {
                vk::BlendFactor::ONE_MINUS_CONSTANT_ALPHA
            } else {
                vk::BlendFactor::ONE_MINUS_CONSTANT_COLOR
            }
        }
        ffi::At1VkBlendFactor_Src1 => vk::BlendFactor::SRC1_COLOR,
        ffi::At1VkBlendFactor_OneMinusSrc1 => vk::BlendFactor::ONE_MINUS_SRC1_COLOR,
        ffi::At1VkBlendFactor_Src1Alpha => vk::BlendFactor::SRC1_ALPHA,
        ffi::At1VkBlendFactor_OneMinusSrc1Alpha => vk::BlendFactor::ONE_MINUS_SRC1_ALPHA,
        _ => default,
    }
}
fn blend_op(value: u32) -> vk::BlendOp {
    match value {
        ffi::At1VkBlendOperation_Subtract => vk::BlendOp::SUBTRACT,
        ffi::At1VkBlendOperation_ReverseSubtract => vk::BlendOp::REVERSE_SUBTRACT,
        ffi::At1VkBlendOperation_Min => vk::BlendOp::MIN,
        ffi::At1VkBlendOperation_Max => vk::BlendOp::MAX,
        _ => vk::BlendOp::ADD,
    }
}
pub(crate) fn color_blend(
    target: &ffi::At1VkColorTargetState,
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
        ffi::At1VkPrimitiveTopology_PointList => vk::PrimitiveTopology::POINT_LIST,
        ffi::At1VkPrimitiveTopology_LineList => vk::PrimitiveTopology::LINE_LIST,
        ffi::At1VkPrimitiveTopology_LineStrip => vk::PrimitiveTopology::LINE_STRIP,
        ffi::At1VkPrimitiveTopology_TriangleStrip => vk::PrimitiveTopology::TRIANGLE_STRIP,
        _ => vk::PrimitiveTopology::TRIANGLE_LIST,
    }
}
fn stencil_op(value: u32) -> vk::StencilOp {
    match value {
        ffi::At1VkStencilOperation_Zero => vk::StencilOp::ZERO,
        ffi::At1VkStencilOperation_Replace => vk::StencilOp::REPLACE,
        ffi::At1VkStencilOperation_Invert => vk::StencilOp::INVERT,
        ffi::At1VkStencilOperation_IncrementClamp => vk::StencilOp::INCREMENT_AND_CLAMP,
        ffi::At1VkStencilOperation_DecrementClamp => vk::StencilOp::DECREMENT_AND_CLAMP,
        ffi::At1VkStencilOperation_IncrementWrap => vk::StencilOp::INCREMENT_AND_WRAP,
        ffi::At1VkStencilOperation_DecrementWrap => vk::StencilOp::DECREMENT_AND_WRAP,
        _ => vk::StencilOp::KEEP,
    }
}
pub(crate) fn stencil_face(
    value: &ffi::At1VkStencilFaceState,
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
        ffi::At1VkVertexFormat_Float32 => vk::Format::R32_SFLOAT,
        ffi::At1VkVertexFormat_Float32x2 => vk::Format::R32G32_SFLOAT,
        ffi::At1VkVertexFormat_Float32x3 => vk::Format::R32G32B32_SFLOAT,
        ffi::At1VkVertexFormat_Float32x4 => vk::Format::R32G32B32A32_SFLOAT,
        ffi::At1VkVertexFormat_Uint32 => vk::Format::R32_UINT,
        _ => return None,
    })
}
pub(crate) fn pipeline_stages(value: u32) -> vk::PipelineStageFlags2 {
    let mut result = vk::PipelineStageFlags2::empty();
    if value & ffi::At1VkShaderStage_Vertex != 0 {
        result |= vk::PipelineStageFlags2::VERTEX_SHADER;
    }
    if value & ffi::At1VkShaderStage_Fragment != 0 {
        result |= vk::PipelineStageFlags2::FRAGMENT_SHADER;
    }
    if value & ffi::At1VkShaderStage_Compute != 0 {
        result |= vk::PipelineStageFlags2::COMPUTE_SHADER;
    }
    result
}

pub(crate) fn descriptor_type(
    entry: &ffi::At1VkDescriptorSetLayoutEntry,
) -> Result<vk::DescriptorType, String> {
    use ffi::*;
    Ok(match entry.kind {
        At1VkBinding_UniformBuffer if entry.hasDynamicOffset != 0 => vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC,
        At1VkBinding_UniformBuffer => vk::DescriptorType::UNIFORM_BUFFER,
        At1VkBinding_StorageBuffer | At1VkBinding_ReadOnlyStorageBuffer if entry.hasDynamicOffset != 0 => vk::DescriptorType::STORAGE_BUFFER_DYNAMIC,
        At1VkBinding_StorageBuffer | At1VkBinding_ReadOnlyStorageBuffer => vk::DescriptorType::STORAGE_BUFFER,
        At1VkBinding_FilteringSampler | At1VkBinding_NonFilteringSampler | At1VkBinding_ComparisonSampler => vk::DescriptorType::SAMPLER,
        At1VkBinding_FloatImage | At1VkBinding_UnfilterableFloatImage | At1VkBinding_DepthImage |
            At1VkBinding_UintImage | At1VkBinding_SintImage => vk::DescriptorType::SAMPLED_IMAGE,
        At1VkBinding_ReadOnlyStorageImage | At1VkBinding_WriteOnlyStorageImage | At1VkBinding_ReadWriteStorageImage => vk::DescriptorType::STORAGE_IMAGE,
        _ => return Err(format!("binding {} has no resource kind", entry.binding)),
    })
}
