#ifndef AT1_HAL_H
#define AT1_HAL_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>

/*
 * Ar tonelico renderer's private boundary between C++ resource owners and HAL.
 * Keep GPU objects live through their recording or submission owner.
 * Some declaration syntax is derived from WebGPU-Native contributors
 * (BSD-3-Clause) and gfx-rs contributors (MIT). See licenses/hal.
 */

#define AT1_HAL_COMMA ,
#if defined(__cplusplus)
#define AT1_HAL_ENUM_ZERO_INIT(type) type(0)
#define AT1_HAL_STRUCT_ZERO_INIT {}
#define AT1_HAL_MAKE_INIT_STRUCT(type, value) (type value)
#else
#define AT1_HAL_ENUM_ZERO_INIT(type) (type)0
#define AT1_HAL_STRUCT_ZERO_INIT {0}
#define AT1_HAL_MAKE_INIT_STRUCT(type, value) ((type) value)
#endif

struct At1HalAdapterInfo;
struct At1HalBindGroupDescriptor;
struct At1HalBindGroupEntry;
struct At1HalBindGroupLayoutDescriptor;
struct At1HalBindGroupLayoutEntry;
struct At1HalBlendComponent;
struct At1HalBlendState;
struct At1HalBufferBindingLayout;
struct At1HalBufferDescriptor;
struct At1HalBufferMapCallbackInfo;
struct At1HalColor;
struct At1HalColorTargetState;
struct At1HalCommandBufferDescriptor;
struct At1HalCommandEncoderDescriptor;
struct At1HalComputePassDescriptor;
struct At1HalComputePipelineDescriptor;
struct At1HalComputeState;
struct At1HalConstantEntry;
struct At1HalDepthStencilState;
struct At1HalDeviceDescriptor;
struct At1HalDeviceLostCallbackInfo;
struct At1HalExtent3D;
struct At1HalFragmentState;
struct At1HalContextDescriptor;
struct At1HalLimits;
struct At1HalMultisampleState;
struct At1HalOrigin3D;
struct At1HalPassTimestampWrites;
struct At1HalPipelineLayoutDescriptor;
struct At1HalPrimitiveState;
struct At1HalQuerySetDescriptor;
struct At1HalQueueWorkDoneCallbackInfo;
struct At1HalRenderPassColorAttachment;
struct At1HalRenderPassDepthStencilAttachment;
struct At1HalRenderPassDescriptor;
struct At1HalRenderPipelineDescriptor;
struct At1HalAdapterOptions;
struct At1HalSamplerBindingLayout;
struct At1HalSamplerDescriptor;
struct At1HalShaderModuleDescriptor;
struct At1HalStencilFaceState;
struct At1HalStorageTextureBindingLayout;
struct At1HalStringView;
struct At1HalSurfaceCapabilities;
struct At1HalSurfaceConfiguration;
struct At1HalSurfaceDescriptor;
struct At1HalSurfaceTexture;
struct At1HalTexelCopyBufferInfo;
struct At1HalTexelCopyBufferLayout;
struct At1HalTexelCopyTextureInfo;
struct At1HalTextureBindingLayout;
struct At1HalTextureDescriptor;
struct At1HalTextureViewDescriptor;
struct At1HalUncapturedErrorCallbackInfo;
struct At1HalVertexAttribute;
struct At1HalVertexBufferLayout;
struct At1HalVertexState;

#define AT1_HAL_TRUE (UINT32_C(1))

#define AT1_HAL_FALSE (UINT32_C(0))

#define AT1_HAL_COPY_STRIDE_UNDEFINED (UINT32_MAX)

#define AT1_HAL_DEPTH_CLEAR_VALUE_UNDEFINED (NAN)

#define AT1_HAL_LIMIT_U32_UNDEFINED (UINT32_MAX)

#define AT1_HAL_LIMIT_U64_UNDEFINED (UINT64_MAX)

#define AT1_HAL_QUERY_SET_INDEX_UNDEFINED (UINT32_MAX)

#define AT1_HAL_STRLEN (SIZE_MAX)

#define AT1_HAL_WHOLE_SIZE (UINT64_MAX)

typedef struct At1HalStringView {
    char const * data;
    size_t length;
} At1HalStringView;

#define AT1_HAL_STRING_VIEW_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalStringView, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_STRLEN AT1_HAL_COMMA \
})

typedef uint64_t At1HalFlags;

typedef uint32_t At1HalBool;

typedef struct At1HalAdapterImpl* At1HalAdapter;

typedef struct At1HalBindGroupImpl* At1HalBindGroup;

typedef struct At1HalBindGroupLayoutImpl* At1HalBindGroupLayout;

typedef struct At1HalBufferImpl* At1HalBuffer;

typedef struct At1HalCommandBufferImpl* At1HalCommandBuffer;

typedef struct At1HalEncoderImpl* At1HalEncoder;

typedef struct At1HalComputePassImpl* At1HalComputePass;

typedef struct At1HalComputePipelineImpl* At1HalComputePipeline;

typedef struct At1HalDeviceImpl* At1HalDevice;

typedef struct At1HalContextImpl* At1HalContext;

typedef struct At1HalPipelineLayoutImpl* At1HalPipelineLayout;

typedef struct At1HalQuerySetImpl* At1HalQuerySet;

typedef struct At1HalQueueImpl* At1HalQueue;

typedef struct At1HalRenderPassImpl* At1HalRenderPass;

typedef struct At1HalRenderPipelineImpl* At1HalRenderPipeline;

typedef struct At1HalSamplerImpl* At1HalSampler;

typedef struct At1HalShaderModuleImpl* At1HalShaderModule;

typedef struct At1HalSurfaceImpl* At1HalSurface;

typedef struct At1HalTextureImpl* At1HalTexture;

typedef struct At1HalTextureViewImpl* At1HalTextureView;

typedef enum At1HalAdapterType {
    At1HalAdapterType_DiscreteGPU = 0x00000001,
    At1HalAdapterType_IntegratedGPU = 0x00000002,
    At1HalAdapterType_CPU = 0x00000003,
    At1HalAdapterType_Unknown = 0x00000004,
    At1HalAdapterType_Force32 = 0x7FFFFFFF
} At1HalAdapterType;

typedef enum At1HalAddressMode {
    At1HalAddressMode_Undefined = 0x00000000,
    At1HalAddressMode_ClampToEdge = 0x00000001,
    At1HalAddressMode_Repeat = 0x00000002,
    At1HalAddressMode_MirrorRepeat = 0x00000003,
    At1HalAddressMode_Force32 = 0x7FFFFFFF
} At1HalAddressMode;

typedef enum At1HalBackendType {
    At1HalBackendType_Undefined = 0x00000000,
    At1HalBackendType_D3D12 = 0x00000004,
    At1HalBackendType_Metal = 0x00000005,
    At1HalBackendType_Vulkan = 0x00000006,
    At1HalBackendType_Force32 = 0x7FFFFFFF
} At1HalBackendType;

typedef enum At1HalBlendFactor {
    At1HalBlendFactor_Undefined = 0x00000000,
    At1HalBlendFactor_Zero = 0x00000001,
    At1HalBlendFactor_One = 0x00000002,
    At1HalBlendFactor_Src = 0x00000003,
    At1HalBlendFactor_OneMinusSrc = 0x00000004,
    At1HalBlendFactor_SrcAlpha = 0x00000005,
    At1HalBlendFactor_OneMinusSrcAlpha = 0x00000006,
    At1HalBlendFactor_Dst = 0x00000007,
    At1HalBlendFactor_OneMinusDst = 0x00000008,
    At1HalBlendFactor_DstAlpha = 0x00000009,
    At1HalBlendFactor_OneMinusDstAlpha = 0x0000000A,
    At1HalBlendFactor_SrcAlphaSaturated = 0x0000000B,
    At1HalBlendFactor_Constant = 0x0000000C,
    At1HalBlendFactor_OneMinusConstant = 0x0000000D,
    At1HalBlendFactor_Src1 = 0x0000000E,
    At1HalBlendFactor_OneMinusSrc1 = 0x0000000F,
    At1HalBlendFactor_Src1Alpha = 0x00000010,
    At1HalBlendFactor_OneMinusSrc1Alpha = 0x00000011,
    At1HalBlendFactor_Force32 = 0x7FFFFFFF
} At1HalBlendFactor;

typedef enum At1HalBlendOperation {
    At1HalBlendOperation_Undefined = 0x00000000,
    At1HalBlendOperation_Add = 0x00000001,
    At1HalBlendOperation_Subtract = 0x00000002,
    At1HalBlendOperation_ReverseSubtract = 0x00000003,
    At1HalBlendOperation_Min = 0x00000004,
    At1HalBlendOperation_Max = 0x00000005,
    At1HalBlendOperation_Force32 = 0x7FFFFFFF
} At1HalBlendOperation;

typedef enum At1HalBufferBindingType {
    At1HalBufferBindingType_BindingNotUsed = 0x00000000,
    At1HalBufferBindingType_Undefined = 0x00000001,
    At1HalBufferBindingType_Uniform = 0x00000002,
    At1HalBufferBindingType_Storage = 0x00000003,
    At1HalBufferBindingType_ReadOnlyStorage = 0x00000004,
    At1HalBufferBindingType_Force32 = 0x7FFFFFFF
} At1HalBufferBindingType;

typedef enum At1HalCompareFunction {
    At1HalCompareFunction_Undefined = 0x00000000,
    At1HalCompareFunction_Never = 0x00000001,
    At1HalCompareFunction_Less = 0x00000002,
    At1HalCompareFunction_Equal = 0x00000003,
    At1HalCompareFunction_LessEqual = 0x00000004,
    At1HalCompareFunction_Greater = 0x00000005,
    At1HalCompareFunction_NotEqual = 0x00000006,
    At1HalCompareFunction_GreaterEqual = 0x00000007,
    At1HalCompareFunction_Always = 0x00000008,
    At1HalCompareFunction_Force32 = 0x7FFFFFFF
} At1HalCompareFunction;

typedef enum At1HalCompositeAlphaMode {
    At1HalCompositeAlphaMode_Auto = 0x00000000,
    At1HalCompositeAlphaMode_Opaque = 0x00000001,
    At1HalCompositeAlphaMode_Premultiplied = 0x00000002,
    At1HalCompositeAlphaMode_Unpremultiplied = 0x00000003,
    At1HalCompositeAlphaMode_Inherit = 0x00000004,
    At1HalCompositeAlphaMode_Force32 = 0x7FFFFFFF
} At1HalCompositeAlphaMode;

typedef enum At1HalCullMode {
    At1HalCullMode_Undefined = 0x00000000,
    At1HalCullMode_None = 0x00000001,
    At1HalCullMode_Front = 0x00000002,
    At1HalCullMode_Back = 0x00000003,
    At1HalCullMode_Force32 = 0x7FFFFFFF
} At1HalCullMode;

typedef enum At1HalDeviceLostReason {
    At1HalDeviceLostReason_Unknown = 0x00000001,
    At1HalDeviceLostReason_CallbackCancelled = 0x00000003,
    At1HalDeviceLostReason_FailedCreation = 0x00000004,
    At1HalDeviceLostReason_Force32 = 0x7FFFFFFF
} At1HalDeviceLostReason;

typedef enum At1HalErrorType {
    At1HalErrorType_Validation = 0x00000002,
    At1HalErrorType_OutOfMemory = 0x00000003,
    At1HalErrorType_Internal = 0x00000004,
    At1HalErrorType_Force32 = 0x7FFFFFFF
} At1HalErrorType;

typedef enum At1HalFeatureName {
    At1HalFeatureName_Depth32FloatStencil8 = 0x00000003,
    At1HalFeatureName_TimestampQuery = 0x00000009,
    At1HalFeatureName_TextureCompressionBC = 0x0000000B,
    At1HalFeatureName_DualSourceBlending = 0x00000011,
    At1HalFeatureName_PrimitiveIndex = 0x00000015,
    At1HalFeatureName_TimestampQueryInsideEncoders = 0x00030024,
    At1HalFeatureName_IndirectFirstInstance = 0x00030025,
    At1HalFeatureName_MultiDrawIndirectCount = 0x00030026,
    At1HalFeatureName_Force32 = 0x7FFFFFFF
} At1HalFeatureName;

typedef enum At1HalFilterMode {
    At1HalFilterMode_Undefined = 0x00000000,
    At1HalFilterMode_Nearest = 0x00000001,
    At1HalFilterMode_Linear = 0x00000002,
    At1HalFilterMode_Force32 = 0x7FFFFFFF
} At1HalFilterMode;

typedef enum At1HalFrontFace {
    At1HalFrontFace_Undefined = 0x00000000,
    At1HalFrontFace_CCW = 0x00000001,
    At1HalFrontFace_CW = 0x00000002,
    At1HalFrontFace_Force32 = 0x7FFFFFFF
} At1HalFrontFace;

typedef enum At1HalIndexFormat {
    At1HalIndexFormat_Undefined = 0x00000000,
    At1HalIndexFormat_Uint16 = 0x00000001,
    At1HalIndexFormat_Uint32 = 0x00000002,
    At1HalIndexFormat_Force32 = 0x7FFFFFFF
} At1HalIndexFormat;

typedef enum At1HalLoadOp {
    At1HalLoadOp_Undefined = 0x00000000,
    At1HalLoadOp_Load = 0x00000001,
    At1HalLoadOp_Clear = 0x00000002,
    At1HalLoadOp_Force32 = 0x7FFFFFFF
} At1HalLoadOp;

typedef enum At1HalMapAsyncStatus {
    At1HalMapAsyncStatus_Success = 0x00000001,
    At1HalMapAsyncStatus_Error = 0x00000003,
    At1HalMapAsyncStatus_Aborted = 0x00000004,
    At1HalMapAsyncStatus_Force32 = 0x7FFFFFFF
} At1HalMapAsyncStatus;

typedef enum At1HalMipmapFilterMode {
    At1HalMipmapFilterMode_Undefined = 0x00000000,
    At1HalMipmapFilterMode_Linear = 0x00000002,
    At1HalMipmapFilterMode_Force32 = 0x7FFFFFFF
} At1HalMipmapFilterMode;

typedef enum At1HalOptionalBool {
    At1HalOptionalBool_False = 0x00000000,
    At1HalOptionalBool_True = 0x00000001,
    At1HalOptionalBool_Undefined = 0x00000002,
    At1HalOptionalBool_Force32 = 0x7FFFFFFF
} At1HalOptionalBool;

typedef enum At1HalPowerPreference {
    At1HalPowerPreference_Undefined = 0x00000000,
    At1HalPowerPreference_LowPower = 0x00000001,
    At1HalPowerPreference_HighPerformance = 0x00000002,
    At1HalPowerPreference_Force32 = 0x7FFFFFFF
} At1HalPowerPreference;

typedef enum At1HalPresentMode {
    At1HalPresentMode_Undefined = 0x00000000,
    At1HalPresentMode_Fifo = 0x00000001,
    At1HalPresentMode_FifoRelaxed = 0x00000002,
    At1HalPresentMode_Immediate = 0x00000003,
    At1HalPresentMode_Mailbox = 0x00000004,
    At1HalPresentMode_Force32 = 0x7FFFFFFF
} At1HalPresentMode;

typedef enum At1HalPrimitiveTopology {
    At1HalPrimitiveTopology_Undefined = 0x00000000,
    At1HalPrimitiveTopology_PointList = 0x00000001,
    At1HalPrimitiveTopology_LineList = 0x00000002,
    At1HalPrimitiveTopology_LineStrip = 0x00000003,
    At1HalPrimitiveTopology_TriangleList = 0x00000004,
    At1HalPrimitiveTopology_TriangleStrip = 0x00000005,
    At1HalPrimitiveTopology_Force32 = 0x7FFFFFFF
} At1HalPrimitiveTopology;

typedef enum At1HalQueryType {
    At1HalQueryType_Occlusion = 0x00000001,
    At1HalQueryType_Timestamp = 0x00000002,
    At1HalQueryType_Force32 = 0x7FFFFFFF
} At1HalQueryType;

typedef enum At1HalQueueWorkDoneStatus {
    At1HalQueueWorkDoneStatus_Success = 0x00000001,
    At1HalQueueWorkDoneStatus_Error = 0x00000003,
    At1HalQueueWorkDoneStatus_Force32 = 0x7FFFFFFF
} At1HalQueueWorkDoneStatus;

typedef enum At1HalSamplerBindingType {
    At1HalSamplerBindingType_BindingNotUsed = 0x00000000,
    At1HalSamplerBindingType_Undefined = 0x00000001,
    At1HalSamplerBindingType_Filtering = 0x00000002,
    At1HalSamplerBindingType_NonFiltering = 0x00000003,
    At1HalSamplerBindingType_Comparison = 0x00000004,
    At1HalSamplerBindingType_Force32 = 0x7FFFFFFF
} At1HalSamplerBindingType;

typedef enum At1HalStatus {
    At1HalStatus_Success = 0x00000001,
    At1HalStatus_Error = 0x00000002,
    At1HalStatus_Force32 = 0x7FFFFFFF
} At1HalStatus;

typedef enum At1HalStencilOperation {
    At1HalStencilOperation_Undefined = 0x00000000,
    At1HalStencilOperation_Keep = 0x00000001,
    At1HalStencilOperation_Zero = 0x00000002,
    At1HalStencilOperation_Replace = 0x00000003,
    At1HalStencilOperation_Invert = 0x00000004,
    At1HalStencilOperation_IncrementClamp = 0x00000005,
    At1HalStencilOperation_DecrementClamp = 0x00000006,
    At1HalStencilOperation_IncrementWrap = 0x00000007,
    At1HalStencilOperation_DecrementWrap = 0x00000008,
    At1HalStencilOperation_Force32 = 0x7FFFFFFF
} At1HalStencilOperation;

typedef enum At1HalStorageTextureAccess {
    At1HalStorageTextureAccess_BindingNotUsed = 0x00000000,
    At1HalStorageTextureAccess_Undefined = 0x00000001,
    At1HalStorageTextureAccess_WriteOnly = 0x00000002,
    At1HalStorageTextureAccess_ReadOnly = 0x00000003,
    At1HalStorageTextureAccess_ReadWrite = 0x00000004,
    At1HalStorageTextureAccess_Force32 = 0x7FFFFFFF
} At1HalStorageTextureAccess;

typedef enum At1HalStoreOp {
    At1HalStoreOp_Undefined = 0x00000000,
    At1HalStoreOp_Store = 0x00000001,
    At1HalStoreOp_Discard = 0x00000002,
    At1HalStoreOp_Force32 = 0x7FFFFFFF
} At1HalStoreOp;

typedef enum At1HalSurfaceGetCurrentTextureStatus {
    At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal = 0x00000001,
    At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal = 0x00000002,
    At1HalSurfaceGetCurrentTextureStatus_Timeout = 0x00000003,
    At1HalSurfaceGetCurrentTextureStatus_Outdated = 0x00000004,
    At1HalSurfaceGetCurrentTextureStatus_Lost = 0x00000005,
    At1HalSurfaceGetCurrentTextureStatus_Error = 0x00000006,
    At1HalSurfaceGetCurrentTextureStatus_Force32 = 0x7FFFFFFF
} At1HalSurfaceGetCurrentTextureStatus;

typedef enum At1HalTextureAspect {
    At1HalTextureAspect_Undefined = 0x00000000,
    At1HalTextureAspect_All = 0x00000001,
    At1HalTextureAspect_StencilOnly = 0x00000002,
    At1HalTextureAspect_DepthOnly = 0x00000003,
    At1HalTextureAspect_Force32 = 0x7FFFFFFF
} At1HalTextureAspect;

typedef enum At1HalTextureFormat {
    At1HalTextureFormat_Undefined = 0x00000000,
    At1HalTextureFormat_R8Unorm = 0x00000001,
    At1HalTextureFormat_R8Uint = 0x00000003,
    At1HalTextureFormat_R16Uint = 0x00000007,
    At1HalTextureFormat_R16Float = 0x00000009,
    At1HalTextureFormat_RG8Unorm = 0x0000000A,
    At1HalTextureFormat_R32Uint = 0x0000000F,
    At1HalTextureFormat_RGBA8Unorm = 0x00000016,
    At1HalTextureFormat_RGBA8UnormSrgb = 0x00000017,
    At1HalTextureFormat_BGRA8Unorm = 0x0000001B,
    At1HalTextureFormat_BGRA8UnormSrgb = 0x0000001C,
    At1HalTextureFormat_RG32Float = 0x00000021,
    At1HalTextureFormat_RG32Uint = 0x00000022,
    At1HalTextureFormat_RGBA16Float = 0x00000028,
    At1HalTextureFormat_RGBA32Float = 0x00000029,
    At1HalTextureFormat_RGBA32Uint = 0x0000002A,
    At1HalTextureFormat_Depth16Unorm = 0x0000002D,
    At1HalTextureFormat_Depth24PlusStencil8 = 0x0000002F,
    At1HalTextureFormat_Depth32Float = 0x00000030,
    At1HalTextureFormat_Depth32FloatStencil8 = 0x00000031,
    At1HalTextureFormat_BC1RGBAUnorm = 0x00000032,
    At1HalTextureFormat_BC2RGBAUnorm = 0x00000034,
    At1HalTextureFormat_BC3RGBAUnorm = 0x00000036,
    At1HalTextureFormat_Force32 = 0x7FFFFFFF
} At1HalTextureFormat;

typedef enum At1HalTextureSampleType {
    At1HalTextureSampleType_BindingNotUsed = 0x00000000,
    At1HalTextureSampleType_Undefined = 0x00000001,
    At1HalTextureSampleType_Float = 0x00000002,
    At1HalTextureSampleType_UnfilterableFloat = 0x00000003,
    At1HalTextureSampleType_Depth = 0x00000004,
    At1HalTextureSampleType_Sint = 0x00000005,
    At1HalTextureSampleType_Uint = 0x00000006,
    At1HalTextureSampleType_Force32 = 0x7FFFFFFF
} At1HalTextureSampleType;

typedef enum At1HalTextureViewDimension {
    At1HalTextureViewDimension_Undefined = 0x00000000,
    At1HalTextureViewDimension_2D = 0x00000002,
    At1HalTextureViewDimension_2DArray = 0x00000003,
    At1HalTextureViewDimension_Force32 = 0x7FFFFFFF
} At1HalTextureViewDimension;

typedef enum At1HalVertexFormat {
    At1HalVertexFormat_Float32 = 0x0000001C,
    At1HalVertexFormat_Float32x2 = 0x0000001D,
    At1HalVertexFormat_Float32x3 = 0x0000001E,
    At1HalVertexFormat_Float32x4 = 0x0000001F,
    At1HalVertexFormat_Uint32 = 0x00000020,
    At1HalVertexFormat_Force32 = 0x7FFFFFFF
} At1HalVertexFormat;

typedef enum At1HalVertexStepMode {
    At1HalVertexStepMode_Undefined = 0x00000000,
    At1HalVertexStepMode_Vertex = 0x00000001,
    At1HalVertexStepMode_Instance = 0x00000002,
    At1HalVertexStepMode_Force32 = 0x7FFFFFFF
} At1HalVertexStepMode;

typedef At1HalFlags At1HalBufferUsage;

static const At1HalBufferUsage At1HalBufferUsage_None = 0x0000000000000000;

static const At1HalBufferUsage At1HalBufferUsage_MapRead = 0x0000000000000001;

static const At1HalBufferUsage At1HalBufferUsage_MapWrite = 0x0000000000000002;

static const At1HalBufferUsage At1HalBufferUsage_CopySrc = 0x0000000000000004;

static const At1HalBufferUsage At1HalBufferUsage_CopyDst = 0x0000000000000008;

static const At1HalBufferUsage At1HalBufferUsage_Index = 0x0000000000000010;

static const At1HalBufferUsage At1HalBufferUsage_Vertex = 0x0000000000000020;

static const At1HalBufferUsage At1HalBufferUsage_Uniform = 0x0000000000000040;

static const At1HalBufferUsage At1HalBufferUsage_Storage = 0x0000000000000080;

static const At1HalBufferUsage At1HalBufferUsage_Indirect = 0x0000000000000100;


typedef At1HalFlags At1HalColorWriteMask;

static const At1HalColorWriteMask At1HalColorWriteMask_None = 0x0000000000000000;

static const At1HalColorWriteMask At1HalColorWriteMask_Red = 0x0000000000000001;

static const At1HalColorWriteMask At1HalColorWriteMask_Green = 0x0000000000000002;

static const At1HalColorWriteMask At1HalColorWriteMask_Blue = 0x0000000000000004;

static const At1HalColorWriteMask At1HalColorWriteMask_All = 0x000000000000000F;

typedef At1HalFlags At1HalMapMode;

static const At1HalMapMode At1HalMapMode_Read = 0x0000000000000001;

static const At1HalMapMode At1HalMapMode_Write = 0x0000000000000002;

typedef At1HalFlags At1HalShaderStage;

static const At1HalShaderStage At1HalShaderStage_None = 0x0000000000000000;

static const At1HalShaderStage At1HalShaderStage_Vertex = 0x0000000000000001;

static const At1HalShaderStage At1HalShaderStage_Fragment = 0x0000000000000002;

static const At1HalShaderStage At1HalShaderStage_Compute = 0x0000000000000004;

typedef At1HalFlags At1HalTextureUsage;

static const At1HalTextureUsage At1HalTextureUsage_None = 0x0000000000000000;

static const At1HalTextureUsage At1HalTextureUsage_CopySrc = 0x0000000000000001;

static const At1HalTextureUsage At1HalTextureUsage_CopyDst = 0x0000000000000002;

static const At1HalTextureUsage At1HalTextureUsage_TextureBinding = 0x0000000000000004;

static const At1HalTextureUsage At1HalTextureUsage_StorageBinding = 0x0000000000000008;

static const At1HalTextureUsage At1HalTextureUsage_RenderAttachment = 0x0000000000000010;

// Private renderer contract, not a WebGPU usage: each copy from this RGBA8
// storage scratch reads only texels written by an earlier ordered dispatch.
// Contents outside the written rectangle are unspecified. Never bind a
// published color plane or a sampled texture with this flag.
static const At1HalTextureUsage At1HalTextureUsage_ScratchWriteBeforeRead = 0x0000000000000020;

typedef void (*At1HalBufferMapCallback)(At1HalMapAsyncStatus status, At1HalStringView message, void* userdata1);

typedef void (*At1HalDeviceLostCallback)(At1HalDevice const * device, At1HalDeviceLostReason reason, At1HalStringView message, void* userdata1);

typedef void (*At1HalQueueWorkDoneCallback)(At1HalQueueWorkDoneStatus status, At1HalStringView message, void* userdata1);

typedef void (*At1HalUncapturedErrorCallback)(At1HalDevice const * device, At1HalErrorType type, At1HalStringView message, void* userdata1);

typedef struct At1HalBufferMapCallbackInfo {
    At1HalBufferMapCallback callback;
    void* userdata1;
} At1HalBufferMapCallbackInfo;

#define AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBufferMapCallbackInfo, { \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalDeviceLostCallbackInfo {
    At1HalDeviceLostCallback callback;
    void* userdata1;
} At1HalDeviceLostCallbackInfo;

#define AT1_HAL_DEVICE_LOST_CALLBACK_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalDeviceLostCallbackInfo, { \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalQueueWorkDoneCallbackInfo {
    At1HalQueueWorkDoneCallback callback;
    void* userdata1;
} At1HalQueueWorkDoneCallbackInfo;

#define AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalQueueWorkDoneCallbackInfo, { \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalUncapturedErrorCallbackInfo {
    At1HalUncapturedErrorCallback callback;
    void* userdata1;
} At1HalUncapturedErrorCallbackInfo;

#define AT1_HAL_UNCAPTURED_ERROR_CALLBACK_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalUncapturedErrorCallbackInfo, { \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalAdapterInfo {
    At1HalStringView vendor;
    At1HalStringView architecture;
    At1HalStringView device;
    At1HalStringView description;
    At1HalBackendType backendType;
    At1HalAdapterType adapterType;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t subgroupMinSize;
    uint32_t subgroupMaxSize;
} At1HalAdapterInfo;

#define AT1_HAL_ADAPTER_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalAdapterInfo, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    At1HalBackendType_Undefined AT1_HAL_COMMA \
    AT1_HAL_ENUM_ZERO_INIT(At1HalAdapterType) AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
})

typedef struct At1HalBlendComponent {
    At1HalBlendOperation operation;
    At1HalBlendFactor srcFactor;
    At1HalBlendFactor dstFactor;
} At1HalBlendComponent;

#define AT1_HAL_BLEND_COMPONENT_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBlendComponent, { \
    At1HalBlendOperation_Undefined AT1_HAL_COMMA \
    At1HalBlendFactor_Undefined AT1_HAL_COMMA \
    At1HalBlendFactor_Undefined AT1_HAL_COMMA \
})

typedef struct At1HalBufferBindingLayout {
    At1HalBufferBindingType type;
    At1HalBool hasDynamicOffset;
    uint64_t minBindingSize;
} At1HalBufferBindingLayout;

typedef struct At1HalBufferDescriptor {
    At1HalStringView label;
    At1HalBufferUsage usage;
    uint64_t size;
    At1HalBool mappedAtCreation;
} At1HalBufferDescriptor;

#define AT1_HAL_BUFFER_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBufferDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    At1HalBufferUsage_None AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
})

typedef struct At1HalColor {
    double r;
    double g;
    double b;
    double a;
} At1HalColor;

#define AT1_HAL_COLOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalColor, { \
    0. AT1_HAL_COMMA \
    0. AT1_HAL_COMMA \
    0. AT1_HAL_COMMA \
    0. AT1_HAL_COMMA \
})

typedef struct At1HalCommandBufferDescriptor {
    At1HalStringView label;
} At1HalCommandBufferDescriptor;

#define AT1_HAL_COMMAND_BUFFER_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalCommandBufferDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
})

typedef struct At1HalCommandEncoderDescriptor {
    At1HalStringView label;
} At1HalCommandEncoderDescriptor;

#define AT1_HAL_COMMAND_ENCODER_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalCommandEncoderDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
})

typedef struct At1HalConstantEntry {
    At1HalStringView key;
    double value;
} At1HalConstantEntry;

#define AT1_HAL_CONSTANT_ENTRY_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalConstantEntry, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0. AT1_HAL_COMMA \
})

typedef struct At1HalExtent3D {
    uint32_t width;
    uint32_t height;
    uint32_t depthOrArrayLayers;
} At1HalExtent3D;

#define AT1_HAL_EXTENT_3D_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalExtent3D, { \
    0 AT1_HAL_COMMA \
    1 AT1_HAL_COMMA \
    1 AT1_HAL_COMMA \
})

typedef struct At1HalMultisampleState {
    uint32_t count;
    uint32_t mask;
    At1HalBool alphaToCoverageEnabled;
} At1HalMultisampleState;

#define AT1_HAL_MULTISAMPLE_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalMultisampleState, { \
    1 AT1_HAL_COMMA \
    0xFFFFFFFF AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
})

typedef struct At1HalOrigin3D {
    uint32_t x;
    uint32_t y;
    uint32_t z;
} At1HalOrigin3D;

#define AT1_HAL_ORIGIN_3D_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalOrigin3D, { \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
})

typedef struct At1HalPassTimestampWrites {
    At1HalQuerySet querySet;
    uint32_t beginningOfPassWriteIndex;
    uint32_t endOfPassWriteIndex;
} At1HalPassTimestampWrites;

#define AT1_HAL_PASS_TIMESTAMP_WRITES_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalPassTimestampWrites, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_QUERY_SET_INDEX_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_QUERY_SET_INDEX_UNDEFINED AT1_HAL_COMMA \
})

typedef struct At1HalPipelineLayoutDescriptor {
    At1HalStringView label;
    size_t bindGroupLayoutCount;
    At1HalBindGroupLayout const * bindGroupLayouts;
} At1HalPipelineLayoutDescriptor;

#define AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalPipelineLayoutDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalPrimitiveState {
    At1HalPrimitiveTopology topology;
    At1HalIndexFormat stripIndexFormat;
    At1HalFrontFace frontFace;
    At1HalCullMode cullMode;
    At1HalBool unclippedDepth;
} At1HalPrimitiveState;

#define AT1_HAL_PRIMITIVE_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalPrimitiveState, { \
    At1HalPrimitiveTopology_Undefined AT1_HAL_COMMA \
    At1HalIndexFormat_Undefined AT1_HAL_COMMA \
    At1HalFrontFace_Undefined AT1_HAL_COMMA \
    At1HalCullMode_Undefined AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
})

typedef struct At1HalQuerySetDescriptor {
    At1HalStringView label;
    At1HalQueryType type;
    uint32_t count;
} At1HalQuerySetDescriptor;

#define AT1_HAL_QUERY_SET_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalQuerySetDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    AT1_HAL_ENUM_ZERO_INIT(At1HalQueryType) AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
})

typedef struct At1HalRenderPassDepthStencilAttachment {
    At1HalTextureView view;
    At1HalLoadOp depthLoadOp;
    At1HalStoreOp depthStoreOp;
    float depthClearValue;
    At1HalBool depthReadOnly;
    At1HalLoadOp stencilLoadOp;
    At1HalStoreOp stencilStoreOp;
    uint32_t stencilClearValue;
    At1HalBool stencilReadOnly;
} At1HalRenderPassDepthStencilAttachment;

#define AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalRenderPassDepthStencilAttachment, { \
    NULL AT1_HAL_COMMA \
    At1HalLoadOp_Undefined AT1_HAL_COMMA \
    At1HalStoreOp_Undefined AT1_HAL_COMMA \
    AT1_HAL_DEPTH_CLEAR_VALUE_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
    At1HalLoadOp_Undefined AT1_HAL_COMMA \
    At1HalStoreOp_Undefined AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
})

typedef struct At1HalSamplerBindingLayout {
    At1HalSamplerBindingType type;
} At1HalSamplerBindingLayout;

typedef struct At1HalSamplerDescriptor {
    At1HalStringView label;
    At1HalAddressMode addressModeU;
    At1HalAddressMode addressModeV;
    At1HalAddressMode addressModeW;
    At1HalFilterMode magFilter;
    At1HalFilterMode minFilter;
    At1HalMipmapFilterMode mipmapFilter;
    float lodMinClamp;
    float lodMaxClamp;
    At1HalCompareFunction compare;
    uint16_t maxAnisotropy;
} At1HalSamplerDescriptor;

#define AT1_HAL_SAMPLER_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalSamplerDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    At1HalAddressMode_Undefined AT1_HAL_COMMA \
    At1HalAddressMode_Undefined AT1_HAL_COMMA \
    At1HalAddressMode_Undefined AT1_HAL_COMMA \
    At1HalFilterMode_Undefined AT1_HAL_COMMA \
    At1HalFilterMode_Undefined AT1_HAL_COMMA \
    At1HalMipmapFilterMode_Undefined AT1_HAL_COMMA \
    0.f AT1_HAL_COMMA \
    32.f AT1_HAL_COMMA \
    At1HalCompareFunction_Undefined AT1_HAL_COMMA \
    1 AT1_HAL_COMMA \
})

typedef struct At1HalStencilFaceState {
    At1HalCompareFunction compare;
    At1HalStencilOperation failOp;
    At1HalStencilOperation depthFailOp;
    At1HalStencilOperation passOp;
} At1HalStencilFaceState;

#define AT1_HAL_STENCIL_FACE_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalStencilFaceState, { \
    At1HalCompareFunction_Undefined AT1_HAL_COMMA \
    At1HalStencilOperation_Undefined AT1_HAL_COMMA \
    At1HalStencilOperation_Undefined AT1_HAL_COMMA \
    At1HalStencilOperation_Undefined AT1_HAL_COMMA \
})

typedef struct At1HalStorageTextureBindingLayout {
    At1HalStorageTextureAccess access;
    At1HalTextureFormat format;
    At1HalTextureViewDimension viewDimension;
} At1HalStorageTextureBindingLayout;

typedef struct At1HalSurfaceCapabilities {
    At1HalTextureUsage usages;
    size_t formatCount;
    At1HalTextureFormat const * formats;
    size_t presentModeCount;
    At1HalPresentMode const * presentModes;
    size_t alphaModeCount;
    At1HalCompositeAlphaMode const * alphaModes;
} At1HalSurfaceCapabilities;

#define AT1_HAL_SURFACE_CAPABILITIES_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalSurfaceCapabilities, { \
    At1HalTextureUsage_None AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalSurfaceConfiguration {
    uint32_t maximumFrameLatency;
    At1HalDevice device;
    At1HalTextureFormat format;
    At1HalTextureUsage usage;
    uint32_t width;
    uint32_t height;
    size_t viewFormatCount;
    At1HalTextureFormat const * viewFormats;
    At1HalCompositeAlphaMode alphaMode;
    At1HalPresentMode presentMode;
} At1HalSurfaceConfiguration;

#define AT1_HAL_SURFACE_CONFIGURATION_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalSurfaceConfiguration, { \
    2 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    At1HalTextureFormat_Undefined AT1_HAL_COMMA \
    At1HalTextureUsage_RenderAttachment AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    At1HalCompositeAlphaMode_Auto AT1_HAL_COMMA \
    At1HalPresentMode_Undefined AT1_HAL_COMMA \
})

typedef struct At1HalSurfaceTexture {
    At1HalTexture texture;
    At1HalSurfaceGetCurrentTextureStatus status;
} At1HalSurfaceTexture;

#define AT1_HAL_SURFACE_TEXTURE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalSurfaceTexture, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_ENUM_ZERO_INIT(At1HalSurfaceGetCurrentTextureStatus) AT1_HAL_COMMA \
})

typedef struct At1HalTexelCopyBufferLayout {
    uint64_t offset;
    uint32_t bytesPerRow;
    uint32_t rowsPerImage;
} At1HalTexelCopyBufferLayout;

#define AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalTexelCopyBufferLayout, { \
    0 AT1_HAL_COMMA \
    AT1_HAL_COPY_STRIDE_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_COPY_STRIDE_UNDEFINED AT1_HAL_COMMA \
})

typedef struct At1HalTextureBindingLayout {
    At1HalTextureSampleType sampleType;
    At1HalTextureViewDimension viewDimension;
    At1HalBool multisampled;
} At1HalTextureBindingLayout;

typedef struct At1HalVertexAttribute {
    At1HalVertexFormat format;
    uint64_t offset;
    uint32_t shaderLocation;
} At1HalVertexAttribute;

#define AT1_HAL_VERTEX_ATTRIBUTE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalVertexAttribute, { \
    AT1_HAL_ENUM_ZERO_INIT(At1HalVertexFormat) AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
})

typedef struct At1HalBindGroupEntry {
    uint32_t binding;
    At1HalBuffer buffer;
    uint64_t offset;
    uint64_t size;
    At1HalSampler sampler;
    At1HalTextureView textureView;
} At1HalBindGroupEntry;

#define AT1_HAL_BIND_GROUP_ENTRY_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBindGroupEntry, { \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    AT1_HAL_WHOLE_SIZE AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalBindGroupLayoutEntry {
    uint32_t binding;
    At1HalShaderStage visibility;
    At1HalBufferBindingLayout buffer;
    At1HalSamplerBindingLayout sampler;
    At1HalTextureBindingLayout texture;
    At1HalStorageTextureBindingLayout storageTexture;
} At1HalBindGroupLayoutEntry;

#define AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBindGroupLayoutEntry, { \
    0 AT1_HAL_COMMA \
    At1HalShaderStage_None AT1_HAL_COMMA \
    AT1_HAL_STRUCT_ZERO_INIT AT1_HAL_COMMA \
    AT1_HAL_STRUCT_ZERO_INIT AT1_HAL_COMMA \
    AT1_HAL_STRUCT_ZERO_INIT AT1_HAL_COMMA \
    AT1_HAL_STRUCT_ZERO_INIT AT1_HAL_COMMA \
})

typedef struct At1HalBlendState {
    At1HalBlendComponent color;
    At1HalBlendComponent alpha;
} At1HalBlendState;

#define AT1_HAL_BLEND_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBlendState, { \
    AT1_HAL_BLEND_COMPONENT_INIT AT1_HAL_COMMA \
    AT1_HAL_BLEND_COMPONENT_INIT AT1_HAL_COMMA \
})

typedef struct At1HalComputePassDescriptor {
    At1HalStringView label;
    At1HalPassTimestampWrites const * timestampWrites;
} At1HalComputePassDescriptor;

#define AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalComputePassDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalComputeState {
    At1HalShaderModule module;
    At1HalStringView entryPoint;
    size_t constantCount;
    At1HalConstantEntry const * constants;
} At1HalComputeState;

#define AT1_HAL_COMPUTE_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalComputeState, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalDepthStencilState {
    At1HalTextureFormat format;
    At1HalOptionalBool depthWriteEnabled;
    At1HalCompareFunction depthCompare;
    At1HalStencilFaceState stencilFront;
    At1HalStencilFaceState stencilBack;
    uint32_t stencilReadMask;
    uint32_t stencilWriteMask;
    int32_t depthBias;
    float depthBiasSlopeScale;
    float depthBiasClamp;
} At1HalDepthStencilState;

#define AT1_HAL_DEPTH_STENCIL_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalDepthStencilState, { \
    At1HalTextureFormat_Undefined AT1_HAL_COMMA \
    At1HalOptionalBool_Undefined AT1_HAL_COMMA \
    At1HalCompareFunction_Undefined AT1_HAL_COMMA \
    AT1_HAL_STENCIL_FACE_STATE_INIT AT1_HAL_COMMA \
    AT1_HAL_STENCIL_FACE_STATE_INIT AT1_HAL_COMMA \
    0xFFFFFFFF AT1_HAL_COMMA \
    0xFFFFFFFF AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0.f AT1_HAL_COMMA \
    0.f AT1_HAL_COMMA \
})

typedef struct At1HalContextDescriptor {
    uint64_t backends;
    uint64_t flags;
    uint32_t dx12ShaderCompiler;
    At1HalStringView dxcPath;
} At1HalContextDescriptor;

#define AT1_HAL_CONTEXT_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalContextDescriptor, { \
    0 AT1_HAL_COMMA 0 AT1_HAL_COMMA 0 AT1_HAL_COMMA AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
})

typedef struct At1HalLimits {
    uint32_t maxTextureDimension1D;
    uint32_t maxTextureDimension2D;
    uint32_t maxTextureDimension3D;
    uint32_t maxTextureArrayLayers;
    uint32_t maxBindGroups;
    uint32_t maxBindGroupsPlusVertexBuffers;
    uint32_t maxBindingsPerBindGroup;
    uint32_t maxDynamicUniformBuffersPerPipelineLayout;
    uint32_t maxDynamicStorageBuffersPerPipelineLayout;
    uint32_t maxSampledTexturesPerShaderStage;
    uint32_t maxSamplersPerShaderStage;
    uint32_t maxStorageBuffersPerShaderStage;
    uint32_t maxStorageTexturesPerShaderStage;
    uint32_t maxUniformBuffersPerShaderStage;
    uint64_t maxUniformBufferBindingSize;
    uint64_t maxStorageBufferBindingSize;
    uint32_t minUniformBufferOffsetAlignment;
    uint32_t minStorageBufferOffsetAlignment;
    uint32_t maxVertexBuffers;
    uint64_t maxBufferSize;
    uint32_t maxVertexAttributes;
    uint32_t maxVertexBufferArrayStride;
    uint32_t maxInterStageShaderVariables;
    uint32_t maxColorAttachments;
    uint32_t maxColorAttachmentBytesPerSample;
    uint32_t maxComputeWorkgroupStorageSize;
    uint32_t maxComputeInvocationsPerWorkgroup;
    uint32_t maxComputeWorkgroupSizeX;
    uint32_t maxComputeWorkgroupSizeY;
    uint32_t maxComputeWorkgroupSizeZ;
    uint32_t maxComputeWorkgroupsPerDimension;
    uint32_t maxImmediateSize;
} At1HalLimits;

#define AT1_HAL_LIMITS_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalLimits, { \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U64_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U64_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U64_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
    AT1_HAL_LIMIT_U32_UNDEFINED AT1_HAL_COMMA \
})

typedef struct At1HalRenderPassColorAttachment {
    At1HalTextureView view;
    At1HalTextureView resolveTarget;
    At1HalLoadOp loadOp;
    At1HalStoreOp storeOp;
    At1HalColor clearValue;
} At1HalRenderPassColorAttachment;

#define AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalRenderPassColorAttachment, { \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    At1HalLoadOp_Undefined AT1_HAL_COMMA \
    At1HalStoreOp_Undefined AT1_HAL_COMMA \
    AT1_HAL_COLOR_INIT AT1_HAL_COMMA \
})

typedef struct At1HalAdapterOptions {
    At1HalPowerPreference powerPreference;
    At1HalBool forceFallbackAdapter;
    At1HalBackendType backendType;
    At1HalSurface compatibleSurface;
} At1HalAdapterOptions;

#define AT1_HAL_ADAPTER_OPTIONS_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalAdapterOptions, { \
    At1HalPowerPreference_Undefined AT1_HAL_COMMA \
    AT1_HAL_FALSE AT1_HAL_COMMA \
    At1HalBackendType_Undefined AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalShaderModuleDescriptor {
    At1HalStringView label;
    At1HalStringView code;
} At1HalShaderModuleDescriptor;

#define AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalShaderModuleDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
})

typedef enum At1HalNativeSurfaceKind {
    At1HalNativeSurfaceKind_Win32 = 1,
    At1HalNativeSurfaceKind_Xlib = 2,
    At1HalNativeSurfaceKind_Wayland = 3,
    At1HalNativeSurfaceKind_Metal = 4,
} At1HalNativeSurfaceKind;

typedef struct At1HalSurfaceDescriptor {
    At1HalNativeSurfaceKind kind;
    void *display;
    void *surface;
    uint64_t window;
} At1HalSurfaceDescriptor;

typedef struct At1HalTexelCopyBufferInfo {
    At1HalTexelCopyBufferLayout layout;
    At1HalBuffer buffer;
} At1HalTexelCopyBufferInfo;

#define AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalTexelCopyBufferInfo, { \
    AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalTexelCopyTextureInfo {
    At1HalTexture texture;
    uint32_t mipLevel;
    At1HalOrigin3D origin;
    At1HalTextureAspect aspect;
} At1HalTexelCopyTextureInfo;

#define AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalTexelCopyTextureInfo, { \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    AT1_HAL_ORIGIN_3D_INIT AT1_HAL_COMMA \
    At1HalTextureAspect_Undefined AT1_HAL_COMMA \
})

typedef struct At1HalTextureDescriptor {
    At1HalStringView label;
    At1HalTextureUsage usage;
    At1HalExtent3D size;
    At1HalTextureFormat format;
    uint32_t mipLevelCount;
    uint32_t sampleCount;
    size_t viewFormatCount;
    At1HalTextureFormat const * viewFormats;
} At1HalTextureDescriptor;

#define AT1_HAL_TEXTURE_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalTextureDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    At1HalTextureUsage_None AT1_HAL_COMMA \
    AT1_HAL_EXTENT_3D_INIT AT1_HAL_COMMA \
    At1HalTextureFormat_Undefined AT1_HAL_COMMA \
    1 AT1_HAL_COMMA \
    1 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalVertexBufferLayout {
    At1HalVertexStepMode stepMode;
    uint64_t arrayStride;
    size_t attributeCount;
    At1HalVertexAttribute const * attributes;
} At1HalVertexBufferLayout;

#define AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalVertexBufferLayout, { \
    At1HalVertexStepMode_Undefined AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalBindGroupDescriptor {
    At1HalStringView label;
    At1HalBindGroupLayout layout;
    size_t entryCount;
    At1HalBindGroupEntry const * entries;
} At1HalBindGroupDescriptor;

#define AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBindGroupDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalBindGroupLayoutDescriptor {
    At1HalStringView label;
    size_t entryCount;
    At1HalBindGroupLayoutEntry const * entries;
} At1HalBindGroupLayoutDescriptor;

#define AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalBindGroupLayoutDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalColorTargetState {
    At1HalTextureFormat format;
    At1HalBlendState const * blend;
    At1HalColorWriteMask writeMask;
} At1HalColorTargetState;

#define AT1_HAL_COLOR_TARGET_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalColorTargetState, { \
    At1HalTextureFormat_Undefined AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    At1HalColorWriteMask_All AT1_HAL_COMMA \
})

typedef struct At1HalComputePipelineDescriptor {
    At1HalStringView label;
    At1HalPipelineLayout layout;
    At1HalComputeState compute;
} At1HalComputePipelineDescriptor;

#define AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalComputePipelineDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    AT1_HAL_COMPUTE_STATE_INIT AT1_HAL_COMMA \
})

typedef struct At1HalDeviceDescriptor {
    At1HalStringView label;
    size_t requiredFeatureCount;
    At1HalFeatureName const * requiredFeatures;
    At1HalLimits const * requiredLimits;
    At1HalDeviceLostCallbackInfo deviceLostCallbackInfo;
    At1HalUncapturedErrorCallbackInfo uncapturedErrorCallbackInfo;
} At1HalDeviceDescriptor;

#define AT1_HAL_DEVICE_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalDeviceDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    AT1_HAL_DEVICE_LOST_CALLBACK_INFO_INIT AT1_HAL_COMMA \
    AT1_HAL_UNCAPTURED_ERROR_CALLBACK_INFO_INIT AT1_HAL_COMMA \
})

typedef struct At1HalRenderPassDescriptor {
    At1HalStringView label;
    size_t colorAttachmentCount;
    At1HalRenderPassColorAttachment const * colorAttachments;
    At1HalRenderPassDepthStencilAttachment const * depthStencilAttachment;
    At1HalQuerySet occlusionQuerySet;
    At1HalPassTimestampWrites const * timestampWrites;
} At1HalRenderPassDescriptor;

#define AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalRenderPassDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalTextureViewDescriptor {
    At1HalStringView label;
    At1HalTextureFormat format;
    At1HalTextureViewDimension dimension;
    uint32_t baseMipLevel;
    uint32_t mipLevelCount;
    uint32_t baseArrayLayer;
    uint32_t arrayLayerCount;
    At1HalTextureAspect aspect;
    At1HalTextureUsage usage;
} At1HalTextureViewDescriptor;

typedef struct At1HalVertexState {
    At1HalShaderModule module;
    At1HalStringView entryPoint;
    size_t constantCount;
    At1HalConstantEntry const * constants;
    size_t bufferCount;
    At1HalVertexBufferLayout const * buffers;
} At1HalVertexState;

#define AT1_HAL_VERTEX_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalVertexState, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalFragmentState {
    At1HalShaderModule module;
    At1HalStringView entryPoint;
    size_t constantCount;
    At1HalConstantEntry const * constants;
    size_t targetCount;
    At1HalColorTargetState const * targets;
} At1HalFragmentState;

#define AT1_HAL_FRAGMENT_STATE_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalFragmentState, { \
    NULL AT1_HAL_COMMA \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    0 AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef struct At1HalRenderPipelineDescriptor {
    At1HalStringView label;
    At1HalPipelineLayout layout;
    At1HalVertexState vertex;
    At1HalPrimitiveState primitive;
    At1HalDepthStencilState const * depthStencil;
    At1HalMultisampleState multisample;
    At1HalFragmentState const * fragment;
} At1HalRenderPipelineDescriptor;

#define AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT AT1_HAL_MAKE_INIT_STRUCT(At1HalRenderPipelineDescriptor, { \
    AT1_HAL_STRING_VIEW_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    AT1_HAL_VERTEX_STATE_INIT AT1_HAL_COMMA \
    AT1_HAL_PRIMITIVE_STATE_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
    AT1_HAL_MULTISAMPLE_STATE_INIT AT1_HAL_COMMA \
    NULL AT1_HAL_COMMA \
})

typedef enum At1HalNativeSurfaceGetCurrentTextureStatus
{
    At1HalSurfaceGetCurrentTextureStatus_Occluded = 0x00030001,
    At1HalNativeSurfaceGetCurrentTextureStatus_Force32 = 0x7FFFFFFF
} At1HalNativeSurfaceGetCurrentTextureStatus;

typedef enum At1HalLogLevel
{
    At1HalLogLevel_Off = 0x00000000,
    At1HalLogLevel_Error = 0x00000001,
    At1HalLogLevel_Warn = 0x00000002,
    At1HalLogLevel_Info = 0x00000003,
    At1HalLogLevel_Debug = 0x00000004,
    At1HalLogLevel_Trace = 0x00000005,
    At1HalLogLevel_Force32 = 0x7FFFFFFF
} At1HalLogLevel;

typedef At1HalFlags At1HalInstanceBackend;

static const At1HalInstanceBackend At1HalInstanceBackend_Vulkan = 1 << 0;

static const At1HalInstanceBackend At1HalInstanceBackend_Metal = 1 << 2;

static const At1HalInstanceBackend At1HalInstanceBackend_DX12 = 1 << 3;

static const At1HalInstanceBackend At1HalInstanceBackend_Primary = (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5);

typedef At1HalFlags At1HalInstanceFlag;

static const At1HalInstanceFlag At1HalInstanceFlag_Debug = 1 << 0;

static const At1HalInstanceFlag At1HalInstanceFlag_Validation = 1 << 1;

static const At1HalInstanceFlag At1HalInstanceFlag_AllowUnderlyingNoncompliantAdapter = 1 << 3;

typedef enum At1HalDx12Compiler
{
    At1HalDx12Compiler_Fxc = 0x00000001,
    At1HalDx12Compiler_Dxc = 0x00000002,
    At1HalDx12Compiler_Force32 = 0x7FFFFFFF
} At1HalDx12Compiler;

typedef uint64_t At1HalSubmissionIndex;

typedef void (*At1HalLogCallback)(At1HalLogLevel level, At1HalStringView message, void *userdata);

typedef At1HalFlags At1HalShaderRuntimeChecks;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_None = 0x0000000000000000;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_BoundsChecks = 0x0000000000000001;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_ForceLoopBounding = 0x0000000000000002;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_RayQueryInitializationTracking = 0x0000000000000004;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_TaskShaderDispatchTracking = 0x0000000000000008;

static const At1HalShaderRuntimeChecks At1HalShaderRuntimeChecks_MeshShaderPrimitiveIndicesClamp = 0x0000000000000010;

    typedef struct At1HalResourceCounts {
        size_t buffers, textures, textureViews, bindGroups, bindGroupLayouts;
        size_t renderPipelines, computePipelines, pipelineLayouts, shaderModules, querySets, encoders;
} At1HalResourceCounts;

typedef struct At1HalRenderDrawBinding {
    At1HalBindGroup group;
    uint32_t offsets[2];
    uint32_t offsetCount;
} At1HalRenderDrawBinding;

typedef struct At1HalRenderDrawStream {
    At1HalBuffer buffer;
    uint64_t offset, size;
} At1HalRenderDrawStream;

typedef struct At1HalRenderDrawState {
    At1HalRenderPipeline pipeline;
    At1HalRenderDrawBinding groups[2];
    At1HalRenderDrawStream streams[2];
    At1HalColor blend;
    uint32_t scissor[4];
    uint32_t groupMask, vertexMask;
    At1HalBool setPipeline, setBlend, setScissor;
} At1HalRenderDrawState;

#ifdef __cplusplus
extern "C" {
#endif

At1HalContext at1HalCreateContext(At1HalContextDescriptor const * descriptor);
At1HalStatus at1HalAdapterGetInfo(At1HalAdapter adapter, At1HalAdapterInfo * info);
At1HalStatus at1HalAdapterGetLimits(At1HalAdapter adapter, At1HalLimits * limits);
At1HalBool at1HalAdapterHasFeature(At1HalAdapter adapter, At1HalFeatureName feature);
At1HalDevice at1HalOpenDevice(At1HalAdapter adapter, At1HalDeviceDescriptor const * descriptor);
void at1HalAdapterRelease(At1HalAdapter adapter);
void at1HalAdapterInfoFreeMembers(At1HalAdapterInfo adapterInfo);
void at1HalBindGroupAddRef(At1HalBindGroup bindGroup);
void at1HalBindGroupRelease(At1HalBindGroup bindGroup);
void at1HalBindGroupLayoutRelease(At1HalBindGroupLayout bindGroupLayout);
void const * at1HalBufferGetConstMappedRange(At1HalBuffer buffer, size_t offset, size_t size);
void * at1HalBufferGetMappedRange(At1HalBuffer buffer, size_t offset, size_t size);
uint64_t at1HalBufferGetSize(At1HalBuffer buffer);
At1HalBufferUsage at1HalBufferGetUsage(At1HalBuffer buffer);
void at1HalBufferMapAsync(At1HalBuffer buffer, At1HalMapMode mode, size_t offset, size_t size, At1HalBufferMapCallbackInfo callbackInfo);
void at1HalBufferUnmap(At1HalBuffer buffer);
void at1HalBufferAddRef(At1HalBuffer buffer);
void at1HalBufferRelease(At1HalBuffer buffer);
void at1HalCommandBufferRelease(At1HalCommandBuffer commandBuffer);
At1HalComputePass at1HalEncoderBeginComputePass(At1HalEncoder commandEncoder, At1HalComputePassDescriptor const * descriptor);
At1HalRenderPass at1HalEncoderBeginRenderPass(At1HalEncoder commandEncoder, At1HalRenderPassDescriptor const * descriptor);
void at1HalEncoderClearBuffer(At1HalEncoder commandEncoder, At1HalBuffer buffer, uint64_t offset, uint64_t size);
/* Reserve mapped staging for a private destination's next command batch.
 * An outstanding reservation returns null until its command is discarded or
 * its submission retires. Write no more than capacity bytes and seal the
 * initialized prefix before finishing the encoder. All readers must be in
 * the same submission, at or after this encoder.
 */
void *at1HalEncoderReserveBufferPrefix(At1HalEncoder encoder, At1HalBuffer buffer, uint64_t capacity);
At1HalBool at1HalEncoderSealBufferPrefix(At1HalEncoder encoder, At1HalBuffer buffer, uint64_t bytes);
void at1HalEncoderCopyBufferToBuffer(At1HalEncoder commandEncoder, At1HalBuffer source, uint64_t sourceOffset, At1HalBuffer destination, uint64_t destinationOffset, uint64_t size);
void at1HalEncoderCopyBufferToTexture(At1HalEncoder commandEncoder, At1HalTexelCopyBufferInfo const * source, At1HalTexelCopyTextureInfo const * destination, At1HalExtent3D const * copySize);
void at1HalEncoderCopyTextureToBuffer(At1HalEncoder commandEncoder, At1HalTexelCopyTextureInfo const * source, At1HalTexelCopyBufferInfo const * destination, At1HalExtent3D const * copySize);
void at1HalEncoderCopyTextureToTexture(At1HalEncoder commandEncoder, At1HalTexelCopyTextureInfo const * source, At1HalTexelCopyTextureInfo const * destination, At1HalExtent3D const * copySize);
/* Prepare a producer's sampled output after its final copy and before the consumer pass. */
void at1HalEncoderPrepareSampledView(At1HalEncoder encoder, At1HalTextureView view);
At1HalCommandBuffer at1HalEncoderFinish(At1HalEncoder commandEncoder, At1HalCommandBufferDescriptor const * descriptor);
void at1HalEncoderResolveQuerySet(At1HalEncoder commandEncoder, At1HalQuerySet querySet, uint32_t firstQuery, uint32_t queryCount, At1HalBuffer destination, uint64_t destinationOffset);
void at1HalEncoderWriteTimestamp(At1HalEncoder commandEncoder, At1HalQuerySet querySet, uint32_t queryIndex);
void at1HalEncoderRelease(At1HalEncoder commandEncoder);
void at1HalComputePassDispatchWorkgroups(At1HalComputePass computePassEncoder, uint32_t workgroupCountX, uint32_t workgroupCountY, uint32_t workgroupCountZ);
void at1HalComputePassEnd(At1HalComputePass computePassEncoder);
void at1HalComputePassInsertDebugMarker(At1HalComputePass computePassEncoder, At1HalStringView markerLabel);
void at1HalComputePassSetBindGroup(At1HalComputePass computePassEncoder, uint32_t groupIndex, At1HalBindGroup group, size_t dynamicOffsetCount, uint32_t const * dynamicOffsets);
void at1HalComputePassSetPipeline(At1HalComputePass computePassEncoder, At1HalComputePipeline pipeline);
void at1HalComputePassRelease(At1HalComputePass computePassEncoder);
At1HalBindGroupLayout at1HalComputePipelineGetBindGroupLayout(At1HalComputePipeline computePipeline, uint32_t groupIndex);
void at1HalComputePipelineAddRef(At1HalComputePipeline computePipeline);
void at1HalComputePipelineRelease(At1HalComputePipeline computePipeline);
At1HalBindGroup at1HalDeviceCreateBindGroup(At1HalDevice device, At1HalBindGroupDescriptor const * descriptor);
At1HalBindGroupLayout at1HalDeviceCreateBindGroupLayout(At1HalDevice device, At1HalBindGroupLayoutDescriptor const * descriptor);
At1HalBuffer at1HalDeviceCreateBuffer(At1HalDevice device, At1HalBufferDescriptor const * descriptor);
At1HalEncoder at1HalBeginEncoding(At1HalDevice device, At1HalCommandEncoderDescriptor const * descriptor);
At1HalComputePipeline at1HalDeviceCreateComputePipeline(At1HalDevice device, At1HalComputePipelineDescriptor const * descriptor);
At1HalPipelineLayout at1HalDeviceCreatePipelineLayout(At1HalDevice device, At1HalPipelineLayoutDescriptor const * descriptor);
At1HalQuerySet at1HalDeviceCreateQuerySet(At1HalDevice device, At1HalQuerySetDescriptor const * descriptor);
At1HalRenderPipeline at1HalDeviceCreateRenderPipeline(At1HalDevice device, At1HalRenderPipelineDescriptor const * descriptor);
At1HalSampler at1HalDeviceCreateSampler(At1HalDevice device, At1HalSamplerDescriptor const * descriptor);
At1HalShaderModule at1HalCompileShader(At1HalDevice device, At1HalShaderModuleDescriptor const * descriptor);
At1HalTexture at1HalDeviceCreateTexture(At1HalDevice device, At1HalTextureDescriptor const * descriptor);
void at1HalDeviceDestroy(At1HalDevice device);
At1HalBool at1HalDeviceHasFeature(At1HalDevice device, At1HalFeatureName feature);
At1HalStatus at1HalDeviceGetLimits(At1HalDevice device, At1HalLimits * limits);
At1HalQueue at1HalDeviceGetQueue(At1HalDevice device);
void at1HalDeviceAddRef(At1HalDevice device);
void at1HalDeviceRelease(At1HalDevice device);
At1HalSurface at1HalCreateSurface(At1HalContext instance, At1HalSurfaceDescriptor const * descriptor);
At1HalAdapter at1HalSelectAdapter(At1HalContext instance, At1HalAdapterOptions const * options);
void at1HalContextRelease(At1HalContext instance);
void at1HalPipelineLayoutRelease(At1HalPipelineLayout pipelineLayout);
void at1HalQuerySetRelease(At1HalQuerySet querySet);
void at1HalQueueOnSubmittedWorkDone(At1HalQueue queue, At1HalQueueWorkDoneCallbackInfo callbackInfo);
void at1HalQueueWriteBuffer(At1HalQueue queue, At1HalBuffer buffer, uint64_t bufferOffset, void const * data, size_t size);
void at1HalQueueWriteTexture(At1HalQueue queue, At1HalTexelCopyTextureInfo const * destination, void const * data, size_t dataSize, At1HalTexelCopyBufferLayout const * dataLayout, At1HalExtent3D const * writeSize);

/* Complete, tightly packed RGBA8 mip levels from level 0. No partial upload on invalid input. */
typedef struct At1HalRgba8MipData {
    uint32_t const * pixels;
    size_t wordCount;
} At1HalRgba8MipData;
At1HalBool at1HalQueueWriteRgba8MipChain(At1HalQueue queue, At1HalTexture texture, uint32_t mipCount, At1HalRgba8MipData const * mips);
void at1HalQueueRelease(At1HalQueue queue);
void at1HalRenderPassDraw(At1HalRenderPass renderPassEncoder, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
/* Apply the pending state and record this draw under the same encoder lease. */
void at1HalRenderPassDrawWithState(At1HalRenderPass pass, At1HalRenderDrawState const * state, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
/* Trusted GPU-generated non-indexed arguments: four uint32_t words per draw.
 * All arguments must reference the bound streams. A nonzero firstInstance
 * requires IndirectFirstInstance. Count draws require MultiDrawIndirectCount.
 * The encoder retains and transitions both buffers; no CPU readback. */
void at1HalRenderPassDrawIndirectWithState(At1HalRenderPass pass, At1HalRenderDrawState const * state, At1HalBuffer arguments, uint64_t offset, uint32_t drawCount);
void at1HalRenderPassDrawIndirectCountWithState(At1HalRenderPass pass, At1HalRenderDrawState const * state, At1HalBuffer arguments, uint64_t offset, At1HalBuffer count, uint64_t countOffset, uint32_t maxDrawCount);
void at1HalRenderPassEnd(At1HalRenderPass renderPassEncoder);
void at1HalRenderPassSetBindGroup(At1HalRenderPass renderPassEncoder, uint32_t groupIndex, At1HalBindGroup group, size_t dynamicOffsetCount, uint32_t const * dynamicOffsets);
void at1HalRenderPassSetBlendConstant(At1HalRenderPass renderPassEncoder, At1HalColor const * color);
void at1HalRenderPassSetPipeline(At1HalRenderPass renderPassEncoder, At1HalRenderPipeline pipeline);
void at1HalRenderPassSetScissorRect(At1HalRenderPass renderPassEncoder, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
void at1HalRenderPassSetStencilReference(At1HalRenderPass renderPassEncoder, uint32_t reference);
void at1HalRenderPassSetVertexBuffer(At1HalRenderPass renderPassEncoder, uint32_t slot, At1HalBuffer buffer, uint64_t offset, uint64_t size);
void at1HalRenderPassSetViewport(At1HalRenderPass renderPassEncoder, float x, float y, float width, float height, float minDepth, float maxDepth);
void at1HalRenderPassRelease(At1HalRenderPass renderPassEncoder);
At1HalBindGroupLayout at1HalRenderPipelineGetBindGroupLayout(At1HalRenderPipeline renderPipeline, uint32_t groupIndex);
void at1HalRenderPipelineAddRef(At1HalRenderPipeline renderPipeline);
void at1HalRenderPipelineRelease(At1HalRenderPipeline renderPipeline);
void at1HalSamplerRelease(At1HalSampler sampler);
void at1HalShaderModuleRelease(At1HalShaderModule shaderModule);
void at1HalSurfaceConfigure(At1HalSurface surface, At1HalSurfaceConfiguration const * config);
At1HalStatus at1HalSurfaceGetCapabilities(At1HalSurface surface, At1HalAdapter adapter, At1HalSurfaceCapabilities * capabilities);
// With waitForDx12 false, a busy DX12 swapchain returns Timeout without acquiring an image.
// Other backends use their normal acquisition wait.
void at1HalSurfaceGetCurrentTexture(At1HalSurface surface, At1HalBool waitForDx12, At1HalSurfaceTexture * surfaceTexture);
At1HalStatus at1HalSurfacePresent(At1HalSurface surface);
void at1HalSurfaceUnconfigure(At1HalSurface surface);
void at1HalSurfaceRelease(At1HalSurface surface);
void at1HalSurfaceCapabilitiesFreeMembers(At1HalSurfaceCapabilities surfaceCapabilities);
At1HalTextureView at1HalTextureCreateView(At1HalTexture texture, At1HalTextureViewDescriptor const * descriptor);
uint32_t at1HalTextureGetDepthOrArrayLayers(At1HalTexture texture);
At1HalTextureFormat at1HalTextureGetFormat(At1HalTexture texture);
uint32_t at1HalTextureGetHeight(At1HalTexture texture);
uint32_t at1HalTextureGetMipLevelCount(At1HalTexture texture);
uint32_t at1HalTextureGetSampleCount(At1HalTexture texture);
At1HalTextureUsage at1HalTextureGetUsage(At1HalTexture texture);
uint32_t at1HalTextureGetWidth(At1HalTexture texture);
void at1HalTextureAddRef(At1HalTexture texture);
void at1HalTextureRelease(At1HalTexture texture);
void at1HalTextureViewAddRef(At1HalTextureView textureView);
void at1HalTextureViewRelease(At1HalTextureView textureView);
void at1HalGetResourceCounts(At1HalDevice device, At1HalResourceCounts *counts);
At1HalSubmissionIndex at1HalSubmit(At1HalQueue queue, size_t commandCount, At1HalCommandBuffer const *commands);
float at1HalQueueGetTimestampPeriod(At1HalQueue queue);
At1HalBool at1HalDevicePoll(At1HalDevice device, At1HalBool wait, At1HalSubmissionIndex const *submissionIndex);
/* Last fence completion already observed by the HAL; never polls or waits itself. */
At1HalSubmissionIndex at1HalDeviceGetCompletedSubmissionIndex(At1HalDevice device);
void at1HalSetLogCallback(At1HalLogCallback callback, void *userdata);
void at1HalSetLogLevel(At1HalLogLevel level);
At1HalShaderModule at1HalCompileTrustedShader(At1HalDevice device, At1HalShaderModuleDescriptor const * descriptor, At1HalShaderRuntimeChecks runtimeChecks);
/* Ordered single-sample access to RGBA8Unorm and R32Uint storage images. */
At1HalBool at1HalDeviceHasOrderedFragmentInterlock(At1HalDevice device);
/* Trusted WGSL. The fragment must execute the empty ordered_fragment_begin/end marker calls
 * exactly once in order, and access its shared storage images inside that section. */
At1HalShaderModule at1HalCompileOrderedFragmentShader(At1HalDevice device, At1HalShaderModuleDescriptor const * descriptor, At1HalStringView entryPoint);
uint32_t at1HalAbiVersion(void);
void at1HalFinishQueueTiming(At1HalDevice device);

#define AT1_HAL_PIPELINE_CACHE_MAX_BYTES (16u * 1024u * 1024u)
typedef void (*At1HalPipelineCacheSink)(uint8_t const *data, size_t size, void *userdata);
/* Vulkan only. Configure once, before creating pipelines. Optional seed bytes
 * come from this same HAL export API and remain borrowed during this call. */
At1HalBool at1HalDeviceEnablePipelineCache(At1HalDevice device, uint8_t const *seed, size_t size);
/* Call after pipeline creation has stopped. The sink borrows data for one
 * synchronous invocation. No queue completion wait is needed. */
At1HalBool at1HalDeviceExportPipelineCache(At1HalDevice device, At1HalPipelineCacheSink sink, void *userdata);

#ifdef __cplusplus
}
#endif

#endif
