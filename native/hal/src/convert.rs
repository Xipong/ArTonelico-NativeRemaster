//! C descriptor translation for the game-owned HAL backend.
use crate::{ffi, wgt};
use std::num::NonZeroU64;

// The game and its draw fixtures create only these texture formats.
macro_rules! texture_formats {
    ($($abi:ident => $hal:ident),* $(,)?) => {
        pub(crate) fn format(value: u32) -> Option<wgt::TextureFormat> {
            match value {
                $(ffi::$abi => Some(wgt::TextureFormat::$hal),)*
                _ => None,
            }
        }

        pub(crate) fn format_to_c(value: wgt::TextureFormat) -> u32 {
            match value {
                $(wgt::TextureFormat::$hal => ffi::$abi,)*
                _ => ffi::At1HalTextureFormat_Undefined,
            }
        }
    };
}

texture_formats! {
    At1HalTextureFormat_R8Unorm => R8Unorm,
    At1HalTextureFormat_R8Uint => R8Uint,
    At1HalTextureFormat_R16Uint => R16Uint,
    At1HalTextureFormat_R16Float => R16Float,
    At1HalTextureFormat_RG8Unorm => Rg8Unorm,
    At1HalTextureFormat_R32Uint => R32Uint,
    At1HalTextureFormat_RGBA8Unorm => Rgba8Unorm,
    At1HalTextureFormat_RGBA8UnormSrgb => Rgba8UnormSrgb,
    At1HalTextureFormat_BGRA8Unorm => Bgra8Unorm,
    At1HalTextureFormat_BGRA8UnormSrgb => Bgra8UnormSrgb,
    At1HalTextureFormat_RG32Float => Rg32Float,
    At1HalTextureFormat_RG32Uint => Rg32Uint,
    At1HalTextureFormat_RGBA16Float => Rgba16Float,
    At1HalTextureFormat_RGBA32Float => Rgba32Float,
    At1HalTextureFormat_RGBA32Uint => Rgba32Uint,
    At1HalTextureFormat_Depth16Unorm => Depth16Unorm,
    At1HalTextureFormat_Depth24PlusStencil8 => Depth24PlusStencil8,
    At1HalTextureFormat_Depth32Float => Depth32Float,
    At1HalTextureFormat_Depth32FloatStencil8 => Depth32FloatStencil8,
    At1HalTextureFormat_BC1RGBAUnorm => Bc1RgbaUnorm,
    At1HalTextureFormat_BC2RGBAUnorm => Bc2RgbaUnorm,
    At1HalTextureFormat_BC3RGBAUnorm => Bc3RgbaUnorm,
}

pub(crate) fn buffer_uses(usage: u64) -> wgt::BufferUses {
    let mut result = wgt::BufferUses::empty();
    for (flag, state) in [
        (ffi::At1HalBufferUsage_MapRead, wgt::BufferUses::MAP_READ),
        (ffi::At1HalBufferUsage_MapWrite, wgt::BufferUses::MAP_WRITE),
        (ffi::At1HalBufferUsage_CopySrc, wgt::BufferUses::COPY_SRC),
        (ffi::At1HalBufferUsage_CopyDst, wgt::BufferUses::COPY_DST),
        (ffi::At1HalBufferUsage_Index, wgt::BufferUses::INDEX),
        (ffi::At1HalBufferUsage_Vertex, wgt::BufferUses::VERTEX),
        (ffi::At1HalBufferUsage_Uniform, wgt::BufferUses::UNIFORM),
        (
            ffi::At1HalBufferUsage_Storage,
            wgt::BufferUses::STORAGE_READ_ONLY | wgt::BufferUses::STORAGE_READ_WRITE,
        ),
        (ffi::At1HalBufferUsage_Indirect, wgt::BufferUses::INDIRECT),
    ] {
        if usage & flag != 0 {
            result |= state;
        }
    }
    result
}

pub(crate) fn texture_uses(usage: u64, format: wgt::TextureFormat) -> wgt::TextureUses {
    let mut result = wgt::TextureUses::empty();
    for (flag, state) in [
        (ffi::At1HalTextureUsage_CopySrc, wgt::TextureUses::COPY_SRC),
        (ffi::At1HalTextureUsage_CopyDst, wgt::TextureUses::COPY_DST),
        (
            ffi::At1HalTextureUsage_TextureBinding,
            wgt::TextureUses::RESOURCE,
        ),
        (
            ffi::At1HalTextureUsage_StorageBinding,
            wgt::TextureUses::STORAGE_READ_ONLY
                | wgt::TextureUses::STORAGE_WRITE_ONLY
                | wgt::TextureUses::STORAGE_READ_WRITE,
        ),
        (
            ffi::At1HalTextureUsage_RenderAttachment,
            if format.is_depth_stencil_format() {
                wgt::TextureUses::DEPTH_STENCIL_READ | wgt::TextureUses::DEPTH_STENCIL_WRITE
            } else {
                wgt::TextureUses::COLOR_TARGET
            },
        ),
    ] {
        if usage & flag != 0 {
            result |= state;
        }
    }
    result
}

pub(crate) fn aspect(value: u32) -> wgt::TextureAspect {
    match value {
        ffi::At1HalTextureAspect_DepthOnly => wgt::TextureAspect::DepthOnly,
        ffi::At1HalTextureAspect_StencilOnly => wgt::TextureAspect::StencilOnly,
        _ => wgt::TextureAspect::All,
    }
}

pub(crate) fn view_dimension(value: u32) -> wgt::TextureViewDimension {
    match value {
        ffi::At1HalTextureViewDimension_2DArray => wgt::TextureViewDimension::D2Array,
        _ => wgt::TextureViewDimension::D2,
    }
}

pub(crate) fn compare(value: u32) -> wgt::CompareFunction {
    match value {
        ffi::At1HalCompareFunction_Never => wgt::CompareFunction::Never,
        ffi::At1HalCompareFunction_Less => wgt::CompareFunction::Less,
        ffi::At1HalCompareFunction_Equal => wgt::CompareFunction::Equal,
        ffi::At1HalCompareFunction_LessEqual => wgt::CompareFunction::LessEqual,
        ffi::At1HalCompareFunction_Greater => wgt::CompareFunction::Greater,
        ffi::At1HalCompareFunction_NotEqual => wgt::CompareFunction::NotEqual,
        ffi::At1HalCompareFunction_GreaterEqual => wgt::CompareFunction::GreaterEqual,
        _ => wgt::CompareFunction::Always,
    }
}

fn blend_factor(value: u32, default: wgt::BlendFactor) -> wgt::BlendFactor {
    match value {
        ffi::At1HalBlendFactor_Zero => wgt::BlendFactor::Zero,
        ffi::At1HalBlendFactor_One => wgt::BlendFactor::One,
        ffi::At1HalBlendFactor_Src => wgt::BlendFactor::Src,
        ffi::At1HalBlendFactor_OneMinusSrc => wgt::BlendFactor::OneMinusSrc,
        ffi::At1HalBlendFactor_SrcAlpha => wgt::BlendFactor::SrcAlpha,
        ffi::At1HalBlendFactor_OneMinusSrcAlpha => wgt::BlendFactor::OneMinusSrcAlpha,
        ffi::At1HalBlendFactor_Dst => wgt::BlendFactor::Dst,
        ffi::At1HalBlendFactor_OneMinusDst => wgt::BlendFactor::OneMinusDst,
        ffi::At1HalBlendFactor_DstAlpha => wgt::BlendFactor::DstAlpha,
        ffi::At1HalBlendFactor_OneMinusDstAlpha => wgt::BlendFactor::OneMinusDstAlpha,
        ffi::At1HalBlendFactor_SrcAlphaSaturated => wgt::BlendFactor::SrcAlphaSaturated,
        ffi::At1HalBlendFactor_Constant => wgt::BlendFactor::Constant,
        ffi::At1HalBlendFactor_OneMinusConstant => wgt::BlendFactor::OneMinusConstant,
        ffi::At1HalBlendFactor_Src1 => wgt::BlendFactor::Src1,
        ffi::At1HalBlendFactor_OneMinusSrc1 => wgt::BlendFactor::OneMinusSrc1,
        ffi::At1HalBlendFactor_Src1Alpha => wgt::BlendFactor::Src1Alpha,
        ffi::At1HalBlendFactor_OneMinusSrc1Alpha => wgt::BlendFactor::OneMinusSrc1Alpha,
        _ => default,
    }
}

fn blend_component(value: &ffi::At1HalBlendComponent) -> wgt::BlendComponent {
    wgt::BlendComponent {
        src_factor: blend_factor(value.srcFactor, wgt::BlendFactor::One),
        dst_factor: blend_factor(value.dstFactor, wgt::BlendFactor::Zero),
        operation: match value.operation {
            ffi::At1HalBlendOperation_Subtract => wgt::BlendOperation::Subtract,
            ffi::At1HalBlendOperation_ReverseSubtract => wgt::BlendOperation::ReverseSubtract,
            ffi::At1HalBlendOperation_Min => wgt::BlendOperation::Min,
            ffi::At1HalBlendOperation_Max => wgt::BlendOperation::Max,
            _ => wgt::BlendOperation::Add,
        },
    }
}

pub(crate) fn blend(value: &ffi::At1HalBlendState) -> wgt::BlendState {
    wgt::BlendState {
        color: blend_component(&value.color),
        alpha: blend_component(&value.alpha),
    }
}

pub(crate) fn primitive(value: &ffi::At1HalPrimitiveState) -> wgt::PrimitiveState {
    wgt::PrimitiveState {
        topology: match value.topology {
            ffi::At1HalPrimitiveTopology_PointList => wgt::PrimitiveTopology::PointList,
            ffi::At1HalPrimitiveTopology_LineList => wgt::PrimitiveTopology::LineList,
            ffi::At1HalPrimitiveTopology_LineStrip => wgt::PrimitiveTopology::LineStrip,
            ffi::At1HalPrimitiveTopology_TriangleStrip => wgt::PrimitiveTopology::TriangleStrip,
            _ => wgt::PrimitiveTopology::TriangleList,
        },
        strip_index_format: match value.stripIndexFormat {
            ffi::At1HalIndexFormat_Uint16 => Some(wgt::IndexFormat::Uint16),
            ffi::At1HalIndexFormat_Uint32 => Some(wgt::IndexFormat::Uint32),
            _ => None,
        },
        front_face: if value.frontFace == ffi::At1HalFrontFace_CW {
            wgt::FrontFace::Cw
        } else {
            wgt::FrontFace::Ccw
        },
        cull_mode: match value.cullMode {
            ffi::At1HalCullMode_Front => Some(wgt::Face::Front),
            ffi::At1HalCullMode_Back => Some(wgt::Face::Back),
            _ => None,
        },
        unclipped_depth: value.unclippedDepth != 0,
        polygon_mode: wgt::PolygonMode::Fill,
        conservative: false,
    }
}

fn stencil_operation(value: u32) -> wgt::StencilOperation {
    match value {
        ffi::At1HalStencilOperation_Zero => wgt::StencilOperation::Zero,
        ffi::At1HalStencilOperation_Replace => wgt::StencilOperation::Replace,
        ffi::At1HalStencilOperation_Invert => wgt::StencilOperation::Invert,
        ffi::At1HalStencilOperation_IncrementClamp => wgt::StencilOperation::IncrementClamp,
        ffi::At1HalStencilOperation_DecrementClamp => wgt::StencilOperation::DecrementClamp,
        ffi::At1HalStencilOperation_IncrementWrap => wgt::StencilOperation::IncrementWrap,
        ffi::At1HalStencilOperation_DecrementWrap => wgt::StencilOperation::DecrementWrap,
        _ => wgt::StencilOperation::Keep,
    }
}

fn stencil_face(value: &ffi::At1HalStencilFaceState) -> wgt::StencilFaceState {
    wgt::StencilFaceState {
        compare: compare(value.compare),
        fail_op: stencil_operation(value.failOp),
        depth_fail_op: stencil_operation(value.depthFailOp),
        pass_op: stencil_operation(value.passOp),
    }
}

pub(crate) fn depth_stencil(value: &ffi::At1HalDepthStencilState) -> Option<wgt::DepthStencilState> {
    Some(wgt::DepthStencilState {
        format: format(value.format)?,
        depth_write_enabled: if value.depthWriteEnabled == ffi::At1HalOptionalBool_Undefined {
            None
        } else {
            Some(value.depthWriteEnabled == ffi::At1HalOptionalBool_True)
        },
        depth_compare: if value.depthCompare == ffi::At1HalCompareFunction_Undefined {
            None
        } else {
            Some(compare(value.depthCompare))
        },
        stencil: wgt::StencilState {
            front: stencil_face(&value.stencilFront),
            back: stencil_face(&value.stencilBack),
            read_mask: value.stencilReadMask,
            write_mask: value.stencilWriteMask,
        },
        bias: wgt::DepthBiasState {
            constant: value.depthBias,
            slope_scale: value.depthBiasSlopeScale,
            clamp: value.depthBiasClamp,
        },
    })
}

pub(crate) fn bgl_entry(
    value: &ffi::At1HalBindGroupLayoutEntry,
) -> Result<wgt::BindGroupLayoutEntry, String> {
    let ty = if value.buffer.type_ != ffi::At1HalBufferBindingType_BindingNotUsed {
        wgt::BindingType::Buffer {
            ty: match value.buffer.type_ {
                ffi::At1HalBufferBindingType_Storage => {
                    wgt::BufferBindingType::Storage { read_only: false }
                }
                ffi::At1HalBufferBindingType_ReadOnlyStorage => {
                    wgt::BufferBindingType::Storage { read_only: true }
                }
                ffi::At1HalBufferBindingType_Uniform | ffi::At1HalBufferBindingType_Undefined => {
                    wgt::BufferBindingType::Uniform
                }
                _ => return Err("unsupported buffer binding type".into()),
            },
            has_dynamic_offset: value.buffer.hasDynamicOffset != 0,
            min_binding_size: NonZeroU64::new(value.buffer.minBindingSize),
        }
    } else if value.sampler.type_ != ffi::At1HalSamplerBindingType_BindingNotUsed {
        wgt::BindingType::Sampler(match value.sampler.type_ {
            ffi::At1HalSamplerBindingType_NonFiltering => wgt::SamplerBindingType::NonFiltering,
            ffi::At1HalSamplerBindingType_Comparison => wgt::SamplerBindingType::Comparison,
            ffi::At1HalSamplerBindingType_Filtering | ffi::At1HalSamplerBindingType_Undefined => {
                wgt::SamplerBindingType::Filtering
            }
            _ => return Err("unsupported sampler binding type".into()),
        })
    } else if value.texture.sampleType != ffi::At1HalTextureSampleType_BindingNotUsed {
        wgt::BindingType::Texture {
            sample_type: match value.texture.sampleType {
                ffi::At1HalTextureSampleType_UnfilterableFloat => {
                    wgt::TextureSampleType::Float { filterable: false }
                }
                ffi::At1HalTextureSampleType_Depth => wgt::TextureSampleType::Depth,
                ffi::At1HalTextureSampleType_Sint => wgt::TextureSampleType::Sint,
                ffi::At1HalTextureSampleType_Uint => wgt::TextureSampleType::Uint,
                ffi::At1HalTextureSampleType_Float | ffi::At1HalTextureSampleType_Undefined => {
                    wgt::TextureSampleType::Float { filterable: true }
                }
                _ => return Err("unsupported texture sample type".into()),
            },
            view_dimension: view_dimension(value.texture.viewDimension),
            multisampled: value.texture.multisampled != 0,
        }
    } else if value.storageTexture.access != ffi::At1HalStorageTextureAccess_BindingNotUsed {
        wgt::BindingType::StorageTexture {
            access: match value.storageTexture.access {
                ffi::At1HalStorageTextureAccess_ReadOnly => wgt::StorageTextureAccess::ReadOnly,
                ffi::At1HalStorageTextureAccess_ReadWrite => wgt::StorageTextureAccess::ReadWrite,
                ffi::At1HalStorageTextureAccess_WriteOnly
                | ffi::At1HalStorageTextureAccess_Undefined => wgt::StorageTextureAccess::WriteOnly,
                _ => return Err("unsupported storage texture access".into()),
            },
            format: format(value.storageTexture.format)
                .ok_or("unsupported storage texture format")?,
            view_dimension: view_dimension(value.storageTexture.viewDimension),
        }
    } else {
        return Err(format!("binding {} has no resource type", value.binding));
    };
    Ok(wgt::BindGroupLayoutEntry {
        binding: value.binding,
        visibility: wgt::ShaderStages::from_bits_truncate(value.visibility as u32),
        ty,
        count: None,
    })
}

pub(crate) fn vertex_format(value: u32) -> Option<wgt::VertexFormat> {
    Some(match value {
        ffi::At1HalVertexFormat_Float32 => wgt::VertexFormat::Float32,
        ffi::At1HalVertexFormat_Float32x2 => wgt::VertexFormat::Float32x2,
        ffi::At1HalVertexFormat_Float32x3 => wgt::VertexFormat::Float32x3,
        ffi::At1HalVertexFormat_Float32x4 => wgt::VertexFormat::Float32x4,
        ffi::At1HalVertexFormat_Uint32 => wgt::VertexFormat::Uint32,
        _ => return None,
    })
}
