use crate::*;
use ffi::*;
use raw_window_handle as rwh;
use std::ptr;

pub(crate) struct Instance {
    pub backends: Vec<(wgt::Backend, Box<dyn hal::DynInstance>)>,
    gpu_profile: bool,
}
pub(crate) struct Adapter {
    pub instance: Arc<Instance>,
    pub raw: Box<dyn hal::DynAdapter>,
    pub info: wgt::AdapterInfo,
    pub features: wgt::Features,
    pub capabilities: hal::Capabilities,
}
pub(crate) struct Device {
    pub encoder_pool: commands::EncoderPool,
    pub raw: Box<dyn hal::DynDevice>,
    pub queue: Box<dyn hal::DynQueue>,
    // HAL 30 synchronizes fence access internally. Keep its lifetime with the
    // device so polling/acquiring can wait without holding the queue-state lock.
    fence: Option<Box<dyn hal::DynFence>>,
    pub state: Mutex<commands::QueueState>,
    pub adapter: Arc<Adapter>,
    pub features: wgt::Features,
    pub ordered_fragment_interlock: bool,
    pub limits: wgt::Limits,
    pub ordered_buffers: wgt::BufferUses,
    pub ordered_textures: wgt::TextureUses,
    pub pipeline_cache: std::sync::OnceLock<Option<pipeline_cache::PipelineCache>>,
    error_callback: At1HalUncapturedErrorCallbackInfo,
    lost_callback: At1HalDeviceLostCallbackInfo,
    pub lost: AtomicBool,
}
// Callback user data is an opaque C pointer. As with the native C interface,
// callers must keep it live and safe on the polling/submission thread.
unsafe impl Send for Device {}
unsafe impl Sync for Device {}
impl Device {
    pub fn raw(&self) -> &dyn hal::DynDevice {
        &*self.raw
    }
    pub fn fence(&self) -> &dyn hal::DynFence {
        self.fence.as_deref().unwrap()
    }
    pub fn pipeline_cache(&self) -> Option<&dyn hal::DynPipelineCache> {
        self.pipeline_cache.get()?.as_ref().map(|cache| cache.raw.as_ref())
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
                );
            }
        } else {
            eprintln!("[at1-hal] {message}");
        }
    }
    pub fn device_lost(&self, message: &str) {
        if !self.lost.swap(true, Ordering::AcqRel) {
            if let Some(callback) = self.lost_callback.callback {
                let handle = self as *const Self as At1HalDevice;
                unsafe {
                    callback(
                        &handle,
                        At1HalDeviceLostReason_Unknown,
                        message_view(message),
                        self.lost_callback.userdata1,
                    );
                }
            }
        }
    }
}
impl Drop for Device {
    fn drop(&mut self) {
        if let Some(cache) = self.pipeline_cache.take().flatten() {
            unsafe { self.raw.destroy_pipeline_cache(cache.raw) };
        }
        self.state.get_mut().destroy(&*self.raw);
        if let Some(fence) = self.fence.take() {
            unsafe { self.raw.destroy_fence(fence) };
        }
    }
}

pub(crate) struct Surface {
    raw: Option<Box<dyn hal::DynSurface>>,
    pub instance: Arc<Instance>,
    pub backend: wgt::Backend,
    pub state: Mutex<SurfaceState>,
}
pub(crate) struct SurfaceState {
    pub device: Option<Arc<Device>>,
    pub config: Option<hal::SurfaceConfiguration>,
    pub texture: Option<Arc<Texture>>,
    pub usage: u64,
    needs_reconfigure: bool,
    // A successful DXGI wait belongs to the configured swapchain until
    // Present. Releasing an unused image must not wait for another signal.
    #[cfg(windows)]
    dxgi_frame_ready: bool,
}
impl Surface {
    fn raw(&self) -> &dyn hal::DynSurface {
        self.raw.as_deref().unwrap()
    }
    pub(crate) unsafe fn discard_if_current(&self, texture: &Arc<Texture>) {
        let mut state = self.state.lock();
        if state.texture.as_ref().is_some_and(|current| Arc::ptr_eq(current, texture)) {
            discard_acquired(self.raw(), &mut state);
            // Vulkan HAL cannot return an abandoned image to its swapchain.
            state.needs_reconfigure |= self.backend == wgt::Backend::Vulkan;
        }
    }
}

unsafe fn discard_acquired(surface: &dyn hal::DynSurface, state: &mut SurfaceState) {
    if let Some(texture) = state.texture.take() {
        let _queue = texture.device.state.lock();
        if let TextureStorage::Surface(frame) = &texture.storage {
            if let Some(raw) = frame.take() {
                #[cfg(windows)]
                if state.dxgi_frame_ready
                    && (&*texture.states.get())[0].usage != wgt::TextureUses::UNINITIALIZED
                {
                    // This image already entered queue submission. Retire
                    // the swapchain before granting another image from it.
                    state.dxgi_frame_ready = false;
                    state.needs_reconfigure = true;
                }
                surface.discard_texture(raw);
            }
        }
    }
}

impl Drop for Surface {
    fn drop(&mut self) {
        let state = self.state.get_mut();
        if let Some(device) = state.device.as_ref() {
            if !commands::wait_idle(device) {
                // A failed wait on a still-live GPU gives no permission to
                // destroy its swapchain. Preserve the native owner and device
                // on this terminal error instead of freeing in-use resources.
                std::mem::forget(self.raw.take());
                std::mem::forget(state.texture.take());
                std::mem::forget(state.device.take());
                return;
            }
        }
        unsafe {
            let raw = self.raw.as_deref().unwrap();
            discard_acquired(raw, state);
            if let Some(device) = state.device.take() {
                raw.unconfigure(&*device.raw);
            }
        }
    }
}

fn backend_c(backend: wgt::Backend) -> u32 {
    match backend {
        wgt::Backend::Vulkan => At1HalBackendType_Vulkan,
        wgt::Backend::Dx12 => At1HalBackendType_D3D12,
        wgt::Backend::Metal => At1HalBackendType_Metal,
        _ => At1HalBackendType_Undefined,
    }
}
fn backend_mask(backend: wgt::Backend) -> u64 {
    match backend {
        wgt::Backend::Vulkan => At1HalInstanceBackend_Vulkan,
        wgt::Backend::Dx12 => At1HalInstanceBackend_DX12,
        wgt::Backend::Metal => At1HalInstanceBackend_Metal,
        _ => 0,
    }
}
fn feature(name: u32) -> Option<wgt::Features> {
    Some(match name {
        At1HalFeatureName_Depth32FloatStencil8 => wgt::Features::DEPTH32FLOAT_STENCIL8,
        At1HalFeatureName_TimestampQuery => wgt::Features::TIMESTAMP_QUERY,
        At1HalFeatureName_TextureCompressionBC => wgt::Features::TEXTURE_COMPRESSION_BC,
        At1HalFeatureName_DualSourceBlending => wgt::Features::DUAL_SOURCE_BLENDING,
        At1HalFeatureName_PrimitiveIndex => wgt::Features::PRIMITIVE_INDEX,
        At1HalFeatureName_IndirectFirstInstance => wgt::Features::INDIRECT_FIRST_INSTANCE,
        At1HalFeatureName_MultiDrawIndirectCount => wgt::Features::MULTI_DRAW_INDIRECT_COUNT,
        At1HalFeatureName_TimestampQueryInsideEncoders => {
            wgt::Features::TIMESTAMP_QUERY_INSIDE_ENCODERS
        }
        _ => return None,
    })
}
#[no_mangle]
pub unsafe extern "C" fn at1HalCreateContext(desc: *const At1HalContextDescriptor) -> At1HalContext {
    let default = At1HalContextDescriptor::default();
    let desc = desc.as_ref().unwrap_or(&default);
    let mask = desc.backends;
    let gpu_profile = std::env::var_os("AT1_HAL_GPU_PROFILE").is_some_and(|value| value == "1");
    let mut flags = wgt::InstanceFlags::empty();
    for (requested, flag) in [
        (At1HalInstanceFlag_Debug, wgt::InstanceFlags::DEBUG),
        (At1HalInstanceFlag_Validation, wgt::InstanceFlags::VALIDATION),
        (
            At1HalInstanceFlag_AllowUnderlyingNoncompliantAdapter,
            wgt::InstanceFlags::ALLOW_UNDERLYING_NONCOMPLIANT_ADAPTER,
        ),
    ] {
        if desc.flags & requested != 0 {
            flags |= flag;
        }
    }
    let mut options = wgt::BackendOptions::default();
    options.dx12.latency_waitable_object = wgt::Dx12UseFrameLatencyWaitableObject::DontWait;
    options.dx12.shader_compiler = match desc.dx12ShaderCompiler {
        At1HalDx12Compiler_Fxc => wgt::Dx12Compiler::Fxc,
        At1HalDx12Compiler_Dxc => {
            let path = str_view(desc.dxcPath);
            wgt::Dx12Compiler::DynamicDxc {
                dxc_path: if path.is_empty() { "dxcompiler.dll".into() } else { path },
            }
        }
        _ => wgt::Dx12Compiler::Auto,
    };
    if std::env::var_os("AT1_HAL_VALIDATION").is_some() {
        flags |= wgt::InstanceFlags::VALIDATION;
    }
    let descriptor = |profile_vulkan: bool| hal::InstanceDescriptor {
        name: "Ar tonelico direct HAL",
        // Vulkan DEBUG emits pass labels for captures. Do not request it on
        // D3D12, where the same flag also changes shader optimization.
        flags: if profile_vulkan { flags | wgt::InstanceFlags::DEBUG } else { flags },
        memory_budget_thresholds: Default::default(),
        backend_options: options.clone(),
        telemetry: None,
        display: None,
    };
    let mut backends: Vec<(wgt::Backend, Box<dyn hal::DynInstance>)> = Vec::new();
    #[cfg(any(target_os = "linux", target_os = "windows", target_os = "android"))]
    if mask == 0 || mask & At1HalInstanceBackend_Vulkan != 0 {
        match <hal::vulkan::Instance as hal::Instance>::init(&descriptor(gpu_profile)) {
            Ok(raw) => backends.push((wgt::Backend::Vulkan, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] Vulkan instance: {e}"),
        }
    }
    #[cfg(windows)]
    if mask == 0 || mask & At1HalInstanceBackend_DX12 != 0 {
        match <hal::dx12::Instance as hal::Instance>::init(&descriptor(false)) {
            Ok(raw) => backends.push((wgt::Backend::Dx12, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] DX12 instance: {e}"),
        }
    }
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    if mask == 0 || mask & At1HalInstanceBackend_Metal != 0 {
        match <hal::metal::Instance as hal::Instance>::init(&descriptor(false)) {
            Ok(raw) => backends.push((wgt::Backend::Metal, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] Metal instance: {e}"),
        }
    }
    if backends.is_empty() {
        return ptr::null_mut();
    }
    arc_handle(Arc::new(Instance { backends, gpu_profile }))
}

unsafe fn adapters(
    instance: &Arc<Instance>,
    surface: Option<&Surface>,
    mask: u64,
) -> Vec<Arc<Adapter>> {
    let mut result = Vec::new();
    for (backend, raw) in &instance.backends {
        if mask != 0 && mask & backend_mask(*backend) == 0 {
            continue;
        }
        if surface.is_some_and(|s| s.backend != *backend) {
            continue;
        }
        for exposed in raw.enumerate_adapters(surface.map(Surface::raw)) {
            if surface.is_some_and(|s| exposed.adapter.surface_capabilities(s.raw()).is_none()) {
                continue;
            }
            result.push(Arc::new(Adapter {
                instance: instance.clone(),
                raw: exposed.adapter,
                info: exposed.info,
                features: exposed.features,
                capabilities: exposed.capabilities,
            }));
        }
    }
    result
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSelectAdapter(
    instance: At1HalContext,
    options: *const At1HalAdapterOptions,
) -> At1HalAdapter {
    let instance = clone_handle::<Instance, _>(instance);
    let default = At1HalAdapterOptions::default();
    let options = options.as_ref().unwrap_or(&default);
    let surface = if options.compatibleSurface.is_null() {
        None
    } else {
        Some(ref_handle::<Surface, _>(options.compatibleSurface))
    };
    let mut candidates = adapters(&instance, surface, 0);
    candidates.retain(|a| {
        (options.backendType == At1HalBackendType_Undefined
            || options.backendType == backend_c(a.info.backend))
            && (options.forceFallbackAdapter == 0 || a.info.device_type == wgt::DeviceType::Cpu)
    });
    candidates.sort_by_key(|a| {
        match (
            options.powerPreference == At1HalPowerPreference_LowPower,
            a.info.device_type,
        ) {
            (false, wgt::DeviceType::DiscreteGpu) | (true, wgt::DeviceType::IntegratedGpu) => 0,
            (_, wgt::DeviceType::IntegratedGpu) | (_, wgt::DeviceType::DiscreteGpu) => 1,
            (_, wgt::DeviceType::VirtualGpu) => 2,
            (_, wgt::DeviceType::Cpu) => 4,
            _ => 3,
        }
    });
    candidates.into_iter().next().map_or(ptr::null_mut(), |adapter| {
        if adapter.instance.gpu_profile {
            eprintln!(
                "[at1-gpu-profile] adapter={:?} backend={:?} driver={:?} driver_info={:?}",
                adapter.info.name, adapter.info.backend, adapter.info.driver, adapter.info.driver_info,
            );
        }
        arc_handle(adapter)
    })
}
fn device_memory_hints(backend: wgt::Backend) -> wgt::MemoryHints {
    if cfg!(target_os = "windows") && backend == wgt::Backend::Vulkan {
        const MIB: u64 = 1024 * 1024;
        let selected = std::env::var("AT1_VULKAN_MEMORY_HINT_QA");
        let hint = match selected.as_deref() {
            Ok("usage") => wgt::MemoryHints::MemoryUsage,
            Ok("small") => wgt::MemoryHints::Manual {
                suballocated_device_memory_block_size: 32 * MIB..128 * MIB,
            },
            Ok("performance") | Err(_) => return wgt::MemoryHints::Performance,
            Ok(other) => {
                eprintln!("[at1-vulkan-memory] unknown QA hint={other:?}; using performance");
                return wgt::MemoryHints::Performance;
            }
        };
        eprintln!("[at1-vulkan-memory] QA hint={hint:?}");
        return hint;
    }
    wgt::MemoryHints::Performance
}

#[no_mangle]
pub unsafe extern "C" fn at1HalOpenDevice(
    adapter: At1HalAdapter,
    desc: *const At1HalDeviceDescriptor,
) -> At1HalDevice {
    let adapter = clone_handle::<Adapter, _>(adapter);
    let default = At1HalDeviceDescriptor::default();
    let d = desc.as_ref().unwrap_or(&default);
    let mut required = wgt::Features::empty();
    let mut err = None;
    for &f in slice(d.requiredFeatures, d.requiredFeatureCount) {
        match feature(f) {
            Some(flag) if adapter.features.contains(flag) => required |= flag,
            _ => err = Some(format!("unsupported required feature {f}")),
        }
    }
    // Native scene command generation uses these capabilities on hardware
    // that exposes them. The public C ABI still validates explicit requests.
    required |= adapter.features & (wgt::Features::INDIRECT_FIRST_INSTANCE |
        wgt::Features::MULTI_DRAW_INDIRECT_COUNT);
    let timing = queue_timing::requested();
    if timing {
        if adapter.features.contains(queue_timing::FEATURES) {
            required |= queue_timing::FEATURES;
        } else {
            err = Some("AT1_HAL_QUEUE_TIMING requires GPU timestamp support".into());
        }
    }
    let limits = adapter.capabilities.limits.clone();
    if let Some(requested) = d.requiredLimits.as_ref() {
        if !validate_limits(requested, &limits) {
            err = Some("requested limits exceed adapter capabilities".into());
        }
    }
    let result = if let Some(message) = err {
        Err(message)
    } else {
        let memory_hints = device_memory_hints(adapter.info.backend);
        interlock::open_device(&adapter, required, &limits, &memory_hints)
            .map_err(|e| e.to_string())
            .and_then(|(opened, ordered_fragment_interlock)| {
                let fence = opened.device.create_fence().map_err(|e| e.to_string())?;
                Ok(Arc::new(Device {
                    encoder_pool: Arc::new(Mutex::new(Vec::new())),
                    raw: opened.device,
                    queue: opened.queue,
                    fence: Some(fence),
                    state: Mutex::new(commands::QueueState::new(timing)),
                    adapter: adapter.clone(),
                    features: required,
                    ordered_fragment_interlock,
                    limits,
                    ordered_buffers: adapter.raw.get_ordered_buffer_usages(),
                    ordered_textures: adapter.raw.get_ordered_texture_usages(),
                    pipeline_cache: std::sync::OnceLock::new(),
                    error_callback: d.uncapturedErrorCallbackInfo,
                    lost_callback: d.deviceLostCallbackInfo,
                    lost: AtomicBool::new(false),
                }))
            })
    };
    match result {
        Ok(device) => arc_handle(device),
        Err(message) => {
            eprintln!("[at1-hal] opening device: {message}");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceHasOrderedFragmentInterlock(device: At1HalDevice) -> At1HalBool {
    (!device.is_null() && ref_handle::<Device, _>(device).ordered_fragment_interlock) as At1HalBool
}

fn output_string(s: String) -> At1HalStringView {
    let bytes = s.into_bytes().into_boxed_slice();
    let len = bytes.len();
    let data = Box::into_raw(bytes) as *mut u8;
    At1HalStringView {
        data: data.cast(),
        length: len,
    }
}
unsafe fn free_string(s: At1HalStringView) {
    if !s.data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            s.data.cast_mut().cast::<u8>(),
            s.length,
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
    let out = &mut *out;
    out.vendor = output_string(format!("{:04x}", a.info.vendor));
    out.architecture = output_string(String::new());
    out.device = output_string(a.info.name.clone());
    out.description = output_string(format!(
        "{} {} (direct wgpu-hal)",
        a.info.driver, a.info.driver_info
    ));
    out.backendType = backend_c(a.info.backend);
    out.adapterType = match a.info.device_type {
        wgt::DeviceType::DiscreteGpu => At1HalAdapterType_DiscreteGPU,
        wgt::DeviceType::IntegratedGpu => At1HalAdapterType_IntegratedGPU,
        wgt::DeviceType::Cpu => At1HalAdapterType_CPU,
        _ => At1HalAdapterType_Unknown,
    };
    out.vendorID = a.info.vendor;
    out.deviceID = a.info.device;
    out.subgroupMinSize = 0;
    out.subgroupMaxSize = 0;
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
    feature(f).is_some_and(|f| ref_handle::<Adapter, _>(h).features.contains(f)) as At1HalBool
}
#[no_mangle]
pub unsafe extern "C" fn at1HalAdapterGetLimits(h: At1HalAdapter, out: *mut At1HalLimits) -> At1HalStatus {
    fill_limits(&ref_handle::<Adapter, _>(h).capabilities.limits, &mut *out);
    At1HalStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceHasFeature(h: At1HalDevice, f: u32) -> At1HalBool {
    feature(f).is_some_and(|f| ref_handle::<Device, _>(h).features.contains(f)) as At1HalBool
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetLimits(h: At1HalDevice, out: *mut At1HalLimits) -> At1HalStatus {
    fill_limits(&ref_handle::<Device, _>(h).limits, &mut *out);
    At1HalStatus_Success
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetQueue(h: At1HalDevice) -> At1HalQueue {
    arc_handle(clone_handle::<Device, _>(h))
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
pub unsafe extern "C" fn at1HalSurfaceRelease(h: At1HalSurface) {
    release::<Surface, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceDestroy(h: At1HalDevice) {
    let d = ref_handle::<Device, _>(h);
    if commands::wait_idle(d) {
        d.device_lost("device explicitly destroyed");
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCreateSurface(
    instance: At1HalContext,
    desc: *const At1HalSurfaceDescriptor,
) -> At1HalSurface {
    let instance = clone_handle::<Instance, _>(instance);
    let Some(desc) = desc.as_ref() else {
        return ptr::null_mut();
    };
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    if desc.kind == At1HalNativeSurfaceKind_Metal {
        if desc.surface.is_null() {
            return ptr::null_mut();
        }
        for (backend, raw) in &instance.backends {
            if let Some(metal) = raw.as_any().downcast_ref::<hal::metal::Instance>() {
                let raw = metal.create_surface_from_layer(&*desc.surface.cast());
                return arc_handle(Arc::new(Surface {
                    raw: Some(Box::new(raw)),
                    instance: instance.clone(),
                    backend: *backend,
                    state: Mutex::new(SurfaceState {
                        device: None,
                        config: None,
                        texture: None,
                        usage: 0,
                        needs_reconfigure: false,
                        #[cfg(windows)]
                        dxgi_frame_ready: false,
                    }),
                }));
            }
        }
        return ptr::null_mut();
    }
    let handles = match desc.kind {
        At1HalNativeSurfaceKind_Win32 => std::num::NonZeroIsize::new(desc.surface as isize).map(|hwnd| {
            let mut window = rwh::Win32WindowHandle::new(hwnd);
            window.hinstance = std::num::NonZeroIsize::new(desc.display as isize);
            (
                rwh::RawDisplayHandle::Windows(rwh::WindowsDisplayHandle::new()),
                rwh::RawWindowHandle::Win32(window),
            )
        }),
        At1HalNativeSurfaceKind_Xlib => Some((
            rwh::RawDisplayHandle::Xlib(rwh::XlibDisplayHandle::new(
                std::ptr::NonNull::new(desc.display),
                0,
            )),
            rwh::RawWindowHandle::Xlib(rwh::XlibWindowHandle::new(desc.window as _)),
        )),
        At1HalNativeSurfaceKind_Wayland => std::ptr::NonNull::new(desc.display)
            .zip(std::ptr::NonNull::new(desc.surface))
            .map(|(d, w)| {
                (
                    rwh::RawDisplayHandle::Wayland(rwh::WaylandDisplayHandle::new(d)),
                    rwh::RawWindowHandle::Wayland(rwh::WaylandWindowHandle::new(w)),
                )
            }),
        _ => None,
    };
    let Some((display, window)) = handles else {
        eprintln!("[at1-hal] unsupported native surface handle");
        return ptr::null_mut();
    };
    for (backend, raw) in &instance.backends {
        match raw.create_surface(display, window) {
            Ok(raw) => {
                return arc_handle(Arc::new(Surface {
                    raw: Some(raw),
                    instance: instance.clone(),
                    backend: *backend,
                    state: Mutex::new(SurfaceState {
                        device: None,
                        config: None,
                        texture: None,
                        usage: 0,
                        needs_reconfigure: false,
                        #[cfg(windows)]
                        dxgi_frame_ready: false,
                    }),
                }))
            }
            Err(e) => eprintln!("[at1-hal] surface: {e}"),
        }
    }
    ptr::null_mut()
}
fn present_mode(value: u32) -> wgt::PresentMode {
    match value {
        At1HalPresentMode_Immediate => wgt::PresentMode::Immediate,
        At1HalPresentMode_Mailbox => wgt::PresentMode::Mailbox,
        At1HalPresentMode_FifoRelaxed => wgt::PresentMode::FifoRelaxed,
        _ => wgt::PresentMode::Fifo,
    }
}
fn present_c(value: wgt::PresentMode) -> u32 {
    match value {
        wgt::PresentMode::Immediate => At1HalPresentMode_Immediate,
        wgt::PresentMode::Mailbox => At1HalPresentMode_Mailbox,
        wgt::PresentMode::FifoRelaxed => At1HalPresentMode_FifoRelaxed,
        _ => At1HalPresentMode_Fifo,
    }
}
fn alpha_mode(value: u32) -> wgt::CompositeAlphaMode {
    match value {
        At1HalCompositeAlphaMode_Opaque => wgt::CompositeAlphaMode::Opaque,
        At1HalCompositeAlphaMode_Premultiplied => wgt::CompositeAlphaMode::PreMultiplied,
        At1HalCompositeAlphaMode_Unpremultiplied => wgt::CompositeAlphaMode::PostMultiplied,
        At1HalCompositeAlphaMode_Inherit => wgt::CompositeAlphaMode::Inherit,
        _ => wgt::CompositeAlphaMode::Auto,
    }
}
fn alpha_c(value: wgt::CompositeAlphaMode) -> u32 {
    match value {
        wgt::CompositeAlphaMode::Opaque => At1HalCompositeAlphaMode_Opaque,
        wgt::CompositeAlphaMode::PreMultiplied => At1HalCompositeAlphaMode_Premultiplied,
        wgt::CompositeAlphaMode::PostMultiplied => At1HalCompositeAlphaMode_Unpremultiplied,
        wgt::CompositeAlphaMode::Inherit => At1HalCompositeAlphaMode_Inherit,
        _ => At1HalCompositeAlphaMode_Auto,
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceGetCapabilities(
    surface: At1HalSurface,
    adapter: At1HalAdapter,
    out: *mut At1HalSurfaceCapabilities,
) -> At1HalStatus {
    let surface = ref_handle::<Surface, _>(surface);
    let adapter = ref_handle::<Adapter, _>(adapter);
    if surface.backend != adapter.info.backend {
        return At1HalStatus_Error;
    }
    let Some(caps) = adapter.raw.surface_capabilities(surface.raw()) else {
        return At1HalStatus_Error;
    };
    let out = &mut *out;
    let formats = caps
        .formats
        .iter()
        // The game's surface contract is SDR. Do not advertise a format that
        // can only be presented in a color space the C boundary cannot select.
        .filter(|entry| entry.color_spaces.contains(wgt::SurfaceColorSpaces::SRGB))
        .map(|entry| convert::format_to_c(entry.format))
        .collect::<Vec<_>>()
        .into_boxed_slice();
    if formats.is_empty() {
        return At1HalStatus_Error;
    }
    out.formatCount = formats.len();
    out.formats = Box::into_raw(formats) as *mut u32;
    let modes = caps
        .present_modes
        .into_iter()
        .map(present_c)
        .collect::<Vec<_>>()
        .into_boxed_slice();
    out.presentModeCount = modes.len();
    out.presentModes = Box::into_raw(modes) as *mut u32;
    let alphas = caps
        .composite_alpha_modes
        .into_iter()
        .map(alpha_c)
        .collect::<Vec<_>>()
        .into_boxed_slice();
    out.alphaModeCount = alphas.len();
    out.alphaModes = Box::into_raw(alphas) as *mut u32;
    out.usages = At1HalTextureUsage_RenderAttachment;
    if caps.usage.contains(wgt::TextureUses::COPY_SRC) {
        out.usages |= At1HalTextureUsage_CopySrc;
    }
    if caps.usage.contains(wgt::TextureUses::COPY_DST) {
        out.usages |= At1HalTextureUsage_CopyDst;
    }
    if caps.usage.contains(wgt::TextureUses::RESOURCE) {
        out.usages |= At1HalTextureUsage_TextureBinding;
    }
    At1HalStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceCapabilitiesFreeMembers(caps: At1HalSurfaceCapabilities) {
    if !caps.formats.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            caps.formats.cast_mut(),
            caps.formatCount,
        )));
    }
    if !caps.presentModes.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            caps.presentModes.cast_mut(),
            caps.presentModeCount,
        )));
    }
    if !caps.alphaModes.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            caps.alphaModes.cast_mut(),
            caps.alphaModeCount,
        )));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceConfigure(
    surface: At1HalSurface,
    config: *const At1HalSurfaceConfiguration,
) {
    let surface = ref_handle::<Surface, _>(surface);
    let c = &*config;
    let device = clone_handle::<Device, _>(c.device);
    if surface.backend != device.adapter.info.backend {
        device.report_error(At1HalErrorType_Validation, "surface/backend mismatch");
        return;
    }
    let Some(format) = convert::format(c.format) else {
        device.report_error(At1HalErrorType_Validation, "surface format");
        return;
    };
    let Some(caps) = device.adapter.raw.surface_capabilities(surface.raw()) else {
        device.report_error(At1HalErrorType_Validation, "surface not supported");
        return;
    };
    if !caps.formats.iter().any(|entry| {
        entry.format == format && entry.color_spaces.contains(wgt::SurfaceColorSpaces::SRGB)
    }) {
        device.report_error(At1HalErrorType_Validation, "surface format does not support sRGB presentation");
        return;
    }
    let mut alpha = alpha_mode(c.alphaMode);
    if alpha == wgt::CompositeAlphaMode::Auto {
        alpha = caps
            .composite_alpha_modes
            .first()
            .copied()
            .unwrap_or(wgt::CompositeAlphaMode::Opaque);
    }
    let config = hal::SurfaceConfiguration {
        maximum_frame_latency: c.maximumFrameLatency.clamp(
            *caps.maximum_frame_latency.start(),
            *caps.maximum_frame_latency.end(),
        ),
        present_mode: present_mode(c.presentMode),
        composite_alpha_mode: alpha,
        format,
        color_space: wgt::SurfaceColorSpace::Srgb,
        extent: wgt::Extent3d {
            width: c.width,
            height: c.height,
            depth_or_array_layers: 1,
        },
        usage: convert::texture_uses(c.usage, format),
        view_formats: slice(c.viewFormats, c.viewFormatCount)
            .iter()
            .filter_map(|v| convert::format(*v))
            .collect(),
    };
    // Reconfiguration can replace the logical device. Retire the queue that
    // actually owns the old swapchain before releasing any acquired image.
    let old_device = surface.state.lock().device.clone();
    if let Some(old) = old_device.as_ref() {
        if !commands::wait_idle(old) {
            return;
        }
    }
    if old_device.as_ref().is_none_or(|old| !Arc::ptr_eq(old, &device)) {
        if !commands::wait_idle(&device) {
            return;
        }
    }
    if device.lost.load(Ordering::Acquire) {
        return;
    }
    let mut state = surface.state.lock();
    discard_acquired(surface.raw(), &mut state);
    #[cfg(windows)]
    {
        state.dxgi_frame_ready = false;
    }
    if let Some(old) = old_device.as_ref().filter(|old| !Arc::ptr_eq(old, &device)) {
        surface.raw().unconfigure(&*old.raw);
        state.device = None;
        state.config = None;
    }
    match surface.raw().configure(&*device.raw, &config) {
        Ok(()) => {
            state.config = Some(config);
            state.device = Some(device);
            state.usage = c.usage;
            state.needs_reconfigure = false;
        }
        Err(e) => {
            state.config = None;
            device.report_error(At1HalErrorType_Internal, &format!("configure surface: {e}"));
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceUnconfigure(h: At1HalSurface) {
    let surface = ref_handle::<Surface, _>(h);
    let previous = surface.state.lock().device.clone();
    if let Some(device) = previous {
        if !commands::wait_idle(&device) {
            return;
        }
    }
    let mut state = surface.state.lock();
    if let Some(device) = state.device.take() {
        discard_acquired(surface.raw(), &mut state);
        surface.raw().unconfigure(&*device.raw);
    }
    state.config = None;
    #[cfg(windows)]
    {
        state.dxgi_frame_ready = false;
    }
}

#[cfg(windows)]
#[link(name = "kernel32")]
unsafe extern "system" {
    fn WaitForSingleObject(handle: *mut std::ffi::c_void, timeout_ms: u32) -> u32;
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceGetCurrentTexture(
    surface: At1HalSurface,
    wait_for_dx12: At1HalBool,
    out: *mut At1HalSurfaceTexture,
) {
    let surface = clone_handle::<Surface, _>(surface);
    let out = &mut *out;
    out.texture = ptr::null_mut();
    let mut guard = if cfg!(windows) && surface.backend == wgt::Backend::Dx12 && wait_for_dx12 == 0 {
        let Some(guard) = surface.state.try_lock() else {
            out.status = At1HalSurfaceGetCurrentTextureStatus_Timeout;
            return;
        };
        guard
    } else {
        surface.state.lock()
    };
    let state = &mut *guard;
    let Some(device) = state.device.clone() else {
        out.status = At1HalSurfaceGetCurrentTextureStatus_Error;
        return;
    };
    if state.needs_reconfigure {
        out.status = At1HalSurfaceGetCurrentTextureStatus_Outdated;
        return;
    }
    if state.texture.is_some() {
        device.report_error(At1HalErrorType_Validation, "surface texture already acquired");
        out.status = At1HalSurfaceGetCurrentTextureStatus_Error;
        return;
    }
    let Some(config) = state.config.as_ref() else {
        out.status = At1HalSurfaceGetCurrentTextureStatus_Error;
        return;
    };
    #[cfg(windows)]
    if surface.backend == wgt::Backend::Dx12 && !state.dxgi_frame_ready {
        const WAIT_OBJECT_0: u32 = 0;
        const WAIT_TIMEOUT: u32 = 0x102;
        let Some(waitable) = surface
            .raw()
            .as_any()
            .downcast_ref::<hal::dx12::Surface>()
            .and_then(|surface| surface.waitable_handle())
            .filter(|handle| !handle.0.is_null())
        else {
            out.status = At1HalSurfaceGetCurrentTextureStatus_Lost;
            return;
        };
        let timeout_ms = if wait_for_dx12 == 0 { 0 } else { 1000 };
        match WaitForSingleObject(waitable.0, timeout_ms) {
            WAIT_OBJECT_0 => state.dxgi_frame_ready = true,
            WAIT_TIMEOUT => {
                out.status = At1HalSurfaceGetCurrentTextureStatus_Timeout;
                return;
            }
            _ => {
                out.status = At1HalSurfaceGetCurrentTextureStatus_Lost;
                return;
            }
        }
    }
    match surface
        .raw()
        .acquire_texture(Some(std::time::Duration::from_secs(1)), device.fence())
    {
        Ok(acquired) => {
            out.status = if acquired.suboptimal {
                At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal
            } else {
                At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal
            };
            let texture = Arc::new(Texture {
                storage: TextureStorage::Surface(SurfaceFrame::new(acquired.texture, Arc::downgrade(&surface))),
                device: device.clone(),
                size: config.extent,
                mip_count: 1,
                sample_count: 1,
                format: config.format,
                usage: state.usage,
                states: std::cell::UnsafeCell::new(vec![TextureState::NEW]),
            });
            out.texture = arc_handle(texture.clone());
            state.texture = Some(texture);
        }
        Err(e) => {
            out.status = match e {
                hal::SurfaceError::Timeout => At1HalSurfaceGetCurrentTextureStatus_Timeout,
                hal::SurfaceError::Outdated => At1HalSurfaceGetCurrentTextureStatus_Outdated,
                hal::SurfaceError::Lost => At1HalSurfaceGetCurrentTextureStatus_Lost,
                hal::SurfaceError::Occluded => At1HalSurfaceGetCurrentTextureStatus_Occluded,
                hal::SurfaceError::Device(hal::DeviceError::Lost) => {
                    drop(guard);
                    device.device_lost("HAL device lost during surface acquisition");
                    At1HalSurfaceGetCurrentTextureStatus_Error
                }
                _ => At1HalSurfaceGetCurrentTextureStatus_Error,
            };
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSurfacePresent(h: At1HalSurface) -> At1HalStatus {
    let surface = ref_handle::<Surface, _>(h);
    let mut guard = surface.state.lock();
    let state = &mut *guard;
    let Some(texture) = state.texture.take() else {
        return At1HalStatus_Error;
    };
    let Some(device) = state.device.as_ref() else {
        return At1HalStatus_Error;
    };
    let _queue = device.state.lock();
    let TextureStorage::Surface(frame) = &texture.storage else {
        return At1HalStatus_Error;
    };
    let Some(raw) = frame.take() else {
        return At1HalStatus_Error;
    };
    let result = device.queue.present(surface.raw(), raw);
    #[cfg(windows)]
    {
        // HAL consumes the acquisition on the native Present attempt,
        // including an error. A later frame needs a new readiness signal.
        state.dxgi_frame_ready = false;
    }
    drop(_queue);
    match result {
        Ok(()) => At1HalStatus_Success,
        Err(e) => {
            device.report_error(At1HalErrorType_Internal, &format!("present: {e}"));
            At1HalStatus_Error
        }
    }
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
pub extern "C" fn at1HalSetLogCallback(callback: At1HalLogCallback, userdata: *mut std::ffi::c_void) {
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

#[no_mangle]
pub unsafe extern "C" fn at1HalGetResourceCounts(
    device: At1HalDevice,
    out: *mut At1HalResourceCounts,
) {
    let counters = ref_handle::<Device, _>(device).raw.get_internal_counters();
    *out = At1HalResourceCounts {
        buffers: counters.buffers.read().max(0) as usize,
        textures: counters.textures.read().max(0) as usize,
        textureViews: counters.texture_views.read().max(0) as usize,
        bindGroups: counters.bind_groups.read().max(0) as usize,
        bindGroupLayouts: counters.bind_group_layouts.read().max(0) as usize,
        renderPipelines: counters.render_pipelines.read().max(0) as usize,
        computePipelines: counters.compute_pipelines.read().max(0) as usize,
        pipelineLayouts: counters.pipeline_layouts.read().max(0) as usize,
        shaderModules: counters.shader_modules.read().max(0) as usize,
        querySets: counters.query_sets.read().max(0) as usize,
        encoders: counters.command_encoders.read().max(0) as usize,
    };
}

fn fill_limits(l: &wgt::Limits, out: &mut At1HalLimits) {
    out.maxTextureDimension1D = l.max_texture_dimension_1d;
    out.maxTextureDimension2D = l.max_texture_dimension_2d;
    out.maxTextureDimension3D = l.max_texture_dimension_3d;
    out.maxTextureArrayLayers = l.max_texture_array_layers;
    out.maxBindGroups = l.max_bind_groups;
    out.maxBindGroupsPlusVertexBuffers = l.max_bind_groups + l.max_vertex_buffers;
    out.maxBindingsPerBindGroup = l.max_bindings_per_bind_group;
    out.maxDynamicUniformBuffersPerPipelineLayout =
        l.max_dynamic_uniform_buffers_per_pipeline_layout;
    out.maxDynamicStorageBuffersPerPipelineLayout =
        l.max_dynamic_storage_buffers_per_pipeline_layout;
    out.maxSampledTexturesPerShaderStage = l.max_sampled_textures_per_shader_stage;
    out.maxSamplersPerShaderStage = l.max_samplers_per_shader_stage;
    out.maxStorageBuffersPerShaderStage = l.max_storage_buffers_per_shader_stage;
    out.maxStorageTexturesPerShaderStage = l.max_storage_textures_per_shader_stage;
    out.maxUniformBuffersPerShaderStage = l.max_uniform_buffers_per_shader_stage;
    out.maxUniformBufferBindingSize = l.max_uniform_buffer_binding_size;
    out.maxStorageBufferBindingSize = l.max_storage_buffer_binding_size;
    out.minUniformBufferOffsetAlignment = l.min_uniform_buffer_offset_alignment;
    out.minStorageBufferOffsetAlignment = l.min_storage_buffer_offset_alignment;
    out.maxVertexBuffers = l.max_vertex_buffers;
    out.maxBufferSize = l.max_buffer_size;
    out.maxVertexAttributes = l.max_vertex_attributes;
    out.maxVertexBufferArrayStride = l.max_vertex_buffer_array_stride;
    out.maxInterStageShaderVariables = l.max_inter_stage_shader_variables;
    out.maxColorAttachments = l.max_color_attachments;
    out.maxColorAttachmentBytesPerSample = l.max_color_attachment_bytes_per_sample;
    out.maxComputeWorkgroupStorageSize = l.max_compute_workgroup_storage_size;
    out.maxComputeInvocationsPerWorkgroup = l.max_compute_invocations_per_workgroup;
    out.maxComputeWorkgroupSizeX = l.max_compute_workgroup_size_x;
    out.maxComputeWorkgroupSizeY = l.max_compute_workgroup_size_y;
    out.maxComputeWorkgroupSizeZ = l.max_compute_workgroup_size_z;
    out.maxComputeWorkgroupsPerDimension = l.max_compute_workgroups_per_dimension;
    out.maxImmediateSize = l.max_immediate_size;
}

fn validate_limits(request: &At1HalLimits, l: &wgt::Limits) -> bool {
    if request.maxTextureDimension1D != u32::MAX
        && request.maxTextureDimension1D > (l.max_texture_dimension_1d)
    {
        return false;
    }
    if request.maxTextureDimension2D != u32::MAX
        && request.maxTextureDimension2D > (l.max_texture_dimension_2d)
    {
        return false;
    }
    if request.maxTextureDimension3D != u32::MAX
        && request.maxTextureDimension3D > (l.max_texture_dimension_3d)
    {
        return false;
    }
    if request.maxTextureArrayLayers != u32::MAX
        && request.maxTextureArrayLayers > (l.max_texture_array_layers)
    {
        return false;
    }
    if request.maxBindGroups != u32::MAX && request.maxBindGroups > (l.max_bind_groups) {
        return false;
    }
    if request.maxBindGroupsPlusVertexBuffers != u32::MAX
        && request.maxBindGroupsPlusVertexBuffers > (l.max_bind_groups + l.max_vertex_buffers)
    {
        return false;
    }
    if request.maxBindingsPerBindGroup != u32::MAX
        && request.maxBindingsPerBindGroup > (l.max_bindings_per_bind_group)
    {
        return false;
    }
    if request.maxDynamicUniformBuffersPerPipelineLayout != u32::MAX
        && request.maxDynamicUniformBuffersPerPipelineLayout
            > (l.max_dynamic_uniform_buffers_per_pipeline_layout)
    {
        return false;
    }
    if request.maxDynamicStorageBuffersPerPipelineLayout != u32::MAX
        && request.maxDynamicStorageBuffersPerPipelineLayout
            > (l.max_dynamic_storage_buffers_per_pipeline_layout)
    {
        return false;
    }
    if request.maxSampledTexturesPerShaderStage != u32::MAX
        && request.maxSampledTexturesPerShaderStage > (l.max_sampled_textures_per_shader_stage)
    {
        return false;
    }
    if request.maxSamplersPerShaderStage != u32::MAX
        && request.maxSamplersPerShaderStage > (l.max_samplers_per_shader_stage)
    {
        return false;
    }
    if request.maxStorageBuffersPerShaderStage != u32::MAX
        && request.maxStorageBuffersPerShaderStage > (l.max_storage_buffers_per_shader_stage)
    {
        return false;
    }
    if request.maxStorageTexturesPerShaderStage != u32::MAX
        && request.maxStorageTexturesPerShaderStage > (l.max_storage_textures_per_shader_stage)
    {
        return false;
    }
    if request.maxUniformBuffersPerShaderStage != u32::MAX
        && request.maxUniformBuffersPerShaderStage > (l.max_uniform_buffers_per_shader_stage)
    {
        return false;
    }
    if request.maxUniformBufferBindingSize != u64::MAX
        && request.maxUniformBufferBindingSize > (l.max_uniform_buffer_binding_size)
    {
        return false;
    }
    if request.maxStorageBufferBindingSize != u64::MAX
        && request.maxStorageBufferBindingSize > (l.max_storage_buffer_binding_size)
    {
        return false;
    }
    if request.minUniformBufferOffsetAlignment != u32::MAX
        && request.minUniformBufferOffsetAlignment < (l.min_uniform_buffer_offset_alignment)
    {
        return false;
    }
    if request.minStorageBufferOffsetAlignment != u32::MAX
        && request.minStorageBufferOffsetAlignment < (l.min_storage_buffer_offset_alignment)
    {
        return false;
    }
    if request.maxVertexBuffers != u32::MAX && request.maxVertexBuffers > (l.max_vertex_buffers) {
        return false;
    }
    if request.maxBufferSize != u64::MAX && request.maxBufferSize > (l.max_buffer_size) {
        return false;
    }
    if request.maxVertexAttributes != u32::MAX
        && request.maxVertexAttributes > (l.max_vertex_attributes)
    {
        return false;
    }
    if request.maxVertexBufferArrayStride != u32::MAX
        && request.maxVertexBufferArrayStride > (l.max_vertex_buffer_array_stride)
    {
        return false;
    }
    if request.maxInterStageShaderVariables != u32::MAX
        && request.maxInterStageShaderVariables > (l.max_inter_stage_shader_variables)
    {
        return false;
    }
    if request.maxColorAttachments != u32::MAX
        && request.maxColorAttachments > (l.max_color_attachments)
    {
        return false;
    }
    if request.maxColorAttachmentBytesPerSample != u32::MAX
        && request.maxColorAttachmentBytesPerSample > (l.max_color_attachment_bytes_per_sample)
    {
        return false;
    }
    if request.maxComputeWorkgroupStorageSize != u32::MAX
        && request.maxComputeWorkgroupStorageSize > (l.max_compute_workgroup_storage_size)
    {
        return false;
    }
    if request.maxComputeInvocationsPerWorkgroup != u32::MAX
        && request.maxComputeInvocationsPerWorkgroup > (l.max_compute_invocations_per_workgroup)
    {
        return false;
    }
    if request.maxComputeWorkgroupSizeX != u32::MAX
        && request.maxComputeWorkgroupSizeX > (l.max_compute_workgroup_size_x)
    {
        return false;
    }
    if request.maxComputeWorkgroupSizeY != u32::MAX
        && request.maxComputeWorkgroupSizeY > (l.max_compute_workgroup_size_y)
    {
        return false;
    }
    if request.maxComputeWorkgroupSizeZ != u32::MAX
        && request.maxComputeWorkgroupSizeZ > (l.max_compute_workgroup_size_z)
    {
        return false;
    }
    if request.maxComputeWorkgroupsPerDimension != u32::MAX
        && request.maxComputeWorkgroupsPerDimension > (l.max_compute_workgroups_per_dimension)
    {
        return false;
    }
    if request.maxImmediateSize != u32::MAX && request.maxImmediateSize > (l.max_immediate_size) {
        return false;
    }
    true
}
