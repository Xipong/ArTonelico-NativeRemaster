use crate::*;
use ffi::*;
use raw_window_handle as rwh;
use std::{ptr, sync::Weak};

pub(crate) struct Instance {
    pub backends: Vec<(wgt::Backend, Box<dyn hal::DynInstance>)>,
    pub devices: Mutex<Vec<Weak<Device>>>,
}
pub(crate) struct Adapter {
    pub instance: Arc<Instance>,
    pub raw: Box<dyn hal::DynAdapter>,
    pub info: wgt::AdapterInfo,
    pub features: wgt::Features,
    pub capabilities: hal::Capabilities,
}
struct ErrorScope {
    filter: u32,
    error: Option<(u32, String)>,
}
pub(crate) struct Device {
    pub raw: Box<dyn hal::DynDevice>,
    pub queue: Box<dyn hal::DynQueue>,
    pub state: Mutex<commands::QueueState>,
    pub adapter: Arc<Adapter>,
    pub features: wgt::Features,
    pub limits: wgt::Limits,
    errors: Mutex<Vec<ErrorScope>>,
    error_callback: WGPUUncapturedErrorCallbackInfo,
    lost_callback: WGPUDeviceLostCallbackInfo,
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
    pub fn report_error(&self, kind: u32, message: &str) {
        {
            let mut scopes = self.errors.lock();
            if let Some(scope) = scopes.iter_mut().rev().find(|s| match s.filter {
                WGPUErrorFilter_Validation => kind == WGPUErrorType_Validation,
                WGPUErrorFilter_OutOfMemory => kind == WGPUErrorType_OutOfMemory,
                WGPUErrorFilter_Internal => kind == WGPUErrorType_Internal,
                _ => false,
            }) {
                if scope.error.is_none() {
                    scope.error = Some((kind, message.to_owned()));
                }
                return;
            }
        }
        if let Some(callback) = self.error_callback.callback {
            let handle = self as *const Self as WGPUDevice;
            unsafe {
                callback(
                    &handle,
                    kind,
                    message_view(message),
                    self.error_callback.userdata1,
                    self.error_callback.userdata2,
                );
            }
        } else {
            eprintln!("[at1-hal] {message}");
        }
    }
    pub fn device_lost(&self, message: &str) {
        if !self.lost.swap(true, Ordering::AcqRel) {
            if let Some(callback) = self.lost_callback.callback {
                let handle = self as *const Self as WGPUDevice;
                unsafe {
                    callback(
                        &handle,
                        WGPUDeviceLostReason_Unknown,
                        message_view(message),
                        self.lost_callback.userdata1,
                        self.lost_callback.userdata2,
                    );
                }
            }
        }
    }
}
impl Drop for Device {
    fn drop(&mut self) {
        self.state.get_mut().destroy_fence(&*self.raw);
    }
}

pub(crate) struct Surface {
    pub raw: Box<dyn hal::DynSurface>,
    pub instance: Arc<Instance>,
    pub backend: wgt::Backend,
    pub state: Mutex<SurfaceState>,
}
pub(crate) struct SurfaceState {
    pub device: Option<Arc<Device>>,
    pub config: Option<hal::SurfaceConfiguration>,
    pub texture: Option<Arc<Texture>>,
    pub usage: u64,
    pub needs_reconfigure: bool,
}
impl Surface {
    pub(crate) unsafe fn discard_if_current(&self, texture: &Arc<Texture>) {
        let mut state = self.state.lock();
        if state.texture.as_ref().is_some_and(|current| Arc::ptr_eq(current, texture)) {
            let _queue = texture.device.state.lock();
            discard_acquired(&*self.raw, &mut state);
            // In HAL 29 Vulkan's native discard does not release the image
            // back to the swapchain. Request the caller's normal recreate
            // path instead of issuing another potentially stalling acquire.
            state.needs_reconfigure = self.backend == wgt::Backend::Vulkan;
        }
    }
}

unsafe fn discard_acquired(raw: &dyn hal::DynSurface, state: &mut SurfaceState) {
    if let Some(texture) = state.texture.take() {
        texture.destroyed.store(true, Ordering::Release);
        if let TextureStorage::Surface(frame) = &texture.storage {
            if let Some(acquired) = (*frame.raw.get()).take() {
                raw.discard_texture(acquired);
            }
        }
    }
}

impl Drop for Surface {
    fn drop(&mut self) {
        let state = self.state.get_mut();
        if let Some(device) = state.device.as_ref() {
            commands::wait_idle(device);
        }
        unsafe {
            discard_acquired(&*self.raw, state);
            if let Some(device) = state.device.take() {
                self.raw.unconfigure(&*device.raw);
            }
        }
    }
}

fn backend_c(backend: wgt::Backend) -> u32 {
    match backend {
        wgt::Backend::Vulkan => WGPUBackendType_Vulkan,
        wgt::Backend::Dx12 => WGPUBackendType_D3D12,
        wgt::Backend::Metal => WGPUBackendType_Metal,
        _ => WGPUBackendType_Undefined,
    }
}
fn backend_mask(backend: wgt::Backend) -> u64 {
    match backend {
        wgt::Backend::Vulkan => WGPUInstanceBackend_Vulkan,
        wgt::Backend::Dx12 => WGPUInstanceBackend_DX12,
        wgt::Backend::Metal => WGPUInstanceBackend_Metal,
        _ => 0,
    }
}
fn feature(name: u32) -> Option<wgt::Features> {
    Some(match name {
        WGPUFeatureName_DepthClipControl => wgt::Features::DEPTH_CLIP_CONTROL,
        WGPUFeatureName_Depth32FloatStencil8 => wgt::Features::DEPTH32FLOAT_STENCIL8,
        WGPUFeatureName_TimestampQuery => wgt::Features::TIMESTAMP_QUERY,
        WGPUFeatureName_TextureCompressionBC => wgt::Features::TEXTURE_COMPRESSION_BC,
        WGPUFeatureName_TextureCompressionBCSliced3D => {
            wgt::Features::TEXTURE_COMPRESSION_BC_SLICED_3D
        }
        WGPUFeatureName_TextureCompressionETC2 => wgt::Features::TEXTURE_COMPRESSION_ETC2,
        WGPUFeatureName_TextureCompressionASTC => wgt::Features::TEXTURE_COMPRESSION_ASTC,
        WGPUFeatureName_IndirectFirstInstance => wgt::Features::INDIRECT_FIRST_INSTANCE,
        WGPUFeatureName_ShaderF16 => wgt::Features::SHADER_F16,
        WGPUFeatureName_RG11B10UfloatRenderable => wgt::Features::RG11B10UFLOAT_RENDERABLE,
        WGPUFeatureName_BGRA8UnormStorage => wgt::Features::BGRA8UNORM_STORAGE,
        WGPUFeatureName_Float32Filterable => wgt::Features::FLOAT32_FILTERABLE,
        WGPUFeatureName_Float32Blendable => wgt::Features::FLOAT32_BLENDABLE,
        WGPUFeatureName_DualSourceBlending => wgt::Features::DUAL_SOURCE_BLENDING,
        WGPUFeatureName_ClipDistances => wgt::Features::CLIP_DISTANCES,
        WGPUFeatureName_PrimitiveIndex => wgt::Features::PRIMITIVE_INDEX,
        WGPUNativeFeature_TextureAdapterSpecificFormatFeatures => {
            wgt::Features::TEXTURE_ADAPTER_SPECIFIC_FORMAT_FEATURES
        }
        WGPUNativeFeature_MappablePrimaryBuffers => wgt::Features::MAPPABLE_PRIMARY_BUFFERS,
        WGPUNativeFeature_TimestampQueryInsideEncoders => {
            wgt::Features::TIMESTAMP_QUERY_INSIDE_ENCODERS
        }
        WGPUNativeFeature_TimestampQueryInsidePasses => {
            wgt::Features::TIMESTAMP_QUERY_INSIDE_PASSES
        }
        _ => return None,
    })
}
fn feature_list(features: wgt::Features) -> Vec<u32> {
    let standard = (1..=64).filter(|&n| feature(n).is_some_and(|f| features.contains(f)));
    let native = (0x30000..0x30080).filter(|&n| feature(n).is_some_and(|f| features.contains(f)));
    standard.chain(native).collect()
}

#[no_mangle]
pub unsafe extern "C" fn wgpuCreateInstance(desc: *const WGPUInstanceDescriptor) -> WGPUInstance {
    let mut mask = 0;
    let mut flags = wgt::InstanceFlags::empty();
    let mut options = wgt::BackendOptions::default();
    if let Some(d) = desc.as_ref() {
        let mut chain = d.nextInChain;
        while let Some(c) = chain.as_ref() {
            if c.sType == WGPUSType_InstanceExtras {
                let e = &*(chain.cast::<WGPUInstanceExtras>());
                mask = e.backends;
                if e.flags & WGPUInstanceFlag_Debug != 0 {
                    flags |= wgt::InstanceFlags::DEBUG;
                }
                if e.flags & WGPUInstanceFlag_Validation != 0 {
                    flags |= wgt::InstanceFlags::VALIDATION;
                }
                if e.flags & WGPUInstanceFlag_AllowUnderlyingNoncompliantAdapter != 0 {
                    flags |= wgt::InstanceFlags::ALLOW_UNDERLYING_NONCOMPLIANT_ADAPTER;
                }
                options.dx12.shader_compiler = match e.dx12ShaderCompiler {
                    WGPUDx12Compiler_Fxc => wgt::Dx12Compiler::Fxc,
                    WGPUDx12Compiler_Dxc => {
                        let path = str_view(e.dxcPath);
                        wgt::Dx12Compiler::DynamicDxc {
                            dxc_path: if path.is_empty() {
                                "dxcompiler.dll".into()
                            } else {
                                path
                            },
                        }
                    }
                    _ => wgt::Dx12Compiler::Auto,
                };
            }
            chain = c.next;
        }
    }
    if std::env::var_os("AT1_HAL_VALIDATION").is_some() {
        flags |= wgt::InstanceFlags::VALIDATION;
    }
    let descriptor = hal::InstanceDescriptor {
        name: "Ar tonelico direct HAL",
        flags,
        memory_budget_thresholds: Default::default(),
        backend_options: options,
        telemetry: None,
        display: None,
    };
    let mut backends: Vec<(wgt::Backend, Box<dyn hal::DynInstance>)> = Vec::new();
    #[cfg(any(target_os = "linux", target_os = "windows", target_os = "android"))]
    if mask == 0 || mask & WGPUInstanceBackend_Vulkan != 0 {
        match <hal::vulkan::Instance as hal::Instance>::init(&descriptor) {
            Ok(raw) => backends.push((wgt::Backend::Vulkan, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] Vulkan instance: {e}"),
        }
    }
    #[cfg(windows)]
    if mask == 0 || mask & WGPUInstanceBackend_DX12 != 0 {
        match <hal::dx12::Instance as hal::Instance>::init(&descriptor) {
            Ok(raw) => backends.push((wgt::Backend::Dx12, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] DX12 instance: {e}"),
        }
    }
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    if mask == 0 || mask & WGPUInstanceBackend_Metal != 0 {
        match <hal::metal::Instance as hal::Instance>::init(&descriptor) {
            Ok(raw) => backends.push((wgt::Backend::Metal, Box::new(raw))),
            Err(e) => eprintln!("[at1-hal] Metal instance: {e}"),
        }
    }
    if backends.is_empty() {
        return ptr::null_mut();
    }
    arc_handle(Arc::new(Instance {
        backends,
        devices: Mutex::new(Vec::new()),
    }))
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
        for exposed in raw.enumerate_adapters(surface.map(|s| &*s.raw)) {
            if surface.is_some_and(|s| exposed.adapter.surface_capabilities(&*s.raw).is_none()) {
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
pub unsafe extern "C" fn wgpuInstanceRequestAdapter(
    instance: WGPUInstance,
    options: *const WGPURequestAdapterOptions,
    cb: WGPURequestAdapterCallbackInfo,
) -> WGPUFuture {
    let instance = clone_handle::<Instance, _>(instance);
    let default = WGPURequestAdapterOptions::default();
    let options = options.as_ref().unwrap_or(&default);
    let surface = if options.compatibleSurface.is_null() {
        None
    } else {
        Some(ref_handle::<Surface, _>(options.compatibleSurface))
    };
    let mut candidates = adapters(&instance, surface, 0);
    candidates.retain(|a| {
        (options.backendType == WGPUBackendType_Undefined
            || options.backendType == backend_c(a.info.backend))
            && (options.forceFallbackAdapter == 0 || a.info.device_type == wgt::DeviceType::Cpu)
    });
    candidates.sort_by_key(|a| {
        match (
            options.powerPreference == WGPUPowerPreference_LowPower,
            a.info.device_type,
        ) {
            (false, wgt::DeviceType::DiscreteGpu) | (true, wgt::DeviceType::IntegratedGpu) => 0,
            (_, wgt::DeviceType::IntegratedGpu) | (_, wgt::DeviceType::DiscreteGpu) => 1,
            (_, wgt::DeviceType::VirtualGpu) => 2,
            (_, wgt::DeviceType::Cpu) => 4,
            _ => 3,
        }
    });
    let (status, handle, msg) = if let Some(adapter) = candidates.into_iter().next() {
        (WGPURequestAdapterStatus_Success, arc_handle(adapter), "")
    } else {
        (
            WGPURequestAdapterStatus_Unavailable,
            ptr::null_mut(),
            "no compatible HAL adapter",
        )
    };
    if let Some(callback) = cb.callback {
        callback(
            status,
            handle,
            message_view(msg),
            cb.userdata1,
            cb.userdata2,
        );
    }
    WGPUFuture { id: 1 }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuInstanceEnumerateAdapters(
    instance: WGPUInstance,
    options: *const WGPUInstanceEnumerateAdapterOptions,
    out: *mut WGPUAdapter,
) -> usize {
    let instance = clone_handle::<Instance, _>(instance);
    let all = adapters(&instance, None, options.as_ref().map_or(0, |o| o.backends));
    let count = all.len();
    if !out.is_null() {
        for (i, a) in all.into_iter().enumerate() {
            *out.add(i) = arc_handle(a);
        }
    }
    count
}

#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterRequestDevice(
    adapter: WGPUAdapter,
    desc: *const WGPUDeviceDescriptor,
    cb: WGPURequestDeviceCallbackInfo,
) -> WGPUFuture {
    let adapter = clone_handle::<Adapter, _>(adapter);
    let default = WGPUDeviceDescriptor::default();
    let d = desc.as_ref().unwrap_or(&default);
    let mut required = wgt::Features::empty();
    let mut err = None;
    for &f in slice(d.requiredFeatures, d.requiredFeatureCount) {
        match feature(f) {
            Some(flag) if adapter.features.contains(flag) => required |= flag,
            _ => err = Some(format!("unsupported required feature {f}")),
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
        adapter
            .raw
            .open(required, &limits, &wgt::MemoryHints::Performance)
            .map_err(|e| e.to_string())
            .and_then(|opened| {
                let fence = opened.device.create_fence().map_err(|e| e.to_string())?;
                Ok(Arc::new(Device {
                    raw: opened.device,
                    queue: opened.queue,
                    state: Mutex::new(commands::QueueState::new(fence)),
                    adapter: adapter.clone(),
                    features: required,
                    limits,
                    errors: Mutex::new(Vec::new()),
                    error_callback: d.uncapturedErrorCallbackInfo,
                    lost_callback: d.deviceLostCallbackInfo,
                    lost: AtomicBool::new(false),
                }))
            })
    };
    match result {
        Ok(device) => {
            adapter
                .instance
                .devices
                .lock()
                .push(Arc::downgrade(&device));
            if let Some(callback) = cb.callback {
                callback(
                    WGPURequestDeviceStatus_Success,
                    arc_handle(device),
                    message_view(""),
                    cb.userdata1,
                    cb.userdata2,
                );
            }
        }
        Err(message) => {
            if let Some(callback) = cb.callback {
                callback(
                    WGPURequestDeviceStatus_Error,
                    ptr::null_mut(),
                    message_view(&message),
                    cb.userdata1,
                    cb.userdata2,
                );
            }
        }
    }
    WGPUFuture { id: 1 }
}

fn output_string(s: String) -> WGPUStringView {
    let bytes = s.into_bytes().into_boxed_slice();
    let len = bytes.len();
    let data = Box::into_raw(bytes) as *mut u8;
    WGPUStringView {
        data: data.cast(),
        length: len,
    }
}
unsafe fn free_string(s: WGPUStringView) {
    if !s.data.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            s.data.cast_mut().cast::<u8>(),
            s.length,
        )));
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterGetInfo(
    adapter: WGPUAdapter,
    out: *mut WGPUAdapterInfo,
) -> WGPUStatus {
    if adapter.is_null() || out.is_null() {
        return WGPUStatus_Error;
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
        wgt::DeviceType::DiscreteGpu => WGPUAdapterType_DiscreteGPU,
        wgt::DeviceType::IntegratedGpu => WGPUAdapterType_IntegratedGPU,
        wgt::DeviceType::Cpu => WGPUAdapterType_CPU,
        _ => WGPUAdapterType_Unknown,
    };
    out.vendorID = a.info.vendor;
    out.deviceID = a.info.device;
    out.subgroupMinSize = 0;
    out.subgroupMaxSize = 0;
    WGPUStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterInfoFreeMembers(info: WGPUAdapterInfo) {
    free_string(info.vendor);
    free_string(info.architecture);
    free_string(info.device);
    free_string(info.description);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterHasFeature(h: WGPUAdapter, f: u32) -> WGPUBool {
    feature(f).is_some_and(|f| ref_handle::<Adapter, _>(h).features.contains(f)) as WGPUBool
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceHasFeature(h: WGPUDevice, f: u32) -> WGPUBool {
    feature(f).is_some_and(|f| ref_handle::<Device, _>(h).features.contains(f)) as WGPUBool
}
unsafe fn output_features(flags: wgt::Features, out: *mut WGPUSupportedFeatures) {
    let list = feature_list(flags).into_boxed_slice();
    (*out).featureCount = list.len();
    (*out).features = Box::into_raw(list) as *mut u32;
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterGetFeatures(h: WGPUAdapter, out: *mut WGPUSupportedFeatures) {
    output_features(ref_handle::<Adapter, _>(h).features, out);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceGetFeatures(h: WGPUDevice, out: *mut WGPUSupportedFeatures) {
    output_features(ref_handle::<Device, _>(h).features, out);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSupportedFeaturesFreeMembers(features: WGPUSupportedFeatures) {
    if !features.features.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
            features.features.cast_mut(),
            features.featureCount,
        )));
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterGetLimits(h: WGPUAdapter, out: *mut WGPULimits) -> WGPUStatus {
    fill_limits(&ref_handle::<Adapter, _>(h).capabilities.limits, &mut *out);
    WGPUStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceGetLimits(h: WGPUDevice, out: *mut WGPULimits) -> WGPUStatus {
    fill_limits(&ref_handle::<Device, _>(h).limits, &mut *out);
    WGPUStatus_Success
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceGetQueue(h: WGPUDevice) -> WGPUQueue {
    arc_handle(clone_handle::<Device, _>(h))
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceAddRef(h: WGPUDevice) {
    add_ref::<Device, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceRelease(h: WGPUDevice) {
    if !h.is_null() {
        commands::drain(&clone_handle::<Device, _>(h));
        release::<Device, _>(h);
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueAddRef(h: WGPUQueue) {
    add_ref::<Device, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueRelease(h: WGPUQueue) {
    if !h.is_null() {
        commands::drain(&clone_handle::<Device, _>(h));
        release::<Device, _>(h);
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterAddRef(h: WGPUAdapter) {
    add_ref::<Adapter, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuAdapterRelease(h: WGPUAdapter) {
    release::<Adapter, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuInstanceAddRef(h: WGPUInstance) {
    add_ref::<Instance, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuInstanceRelease(h: WGPUInstance) {
    release::<Instance, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceAddRef(h: WGPUSurface) {
    add_ref::<Surface, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceRelease(h: WGPUSurface) {
    release::<Surface, _>(h)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuInstanceProcessEvents(h: WGPUInstance) {
    let list = ref_handle::<Instance, _>(h).devices.lock().clone();
    for device in list.into_iter().filter_map(|d| d.upgrade()) {
        commands::wgpuDevicePoll(Arc::as_ptr(&device).cast_mut().cast(), 0, ptr::null());
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceDestroy(h: WGPUDevice) {
    let d = ref_handle::<Device, _>(h);
    commands::wait_idle(d);
    d.device_lost("device explicitly destroyed");
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDevicePushErrorScope(h: WGPUDevice, filter: u32) {
    ref_handle::<Device, _>(h).errors.lock().push(ErrorScope {
        filter,
        error: None,
    });
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDevicePopErrorScope(
    h: WGPUDevice,
    cb: WGPUPopErrorScopeCallbackInfo,
) -> WGPUFuture {
    let scope = ref_handle::<Device, _>(h).errors.lock().pop();
    let (status, kind, message) = match scope {
        Some(s) => {
            let (k, m) = s.error.unwrap_or((WGPUErrorType_NoError, String::new()));
            (WGPUPopErrorScopeStatus_Success, k, m)
        }
        None => (
            WGPUPopErrorScopeStatus_Error,
            WGPUErrorType_NoError,
            "no error scope".into(),
        ),
    };
    if let Some(callback) = cb.callback {
        callback(
            status,
            kind,
            message_view(&message),
            cb.userdata1,
            cb.userdata2,
        );
    }
    WGPUFuture { id: 1 }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuInstanceCreateSurface(
    instance: WGPUInstance,
    desc: *const WGPUSurfaceDescriptor,
) -> WGPUSurface {
    let instance = clone_handle::<Instance, _>(instance);
    if desc.is_null() {
        return ptr::null_mut();
    }
    let mut chain = (*desc).nextInChain;
    let mut handles = None;
    while let Some(c) = chain.as_ref() {
        #[cfg(any(target_os = "macos", target_os = "ios"))]
        if c.sType == WGPUSType_SurfaceSourceMetalLayer {
            let source = &*chain.cast::<WGPUSurfaceSourceMetalLayer>();
            if source.layer.is_null() {
                return ptr::null_mut();
            }
            for (backend, raw) in &instance.backends {
                if let Some(metal) = raw.as_any().downcast_ref::<hal::metal::Instance>() {
                    let raw = metal.create_surface_from_layer(&*source.layer.cast());
                    return arc_handle(Arc::new(Surface {
                        raw: Box::new(raw),
                        instance: instance.clone(),
                        backend: *backend,
                        state: Mutex::new(SurfaceState {
                            device: None,
                            config: None,
                            texture: None,
                            usage: 0,
                            needs_reconfigure: false,
                        }),
                    }));
                }
            }
            return ptr::null_mut();
        }
        handles = match c.sType {
            WGPUSType_SurfaceSourceWindowsHWND => {
                let s = &*chain.cast::<WGPUSurfaceSourceWindowsHWND>();
                std::num::NonZeroIsize::new(s.hwnd as isize).map(|hwnd| {
                    let mut window = rwh::Win32WindowHandle::new(hwnd);
                    window.hinstance = std::num::NonZeroIsize::new(s.hinstance as isize);
                    (
                        rwh::RawDisplayHandle::Windows(rwh::WindowsDisplayHandle::new()),
                        rwh::RawWindowHandle::Win32(window),
                    )
                })
            }
            WGPUSType_SurfaceSourceXlibWindow => {
                let s = &*chain.cast::<WGPUSurfaceSourceXlibWindow>();
                Some((
                    rwh::RawDisplayHandle::Xlib(rwh::XlibDisplayHandle::new(
                        std::ptr::NonNull::new(s.display),
                        0,
                    )),
                    rwh::RawWindowHandle::Xlib(rwh::XlibWindowHandle::new(s.window as _)),
                ))
            }
            WGPUSType_SurfaceSourceXCBWindow => {
                let s = &*chain.cast::<WGPUSurfaceSourceXCBWindow>();
                std::num::NonZeroU32::new(s.window).map(|window| {
                    (
                        rwh::RawDisplayHandle::Xcb(rwh::XcbDisplayHandle::new(
                            std::ptr::NonNull::new(s.connection),
                            0,
                        )),
                        rwh::RawWindowHandle::Xcb(rwh::XcbWindowHandle::new(window)),
                    )
                })
            }
            WGPUSType_SurfaceSourceWaylandSurface => {
                let s = &*chain.cast::<WGPUSurfaceSourceWaylandSurface>();
                std::ptr::NonNull::new(s.display)
                    .zip(std::ptr::NonNull::new(s.surface))
                    .map(|(d, w)| {
                        (
                            rwh::RawDisplayHandle::Wayland(rwh::WaylandDisplayHandle::new(d)),
                            rwh::RawWindowHandle::Wayland(rwh::WaylandWindowHandle::new(w)),
                        )
                    })
            }
            _ => None,
        };
        if handles.is_some() {
            break;
        }
        chain = c.next;
    }
    let Some((display, window)) = handles else {
        eprintln!("[at1-hal] unsupported native surface handle");
        return ptr::null_mut();
    };
    for (backend, raw) in &instance.backends {
        match raw.create_surface(display, window) {
            Ok(raw) => {
                return arc_handle(Arc::new(Surface {
                    raw,
                    instance: instance.clone(),
                    backend: *backend,
                    state: Mutex::new(SurfaceState {
                        device: None,
                        config: None,
                        texture: None,
                        usage: 0,
                        needs_reconfigure: false,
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
        WGPUPresentMode_Immediate => wgt::PresentMode::Immediate,
        WGPUPresentMode_Mailbox => wgt::PresentMode::Mailbox,
        WGPUPresentMode_FifoRelaxed => wgt::PresentMode::FifoRelaxed,
        _ => wgt::PresentMode::Fifo,
    }
}
fn present_c(value: wgt::PresentMode) -> u32 {
    match value {
        wgt::PresentMode::Immediate => WGPUPresentMode_Immediate,
        wgt::PresentMode::Mailbox => WGPUPresentMode_Mailbox,
        wgt::PresentMode::FifoRelaxed => WGPUPresentMode_FifoRelaxed,
        _ => WGPUPresentMode_Fifo,
    }
}
fn alpha_mode(value: u32) -> wgt::CompositeAlphaMode {
    match value {
        WGPUCompositeAlphaMode_Opaque => wgt::CompositeAlphaMode::Opaque,
        WGPUCompositeAlphaMode_Premultiplied => wgt::CompositeAlphaMode::PreMultiplied,
        WGPUCompositeAlphaMode_Unpremultiplied => wgt::CompositeAlphaMode::PostMultiplied,
        WGPUCompositeAlphaMode_Inherit => wgt::CompositeAlphaMode::Inherit,
        _ => wgt::CompositeAlphaMode::Auto,
    }
}
fn alpha_c(value: wgt::CompositeAlphaMode) -> u32 {
    match value {
        wgt::CompositeAlphaMode::Opaque => WGPUCompositeAlphaMode_Opaque,
        wgt::CompositeAlphaMode::PreMultiplied => WGPUCompositeAlphaMode_Premultiplied,
        wgt::CompositeAlphaMode::PostMultiplied => WGPUCompositeAlphaMode_Unpremultiplied,
        wgt::CompositeAlphaMode::Inherit => WGPUCompositeAlphaMode_Inherit,
        _ => WGPUCompositeAlphaMode_Auto,
    }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceGetCapabilities(
    surface: WGPUSurface,
    adapter: WGPUAdapter,
    out: *mut WGPUSurfaceCapabilities,
) -> WGPUStatus {
    let surface = ref_handle::<Surface, _>(surface);
    let adapter = ref_handle::<Adapter, _>(adapter);
    if surface.backend != adapter.info.backend {
        return WGPUStatus_Error;
    }
    let Some(caps) = adapter.raw.surface_capabilities(&*surface.raw) else {
        return WGPUStatus_Error;
    };
    let out = &mut *out;
    let formats = caps
        .formats
        .into_iter()
        .map(convert::format_to_c)
        .collect::<Vec<_>>()
        .into_boxed_slice();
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
    out.usages = WGPUTextureUsage_RenderAttachment;
    if caps.usage.contains(wgt::TextureUses::COPY_SRC) {
        out.usages |= WGPUTextureUsage_CopySrc;
    }
    if caps.usage.contains(wgt::TextureUses::COPY_DST) {
        out.usages |= WGPUTextureUsage_CopyDst;
    }
    if caps.usage.contains(wgt::TextureUses::RESOURCE) {
        out.usages |= WGPUTextureUsage_TextureBinding;
    }
    WGPUStatus_Success
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceCapabilitiesFreeMembers(caps: WGPUSurfaceCapabilities) {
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
pub unsafe extern "C" fn wgpuSurfaceConfigure(
    surface: WGPUSurface,
    config: *const WGPUSurfaceConfiguration,
) {
    let surface = ref_handle::<Surface, _>(surface);
    let c = &*config;
    let device = clone_handle::<Device, _>(c.device);
    if surface.backend != device.adapter.info.backend {
        device.report_error(WGPUErrorType_Validation, "surface/backend mismatch");
        return;
    }
    let Some(format) = convert::format(c.format) else {
        device.report_error(WGPUErrorType_Validation, "surface format");
        return;
    };
    let Some(caps) = device.adapter.raw.surface_capabilities(&*surface.raw) else {
        device.report_error(WGPUErrorType_Validation, "surface not supported");
        return;
    };
    let mut latency = 2;
    let mut next = c.nextInChain;
    while let Some(e) = next.as_ref() {
        if e.sType == WGPUSType_SurfaceConfigurationExtras {
            latency = (*(next.cast::<WGPUSurfaceConfigurationExtras>())).desiredMaximumFrameLatency;
        }
        next = e.next;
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
        maximum_frame_latency: latency.clamp(
            *caps.maximum_frame_latency.start(),
            *caps.maximum_frame_latency.end(),
        ),
        present_mode: present_mode(c.presentMode),
        composite_alpha_mode: alpha,
        format,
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
        commands::wait_idle(old);
    }
    if old_device.as_ref().is_none_or(|old| !Arc::ptr_eq(old, &device)) {
        commands::wait_idle(&device);
    }
    let mut state = surface.state.lock();
    discard_acquired(&*surface.raw, &mut state);
    if let Some(old) = old_device.as_ref().filter(|old| !Arc::ptr_eq(old, &device)) {
        surface.raw.unconfigure(&*old.raw);
        state.device = None;
        state.config = None;
    }
    match surface.raw.configure(&*device.raw, &config) {
        Ok(()) => {
            state.config = Some(config);
            state.device = Some(device);
            state.usage = c.usage;
            state.needs_reconfigure = false;
        }
        Err(e) => {
            state.config = None;
            device.report_error(WGPUErrorType_Internal, &format!("configure surface: {e}"));
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceUnconfigure(h: WGPUSurface) {
    let surface = ref_handle::<Surface, _>(h);
    let previous = surface.state.lock().device.clone();
    if let Some(device) = previous {
        commands::wait_idle(&device);
    }
    let mut state = surface.state.lock();
    if let Some(device) = state.device.take() {
        discard_acquired(&*surface.raw, &mut state);
        surface.raw.unconfigure(&*device.raw);
    }
    state.config = None;
}

#[no_mangle]
pub unsafe extern "C" fn wgpuSurfaceGetCurrentTexture(
    surface: WGPUSurface,
    out: *mut WGPUSurfaceTexture,
) {
    let surface = clone_handle::<Surface, _>(surface);
    let mut state = surface.state.lock();
    let out = &mut *out;
    out.texture = ptr::null_mut();
    let Some(device) = state.device.clone() else {
        out.status = WGPUSurfaceGetCurrentTextureStatus_Error;
        return;
    };
    if state.needs_reconfigure {
        out.status = WGPUSurfaceGetCurrentTextureStatus_Outdated;
        return;
    }
    if state.texture.is_some() {
        device.report_error(WGPUErrorType_Validation, "surface texture already acquired");
        out.status = WGPUSurfaceGetCurrentTextureStatus_Error;
        return;
    }
    let Some(config) = state.config.as_ref() else {
        out.status = WGPUSurfaceGetCurrentTextureStatus_Error;
        return;
    };
    let queue = device.state.lock();
    match surface
        .raw
        .acquire_texture(Some(std::time::Duration::from_secs(1)), queue.fence())
    {
        Ok(acquired) => {
            out.status = if acquired.suboptimal {
                WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal
            } else {
                WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
            };
            let texture = Arc::new(Texture {
                storage: TextureStorage::Surface(SurfaceFrame {
                    raw: std::cell::UnsafeCell::new(Some(acquired.texture)),
                    surface: Arc::downgrade(&surface),
                    public_refs: std::sync::atomic::AtomicUsize::new(1),
                }),
                device: device.clone(),
                size: config.extent,
                mip_count: 1,
                sample_count: 1,
                format: config.format,
                dimension: wgt::TextureDimension::D2,
                usage: state.usage,
                states: Mutex::new(vec![wgt::TextureUses::UNINITIALIZED]),
                initialized: Mutex::new(vec![false]),
                destroyed: AtomicBool::new(false),
            });
            out.texture = arc_handle(texture.clone());
            state.texture = Some(texture);
        }
        Err(e) => {
            out.status = match e {
                hal::SurfaceError::Timeout => WGPUSurfaceGetCurrentTextureStatus_Timeout,
                hal::SurfaceError::Outdated => WGPUSurfaceGetCurrentTextureStatus_Outdated,
                hal::SurfaceError::Lost => WGPUSurfaceGetCurrentTextureStatus_Lost,
                hal::SurfaceError::Occluded => WGPUSurfaceGetCurrentTextureStatus_Occluded,
                _ => WGPUSurfaceGetCurrentTextureStatus_Error,
            };
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuSurfacePresent(h: WGPUSurface) -> WGPUStatus {
    let surface = ref_handle::<Surface, _>(h);
    let mut state = surface.state.lock();
    let Some(texture) = state.texture.take() else {
        return WGPUStatus_Error;
    };
    let Some(device) = state.device.as_ref() else {
        return WGPUStatus_Error;
    };
    let _queue = device.state.lock();
    let TextureStorage::Surface(frame) = &texture.storage else {
        return WGPUStatus_Error;
    };
    let Some(raw) = (*frame.raw.get()).take() else {
        return WGPUStatus_Error;
    };
    texture.destroyed.store(true, Ordering::Release);
    let result = device.queue.present(&*surface.raw, raw);
    drop(_queue);
    match result {
        Ok(()) => WGPUStatus_Success,
        Err(e) => {
            device.report_error(WGPUErrorType_Internal, &format!("present: {e}"));
            WGPUStatus_Error
        }
    }
}

static LOG: Mutex<(WGPULogCallback, usize)> = Mutex::new((None, 0));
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
            log::Level::Error => WGPULogLevel_Error,
            log::Level::Warn => WGPULogLevel_Warn,
            log::Level::Info => WGPULogLevel_Info,
            log::Level::Debug => WGPULogLevel_Debug,
            log::Level::Trace => WGPULogLevel_Trace,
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
pub extern "C" fn wgpuSetLogCallback(callback: WGPULogCallback, userdata: *mut std::ffi::c_void) {
    *LOG.lock() = (callback, userdata as usize);
    let _ = log::set_logger(&HAL_LOGGER);
}
#[no_mangle]
pub extern "C" fn wgpuSetLogLevel(level: u32) {
    let _ = log::set_logger(&HAL_LOGGER);
    log::set_max_level(match level {
        WGPULogLevel_Off => log::LevelFilter::Off,
        WGPULogLevel_Error => log::LevelFilter::Error,
        WGPULogLevel_Warn => log::LevelFilter::Warn,
        WGPULogLevel_Info => log::LevelFilter::Info,
        WGPULogLevel_Debug => log::LevelFilter::Debug,
        _ => log::LevelFilter::Trace,
    });
}

#[no_mangle]
pub unsafe extern "C" fn wgpuGenerateReport(h: WGPUInstance, out: *mut WGPUGlobalReport) {
    *out = WGPUGlobalReport::default();
    let list = ref_handle::<Instance, _>(h).devices.lock().clone();
    for d in list.into_iter().filter_map(|d| d.upgrade()) {
        let c = d.raw.get_internal_counters();
        let h = &mut (*out).hub;
        macro_rules! count {
            ($dst:ident,$src:ident) => {
                h.$dst.numAllocated += c.$src.read().max(0) as usize;
            };
        }
        count!(buffers, buffers);
        count!(textures, textures);
        count!(textureViews, texture_views);
        count!(bindGroups, bind_groups);
        count!(bindGroupLayouts, bind_group_layouts);
        count!(renderPipelines, render_pipelines);
        count!(computePipelines, compute_pipelines);
        count!(pipelineLayouts, pipeline_layouts);
        count!(shaderModules, shader_modules);
        count!(querySets, query_sets);
        count!(samplers, samplers);
        count!(commandBuffers, command_encoders);
    }
}

fn fill_limits(l: &wgt::Limits, out: &mut WGPULimits) {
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

fn validate_limits(request: &WGPULimits, l: &wgt::Limits) -> bool {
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
