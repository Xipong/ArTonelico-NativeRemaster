// Process-owned scene caches; initialization follows their dependency order.
#include "sampling.hpp"

namespace ps2::renderer::gpu::hw {

std::uint64_t g_memlog_every = std::strtoull(os::env("PS2_GPU_MEMLOG").c_str(), nullptr, 10);

bool g_memlog = g_memlog_every > 0;
namespace memlog {

Interval interval;
} // namespace memlog
namespace internal {

bool g_native_color_state=true;

Gpu g_gpu;

std::vector<RasterProgram> raster_programs;

NativeParameterArena<std::tuple_size_v<FieldMetadata>,At1VkBufferUsage_Storage> field_params;

NativeParameterArena<8,At1VkBufferUsage_Uniform> canvas_replay_params{"canvas replay rectangle"};
} // namespace internal
namespace live {

std::uint64_t g_scene_shadow_bytes = 0;

WorldGeometryPages world_geometry_pages;

std::array<WorldIndexStream,4> world_index_streams;

std::map<WorldMaterialWords,WorldMaterialSlot> world_material_buffers;

NativeParameterArena<kHwSetup,At1VkBufferUsage_Storage,At1VkMemory_Upload,1024> world_materials{"world material descriptors"};

WorldMaterialWords world_material_cursor{};

At1VkDevice world_material_device{};

NativeParameterArena<sizeof(WorldUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage>
    world_parameters{"world pose parameters"};

NativeParameterArena<sizeof(WorldRasterCameraUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage>
    world_cameras{"world camera parameters"};

std::array<WorldCameraLease,8> world_camera_leases;

unsigned next_world_camera{},last_world_camera{};

NativeParameterArena<sizeof(WorldModelUniform)/sizeof(std::uint32_t),At1VkBufferUsage_Uniform>
    world_models{"world model parameters"};

NativeParameterArena<floor_polygon_words,At1VkBufferUsage_Storage> world_floor_polygons{"world clipped floor corners"};

SceneBuffer world_floor_indices;

SceneBuffer world_identity_roster;

NativeParameterArena<4,At1VkBufferUsage_Uniform> world_uv_operations;

NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_TransferSrc> world_uv_constants;

std::array<NativeParameterArena<4,At1VkBufferUsage_Storage|At1VkBufferUsage_TransferSrc,At1VkMemory_Device>,2> world_uv_values;

GraphicsReleaseQueue world_uv_releases;

std::map<std::array<std::uint32_t,2>,std::weak_ptr<const WorldUvNumber>> world_uv_literals;

std::array<std::uint32_t,2> world_uv_literal_cursor{};

std::shared_ptr<const WorldProgram> field_model_parameters;

SceneWork LV;

NativeDepthSync native_depth_sync;

SurfaceResampler surface_resampler{::at1::backdrop::surround_fade,::at1::backdrop::surround_color};

TextureDecoder native_texture_decoder{release_retired_texture_bindings};

Scene SC;

std::map<std::uint64_t,SceneTarget> native_targets;

std::vector<std::uint64_t> withdrawn_targets;

std::vector<SceneSurfaceBinding> source_surfaces;

::at1::display_resources::Lease registered_display;

std::map<std::uint64_t,std::shared_ptr<const SceneSurfaceValue>> saved_colors,saved_depths;

std::map<std::uint64_t,std::weak_ptr<const void>> surface_owners;

SceneOutput scene_output;

ScenePortraits scene_portraits;

PartyRecordings scene_party;
} // namespace live
namespace internal {

DialogueCapture scene_dialogue;
} // namespace internal
namespace live {

std::unique_ptr<SceneBindings> world_uv_output_bindings;

PhysicalPrefixCache physical_prefix,visual_model_prefix;
} // namespace live
} // namespace ps2::renderer::gpu::hw
