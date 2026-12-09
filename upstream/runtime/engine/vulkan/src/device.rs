//! Vulkan device ownership with a 1.3 baseline and checked optional capabilities.
use crate::wsi::Surface;
use crate::*;
use ash::vk::TaggedStructure;
use ffi::*;
use gpu_allocator::{
    vulkan::{Allocator, AllocatorCreateDesc},
    AllocationSizes,
};
use std::{
    ffi::{CStr, CString},
    mem::ManuallyDrop,
    ptr,
    sync::atomic::AtomicUsize,
};

// Match the bounded state tables used by the game's command recorder.
pub(crate) const MAX_DESCRIPTOR_SETS: u32 = 8;
pub(crate) const MAX_VERTEX_BUFFERS: u32 = 16;
// Main color and the optional integer plane are the game's two color outputs.
pub(crate) const COLOR_PLANES: usize = 2;

fn require_api_version(version: u32, owner: &str) -> Result<(), String> {
    if vk::api_version_variant(version) != 0 || version < vk::API_VERSION_1_3 {
        return Err(format!("Vulkan 1.3 or newer {owner} is required"));
    }
    Ok(())
}

// fs_map_ordered crashes inside vkCreateGraphicsPipelines on Windows AMD
// with both inline SPIR-V and VkShaderModule. The ordinary native material
// path does not require the optional interlock optimization. Keep it
// available for explicit driver verification, never on an unsupported ICD.
fn select_pixel_interlock(
    supported: bool,
    driver_id: vk::DriverId,
    windows: bool,
    requested: Option<bool>,
) -> bool {
    supported && requested.unwrap_or(!windows || driver_id != vk::DriverId::AMD_PROPRIETARY)
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum ColorLocalRead {
    Core,
    Khr,
}

fn color_local_read(api: u32, khr: bool, raster_order: bool) -> Option<ColorLocalRead> {
    if !raster_order {
        return None;
    }
    // Vulkan 1.4 includes local reads from single-sampled color attachments.
    // Our raw depth input is R32_UINT color; D32 is never a local input.
    if api >= vk::API_VERSION_1_4 {
        Some(ColorLocalRead::Core)
    } else if khr {
        Some(ColorLocalRead::Khr)
    } else {
        None
    }
}

fn optional_feature_override(name: &str) -> Option<bool> {
    match std::env::var(name).as_deref() {
        Ok("0") => Some(false),
        Ok("1") => Some(true),
        _ => None,
    }
}

pub(crate) struct Instance {
    pub entry: ash::Entry,
    pub raw: ash::Instance,
    pub api_version: u32,
    pub surface_loader: ash::khr::surface::Instance,
    pub enabled_extensions: Vec<&'static CStr>,
    pub debug: Option<ash::ext::debug_utils::Instance>,
    messenger: vk::DebugUtilsMessengerEXT,
    gpu_profile: bool,
}
impl Instance {
    pub fn has_extension(&self, name: &CStr) -> bool {
        self.enabled_extensions.contains(&name)
    }

    /// Unit tests can supply a headless native surface without exposing a
    /// synthetic window kind or test switches in the production C interface.
    #[cfg(test)]
    pub(crate) unsafe fn test_from_raw(
        entry: ash::Entry,
        raw: ash::Instance,
        enabled_extensions: Vec<&'static CStr>,
    ) -> Arc<Self> {
        Self::test_from_raw_with_api(entry, raw, enabled_extensions, vk::API_VERSION_1_4)
    }

    #[cfg(test)]
    pub(crate) unsafe fn test_from_raw_with_api(
        entry: ash::Entry,
        raw: ash::Instance,
        enabled_extensions: Vec<&'static CStr>,
        api_version: u32,
    ) -> Arc<Self> {
        let surface_loader = ash::khr::surface::Instance::load(&entry, &raw);
        Arc::new(Self {
            entry,
            raw,
            api_version,
            surface_loader,
            enabled_extensions,
            debug: None,
            messenger: vk::DebugUtilsMessengerEXT::null(),
            gpu_profile: false,
        })
    }
}
impl Drop for Instance {
    fn drop(&mut self) {
        unsafe {
            if let Some(debug) = &self.debug {
                debug.destroy_debug_utils_messenger(self.messenger, None);
            }
            self.raw.destroy_instance(None);
        }
    }
}

pub(crate) struct Adapter {
    // All engine-owned images use optimal tiling, type 2D and no creation flags.
    image_limits: parking_lot::RwLock<std::collections::HashMap<(vk::Format, vk::ImageUsageFlags), vk::ImageFormatProperties>>,
    pub instance: Arc<Instance>,
    pub raw: vk::PhysicalDevice,
    pub properties: vk::PhysicalDeviceProperties,
    pub driver_id: vk::DriverId,
    pub memory_properties: vk::PhysicalDeviceMemoryProperties,
    pub queue_family: u32,
    queue_count: u32,
    pub timestamp_valid_bits: u32,
    pub features: Vec<u32>,
    pub vk_features: vk::PhysicalDeviceFeatures,
    pub ordered_fragment_interlock: bool,
    color_local_read: Option<ColorLocalRead>,
    pub dynamic_color_state: bool,
    pub fast_pipeline_libraries: bool,
    pub swapchain_enabled: bool,
    pub incremental_present: bool,
    pub swapchain_maintenance1: bool,
    pub swapchain_maintenance1_khr: bool,
    pub maintenance5: bool,
    maintenance5_khr: bool,
    pub max_buffer_size: u64,
    driver_name: String,
    driver_info: String,
    subgroup_min: u32,
    subgroup_max: u32,
}
impl Adapter {
    pub(crate) fn image_limits(&self, format: vk::Format, usage: vk::ImageUsageFlags)
        -> Result<vk::ImageFormatProperties, vk::Result>
    {
        let key = (format, usage);
        if let Some(limits) = self.image_limits.read().get(&key) {
            return Ok(*limits);
        }
        let limits = unsafe {
            self.instance.raw.get_physical_device_image_format_properties(
                self.raw, format, vk::ImageType::TYPE_2D, vk::ImageTiling::OPTIMAL,
                usage, vk::ImageCreateFlags::empty(),
            )?
        };
        self.image_limits.write().insert(key, limits);
        Ok(limits)
    }
    pub fn has_feature(&self, name: u32) -> bool {
        self.features.contains(&name)
    }
}

#[derive(Default)]
pub(crate) struct ResourceCounters {
    pub buffers: AtomicUsize,
    pub textures: AtomicUsize,
    pub texture_views: AtomicUsize,
    pub descriptor_sets: AtomicUsize,
    pub descriptor_set_layouts: AtomicUsize,
    pub render_pipelines: AtomicUsize,
    pub compute_pipelines: AtomicUsize,
    pub pipeline_layouts: AtomicUsize,
    pub shader_modules: AtomicUsize,
    pub encoders: AtomicUsize,
}

pub(crate) struct Device {
    pub raw: Arc<ash::Device>,
    // A queue handle has one external synchronization domain. WSI never
    // locks staging, completion callbacks or the submission timeline.
    pub graphics_queue: Arc<Mutex<vk::Queue>>,
    pub present_queue: Arc<Mutex<vk::Queue>>,
    pub adapter: Arc<Adapter>,
    pub timeline: vk::Semaphore,
    // Native observations can precede receipt publication (a fast GPU can
    // finish while vkQueueSubmit2 is still returning). Only poll publishes
    // completed for the committed host ledger and releases its resources.
    observed: std::sync::atomic::AtomicU64,
    // Receipt publication is independent of native fence observation and
    // of retirement. A synchronous CPU observer must not lock QueueState.
    pub committed: std::sync::atomic::AtomicU64,
    pub completed: std::sync::atomic::AtomicU64,
    pub state: Mutex<commands::QueueState>,
    pub submission: Mutex<commands::SubmitState>,
    pub pass_timing: Option<u32>,
    pub uploads: Mutex<commands::UploadBatch>,
    pub encoder_pool: commands::EncoderPool,
    // The allocator's ash::Device is non-owning. Free its blocks before the
    // Vulkan device, including empty cached blocks, in Device::drop.
    pub allocator: Mutex<ManuallyDrop<Allocator>>,
    pub image_allocator: Mutex<ManuallyDrop<Allocator>>,
    description: String,
    pub vk_features: vk::PhysicalDeviceFeatures,
    pub ordered_fragment_interlock: bool,
    pub dynamic_color: Option<ash::ext::extended_dynamic_state3::Device>,
    pub swapchain_enabled: bool,
    pub swapchain_maintenance1: bool,
    pub swapchain_maintenance1_khr: bool,
    pub maintenance5: bool,
    pub pipeline_cache: Mutex<Option<pipeline_cache::PipelineCache>>,
    pub counters: ResourceCounters,
    pub debug: Option<ash::ext::debug_utils::Device>,
    error_callback: At1VkUncapturedErrorCallbackInfo,
    lost_callback: At1VkDeviceLostCallbackInfo,
    pub lost: AtomicBool,
}
// Callback userdata follows the C ABI contract: it is live on callback threads.
unsafe impl Send for Device {}
unsafe impl Sync for Device {}
impl Device {
    // All clients share proofs for the same monotonically increasing semaphore.
    // Observing a receipt neither retires other owners nor fires callbacks.
    pub(crate) unsafe fn observe_timeline(&self, target: u64) -> Result<u64, vk::Result> {
        if self.lost.load(Ordering::Acquire) { return Err(vk::Result::ERROR_DEVICE_LOST); }
        let known = self.observed.load(Ordering::Acquire);
        if known >= target { return Ok(known); }
        let value = self.raw.get_semaphore_counter_value(self.timeline)?;
        Ok(self.observed.fetch_max(value, Ordering::AcqRel).max(value))
    }

    pub(crate) unsafe fn wait_for_timeline(&self, target: u64, timeout: u64) -> Result<bool, vk::Result> {
        if timeout == 0 { return Ok(self.observe_timeline(target)? >= target); }
        if self.lost.load(Ordering::Acquire) { return Err(vk::Result::ERROR_DEVICE_LOST); }
        if self.observed.load(Ordering::Acquire) >= target { return Ok(true); }
        let semaphores = [self.timeline];
        let values = [target];
        match self.raw.wait_semaphores(
            &vk::SemaphoreWaitInfo::default().semaphores(&semaphores).values(&values), timeout,
        ) {
            Ok(()) => {
                self.observed.fetch_max(target, Ordering::AcqRel);
                Ok(true)
            }
            Err(vk::Result::TIMEOUT) => Ok(false),
            Err(error) => Err(error),
        }
    }

    /// A live upload cut and submit order are acquired together. Waiting
    /// for staging must leave sealed submissions free, and vice versa.
    pub fn lock_submission(&self) -> (
        parking_lot::MutexGuard<'_, commands::SubmitState>,
        parking_lot::MutexGuard<'_, commands::UploadBatch>,
    ) {
        loop {
            let writer = self.submission.lock();
            if let Some(staged) = self.uploads.try_lock() {
                return (writer, staged);
            }
            drop(writer);
            drop(self.uploads.lock());
        }
    }

    pub unsafe fn wait_all_queues_idle(
        &self,
        _graphics: &parking_lot::MutexGuard<'_, vk::Queue>,
    ) -> Result<(), vk::Result> {
        let _present = (!Arc::ptr_eq(&self.graphics_queue, &self.present_queue))
            .then(|| self.present_queue.lock());
        self.raw.device_wait_idle()
    }
    pub fn raw(&self) -> &ash::Device {
        &self.raw
    }
    pub fn has_feature(&self, name: u32) -> bool {
        self.adapter.has_feature(name)
    }
    pub fn report_error(&self, kind: u32, message: &str) {
        if let Some(callback) = self.error_callback.callback {
            let handle = self as *const Self as At1VkDevice;
            unsafe {
                callback(
                    handle,
                    kind,
                    message_view(message),
                    self.error_callback.userdata1,
                )
            }
        } else {
            eprintln!("[at1-vulkan] {message}");
        }
    }
    pub fn device_lost(&self, message: &str) {
        if self.mark_lost() {
            self.notify_lost(message);
        }
    }
    /// Mark loss while an internal operation is still serialized. The caller
    /// winning this transition must notify only after releasing its locks.
    pub(crate) fn mark_lost(&self) -> bool {
        !self.lost.swap(true, Ordering::AcqRel)
    }
    pub(crate) fn notify_lost(&self, message: &str) {
        if let Some(callback) = self.lost_callback.callback {
            let handle = self as *const Self as At1VkDevice;
            unsafe { callback(handle, message_view(message), self.lost_callback.userdata1) }
        }
    }
    pub fn command_label(&self, command: vk::CommandBuffer, label: &str) {
        if let (Some(debug), Ok(name)) = (&self.debug, CString::new(label)) {
            let info = vk::DebugUtilsLabelEXT::default().label_name(&name);
            unsafe {
                debug.cmd_insert_debug_utils_label(command, &info);
            }
        }
    }
    pub fn debug_name<T: vk::Handle>(&self, object: T, label: &str) {
        if let (Some(debug), Ok(name)) = (&self.debug, CString::new(label)) {
            let info = vk::DebugUtilsObjectNameInfoEXT::default()
                .object_handle(object)
                .object_name(&name);
            unsafe {
                let _ = debug.set_debug_utils_object_name(&info);
            }
        }
    }
}
impl Drop for Device {
    fn drop(&mut self) {
        unsafe {
            // All GPU-referenced Arc resources have already been retired by
            // release/drain. This final idle is teardown only, never per frame.
            let _ = self.raw.device_wait_idle();
            *self.uploads.get_mut() = commands::UploadBatch::default();
            *self.state.get_mut() = Default::default();
            // Submitted timestamp pools must be destroyed before VkDevice.
            drop(self.submission.get_mut().detail.take());
            if let Some(mut timing) = self.submission.get_mut().timing.take() {
                timing.destroy(&self.raw);
            }
            commands::destroy_pool(&self.encoder_pool, self);
            if let Some(cache) = self.pipeline_cache.get_mut().take() {
                self.raw.destroy_pipeline_cache(cache.raw, None);
            }
            self.raw.destroy_semaphore(self.timeline, None);
            ManuallyDrop::drop(self.image_allocator.get_mut());
            ManuallyDrop::drop(self.allocator.get_mut());
            self.raw.destroy_device(None);
        }
    }
}

unsafe extern "system" fn debug_callback(
    severity: vk::DebugUtilsMessageSeverityFlagsEXT,
    _kind: vk::DebugUtilsMessageTypeFlagsEXT,
    data: *const vk::DebugUtilsMessengerCallbackDataEXT<'_>,
    _userdata: *mut std::ffi::c_void,
) -> vk::Bool32 {
    if let Some(data) = data.as_ref() {
        if !data.p_message.is_null() {
            let message = CStr::from_ptr(data.p_message).to_string_lossy();
            // Validation must remain observable even before the application
            // installs its optional log callback or leaves logging disabled.
            eprintln!("[at1-vulkan-validation] {severity:?}: {message}");
        }
    }
    vk::FALSE
}

unsafe fn create_instance(
    desc: &At1VkInstanceDescriptor,
    api_limit: u32,
) -> Result<Arc<Instance>, String> {
    let entry = ash::Entry::load().map_err(|e| format!("Vulkan loader: {e}"))?;
    let loader_version = entry
        .try_enumerate_instance_version()
        .map_err(|e| format!("query Vulkan loader version: {e}"))?
        .unwrap_or(vk::API_VERSION_1_0);
    require_api_version(loader_version, "loader")?;
    let api_version = loader_version.min(api_limit);
    require_api_version(api_version, "application API")?;
    let available = entry
        .enumerate_instance_extension_properties(None)
        .map_err(|e| format!("enumerate Vulkan instance extensions: {e}"))?;
    let has = |name: &CStr| {
        available
            .iter()
            .any(|e| CStr::from_ptr(e.extension_name.as_ptr()) == name)
    };
    let gpu_profile = std::env::var_os("AT1_VK_GPU_PROFILE").is_some_and(|v| v == "1");
    let validation = desc.flags & At1VkInstanceFlag_Validation != 0
        || std::env::var_os("AT1_VK_VALIDATION").is_some_and(|v| v != "0");
    let debug_requested = validation || gpu_profile || desc.flags & At1VkInstanceFlag_Debug != 0;
    let mut enabled_extensions = Vec::new();
    for name in [
        ash::khr::surface::NAME,
        ash::khr::win32_surface::NAME,
        ash::khr::xlib_surface::NAME,
        ash::khr::xcb_surface::NAME,
        ash::khr::wayland_surface::NAME,
        ash::khr::surface_maintenance1::NAME,
        ash::ext::surface_maintenance1::NAME,
        ash::khr::get_surface_capabilities2::NAME,
    ] {
        if has(name) {
            enabled_extensions.push(name);
        }
    }
    if debug_requested && has(ash::ext::debug_utils::NAME) {
        enabled_extensions.push(ash::ext::debug_utils::NAME);
    }
    let layer = c"VK_LAYER_KHRONOS_validation";
    let layers = if validation {
        if !entry
            .enumerate_instance_layer_properties()
            .map_err(|e| e.to_string())?
            .iter()
            .any(|p| CStr::from_ptr(p.layer_name.as_ptr()) == layer)
        {
            return Err(
                "Vulkan validation requested but VK_LAYER_KHRONOS_validation is unavailable".into(),
            );
        }
        vec![layer.as_ptr()]
    } else {
        Vec::new()
    };
    let extension_ptrs: Vec<_> = enabled_extensions
        .iter()
        .map(|name| name.as_ptr())
        .collect();
    let app = vk::ApplicationInfo::default()
        .application_name(c"Ar tonelico Native Remaster")
        .engine_name(c"AT1 native Vulkan")
        .api_version(api_version);
    let mut debug_info = vk::DebugUtilsMessengerCreateInfoEXT::default()
        .message_severity(
            vk::DebugUtilsMessageSeverityFlagsEXT::WARNING
                | vk::DebugUtilsMessageSeverityFlagsEXT::ERROR,
        )
        .message_type(
            vk::DebugUtilsMessageTypeFlagsEXT::GENERAL
                | vk::DebugUtilsMessageTypeFlagsEXT::VALIDATION
                | vk::DebugUtilsMessageTypeFlagsEXT::PERFORMANCE,
        )
        .pfn_user_callback(Some(debug_callback));
    let mut info = vk::InstanceCreateInfo::default()
        .application_info(&app)
        .enabled_extension_names(&extension_ptrs)
        .enabled_layer_names(&layers);
    let debug_enabled = enabled_extensions.contains(&ash::ext::debug_utils::NAME);
    if debug_enabled {
        info = info.push(&mut debug_info);
    }
    trace_vulkan(format_args!("begin vkCreateInstance api={api_version:#x}"));
    let result = entry.create_instance(&info, None);
    trace_vulkan(format_args!(
        "end vkCreateInstance result={:?}",
        result.as_ref().map(|_| ())
    ));
    let raw = result.map_err(|e| format!("create Vulkan instance: {e}"))?;
    let surface_loader = ash::khr::surface::Instance::load(&entry, &raw);
    let debug = debug_enabled.then(|| ash::ext::debug_utils::Instance::load(&entry, &raw));
    let messenger = if let Some(debug) = &debug {
        match debug.create_debug_utils_messenger(&debug_info, None) {
            Ok(messenger) => messenger,
            Err(e) => {
                raw.destroy_instance(None);
                return Err(format!("create validation messenger: {e}"));
            }
        }
    } else {
        vk::DebugUtilsMessengerEXT::null()
    };
    Ok(Arc::new(Instance {
        entry,
        raw,
        api_version,
        surface_loader,
        enabled_extensions,
        debug,
        messenger,
        gpu_profile,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn at1VkCreateInstance(
    desc: *const At1VkInstanceDescriptor,
) -> At1VkInstance {
    let default = At1VkInstanceDescriptor::default();
    match create_instance(desc.as_ref().unwrap_or(&default), vk::API_VERSION_1_4) {
        Ok(instance) => arc_handle(instance),
        Err(e) => {
            eprintln!("[at1-vulkan] {e}");
            ptr::null_mut()
        }
    }
}

unsafe fn inspect_adapter(
    instance: &Arc<Instance>,
    physical: vk::PhysicalDevice,
    surface: Option<&Surface>,
) -> Result<Arc<Adapter>, String> {
    let properties = instance.raw.get_physical_device_properties(physical);
    require_api_version(properties.api_version, "device")?;
    let mut driver = vk::PhysicalDeviceDriverProperties::default();
    let mut v13props = vk::PhysicalDeviceVulkan13Properties::default();
    let mut properties2 = vk::PhysicalDeviceProperties2::default()
        .push(&mut driver)
        .push(&mut v13props);
    instance
        .raw
        .get_physical_device_properties2(physical, &mut properties2);
    let extensions = instance
        .raw
        .enumerate_device_extension_properties(physical)
        .map_err(|e| e.to_string())?;
    let has = |name: &CStr| {
        extensions
            .iter()
            .any(|e| CStr::from_ptr(e.extension_name.as_ptr()) == name)
    };
    let swapchain_enabled =
        has(ash::khr::swapchain::NAME) && instance.has_extension(ash::khr::surface::NAME);
    if surface.is_some() && !swapchain_enabled {
        return Err("VK_KHR_swapchain is required for this surface".into());
    }
    let mut v12 = vk::PhysicalDeviceVulkan12Features::default();
    let mut v13 = vk::PhysicalDeviceVulkan13Features::default();
    // maintenance5 is an optimization, available in core 1.4 or as a KHR
    // extension on 1.3. Never query/enable a Vulkan 1.4 feature struct on an
    // adapter that only implements the baseline.
    let api = properties.api_version.min(instance.api_version);
    let maintenance5_core = api >= vk::API_VERSION_1_4;
    let maintenance5_khr = !maintenance5_core && has(ash::khr::maintenance5::NAME);
    let mut maintenance5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default();
    let library_ext = has(ash::ext::graphics_pipeline_library::NAME)
        && has(ash::khr::pipeline_library::NAME);
    let mut library = vk::PhysicalDeviceGraphicsPipelineLibraryFeaturesEXT::default();
    let mut library_properties = vk::PhysicalDeviceGraphicsPipelineLibraryPropertiesEXT::default();
    if library_ext {
        let mut props = vk::PhysicalDeviceProperties2::default().push(&mut library_properties);
        instance.raw.get_physical_device_properties2(physical, &mut props);
    }
    let color_local_read = color_local_read(
        api,
        has(ash::khr::dynamic_rendering_local_read::NAME),
        has(ash::ext::rasterization_order_attachment_access::NAME),
    );
    let mut local_read = vk::PhysicalDeviceDynamicRenderingLocalReadFeaturesKHR::default();
    let mut raster_order = vk::PhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT::default();
    let mut interlock = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default();
    let mut maintenance = vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR::default();
    let interlock_ext = has(ash::ext::fragment_shader_interlock::NAME);
    let dynamic_color_ext = has(ash::ext::extended_dynamic_state3::NAME);
    let mut dynamic_color = vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT::default();
    let maintenance_khr = swapchain_enabled
        && has(ash::khr::swapchain_maintenance1::NAME)
        && instance.has_extension(ash::khr::surface_maintenance1::NAME)
        && instance.has_extension(ash::khr::get_surface_capabilities2::NAME);
    let maintenance_ext = swapchain_enabled
        && has(ash::ext::swapchain_maintenance1::NAME)
        && instance.has_extension(ash::ext::surface_maintenance1::NAME)
        && instance.has_extension(ash::khr::get_surface_capabilities2::NAME);
    let maintenance_supported = maintenance_khr || maintenance_ext;
    let mut features2 = vk::PhysicalDeviceFeatures2::default()
        .push(&mut v12)
        .push(&mut v13);
    if maintenance5_core || maintenance5_khr {
        features2 = features2.push(&mut maintenance5);
    }
    if library_ext {
        features2 = features2.push(&mut library);
    }
    if color_local_read.is_some() {
        features2 = features2.push(&mut local_read).push(&mut raster_order);
    }
    if interlock_ext {
        features2 = features2.push(&mut interlock);
    }
    if dynamic_color_ext {
        features2 = features2.push(&mut dynamic_color);
    }
    if maintenance_supported {
        features2 = features2.push(&mut maintenance);
    }
    instance
        .raw
        .get_physical_device_features2(physical, &mut features2);
    let base = features2.features;
    let dynamic_color_state = dynamic_color_ext
        && dynamic_color.extended_dynamic_state3_color_blend_enable != 0
        && dynamic_color.extended_dynamic_state3_color_blend_equation != 0
        && dynamic_color.extended_dynamic_state3_color_write_mask != 0;
    if v12.timeline_semaphore == vk::FALSE
        || v13.synchronization2 == vk::FALSE
        || v13.dynamic_rendering == vk::FALSE
        || v13.maintenance4 == vk::FALSE
    {
        return Err(
            "timelineSemaphore, synchronization2, dynamicRendering and maintenance4 must be supported".into(),
        );
    }
    if base.fragment_stores_and_atomics == vk::FALSE {
        return Err("fragment storage writes are required by native materials".into());
    }
    // These are the canonical render/storage planes used by the game. Other
    // formats are checked with their actual requested usages at creation.
    for (format, required) in [
        (
            vk::Format::R8G8B8A8_UNORM,
            vk::FormatFeatureFlags::SAMPLED_IMAGE
                | vk::FormatFeatureFlags::STORAGE_IMAGE
                | vk::FormatFeatureFlags::COLOR_ATTACHMENT
                | vk::FormatFeatureFlags::COLOR_ATTACHMENT_BLEND
                | vk::FormatFeatureFlags::TRANSFER_SRC
                | vk::FormatFeatureFlags::TRANSFER_DST,
        ),
        (
            vk::Format::R32_UINT,
            vk::FormatFeatureFlags::SAMPLED_IMAGE
                | vk::FormatFeatureFlags::STORAGE_IMAGE
                | vk::FormatFeatureFlags::COLOR_ATTACHMENT
                | vk::FormatFeatureFlags::TRANSFER_SRC
                | vk::FormatFeatureFlags::TRANSFER_DST,
        ),
        (
            vk::Format::D32_SFLOAT,
            vk::FormatFeatureFlags::SAMPLED_IMAGE
                | vk::FormatFeatureFlags::DEPTH_STENCIL_ATTACHMENT
                | vk::FormatFeatureFlags::TRANSFER_SRC
                | vk::FormatFeatureFlags::TRANSFER_DST,
        ),
    ] {
        if !instance
            .raw
            .get_physical_device_format_properties(physical, format)
            .optimal_tiling_features
            .contains(required)
        {
            return Err(format!(
                "required native format {format:?} lacks {required:?}"
            ));
        }
    }
    let queues = instance
        .raw
        .get_physical_device_queue_family_properties(physical);
    let queue_family = queues
        .iter()
        .enumerate()
        .find_map(|(i, q)| {
            if q.queue_count == 0
                || !q
                    .queue_flags
                    .contains(vk::QueueFlags::GRAPHICS | vk::QueueFlags::COMPUTE)
            {
                return None;
            }
            if let Some(surface) = surface {
                if !instance
                    .surface_loader
                    .get_physical_device_surface_support(physical, i as u32, surface.raw)
                    .unwrap_or(false)
                {
                    return None;
                }
            }
            Some(i as u32)
        })
        .ok_or("no graphics+compute queue can present to this surface")?;
    let timestamp_valid_bits = queues[queue_family as usize].timestamp_valid_bits;
    let color_local_read = color_local_read.filter(|_| {
        local_read.dynamic_rendering_local_read != 0
            && raster_order.rasterization_order_color_attachment_access != 0
    });
    let mut features = Vec::new();
    for (supported, name) in [
        (dynamic_color_state, At1VkFeatureName_DynamicColorState),
        (base.independent_blend != 0, At1VkFeatureName_IndependentBlend),
        (color_local_read.is_some(), At1VkFeatureName_OrderedColorAttachmentRead),
        (
            base.texture_compression_bc != 0,
            At1VkFeatureName_TextureCompressionBC,
        ),
        (
            base.dual_src_blend != 0,
            At1VkFeatureName_DualSourceBlending,
        ),
        (base.geometry_shader != 0, At1VkFeatureName_PrimitiveIndex),
        (
            base.draw_indirect_first_instance != 0,
            At1VkFeatureName_IndirectFirstInstance,
        ),
        (
            v12.draw_indirect_count != 0 && base.multi_draw_indirect != 0,
            At1VkFeatureName_MultiDrawIndirectCount,
        ),
    ] {
        if supported {
            features.push(name);
        }
    }
    let ordered_fragment_interlock = interlock.fragment_shader_pixel_interlock != 0
        && properties.limits.max_per_stage_descriptor_storage_images >= 2;
    Ok(Arc::new(Adapter {
        image_limits: Default::default(),
        instance: instance.clone(),
        raw: physical,
        properties,
        driver_id: driver.driver_id,
        memory_properties: instance.raw.get_physical_device_memory_properties(physical),
        queue_family,
        queue_count: queues[queue_family as usize].queue_count,
        timestamp_valid_bits,
        features,
        vk_features: base,
        ordered_fragment_interlock,
        color_local_read,
        dynamic_color_state,
        fast_pipeline_libraries: library.graphics_pipeline_library != 0
            && library_properties.graphics_pipeline_library_fast_linking != 0
            && optional_feature_override("AT1_VK_PIPELINE_LIBRARIES") != Some(false),
        swapchain_enabled,
        incremental_present: swapchain_enabled && has(ash::khr::incremental_present::NAME),
        swapchain_maintenance1: maintenance.swapchain_maintenance1 != 0,
        swapchain_maintenance1_khr: maintenance_khr,
        maintenance5: maintenance5.maintenance5 != 0,
        maintenance5_khr,
        max_buffer_size: v13props.max_buffer_size,
        driver_name: CStr::from_ptr(driver.driver_name.as_ptr())
            .to_string_lossy()
            .into_owned(),
        driver_info: CStr::from_ptr(driver.driver_info.as_ptr())
            .to_string_lossy()
            .into_owned(),
        subgroup_min: v13props.min_subgroup_size,
        subgroup_max: v13props.max_subgroup_size,
    }))
}

unsafe fn select_adapter(
    instance: &Arc<Instance>,
    desc: &At1VkDeviceDescriptor,
) -> Result<Arc<Adapter>, String> {
    let surface = (!desc.surface.is_null()).then(|| ref_handle::<Surface, _>(desc.surface));
    if surface.is_some_and(|s| !Arc::ptr_eq(&s.instance, instance)) {
        return Err("surface belongs to another Vulkan instance".into());
    }
    let physical = match instance.raw.enumerate_physical_devices() {
        Ok(v) => v,
        Err(e) => {
            eprintln!("[at1-vulkan] enumerate physical devices: {e}");
            return Err(format!("enumerate physical devices: {e}"));
        }
    };
    let mut candidates = Vec::new();
    for physical in physical {
        match inspect_adapter(&instance, physical, surface) {
            Ok(adapter)
                if desc.preference != At1VkDevicePreference_Software
                    || adapter.properties.device_type == vk::PhysicalDeviceType::CPU =>
            {
                candidates.push(adapter)
            }
            Ok(_) => (),
            Err(e) => eprintln!("[at1-vulkan] skipped adapter: {e}"),
        }
    }
    candidates.sort_by_key(|a| {
        match (
            desc.preference == At1VkDevicePreference_LowPower,
            a.properties.device_type,
        ) {
            (false, vk::PhysicalDeviceType::DISCRETE_GPU)
            | (true, vk::PhysicalDeviceType::INTEGRATED_GPU) => 0,
            (_, vk::PhysicalDeviceType::DISCRETE_GPU | vk::PhysicalDeviceType::INTEGRATED_GPU) => 1,
            (_, vk::PhysicalDeviceType::VIRTUAL_GPU) => 2,
            (_, vk::PhysicalDeviceType::CPU) => 4,
            _ => 3,
        }
    });
    let mut a = candidates
        .into_iter()
        .next()
        .ok_or("no compatible Vulkan physical device")?;
    {
        // No other owner has been handed this candidate yet.
        let capabilities = Arc::get_mut(&mut a).unwrap();
        let interlock = select_pixel_interlock(
            capabilities.ordered_fragment_interlock,
            capabilities.driver_id,
            cfg!(windows),
            optional_feature_override("AT1_VK_PIXEL_INTERLOCK"),
        );
        if capabilities.ordered_fragment_interlock && !interlock {
            eprintln!("[at1-vulkan] ordered pixel interlock disabled by driver/diagnostic policy; using ordinary native material passes");
        }
        capabilities.ordered_fragment_interlock = interlock;
        // The hardware A/B isolated interlock, not maintenance5.
        // Restore the normal negotiated shader path, with an independent
        // opt-out for future diagnostics.
        if optional_feature_override("AT1_VK_INLINE_SPIRV") == Some(false) {
            capabilities.maintenance5 = false;
        }
        if a.instance.gpu_profile {
            eprintln!(
                "[at1-vulkan] adapter={:?} driver={} {} api={}.{}.{}",
                CStr::from_ptr(a.properties.device_name.as_ptr()),
                a.driver_name,
                a.driver_info,
                vk::api_version_major(a.properties.api_version),
                vk::api_version_minor(a.properties.api_version),
                vk::api_version_patch(a.properties.api_version)
            );
        }
    }
    Ok(a)
}

unsafe fn open_device(
    adapter: Arc<Adapter>,
    desc: &At1VkDeviceDescriptor,
) -> Result<Arc<Device>, String> {
    let timing = queue_timing::requested();
    if timing && adapter.timestamp_valid_bits == 0 {
        return Err("AT1_VK_QUEUE_TIMING requires a timestamp-capable queue".into());
    }
    let detail = pass_timing::requested().filter(|_| {
        if adapter.timestamp_valid_bits == 0 {
            eprintln!("[at1-gpu-pass] disabled: queue has no timestamp bits");
            false
        } else { true }
    });
    let mut extensions = Vec::new();
    let ordered_color = adapter.color_local_read.is_some();
    if ordered_color {
        if adapter.color_local_read == Some(ColorLocalRead::Khr) {
            extensions.push(ash::khr::dynamic_rendering_local_read::NAME.as_ptr());
        }
        extensions.push(ash::ext::rasterization_order_attachment_access::NAME.as_ptr());
    }
    if adapter.fast_pipeline_libraries {
        extensions.push(ash::ext::graphics_pipeline_library::NAME.as_ptr());
        extensions.push(ash::khr::pipeline_library::NAME.as_ptr());
    }
    if adapter.swapchain_enabled {
        extensions.push(ash::khr::swapchain::NAME.as_ptr());
    }
    if adapter.incremental_present {
        extensions.push(ash::khr::incremental_present::NAME.as_ptr());
    }
    if adapter.swapchain_maintenance1 {
        extensions.push(if adapter.swapchain_maintenance1_khr {
            ash::khr::swapchain_maintenance1::NAME.as_ptr()
        } else {
            ash::ext::swapchain_maintenance1::NAME.as_ptr()
        });
    }
    if adapter.maintenance5 && adapter.maintenance5_khr {
        extensions.push(ash::khr::maintenance5::NAME.as_ptr());
    }
    if adapter.dynamic_color_state {
        extensions.push(ash::ext::extended_dynamic_state3::NAME.as_ptr());
    }
    if adapter.ordered_fragment_interlock {
        extensions.push(ash::ext::fragment_shader_interlock::NAME.as_ptr());
    }
    let priorities = [1.0, 1.0];
    let queue_count = if adapter.swapchain_enabled { adapter.queue_count.min(2) } else { 1 };
    let queues = [vk::DeviceQueueCreateInfo::default()
        .queue_family_index(adapter.queue_family)
        .queue_priorities(&priorities[..queue_count as usize])];
    let supported = adapter.vk_features;
    let vk_features = vk::PhysicalDeviceFeatures::default()
        .pipeline_statistics_query(supported.pipeline_statistics_query != 0 &&
            crate::pass_timing::requested().is_some() &&
            std::env::var_os("AT1_VK_PASS_INVOCATIONS").is_some_and(|v| v == "1"))
        .independent_blend(supported.independent_blend != 0)
        .geometry_shader(supported.geometry_shader != 0)
        .dual_src_blend(supported.dual_src_blend != 0)
        .multi_draw_indirect(supported.multi_draw_indirect != 0)
        .draw_indirect_first_instance(supported.draw_indirect_first_instance != 0)
        .sampler_anisotropy(supported.sampler_anisotropy != 0)
        .texture_compression_bc(supported.texture_compression_bc != 0)
        .fragment_stores_and_atomics(true)
        .vertex_pipeline_stores_and_atomics(supported.vertex_pipeline_stores_and_atomics != 0)
        .shader_storage_image_extended_formats(
            supported.shader_storage_image_extended_formats != 0,
        );
    let mut v12 = vk::PhysicalDeviceVulkan12Features::default()
        .timeline_semaphore(true)
        .draw_indirect_count(adapter.has_feature(At1VkFeatureName_MultiDrawIndirectCount));
    let mut v13 = vk::PhysicalDeviceVulkan13Features::default()
        .synchronization2(true)
        .dynamic_rendering(true)
        .maintenance4(true);
    let mut maintenance5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default().maintenance5(true);
    let mut interlock = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default()
        .fragment_shader_pixel_interlock(true);
    let mut maintenance =
        vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR::default().swapchain_maintenance1(true);
    let mut dynamic_color = vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT::default()
        .extended_dynamic_state3_color_blend_enable(true)
        .extended_dynamic_state3_color_blend_equation(true)
        .extended_dynamic_state3_color_write_mask(true);
    let mut library = vk::PhysicalDeviceGraphicsPipelineLibraryFeaturesEXT::default()
        .graphics_pipeline_library(true);
    let mut local_read = vk::PhysicalDeviceDynamicRenderingLocalReadFeaturesKHR::default()
        .dynamic_rendering_local_read(true);
    let mut raster_order = vk::PhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT::default()
        .rasterization_order_color_attachment_access(true);
    let mut info = vk::DeviceCreateInfo::default()
        .queue_create_infos(&queues)
        .enabled_extension_names(&extensions)
        .enabled_features(&vk_features)
        .push(&mut v12)
        .push(&mut v13);
    if ordered_color {
        info = info.push(&mut local_read).push(&mut raster_order);
    }
    if adapter.fast_pipeline_libraries {
        info = info.push(&mut library);
    }
    if adapter.dynamic_color_state {
        info = info.push(&mut dynamic_color);
    }
    if adapter.maintenance5 {
        info = info.push(&mut maintenance5);
    }
    if adapter.ordered_fragment_interlock {
        info = info.push(&mut interlock);
    }
    if adapter.swapchain_maintenance1 {
        info = info.push(&mut maintenance);
    }
    trace_vulkan(format_args!(
        "begin vkCreateDevice driver={:?} maintenance5={} swapchainMaintenance1={} interlock={}",
        adapter.driver_id,
        adapter.maintenance5,
        adapter.swapchain_maintenance1,
        adapter.ordered_fragment_interlock
    ));
    let result = adapter.instance.raw.create_device(adapter.raw, &info, None);
    trace_vulkan(format_args!(
        "end vkCreateDevice result={:?}",
        result.as_ref().map(|_| ())
    ));
    let raw = result.map_err(|e| format!("vkCreateDevice: {e}"))?;
    let mut timeline_type = vk::SemaphoreTypeCreateInfo::default()
        .semaphore_type(vk::SemaphoreType::TIMELINE)
        .initial_value(0);
    let timeline = match raw.create_semaphore(
        &vk::SemaphoreCreateInfo::default().push(&mut timeline_type),
        None,
    ) {
        Ok(value) => value,
        Err(e) => {
            raw.destroy_device(None);
            return Err(format!("create submission timeline: {e}"));
        }
    };
    const MIB: u64 = 1024 * 1024;
    // No implicit 256 MiB first block on the first frame (#244). Separate host
    // and device ranges grow only when needed; oversized resources dedicate.
    let allocator = match Allocator::new(&AllocatorCreateDesc {
        instance: adapter.instance.raw.clone(),
        device: raw.clone(),
        physical_device: adapter.raw,
        debug_settings: Default::default(),
        buffer_device_address: false,
        allocation_sizes: AllocationSizes::new(16 * MIB, 4 * MIB)
            .with_max_device_memblock_size(64 * MIB)
            .with_max_host_memblock_size(16 * MIB),
    }) {
        Ok(allocator) => allocator,
        Err(e) => {
            raw.destroy_semaphore(timeline, None);
            raw.destroy_device(None);
            return Err(format!("create Vulkan allocator: {e}"));
        }
    };
    // Linear buffers and optimal images have independent suballocation pools.
    // Keeping their VkDeviceMemory objects separate avoids mixed-granularity
    // fragmentation and makes transfer source/destination ownership explicit.
    // Image blocks are still pooled and grow lazily; they are not per-image
    // dedicated allocations or an unconditional large startup reservation.
    let image_allocator = match Allocator::new(&AllocatorCreateDesc {
        instance: adapter.instance.raw.clone(),
        device: raw.clone(),
        physical_device: adapter.raw,
        debug_settings: Default::default(),
        buffer_device_address: false,
        allocation_sizes: AllocationSizes::new(32 * MIB, 4 * MIB)
            .with_max_device_memblock_size(64 * MIB)
            .with_max_host_memblock_size(16 * MIB),
    }) {
        Ok(allocator) => allocator,
        Err(e) => {
            drop(allocator);
            raw.destroy_semaphore(timeline, None);
            raw.destroy_device(None);
            return Err(format!("create Vulkan image allocator: {e}"));
        }
    };
    let graphics_queue = Arc::new(Mutex::new(raw.get_device_queue(adapter.queue_family, 0)));
    let present_queue = if queue_count > 1 {
        Arc::new(Mutex::new(raw.get_device_queue(adapter.queue_family, 1)))
    } else {
        graphics_queue.clone()
    };
    let debug = adapter
        .instance
        .debug
        .as_ref()
        .map(|_| ash::ext::debug_utils::Device::load(&adapter.instance.raw, &raw));
    let dynamic_color = adapter
        .dynamic_color_state
        .then(|| ash::ext::extended_dynamic_state3::Device::load(&adapter.instance.raw, &raw));
    Ok(Arc::new(Device {
        raw: Arc::new(raw),
        graphics_queue,
        present_queue,
        timeline,
        encoder_pool: Default::default(),
        observed: Default::default(),
        committed: Default::default(),
        completed: Default::default(),
        state: Default::default(),
        submission: Mutex::new(commands::SubmitState::new(timing, detail.is_some())),
        pass_timing: detail,
        uploads: Mutex::new(commands::UploadBatch::default()),
        allocator: Mutex::new(ManuallyDrop::new(allocator)),
        image_allocator: Mutex::new(ManuallyDrop::new(image_allocator)),
        description: format!(
            "{} {} (Vulkan {}.{}; maintenance5={}; swapchainMaintenance1={}; pixelInterlock={})",
            adapter.driver_name,
            adapter.driver_info,
            vk::api_version_major(
                adapter
                    .properties
                    .api_version
                    .min(adapter.instance.api_version)
            ),
            vk::api_version_minor(
                adapter
                    .properties
                    .api_version
                    .min(adapter.instance.api_version)
            ),
            adapter.maintenance5,
            adapter.swapchain_maintenance1,
            adapter.ordered_fragment_interlock,
        ),
        vk_features,
        ordered_fragment_interlock: adapter.ordered_fragment_interlock,
        dynamic_color,
        swapchain_enabled: adapter.swapchain_enabled,
        swapchain_maintenance1: adapter.swapchain_maintenance1,
        swapchain_maintenance1_khr: adapter.swapchain_maintenance1_khr,
        maintenance5: adapter.maintenance5,
        pipeline_cache: Mutex::new(None),
        counters: Default::default(),
        debug,
        adapter,
        error_callback: desc.uncapturedErrorCallbackInfo,
        lost_callback: desc.deviceLostCallbackInfo,
        lost: AtomicBool::new(false),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn at1VkCreateDevice(
    instance: At1VkInstance,
    desc: *const At1VkDeviceDescriptor,
) -> At1VkDevice {
    if instance.is_null() {
        return ptr::null_mut();
    }
    let instance = clone_handle::<Instance, _>(instance);
    let default = At1VkDeviceDescriptor::default();
    let desc = desc.as_ref().unwrap_or(&default);
    let result = select_adapter(&instance, desc).and_then(|adapter| open_device(adapter, desc));
    match result {
        Ok(device) => arc_handle(device),
        Err(e) => {
            eprintln!("[at1-vulkan] creating device: {e}");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceHasOrderedFragmentInterlock(
    device: At1VkDevice,
) -> At1VkBool {
    (!device.is_null() && ref_handle::<Device, _>(device).ordered_fragment_interlock) as At1VkBool
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceGetInfo(
    device: At1VkDevice,
    out: *mut At1VkDeviceInfo,
) -> At1VkStatus {
    if device.is_null() || out.is_null() {
        return At1VkStatus_Error;
    }
    let device = ref_handle::<Device, _>(device);
    let a = &device.adapter;
    let name = CStr::from_ptr(a.properties.device_name.as_ptr()).to_bytes();
    *out = At1VkDeviceInfo {
        device: At1VkStringView {
            data: name.as_ptr().cast(),
            length: name.len(),
        },
        description: message_view(&device.description),
        deviceType: match a.properties.device_type {
            vk::PhysicalDeviceType::DISCRETE_GPU => At1VkDeviceType_DiscreteGPU,
            vk::PhysicalDeviceType::INTEGRATED_GPU => At1VkDeviceType_IntegratedGPU,
            vk::PhysicalDeviceType::CPU => At1VkDeviceType_CPU,
            _ => At1VkDeviceType_Unknown,
        },
        vendorID: a.properties.vendor_id,
        deviceID: a.properties.device_id,
        apiVersion: a.properties.api_version.min(a.instance.api_version),
    };
    At1VkStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceHasFeature(h: At1VkDevice, f: u32) -> At1VkBool {
    (!h.is_null() && ref_handle::<Device, _>(h).has_feature(f)) as At1VkBool
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceGetLimits(
    h: At1VkDevice,
    out: *mut At1VkLimits,
) -> At1VkStatus {
    if h.is_null() || out.is_null() {
        return At1VkStatus_Error;
    }
    let adapter = &ref_handle::<Device, _>(h).adapter;
    let l = &adapter.properties.limits;
    *out = At1VkLimits {
        nonCoherentAtomSize: l.non_coherent_atom_size,
        maxTextureDimension2D: l.max_image_dimension2_d,
        maxDynamicStorageBuffersPerPipelineLayout: l.max_descriptor_set_storage_buffers_dynamic,
        maxStorageBuffersPerShaderStage: l.max_per_stage_descriptor_storage_buffers,
        maxStorageBufferBindingSize: u64::from(l.max_storage_buffer_range),
        minUniformBufferOffsetAlignment: l.min_uniform_buffer_offset_alignment as u32,
        minStorageBufferOffsetAlignment: l.min_storage_buffer_offset_alignment as u32,
        maxBufferSize: adapter.max_buffer_size,
    };
    At1VkStatus_Success
}

#[no_mangle]
pub unsafe extern "C" fn at1VkFinishQueueTiming(h: At1VkDevice) {
    if !h.is_null() && queue_timing::requested() {
        let device = clone_handle::<Device, _>(h);
        commands::drain(&device);
        commands::finish_timing(&device);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceRelease(h: At1VkDevice) {
    if !h.is_null() {
        let device = clone_handle::<Device, _>(h);
        commands::drain(&device);
        commands::finish_timing(&device);
        release::<Device, _>(h);
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkInstanceRelease(h: At1VkInstance) {
    release::<Instance, _>(h)
}

#[no_mangle]
pub unsafe extern "C" fn at1VkGetResourceCounts(
    device: At1VkDevice,
    out: *mut At1VkResourceCounts,
) {
    if device.is_null() || out.is_null() {
        return;
    }
    let c = &ref_handle::<Device, _>(device).counters;
    *out = At1VkResourceCounts {
        buffers: c.buffers.load(Ordering::Relaxed),
        textures: c.textures.load(Ordering::Relaxed),
        textureViews: c.texture_views.load(Ordering::Relaxed),
        descriptorSets: c.descriptor_sets.load(Ordering::Relaxed),
        descriptorSetLayouts: c.descriptor_set_layouts.load(Ordering::Relaxed),
        renderPipelines: c.render_pipelines.load(Ordering::Relaxed),
        computePipelines: c.compute_pipelines.load(Ordering::Relaxed),
        pipelineLayouts: c.pipeline_layouts.load(Ordering::Relaxed),
        shaderModules: c.shader_modules.load(Ordering::Relaxed),
        encoders: c.encoders.load(Ordering::Relaxed),
    };
}

static LOG: Mutex<(At1VkLogCallback, usize)> = Mutex::new((None, 0));
struct VulkanLogger;
static VK_LOGGER: VulkanLogger = VulkanLogger;
impl log::Log for VulkanLogger {
    fn enabled(&self, metadata: &log::Metadata<'_>) -> bool {
        metadata.level() <= log::max_level()
    }
    fn log(&self, record: &log::Record<'_>) {
        if !self.enabled(record.metadata()) {
            return;
        }
        let (callback, userdata) = *LOG.lock();
        let message = format!("{}: {}", record.target(), record.args());
        let level = match record.level() {
            log::Level::Error => At1VkLogLevel_Error,
            log::Level::Warn => At1VkLogLevel_Warn,
            log::Level::Info => At1VkLogLevel_Info,
            log::Level::Debug => At1VkLogLevel_Debug,
            log::Level::Trace => At1VkLogLevel_Trace,
        };
        if let Some(callback) = callback {
            unsafe {
                callback(
                    level,
                    message_view(&message),
                    userdata as *mut std::ffi::c_void,
                );
            }
        } else {
            eprintln!("[at1-vulkan] {message}");
        }
    }
    fn flush(&self) {}
}
#[no_mangle]
pub extern "C" fn at1VkSetLogCallback(
    callback: At1VkLogCallback,
    userdata: *mut std::ffi::c_void,
) {
    *LOG.lock() = (callback, userdata as usize);
    let _ = log::set_logger(&VK_LOGGER);
}
#[no_mangle]
pub extern "C" fn at1VkSetLogLevel(level: u32) {
    let _ = log::set_logger(&VK_LOGGER);
    log::set_max_level(match level {
        At1VkLogLevel_Off => log::LevelFilter::Off,
        At1VkLogLevel_Error => log::LevelFilter::Error,
        At1VkLogLevel_Warn => log::LevelFilter::Warn,
        At1VkLogLevel_Info => log::LevelFilter::Info,
        At1VkLogLevel_Debug => log::LevelFilter::Debug,
        _ => log::LevelFilter::Trace,
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn require_vulkan_13_and_accept_newer_core_versions() {
        for owner in ["loader", "device"] {
            assert!(require_api_version(vk::make_api_version(1, 1, 4, 0), owner).is_err());
            assert!(require_api_version(vk::API_VERSION_1_2, owner).is_err());
            assert!(require_api_version(vk::make_api_version(0, 1, 2, 4095), owner).is_err());
            assert!(require_api_version(vk::API_VERSION_1_3, owner).is_ok());
            assert!(require_api_version(vk::make_api_version(0, 1, 3, 1), owner).is_ok());
            assert!(require_api_version(vk::API_VERSION_1_4, owner).is_ok());
            assert!(require_api_version(vk::make_api_version(0, 1, 4, 352), owner).is_ok());
            assert!(require_api_version(vk::make_api_version(0, 1, 5, 0), owner).is_ok());
        }
    }

    #[test]
    fn ordered_color_local_read_accepts_core_without_khr_extension() {
        let v13 = vk::API_VERSION_1_3;
        let v14 = vk::API_VERSION_1_4;
        assert_eq!(color_local_read(v14, false, true), Some(ColorLocalRead::Core));
        assert_eq!(color_local_read(v14, true, true), Some(ColorLocalRead::Core));
        assert_eq!(color_local_read(v13, true, true), Some(ColorLocalRead::Khr));
        assert_eq!(color_local_read(v13, false, true), None);
        assert_eq!(color_local_read(v14, true, false), None);
        assert_eq!(color_local_read(v13, true, false), None);
    }

    #[test]
    fn pixel_interlock_policy_respects_platform_capability_and_override() {
        let amd = vk::DriverId::AMD_PROPRIETARY;
        let mesa = vk::DriverId::MESA_LLVMPIPE;
        assert!(!select_pixel_interlock(true, amd, true, None));
        assert!(select_pixel_interlock(true, amd, true, Some(true)));
        assert!(select_pixel_interlock(true, amd, false, None));
        assert!(select_pixel_interlock(true, mesa, true, None));
        assert!(!select_pixel_interlock(true, mesa, false, Some(false)));
        assert!(!select_pixel_interlock(false, amd, true, Some(true)));
        assert!(!select_pixel_interlock(false, mesa, false, None));
    }

    extern "C" {
        fn at1VkBeginEncoding(
            device: At1VkDevice) -> At1VkEncoder;
        fn at1VkBeginDeferredEncoding(device: At1VkDevice) -> At1VkEncoder;
        fn at1VkEncoderSealPendingUploads(encoder: At1VkEncoder) -> At1VkBool;
        fn at1VkEncoderDispatch(encoder: At1VkEncoder, dispatch: *const At1VkComputeDispatch,
                                 count: usize, uses: *const At1VkComputeUse, use_count: usize);
        fn at1VkEncoderBeginRenderPass(
            encoder: At1VkEncoder,
            desc: *const At1VkRenderPassDescriptor,
        ) -> At1VkRenderPass;
        fn at1VkRenderPassSetPipeline(pass: At1VkRenderPass, pipeline: At1VkRenderPipeline);
        fn at1VkRenderPassDraw(
            pass: At1VkRenderPass,
            vertex_count: u32,
            instance_count: u32,
            first_vertex: u32,
            first_instance: u32,
        );
        fn at1VkRenderPassEnd(pass: At1VkRenderPass);

        fn at1VkEncoderClearBuffer(encoder: At1VkEncoder, buffer: At1VkBuffer, offset: u64, size: u64);
        fn at1VkEncoderCopyBufferToBuffer(
            encoder: At1VkEncoder,
            source: At1VkBuffer,
            source_offset: u64,
            destination: At1VkBuffer,
            destination_offset: u64,
            size: u64,
        );
        fn at1VkEncoderCopyTextureToBuffer(
            encoder: At1VkEncoder,
            source: *const At1VkTexelCopyTextureInfo,
            destination: *const At1VkTexelCopyBufferInfo,
            size: *const At1VkExtent3D,
        );
        fn at1VkEncoderFinish(
            encoder: At1VkEncoder) -> At1VkCommandBuffer;
        fn at1VkEncoderRelease(encoder: At1VkEncoder);
        fn at1VkCommandBufferRelease(command: At1VkCommandBuffer);
        fn at1VkSubmit(
            queue: At1VkDevice,
            count: usize,
            commands: *const At1VkCommandBuffer,
        ) -> At1VkSubmissionIndex;
        fn at1VkDevicePoll(
            device: At1VkDevice,
            wait: At1VkBool,
            index: *const At1VkSubmissionIndex,
        ) -> At1VkBool;
    }

    unsafe extern "system" fn count_validation_errors(
        severity: vk::DebugUtilsMessageSeverityFlagsEXT,
        _: vk::DebugUtilsMessageTypeFlagsEXT,
        data: *const vk::DebugUtilsMessengerCallbackDataEXT<'_>,
        userdata: *mut std::ffi::c_void,
    ) -> vk::Bool32 {
        if severity.contains(vk::DebugUtilsMessageSeverityFlagsEXT::ERROR) {
            (&*userdata.cast::<AtomicUsize>()).fetch_add(1, Ordering::Relaxed);
            if let Some(data) = data.as_ref() {
                if !data.p_message.is_null() {
                    eprintln!(
                        "[baseline-validation] {}",
                        CStr::from_ptr(data.p_message).to_string_lossy()
                    );
                }
            }
        }
        vk::FALSE
    }

    unsafe extern "C" fn count_expected_capability_error(
        _: At1VkDevice,
        kind: At1VkErrorType,
        message: At1VkStringView,
        userdata: *mut std::ffi::c_void,
    ) {
        let message = str_view(message);
        let expected = kind == At1VkErrorType_Validation && message.contains("independentBlend");
        (&*userdata.cast::<AtomicUsize>())
            .fetch_add(if expected { 1 } else { 1000 }, Ordering::Relaxed);
        if !expected {
            eprintln!("[baseline-unexpected-error] {message}");
        }
    }

    unsafe fn test_readback(device: At1VkDevice, buffer: At1VkBuffer, bytes: usize) -> Vec<u8> {
        let index = ref_handle::<Device,_>(device).state.lock().last;
        assert_ne!(index, 0);
        assert_ne!(at1VkDevicePoll(device, 1, &index), 0);
        assert_ne!(at1VkBufferInvalidate(buffer, 0, bytes as u64), 0);
        let data = at1VkBufferHostPointer(buffer).cast::<u8>();
        assert!(!data.is_null());
        std::slice::from_raw_parts(data, bytes).to_vec()
    }

    unsafe fn submit_test_encoder(device: At1VkDevice, encoder: At1VkEncoder) {
        let command = at1VkEncoderFinish(encoder);
        assert!(!command.is_null());
        let queue = device;
        assert_ne!(at1VkSubmit(queue, 1, &command), 0);
        at1VkCommandBufferRelease(command);
        at1VkEncoderRelease(encoder);

    }

    // The visual packet crosses a real thread boundary. Keep its native recorder
    // behind the FIFO reference render until that render has finished. Release
    // the last public pipeline, descriptors and operands before letting it run.
    unsafe fn compare_recorders(
        device: At1VkDevice,
        bytes: usize,
        record: impl Fn(At1VkEncoder) -> At1VkBuffer,
        release_inputs: impl FnOnce(),
    ) -> Vec<u8> {
        let cancelled = at1VkBeginDeferredEncoding(device);
        assert!(!cancelled.is_null());
        let unused = record(cancelled);
        assert_eq!(at1VkEncoderSealPendingUploads(cancelled), 1);
        at1VkBufferRelease(unused);
        at1VkEncoderRelease(cancelled);

        let visual = at1VkBeginDeferredEncoding(device);
        assert!(!visual.is_null());
        let visual_readback = record(visual);
        assert_eq!(at1VkEncoderSealPendingUploads(visual), 1);
        let device_address = device as usize;
        let encoder_address = visual as usize;
        let (resume, ready) = std::sync::mpsc::channel();
        let worker = std::thread::spawn(move || {
            ready.recv_timeout(std::time::Duration::from_secs(10)).unwrap();
            submit_test_encoder(device_address as At1VkDevice, encoder_address as At1VkEncoder);
        });

        let fifo = at1VkBeginEncoding(device);
        assert!(!fifo.is_null());
        let fifo_readback = record(fifo);
        release_inputs();
        submit_test_encoder(device, fifo);
        let reference = test_readback(device, fifo_readback, bytes);
        at1VkBufferRelease(fifo_readback);
        resume.send(()).unwrap();
        worker.join().unwrap();
        let actual = test_readback(device, visual_readback, bytes);
        at1VkBufferRelease(visual_readback);
        assert_eq!(actual, reference);
        actual
    }

    unsafe fn compute_readback(
        device: At1VkDevice,
        pipeline: At1VkComputePipeline,
        layout: At1VkDescriptorSetLayout,
        bytes: usize,
    ) -> Vec<u8> {
        compare_recorders(device, bytes, |encoder| {
            let output = at1VkDeviceCreateBuffer(
                device,
                &At1VkBufferDescriptor {
                    size: bytes as u64,
                    usage: At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst,
                    ..Default::default()
                },
            );
            let readback = at1VkDeviceCreateBuffer(
                device,
                &At1VkBufferDescriptor {
                    size: bytes as u64,
                    usage: At1VkBufferUsage_CopyDst,
                    memory: At1VkMemory_Readback,
                    ..Default::default()
                },
            );
            assert!(!output.is_null() && !readback.is_null());
            let entry = At1VkDescriptorSetEntry {
                buffer: output,
                size: bytes as u64,
                ..Default::default()
            };
            let group = at1VkDeviceCreateDescriptorSet(
                device,
                &At1VkDescriptorSetDescriptor {
                    layout,
                    entryCount: 1,
                    entries: &entry,
                    ..Default::default()
                },
            );
            assert!(!group.is_null());
            at1VkEncoderClearBuffer(encoder, output, 0, bytes as u64);
            let mut dispatch = At1VkComputeDispatch { pipeline, workgroups: [1, 1, 1], ..Default::default() };
            dispatch.sets[0].set = group;
            let output_use = At1VkComputeUse { buffer: output, writable: 1, ..Default::default() };
            at1VkEncoderDispatch(encoder, &dispatch, 1, &output_use, 1);
            at1VkEncoderCopyBufferToBuffer(encoder, output, 0, readback, 0, bytes as u64);
            at1VkDescriptorSetRelease(group);
            at1VkBufferRelease(output);
            readback
        }, || at1VkComputePipelineRelease(pipeline))
    }

    unsafe fn storage_pipeline_layout(device: At1VkDevice) -> (At1VkPipelineLayout, At1VkDescriptorSetLayout) {
        let entry = At1VkDescriptorSetLayoutEntry {
            binding: 0, visibility: At1VkShaderStage_Compute,
            type_: At1VkDescriptor_StorageBuffer, ..Default::default()
        };
        let group = at1VkDeviceCreateDescriptorSetLayout(device, &At1VkDescriptorSetLayoutDescriptor {
            entryCount: 1, entries: &entry, ..Default::default()
        });
        assert!(!group.is_null());
        let layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor {
            descriptorSetLayoutCount: 1, descriptorSetLayouts: &group, ..Default::default()
        });
        assert!(!layout.is_null());
        (layout, group)
    }

    unsafe fn baseline_shader_outputs(device: At1VkDevice) {
        let shader = at1VkLoadShaderProgram(device, At1VkShaderProgram_FixtureBaseline);
        assert!(!shader.is_null());
        let (compute_layout, compute_group_layout) = storage_pipeline_layout(device);
        let graphics_layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor::default());
        assert!(!graphics_layout.is_null());
        let mut compute = Vec::new();
        // Include repeated prepared stages and a different profile. Results
        // must survive releasing every public shader module.
        for value in [7u32, 31u32, 7u32] {
            let pipeline = at1VkDeviceCreateComputePipeline(
                device,
                &At1VkComputePipelineDescriptor {
                    layout: compute_layout,
                    compute: At1VkComputeState {
                        module: shader,
                        entryPoint: message_view(if value == 7 { "cs7" } else { "cs31" }),
                        ..Default::default()
                    },
                    ..Default::default()
                },
            );
            assert!(!pipeline.is_null());
            compute.push((pipeline, value));
        }
        let color = At1VkColorTargetState {
            format: At1VkTextureFormat_RGBA8Unorm,
            writeMask: At1VkColorWriteMask_All,
            ..Default::default()
        };
        let fragment = At1VkFragmentState {
            module: shader,
            entryPoint: message_view("fs"),
            targetCount: 1,
            targets: &color,
            ..Default::default()
        };
        let graphics_desc = At1VkRenderPipelineDescriptor {
            layout: graphics_layout,
            vertex: At1VkVertexState {
                module: shader,
                entryPoint: message_view("vs"),
                ..Default::default()
            },
            fragment: &fragment,
            ..Default::default()
        };
        let graphics = at1VkDeviceCreateRenderPipeline(device, &graphics_desc);
        assert!(!graphics.is_null());
        let mut targets = [color, color];
        let mrt_fragment = At1VkFragmentState {
            targetCount: targets.len(),
            targets: targets.as_ptr(),
            ..fragment
        };
        let mrt_desc = At1VkRenderPipelineDescriptor {
            fragment: &mrt_fragment,
            ..graphics_desc
        };
        // independentBlend is disabled on this real VkDevice. Identical MRT
        // states are valid; differing write masks must fail before Vulkan.
        let identical = at1VkDeviceCreateRenderPipeline(device, &mrt_desc);
        assert!(!identical.is_null());
        at1VkRenderPipelineRelease(identical);
        targets[1].writeMask = At1VkColorWriteMask_Red;
        let different_fragment = At1VkFragmentState {
            targets: targets.as_ptr(),
            ..mrt_fragment
        };
        let different_desc = At1VkRenderPipelineDescriptor {
            fragment: &different_fragment,
            ..graphics_desc
        };
        assert!(at1VkDeviceCreateRenderPipeline(device, &different_desc).is_null());
        // A real native raster material must retain its compiled color mask
        // when this device does not enable dynamic color state.
        let native_layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor {
            pushConstantBytes: AT1_VK_RASTER_PARAMETER_WORDS * 4,
            ..Default::default()
        });
        assert!(!native_layout.is_null());
        let fixed_color = At1VkColorTargetState { writeMask: At1VkColorWriteMask_Red, ..color };
        let fixed_fragment = At1VkFragmentState { targets: &fixed_color, ..fragment };
        let fixed_program = at1VkDeviceCreateRenderPipeline(device, &At1VkRenderPipelineDescriptor {
            layout: native_layout,
            fragment: &fixed_fragment,
            nativeRaster: 1,
            ..graphics_desc
        });
        assert!(!fixed_program.is_null());
        let fixed_material = at1VkCreateRasterMaterial(fixed_program, &At1VkRasterMaterialState {
            depthCompare: At1VkCompareFunction_Always,
            colorCount: 1,
            colors: &fixed_color,
            ..Default::default()
        });
        assert!(!fixed_material.is_null());
        at1VkRenderPipelineRelease(fixed_program);
        at1VkPipelineLayoutRelease(native_layout);
        at1VkPipelineLayoutRelease(compute_layout);
        at1VkPipelineLayoutRelease(graphics_layout);
        at1VkShaderModuleRelease(shader);
        for (pipeline, expected) in compute {
            assert_eq!(
                u32::from_ne_bytes(compute_readback(device, pipeline, compute_group_layout, 4).try_into().unwrap()),
                expected
            );
        }
        at1VkDescriptorSetLayoutRelease(compute_group_layout);
        let size = At1VkExtent3D {
            width: 2,
            height: 2,
            depthOrArrayLayers: 1,
        };
        let render_pixels = |pipeline, clear| compare_recorders(device, 16, |encoder| {
            let texture = at1VkDeviceCreateTexture(
                device,
                &At1VkTextureDescriptor {
                    size,
                    format: At1VkTextureFormat_RGBA8Unorm,
                    mipLevelCount: 1,
                    usage: At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc,
                    ..Default::default()
                },
            );
            assert!(!texture.is_null());
            let readback = at1VkDeviceCreateBuffer(
                device,
                &At1VkBufferDescriptor {
                    size: 16,
                    usage: At1VkBufferUsage_CopyDst,
                    memory: At1VkMemory_Readback,
                    ..Default::default()
                },
            );
            assert!(!readback.is_null());
            let attachment = At1VkRenderPassColorAttachment {
                view: texture,
                loadOp: At1VkLoadOp_Clear,
                storeOp: At1VkStoreOp_Store,
                clearValue: clear,
                ..Default::default()
            };
            let pass = at1VkEncoderBeginRenderPass(
                encoder,
                &At1VkRenderPassDescriptor {
                    colorAttachmentCount: 1,
                    colorAttachments: &attachment,
                    ..Default::default()
                },
            );
            assert!(!encoder.is_null() && !pass.is_null());
            at1VkRenderPassSetPipeline(pass, pipeline);
            at1VkRenderPassDraw(pass, 3, 1, 0, 0);
            at1VkRenderPassEnd(pass);
            at1VkEncoderCopyTextureToBuffer(
                encoder,
                &At1VkTexelCopyTextureInfo {
                    texture,
                    ..Default::default()
                },
                &At1VkTexelCopyBufferInfo {
                    buffer: readback,
                    layout: At1VkTexelCopyBufferLayout {
                        bytesPerRow: 8,
                        rowsPerImage: 2,
                        ..Default::default()
                    },
                },
                &size,
            );
            at1VkTextureRelease(texture);
            readback
        }, || at1VkRenderPipelineRelease(pipeline));
        let pixels = render_pixels(graphics, At1VkColor::default());
        for row in [0, 8] {
            assert_eq!(&pixels[row..row + 8], &[255, 0, 0, 255, 255, 0, 0, 255]);
        }
        let pixels = render_pixels(fixed_material, At1VkColor { r: 0.125, g: 0.25, b: 0.5, a: 0.75 });
        for row in [0, 8] {
            assert_eq!(&pixels[row..row + 8], &[255, 64, 128, 191, 255, 64, 128, 191],
                "the native material must preserve the compiled red-only color mask");
        }
    }

    unsafe fn shared_storage_and_local_layout_readback(device: At1VkDevice) {
        let shader = at1VkLoadShaderProgram(device, At1VkShaderProgram_FixtureSharedLayout);
        assert!(!shader.is_null());
        let (layout, group_layout) = storage_pipeline_layout(device);
        let pipeline = at1VkDeviceCreateComputePipeline(
            device,
            &At1VkComputePipelineDescriptor {
                layout,
                compute: At1VkComputeState {
                    module: shader,
                    entryPoint: message_view("cs"),
                    ..Default::default()
                },
                ..Default::default()
            },
        );
        assert!(!pipeline.is_null());
        at1VkPipelineLayoutRelease(layout);
        at1VkShaderModuleRelease(shader);
        let bytes = compute_readback(device, pipeline, group_layout, 48);
        at1VkDescriptorSetLayoutRelease(group_layout);
        let words: Vec<_> = bytes
            .chunks_exact(4)
            .map(|word| u32::from_ne_bytes(word.try_into().unwrap()))
            .collect();
        assert_eq!(
            &words[..6],
            &[11, 13, 17, 24, 23, 29],
            "array stride remains eight bytes"
        );
        assert_eq!(
            &words[6..10],
            &[
                2.0f32.to_bits(),
                3.0f32.to_bits(),
                5.0f32.to_bits(),
                7.0f32.to_bits()
            ],
            "matrix starts at byte 24 with an eight-byte column stride"
        );
        assert_eq!(words[10], 35, "the final struct member remains at byte 40");
    }

    unsafe fn shader_layout_validation(api_version: u32, inline_spirv: bool) {
        let errors = AtomicUsize::new(0);
        let capability_errors = AtomicUsize::new(0);
        let entry = ash::Entry::load().expect("Vulkan loader is required");
        let extensions = [
            ash::ext::debug_utils::NAME,
            ash::ext::validation_features::NAME,
        ];
        let names: Vec<_> = extensions.iter().map(|name| name.as_ptr()).collect();
        let layers = [c"VK_LAYER_KHRONOS_validation".as_ptr()];
        let features = [vk::ValidationFeatureEnableEXT::SYNCHRONIZATION_VALIDATION];
        let mut validation =
            vk::ValidationFeaturesEXT::default().enabled_validation_features(&features);
        let mut debug = vk::DebugUtilsMessengerCreateInfoEXT::default()
            .message_severity(vk::DebugUtilsMessageSeverityFlagsEXT::ERROR)
            .message_type(
                vk::DebugUtilsMessageTypeFlagsEXT::VALIDATION
                    | vk::DebugUtilsMessageTypeFlagsEXT::GENERAL,
            )
            .pfn_user_callback(Some(count_validation_errors))
            .user_data((&errors as *const AtomicUsize).cast_mut().cast());
        let app = vk::ApplicationInfo::default().api_version(api_version);
        let raw = entry
            .create_instance(
                &vk::InstanceCreateInfo::default()
                    .application_info(&app)
                    .enabled_extension_names(&names)
                    .enabled_layer_names(&layers)
                    .push(&mut validation)
                    .push(&mut debug),
                None,
            )
            .expect("Vulkan 1.3 and Khronos validation are required");
        let debug_loader = ash::ext::debug_utils::Instance::load(&entry, &raw);
        let messenger = debug_loader
            .create_debug_utils_messenger(&debug, None)
            .unwrap();
        let instance =
            Instance::test_from_raw_with_api(entry, raw, extensions.to_vec(), api_version);
        let mut adapter = instance
            .raw
            .enumerate_physical_devices()
            .unwrap()
            .into_iter()
            .find_map(|physical| inspect_adapter(&instance, physical, None).ok())
            .expect("a compatible Vulkan 1.3 adapter is required");
        // Negotiate the production baseline even on a modern CI ICD.
        // No extension is falsely advertised and no API version is forged.
        let capabilities = Arc::get_mut(&mut adapter).unwrap();
        if inline_spirv {
            assert!(
                capabilities.maintenance5,
                "maintenance5 is required for the inline SPIR-V test"
            );
        } else {
            capabilities.maintenance5 = false;
            capabilities.dynamic_color_state = false;
            capabilities.features.retain(|&feature| feature != At1VkFeatureName_DynamicColorState);
        }
        capabilities.swapchain_maintenance1 = false;
        capabilities.vk_features.independent_blend = vk::FALSE;
        capabilities.features.retain(|&feature| feature != At1VkFeatureName_IndependentBlend);
        let device = open_device(
            adapter,
            &At1VkDeviceDescriptor {
                uncapturedErrorCallbackInfo: At1VkUncapturedErrorCallbackInfo {
                    callback: Some(count_expected_capability_error),
                    userdata1: (&capability_errors as *const AtomicUsize).cast_mut().cast(),
                },
                ..Default::default()
            },
        )
        .unwrap();
        if !inline_spirv {
            assert!(device.dynamic_color.is_none(), "the baseline must not enable dynamic color state");
            assert!(!device.adapter.has_feature(At1VkFeatureName_DynamicColorState));
        }
        let handle = arc_handle(device.clone());
        baseline_shader_outputs(handle);
        shared_storage_and_local_layout_readback(handle);
        at1VkDeviceRelease(handle);
        let retired = Arc::downgrade(&device);
        drop(device);
        assert!(retired.upgrade().is_none(), "cancelled and retired packets must release their device");
        debug_loader.destroy_debug_utils_messenger(messenger, None);
        drop(instance);
        assert_eq!(
            capability_errors.load(Ordering::Acquire),
            1,
            "one named unsupported MRT error"
        );
        assert_eq!(
            errors.load(Ordering::Acquire),
            0,
            "baseline Vulkan validation errors"
        );
    }

    #[test]
    #[ignore = "requires Vulkan 1.3 and Khronos validation"]
    fn baseline_shader_modules_compute_and_graphics_readback() {
        unsafe { shader_layout_validation(vk::API_VERSION_1_3, false) }
    }

    #[test]
    #[ignore = "requires Vulkan 1.4 maintenance5 and Khronos validation"]
    fn inline_spirv_compute_and_graphics_readback() {
        unsafe { shader_layout_validation(vk::API_VERSION_1_4, true) }
    }
}
