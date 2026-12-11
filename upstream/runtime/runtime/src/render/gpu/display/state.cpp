#include "presentation.hpp"
#include "source.hpp"

// Device-owned resources retain their original construction and destruction
// order. init/shutdown in device.cpp performs their explicit lifetime handoff.

namespace ps2::renderer::gpu::detail {

struct PendingEncounterBase g_pending_encounter_base;

struct RetainedPicture g_picture;

std::unique_ptr<SurfaceWorker> surface_worker;

std::unique_ptr< ::at1::vulkan::UploadStream> visual_uploads;

DisplayReceipt display_receipt;

std::atomic<bool> g_device_lost{false};

At1VkInstance g_instance = nullptr;

At1VkSurface g_surface = nullptr;

present_capture::Capture g_present_capture;

std::vector<SurfacePrograms> g_surface_programs;

SurfaceShader g_blit_shader;

SurfaceShader g_window_shader;

SurfaceShader g_overlay_shader;

At1VkRenderPipeline g_blit = nullptr;

At1VkRenderPipeline g_native_size_blit = nullptr;

At1VkRenderPipeline g_area_blit = nullptr;

At1VkSampler g_blit_sampler = nullptr;

At1VkBuffer g_blit_params = nullptr;

At1VkDescriptorSetLayout g_blit_layout = nullptr;


std::optional<PreparedSource> prepared_source;

struct Overlay g_overlay;

at1::window_ui::Pictures<WindowLayer> g_window_pictures;

WindowLayer::Pool g_window_payload_pool;

std::unique_ptr<::at1::vulkan::UploadStream> window_uploads;

At1VkRenderPipeline g_window_pipeline=nullptr;

At1VkDescriptorSetLayout g_window_layout=nullptr;

At1VkDevice g_device = nullptr;

At1VkBuffer g_params = nullptr;

At1VkBuffer g_data = nullptr;

At1VkDescriptorSetLayout g_layout = nullptr;

At1VkDescriptorSet g_group = nullptr;

::at1::display_resources::BandImage g_band_image;

std::array<SurfaceReadback, 2> g_surface_readbacks;

CaptureReadback g_capture_readback;

Batch g_batch;

At1VkBuffer g_cache = nullptr;

struct LiveSubmissions g_live_submissions;

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::visual {

std::unique_ptr<VisualSceneOutput> output;

} // namespace ps2::renderer::gpu::detail::visual
