//! Vulkan window-system integration owned by the native renderer.
//!
//! Submission completion and presentation completion are different lifetimes.
//! A frame slot owns an acquire semaphore and a maintenance1 presentation fence;
//! each swapchain image owns its own present-wait semaphore. No CPU acquire
//! fence is inserted into the ordinary frame path.
use crate::*;
use ash::{ext, khr, vk};
use ffi::*;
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
    poisoned: AtomicBool,
    native_retired: AtomicBool,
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

    /// A failed submission cannot be retried: the binary semaphore's state
    /// may be unknown. Preserve its native owners until process termination.
    pub fn mark_submission_failed(&self) {
        self.generation.poisoned.store(true, Ordering::Release);
    }

    unsafe fn discard(&self) -> Result<(), vk::Result> {
        if self.retired.swap(true, Ordering::AcqRel) {
            return Ok(());
        }
        let generation = &self.generation;
        if generation.poisoned.load(Ordering::Acquire) {
            return Err(vk::Result::ERROR_DEVICE_LOST);
        }
        // Consume whichever binary semaphore currently owns the image. This
        // rare cancellation path does not advance the renderer's timeline or
        // wait for unrelated submissions. Normal rendering never comes here.
        let fence = match generation
            .device
            .raw
            .create_fence(&vk::FenceCreateInfo::default(), None)
        {
            Ok(fence) => fence,
            Err(error) => {
                generation.poisoned.store(true, Ordering::Release);
                return Err(error);
            }
        };
        let queued = {
            let _queue = generation.device.state.lock();
            // Submission preflight and mark_submitted use this same lock.
            // A concurrent final public release must not select the acquire
            // semaphore just before a successful submission consumes it.
            if generation.poisoned.load(Ordering::Acquire) {
                generation.device.raw.destroy_fence(fence, None);
                return Err(vk::Result::ERROR_DEVICE_LOST);
            }
            let semaphore = if self.submitted() == 0 {
                generation.slots[self.slot].acquire
            } else {
                self.present_signal()
            };
            let waits = [vk::SemaphoreSubmitInfo::default()
                .semaphore(semaphore)
                .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)];
            let submits = [vk::SubmitInfo2::default().wait_semaphore_infos(&waits)];
            generation
                .device
                .raw
                .queue_submit2(generation.device.queue, &submits, fence)
        };
        if let Err(error) = queued {
            generation.poisoned.store(true, Ordering::Release);
            if error == vk::Result::ERROR_DEVICE_LOST {
                generation.device.raw.destroy_fence(fence, None);
            }
            return Err(error);
        }
        match generation
            .device
            .raw
            .wait_for_fences(&[fence], true, u64::MAX)
        {
            Ok(()) => generation.device.raw.destroy_fence(fence, None),
            Err(error) => {
                generation.poisoned.store(true, Ordering::Release);
                if error == vk::Result::ERROR_DEVICE_LOST {
                    generation.device.raw.destroy_fence(fence, None);
                }
                return Err(error);
            }
        }
        generation.maintenance.release_swapchain_images(
            &vk::ReleaseSwapchainImagesInfoEXT::default()
                .swapchain(generation.raw)
                .image_indices(&[self.image]),
        )
    }
}

impl SwapchainGeneration {
    unsafe fn create(
        surface: &Surface,
        device: Arc<Device>,
        config: &At1HalSurfaceConfiguration,
        old: Option<&Arc<Self>>,
    ) -> Result<Arc<Self>, String> {
        if !device.swapchain_enabled || !device.swapchain_maintenance1 {
            return Err("window rendering requires VK_KHR_swapchain and VK_EXT_swapchain_maintenance1 with swapchainMaintenance1; headless rendering does not".into());
        }
        if !Arc::ptr_eq(&surface.instance, &device.adapter.instance) {
            return Err("surface and device were created from different Vulkan instances".into());
        }
        let loader = &surface.instance.surface_loader;
        let physical = device.adapter.raw;
        if !loader
            .get_physical_device_surface_support(physical, device.adapter.queue_family, surface.raw)
            .map_err(|error| error.to_string())?
        {
            return Err("the selected graphics queue cannot present to this surface".into());
        }
        let caps = loader
            .get_physical_device_surface_capabilities(physical, surface.raw)
            .map_err(|error| error.to_string())?;
        let formats = loader
            .get_physical_device_surface_formats(physical, surface.raw)
            .map_err(|error| error.to_string())?;
        let modes = loader
            .get_physical_device_surface_present_modes(physical, surface.raw)
            .map_err(|error| error.to_string())?;
        let format = convert::format(config.format).ok_or("unsupported surface texture format")?;
        if !srgb_formats(&formats).contains(&config.format) {
            return Err("surface format is unavailable in the sRGB nonlinear color space".into());
        }
        if config.viewFormatCount != 0 && config.viewFormats.is_null() {
            return Err("null surface view format array".into());
        }
        if slice(config.viewFormats, config.viewFormatCount)
            .iter()
            .any(|entry| *entry != config.format)
        {
            return Err("native swapchain views use the selected surface format; format reinterpretation is unsupported".into());
        }
        let mode = present_mode(config.presentMode).ok_or("unsupported present mode")?;
        if !modes.contains(&mode) {
            return Err("requested present mode is not supported by this surface".into());
        }
        let alpha = alpha_mode(config.alphaMode, caps.supported_composite_alpha)
            .ok_or("requested composite alpha mode is not supported")?;
        let usage = convert::texture_usage(config.usage);
        if usage.is_empty() || config.usage & !usage_c(caps.supported_usage_flags) != 0 {
            return Err("surface image usage is not supported".into());
        }
        let extent = if caps.current_extent.width == u32::MAX {
            vk::Extent2D {
                width: config
                    .width
                    .clamp(caps.min_image_extent.width, caps.max_image_extent.width),
                height: config
                    .height
                    .clamp(caps.min_image_extent.height, caps.max_image_extent.height),
            }
        } else {
            caps.current_extent
        };
        if extent.width == 0 || extent.height == 0 {
            return Err("surface is minimized".into());
        }
        let latency = config.maximumFrameLatency.clamp(1, MAX_FRAME_SLOTS);
        let mut image_count = latency.saturating_add(1).max(caps.min_image_count);
        if caps.max_image_count != 0 {
            image_count = image_count.min(caps.max_image_count);
        }
        let slot_count = latency.min(image_count).max(1);
        let loader = khr::swapchain::Device::new(&surface.instance.raw, &device.raw);
        let maintenance =
            ext::swapchain_maintenance1::Device::new(&surface.instance.raw, &device.raw);
        let transform = if caps
            .supported_transforms
            .contains(vk::SurfaceTransformFlagsKHR::IDENTITY)
        {
            vk::SurfaceTransformFlagsKHR::IDENTITY
        } else {
            caps.current_transform
        };
        let old_handle = old
            .filter(|generation| !generation.native_retired.load(Ordering::Acquire))
            .map_or(vk::SwapchainKHR::null(), |generation| generation.raw);
        let create = vk::SwapchainCreateInfoKHR::default()
            .surface(surface.raw)
            .min_image_count(image_count)
            .image_format(format)
            .image_color_space(vk::ColorSpaceKHR::SRGB_NONLINEAR)
            .image_extent(extent)
            .image_array_layers(1)
            .image_usage(usage)
            .image_sharing_mode(vk::SharingMode::EXCLUSIVE)
            .pre_transform(transform)
            .composite_alpha(alpha)
            .present_mode(mode)
            .clipped(true)
            .old_swapchain(old_handle);
        // Vulkan retires oldSwapchain when this call is made, including when
        // creation of the replacement fails. Never pass that retired handle
        // as oldSwapchain a second time.
        if old_handle != vk::SwapchainKHR::null() {
            old.unwrap().native_retired.store(true, Ordering::Release);
        }
        let raw = loader
            .create_swapchain(&create, None)
            .map_err(|error| error.to_string())?;
        let mut generation = Self {
            raw,
            loader,
            maintenance,
            device,
            _surface: surface.native.clone(),
            extent,
            format,
            format_c: config.format,
            usage: config.usage,
            images: Vec::new(),
            present: Vec::new(),
            slots: Vec::new(),
            poisoned: AtomicBool::new(false),
            native_retired: AtomicBool::new(false),
        };
        generation.images = generation
            .loader
            .get_swapchain_images(raw)
            .map_err(|error| error.to_string())?;
        if generation.images.is_empty() {
            return Err("Vulkan returned a swapchain without images".into());
        }
        for _ in &generation.images {
            generation.present.push(
                generation
                    .device
                    .raw
                    .create_semaphore(&vk::SemaphoreCreateInfo::default(), None)
                    .map_err(|error| error.to_string())?,
            );
        }
        for _ in 0..slot_count {
            let acquire = generation
                .device
                .raw
                .create_semaphore(&vk::SemaphoreCreateInfo::default(), None)
                .map_err(|error| error.to_string())?;
            let fence = match generation
                .device
                .raw
                .create_fence(&vk::FenceCreateInfo::default(), None)
            {
                Ok(fence) => fence,
                Err(error) => {
                    generation.device.raw.destroy_semaphore(acquire, None);
                    return Err(error.to_string());
                }
            };
            generation.slots.push(FrameSlot {
                acquire,
                present_fence: fence,
                submission: AtomicU64::new(0),
                present_pending: AtomicBool::new(false),
            });
        }
        Ok(Arc::new(generation))
    }

    unsafe fn slot_ready(&self, index: usize, timeout: u64) -> Result<bool, vk::Result> {
        let slot = &self.slots[index];
        let submission = slot.submission.load(Ordering::Acquire);
        if submission != 0
            && self
                .device
                .raw
                .get_semaphore_counter_value(self.device.timeline)?
                < submission
        {
            if timeout == 0 {
                return Ok(false);
            }
            match self.device.raw.wait_semaphores(
                &vk::SemaphoreWaitInfo::default()
                    .semaphores(&[self.device.timeline])
                    .values(&[submission]),
                timeout,
            ) {
                Err(vk::Result::TIMEOUT) => return Ok(false),
                result => result?,
            }
        }
        if slot.present_pending.load(Ordering::Acquire) {
            if !self.device.raw.get_fence_status(slot.present_fence)? {
                if timeout == 0 {
                    return Ok(false);
                }
                match self
                    .device
                    .raw
                    .wait_for_fences(&[slot.present_fence], true, timeout)
                {
                    Err(vk::Result::TIMEOUT) => return Ok(false),
                    result => result?,
                }
            }
            self.device.raw.reset_fences(&[slot.present_fence])?;
            slot.present_pending.store(false, Ordering::Release);
        }
        Ok(true)
    }

    unsafe fn completed(&self) -> Result<bool, vk::Result> {
        if self.poisoned.load(Ordering::Acquire) {
            return Ok(false);
        }
        let completed = self
            .device
            .raw
            .get_semaphore_counter_value(self.device.timeline)?;
        for slot in &self.slots {
            if slot.submission.load(Ordering::Acquire) > completed {
                return Ok(false);
            }
            if slot.present_pending.load(Ordering::Acquire)
                && !self.device.raw.get_fence_status(slot.present_fence)?
            {
                return Ok(false);
            }
        }
        Ok(true)
    }

    unsafe fn retire(&self) -> Result<(), vk::Result> {
        let submission = self
            .slots
            .iter()
            .map(|slot| slot.submission.load(Ordering::Acquire))
            .max()
            .unwrap_or(0);
        if submission != 0 {
            self.device.raw.wait_semaphores(
                &vk::SemaphoreWaitInfo::default()
                    .semaphores(&[self.device.timeline])
                    .values(&[submission]),
                u64::MAX,
            )?;
        }
        let fences: Vec<_> = self
            .slots
            .iter()
            .filter(|slot| slot.present_pending.load(Ordering::Acquire))
            .map(|slot| slot.present_fence)
            .collect();
        if !fences.is_empty() {
            self.device.raw.wait_for_fences(&fences, true, u64::MAX)?;
        }
        Ok(())
    }

    fn quarantine(&self) {
        // A terminal driver/submission failure may leave binary ownership
        // unknown. Keeping both parents alive is safer than destroying native
        // resources still in use; the OS reclaims them when the process exits.
        std::mem::forget(self.device.clone());
        std::mem::forget(self._surface.clone());
        eprintln!("[at1-vulkan] retaining failed swapchain resources until process exit");
    }
}

impl Drop for SwapchainGeneration {
    fn drop(&mut self) {
        unsafe {
            if self.poisoned.load(Ordering::Acquire) {
                self.quarantine();
                return;
            }
            if let Err(error) = self.retire() {
                if error != vk::Result::ERROR_DEVICE_LOST {
                    self.quarantine();
                    return;
                }
            }
            for slot in &self.slots {
                self.device.raw.destroy_semaphore(slot.acquire, None);
                self.device.raw.destroy_fence(slot.present_fence, None);
            }
            for semaphore in &self.present {
                self.device.raw.destroy_semaphore(*semaphore, None);
            }
            self.loader.destroy_swapchain(self.raw, None);
        }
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

fn alpha_mode(
    value: u32,
    supported: vk::CompositeAlphaFlagsKHR,
) -> Option<vk::CompositeAlphaFlagsKHR> {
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
        (
            vk::ImageUsageFlags::TRANSFER_SRC,
            At1HalTextureUsage_CopySrc,
        ),
        (
            vk::ImageUsageFlags::TRANSFER_DST,
            At1HalTextureUsage_CopyDst,
        ),
        (
            vk::ImageUsageFlags::SAMPLED,
            At1HalTextureUsage_TextureBinding,
        ),
        (
            vk::ImageUsageFlags::STORAGE,
            At1HalTextureUsage_StorageBinding,
        ),
        (
            vk::ImageUsageFlags::COLOR_ATTACHMENT,
            At1HalTextureUsage_RenderAttachment,
        ),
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
    let Some(desc) = descriptor.as_ref() else {
        return ptr::null_mut();
    };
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
                && !desc.display.is_null()
                && desc.window != 0 =>
        {
            khr::xlib_surface::Instance::new(&instance.entry, &instance.raw).create_xlib_surface(
                &vk::XlibSurfaceCreateInfoKHR::default()
                    .dpy(desc.display.cast())
                    .window(desc.window as _),
                None,
            )
        }
        At1HalNativeSurfaceKind_Xcb
            if enabled(&instance, khr::xcb_surface::NAME)
                && !desc.display.is_null()
                && desc.window != 0
                && desc.window <= u32::MAX as u64 =>
        {
            khr::xcb_surface::Instance::new(&instance.entry, &instance.raw).create_xcb_surface(
                &vk::XcbSurfaceCreateInfoKHR::default()
                    .connection(desc.display.cast())
                    .window(desc.window as u32),
                None,
            )
        }
        At1HalNativeSurfaceKind_Wayland
            if enabled(&instance, khr::wayland_surface::NAME)
                && !desc.display.is_null()
                && !desc.surface.is_null() =>
        {
            khr::wayland_surface::Instance::new(&instance.entry, &instance.raw)
                .create_wayland_surface(
                    &vk::WaylandSurfaceCreateInfoKHR::default()
                        .display(desc.display.cast())
                        .surface(desc.surface.cast()),
                    None,
                )
        }
        _ => {
            eprintln!(
                "[at1-vulkan] unsupported or invalid native surface handle: {}",
                desc.kind
            );
            return ptr::null_mut();
        }
    };
    match result {
        Ok(raw) => {
            let native = Arc::new(NativeSurface {
                raw,
                instance: instance.clone(),
            });
            arc_handle(Arc::new(Surface {
                raw,
                instance,
                native,
                state: Mutex::default(),
            }))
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
    let Some(out) = output.as_mut() else {
        return At1HalStatus_Error;
    };
    *out = At1HalSurfaceCapabilities::default();
    if surface.is_null() || adapter.is_null() {
        return At1HalStatus_Error;
    }
    let surface = ref_handle::<Surface, _>(surface);
    let adapter = ref_handle::<Adapter, _>(adapter);
    if !Arc::ptr_eq(&surface.instance, &adapter.instance) {
        return At1HalStatus_Error;
    }
    if !adapter.swapchain_enabled || !adapter.swapchain_maintenance1 {
        eprintln!("[at1-vulkan] window rendering requires VK_EXT_swapchain_maintenance1 and its instance dependencies");
        return At1HalStatus_Error;
    }
    let loader = &surface.instance.surface_loader;
    let query = || -> Result<_, vk::Result> {
        if !loader.get_physical_device_surface_support(
            adapter.raw,
            adapter.queue_family,
            surface.raw,
        )? {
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
    let modes = modes
        .into_iter()
        .filter_map(present_c)
        .collect::<Vec<_>>()
        .into_boxed_slice();
    let alpha = [
        At1HalCompositeAlphaMode_Opaque,
        At1HalCompositeAlphaMode_Premultiplied,
        At1HalCompositeAlphaMode_Unpremultiplied,
        At1HalCompositeAlphaMode_Inherit,
    ]
    .into_iter()
    .filter(|mode| alpha_mode(*mode, caps.supported_composite_alpha).is_some())
    .collect::<Vec<_>>()
    .into_boxed_slice();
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
            drop(Box::from_raw(ptr::slice_from_raw_parts_mut(
                pointer.cast_mut(),
                count,
            )));
        }
    }
}

impl Surface {
    /// Called only when the last public texture handle is released without
    /// presentation. Internal recording/submission leases do not discard it.
    pub fn discard_if_current(&self, texture: &Arc<Texture>) {
        let mut state = self.state.lock();
        if !state
            .texture
            .as_ref()
            .is_some_and(|current| Arc::ptr_eq(current, texture))
        {
            return;
        }
        state.texture = None;
        let result = unsafe { texture.surface_frame().unwrap().discard() };
        if result.is_err() {
            state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Error;
        }
        drop(state);
        if let Err(error) = result {
            texture.device.report_error(
                At1HalErrorType_Internal,
                &format!("discard surface acquisition: {error}"),
            );
        }
    }
}

impl SurfaceState {
    unsafe fn discard_current(&mut self) -> Result<(), vk::Result> {
        if let Some(texture) = self.texture.take() {
            texture.surface_frame().unwrap().discard()?;
        }
        Ok(())
    }

    unsafe fn reap_retired(&mut self) {
        self.retired
            .retain(|generation| match generation.completed() {
                Ok(completed) => !completed,
                Err(vk::Result::ERROR_DEVICE_LOST) => false,
                Err(_) => true,
            });
    }
}

impl Drop for Surface {
    fn drop(&mut self) {
        // SurfaceFrame contains a weak reference to this owner. Native image
        // and VkSurfaceKHR lifetime remains in its generation until all views
        // and queue submissions have released their leases.
        let state = self.state.get_mut();
        unsafe {
            if let Err(error) = state.discard_current() {
                eprintln!("[at1-vulkan] surface teardown: {error}");
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceConfigure(
    surface: At1HalSurface,
    configuration: *const At1HalSurfaceConfiguration,
) {
    if surface.is_null() {
        return;
    }
    let Some(config) = configuration.as_ref() else {
        return;
    };
    if config.device.is_null() {
        return;
    }
    let surface = ref_handle::<Surface, _>(surface);
    let device = clone_handle::<Device, _>(config.device);
    let mut state = surface.state.lock();
    state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Error;
    if let Err(error) = state.discard_current() {
        drop(state);
        device.report_error(
            At1HalErrorType_Internal,
            &format!("reconfigure surface: {error}"),
        );
        return;
    }
    state.reap_retired();
    if config.width == 0 || config.height == 0 {
        // Minimize does not manufacture a 1x1 swapchain or repeatedly churn
        // its allocations. The dormant generation can seed restoration.
        state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Occluded;
        return;
    }
    if let Some(old) = &state.generation {
        if !Arc::ptr_eq(&old.device, &device) {
            if Arc::strong_count(old) != 1 {
                drop(state);
                device.report_error(
                    At1HalErrorType_Validation,
                    "release old surface views and submissions before changing the Vulkan device",
                );
                return;
            }
            // A swapchain from another VkDevice cannot be passed as
            // oldSwapchain. Exact timeline/present retirement precedes its
            // destruction; ordinary same-device resizing never waits here.
            state.generation = None;
        }
    }
    match SwapchainGeneration::create(surface, device.clone(), config, state.generation.as_ref()) {
        Ok(generation) => {
            if let Some(old) = state.generation.replace(generation) {
                state.retired.push(old);
            }
            state.next_slot = 0;
            state.unavailable = 0;
            state.reap_retired();
        }
        Err(message) => {
            // The current extent can become zero independently of the
            // requested window size (for example during a Win32 minimize).
            if message == "surface is minimized" {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Occluded;
            }
            drop(state);
            device.report_error(
                At1HalErrorType_Validation,
                &format!("configure swapchain: {message}"),
            );
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceUnconfigure(surface: At1HalSurface) {
    if surface.is_null() {
        return;
    }
    let surface = ref_handle::<Surface, _>(surface);
    let mut state = surface.state.lock();
    state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Error;
    if let Err(error) = state.discard_current() {
        eprintln!("[at1-vulkan] unconfigure surface: {error}");
    }
    state.reap_retired();
    // Keep the dormant generation while external views still own it, so a
    // subsequent configure can retire its native handle through oldSwapchain.
    // With no external leases it can be destroyed immediately and precisely.
    if state
        .generation
        .as_ref()
        .is_some_and(|generation| Arc::strong_count(generation) == 1)
    {
        state.generation = None;
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceGetCurrentTexture(
    surface: At1HalSurface,
    wait: At1HalBool,
    output: *mut At1HalSurfaceTexture,
) {
    let Some(out) = output.as_mut() else { return };
    out.texture = ptr::null_mut();
    out.status = At1HalSurfaceGetCurrentTextureStatus_Error;
    if surface.is_null() {
        return;
    }
    let surface = clone_handle::<Surface, _>(surface);
    let mut state = if wait == 0 {
        let Some(state) = surface.state.try_lock() else {
            out.status = At1HalSurfaceGetCurrentTextureStatus_Timeout;
            return;
        };
        state
    } else {
        surface.state.lock()
    };
    if state.unavailable != 0 {
        out.status = state.unavailable;
        return;
    }
    let Some(generation) = state.generation.clone() else {
        return;
    };
    if generation.device.lost.load(Ordering::Acquire) {
        return;
    }
    if state.texture.is_some() {
        drop(state);
        generation.device.report_error(
            At1HalErrorType_Validation,
            "surface image is already acquired",
        );
        return;
    }
    state.reap_retired();
    let slot = state.next_slot;
    let timeout = if wait == 0 { 0 } else { ACQUIRE_TIMEOUT_NS };
    match generation.slot_ready(slot, timeout) {
        Ok(true) => {}
        Ok(false) => {
            out.status = At1HalSurfaceGetCurrentTextureStatus_Timeout;
            return;
        }
        Err(error) => {
            drop(state);
            if error == vk::Result::ERROR_DEVICE_LOST {
                generation
                    .device
                    .device_lost("device lost during surface frame admission");
            } else {
                generation.device.report_error(
                    At1HalErrorType_Internal,
                    &format!("surface frame admission: {error}"),
                );
            }
            return;
        }
    }
    match generation.loader.acquire_next_image(
        generation.raw,
        timeout,
        generation.slots[slot].acquire,
        vk::Fence::null(),
    ) {
        Ok((image, suboptimal)) => {
            if image as usize >= generation.images.len() {
                generation.poisoned.store(true, Ordering::Release);
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Error;
                drop(state);
                generation
                    .device
                    .device_lost("driver returned an invalid swapchain image index");
                return;
            }
            let texture = Arc::new(Texture {
                raw: generation.images[image as usize],
                device: generation.device.clone(),
                size: vk::Extent3D {
                    width: generation.extent.width,
                    height: generation.extent.height,
                    depth: 1,
                },
                mip_count: 1,
                sample_count: 1,
                format: generation.format,
                format_c: generation.format_c,
                usage: generation.usage,
                view_formats: vec![generation.format],
                states: UnsafeCell::new(vec![TextureState::NEW]),
                storage: TextureStorage::Surface(SurfaceFrame {
                    surface: Arc::downgrade(&surface),
                    public_refs: AtomicUsize::new(1),
                    retired: AtomicBool::new(false),
                    generation: generation.clone(),
                    image,
                    slot,
                    acquire_consumed: AtomicBool::new(false),
                    submission: AtomicU64::new(0),
                }),
            });
            state.next_slot = (slot + 1) % generation.slots.len();
            out.texture = arc_handle(texture.clone());
            state.texture = Some(texture);
            out.status = if suboptimal {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Outdated;
                At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal
            } else {
                At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal
            };
        }
        Err(error) => {
            out.status = match error {
                vk::Result::TIMEOUT | vk::Result::NOT_READY => {
                    At1HalSurfaceGetCurrentTextureStatus_Timeout
                }
                vk::Result::ERROR_OUT_OF_DATE_KHR => {
                    state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Outdated;
                    At1HalSurfaceGetCurrentTextureStatus_Outdated
                }
                vk::Result::ERROR_SURFACE_LOST_KHR => {
                    state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Lost;
                    At1HalSurfaceGetCurrentTextureStatus_Lost
                }
                _ => At1HalSurfaceGetCurrentTextureStatus_Error,
            };
            drop(state);
            if error == vk::Result::ERROR_DEVICE_LOST {
                generation
                    .device
                    .device_lost("device lost during Vulkan image acquisition");
            } else if out.status == At1HalSurfaceGetCurrentTextureStatus_Error {
                generation
                    .device
                    .report_error(At1HalErrorType_Internal, &format!("acquire image: {error}"));
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfacePresent(surface: At1HalSurface) -> At1HalStatus {
    if surface.is_null() {
        return At1HalStatus_Error;
    }
    let surface = ref_handle::<Surface, _>(surface);
    let mut state = surface.state.lock();
    let Some(texture) = state.texture.as_ref().cloned() else {
        return At1HalStatus_Error;
    };
    let frame = texture.surface_frame().unwrap();
    let generation = &frame.generation;
    if frame.submitted() == 0 || frame.retired.load(Ordering::Acquire) {
        drop(state);
        generation.device.report_error(
            At1HalErrorType_Validation,
            "present requires exactly one successful native submission using the acquired image",
        );
        return At1HalStatus_Error;
    }
    let slot = &generation.slots[frame.slot];
    let semaphores = [frame.present_signal()];
    let swapchains = [generation.raw];
    let indices = [frame.image];
    let fences = [slot.present_fence];
    let mut present_fences = vk::SwapchainPresentFenceInfoEXT::default().fences(&fences);
    let present = vk::PresentInfoKHR::default()
        .wait_semaphores(&semaphores)
        .swapchains(&swapchains)
        .image_indices(&indices)
        .push_next(&mut present_fences);
    let result = {
        let _queue = generation.device.state.lock();
        generation
            .loader
            .queue_present(generation.device.queue, &present)
    };
    match result {
        Ok(suboptimal) => {
            slot.present_pending.store(true, Ordering::Release);
            frame.retired.store(true, Ordering::Release);
            state.texture = None;
            if suboptimal {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Outdated;
            }
            At1HalStatus_Success
        }
        Err(vk::Result::ERROR_OUT_OF_DATE_KHR | vk::Result::ERROR_SURFACE_LOST_KHR) => {
            // These rejected presentation requests still enqueue their
            // semaphore waits and present-fence signal. Ownership was released.
            slot.present_pending.store(true, Ordering::Release);
            frame.retired.store(true, Ordering::Release);
            state.texture = None;
            if result == Err(vk::Result::ERROR_OUT_OF_DATE_KHR) {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Outdated;
                At1HalStatus_Outdated
            } else {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Lost;
                At1HalStatus_SurfaceLost
            }
        }
        Err(error) => {
            state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Error;
            state.texture = None;
            if matches!(
                error,
                vk::Result::ERROR_OUT_OF_HOST_MEMORY | vk::Result::ERROR_OUT_OF_DEVICE_MEMORY
            ) {
                // Vulkan guarantees these failures leave the objects and
                // synchronization primitives unchanged: consume the signal
                // and release the acquired image without waiting on a fence
                // that was never enqueued by QueuePresent.
                if frame.discard().is_err() {
                    generation.poisoned.store(true, Ordering::Release);
                }
            } else {
                frame.mark_submission_failed();
                frame.retired.store(true, Ordering::Release);
            }
            drop(state);
            if error == vk::Result::ERROR_DEVICE_LOST {
                generation
                    .device
                    .device_lost("device lost during Vulkan presentation");
            } else {
                generation
                    .device
                    .report_error(At1HalErrorType_Internal, &format!("present image: {error}"));
            }
            At1HalStatus_Error
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalSurfaceRelease(surface: At1HalSurface) {
    release::<Surface, _>(surface)
}
