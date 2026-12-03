//! Vulkan window-system integration owned by the native renderer.
//!
//! Submission completion and presentation completion are different lifetimes.
//! A frame slot owns an acquire semaphore and a maintenance1 presentation fence;
//! each swapchain image owns its own present-wait semaphore. No CPU acquire
//! fence is inserted into the ordinary frame path.
use crate::*;
use ash::{ext, khr, vk};
use std::{
    cell::UnsafeCell,
    ffi::CStr,
    ptr,
    sync::{
        atomic::{AtomicU64, AtomicUsize},
        Weak,
    },
};

const ACQUIRE_TIMEOUT_NS: u64 = 1_000_000_000;
const MAX_FRAME_SLOTS: u32 = 8;

/// Kept by swapchain generations as well as the public surface. Outstanding
/// views may outlive unconfigure, but can never outlive their native surface.
struct NativeSurface {
    raw: vk::SurfaceKHR,
    instance: Arc<Instance>,
}

impl Drop for NativeSurface {
    fn drop(&mut self) {
        unsafe { self.instance.surface_loader.destroy_surface(self.raw, None) }
    }
}

pub(crate) struct Surface {
    pub raw: vk::SurfaceKHR,
    pub instance: Arc<Instance>,
    native: Arc<NativeSurface>,
    state: Mutex<SurfaceState>,
}

struct SurfaceState {
    generation: Option<Arc<SwapchainGeneration>>,
    // Keep an old generation until its present fences complete. Old texture
    // views additionally keep their own generation alive through Arc leases.
    retired: Vec<Arc<SwapchainGeneration>>,
    texture: Option<Arc<Texture>>,
    next_slot: usize,
    unavailable: u32,
}

impl Default for SurfaceState {
    fn default() -> Self {
        Self {
            generation: None,
            retired: Vec::new(),
            texture: None,
            next_slot: 0,
            unavailable: At1HalSurfaceGetCurrentTextureStatus_Error,
        }
    }
}

struct FrameSlot {
    acquire: vk::Semaphore,
    present_fence: vk::Fence,
    submission: AtomicU64,
    present_pending: AtomicBool,
}

struct SwapchainGeneration {
    raw: vk::SwapchainKHR,
    loader: khr::swapchain::Device,
    maintenance: ext::swapchain_maintenance1::Device,
    device: Arc<Device>,
    _surface: Arc<NativeSurface>,
    extent: vk::Extent2D,
    format: vk::Format,
    format_c: u32,
    usage: u64,
    images: Vec<vk::Image>,
    present: Vec<vk::Semaphore>,
    slots: Vec<FrameSlot>,
}

/// The renderer submits all commands using an acquired image in one queue
/// submission. Multiple command buffers in that submission are permitted.
/// commands.rs deduplicates this frame, waits its acquisition once, transitions
/// it to PRESENT_SRC_KHR and signals present_signal() at the end of the batch.
pub(crate) struct SurfaceFrame {
    pub surface: Weak<Surface>,
    pub public_refs: AtomicUsize,
    pub retired: AtomicBool,
    generation: Arc<SwapchainGeneration>,
    image: u32,
    slot: usize,
    acquire_consumed: AtomicBool,
    submission: AtomicU64,
}

impl SurfaceFrame {
    pub fn acquire_wait(&self) -> Option<vk::Semaphore> {
        (!self.acquire_consumed.swap(true, Ordering::AcqRel))
            .then_some(self.generation.slots[self.slot].acquire)
    }

    pub fn present_signal(&self) -> vk::Semaphore {
        self.generation.present[self.image as usize]
    }

    pub fn submitted(&self) -> u64 {
        self.submission.load(Ordering::Acquire)
    }

    pub fn mark_submitted(&self, index: u64) {
        debug_assert_ne!(index, 0);
        debug_assert_eq!(self.submitted(), 0);
        self.generation.slots[self.slot]
            .submission
            .store(index, Ordering::Release);
        self.submission.store(index, Ordering::Release);
    }
}

fn enabled(instance: &Instance, extension: &'static CStr) -> bool {
    instance.enabled_extensions.contains(&extension)
}

fn present_mode(value: u32) -> Option<vk::PresentModeKHR> {
    Some(match value {
        At1HalPresentMode_Undefined | At1HalPresentMode_Fifo => vk::PresentModeKHR::FIFO,
        At1HalPresentMode_FifoRelaxed => vk::PresentModeKHR::FIFO_RELAXED,
        At1HalPresentMode_Immediate => vk::PresentModeKHR::IMMEDIATE,
        At1HalPresentMode_Mailbox => vk::PresentModeKHR::MAILBOX,
        _ => return None,
    })
}

fn present_c(value: vk::PresentModeKHR) -> Option<u32> {
    Some(match value {
        vk::PresentModeKHR::FIFO => At1HalPresentMode_Fifo,
        vk::PresentModeKHR::FIFO_RELAXED => At1HalPresentMode_FifoRelaxed,
        vk::PresentModeKHR::IMMEDIATE => At1HalPresentMode_Immediate,
        vk::PresentModeKHR::MAILBOX => At1HalPresentMode_Mailbox,
        _ => return None,
    })
}

fn alpha_mode(value: u32, supported: vk::CompositeAlphaFlagsKHR) -> Option<vk::CompositeAlphaFlagsKHR> {
    if value == At1HalCompositeAlphaMode_Auto {
        return [
            vk::CompositeAlphaFlagsKHR::OPAQUE,
            vk::CompositeAlphaFlagsKHR::INHERIT,
            vk::CompositeAlphaFlagsKHR::PRE_MULTIPLIED,
            vk::CompositeAlphaFlagsKHR::POST_MULTIPLIED,
        ]
        .into_iter()
        .find(|mode| supported.contains(*mode));
    }
    let mode = match value {
        At1HalCompositeAlphaMode_Opaque => vk::CompositeAlphaFlagsKHR::OPAQUE,
        At1HalCompositeAlphaMode_Premultiplied => vk::CompositeAlphaFlagsKHR::PRE_MULTIPLIED,
        At1HalCompositeAlphaMode_Unpremultiplied => vk::CompositeAlphaFlagsKHR::POST_MULTIPLIED,
        At1HalCompositeAlphaMode_Inherit => vk::CompositeAlphaFlagsKHR::INHERIT,
        _ => return None,
    };
    supported.contains(mode).then_some(mode)
}

fn usage_c(flags: vk::ImageUsageFlags) -> u64 {
    let mut usage = 0;
    for (flag, bit) in [
        (vk::ImageUsageFlags::TRANSFER_SRC, At1HalTextureUsage_CopySrc),
        (vk::ImageUsageFlags::TRANSFER_DST, At1HalTextureUsage_CopyDst),
        (vk::ImageUsageFlags::SAMPLED, At1HalTextureUsage_TextureBinding),
        (vk::ImageUsageFlags::STORAGE, At1HalTextureUsage_StorageBinding),
        (vk::ImageUsageFlags::COLOR_ATTACHMENT, At1HalTextureUsage_RenderAttachment),
    ] {
        if flags.contains(flag) {
            usage |= bit;
        }
    }
    usage
}

fn srgb_formats(formats: &[vk::SurfaceFormatKHR]) -> Vec<u32> {
    let mut result = Vec::new();
    for entry in formats {
        if entry.color_space != vk::ColorSpaceKHR::SRGB_NONLINEAR {
            continue;
        }
        if entry.format == vk::Format::UNDEFINED {
            result.extend([
                At1HalTextureFormat_BGRA8Unorm,
                At1HalTextureFormat_BGRA8UnormSrgb,
                At1HalTextureFormat_RGBA8Unorm,
                At1HalTextureFormat_RGBA8UnormSrgb,
            ]);
        } else {
            let format = convert::format_c(entry.format);
            if format != At1HalTextureFormat_Undefined {
                result.push(format);
            }
        }
    }
    result.sort_unstable();
    result.dedup();
    result
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCreateSurface(
    context: At1HalContext,
    descriptor: *const At1HalSurfaceDescriptor,
) -> At1HalSurface {
    if context.is_null() {
        return ptr::null_mut();
    }
    let Some(desc) = descriptor.as_ref() else { return ptr::null_mut() };
    let instance = clone_handle::<Instance, _>(context);
    if !enabled(&instance, khr::surface::NAME) {
        eprintln!("[at1-vulkan] VK_KHR_surface is not enabled");
        return ptr::null_mut();
    }
    let result = match desc.kind {
        At1HalNativeSurfaceKind_Win32
            if enabled(&instance, khr::win32_surface::NAME) && !desc.surface.is_null() =>
        {
            khr::win32_surface::Instance::new(&instance.entry, &instance.raw).create_win32_surface(
                &vk::Win32SurfaceCreateInfoKHR::default()
                    .hinstance(desc.display as _)
                    .hwnd(desc.surface as _),
                None,
            )
        }
        At1HalNativeSurfaceKind_Xlib
            if enabled(&instance, khr::xlib_surface::NAME)
                && !desc.display.is_null() && desc.window != 0 =>
        {
            khr::xlib_surface::Instance::new(&instance.entry, &instance.raw).create_xlib_surface(
                &vk::XlibSurfaceCreateInfoKHR::default()
                    .dpy(desc.display.cast()).window(desc.window as _),
                None,
            )
        }
        At1HalNativeSurfaceKind_Xcb
            if enabled(&instance, khr::xcb_surface::NAME)
                && !desc.display.is_null() && desc.window != 0 && desc.window <= u32::MAX as u64 =>
        {
            khr::xcb_surface::Instance::new(&instance.entry, &instance.raw).create_xcb_surface(
                &vk::XcbSurfaceCreateInfoKHR::default()
                    .connection(desc.display.cast()).window(desc.window as u32),
                None,
            )
        }
        At1HalNativeSurfaceKind_Wayland
            if enabled(&instance, khr::wayland_surface::NAME)
                && !desc.display.is_null() && !desc.surface.is_null() =>
        {
            khr::wayland_surface::Instance::new(&instance.entry, &instance.raw).create_wayland_surface(
                &vk::WaylandSurfaceCreateInfoKHR::default()
                    .display(desc.display.cast()).surface(desc.surface.cast()),
                None,
            )
        }
        _ => {
            eprintln!("[at1-vulkan] unsupported or invalid native surface handle: {}", desc.kind);
            return ptr::null_mut();
        }
    };
    match result {
        Ok(raw) => {
            let native = Arc::new(NativeSurface { raw, instance: instance.clone() });
            arc_handle(Arc::new(Surface { raw, instance, native, state: Mutex::default() }))
        }
        Err(error) => {
            eprintln!("[at1-vulkan] creating surface: {error}");
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceGetCapabilities(
    surface: At1HalSurface,
    adapter: At1HalAdapter,
    output: *mut At1HalSurfaceCapabilities,
) -> At1HalStatus {
    let Some(out) = output.as_mut() else { return At1HalStatus_Error };
    *out = At1HalSurfaceCapabilities::default();
    if surface.is_null() || adapter.is_null() {
        return At1HalStatus_Error;
    }
    let surface = ref_handle::<Surface, _>(surface);
    let adapter = ref_handle::<Adapter, _>(adapter);
    if !Arc::ptr_eq(&surface.instance, &adapter.instance) {
        return At1HalStatus_Error;
    }
    let loader = &surface.instance.surface_loader;
    let query = || -> Result<_, vk::Result> {
        if !loader.get_physical_device_surface_support(adapter.raw, adapter.queue_family, surface.raw)? {
            return Err(vk::Result::ERROR_INITIALIZATION_FAILED);
        }
        Ok((
            loader.get_physical_device_surface_capabilities(adapter.raw, surface.raw)?,
            loader.get_physical_device_surface_formats(adapter.raw, surface.raw)?,
            loader.get_physical_device_surface_present_modes(adapter.raw, surface.raw)?,
        ))
    };
    let (caps, formats, modes) = match query() {
        Ok(result) => result,
        Err(error) => {
            eprintln!("[at1-vulkan] surface capabilities: {error}");
            return At1HalStatus_Error;
        }
    };
    let formats = srgb_formats(&formats).into_boxed_slice();
    let modes = modes.into_iter().filter_map(present_c).collect::<Vec<_>>().into_boxed_slice();
    let alpha = [
        At1HalCompositeAlphaMode_Opaque,
        At1HalCompositeAlphaMode_Premultiplied,
        At1HalCompositeAlphaMode_Unpremultiplied,
        At1HalCompositeAlphaMode_Inherit,
    ].into_iter().filter(|mode| alpha_mode(*mode, caps.supported_composite_alpha).is_some())
        .collect::<Vec<_>>().into_boxed_slice();
    if formats.is_empty() || modes.is_empty() || alpha.is_empty() {
        return At1HalStatus_Error;
    }
    out.usages = usage_c(caps.supported_usage_flags);
    out.formatCount = formats.len();
    out.formats = Box::into_raw(formats).cast();
    out.presentModeCount = modes.len();
    out.presentModes = Box::into_raw(modes).cast();
    out.alphaModeCount = alpha.len();
    out.alphaModes = Box::into_raw(alpha).cast();
    At1HalStatus_Success
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceCapabilitiesFreeMembers(caps: At1HalSurfaceCapabilities) {
    for (pointer, count) in [
        (caps.formats, caps.formatCount),
        (caps.presentModes, caps.presentModeCount),
        (caps.alphaModes, caps.alphaModeCount),
    ] {
        if !pointer.is_null() {
            drop(Box::from_raw(ptr::slice_from_raw_parts_mut(pointer.cast_mut(), count)));
        }
    }
}
