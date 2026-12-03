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
pub(crate) const MAX_BIND_GROUPS: u32 = 8;
pub(crate) const MAX_VERTEX_BUFFERS: u32 = 16;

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
    pub instance: Arc<Instance>,
    pub raw: vk::PhysicalDevice,
    pub properties: vk::PhysicalDeviceProperties,
    pub driver_id: vk::DriverId,
    pub memory_properties: vk::PhysicalDeviceMemoryProperties,
    pub queue_family: u32,
    pub timestamp_valid_bits: u32,
    pub features: Vec<u32>,
    pub vk_features: vk::PhysicalDeviceFeatures,
    pub ordered_fragment_interlock: bool,
    pub swapchain_enabled: bool,
    pub swapchain_maintenance1: bool,
    pub swapchain_maintenance1_khr: bool,
    pub maintenance5: bool,
    maintenance5_khr: bool,
    pub limits: At1HalLimits,
    driver_name: String,
    driver_info: String,
    subgroup_min: u32,
    subgroup_max: u32,
}
impl Adapter {
    pub fn has_feature(&self, name: u32) -> bool {
        self.features.contains(&name)
    }
}

#[derive(Default)]
pub(crate) struct ResourceCounters {
    pub buffers: AtomicUsize,
    pub textures: AtomicUsize,
    pub texture_views: AtomicUsize,
    pub bind_groups: AtomicUsize,
    pub bind_group_layouts: AtomicUsize,
    pub render_pipelines: AtomicUsize,
    pub compute_pipelines: AtomicUsize,
    pub pipeline_layouts: AtomicUsize,
    pub shader_modules: AtomicUsize,
    pub query_sets: AtomicUsize,
    pub encoders: AtomicUsize,
}

pub(crate) struct Device {
    pub raw: ash::Device,
    pub queue: vk::Queue,
    pub adapter: Arc<Adapter>,
    pub timeline: vk::Semaphore,
    pub state: Mutex<commands::QueueState>,
    pub encoder_pool: commands::EncoderPool,
    // The allocator's ash::Device is non-owning. Free its blocks before the
    // Vulkan device, including empty cached blocks, in Device::drop.
    pub allocator: Mutex<ManuallyDrop<Allocator>>,
    pub image_allocator: Mutex<ManuallyDrop<Allocator>>,
    pub limits: At1HalLimits,
    pub features: Vec<u32>,
    pub vk_features: vk::PhysicalDeviceFeatures,
    pub ordered_fragment_interlock: bool,
    pub swapchain_enabled: bool,
    pub swapchain_maintenance1: bool,
    pub swapchain_maintenance1_khr: bool,
    pub maintenance5: bool,
    pub pipeline_cache: Mutex<Option<pipeline_cache::PipelineCache>>,
    pub counters: ResourceCounters,
    pub debug: Option<ash::ext::debug_utils::Device>,
    error_callback: At1HalUncapturedErrorCallbackInfo,
    lost_callback: At1HalDeviceLostCallbackInfo,
    pub lost: AtomicBool,
}
// Callback userdata follows the C ABI contract: it is live on callback threads.
unsafe impl Send for Device {}
unsafe impl Sync for Device {}
impl Device {
    pub fn raw(&self) -> &ash::Device {
        &self.raw
    }
    pub fn has_feature(&self, name: u32) -> bool {
        self.features.contains(&name)
    }
    pub fn report_error(&self, kind: u32, message: &str) {
        if let Some(callback) = self.error_callback.callback {
            let handle = self as *const Self as At1HalDevice;
            unsafe {
                callback(
                    &handle,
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
            let handle = self as *const Self as At1HalDevice;
            unsafe {
                callback(
                    &handle,
                    At1HalDeviceLostReason_Unknown,
                    message_view(message),
                    self.lost_callback.userdata1,
                )
            }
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
            self.state.get_mut().destroy(&self.raw);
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
    desc: &At1HalContextDescriptor,
    api_limit: u32,
) -> Result<Arc<Instance>, String> {
    if desc.backends != 0 && desc.backends & At1HalInstanceBackend_Vulkan == 0 {
        return Err("this renderer requires the native Vulkan backend".into());
    }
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
    let gpu_profile = std::env::var_os("AT1_HAL_GPU_PROFILE").is_some_and(|v| v == "1");
    let validation = desc.flags & At1HalInstanceFlag_Validation != 0
        || std::env::var_os("AT1_HAL_VALIDATION").is_some_and(|v| v != "0");
    let debug_requested = validation || gpu_profile || desc.flags & At1HalInstanceFlag_Debug != 0;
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
pub unsafe extern "C" fn at1HalCreateContext(
    desc: *const At1HalContextDescriptor,
) -> At1HalContext {
    let default = At1HalContextDescriptor::default();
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
    let maintenance5_core = properties.api_version.min(instance.api_version) >= vk::API_VERSION_1_4;
    let maintenance5_khr = !maintenance5_core && has(ash::khr::maintenance5::NAME);
    let mut maintenance5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default();
    let mut interlock = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default();
    let mut maintenance = vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR::default();
    let interlock_ext = has(ash::ext::fragment_shader_interlock::NAME);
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
    if interlock_ext {
        features2 = features2.push(&mut interlock);
    }
    if maintenance_supported {
        features2 = features2.push(&mut maintenance);
    }
    instance
        .raw
        .get_physical_device_features2(physical, &mut features2);
    let base = features2.features;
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
    let mut features = Vec::new();
    for (supported, name) in [
        (
            base.texture_compression_bc != 0,
            At1HalFeatureName_TextureCompressionBC,
        ),
        (
            base.dual_src_blend != 0,
            At1HalFeatureName_DualSourceBlending,
        ),
        (base.geometry_shader != 0, At1HalFeatureName_PrimitiveIndex),
        (
            base.draw_indirect_first_instance != 0,
            At1HalFeatureName_IndirectFirstInstance,
        ),
        (
            v12.draw_indirect_count != 0 && base.multi_draw_indirect != 0,
            At1HalFeatureName_MultiDrawIndirectCount,
        ),
        (timestamp_valid_bits != 0, At1HalFeatureName_TimestampQuery),
        (
            timestamp_valid_bits != 0,
            At1HalFeatureName_TimestampQueryInsideEncoders,
        ),
        (
            instance
                .raw
                .get_physical_device_format_properties(physical, vk::Format::D32_SFLOAT_S8_UINT)
                .optimal_tiling_features
                .contains(vk::FormatFeatureFlags::DEPTH_STENCIL_ATTACHMENT),
            At1HalFeatureName_Depth32FloatStencil8,
        ),
    ] {
        if supported {
            features.push(name);
        }
    }
    let ordered_fragment_interlock = interlock.fragment_shader_pixel_interlock != 0
        && properties.limits.max_per_stage_descriptor_storage_images >= 2;
    let limits = physical_limits(&properties.limits, v13props.max_buffer_size);
    Ok(Arc::new(Adapter {
        instance: instance.clone(),
        raw: physical,
        properties,
        driver_id: driver.driver_id,
        memory_properties: instance.raw.get_physical_device_memory_properties(physical),
        queue_family,
        timestamp_valid_bits,
        features,
        vk_features: base,
        ordered_fragment_interlock,
        swapchain_enabled,
        swapchain_maintenance1: maintenance.swapchain_maintenance1 != 0,
        swapchain_maintenance1_khr: maintenance_khr,
        maintenance5: maintenance5.maintenance5 != 0,
        maintenance5_khr,
        limits,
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

#[no_mangle]
pub unsafe extern "C" fn at1HalSelectAdapter(
    instance: At1HalContext,
    options: *const At1HalAdapterOptions,
) -> At1HalAdapter {
    if instance.is_null() {
        return ptr::null_mut();
    }
    let instance = clone_handle::<Instance, _>(instance);
    let default = At1HalAdapterOptions::default();
    let options = options.as_ref().unwrap_or(&default);
    if options.backendType != At1HalBackendType_Undefined
        && options.backendType != At1HalBackendType_Vulkan
    {
        eprintln!("[at1-vulkan] only the native Vulkan backend is supported");
        return ptr::null_mut();
    }
    let surface = (!options.compatibleSurface.is_null())
        .then(|| ref_handle::<Surface, _>(options.compatibleSurface));
    if surface.is_some_and(|s| !Arc::ptr_eq(&s.instance, &instance)) {
        eprintln!("[at1-vulkan] surface belongs to another Vulkan instance");
        return ptr::null_mut();
    }
    let physical = match instance.raw.enumerate_physical_devices() {
        Ok(v) => v,
        Err(e) => {
            eprintln!("[at1-vulkan] enumerate physical devices: {e}");
            return ptr::null_mut();
        }
    };
    let mut candidates = Vec::new();
    for physical in physical {
        match inspect_adapter(&instance, physical, surface) {
            Ok(adapter)
                if options.forceFallbackAdapter == 0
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
            options.powerPreference == At1HalPowerPreference_LowPower,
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
    candidates.into_iter().next().map_or(ptr::null_mut(), |mut a| {
        // No other owner has been handed this candidate yet.
        let capabilities = Arc::get_mut(&mut a).unwrap();
        let interlock = select_pixel_interlock(
            capabilities.ordered_fragment_interlock,
            capabilities.driver_id,
            cfg!(windows),
            optional_feature_override("AT1_HAL_PIXEL_INTERLOCK"),
        );
        if capabilities.ordered_fragment_interlock && !interlock {
            eprintln!("[at1-vulkan] ordered pixel interlock disabled by driver/diagnostic policy; using ordinary native material passes");
        }
        capabilities.ordered_fragment_interlock = interlock;
        // The hardware A/B isolated interlock, not maintenance5.
        // Restore the normal negotiated shader path, with an independent
        // opt-out for future diagnostics.
        if optional_feature_override("AT1_HAL_INLINE_SPIRV") == Some(false) {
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
        arc_handle(a)
    })
}

unsafe fn open_device(
    adapter: Arc<Adapter>,
    desc: &At1HalDeviceDescriptor,
) -> Result<Arc<Device>, String> {
    if desc.requiredFeatureCount != 0 && desc.requiredFeatures.is_null() {
        return Err("null requiredFeatures".into());
    }
    for &feature in slice(desc.requiredFeatures, desc.requiredFeatureCount) {
        if !adapter.has_feature(feature) {
            return Err(format!("unsupported required device feature {feature}"));
        }
    }
    if desc
        .requiredLimits
        .as_ref()
        .is_some_and(|request| !validate_limits(request, &adapter.limits))
    {
        return Err("requested limits exceed this Vulkan adapter".into());
    }
    let timing = queue_timing::requested();
    if timing && !adapter.has_feature(At1HalFeatureName_TimestampQuery) {
        return Err("AT1_HAL_QUEUE_TIMING requires a timestamp-capable queue".into());
    }
    let mut extensions = Vec::new();
    if adapter.swapchain_enabled {
        extensions.push(ash::khr::swapchain::NAME.as_ptr());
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
    if adapter.ordered_fragment_interlock {
        extensions.push(ash::ext::fragment_shader_interlock::NAME.as_ptr());
    }
    let priorities = [1.0];
    let queues = [vk::DeviceQueueCreateInfo::default()
        .queue_family_index(adapter.queue_family)
        .queue_priorities(&priorities)];
    let supported = adapter.vk_features;
    let vk_features = vk::PhysicalDeviceFeatures::default()
        .independent_blend(supported.independent_blend != 0)
        .geometry_shader(supported.geometry_shader != 0)
        .dual_src_blend(supported.dual_src_blend != 0)
        .multi_draw_indirect(supported.multi_draw_indirect != 0)
        .draw_indirect_first_instance(supported.draw_indirect_first_instance != 0)
        .depth_clamp(supported.depth_clamp != 0)
        .depth_bias_clamp(supported.depth_bias_clamp != 0)
        .sampler_anisotropy(supported.sampler_anisotropy != 0)
        .texture_compression_bc(supported.texture_compression_bc != 0)
        .fragment_stores_and_atomics(true)
        .vertex_pipeline_stores_and_atomics(supported.vertex_pipeline_stores_and_atomics != 0)
        .shader_storage_image_extended_formats(
            supported.shader_storage_image_extended_formats != 0,
        );
    let mut v12 = vk::PhysicalDeviceVulkan12Features::default()
        .timeline_semaphore(true)
        .draw_indirect_count(adapter.has_feature(At1HalFeatureName_MultiDrawIndirectCount));
    let mut v13 = vk::PhysicalDeviceVulkan13Features::default()
        .synchronization2(true)
        .dynamic_rendering(true)
        .maintenance4(true);
    let mut maintenance5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default().maintenance5(true);
    let mut interlock = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default()
        .fragment_shader_pixel_interlock(true);
    let mut maintenance =
        vk::PhysicalDeviceSwapchainMaintenance1FeaturesKHR::default().swapchain_maintenance1(true);
    let mut info = vk::DeviceCreateInfo::default()
        .queue_create_infos(&queues)
        .enabled_extension_names(&extensions)
        .enabled_features(&vk_features)
        .push(&mut v12)
        .push(&mut v13);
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
    let queue = raw.get_device_queue(adapter.queue_family, 0);
    let debug = adapter
        .instance
        .debug
        .as_ref()
        .map(|_| ash::ext::debug_utils::Device::load(&adapter.instance.raw, &raw));
    Ok(Arc::new(Device {
        raw,
        queue,
        timeline,
        encoder_pool: Default::default(),
        state: Mutex::new(commands::QueueState::new(timing)),
        allocator: Mutex::new(ManuallyDrop::new(allocator)),
        image_allocator: Mutex::new(ManuallyDrop::new(image_allocator)),
        limits: adapter.limits,
        features: adapter.features.clone(),
        vk_features,
        ordered_fragment_interlock: adapter.ordered_fragment_interlock,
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
pub unsafe extern "C" fn at1HalOpenDevice(
    adapter: At1HalAdapter,
    desc: *const At1HalDeviceDescriptor,
) -> At1HalDevice {
    if adapter.is_null() {
        return ptr::null_mut();
    }
    let default = At1HalDeviceDescriptor::default();
    match open_device(
        clone_handle::<Adapter, _>(adapter),
        desc.as_ref().unwrap_or(&default),
    ) {
        Ok(device) => arc_handle(device),
        Err(e) => {
            eprintln!("[at1-vulkan] opening device: {e}");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceHasOrderedFragmentInterlock(
    device: At1HalDevice,
) -> At1HalBool {
    (!device.is_null() && ref_handle::<Device, _>(device).ordered_fragment_interlock) as At1HalBool
}

fn output_string(value: String) -> At1HalStringView {
    let bytes = value.into_bytes().into_boxed_slice();
    At1HalStringView {
        length: bytes.len(),
        data: Box::into_raw(bytes) as *const u8 as _,
    }
}
unsafe fn free_string(value: At1HalStringView) {
    if !value.data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            value.data.cast_mut().cast::<u8>(),
            value.length,
        )));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterGetInfo(
    adapter: At1HalAdapter,
    out: *mut At1HalAdapterInfo,
) -> At1HalStatus {
    if adapter.is_null() || out.is_null() {
        return At1HalStatus_Error;
    }
    let a = ref_handle::<Adapter, _>(adapter);
    *out = At1HalAdapterInfo {
        vendor: output_string(format!("{:04x}", a.properties.vendor_id)),
        architecture: output_string(String::new()),
        device: output_string(
            CStr::from_ptr(a.properties.device_name.as_ptr())
                .to_string_lossy()
                .into_owned(),
        ),
        description: output_string(format!(
            "{} {} (native Vulkan {}.{}; device API {}.{}.{}; maintenance5={}; swapchainMaintenance1={}; pixelInterlock={})",
            a.driver_name,
            a.driver_info,
            vk::api_version_major(a.properties.api_version.min(a.instance.api_version)),
            vk::api_version_minor(a.properties.api_version.min(a.instance.api_version)),
            vk::api_version_major(a.properties.api_version),
            vk::api_version_minor(a.properties.api_version),
            vk::api_version_patch(a.properties.api_version),
            a.maintenance5,
            a.swapchain_maintenance1,
            a.ordered_fragment_interlock
        )),
        backendType: At1HalBackendType_Vulkan,
        adapterType: match a.properties.device_type {
            vk::PhysicalDeviceType::DISCRETE_GPU => At1HalAdapterType_DiscreteGPU,
            vk::PhysicalDeviceType::INTEGRATED_GPU => At1HalAdapterType_IntegratedGPU,
            vk::PhysicalDeviceType::CPU => At1HalAdapterType_CPU,
            _ => At1HalAdapterType_Unknown,
        },
        vendorID: a.properties.vendor_id,
        deviceID: a.properties.device_id,
        subgroupMinSize: a.subgroup_min,
        subgroupMaxSize: a.subgroup_max,
    };
    At1HalStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterInfoFreeMembers(info: At1HalAdapterInfo) {
    free_string(info.vendor);
    free_string(info.architecture);
    free_string(info.device);
    free_string(info.description);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterHasFeature(h: At1HalAdapter, f: u32) -> At1HalBool {
    (!h.is_null() && ref_handle::<Adapter, _>(h).has_feature(f)) as At1HalBool
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterGetLimits(
    h: At1HalAdapter,
    out: *mut At1HalLimits,
) -> At1HalStatus {
    if h.is_null() || out.is_null() {
        return At1HalStatus_Error;
    }
    *out = ref_handle::<Adapter, _>(h).limits;
    At1HalStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceHasFeature(h: At1HalDevice, f: u32) -> At1HalBool {
    (!h.is_null() && ref_handle::<Device, _>(h).has_feature(f)) as At1HalBool
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetLimits(
    h: At1HalDevice,
    out: *mut At1HalLimits,
) -> At1HalStatus {
    if h.is_null() || out.is_null() {
        return At1HalStatus_Error;
    }
    *out = ref_handle::<Device, _>(h).limits;
    At1HalStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetQueue(h: At1HalDevice) -> At1HalQueue {
    if h.is_null() {
        ptr::null_mut()
    } else {
        arc_handle(clone_handle::<Device, _>(h))
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceAddRef(h: At1HalDevice) {
    add_ref::<Device, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalFinishQueueTiming(h: At1HalDevice) {
    if !h.is_null() && queue_timing::requested() {
        let device = clone_handle::<Device, _>(h);
        commands::drain(&device);
        commands::finish_timing(&device);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceRelease(h: At1HalDevice) {
    if !h.is_null() {
        let device = clone_handle::<Device, _>(h);
        commands::drain(&device);
        commands::finish_timing(&device);
        release::<Device, _>(h);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueRelease(h: At1HalQueue) {
    if !h.is_null() {
        commands::drain(&clone_handle::<Device, _>(h));
        release::<Device, _>(h);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterRelease(h: At1HalAdapter) {
    release::<Adapter, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalContextRelease(h: At1HalContext) {
    release::<Instance, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceDestroy(h: At1HalDevice) {
    if !h.is_null() {
        let d = clone_handle::<Device, _>(h);
        commands::drain(&d);
        if commands::wait_idle(&d) {
            d.device_lost("device explicitly destroyed");
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalGetResourceCounts(
    device: At1HalDevice,
    out: *mut At1HalResourceCounts,
) {
    if device.is_null() || out.is_null() {
        return;
    }
    let c = &ref_handle::<Device, _>(device).counters;
    *out = At1HalResourceCounts {
        buffers: c.buffers.load(Ordering::Relaxed),
        textures: c.textures.load(Ordering::Relaxed),
        textureViews: c.texture_views.load(Ordering::Relaxed),
        bindGroups: c.bind_groups.load(Ordering::Relaxed),
        bindGroupLayouts: c.bind_group_layouts.load(Ordering::Relaxed),
        renderPipelines: c.render_pipelines.load(Ordering::Relaxed),
        computePipelines: c.compute_pipelines.load(Ordering::Relaxed),
        pipelineLayouts: c.pipeline_layouts.load(Ordering::Relaxed),
        shaderModules: c.shader_modules.load(Ordering::Relaxed),
        querySets: c.query_sets.load(Ordering::Relaxed),
        encoders: c.encoders.load(Ordering::Relaxed),
    };
}

fn physical_limits(l: &vk::PhysicalDeviceLimits, max_buffer_size: u64) -> At1HalLimits {
    At1HalLimits {
        maxTextureDimension1D: l.max_image_dimension1_d,
        maxTextureDimension2D: l.max_image_dimension2_d,
        maxTextureDimension3D: l.max_image_dimension3_d,
        maxTextureArrayLayers: l.max_image_array_layers,
        maxBindGroups: l.max_bound_descriptor_sets.min(MAX_BIND_GROUPS),
        maxBindGroupsPlusVertexBuffers: l
            .max_bound_descriptor_sets
            .min(MAX_BIND_GROUPS)
            .saturating_add(l.max_vertex_input_bindings.min(MAX_VERTEX_BUFFERS)),
        maxBindingsPerBindGroup: l.max_per_stage_resources,
        maxDynamicUniformBuffersPerPipelineLayout: l.max_descriptor_set_uniform_buffers_dynamic,
        maxDynamicStorageBuffersPerPipelineLayout: l.max_descriptor_set_storage_buffers_dynamic,
        maxSampledTexturesPerShaderStage: l.max_per_stage_descriptor_sampled_images,
        maxSamplersPerShaderStage: l.max_per_stage_descriptor_samplers,
        maxStorageBuffersPerShaderStage: l.max_per_stage_descriptor_storage_buffers,
        maxStorageTexturesPerShaderStage: l.max_per_stage_descriptor_storage_images,
        maxUniformBuffersPerShaderStage: l.max_per_stage_descriptor_uniform_buffers,
        maxUniformBufferBindingSize: u64::from(l.max_uniform_buffer_range),
        maxStorageBufferBindingSize: u64::from(l.max_storage_buffer_range),
        minUniformBufferOffsetAlignment: l.min_uniform_buffer_offset_alignment as u32,
        minStorageBufferOffsetAlignment: l.min_storage_buffer_offset_alignment as u32,
        maxVertexBuffers: l.max_vertex_input_bindings.min(MAX_VERTEX_BUFFERS),
        maxBufferSize: max_buffer_size,
        maxVertexAttributes: l.max_vertex_input_attributes,
        maxVertexBufferArrayStride: l.max_vertex_input_binding_stride,
        maxInterStageShaderVariables: (l
            .max_vertex_output_components
            .min(l.max_fragment_input_components)
            / 4),
        maxColorAttachments: l.max_color_attachments,
        // Vulkan limits attachments by count and individual format support;
        // it does not impose WebGPU's aggregate bytes-per-sample restriction.
        maxColorAttachmentBytesPerSample: u32::MAX,
        maxComputeWorkgroupStorageSize: l.max_compute_shared_memory_size,
        maxComputeInvocationsPerWorkgroup: l.max_compute_work_group_invocations,
        maxComputeWorkgroupSizeX: l.max_compute_work_group_size[0],
        maxComputeWorkgroupSizeY: l.max_compute_work_group_size[1],
        maxComputeWorkgroupSizeZ: l.max_compute_work_group_size[2],
        maxComputeWorkgroupsPerDimension: *l.max_compute_work_group_count.iter().min().unwrap(),
        maxImmediateSize: l.max_push_constants_size,
    }
}

fn validate_limits(request: &At1HalLimits, available: &At1HalLimits) -> bool {
    macro_rules! maxima { ($($field:ident),* $(,)?) => { $(
        if request.$field != !0 && request.$field > available.$field { return false; }
    )* }; }
    maxima!(
        maxTextureDimension1D,
        maxTextureDimension2D,
        maxTextureDimension3D,
        maxTextureArrayLayers,
        maxBindGroups,
        maxBindGroupsPlusVertexBuffers,
        maxBindingsPerBindGroup,
        maxDynamicUniformBuffersPerPipelineLayout,
        maxDynamicStorageBuffersPerPipelineLayout,
        maxSampledTexturesPerShaderStage,
        maxSamplersPerShaderStage,
        maxStorageBuffersPerShaderStage,
        maxStorageTexturesPerShaderStage,
        maxUniformBuffersPerShaderStage,
        maxUniformBufferBindingSize,
        maxStorageBufferBindingSize,
        maxVertexBuffers,
        maxBufferSize,
        maxVertexAttributes,
        maxVertexBufferArrayStride,
        maxInterStageShaderVariables,
        maxColorAttachments,
        maxColorAttachmentBytesPerSample,
        maxComputeWorkgroupStorageSize,
        maxComputeInvocationsPerWorkgroup,
        maxComputeWorkgroupSizeX,
        maxComputeWorkgroupSizeY,
        maxComputeWorkgroupSizeZ,
        maxComputeWorkgroupsPerDimension,
        maxImmediateSize
    );
    for (requested, supported) in [
        (
            request.minUniformBufferOffsetAlignment,
            available.minUniformBufferOffsetAlignment,
        ),
        (
            request.minStorageBufferOffsetAlignment,
            available.minStorageBufferOffsetAlignment,
        ),
    ] {
        if requested != u32::MAX && requested < supported {
            return false;
        }
    }
    true
}
static LOG: Mutex<(At1HalLogCallback, usize)> = Mutex::new((None, 0));
struct HalLogger;
static HAL_LOGGER: HalLogger = HalLogger;
impl log::Log for HalLogger {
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
            log::Level::Error => At1HalLogLevel_Error,
            log::Level::Warn => At1HalLogLevel_Warn,
            log::Level::Info => At1HalLogLevel_Info,
            log::Level::Debug => At1HalLogLevel_Debug,
            log::Level::Trace => At1HalLogLevel_Trace,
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
            eprintln!("[at1-hal] {message}");
        }
    }
    fn flush(&self) {}
}
#[no_mangle]
pub extern "C" fn at1HalSetLogCallback(
    callback: At1HalLogCallback,
    userdata: *mut std::ffi::c_void,
) {
    *LOG.lock() = (callback, userdata as usize);
    let _ = log::set_logger(&HAL_LOGGER);
}
#[no_mangle]
pub extern "C" fn at1HalSetLogLevel(level: u32) {
    let _ = log::set_logger(&HAL_LOGGER);
    log::set_max_level(match level {
        At1HalLogLevel_Off => log::LevelFilter::Off,
        At1HalLogLevel_Error => log::LevelFilter::Error,
        At1HalLogLevel_Warn => log::LevelFilter::Warn,
        At1HalLogLevel_Info => log::LevelFilter::Info,
        At1HalLogLevel_Debug => log::LevelFilter::Debug,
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
        fn at1HalBeginEncoding(
            device: At1HalDevice,
            desc: *const At1HalCommandEncoderDescriptor,
        ) -> At1HalEncoder;
        fn at1HalEncoderBeginComputePass(
            encoder: At1HalEncoder,
            desc: *const At1HalComputePassDescriptor,
        ) -> At1HalComputePass;
        fn at1HalComputePassSetPipeline(pass: At1HalComputePass, pipeline: At1HalComputePipeline);
        fn at1HalComputePassSetBindGroup(
            pass: At1HalComputePass,
            index: u32,
            group: At1HalBindGroup,
            count: usize,
            offsets: *const u32,
        );
        fn at1HalComputePassDispatchWorkgroups(pass: At1HalComputePass, x: u32, y: u32, z: u32);
        fn at1HalComputePassEnd(pass: At1HalComputePass);
        fn at1HalComputePassRelease(pass: At1HalComputePass);
        fn at1HalEncoderBeginRenderPass(
            encoder: At1HalEncoder,
            desc: *const At1HalRenderPassDescriptor,
        ) -> At1HalRenderPass;
        fn at1HalRenderPassSetPipeline(pass: At1HalRenderPass, pipeline: At1HalRenderPipeline);
        fn at1HalRenderPassDraw(
            pass: At1HalRenderPass,
            vertex_count: u32,
            instance_count: u32,
            first_vertex: u32,
            first_instance: u32,
        );
        fn at1HalRenderPassEnd(pass: At1HalRenderPass);
        fn at1HalRenderPassRelease(pass: At1HalRenderPass);
        fn at1HalEncoderCopyBufferToBuffer(
            encoder: At1HalEncoder,
            source: At1HalBuffer,
            source_offset: u64,
            destination: At1HalBuffer,
            destination_offset: u64,
            size: u64,
        );
        fn at1HalEncoderCopyTextureToBuffer(
            encoder: At1HalEncoder,
            source: *const At1HalTexelCopyTextureInfo,
            destination: *const At1HalTexelCopyBufferInfo,
            size: *const At1HalExtent3D,
        );
        fn at1HalEncoderFinish(
            encoder: At1HalEncoder,
            desc: *const At1HalCommandBufferDescriptor,
        ) -> At1HalCommandBuffer;
        fn at1HalEncoderRelease(encoder: At1HalEncoder);
        fn at1HalCommandBufferRelease(command: At1HalCommandBuffer);
        fn at1HalSubmit(
            queue: At1HalQueue,
            count: usize,
            commands: *const At1HalCommandBuffer,
        ) -> At1HalSubmissionIndex;
        fn at1HalBufferMapAsync(
            buffer: At1HalBuffer,
            mode: At1HalMapMode,
            offset: usize,
            size: usize,
            callback: At1HalBufferMapCallbackInfo,
        );
        fn at1HalBufferGetConstMappedRange(
            buffer: At1HalBuffer,
            offset: usize,
            size: usize,
        ) -> *const std::ffi::c_void;
        fn at1HalBufferUnmap(buffer: At1HalBuffer);
        fn at1HalDevicePoll(
            device: At1HalDevice,
            wait: At1HalBool,
            index: *const At1HalSubmissionIndex,
        ) -> At1HalBool;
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
        _: *const At1HalDevice,
        kind: At1HalErrorType,
        message: At1HalStringView,
        userdata: *mut std::ffi::c_void,
    ) {
        let message = str_view(message);
        let expected = kind == At1HalErrorType_Validation && message.contains("independentBlend");
        (&*userdata.cast::<AtomicUsize>())
            .fetch_add(if expected { 1 } else { 1000 }, Ordering::Relaxed);
        if !expected {
            eprintln!("[baseline-unexpected-error] {message}");
        }
    }

    unsafe extern "C" fn map_complete(
        status: At1HalMapAsyncStatus,
        _: At1HalStringView,
        userdata: *mut std::ffi::c_void,
    ) {
        (&*userdata.cast::<AtomicUsize>()).store(
            if status == At1HalMapAsyncStatus_Success {
                1
            } else {
                2
            },
            Ordering::Release,
        );
    }

    unsafe fn test_readback(device: At1HalDevice, buffer: At1HalBuffer, bytes: usize) -> Vec<u8> {
        let mapped = AtomicUsize::new(0);
        at1HalBufferMapAsync(
            buffer,
            At1HalMapMode_Read,
            0,
            bytes,
            At1HalBufferMapCallbackInfo {
                callback: Some(map_complete),
                userdata1: (&mapped as *const AtomicUsize).cast_mut().cast(),
            },
        );
        at1HalDevicePoll(device, 1, ptr::null());
        assert_eq!(mapped.load(Ordering::Acquire), 1, "readback map completed");
        let data = at1HalBufferGetConstMappedRange(buffer, 0, bytes).cast::<u8>();
        assert!(!data.is_null());
        let result = std::slice::from_raw_parts(data, bytes).to_vec();
        at1HalBufferUnmap(buffer);
        result
    }

    unsafe fn submit_test_encoder(device: At1HalDevice, encoder: At1HalEncoder) {
        let command = at1HalEncoderFinish(encoder, ptr::null());
        assert!(!command.is_null());
        let queue = at1HalDeviceGetQueue(device);
        assert_ne!(at1HalSubmit(queue, 1, &command), 0);
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);
        at1HalQueueRelease(queue);
    }

    unsafe fn compute_readback(
        device: At1HalDevice,
        pipeline: At1HalComputePipeline,
        bytes: usize,
    ) -> Vec<u8> {
        let output = at1HalDeviceCreateBuffer(
            device,
            &At1HalBufferDescriptor {
                size: bytes as u64,
                usage: At1HalBufferUsage_Storage | At1HalBufferUsage_CopySrc,
                ..Default::default()
            },
        );
        let readback = at1HalDeviceCreateBuffer(
            device,
            &At1HalBufferDescriptor {
                size: bytes as u64,
                usage: At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst,
                ..Default::default()
            },
        );
        assert!(!output.is_null() && !readback.is_null());
        let layout = at1HalComputePipelineGetBindGroupLayout(pipeline, 0);
        let entry = At1HalBindGroupEntry {
            buffer: output,
            size: bytes as u64,
            ..Default::default()
        };
        let group = at1HalDeviceCreateBindGroup(
            device,
            &At1HalBindGroupDescriptor {
                layout,
                entryCount: 1,
                entries: &entry,
                ..Default::default()
            },
        );
        assert!(!group.is_null());
        let encoder = at1HalBeginEncoding(device, ptr::null());
        let pass = at1HalEncoderBeginComputePass(encoder, ptr::null());
        assert!(!encoder.is_null() && !pass.is_null());
        at1HalComputePassSetPipeline(pass, pipeline);
        at1HalComputePassSetBindGroup(pass, 0, group, 0, ptr::null());
        at1HalComputePassDispatchWorkgroups(pass, 1, 1, 1);
        at1HalComputePassEnd(pass);
        at1HalComputePassRelease(pass);
        at1HalEncoderCopyBufferToBuffer(encoder, output, 0, readback, 0, bytes as u64);
        submit_test_encoder(device, encoder);
        let result = test_readback(device, readback, bytes);
        at1HalBindGroupRelease(group);
        at1HalBindGroupLayoutRelease(layout);
        at1HalBufferRelease(output);
        at1HalBufferRelease(readback);
        result
    }

    unsafe fn baseline_shader_outputs(device: At1HalDevice) {
        let shader = at1HalCompileShader(
            device,
            &At1HalShaderModuleDescriptor {
                code: message_view(
                    r#"
                @group(0) @binding(0) var<storage, read_write> output: array<u32>;
                override value: u32 = 0u;
                @compute @workgroup_size(1) fn cs() { output[0] = value; }
                @vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
                    let p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
                    return vec4f(p[i], 0.0, 1.0);
                }
                @fragment fn fs() -> @location(0) vec4f { return vec4f(1.0, 0.0, 0.0, 1.0); }
            "#,
                ),
                ..Default::default()
            },
        );
        assert!(!shader.is_null());
        let mut compute = Vec::new();
        // Include repeated specialization and a different value. Actual
        // results must survive releasing every source/native shader module.
        for value in [7.0, 31.0, 7.0] {
            let constant = At1HalConstantEntry {
                key: message_view("value"),
                value,
            };
            let pipeline = at1HalDeviceCreateComputePipeline(
                device,
                &At1HalComputePipelineDescriptor {
                    compute: At1HalComputeState {
                        module: shader,
                        entryPoint: message_view("cs"),
                        constantCount: 1,
                        constants: &constant,
                    },
                    ..Default::default()
                },
            );
            assert!(!pipeline.is_null());
            compute.push((pipeline, value as u32));
        }
        let color = At1HalColorTargetState {
            format: At1HalTextureFormat_RGBA8Unorm,
            writeMask: At1HalColorWriteMask_All,
            ..Default::default()
        };
        let fragment = At1HalFragmentState {
            module: shader,
            entryPoint: message_view("fs"),
            targetCount: 1,
            targets: &color,
            ..Default::default()
        };
        let graphics_desc = At1HalRenderPipelineDescriptor {
            vertex: At1HalVertexState {
                module: shader,
                entryPoint: message_view("vs"),
                ..Default::default()
            },
            fragment: &fragment,
            multisample: At1HalMultisampleState {
                count: 1,
                mask: u32::MAX,
                ..Default::default()
            },
            ..Default::default()
        };
        let graphics = at1HalDeviceCreateRenderPipeline(device, &graphics_desc);
        assert!(!graphics.is_null());
        let mut targets = [color, color];
        let mrt_fragment = At1HalFragmentState {
            targetCount: targets.len(),
            targets: targets.as_ptr(),
            ..fragment
        };
        let mrt_desc = At1HalRenderPipelineDescriptor {
            fragment: &mrt_fragment,
            ..graphics_desc
        };
        // independentBlend is disabled on this real VkDevice. Identical MRT
        // states are valid; differing write masks must fail before Vulkan.
        let identical = at1HalDeviceCreateRenderPipeline(device, &mrt_desc);
        assert!(!identical.is_null());
        at1HalRenderPipelineRelease(identical);
        targets[1].writeMask = At1HalColorWriteMask_Red;
        let different_fragment = At1HalFragmentState {
            targets: targets.as_ptr(),
            ..mrt_fragment
        };
        let different_desc = At1HalRenderPipelineDescriptor {
            fragment: &different_fragment,
            ..graphics_desc
        };
        assert!(at1HalDeviceCreateRenderPipeline(device, &different_desc).is_null());
        at1HalShaderModuleRelease(shader);
        for (pipeline, expected) in compute {
            assert_eq!(
                u32::from_ne_bytes(compute_readback(device, pipeline, 4).try_into().unwrap()),
                expected
            );
            at1HalComputePipelineRelease(pipeline);
        }
        let size = At1HalExtent3D {
            width: 2,
            height: 2,
            depthOrArrayLayers: 1,
        };
        let texture = at1HalDeviceCreateTexture(
            device,
            &At1HalTextureDescriptor {
                size,
                format: At1HalTextureFormat_RGBA8Unorm,
                mipLevelCount: 1,
                sampleCount: 1,
                usage: At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc,
                ..Default::default()
            },
        );
        assert!(!texture.is_null());
        let view = at1HalTextureCreateView(texture, ptr::null());
        assert!(!view.is_null());
        let readback = at1HalDeviceCreateBuffer(
            device,
            &At1HalBufferDescriptor {
                size: 512,
                usage: At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst,
                ..Default::default()
            },
        );
        assert!(!readback.is_null());
        let encoder = at1HalBeginEncoding(device, ptr::null());
        let attachment = At1HalRenderPassColorAttachment {
            view,
            loadOp: At1HalLoadOp_Clear,
            storeOp: At1HalStoreOp_Store,
            ..Default::default()
        };
        let pass = at1HalEncoderBeginRenderPass(
            encoder,
            &At1HalRenderPassDescriptor {
                colorAttachmentCount: 1,
                colorAttachments: &attachment,
                ..Default::default()
            },
        );
        assert!(!encoder.is_null() && !pass.is_null());
        at1HalRenderPassSetPipeline(pass, graphics);
        at1HalRenderPassDraw(pass, 3, 1, 0, 0);
        at1HalRenderPassEnd(pass);
        at1HalRenderPassRelease(pass);
        at1HalEncoderCopyTextureToBuffer(
            encoder,
            &At1HalTexelCopyTextureInfo {
                texture,
                ..Default::default()
            },
            &At1HalTexelCopyBufferInfo {
                buffer: readback,
                layout: At1HalTexelCopyBufferLayout {
                    bytesPerRow: 256,
                    rowsPerImage: 2,
                    ..Default::default()
                },
            },
            &size,
        );
        submit_test_encoder(device, encoder);
        let pixels = test_readback(device, readback, 512);
        for row in [0, 256] {
            assert_eq!(&pixels[row..row + 8], &[255, 0, 0, 255, 255, 0, 0, 255]);
        }
        at1HalBufferRelease(readback);
        at1HalTextureViewRelease(view);
        at1HalTextureRelease(texture);
        at1HalRenderPipelineRelease(graphics);
    }

    unsafe fn shared_storage_and_local_layout_readback(device: At1HalDevice) {
        let shader = at1HalCompileShader(
            device,
            &At1HalShaderModuleDescriptor {
                code: message_view(
                    r#"
                struct SharedLayout {
                    values: array<vec2<u32>, 3>,
                    matrix: mat2x2<f32>,
                    stamp: u32,
                }
                @group(0) @binding(0) var<storage, read_write> data: SharedLayout;
                @compute @workgroup_size(1) fn cs() {
                    var local = SharedLayout(
                        array<vec2<u32>, 3>(vec2u(11, 13), vec2u(17, 19), vec2u(23, 29)),
                        mat2x2<f32>(vec2f(2, 3), vec2f(5, 7)),
                        11u,
                    );
                    data = local;
                    local = data;
                    local.values[1].y += u32(local.matrix[1].x);
                    data.values = local.values;
                    data.matrix = local.matrix;
                    data.stamp = local.stamp + local.values[1].y;
                }
            "#,
                ),
                ..Default::default()
            },
        );
        assert!(!shader.is_null());
        let pipeline = at1HalDeviceCreateComputePipeline(
            device,
            &At1HalComputePipelineDescriptor {
                compute: At1HalComputeState {
                    module: shader,
                    entryPoint: message_view("cs"),
                    ..Default::default()
                },
                ..Default::default()
            },
        );
        assert!(!pipeline.is_null());
        at1HalShaderModuleRelease(shader);
        let bytes = compute_readback(device, pipeline, 48);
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
        at1HalComputePipelineRelease(pipeline);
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
        }
        capabilities.swapchain_maintenance1 = false;
        capabilities.vk_features.independent_blend = vk::FALSE;
        let device = open_device(
            adapter,
            &At1HalDeviceDescriptor {
                uncapturedErrorCallbackInfo: At1HalUncapturedErrorCallbackInfo {
                    callback: Some(count_expected_capability_error),
                    userdata1: (&capability_errors as *const AtomicUsize).cast_mut().cast(),
                },
                ..Default::default()
            },
        )
        .unwrap();
        let handle = arc_handle(device.clone());
        baseline_shader_outputs(handle);
        shared_storage_and_local_layout_readback(handle);
        at1HalDeviceRelease(handle);
        drop(device);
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
