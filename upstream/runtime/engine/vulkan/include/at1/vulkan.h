#ifndef AT1_VK_H
#define AT1_VK_H

#include <stddef.h>
#include <stdint.h>

/*
 * Ar tonelico Vulkan renderer. These declarations connect its C++ and Rust code.
 * Keep GPU objects live through their recording or submission owner.
 * Some declaration syntax is derived from WebGPU-Native contributors
 * (BSD-3-Clause) and gfx-rs contributors (MIT). See licenses/renderer.
 */

#define AT1_VK_COMMA ,
#if defined(__cplusplus)
#define AT1_VK_ENUM_ZERO_INIT(type) type(0)
#define AT1_VK_STRUCT_ZERO_INIT {}
#define AT1_VK_MAKE_INIT_STRUCT(type, value) (type value)
#else
#define AT1_VK_ENUM_ZERO_INIT(type) (type)0
#define AT1_VK_STRUCT_ZERO_INIT {0}
#define AT1_VK_MAKE_INIT_STRUCT(type, value) ((type) value)
#endif

struct At1VkDeviceInfo;
struct At1VkDescriptorSetDescriptor;
struct At1VkDescriptorSetEntry;
struct At1VkDescriptorSetLayoutDescriptor;
struct At1VkDescriptorSetLayoutEntry;
struct At1VkBlendComponent;
struct At1VkBlendState;
struct At1VkBufferDescriptor;
struct At1VkColor;
struct At1VkColorTargetState;
struct At1VkComputePipelineDescriptor;
struct At1VkComputeState;
struct At1VkDepthStencilState;
struct At1VkDeviceDescriptor;
struct At1VkDeviceLostCallbackInfo;
struct At1VkExtent3D;
struct At1VkFragmentState;
struct At1VkInstanceDescriptor;
struct At1VkLimits;
struct At1VkMultisampleState;
struct At1VkOrigin3D;
struct At1VkPipelineLayoutDescriptor;
struct At1VkPrimitiveState;
struct At1VkSubmissionCallbackInfo;
struct At1VkRenderPassColorAttachment;
struct At1VkRenderPassDepthStencilAttachment;
struct At1VkRenderPassDescriptor;
struct At1VkRenderPipelineDescriptor;
struct At1VkSamplerDescriptor;
struct At1VkStencilFaceState;
struct At1VkStringView;
struct At1VkSurfaceCapabilities;
struct At1VkSurfaceConfiguration;
struct At1VkSurfaceDescriptor;
struct At1VkSurfaceTexture;
struct At1VkTexelCopyBufferInfo;
struct At1VkTexelCopyBufferLayout;
struct At1VkTexelCopyTextureInfo;
struct At1VkTextureDescriptor;
struct At1VkUncapturedErrorCallbackInfo;
struct At1VkVertexAttribute;
struct At1VkVertexBufferLayout;
struct At1VkVertexState;

#define AT1_VK_TRUE (UINT32_C(1))

#define AT1_VK_FALSE (UINT32_C(0))

#define AT1_VK_COPY_STRIDE_UNDEFINED (UINT32_MAX)


#define AT1_VK_STRLEN (SIZE_MAX)

#define AT1_VK_WHOLE_SIZE (UINT64_MAX)

typedef struct At1VkStringView {
    char const * data;
    size_t length;
} At1VkStringView;

#define AT1_VK_STRING_VIEW_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkStringView, { \
    NULL AT1_VK_COMMA \
    AT1_VK_STRLEN AT1_VK_COMMA \
})

typedef uint64_t At1VkFlags;

typedef uint32_t At1VkBool;

typedef struct At1VkDescriptorSetImpl* At1VkDescriptorSet;

typedef struct At1VkDescriptorSetLayoutImpl* At1VkDescriptorSetLayout;

typedef struct At1VkBufferImpl* At1VkBuffer;

typedef struct At1VkCommandBufferImpl* At1VkCommandBuffer;

typedef struct At1VkEncoderImpl* At1VkEncoder;
typedef struct At1VkUploadStreamImpl* At1VkUploadStream;

typedef struct At1VkComputePipelineImpl* At1VkComputePipeline;

typedef struct At1VkDeviceImpl* At1VkDevice;

typedef struct At1VkInstanceImpl* At1VkInstance;

typedef struct At1VkPipelineLayoutImpl* At1VkPipelineLayout;


typedef struct At1VkRenderPassImpl* At1VkRenderPass;

typedef struct At1VkRenderPipelineImpl* At1VkRenderPipeline;

typedef struct At1VkSamplerImpl* At1VkSampler;

typedef struct At1VkShaderModuleImpl* At1VkShaderModule;

typedef struct At1VkSurfaceImpl* At1VkSurface;

typedef struct At1VkTextureImpl* At1VkTexture;


typedef enum At1VkDeviceType {
    At1VkDeviceType_DiscreteGPU = 0x00000001,
    At1VkDeviceType_IntegratedGPU = 0x00000002,
    At1VkDeviceType_CPU = 0x00000003,
    At1VkDeviceType_Unknown = 0x00000004,

} At1VkDeviceType;

typedef enum At1VkAddressMode {
    At1VkAddressMode_Undefined = 0x00000000,
    At1VkAddressMode_ClampToEdge = 0x00000001,
    At1VkAddressMode_Repeat = 0x00000002,
    At1VkAddressMode_MirrorRepeat = 0x00000003,

} At1VkAddressMode;

typedef enum At1VkBlendFactor {
    At1VkBlendFactor_Undefined = 0x00000000,
    At1VkBlendFactor_Zero = 0x00000001,
    At1VkBlendFactor_One = 0x00000002,
    At1VkBlendFactor_Src = 0x00000003,
    At1VkBlendFactor_OneMinusSrc = 0x00000004,
    At1VkBlendFactor_SrcAlpha = 0x00000005,
    At1VkBlendFactor_OneMinusSrcAlpha = 0x00000006,
    At1VkBlendFactor_Dst = 0x00000007,
    At1VkBlendFactor_OneMinusDst = 0x00000008,
    At1VkBlendFactor_DstAlpha = 0x00000009,
    At1VkBlendFactor_OneMinusDstAlpha = 0x0000000A,
    At1VkBlendFactor_SrcAlphaSaturated = 0x0000000B,
    At1VkBlendFactor_Constant = 0x0000000C,
    At1VkBlendFactor_OneMinusConstant = 0x0000000D,
    At1VkBlendFactor_Src1 = 0x0000000E,
    At1VkBlendFactor_OneMinusSrc1 = 0x0000000F,
    At1VkBlendFactor_Src1Alpha = 0x00000010,
    At1VkBlendFactor_OneMinusSrc1Alpha = 0x00000011,

} At1VkBlendFactor;

typedef enum At1VkBlendOperation {
    At1VkBlendOperation_Undefined = 0x00000000,
    At1VkBlendOperation_Add = 0x00000001,
    At1VkBlendOperation_Subtract = 0x00000002,
    At1VkBlendOperation_ReverseSubtract = 0x00000003,
    At1VkBlendOperation_Min = 0x00000004,
    At1VkBlendOperation_Max = 0x00000005,

} At1VkBlendOperation;

/* VkDescriptorType values accepted by the game's shader layouts. */
typedef enum At1VkDescriptorType {
    At1VkDescriptor_Sampler = 0,
    At1VkDescriptor_SampledImage = 2,
    At1VkDescriptor_StorageImage = 3,
    At1VkDescriptor_UniformBuffer = 6,
    At1VkDescriptor_StorageBuffer = 7,
    At1VkDescriptor_DynamicUniformBuffer = 8,
    At1VkDescriptor_DynamicStorageBuffer = 9,
    At1VkDescriptor_InputAttachment = 10,
} At1VkDescriptorType;

typedef enum At1VkCompareFunction {
    At1VkCompareFunction_Undefined = 0x00000000,
    At1VkCompareFunction_Never = 0x00000001,
    At1VkCompareFunction_Less = 0x00000002,
    At1VkCompareFunction_Equal = 0x00000003,
    At1VkCompareFunction_LessEqual = 0x00000004,
    At1VkCompareFunction_Greater = 0x00000005,
    At1VkCompareFunction_NotEqual = 0x00000006,
    At1VkCompareFunction_GreaterEqual = 0x00000007,
    At1VkCompareFunction_Always = 0x00000008,

} At1VkCompareFunction;

typedef enum At1VkCompositeAlphaMode {
    At1VkCompositeAlphaMode_Auto = 0x00000000,
    At1VkCompositeAlphaMode_Opaque = 0x00000001,
    At1VkCompositeAlphaMode_Premultiplied = 0x00000002,
    At1VkCompositeAlphaMode_Unpremultiplied = 0x00000003,
    At1VkCompositeAlphaMode_Inherit = 0x00000004,

} At1VkCompositeAlphaMode;

typedef enum At1VkCullMode {
    At1VkCullMode_Undefined = 0x00000000,
    At1VkCullMode_None = 0x00000001,
    At1VkCullMode_Front = 0x00000002,
    At1VkCullMode_Back = 0x00000003,

} At1VkCullMode;

typedef enum At1VkErrorType {
    At1VkErrorType_Validation = 0x00000002,
    At1VkErrorType_OutOfMemory = 0x00000003,
    At1VkErrorType_Internal = 0x00000004,

} At1VkErrorType;

typedef enum At1VkFeatureName {
    At1VkFeatureName_TextureCompressionBC = 0x0000000B,
    At1VkFeatureName_DualSourceBlending = 0x00000011,
    At1VkFeatureName_PrimitiveIndex = 0x00000015,
    At1VkFeatureName_IndirectFirstInstance = 0x00030025,
    At1VkFeatureName_MultiDrawIndirectCount = 0x00030026,
    At1VkFeatureName_DynamicColorState = 0x00030027,
    At1VkFeatureName_OrderedColorAttachmentRead = 0x00030028,
    At1VkFeatureName_IndependentBlend = 0x00030029,

} At1VkFeatureName;

typedef enum At1VkFilterMode {
    At1VkFilterMode_Undefined = 0x00000000,
    At1VkFilterMode_Nearest = 0x00000001,
    At1VkFilterMode_Linear = 0x00000002,

} At1VkFilterMode;

typedef enum At1VkFrontFace {
    At1VkFrontFace_Undefined = 0x00000000,
    At1VkFrontFace_CCW = 0x00000001,
    At1VkFrontFace_CW = 0x00000002,

} At1VkFrontFace;

typedef enum At1VkLoadOp {
    At1VkLoadOp_Undefined = 0x00000000,
    At1VkLoadOp_Load = 0x00000001,
    At1VkLoadOp_Clear = 0x00000002,

} At1VkLoadOp;

typedef enum At1VkMipmapFilterMode {
    At1VkMipmapFilterMode_Undefined = 0x00000000,
    At1VkMipmapFilterMode_Linear = 0x00000002,

} At1VkMipmapFilterMode;

typedef enum At1VkDevicePreference {
    At1VkDevicePreference_HighPerformance = 0,
    At1VkDevicePreference_LowPower = 1,
    At1VkDevicePreference_Software = 2,
} At1VkDevicePreference;

typedef enum At1VkPresentMode {
    At1VkPresentMode_Undefined = 0x00000000,
    At1VkPresentMode_Fifo = 0x00000001,
    At1VkPresentMode_FifoRelaxed = 0x00000002,
    At1VkPresentMode_Immediate = 0x00000003,
    At1VkPresentMode_Mailbox = 0x00000004,

} At1VkPresentMode;

typedef enum At1VkPrimitiveTopology {
    At1VkPrimitiveTopology_Undefined = 0x00000000,
    At1VkPrimitiveTopology_PointList = 0x00000001,
    At1VkPrimitiveTopology_LineList = 0x00000002,
    At1VkPrimitiveTopology_LineStrip = 0x00000003,
    At1VkPrimitiveTopology_TriangleList = 0x00000004,
    At1VkPrimitiveTopology_TriangleStrip = 0x00000005,

} At1VkPrimitiveTopology;



typedef enum At1VkSubmissionStatus {
    At1VkSubmissionStatus_Success = 0x00000001,
    At1VkSubmissionStatus_Error = 0x00000003,

} At1VkSubmissionStatus;



typedef enum At1VkStatus {
    At1VkStatus_Success = 0x00000001,
    At1VkStatus_Error = 0x00000002,
    At1VkStatus_Outdated = 0x00000003,
    At1VkStatus_SurfaceLost = 0x00000004,

} At1VkStatus;

typedef enum At1VkStencilOperation {
    At1VkStencilOperation_Undefined = 0x00000000,
    At1VkStencilOperation_Keep = 0x00000001,
    At1VkStencilOperation_Zero = 0x00000002,
    At1VkStencilOperation_Replace = 0x00000003,
    At1VkStencilOperation_Invert = 0x00000004,
    At1VkStencilOperation_IncrementClamp = 0x00000005,
    At1VkStencilOperation_DecrementClamp = 0x00000006,
    At1VkStencilOperation_IncrementWrap = 0x00000007,
    At1VkStencilOperation_DecrementWrap = 0x00000008,

} At1VkStencilOperation;



typedef enum At1VkStoreOp {
    At1VkStoreOp_Undefined = 0x00000000,
    At1VkStoreOp_Store = 0x00000001,
    At1VkStoreOp_Discard = 0x00000002,

} At1VkStoreOp;

typedef enum At1VkSurfaceGetCurrentTextureStatus {
    At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal = 0x00000001,
    At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal = 0x00000002,
    At1VkSurfaceGetCurrentTextureStatus_Timeout = 0x00000003,
    At1VkSurfaceGetCurrentTextureStatus_Outdated = 0x00000004,
    At1VkSurfaceGetCurrentTextureStatus_Lost = 0x00000005,
    At1VkSurfaceGetCurrentTextureStatus_Error = 0x00000006,
    At1VkSurfaceGetCurrentTextureStatus_Occluded,

} At1VkSurfaceGetCurrentTextureStatus;

typedef enum At1VkTextureAspect {
    At1VkTextureAspect_Undefined = 0x00000000,
    At1VkTextureAspect_All = 0x00000001,
    At1VkTextureAspect_StencilOnly = 0x00000002,
    At1VkTextureAspect_DepthOnly = 0x00000003,

} At1VkTextureAspect;

/* VkFormat values shared by image resources and vertex attributes. */
typedef enum At1VkTextureFormat {
    At1VkTextureFormat_Undefined = 0,
    At1VkTextureFormat_R8Unorm = 9,
    At1VkTextureFormat_R8Uint = 13,
    At1VkTextureFormat_RG8Unorm = 16,
    At1VkTextureFormat_RGBA8Unorm = 37,
    At1VkTextureFormat_RGBA8UnormSrgb = 43,
    At1VkTextureFormat_BGRA8Unorm = 44,
    At1VkTextureFormat_BGRA8UnormSrgb = 50,
    At1VkTextureFormat_R16Uint = 74,
    At1VkTextureFormat_R16Float = 76,
    At1VkTextureFormat_RGBA16Float = 97,
    At1VkTextureFormat_R32Uint = 98,
    At1VkTextureFormat_R32Float = 100,
    At1VkTextureFormat_RG32Uint = 101,
    At1VkTextureFormat_RG32Float = 103,
    At1VkTextureFormat_RGB32Float = 106,
    At1VkTextureFormat_RGBA32Uint = 107,
    At1VkTextureFormat_RGBA32Float = 109,
    At1VkTextureFormat_Depth16Unorm = 124,
    At1VkTextureFormat_Depth32Float = 126,
    At1VkTextureFormat_Depth24PlusStencil8 = 129,
    At1VkTextureFormat_Depth32FloatStencil8 = 130,
    At1VkTextureFormat_BC1RGBAUnorm = 133,
    At1VkTextureFormat_BC2RGBAUnorm = 135,
    At1VkTextureFormat_BC3RGBAUnorm = 137,
} At1VkTextureFormat;

typedef enum At1VkVertexStepMode {
    At1VkVertexStepMode_Undefined = 0x00000000,
    At1VkVertexStepMode_Vertex = 0x00000001,
    At1VkVertexStepMode_Instance = 0x00000002,

} At1VkVertexStepMode;

/* Vulkan buffer usage, shader stage and image usage bits cross this boundary directly. */
typedef uint32_t At1VkBufferUsage;

static const At1VkBufferUsage At1VkBufferUsage_None = 0x0;

static const At1VkBufferUsage At1VkBufferUsage_CopySrc = 0x1;

static const At1VkBufferUsage At1VkBufferUsage_CopyDst = 0x2;

static const At1VkBufferUsage At1VkBufferUsage_Index = 0x40;

static const At1VkBufferUsage At1VkBufferUsage_Vertex = 0x80;

static const At1VkBufferUsage At1VkBufferUsage_Uniform = 0x10;

static const At1VkBufferUsage At1VkBufferUsage_Storage = 0x20;

static const At1VkBufferUsage At1VkBufferUsage_Indirect = 0x100;

typedef At1VkFlags At1VkColorWriteMask;

static const At1VkColorWriteMask At1VkColorWriteMask_None = 0x0000000000000000;

static const At1VkColorWriteMask At1VkColorWriteMask_Red = 0x0000000000000001;

static const At1VkColorWriteMask At1VkColorWriteMask_Green = 0x0000000000000002;

static const At1VkColorWriteMask At1VkColorWriteMask_Blue = 0x0000000000000004;

static const At1VkColorWriteMask At1VkColorWriteMask_All = 0x000000000000000F;

typedef uint32_t At1VkShaderStage;

static const At1VkShaderStage At1VkShaderStage_None = 0x0;

static const At1VkShaderStage At1VkShaderStage_Vertex = 0x1;

static const At1VkShaderStage At1VkShaderStage_Fragment = 0x10;

static const At1VkShaderStage At1VkShaderStage_Compute = 0x20;

typedef uint32_t At1VkTextureUsage;

static const At1VkTextureUsage At1VkTextureUsage_None = 0x0;

static const At1VkTextureUsage At1VkTextureUsage_CopySrc = 0x1;

static const At1VkTextureUsage At1VkTextureUsage_CopyDst = 0x2;

static const At1VkTextureUsage At1VkTextureUsage_TextureBinding = 0x4;

static const At1VkTextureUsage At1VkTextureUsage_StorageBinding = 0x8;

static const At1VkTextureUsage At1VkTextureUsage_ColorAttachment = 0x10;
static const At1VkTextureUsage At1VkTextureUsage_DepthStencilAttachment = 0x20;
static const At1VkTextureUsage At1VkTextureUsage_InputAttachment = 0x80;

typedef void (*At1VkDeviceLostCallback)(At1VkDevice  device, At1VkStringView message, void* userdata1);

typedef void (*At1VkSubmissionCallback)(At1VkSubmissionStatus status, At1VkStringView message, void* userdata1);

typedef void (*At1VkUncapturedErrorCallback)(At1VkDevice  device, At1VkErrorType type, At1VkStringView message, void* userdata1);

typedef struct At1VkDeviceLostCallbackInfo {
    At1VkDeviceLostCallback callback;
    void* userdata1;
} At1VkDeviceLostCallbackInfo;

#define AT1_VK_DEVICE_LOST_CALLBACK_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDeviceLostCallbackInfo, { \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkSubmissionCallbackInfo {
    At1VkSubmissionCallback callback;
    void* userdata1;
} At1VkSubmissionCallbackInfo;

#define AT1_VK_SUBMISSION_CALLBACK_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkSubmissionCallbackInfo, { \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkUncapturedErrorCallbackInfo {
    At1VkUncapturedErrorCallback callback;
    void* userdata1;
} At1VkUncapturedErrorCallbackInfo;

#define AT1_VK_UNCAPTURED_ERROR_CALLBACK_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkUncapturedErrorCallbackInfo, { \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

/* Views borrow stable device-owned metadata until the device is released. */
typedef struct At1VkDeviceInfo {
    At1VkStringView device;
    At1VkStringView description;
    At1VkDeviceType deviceType;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t apiVersion;
} At1VkDeviceInfo;

#define AT1_VK_DEVICE_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDeviceInfo, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    AT1_VK_ENUM_ZERO_INIT(At1VkDeviceType) AT1_VK_COMMA \
    0 AT1_VK_COMMA 0 AT1_VK_COMMA 0 AT1_VK_COMMA \
})

typedef struct At1VkBlendComponent {
    At1VkBlendOperation operation;
    At1VkBlendFactor srcFactor;
    At1VkBlendFactor dstFactor;
} At1VkBlendComponent;

#define AT1_VK_BLEND_COMPONENT_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkBlendComponent, { \
    At1VkBlendOperation_Undefined AT1_VK_COMMA \
    At1VkBlendFactor_Undefined AT1_VK_COMMA \
    At1VkBlendFactor_Undefined AT1_VK_COMMA \
})

/* Placement is an owner decision, independent of Vulkan usage flags. Host
 * pointers stay mapped for the resource lifetime. Synchronize before reusing a
 * range; non-coherent ranges must be isolated at nonCoherentAtomSize. */
typedef enum At1VkMemory {
    At1VkMemory_Device = 0,
    At1VkMemory_Upload = 1,
    At1VkMemory_Readback = 2,
} At1VkMemory;

typedef struct At1VkBufferDescriptor {
    At1VkStringView label;
    At1VkBufferUsage usage;
    At1VkMemory memory;
    uint64_t size;
} At1VkBufferDescriptor;

#define AT1_VK_BUFFER_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkBufferDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    At1VkBufferUsage_None AT1_VK_COMMA \
    At1VkMemory_Device AT1_VK_COMMA \
    0 AT1_VK_COMMA \
})

typedef struct At1VkColor {
    double r;
    double g;
    double b;
    double a;
} At1VkColor;

#define AT1_VK_COLOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkColor, { \
    0. AT1_VK_COMMA \
    0. AT1_VK_COMMA \
    0. AT1_VK_COMMA \
    0. AT1_VK_COMMA \
})

typedef struct At1VkExtent3D {
    uint32_t width;
    uint32_t height;
    uint32_t depthOrArrayLayers;
} At1VkExtent3D;

#define AT1_VK_EXTENT_3D_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkExtent3D, { \
    0 AT1_VK_COMMA \
    1 AT1_VK_COMMA \
    1 AT1_VK_COMMA \
})

typedef struct At1VkOrigin3D {
    uint32_t x;
    uint32_t y;
    uint32_t z;
} At1VkOrigin3D;

#define AT1_VK_ORIGIN_3D_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkOrigin3D, { \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
})

typedef struct At1VkPipelineLayoutDescriptor {
    At1VkStringView label;
    size_t descriptorSetLayoutCount;
    At1VkDescriptorSetLayout const * descriptorSetLayouts;
    uint32_t pushConstantBytes;
} At1VkPipelineLayoutDescriptor;

#define AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkPipelineLayoutDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
})

typedef struct At1VkPrimitiveState {
    At1VkPrimitiveTopology topology;
    At1VkFrontFace frontFace;
    At1VkCullMode cullMode;
} At1VkPrimitiveState;

#define AT1_VK_PRIMITIVE_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkPrimitiveState, { \
    At1VkPrimitiveTopology_Undefined AT1_VK_COMMA \
    At1VkFrontFace_Undefined AT1_VK_COMMA \
    At1VkCullMode_Undefined AT1_VK_COMMA \
})

typedef struct At1VkRenderPassDepthStencilAttachment {
    At1VkTexture view;
    At1VkLoadOp depthLoadOp;
    At1VkStoreOp depthStoreOp;
    float depthClearValue;
    At1VkBool depthReadOnly;
    At1VkLoadOp stencilLoadOp;
    At1VkStoreOp stencilStoreOp;
    uint32_t stencilClearValue;
    At1VkBool stencilReadOnly;
} At1VkRenderPassDepthStencilAttachment;

#define AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkRenderPassDepthStencilAttachment, { \
    NULL AT1_VK_COMMA \
    At1VkLoadOp_Undefined AT1_VK_COMMA \
    At1VkStoreOp_Undefined AT1_VK_COMMA \
    0.0f AT1_VK_COMMA \
    AT1_VK_FALSE AT1_VK_COMMA \
    At1VkLoadOp_Undefined AT1_VK_COMMA \
    At1VkStoreOp_Undefined AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    AT1_VK_FALSE AT1_VK_COMMA \
})

typedef struct At1VkSamplerDescriptor {
    At1VkStringView label;
    At1VkAddressMode addressModeU;
    At1VkAddressMode addressModeV;
    At1VkAddressMode addressModeW;
    At1VkFilterMode magFilter;
    At1VkFilterMode minFilter;
    At1VkMipmapFilterMode mipmapFilter;
    float lodMinClamp;
    float lodMaxClamp;
    At1VkCompareFunction compare;
    uint16_t maxAnisotropy;
} At1VkSamplerDescriptor;

#define AT1_VK_SAMPLER_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkSamplerDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    At1VkAddressMode_Undefined AT1_VK_COMMA \
    At1VkAddressMode_Undefined AT1_VK_COMMA \
    At1VkAddressMode_Undefined AT1_VK_COMMA \
    At1VkFilterMode_Undefined AT1_VK_COMMA \
    At1VkFilterMode_Undefined AT1_VK_COMMA \
    At1VkMipmapFilterMode_Undefined AT1_VK_COMMA \
    0.f AT1_VK_COMMA \
    32.f AT1_VK_COMMA \
    At1VkCompareFunction_Undefined AT1_VK_COMMA \
    1 AT1_VK_COMMA \
})

typedef struct At1VkStencilFaceState {
    At1VkCompareFunction compare;
    At1VkStencilOperation failOp;
    At1VkStencilOperation depthFailOp;
    At1VkStencilOperation passOp;
} At1VkStencilFaceState;

#define AT1_VK_STENCIL_FACE_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkStencilFaceState, { \
    At1VkCompareFunction_Undefined AT1_VK_COMMA \
    At1VkStencilOperation_Undefined AT1_VK_COMMA \
    At1VkStencilOperation_Undefined AT1_VK_COMMA \
    At1VkStencilOperation_Undefined AT1_VK_COMMA \
})

typedef struct At1VkSurfaceCapabilities {
    At1VkTextureUsage usages;
    size_t formatCount;
    At1VkTextureFormat const * formats;
    size_t presentModeCount;
    At1VkPresentMode const * presentModes;
    size_t alphaModeCount;
    At1VkCompositeAlphaMode const * alphaModes;
} At1VkSurfaceCapabilities;

#define AT1_VK_SURFACE_CAPABILITIES_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkSurfaceCapabilities, { \
    At1VkTextureUsage_None AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkSurfaceConfiguration {
    uint32_t maximumFrameLatency;
    At1VkDevice device;
    At1VkTextureFormat format;
    At1VkTextureUsage usage;
    uint32_t width;
    uint32_t height;
    At1VkCompositeAlphaMode alphaMode;
    At1VkPresentMode presentMode;
} At1VkSurfaceConfiguration;

#define AT1_VK_SURFACE_CONFIGURATION_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkSurfaceConfiguration, { \
    2 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    At1VkTextureFormat_Undefined AT1_VK_COMMA \
    At1VkTextureUsage_ColorAttachment AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    At1VkCompositeAlphaMode_Auto AT1_VK_COMMA \
    At1VkPresentMode_Undefined AT1_VK_COMMA \
})

typedef struct At1VkSurfaceTexture {
    At1VkTexture texture;
    At1VkSurfaceGetCurrentTextureStatus status;
} At1VkSurfaceTexture;

#define AT1_VK_SURFACE_TEXTURE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkSurfaceTexture, { \
    NULL AT1_VK_COMMA \
    AT1_VK_ENUM_ZERO_INIT(At1VkSurfaceGetCurrentTextureStatus) AT1_VK_COMMA \
})

typedef struct At1VkTexelCopyBufferLayout {
    uint64_t offset;
    uint32_t bytesPerRow;
    uint32_t rowsPerImage;
} At1VkTexelCopyBufferLayout;

#define AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkTexelCopyBufferLayout, { \
    0 AT1_VK_COMMA \
    AT1_VK_COPY_STRIDE_UNDEFINED AT1_VK_COMMA \
    AT1_VK_COPY_STRIDE_UNDEFINED AT1_VK_COMMA \
})

typedef struct At1VkVertexAttribute {
    At1VkTextureFormat format;
    uint64_t offset;
    uint32_t shaderLocation;
} At1VkVertexAttribute;

#define AT1_VK_VERTEX_ATTRIBUTE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkVertexAttribute, { \
    AT1_VK_ENUM_ZERO_INIT(At1VkTextureFormat) AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
})

typedef struct At1VkDescriptorSetEntry {
    uint32_t binding;
    At1VkBuffer buffer;
    uint64_t offset;
    uint64_t size;
    At1VkSampler sampler;
    At1VkTexture textureView;
} At1VkDescriptorSetEntry;

#define AT1_VK_DESCRIPTOR_SET_ENTRY_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDescriptorSetEntry, { \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    AT1_VK_WHOLE_SIZE AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkDescriptorSetLayoutEntry {
    uint32_t binding;
    At1VkShaderStage visibility;
    At1VkDescriptorType type;
} At1VkDescriptorSetLayoutEntry;

#define AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDescriptorSetLayoutEntry, { \
    0 AT1_VK_COMMA \
    At1VkShaderStage_None AT1_VK_COMMA \
    At1VkDescriptor_Sampler AT1_VK_COMMA \
})

typedef struct At1VkBlendState {
    At1VkBlendComponent color;
    At1VkBlendComponent alpha;
} At1VkBlendState;

#define AT1_VK_BLEND_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkBlendState, { \
    AT1_VK_BLEND_COMPONENT_INIT AT1_VK_COMMA \
    AT1_VK_BLEND_COMPONENT_INIT AT1_VK_COMMA \
})

typedef struct At1VkComputeState {
    At1VkShaderModule module;
    At1VkStringView entryPoint;
} At1VkComputeState;

#define AT1_VK_COMPUTE_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkComputeState, { \
    NULL AT1_VK_COMMA \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
})

typedef struct At1VkDepthStencilState {
    At1VkTextureFormat format;
    At1VkBool depthWriteEnabled;
    At1VkCompareFunction depthCompare;
    At1VkStencilFaceState stencilFront;
    At1VkStencilFaceState stencilBack;
    uint32_t stencilReadMask;
    uint32_t stencilWriteMask;
} At1VkDepthStencilState;

#define AT1_VK_DEPTH_STENCIL_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDepthStencilState, { \
    At1VkTextureFormat_Undefined AT1_VK_COMMA \
    AT1_VK_FALSE AT1_VK_COMMA \
    At1VkCompareFunction_Undefined AT1_VK_COMMA \
    AT1_VK_STENCIL_FACE_STATE_INIT AT1_VK_COMMA \
    AT1_VK_STENCIL_FACE_STATE_INIT AT1_VK_COMMA \
    0xFFFFFFFF AT1_VK_COMMA \
    0xFFFFFFFF AT1_VK_COMMA \
})

typedef struct At1VkInstanceDescriptor {
    uint64_t flags;
} At1VkInstanceDescriptor;

#define AT1_VK_INSTANCE_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkInstanceDescriptor, { \
    0 AT1_VK_COMMA \
})

typedef struct At1VkLimits {
    uint64_t nonCoherentAtomSize;
    uint32_t maxTextureDimension2D;
    uint32_t maxDynamicStorageBuffersPerPipelineLayout;
    uint32_t maxStorageBuffersPerShaderStage;
    uint64_t maxStorageBufferBindingSize;
    uint32_t minUniformBufferOffsetAlignment;
    uint32_t minStorageBufferOffsetAlignment;
    uint64_t maxBufferSize;
} At1VkLimits;

#define AT1_VK_LIMITS_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkLimits, AT1_VK_STRUCT_ZERO_INIT)

typedef struct At1VkRenderPassColorAttachment {
    At1VkTexture view;
    At1VkLoadOp loadOp;
    At1VkStoreOp storeOp;
    At1VkColor clearValue;
} At1VkRenderPassColorAttachment;

#define AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkRenderPassColorAttachment, { \
    NULL AT1_VK_COMMA \
    At1VkLoadOp_Undefined AT1_VK_COMMA \
    At1VkStoreOp_Undefined AT1_VK_COMMA \
    AT1_VK_COLOR_INIT AT1_VK_COMMA \
})

/* Build-validated programs with immutable SPIR-V and descriptor metadata. */
typedef enum At1VkShaderProgram {
    At1VkShaderProgram_CaptureRgb = 1,
    At1VkShaderProgram_DepthExport = 2,
    At1VkShaderProgram_DepthPreserve = 3,
    At1VkShaderProgram_SurfaceResize = 4,
    At1VkShaderProgram_SurfaceRgb = 6,
    At1VkShaderProgram_WindowUi = 7,
    At1VkShaderProgram_Blit = 8,
    At1VkShaderProgram_Overlay = 9,
    At1VkShaderProgram_Canvas = 10,
    At1VkShaderProgram_Materials = 11,
    At1VkShaderProgram_RasterUtility = 12,
    At1VkShaderProgram_Ct24Local = 13,
    At1VkShaderProgram_RasterMaterial = 14,
    At1VkShaderProgram_RasterScreenLocal = 15,
    At1VkShaderProgram_RasterCoveredField = 16,
    At1VkShaderProgram_RasterMapOrdered = 17,
    At1VkShaderProgram_RasterMapLocal = 18,
    At1VkShaderProgram_FieldSignedColor = 19,
    At1VkShaderProgram_MaterialColorLocal = 20,
    /* SDK-only conformance programs; not present in the shipped registry. */
    At1VkShaderProgram_FixtureComputeStep = 1000,
    At1VkShaderProgram_FixtureComputeGrouped = 1001,
    At1VkShaderProgram_FixtureBufferWrite = 1002,
    At1VkShaderProgram_FixtureBufferRead = 1003,
    At1VkShaderProgram_FixtureImageWrite = 1004,
    At1VkShaderProgram_FixtureImageRead = 1005,
    At1VkShaderProgram_FixtureReplayRead = 1006,
    At1VkShaderProgram_FixtureRecycleRead = 1007,
    At1VkShaderProgram_FixtureDepthRead = 1008,
    At1VkShaderProgram_FixtureDepthWrite = 1009,
    At1VkShaderProgram_FixtureTint = 1010,
    At1VkShaderProgram_FixtureTintDual = 1011,
    At1VkShaderProgram_FixtureLocalColor = 1012,
    At1VkShaderProgram_FixtureLocalInteger = 1013,
    At1VkShaderProgram_FixturePreparedPair = 1014,
    At1VkShaderProgram_FixtureStageReuse = 1015,
    At1VkShaderProgram_FixtureMrtDepth = 1016,
    At1VkShaderProgram_FixtureDynamicTint = 1017,
    At1VkShaderProgram_FixtureUnusedBinding = 1018,
    At1VkShaderProgram_FixtureNoop = 1019,
    At1VkShaderProgram_FixtureBaseline = 1020,
    At1VkShaderProgram_FixtureSharedLayout = 1021,
    At1VkShaderProgram_FixtureTextureSampler = 1022,
} At1VkShaderProgram;

typedef enum At1VkNativeSurfaceKind {
    At1VkNativeSurfaceKind_Win32 = 1,
    At1VkNativeSurfaceKind_Xlib = 2,
    At1VkNativeSurfaceKind_Wayland = 3,
    At1VkNativeSurfaceKind_Xcb = 5,
} At1VkNativeSurfaceKind;

typedef struct At1VkSurfaceDescriptor {
    At1VkNativeSurfaceKind kind;
    void *display;
    void *surface;
    uint64_t window;
} At1VkSurfaceDescriptor;

typedef struct At1VkTexelCopyBufferInfo {
    At1VkTexelCopyBufferLayout layout;
    At1VkBuffer buffer;
} At1VkTexelCopyBufferInfo;

#define AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkTexelCopyBufferInfo, { \
    AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkTexelCopyTextureInfo {
    At1VkTexture texture;
    uint32_t mipLevel;
    At1VkOrigin3D origin;
    At1VkTextureAspect aspect;
} At1VkTexelCopyTextureInfo;

#define AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkTexelCopyTextureInfo, { \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    AT1_VK_ORIGIN_3D_INIT AT1_VK_COMMA \
    At1VkTextureAspect_Undefined AT1_VK_COMMA \
})

typedef struct At1VkTextureDescriptor {
    At1VkStringView label;
    At1VkTextureUsage usage;
    At1VkExtent3D size;
    At1VkTextureFormat format;
    uint32_t mipLevelCount;
    // Private scene scratch: repeatedly copied and sampled, not an attachment.
    uint32_t sceneSnapshot;
    uint32_t trackDisplayPaint;
} At1VkTextureDescriptor;

#define AT1_VK_TEXTURE_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkTextureDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    At1VkTextureUsage_None AT1_VK_COMMA \
    AT1_VK_EXTENT_3D_INIT AT1_VK_COMMA \
    At1VkTextureFormat_Undefined AT1_VK_COMMA \
    1 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
})

typedef struct At1VkVertexBufferLayout {
    At1VkVertexStepMode stepMode;
    uint64_t arrayStride;
    size_t attributeCount;
    At1VkVertexAttribute const * attributes;
} At1VkVertexBufferLayout;

#define AT1_VK_VERTEX_BUFFER_LAYOUT_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkVertexBufferLayout, { \
    At1VkVertexStepMode_Undefined AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkDescriptorSetDescriptor {
    At1VkStringView label;
    At1VkDescriptorSetLayout layout;
    size_t entryCount;
    At1VkDescriptorSetEntry const * entries;
} At1VkDescriptorSetDescriptor;

#define AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDescriptorSetDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkDescriptorSetLayoutDescriptor {
    At1VkStringView label;
    size_t entryCount;
    At1VkDescriptorSetLayoutEntry const * entries;
} At1VkDescriptorSetLayoutDescriptor;

#define AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDescriptorSetLayoutDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkColorTargetState {
    At1VkTextureFormat format;
    At1VkBlendState const * blend;
    At1VkColorWriteMask writeMask;
} At1VkColorTargetState;

#define AT1_VK_COLOR_TARGET_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkColorTargetState, { \
    At1VkTextureFormat_Undefined AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    At1VkColorWriteMask_All AT1_VK_COMMA \
})

typedef struct At1VkComputePipelineDescriptor {
    At1VkStringView label;
    At1VkPipelineLayout layout;
    At1VkComputeState compute;
} At1VkComputePipelineDescriptor;

#define AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkComputePipelineDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    AT1_VK_COMPUTE_STATE_INIT AT1_VK_COMMA \
})

typedef struct At1VkDeviceDescriptor {
    At1VkStringView label;
    At1VkSurface surface;
    At1VkDevicePreference preference;
    At1VkDeviceLostCallbackInfo deviceLostCallbackInfo;
    At1VkUncapturedErrorCallbackInfo uncapturedErrorCallbackInfo;
} At1VkDeviceDescriptor;

#define AT1_VK_DEVICE_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkDeviceDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    At1VkDevicePreference_HighPerformance AT1_VK_COMMA \
    AT1_VK_DEVICE_LOST_CALLBACK_INFO_INIT AT1_VK_COMMA \
    AT1_VK_UNCAPTURED_ERROR_CALLBACK_INFO_INIT AT1_VK_COMMA \
})

typedef struct At1VkRect2D {
    uint32_t x, y, width, height;
} At1VkRect2D;

typedef struct At1VkRenderPassDescriptor {
    At1VkStringView label;
    size_t colorAttachmentCount;
    At1VkRenderPassColorAttachment const * colorAttachments;
    At1VkRenderPassDepthStencilAttachment const * depthStencilAttachment;
    /* Field gather writes its sample buffer. Ordered map paints update their
     * color and exact depth images under fragment interlock. */
    At1VkBuffer fieldSamples;
    At1VkTexture orderedColor, orderedDepth;
    /* Feedback loops keep storage-backed color planes in GENERAL. */
    At1VkBool snapshotFeedback;
    /* Physical x, y, width and height. All zero selects the full target. */
    uint32_t renderArea[4];
} At1VkRenderPassDescriptor;

#define AT1_VK_RENDER_PASS_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkRenderPassDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA NULL AT1_VK_COMMA NULL AT1_VK_COMMA \
    AT1_VK_FALSE AT1_VK_COMMA AT1_VK_STRUCT_ZERO_INIT AT1_VK_COMMA \
})

typedef struct At1VkVertexState {
    At1VkShaderModule module;
    At1VkStringView entryPoint;
    size_t bufferCount;
    At1VkVertexBufferLayout const * buffers;
} At1VkVertexState;

#define AT1_VK_VERTEX_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkVertexState, { \
    NULL AT1_VK_COMMA \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkFragmentState {
    At1VkShaderModule module;
    At1VkStringView entryPoint;
    size_t targetCount;
    At1VkColorTargetState const * targets;
} At1VkFragmentState;

#define AT1_VK_FRAGMENT_STATE_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkFragmentState, { \
    NULL AT1_VK_COMMA \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    0 AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
})

typedef struct At1VkRenderPipelineDescriptor {
    At1VkStringView label;
    At1VkPipelineLayout layout;
    At1VkVertexState vertex;
    At1VkPrimitiveState primitive;
    At1VkDepthStencilState const * depthStencil;
    At1VkFragmentState const * fragment;
    At1VkBool nativeRaster;
} At1VkRenderPipelineDescriptor;

#define AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT AT1_VK_MAKE_INIT_STRUCT(At1VkRenderPipelineDescriptor, { \
    AT1_VK_STRING_VIEW_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    AT1_VK_VERTEX_STATE_INIT AT1_VK_COMMA \
    AT1_VK_PRIMITIVE_STATE_INIT AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    NULL AT1_VK_COMMA \
    AT1_VK_FALSE AT1_VK_COMMA \
})

/* An immutable material value attached to an already compiled Vulkan program.
 * Creation never invokes shader or pipeline compilation. */
#define AT1_VK_RASTER_PARAMETER_WORDS 16
typedef struct At1VkRasterMaterialState {
    uint32_t parameters[AT1_VK_RASTER_PARAMETER_WORDS];
    At1VkBool depthTestEnabled;
    At1VkBool depthWriteEnabled;
    At1VkCompareFunction depthCompare;
    size_t colorCount;
    At1VkColorTargetState const * colors;
} At1VkRasterMaterialState;

typedef enum At1VkLogLevel
{
    At1VkLogLevel_Off = 0x00000000,
    At1VkLogLevel_Error = 0x00000001,
    At1VkLogLevel_Warn = 0x00000002,
    At1VkLogLevel_Info = 0x00000003,
    At1VkLogLevel_Debug = 0x00000004,
    At1VkLogLevel_Trace = 0x00000005,

} At1VkLogLevel;

typedef At1VkFlags At1VkInstanceFlag;

static const At1VkInstanceFlag At1VkInstanceFlag_Debug = 1 << 0;

static const At1VkInstanceFlag At1VkInstanceFlag_Validation = 1 << 1;

typedef uint64_t At1VkSubmissionIndex;
typedef void (*At1VkSubmissionAdmissionCallback)(At1VkSubmissionIndex index, void *userdata);

typedef void (*At1VkLogCallback)(At1VkLogLevel level, At1VkStringView message, void *userdata);

typedef struct At1VkResourceCounts {
        size_t buffers, textures, textureViews, descriptorSets, descriptorSetLayouts;
        size_t renderPipelines, computePipelines, pipelineLayouts, shaderModules, encoders;
} At1VkResourceCounts;

typedef struct At1VkRenderDrawBinding {
    At1VkDescriptorSet set;
    uint32_t offsets[2];
    uint32_t offsetCount;
} At1VkRenderDrawBinding;

/* A native compute dispatch declares every descriptor set it uses. Dynamic
 * offsets are borrowed only for this call; recording copies the needed values. */
typedef struct At1VkComputeBinding {
    At1VkDescriptorSet set;
    size_t offsetCount;
    uint32_t const * offsets;
} At1VkComputeBinding;

/* Dependencies of one native compute operation. Descriptor sets retain their
 * buffers. A read-only, host-uploaded buffer with no GPU writer already has
 * its required read scope at submission and needs no extra declaration. */
typedef struct At1VkComputeUse {
    At1VkBuffer buffer;
    At1VkTexture image;
    At1VkBool writable;
} At1VkComputeUse;

typedef struct At1VkComputeDispatch {
    At1VkComputePipeline pipeline;
    At1VkComputeBinding sets[8];
    uint32_t workgroups[3];
} At1VkComputeDispatch;

typedef struct At1VkRenderDrawStream {
    At1VkBuffer buffer;
    uint64_t offset, size;
} At1VkRenderDrawStream;

typedef struct At1VkRenderDrawState {
    At1VkRenderPipeline pipeline;
    At1VkRenderDrawBinding sets[2];
    At1VkRenderDrawStream streams[2];
    At1VkColor blend;
    uint32_t scissor[4];
    uint32_t setMask, vertexMask;
    At1VkBool setPipeline, setBlend, setScissor;
} At1VkRenderDrawState;

#ifdef __cplusplus
extern "C" {
#endif

At1VkInstance at1VkCreateInstance(At1VkInstanceDescriptor const * descriptor);
/* Device creation selects the physical GPU against surface and enables its supported
 * native features once. No feature/limit renegotiation or secondary adapter owner. */
At1VkDevice at1VkCreateDevice(At1VkInstance instance, At1VkDeviceDescriptor const * descriptor);
At1VkStatus at1VkDeviceGetInfo(At1VkDevice device, At1VkDeviceInfo * info);
void at1VkDescriptorSetAddRef(At1VkDescriptorSet descriptorSet);
void at1VkDescriptorSetRelease(At1VkDescriptorSet descriptorSet);
void at1VkDescriptorSetLayoutRelease(At1VkDescriptorSetLayout descriptorSetLayout);
uint64_t at1VkBufferGetSize(At1VkBuffer buffer);
At1VkBufferUsage at1VkBufferGetUsage(At1VkBuffer buffer);
void * at1VkBufferHostPointer(At1VkBuffer buffer);
At1VkBool at1VkBufferFlush(At1VkBuffer buffer, uint64_t offset, uint64_t size);
At1VkBool at1VkBufferInvalidate(At1VkBuffer buffer, uint64_t offset, uint64_t size);
void at1VkBufferAddRef(At1VkBuffer buffer);
void at1VkBufferRelease(At1VkBuffer buffer);
void at1VkCommandBufferRelease(At1VkCommandBuffer commandBuffer);
/* The owner declares that entries in this batch are independent: no entry may
 * read another entry's output, and writes must address disjoint regions.
 * Dependencies are published once before the batch. Use separate calls for
 * ordered dispatches; the encoder inserts the required Vulkan dependency. */
void at1VkEncoderDispatch(At1VkEncoder encoder, At1VkComputeDispatch const * dispatches, size_t count,
                         At1VkComputeUse const * resources, size_t resourceCount);
void at1VkEncoderInsertDebugMarker(At1VkEncoder encoder, At1VkStringView label);
/* Each scope acquires its attachments, records one Vulkan dynamic rendering
 * instance and releases its outputs to their readers. Storage writes within a scope must be independent
 * or explicitly ordered by the shader's native interlock; dependencies between
 * separate draws belong at an explicit scope boundary. */
/* The pass borrows its encoder until End. Releasing the encoder cancels unfinished recording. */
At1VkRenderPass at1VkEncoderBeginColorInputPass(At1VkEncoder commandEncoder, At1VkRenderPassDescriptor const * descriptor);
/* Leading colorAttachments [0, inputCount) are also fragment inputs at the matching indices. */
At1VkRenderPass at1VkEncoderBeginColorInputsPass(At1VkEncoder commandEncoder, At1VkRenderPassDescriptor const * descriptor, uint32_t inputCount);
/* Clear the listed rectangles to the descriptor's attachment clear values.
 * Use STORE on every target. An attachment with loadOp Undefined discards the
 * contents inside the rectangles' bounding box; the caller must overwrite
 * every intervening pixel before reading it. Load preserves those pixels.
 * All rectangles must fit the render area. An empty list preserves all pixels. */
At1VkBool at1VkEncoderClearRenderRectangles(At1VkEncoder encoder, At1VkRenderPassDescriptor const *descriptor, size_t count, At1VkRect2D const *rects);
At1VkRenderPass at1VkEncoderBeginRenderPass(At1VkEncoder commandEncoder, At1VkRenderPassDescriptor const * descriptor);
void at1VkEncoderClearBuffer(At1VkEncoder commandEncoder, At1VkBuffer buffer, uint64_t offset, uint64_t size);
/* A native Upload page has one recording/submission owner. Reservation returns
 * its permanent mapped pointer, or null until a previous owner retires. Publish
 * the initialized bytes before Finish. Cancellation releases the page directly;
 * submission releases it at its exact timeline value. No staging copy occurs.
 */
void *at1VkEncoderReserveUpload(At1VkEncoder encoder, At1VkBuffer buffer, uint64_t capacity);
At1VkBool at1VkEncoderSealUpload(At1VkEncoder encoder, At1VkBuffer buffer, uint64_t bytes);
void at1VkEncoderCopyBufferToBuffer(At1VkEncoder commandEncoder, At1VkBuffer source, uint64_t sourceOffset, At1VkBuffer destination, uint64_t destinationOffset, uint64_t size);
At1VkBool at1VkEncoderCopyBufferToTexture(At1VkEncoder encoder, At1VkTexelCopyBufferInfo const * source, At1VkTexelCopyTextureInfo const * destination, At1VkExtent3D const * copySize);
void at1VkEncoderCopyTextureToBuffer(At1VkEncoder commandEncoder, At1VkTexelCopyTextureInfo const * source, At1VkTexelCopyBufferInfo const * destination, At1VkExtent3D const * copySize);
void at1VkEncoderCopyTextureToTexture(At1VkEncoder commandEncoder, At1VkTexelCopyTextureInfo const * source, At1VkTexelCopyTextureInfo const * destination, At1VkExtent3D const * copySize);
/* Two independent scene planes from the same raster frontier, with one copy extent. */
void at1VkEncoderCopyTexturePair(At1VkEncoder encoder, At1VkTexelCopyTextureInfo const sources[2], At1VkTexelCopyTextureInfo const destinations[2], At1VkExtent3D const * size);
/* Three independent scene attachments at a single capture or restore frontier. */
#define AT1_VK_HAS_TEXTURE_COPY_TRIPLE 1
void at1VkEncoderCopyTextureTriple(At1VkEncoder encoder, At1VkTexelCopyTextureInfo const sources[3], At1VkTexelCopyTextureInfo const destinations[3], At1VkExtent3D const * size);
/* Take ownership of queued device uploads before transferring this encoder to
 * a submit worker. The captured prefix precedes this command list. Later
 * uploads precede the next unsealed list (or empty submit). Repeated sealing
 * preserves the original cut. Cancelling the encoder or unsubmitted list
 * leaves the captured device uploads, including image initialization, in
 * author order for the next packet that consumes that prefix. */
At1VkBool at1VkEncoderSealPendingUploads(At1VkEncoder encoder);
/* A recording worker owns a stream for the lifetime of its private resources.
 * First seal the source encoder's device uploads on the publishing thread.
 * Between Enter and Leave, this thread's device writes and image initializations
 * belong to the stream. Leave attaches them after the sealed source prefix.
 * Pass a null encoder to Leave to cancel. Its private writes then precede
 * the next consumer of this stream. A scope is exclusive and thread-affine. */
At1VkUploadStream at1VkDeviceCreateUploadStream(At1VkDevice device);
void at1VkUploadStreamRelease(At1VkUploadStream stream);
At1VkBool at1VkUploadStreamEnter(At1VkUploadStream stream, At1VkEncoder encoder);
At1VkBool at1VkUploadStreamLeave(At1VkUploadStream stream, At1VkEncoder encoder);
At1VkCommandBuffer at1VkEncoderFinish(At1VkEncoder commandEncoder);
void at1VkEncoderRelease(At1VkEncoder commandEncoder);
void at1VkComputePipelineRelease(At1VkComputePipeline computePipeline);
At1VkDescriptorSet at1VkDeviceCreateDescriptorSet(At1VkDevice device, At1VkDescriptorSetDescriptor const * descriptor);
At1VkDescriptorSetLayout at1VkDeviceCreateDescriptorSetLayout(At1VkDevice device, At1VkDescriptorSetLayoutDescriptor const * descriptor);
At1VkBuffer at1VkDeviceCreateBuffer(At1VkDevice device, At1VkBufferDescriptor const * descriptor);
At1VkEncoder at1VkBeginEncoding(At1VkDevice device);
/* Validate operands and retain their allocations now. The sole owner may hand
 * this encoder to another thread, where Finish records its native commands. */
At1VkEncoder at1VkBeginDeferredEncoding(At1VkDevice device);
At1VkComputePipeline at1VkDeviceCreateComputePipeline(At1VkDevice device, At1VkComputePipelineDescriptor const * descriptor);
At1VkPipelineLayout at1VkDeviceCreatePipelineLayout(At1VkDevice device, At1VkPipelineLayoutDescriptor const * descriptor);
At1VkRenderPipeline at1VkDeviceCreateRenderPipeline(At1VkDevice device, At1VkRenderPipelineDescriptor const * descriptor);
At1VkRenderPipeline at1VkCreateRasterMaterial(At1VkRenderPipeline program, At1VkRasterMaterialState const * state);
At1VkSampler at1VkDeviceCreateSampler(At1VkDevice device, At1VkSamplerDescriptor const * descriptor);
At1VkShaderModule at1VkLoadShaderProgram(At1VkDevice device, At1VkShaderProgram program);
At1VkTexture at1VkDeviceCreateTexture(At1VkDevice device, At1VkTextureDescriptor const * descriptor);
At1VkBool at1VkDeviceHasFeature(At1VkDevice device, At1VkFeatureName feature);
At1VkStatus at1VkDeviceGetLimits(At1VkDevice device, At1VkLimits * limits);
void at1VkDeviceRelease(At1VkDevice device);
At1VkSurface at1VkCreateSurface(At1VkInstance instance, At1VkSurfaceDescriptor const * descriptor);
void at1VkInstanceRelease(At1VkInstance instance);
void at1VkPipelineLayoutRelease(At1VkPipelineLayout pipelineLayout);
/* Notification for an already submitted timeline value. Never flushes or
 * submits hidden work. The callback runs outside the queue lock. */
void at1VkOnSubmissionComplete(At1VkDevice device, At1VkSubmissionIndex submission, At1VkSubmissionCallbackInfo callbackInfo);
At1VkBool at1VkUploadBuffer(At1VkDevice device, At1VkBuffer buffer, uint64_t bufferOffset, void const * data, size_t size);
At1VkBool at1VkUploadTexture(At1VkDevice device, At1VkTexelCopyTextureInfo const * destination, void const * data, size_t dataSize, At1VkTexelCopyBufferLayout const * dataLayout, At1VkExtent3D const * writeSize);
/* The current upload stream retains both resources through GPU completion. */
At1VkBool at1VkUploadTextureFromBuffer(At1VkDevice device, At1VkTexelCopyTextureInfo const * destination, At1VkBuffer source, At1VkTexelCopyBufferLayout const * sourceLayout, At1VkExtent3D const * writeSize);

/* Complete, tightly packed RGBA8 mip levels from level 0. No partial upload on invalid input. */
typedef struct At1VkRgba8MipData {
    uint32_t const * pixels;
    size_t wordCount;
} At1VkRgba8MipData;
At1VkBool at1VkUploadRgba8MipChain(At1VkDevice device, At1VkTexture texture, uint32_t mipCount, At1VkRgba8MipData const * mips);
void at1VkRenderPassDraw(At1VkRenderPass renderPassEncoder, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
/* Apply the pending state and record this draw under the same encoder lease. */
void at1VkRenderPassDrawWithState(At1VkRenderPass pass, At1VkRenderDrawState const * state, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
/* Trusted GPU-generated non-indexed arguments: four uint32_t words per draw.
 * All arguments must reference the bound streams. A nonzero firstInstance
 * requires IndirectFirstInstance. Count draws require MultiDrawIndirectCount.
 * The encoder retains and transitions both buffers; no CPU readback. */
void at1VkRenderPassDrawIndirectWithState(At1VkRenderPass pass, At1VkRenderDrawState const * state, At1VkBuffer arguments, uint64_t offset, uint32_t drawCount);
void at1VkRenderPassDrawIndirectCountWithState(At1VkRenderPass pass, At1VkRenderDrawState const * state, At1VkBuffer arguments, uint64_t offset, At1VkBuffer count, uint64_t countOffset, uint32_t maxDrawCount);
void at1VkRenderPassEnd(At1VkRenderPass renderPassEncoder);
void at1VkRenderPassSetDescriptorSet(At1VkRenderPass renderPassEncoder, uint32_t setIndex, At1VkDescriptorSet set, size_t dynamicOffsetCount, uint32_t const * dynamicOffsets);
void at1VkRenderPassSetBlendConstant(At1VkRenderPass renderPassEncoder, At1VkColor const * color);
void at1VkRenderPassSetPipeline(At1VkRenderPass renderPassEncoder, At1VkRenderPipeline pipeline);
void at1VkRenderPassSetScissorRect(At1VkRenderPass renderPassEncoder, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
void at1VkRenderPassSetStencilReference(At1VkRenderPass renderPassEncoder, uint32_t reference);
void at1VkRenderPassSetVertexBuffer(At1VkRenderPass renderPassEncoder, uint32_t slot, At1VkBuffer buffer, uint64_t offset, uint64_t size);
void at1VkRenderPassSetViewport(At1VkRenderPass renderPassEncoder, float x, float y, float width, float height, float minDepth, float maxDepth);

void at1VkRenderPipelineAddRef(At1VkRenderPipeline renderPipeline);
void at1VkRenderPipelineRelease(At1VkRenderPipeline renderPipeline);
void at1VkSamplerRelease(At1VkSampler sampler);
void at1VkShaderModuleRelease(At1VkShaderModule shaderModule);
void at1VkSurfaceConfigure(At1VkSurface surface, At1VkSurfaceConfiguration const * config);
/* Request full, unclipped ownership of each image across successful presentations. */
void at1VkSurfaceConfigurePreservingContents(At1VkSurface surface, At1VkSurfaceConfiguration const * config);
/* Declare the opaque identity of all pixels in this acquisition after submission.
 * Returns the last successfully presented identity for the same retained image,
 * or zero for unknown contents. A caller must still submit and present the image. */
uint64_t at1VkTextureSetPresentationContent(At1VkTexture texture, uint64_t content);
// Attach a reacquired image to this submission when its retained pixels match.
// On a miss, records the desired tag for the caller's ordinary complete paint.
At1VkBool at1VkEncoderReusePresentation(At1VkEncoder encoder, At1VkTexture texture, uint64_t content);
At1VkStatus at1VkSurfaceGetCapabilities(At1VkSurface surface, At1VkDevice device, At1VkSurfaceCapabilities * capabilities);
/* wait=false never blocks on frame admission or acquire. Exactly one successful
 * submission may use an acquired image; all its command buffers belong to that
 * submission. Vulkan presentation completion is distinct from queue completion. */
void at1VkSurfaceGetCurrentTexture(At1VkSurface surface, At1VkBool wait, At1VkSurfaceTexture * surfaceTexture);
At1VkStatus at1VkSurfacePresent(At1VkSurface surface);
void at1VkSurfaceUnconfigure(At1VkSurface surface);
void at1VkSurfaceRelease(At1VkSurface surface);
void at1VkSurfaceCapabilitiesFreeMembers(At1VkSurfaceCapabilities surfaceCapabilities);
uint32_t at1VkTextureGetDepthOrArrayLayers(At1VkTexture texture);
At1VkTextureFormat at1VkTextureGetFormat(At1VkTexture texture);
uint32_t at1VkTextureGetHeight(At1VkTexture texture);
uint32_t at1VkTextureGetMipLevelCount(At1VkTexture texture);
At1VkTextureUsage at1VkTextureGetUsage(At1VkTexture texture);
// Identity of the last submitted paint. Zero while an unsubmitted writer
// owns this image. Compare under the renderer's ordinary queue ownership.
uint64_t at1VkTextureDisplayPaint(At1VkTexture texture);
// Inspect the immutable WSI lease, without touching swapchain state.
uint32_t at1VkTextureGetSurfaceImageIndex(At1VkTexture texture, uint64_t *swapchain);
uint32_t at1VkTextureGetWidth(At1VkTexture texture);
At1VkTexture at1VkTextureAddRef(At1VkTexture texture);
void at1VkTextureRelease(At1VkTexture texture);
// Transfer an exclusively held, matching sampled allocation for a complete new upload.
// A descriptor, pending command, submitted command or other owner prevents reuse.
At1VkTexture at1VkTakeRetiredSampledTexture(At1VkTexture * owner, At1VkTextureFormat format,
                                           uint32_t width, uint32_t height, uint32_t mipCount);
void at1VkGetResourceCounts(At1VkDevice device, At1VkResourceCounts *counts);
At1VkSubmissionIndex at1VkSubmit(At1VkDevice device, size_t commandCount, At1VkCommandBuffer const *commands);
/* The submit thread calls admitted exactly once, with zero on rejection or
 * the reserved timeline value after it detaches this submission's uploads.
 * A nonzero notification precedes vkQueueSubmit2. The callback must only
 * signal the producer and return, as this thread still owns the graphics
 * queue. The return value acknowledges successful native submission. */
At1VkSubmissionIndex at1VkSubmitWithAdmission(At1VkDevice device, size_t commandCount,
    At1VkCommandBuffer const *commands, At1VkSubmissionAdmissionCallback admitted, void *userdata);
// Returns completion of the specified receipt, or queue idleness for a null receipt.
At1VkBool at1VkDevicePoll(At1VkDevice device, At1VkBool wait, At1VkSubmissionIndex const *submissionIndex);
/* Last timeline completion observed by a poll; never polls or waits itself. */
At1VkSubmissionIndex at1VkDeviceGetCompletedSubmissionIndex(At1VkDevice device);
// Sample the native timeline up to a previously returned submission index.
// This does not wait, reclaim resources, or run completion callbacks.
At1VkSubmissionIndex at1VkDeviceObserveCompletedPrefix(At1VkDevice device, At1VkSubmissionIndex submitted);
// Wait for a nonzero, previously returned receipt. No queue retirement,
// resource release, or success callbacks on the observing thread.
At1VkBool at1VkDeviceWaitSubmitted(At1VkDevice device, At1VkSubmissionIndex submitted);
void at1VkSetLogCallback(At1VkLogCallback callback, void *userdata);
void at1VkSetLogLevel(At1VkLogLevel level);
/* Ordered single-sample access to RGBA8Unorm and R32Uint storage images. */
At1VkBool at1VkDeviceHasOrderedFragmentInterlock(At1VkDevice device);
void at1VkFinishQueueTiming(At1VkDevice device);

#define AT1_VK_PIPELINE_CACHE_MAX_BYTES (16u * 1024u * 1024u)
typedef void (*At1VkPipelineCacheSink)(uint8_t const *data, size_t size, void *userdata);
/* Vulkan only. Configure once, before creating pipelines. Optional seed bytes
 * come from this same Vulkan export API and remain borrowed during this call. */
At1VkBool at1VkDeviceEnablePipelineCache(At1VkDevice device, uint8_t const *seed, size_t size);
/* Call after pipeline creation has stopped. The sink borrows data for one
 * synchronous invocation. No queue completion wait is needed. */
At1VkBool at1VkDeviceExportPipelineCache(At1VkDevice device, At1VkPipelineCacheSink sink, void *userdata);

#ifdef __cplusplus
}
#endif

#endif
