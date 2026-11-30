//! C descriptor translation for the game-owned HAL backend.
use crate::{ffi, wgt};
use std::num::{NonZeroU32, NonZeroU64};

pub(crate) fn format(value: u32) -> Option<wgt::TextureFormat> {
    Some(match value {
        ffi::WGPUTextureFormat_R8Unorm => wgt::TextureFormat::R8Unorm,
        ffi::WGPUTextureFormat_R8Snorm => wgt::TextureFormat::R8Snorm,
        ffi::WGPUTextureFormat_R8Uint => wgt::TextureFormat::R8Uint,
        ffi::WGPUTextureFormat_R8Sint => wgt::TextureFormat::R8Sint,
        ffi::WGPUTextureFormat_R16Unorm => wgt::TextureFormat::R16Unorm,
        ffi::WGPUTextureFormat_R16Snorm => wgt::TextureFormat::R16Snorm,
        ffi::WGPUTextureFormat_R16Uint => wgt::TextureFormat::R16Uint,
        ffi::WGPUTextureFormat_R16Sint => wgt::TextureFormat::R16Sint,
        ffi::WGPUTextureFormat_R16Float => wgt::TextureFormat::R16Float,
        ffi::WGPUTextureFormat_RG8Unorm => wgt::TextureFormat::Rg8Unorm,
        ffi::WGPUTextureFormat_RG8Snorm => wgt::TextureFormat::Rg8Snorm,
        ffi::WGPUTextureFormat_RG8Uint => wgt::TextureFormat::Rg8Uint,
        ffi::WGPUTextureFormat_RG8Sint => wgt::TextureFormat::Rg8Sint,
        ffi::WGPUTextureFormat_R32Float => wgt::TextureFormat::R32Float,
        ffi::WGPUTextureFormat_R32Uint => wgt::TextureFormat::R32Uint,
        ffi::WGPUTextureFormat_R32Sint => wgt::TextureFormat::R32Sint,
        ffi::WGPUTextureFormat_RG16Unorm => wgt::TextureFormat::Rg16Unorm,
        ffi::WGPUTextureFormat_RG16Snorm => wgt::TextureFormat::Rg16Snorm,
        ffi::WGPUTextureFormat_RG16Uint => wgt::TextureFormat::Rg16Uint,
        ffi::WGPUTextureFormat_RG16Sint => wgt::TextureFormat::Rg16Sint,
        ffi::WGPUTextureFormat_RG16Float => wgt::TextureFormat::Rg16Float,
        ffi::WGPUTextureFormat_RGBA8Unorm => wgt::TextureFormat::Rgba8Unorm,
        ffi::WGPUTextureFormat_RGBA8UnormSrgb => wgt::TextureFormat::Rgba8UnormSrgb,
        ffi::WGPUTextureFormat_RGBA8Snorm => wgt::TextureFormat::Rgba8Snorm,
        ffi::WGPUTextureFormat_RGBA8Uint => wgt::TextureFormat::Rgba8Uint,
        ffi::WGPUTextureFormat_RGBA8Sint => wgt::TextureFormat::Rgba8Sint,
        ffi::WGPUTextureFormat_BGRA8Unorm => wgt::TextureFormat::Bgra8Unorm,
        ffi::WGPUTextureFormat_BGRA8UnormSrgb => wgt::TextureFormat::Bgra8UnormSrgb,
        ffi::WGPUTextureFormat_RGB10A2Uint => wgt::TextureFormat::Rgb10a2Uint,
        ffi::WGPUTextureFormat_RGB10A2Unorm => wgt::TextureFormat::Rgb10a2Unorm,
        ffi::WGPUTextureFormat_RG11B10Ufloat => wgt::TextureFormat::Rg11b10Ufloat,
        ffi::WGPUTextureFormat_RGB9E5Ufloat => wgt::TextureFormat::Rgb9e5Ufloat,
        ffi::WGPUTextureFormat_RG32Float => wgt::TextureFormat::Rg32Float,
        ffi::WGPUTextureFormat_RG32Uint => wgt::TextureFormat::Rg32Uint,
        ffi::WGPUTextureFormat_RG32Sint => wgt::TextureFormat::Rg32Sint,
        ffi::WGPUTextureFormat_RGBA16Unorm => wgt::TextureFormat::Rgba16Unorm,
        ffi::WGPUTextureFormat_RGBA16Snorm => wgt::TextureFormat::Rgba16Snorm,
        ffi::WGPUTextureFormat_RGBA16Uint => wgt::TextureFormat::Rgba16Uint,
        ffi::WGPUTextureFormat_RGBA16Sint => wgt::TextureFormat::Rgba16Sint,
        ffi::WGPUTextureFormat_RGBA16Float => wgt::TextureFormat::Rgba16Float,
        ffi::WGPUTextureFormat_RGBA32Float => wgt::TextureFormat::Rgba32Float,
        ffi::WGPUTextureFormat_RGBA32Uint => wgt::TextureFormat::Rgba32Uint,
        ffi::WGPUTextureFormat_RGBA32Sint => wgt::TextureFormat::Rgba32Sint,
        ffi::WGPUTextureFormat_Stencil8 => wgt::TextureFormat::Stencil8,
        ffi::WGPUTextureFormat_Depth16Unorm => wgt::TextureFormat::Depth16Unorm,
        ffi::WGPUTextureFormat_Depth24Plus => wgt::TextureFormat::Depth24Plus,
        ffi::WGPUTextureFormat_Depth24PlusStencil8 => wgt::TextureFormat::Depth24PlusStencil8,
        ffi::WGPUTextureFormat_Depth32Float => wgt::TextureFormat::Depth32Float,
        ffi::WGPUTextureFormat_Depth32FloatStencil8 => wgt::TextureFormat::Depth32FloatStencil8,
        ffi::WGPUTextureFormat_BC1RGBAUnorm => wgt::TextureFormat::Bc1RgbaUnorm,
        ffi::WGPUTextureFormat_BC1RGBAUnormSrgb => wgt::TextureFormat::Bc1RgbaUnormSrgb,
        ffi::WGPUTextureFormat_BC2RGBAUnorm => wgt::TextureFormat::Bc2RgbaUnorm,
        ffi::WGPUTextureFormat_BC2RGBAUnormSrgb => wgt::TextureFormat::Bc2RgbaUnormSrgb,
        ffi::WGPUTextureFormat_BC3RGBAUnorm => wgt::TextureFormat::Bc3RgbaUnorm,
        ffi::WGPUTextureFormat_BC3RGBAUnormSrgb => wgt::TextureFormat::Bc3RgbaUnormSrgb,
        ffi::WGPUTextureFormat_BC4RUnorm => wgt::TextureFormat::Bc4RUnorm,
        ffi::WGPUTextureFormat_BC4RSnorm => wgt::TextureFormat::Bc4RSnorm,
        ffi::WGPUTextureFormat_BC5RGUnorm => wgt::TextureFormat::Bc5RgUnorm,
        ffi::WGPUTextureFormat_BC5RGSnorm => wgt::TextureFormat::Bc5RgSnorm,
        ffi::WGPUTextureFormat_BC6HRGBUfloat => wgt::TextureFormat::Bc6hRgbUfloat,
        ffi::WGPUTextureFormat_BC6HRGBFloat => wgt::TextureFormat::Bc6hRgbFloat,
        ffi::WGPUTextureFormat_BC7RGBAUnorm => wgt::TextureFormat::Bc7RgbaUnorm,
        ffi::WGPUTextureFormat_BC7RGBAUnormSrgb => wgt::TextureFormat::Bc7RgbaUnormSrgb,
        ffi::WGPUTextureFormat_ETC2RGB8Unorm => wgt::TextureFormat::Etc2Rgb8Unorm,
        ffi::WGPUTextureFormat_ETC2RGB8UnormSrgb => wgt::TextureFormat::Etc2Rgb8UnormSrgb,
        ffi::WGPUTextureFormat_ETC2RGB8A1Unorm => wgt::TextureFormat::Etc2Rgb8A1Unorm,
        ffi::WGPUTextureFormat_ETC2RGB8A1UnormSrgb => wgt::TextureFormat::Etc2Rgb8A1UnormSrgb,
        ffi::WGPUTextureFormat_ETC2RGBA8Unorm => wgt::TextureFormat::Etc2Rgba8Unorm,
        ffi::WGPUTextureFormat_ETC2RGBA8UnormSrgb => wgt::TextureFormat::Etc2Rgba8UnormSrgb,
        ffi::WGPUTextureFormat_EACR11Unorm => wgt::TextureFormat::EacR11Unorm,
        ffi::WGPUTextureFormat_EACR11Snorm => wgt::TextureFormat::EacR11Snorm,
        ffi::WGPUTextureFormat_EACRG11Unorm => wgt::TextureFormat::EacRg11Unorm,
        ffi::WGPUTextureFormat_EACRG11Snorm => wgt::TextureFormat::EacRg11Snorm,
        _ => return None,
    })
}

pub(crate) fn format_to_c(value: wgt::TextureFormat) -> u32 {
    match value {
        wgt::TextureFormat::R8Unorm => ffi::WGPUTextureFormat_R8Unorm,
        wgt::TextureFormat::R8Snorm => ffi::WGPUTextureFormat_R8Snorm,
        wgt::TextureFormat::R8Uint => ffi::WGPUTextureFormat_R8Uint,
        wgt::TextureFormat::R8Sint => ffi::WGPUTextureFormat_R8Sint,
        wgt::TextureFormat::R16Unorm => ffi::WGPUTextureFormat_R16Unorm,
        wgt::TextureFormat::R16Snorm => ffi::WGPUTextureFormat_R16Snorm,
        wgt::TextureFormat::R16Uint => ffi::WGPUTextureFormat_R16Uint,
        wgt::TextureFormat::R16Sint => ffi::WGPUTextureFormat_R16Sint,
        wgt::TextureFormat::R16Float => ffi::WGPUTextureFormat_R16Float,
        wgt::TextureFormat::Rg8Unorm => ffi::WGPUTextureFormat_RG8Unorm,
        wgt::TextureFormat::Rg8Snorm => ffi::WGPUTextureFormat_RG8Snorm,
        wgt::TextureFormat::Rg8Uint => ffi::WGPUTextureFormat_RG8Uint,
        wgt::TextureFormat::Rg8Sint => ffi::WGPUTextureFormat_RG8Sint,
        wgt::TextureFormat::R32Float => ffi::WGPUTextureFormat_R32Float,
        wgt::TextureFormat::R32Uint => ffi::WGPUTextureFormat_R32Uint,
        wgt::TextureFormat::R32Sint => ffi::WGPUTextureFormat_R32Sint,
        wgt::TextureFormat::Rg16Unorm => ffi::WGPUTextureFormat_RG16Unorm,
        wgt::TextureFormat::Rg16Snorm => ffi::WGPUTextureFormat_RG16Snorm,
        wgt::TextureFormat::Rg16Uint => ffi::WGPUTextureFormat_RG16Uint,
        wgt::TextureFormat::Rg16Sint => ffi::WGPUTextureFormat_RG16Sint,
        wgt::TextureFormat::Rg16Float => ffi::WGPUTextureFormat_RG16Float,
        wgt::TextureFormat::Rgba8Unorm => ffi::WGPUTextureFormat_RGBA8Unorm,
        wgt::TextureFormat::Rgba8UnormSrgb => ffi::WGPUTextureFormat_RGBA8UnormSrgb,
        wgt::TextureFormat::Rgba8Snorm => ffi::WGPUTextureFormat_RGBA8Snorm,
        wgt::TextureFormat::Rgba8Uint => ffi::WGPUTextureFormat_RGBA8Uint,
        wgt::TextureFormat::Rgba8Sint => ffi::WGPUTextureFormat_RGBA8Sint,
        wgt::TextureFormat::Bgra8Unorm => ffi::WGPUTextureFormat_BGRA8Unorm,
        wgt::TextureFormat::Bgra8UnormSrgb => ffi::WGPUTextureFormat_BGRA8UnormSrgb,
        wgt::TextureFormat::Rgb10a2Uint => ffi::WGPUTextureFormat_RGB10A2Uint,
        wgt::TextureFormat::Rgb10a2Unorm => ffi::WGPUTextureFormat_RGB10A2Unorm,
        wgt::TextureFormat::Rg11b10Ufloat => ffi::WGPUTextureFormat_RG11B10Ufloat,
        wgt::TextureFormat::Rgb9e5Ufloat => ffi::WGPUTextureFormat_RGB9E5Ufloat,
        wgt::TextureFormat::Rg32Float => ffi::WGPUTextureFormat_RG32Float,
        wgt::TextureFormat::Rg32Uint => ffi::WGPUTextureFormat_RG32Uint,
        wgt::TextureFormat::Rg32Sint => ffi::WGPUTextureFormat_RG32Sint,
        wgt::TextureFormat::Rgba16Unorm => ffi::WGPUTextureFormat_RGBA16Unorm,
        wgt::TextureFormat::Rgba16Snorm => ffi::WGPUTextureFormat_RGBA16Snorm,
        wgt::TextureFormat::Rgba16Uint => ffi::WGPUTextureFormat_RGBA16Uint,
        wgt::TextureFormat::Rgba16Sint => ffi::WGPUTextureFormat_RGBA16Sint,
        wgt::TextureFormat::Rgba16Float => ffi::WGPUTextureFormat_RGBA16Float,
        wgt::TextureFormat::Rgba32Float => ffi::WGPUTextureFormat_RGBA32Float,
        wgt::TextureFormat::Rgba32Uint => ffi::WGPUTextureFormat_RGBA32Uint,
        wgt::TextureFormat::Rgba32Sint => ffi::WGPUTextureFormat_RGBA32Sint,
        wgt::TextureFormat::Stencil8 => ffi::WGPUTextureFormat_Stencil8,
        wgt::TextureFormat::Depth16Unorm => ffi::WGPUTextureFormat_Depth16Unorm,
        wgt::TextureFormat::Depth24Plus => ffi::WGPUTextureFormat_Depth24Plus,
        wgt::TextureFormat::Depth24PlusStencil8 => ffi::WGPUTextureFormat_Depth24PlusStencil8,
        wgt::TextureFormat::Depth32Float => ffi::WGPUTextureFormat_Depth32Float,
        wgt::TextureFormat::Depth32FloatStencil8 => ffi::WGPUTextureFormat_Depth32FloatStencil8,
        wgt::TextureFormat::Bc1RgbaUnorm => ffi::WGPUTextureFormat_BC1RGBAUnorm,
        wgt::TextureFormat::Bc1RgbaUnormSrgb => ffi::WGPUTextureFormat_BC1RGBAUnormSrgb,
        wgt::TextureFormat::Bc2RgbaUnorm => ffi::WGPUTextureFormat_BC2RGBAUnorm,
        wgt::TextureFormat::Bc2RgbaUnormSrgb => ffi::WGPUTextureFormat_BC2RGBAUnormSrgb,
        wgt::TextureFormat::Bc3RgbaUnorm => ffi::WGPUTextureFormat_BC3RGBAUnorm,
        wgt::TextureFormat::Bc3RgbaUnormSrgb => ffi::WGPUTextureFormat_BC3RGBAUnormSrgb,
        wgt::TextureFormat::Bc4RUnorm => ffi::WGPUTextureFormat_BC4RUnorm,
        wgt::TextureFormat::Bc4RSnorm => ffi::WGPUTextureFormat_BC4RSnorm,
        wgt::TextureFormat::Bc5RgUnorm => ffi::WGPUTextureFormat_BC5RGUnorm,
        wgt::TextureFormat::Bc5RgSnorm => ffi::WGPUTextureFormat_BC5RGSnorm,
        wgt::TextureFormat::Bc6hRgbUfloat => ffi::WGPUTextureFormat_BC6HRGBUfloat,
        wgt::TextureFormat::Bc6hRgbFloat => ffi::WGPUTextureFormat_BC6HRGBFloat,
        wgt::TextureFormat::Bc7RgbaUnorm => ffi::WGPUTextureFormat_BC7RGBAUnorm,
        wgt::TextureFormat::Bc7RgbaUnormSrgb => ffi::WGPUTextureFormat_BC7RGBAUnormSrgb,
        wgt::TextureFormat::Etc2Rgb8Unorm => ffi::WGPUTextureFormat_ETC2RGB8Unorm,
        wgt::TextureFormat::Etc2Rgb8UnormSrgb => ffi::WGPUTextureFormat_ETC2RGB8UnormSrgb,
        wgt::TextureFormat::Etc2Rgb8A1Unorm => ffi::WGPUTextureFormat_ETC2RGB8A1Unorm,
        wgt::TextureFormat::Etc2Rgb8A1UnormSrgb => ffi::WGPUTextureFormat_ETC2RGB8A1UnormSrgb,
        wgt::TextureFormat::Etc2Rgba8Unorm => ffi::WGPUTextureFormat_ETC2RGBA8Unorm,
        wgt::TextureFormat::Etc2Rgba8UnormSrgb => ffi::WGPUTextureFormat_ETC2RGBA8UnormSrgb,
        wgt::TextureFormat::EacR11Unorm => ffi::WGPUTextureFormat_EACR11Unorm,
        wgt::TextureFormat::EacR11Snorm => ffi::WGPUTextureFormat_EACR11Snorm,
        wgt::TextureFormat::EacRg11Unorm => ffi::WGPUTextureFormat_EACRG11Unorm,
        wgt::TextureFormat::EacRg11Snorm => ffi::WGPUTextureFormat_EACRG11Snorm,
        _ => ffi::WGPUTextureFormat_Undefined,
    }
}

pub(crate) fn buffer_uses(usage: u64) -> wgt::BufferUses {
    let mut result = wgt::BufferUses::empty();
    for (flag, state) in [
        (ffi::WGPUBufferUsage_MapRead, wgt::BufferUses::MAP_READ),
        (ffi::WGPUBufferUsage_MapWrite, wgt::BufferUses::MAP_WRITE),
        (ffi::WGPUBufferUsage_CopySrc, wgt::BufferUses::COPY_SRC),
        (ffi::WGPUBufferUsage_CopyDst, wgt::BufferUses::COPY_DST),
        (ffi::WGPUBufferUsage_Index, wgt::BufferUses::INDEX),
        (ffi::WGPUBufferUsage_Vertex, wgt::BufferUses::VERTEX),
        (ffi::WGPUBufferUsage_Uniform, wgt::BufferUses::UNIFORM),
        (
            ffi::WGPUBufferUsage_Storage,
            wgt::BufferUses::STORAGE_READ_ONLY | wgt::BufferUses::STORAGE_READ_WRITE,
        ),
        (ffi::WGPUBufferUsage_Indirect, wgt::BufferUses::INDIRECT),
        (
            ffi::WGPUBufferUsage_QueryResolve,
            wgt::BufferUses::QUERY_RESOLVE,
        ),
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
        (ffi::WGPUTextureUsage_CopySrc, wgt::TextureUses::COPY_SRC),
        (ffi::WGPUTextureUsage_CopyDst, wgt::TextureUses::COPY_DST),
        (
            ffi::WGPUTextureUsage_TextureBinding,
            wgt::TextureUses::RESOURCE,
        ),
        (
            ffi::WGPUTextureUsage_StorageBinding,
            wgt::TextureUses::STORAGE_READ_ONLY
                | wgt::TextureUses::STORAGE_WRITE_ONLY
                | wgt::TextureUses::STORAGE_READ_WRITE,
        ),
        (
            ffi::WGPUTextureUsage_RenderAttachment,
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
        ffi::WGPUTextureAspect_DepthOnly => wgt::TextureAspect::DepthOnly,
        ffi::WGPUTextureAspect_StencilOnly => wgt::TextureAspect::StencilOnly,
        _ => wgt::TextureAspect::All,
    }
}

pub(crate) fn dimension(value: u32) -> wgt::TextureDimension {
    match value {
        ffi::WGPUTextureDimension_1D => wgt::TextureDimension::D1,
        ffi::WGPUTextureDimension_3D => wgt::TextureDimension::D3,
        _ => wgt::TextureDimension::D2,
    }
}

pub(crate) fn view_dimension(value: u32) -> wgt::TextureViewDimension {
    match value {
        ffi::WGPUTextureViewDimension_1D => wgt::TextureViewDimension::D1,
        ffi::WGPUTextureViewDimension_2DArray => wgt::TextureViewDimension::D2Array,
        ffi::WGPUTextureViewDimension_Cube => wgt::TextureViewDimension::Cube,
        ffi::WGPUTextureViewDimension_CubeArray => wgt::TextureViewDimension::CubeArray,
        ffi::WGPUTextureViewDimension_3D => wgt::TextureViewDimension::D3,
        _ => wgt::TextureViewDimension::D2,
    }
}

pub(crate) fn compare(value: u32) -> wgt::CompareFunction {
    match value {
        ffi::WGPUCompareFunction_Never => wgt::CompareFunction::Never,
        ffi::WGPUCompareFunction_Less => wgt::CompareFunction::Less,
        ffi::WGPUCompareFunction_Equal => wgt::CompareFunction::Equal,
        ffi::WGPUCompareFunction_LessEqual => wgt::CompareFunction::LessEqual,
        ffi::WGPUCompareFunction_Greater => wgt::CompareFunction::Greater,
        ffi::WGPUCompareFunction_NotEqual => wgt::CompareFunction::NotEqual,
        ffi::WGPUCompareFunction_GreaterEqual => wgt::CompareFunction::GreaterEqual,
        _ => wgt::CompareFunction::Always,
    }
}

fn blend_factor(value: u32, default: wgt::BlendFactor) -> wgt::BlendFactor {
    match value {
        ffi::WGPUBlendFactor_Zero => wgt::BlendFactor::Zero,
        ffi::WGPUBlendFactor_One => wgt::BlendFactor::One,
        ffi::WGPUBlendFactor_Src => wgt::BlendFactor::Src,
        ffi::WGPUBlendFactor_OneMinusSrc => wgt::BlendFactor::OneMinusSrc,
        ffi::WGPUBlendFactor_SrcAlpha => wgt::BlendFactor::SrcAlpha,
        ffi::WGPUBlendFactor_OneMinusSrcAlpha => wgt::BlendFactor::OneMinusSrcAlpha,
        ffi::WGPUBlendFactor_Dst => wgt::BlendFactor::Dst,
        ffi::WGPUBlendFactor_OneMinusDst => wgt::BlendFactor::OneMinusDst,
        ffi::WGPUBlendFactor_DstAlpha => wgt::BlendFactor::DstAlpha,
        ffi::WGPUBlendFactor_OneMinusDstAlpha => wgt::BlendFactor::OneMinusDstAlpha,
        ffi::WGPUBlendFactor_SrcAlphaSaturated => wgt::BlendFactor::SrcAlphaSaturated,
        ffi::WGPUBlendFactor_Constant => wgt::BlendFactor::Constant,
        ffi::WGPUBlendFactor_OneMinusConstant => wgt::BlendFactor::OneMinusConstant,
        ffi::WGPUBlendFactor_Src1 => wgt::BlendFactor::Src1,
        ffi::WGPUBlendFactor_OneMinusSrc1 => wgt::BlendFactor::OneMinusSrc1,
        ffi::WGPUBlendFactor_Src1Alpha => wgt::BlendFactor::Src1Alpha,
        ffi::WGPUBlendFactor_OneMinusSrc1Alpha => wgt::BlendFactor::OneMinusSrc1Alpha,
        _ => default,
    }
}

fn blend_component(value: &ffi::WGPUBlendComponent) -> wgt::BlendComponent {
    wgt::BlendComponent {
        src_factor: blend_factor(value.srcFactor, wgt::BlendFactor::One),
        dst_factor: blend_factor(value.dstFactor, wgt::BlendFactor::Zero),
        operation: match value.operation {
            ffi::WGPUBlendOperation_Subtract => wgt::BlendOperation::Subtract,
            ffi::WGPUBlendOperation_ReverseSubtract => wgt::BlendOperation::ReverseSubtract,
            ffi::WGPUBlendOperation_Min => wgt::BlendOperation::Min,
            ffi::WGPUBlendOperation_Max => wgt::BlendOperation::Max,
            _ => wgt::BlendOperation::Add,
        },
    }
}

pub(crate) fn blend(value: &ffi::WGPUBlendState) -> wgt::BlendState {
    wgt::BlendState {
        color: blend_component(&value.color),
        alpha: blend_component(&value.alpha),
    }
}

pub(crate) fn primitive(value: &ffi::WGPUPrimitiveState) -> wgt::PrimitiveState {
    wgt::PrimitiveState {
        topology: match value.topology {
            ffi::WGPUPrimitiveTopology_PointList => wgt::PrimitiveTopology::PointList,
            ffi::WGPUPrimitiveTopology_LineList => wgt::PrimitiveTopology::LineList,
            ffi::WGPUPrimitiveTopology_LineStrip => wgt::PrimitiveTopology::LineStrip,
            ffi::WGPUPrimitiveTopology_TriangleStrip => wgt::PrimitiveTopology::TriangleStrip,
            _ => wgt::PrimitiveTopology::TriangleList,
        },
        strip_index_format: match value.stripIndexFormat {
            ffi::WGPUIndexFormat_Uint16 => Some(wgt::IndexFormat::Uint16),
            ffi::WGPUIndexFormat_Uint32 => Some(wgt::IndexFormat::Uint32),
            _ => None,
        },
        front_face: if value.frontFace == ffi::WGPUFrontFace_CW {
            wgt::FrontFace::Cw
        } else {
            wgt::FrontFace::Ccw
        },
        cull_mode: match value.cullMode {
            ffi::WGPUCullMode_Front => Some(wgt::Face::Front),
            ffi::WGPUCullMode_Back => Some(wgt::Face::Back),
            _ => None,
        },
        unclipped_depth: value.unclippedDepth != 0,
        polygon_mode: wgt::PolygonMode::Fill,
        conservative: false,
    }
}

fn stencil_operation(value: u32) -> wgt::StencilOperation {
    match value {
        ffi::WGPUStencilOperation_Zero => wgt::StencilOperation::Zero,
        ffi::WGPUStencilOperation_Replace => wgt::StencilOperation::Replace,
        ffi::WGPUStencilOperation_Invert => wgt::StencilOperation::Invert,
        ffi::WGPUStencilOperation_IncrementClamp => wgt::StencilOperation::IncrementClamp,
        ffi::WGPUStencilOperation_DecrementClamp => wgt::StencilOperation::DecrementClamp,
        ffi::WGPUStencilOperation_IncrementWrap => wgt::StencilOperation::IncrementWrap,
        ffi::WGPUStencilOperation_DecrementWrap => wgt::StencilOperation::DecrementWrap,
        _ => wgt::StencilOperation::Keep,
    }
}

fn stencil_face(value: &ffi::WGPUStencilFaceState) -> wgt::StencilFaceState {
    wgt::StencilFaceState {
        compare: compare(value.compare),
        fail_op: stencil_operation(value.failOp),
        depth_fail_op: stencil_operation(value.depthFailOp),
        pass_op: stencil_operation(value.passOp),
    }
}

pub(crate) fn depth_stencil(value: &ffi::WGPUDepthStencilState) -> Option<wgt::DepthStencilState> {
    Some(wgt::DepthStencilState {
        format: format(value.format)?,
        depth_write_enabled: if value.depthWriteEnabled == ffi::WGPUOptionalBool_Undefined {
            None
        } else {
            Some(value.depthWriteEnabled == ffi::WGPUOptionalBool_True)
        },
        depth_compare: if value.depthCompare == ffi::WGPUCompareFunction_Undefined {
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
    value: &ffi::WGPUBindGroupLayoutEntry,
) -> Result<wgt::BindGroupLayoutEntry, String> {
    let ty = if value.buffer.type_ != ffi::WGPUBufferBindingType_BindingNotUsed {
        wgt::BindingType::Buffer {
            ty: match value.buffer.type_ {
                ffi::WGPUBufferBindingType_Storage => {
                    wgt::BufferBindingType::Storage { read_only: false }
                }
                ffi::WGPUBufferBindingType_ReadOnlyStorage => {
                    wgt::BufferBindingType::Storage { read_only: true }
                }
                ffi::WGPUBufferBindingType_Uniform | ffi::WGPUBufferBindingType_Undefined => {
                    wgt::BufferBindingType::Uniform
                }
                _ => return Err("unsupported buffer binding type".into()),
            },
            has_dynamic_offset: value.buffer.hasDynamicOffset != 0,
            min_binding_size: NonZeroU64::new(value.buffer.minBindingSize),
        }
    } else if value.sampler.type_ != ffi::WGPUSamplerBindingType_BindingNotUsed {
        wgt::BindingType::Sampler(match value.sampler.type_ {
            ffi::WGPUSamplerBindingType_NonFiltering => wgt::SamplerBindingType::NonFiltering,
            ffi::WGPUSamplerBindingType_Comparison => wgt::SamplerBindingType::Comparison,
            ffi::WGPUSamplerBindingType_Filtering | ffi::WGPUSamplerBindingType_Undefined => {
                wgt::SamplerBindingType::Filtering
            }
            _ => return Err("unsupported sampler binding type".into()),
        })
    } else if value.texture.sampleType != ffi::WGPUTextureSampleType_BindingNotUsed {
        wgt::BindingType::Texture {
            sample_type: match value.texture.sampleType {
                ffi::WGPUTextureSampleType_UnfilterableFloat => {
                    wgt::TextureSampleType::Float { filterable: false }
                }
                ffi::WGPUTextureSampleType_Depth => wgt::TextureSampleType::Depth,
                ffi::WGPUTextureSampleType_Sint => wgt::TextureSampleType::Sint,
                ffi::WGPUTextureSampleType_Uint => wgt::TextureSampleType::Uint,
                ffi::WGPUTextureSampleType_Float | ffi::WGPUTextureSampleType_Undefined => {
                    wgt::TextureSampleType::Float { filterable: true }
                }
                _ => return Err("unsupported texture sample type".into()),
            },
            view_dimension: view_dimension(value.texture.viewDimension),
            multisampled: value.texture.multisampled != 0,
        }
    } else if value.storageTexture.access != ffi::WGPUStorageTextureAccess_BindingNotUsed {
        wgt::BindingType::StorageTexture {
            access: match value.storageTexture.access {
                ffi::WGPUStorageTextureAccess_ReadOnly => wgt::StorageTextureAccess::ReadOnly,
                ffi::WGPUStorageTextureAccess_ReadWrite => wgt::StorageTextureAccess::ReadWrite,
                ffi::WGPUStorageTextureAccess_WriteOnly
                | ffi::WGPUStorageTextureAccess_Undefined => wgt::StorageTextureAccess::WriteOnly,
                _ => return Err("unsupported storage texture access".into()),
            },
            format: format(value.storageTexture.format)
                .ok_or("unsupported storage texture format")?,
            view_dimension: view_dimension(value.storageTexture.viewDimension),
        }
    } else {
        return Err(format!("binding {} has no resource type", value.binding));
    };
    if value.bindingArraySize != 0 {
        return Err("binding arrays are not part of the game HAL interface".into());
    }
    Ok(wgt::BindGroupLayoutEntry {
        binding: value.binding,
        visibility: wgt::ShaderStages::from_bits_truncate(value.visibility as u32),
        ty,
        count: NonZeroU32::new(value.bindingArraySize),
    })
}

pub(crate) fn vertex_format(value: u32) -> Option<wgt::VertexFormat> {
    Some(match value {
        ffi::WGPUVertexFormat_Uint8 => wgt::VertexFormat::Uint8,
        ffi::WGPUVertexFormat_Uint8x2 => wgt::VertexFormat::Uint8x2,
        ffi::WGPUVertexFormat_Uint8x4 => wgt::VertexFormat::Uint8x4,
        ffi::WGPUVertexFormat_Sint8 => wgt::VertexFormat::Sint8,
        ffi::WGPUVertexFormat_Sint8x2 => wgt::VertexFormat::Sint8x2,
        ffi::WGPUVertexFormat_Sint8x4 => wgt::VertexFormat::Sint8x4,
        ffi::WGPUVertexFormat_Unorm8 => wgt::VertexFormat::Unorm8,
        ffi::WGPUVertexFormat_Unorm8x2 => wgt::VertexFormat::Unorm8x2,
        ffi::WGPUVertexFormat_Unorm8x4 => wgt::VertexFormat::Unorm8x4,
        ffi::WGPUVertexFormat_Snorm8 => wgt::VertexFormat::Snorm8,
        ffi::WGPUVertexFormat_Snorm8x2 => wgt::VertexFormat::Snorm8x2,
        ffi::WGPUVertexFormat_Snorm8x4 => wgt::VertexFormat::Snorm8x4,
        ffi::WGPUVertexFormat_Uint16 => wgt::VertexFormat::Uint16,
        ffi::WGPUVertexFormat_Uint16x2 => wgt::VertexFormat::Uint16x2,
        ffi::WGPUVertexFormat_Uint16x4 => wgt::VertexFormat::Uint16x4,
        ffi::WGPUVertexFormat_Sint16 => wgt::VertexFormat::Sint16,
        ffi::WGPUVertexFormat_Sint16x2 => wgt::VertexFormat::Sint16x2,
        ffi::WGPUVertexFormat_Sint16x4 => wgt::VertexFormat::Sint16x4,
        ffi::WGPUVertexFormat_Unorm16 => wgt::VertexFormat::Unorm16,
        ffi::WGPUVertexFormat_Unorm16x2 => wgt::VertexFormat::Unorm16x2,
        ffi::WGPUVertexFormat_Unorm16x4 => wgt::VertexFormat::Unorm16x4,
        ffi::WGPUVertexFormat_Snorm16 => wgt::VertexFormat::Snorm16,
        ffi::WGPUVertexFormat_Snorm16x2 => wgt::VertexFormat::Snorm16x2,
        ffi::WGPUVertexFormat_Snorm16x4 => wgt::VertexFormat::Snorm16x4,
        ffi::WGPUVertexFormat_Float16 => wgt::VertexFormat::Float16,
        ffi::WGPUVertexFormat_Float16x2 => wgt::VertexFormat::Float16x2,
        ffi::WGPUVertexFormat_Float16x4 => wgt::VertexFormat::Float16x4,
        ffi::WGPUVertexFormat_Float32 => wgt::VertexFormat::Float32,
        ffi::WGPUVertexFormat_Float32x2 => wgt::VertexFormat::Float32x2,
        ffi::WGPUVertexFormat_Float32x3 => wgt::VertexFormat::Float32x3,
        ffi::WGPUVertexFormat_Float32x4 => wgt::VertexFormat::Float32x4,
        ffi::WGPUVertexFormat_Uint32 => wgt::VertexFormat::Uint32,
        ffi::WGPUVertexFormat_Uint32x2 => wgt::VertexFormat::Uint32x2,
        ffi::WGPUVertexFormat_Uint32x3 => wgt::VertexFormat::Uint32x3,
        ffi::WGPUVertexFormat_Uint32x4 => wgt::VertexFormat::Uint32x4,
        ffi::WGPUVertexFormat_Sint32 => wgt::VertexFormat::Sint32,
        ffi::WGPUVertexFormat_Sint32x2 => wgt::VertexFormat::Sint32x2,
        ffi::WGPUVertexFormat_Sint32x3 => wgt::VertexFormat::Sint32x3,
        ffi::WGPUVertexFormat_Sint32x4 => wgt::VertexFormat::Sint32x4,
        ffi::WGPUVertexFormat_Unorm10_10_10_2 => wgt::VertexFormat::Unorm10_10_10_2,
        ffi::WGPUVertexFormat_Unorm8x4BGRA => wgt::VertexFormat::Unorm8x4Bgra,
        _ => return None,
    })
}
