//! Translation of the renderer's compact descriptors into native Vulkan values.
use crate::ffi;
use ash::vk;

pub(crate) fn aspects(format: vk::Format) -> vk::ImageAspectFlags {
    match format {
        vk::Format::D16_UNORM | vk::Format::D32_SFLOAT => vk::ImageAspectFlags::DEPTH,
        vk::Format::D24_UNORM_S8_UINT | vk::Format::D32_SFLOAT_S8_UINT => {
            vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL
        }
        _ => vk::ImageAspectFlags::COLOR,
    }
}

pub(crate) fn unsigned_color(format: vk::Format) -> bool {
    matches!(format, vk::Format::R8_UINT | vk::Format::R16_UINT | vk::Format::R32_UINT |
        vk::Format::R32G32_UINT | vk::Format::R32G32B32A32_UINT)
}

/// Width, height and byte size of one storage block. Depth/stencil copies select
/// their aspect separately; D32S8's depth plane is a four-byte float.
pub(crate) fn block_info(format: vk::Format) -> Option<(u32, u32, u32)> {
    Some(match format {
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
        vk::Format::R32_UINT | vk::Format::R32_SFLOAT
        | vk::Format::R8G8B8A8_UNORM | vk::Format::R8G8B8A8_SRGB
        | vk::Format::B8G8R8A8_UNORM | vk::Format::B8G8R8A8_SRGB
        | vk::Format::D24_UNORM_S8_UINT | vk::Format::D32_SFLOAT
        | vk::Format::D32_SFLOAT_S8_UINT => (1, 1, 4),
        vk::Format::R32G32B32_SFLOAT => (1, 1, 12),
        _ => return None,
    })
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
