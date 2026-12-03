//! Vulkan window-system integration owned by the native renderer.
//!
//! Submission completion and presentation completion are different lifetimes.
//! Each swapchain image owns its own present-wait semaphore. Frame slots own
//! acquire semaphores and, when supported, maintenance1 presentation fences.
//! Without maintenance1, reacquisition and its submission completion retire
//! older swapchains; no CPU acquire fence is added to the ordinary frame path.
use crate::*;
use ash::{ext, khr, vk, vk::TaggedStructure};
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
    // Keep old generations until present fences or a successor's completed
    // reacquisition prove retirement. Views also retain their Arc leases.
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

enum SwapchainMaintenance {
    Unavailable,
    Khr(khr::swapchain_maintenance1::Device),
    Ext(ext::swapchain_maintenance1::Device),
}

impl SwapchainMaintenance {
    fn new(instance: &ash::Instance, device: &Device) -> Self {
        if !device.swapchain_maintenance1 {
            Self::Unavailable
        } else if device.swapchain_maintenance1_khr {
            Self::Khr(khr::swapchain_maintenance1::Device::load(
                instance,
                &device.raw,
            ))
        } else {
            Self::Ext(ext::swapchain_maintenance1::Device::load(
                instance,
                &device.raw,
            ))
        }
    }

    fn supported(&self) -> bool {
        !matches!(self, Self::Unavailable)
    }

    unsafe fn release_images(
        &self,
        info: &vk::ReleaseSwapchainImagesInfoKHR<'_>,
    ) -> Result<(), vk::Result> {
        match self {
            Self::Unavailable => Err(vk::Result::ERROR_EXTENSION_NOT_PRESENT),
            Self::Khr(loader) => {
                match (loader.fp().release_swapchain_images_khr)(loader.device(), info) {
                    vk::Result::SUCCESS => Ok(()),
                    error => Err(error),
                }
            }
            Self::Ext(loader) => loader.release_swapchain_images(info),
        }
    }
}

struct SwapchainGeneration {
    raw: vk::SwapchainKHR,
    loader: khr::swapchain::Device,
    maintenance: SwapchainMaintenance,
    device: Arc<Device>,
    _surface: Arc<NativeSurface>,
    extent: vk::Extent2D,
    format: vk::Format,
    format_c: u32,
    usage: u64,
    images: Vec<vk::Image>,
    views: Vec<vk::ImageView>,
    present: Vec<vk::Semaphore>,
    presented: Vec<AtomicBool>,
    // A timeline signal after waiting a reacquired, previously presented
    // image proves that this generation has finished at least one present.
    // That also releases its predecessor swapchains on the same surface.
    reacquire_submission: AtomicU64,
    predecessors_complete: AtomicBool,
    presentation_retired: AtomicBool,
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
    reacquired_present: bool,
}

impl SurfaceFrame {
    /// The generation keeps this native view alive across image acquisitions;
    /// each HAL view still leases its own acquisition and its generation.
    pub fn default_view(&self) -> Option<vk::ImageView> {
        self.generation.views.get(self.image as usize).copied()
    }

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
        if self.reacquired_present && !self.generation.maintenance.supported() {
            let _ = self.generation.reacquire_submission.compare_exchange(
                0,
                index,
                Ordering::AcqRel,
                Ordering::Acquire,
            );
        }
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
        if !generation.maintenance.supported() {
            let result = self.discard_by_present();
            if result.is_err() {
                generation.poisoned.store(true, Ordering::Release);
            }
            return result;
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
        generation.maintenance.release_images(
            &vk::ReleaseSwapchainImagesInfoKHR::default()
                .swapchain(generation.raw)
                .image_indices(&[self.image]),
        )
    }

    /// Core WSI cannot release an acquired image without presenting it. Return
    /// it with a minimal present instead: preserve a previously presented
    /// image, or initialize a new writable image before making it visible.
    /// The rare cancellation submit is waited locally, never with queue idle.
    unsafe fn discard_by_present(&self) -> Result<(), vk::Result> {
        let generation = &self.generation;
        let device = &generation.device;
        let work = {
            let _queue = device.state.lock();
            if generation.poisoned.load(Ordering::Acquire) {
                return Err(vk::Result::ERROR_DEVICE_LOST);
            }
            if self.submitted() != 0 {
                None
            } else {
                let pool = device.raw.create_command_pool(
                    &vk::CommandPoolCreateInfo::default()
                        .queue_family_index(device.adapter.queue_family)
                        .flags(vk::CommandPoolCreateFlags::TRANSIENT),
                    None,
                )?;
                let fence = match device
                    .raw
                    .create_fence(&vk::FenceCreateInfo::default(), None)
                {
                    Ok(fence) => fence,
                    Err(error) => {
                        device.raw.destroy_command_pool(pool, None);
                        return Err(error);
                    }
                };
                let mut attempted_submit = false;
                let submitted = (|| {
                    let command = device.raw.allocate_command_buffers(
                        &vk::CommandBufferAllocateInfo::default()
                            .command_pool(pool)
                            .level(vk::CommandBufferLevel::PRIMARY)
                            .command_buffer_count(1),
                    )?[0];
                    device.raw.begin_command_buffer(
                        command,
                        &vk::CommandBufferBeginInfo::default()
                            .flags(vk::CommandBufferUsageFlags::ONE_TIME_SUBMIT),
                    )?;
                    if !self.reacquired_present {
                        self.initialize_discarded_image(command);
                    }
                    device.raw.end_command_buffer(command)?;
                    let waits = [vk::SemaphoreSubmitInfo::default()
                        .semaphore(generation.slots[self.slot].acquire)
                        .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)];
                    let signals = [vk::SemaphoreSubmitInfo::default()
                        .semaphore(self.present_signal())
                        .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)];
                    let commands = [vk::CommandBufferSubmitInfo::default().command_buffer(command)];
                    attempted_submit = true;
                    device.raw.queue_submit2(
                        device.queue,
                        &[vk::SubmitInfo2::default()
                            .wait_semaphore_infos(&waits)
                            .command_buffer_infos(&commands)
                            .signal_semaphore_infos(&signals)],
                        fence,
                    )
                })();
                if let Err(error) = submitted {
                    generation.poisoned.store(true, Ordering::Release);
                    if !attempted_submit || error == vk::Result::ERROR_DEVICE_LOST {
                        device.raw.destroy_fence(fence, None);
                        device.raw.destroy_command_pool(pool, None);
                    }
                    // Otherwise retain the handles with the poisoned device:
                    // a failed submit leaves native ownership uncertain.
                    return Err(error);
                }
                Some((pool, fence))
            }
        };
        if let Some((pool, fence)) = work {
            if let Err(error) = device.raw.wait_for_fences(&[fence], true, u64::MAX) {
                generation.poisoned.store(true, Ordering::Release);
                if error == vk::Result::ERROR_DEVICE_LOST {
                    device.raw.destroy_fence(fence, None);
                    device.raw.destroy_command_pool(pool, None);
                }
                return Err(error);
            }
            device.raw.destroy_fence(fence, None);
            device.raw.destroy_command_pool(pool, None);
            if self.reacquired_present {
                generation
                    .predecessors_complete
                    .store(true, Ordering::Release);
            }
        }
        match self.queue_present() {
            Ok(_) | Err(vk::Result::ERROR_OUT_OF_DATE_KHR | vk::Result::ERROR_SURFACE_LOST_KHR) => {
                Ok(())
            }
            Err(error) => {
                generation.poisoned.store(true, Ordering::Release);
                Err(error)
            }
        }
    }

    unsafe fn initialize_discarded_image(&self, command: vk::CommandBuffer) {
        let generation = &self.generation;
        let raw = &generation.device.raw;
        let range = vk::ImageSubresourceRange::default()
            .aspect_mask(vk::ImageAspectFlags::COLOR)
            .level_count(1)
            .layer_count(1);
        let transfer = generation.usage & At1HalTextureUsage_CopyDst != 0;
        let attachment = generation.usage & At1HalTextureUsage_RenderAttachment != 0;
        let (layout, stage, access) = if transfer {
            (
                vk::ImageLayout::TRANSFER_DST_OPTIMAL,
                vk::PipelineStageFlags2::CLEAR,
                vk::AccessFlags2::TRANSFER_WRITE,
            )
        } else if attachment {
            (
                vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL,
                vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT,
                vk::AccessFlags2::COLOR_ATTACHMENT_WRITE,
            )
        } else {
            // Read-only swapchain usages have no initialization operation.
            (
                vk::ImageLayout::PRESENT_SRC_KHR,
                vk::PipelineStageFlags2::NONE,
                vk::AccessFlags2::NONE,
            )
        };
        let barrier = vk::ImageMemoryBarrier2::default()
            .dst_stage_mask(stage)
            .dst_access_mask(access)
            .old_layout(vk::ImageLayout::UNDEFINED)
            .new_layout(layout)
            .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .image(generation.images[self.image as usize])
            .subresource_range(range);
        raw.cmd_pipeline_barrier2(
            command,
            &vk::DependencyInfo::default().image_memory_barriers(&[barrier]),
        );
        let black = vk::ClearColorValue {
            float32: [0.0, 0.0, 0.0, 1.0],
        };
        if transfer {
            raw.cmd_clear_color_image(
                command,
                generation.images[self.image as usize],
                layout,
                &black,
                &[range],
            );
        } else if attachment {
            let attachments = [vk::RenderingAttachmentInfo::default()
                .image_view(generation.views[self.image as usize])
                .image_layout(layout)
                .load_op(vk::AttachmentLoadOp::CLEAR)
                .store_op(vk::AttachmentStoreOp::STORE)
                .clear_value(vk::ClearValue { color: black })];
            raw.cmd_begin_rendering(
                command,
                &vk::RenderingInfo::default()
                    .render_area(vk::Rect2D {
                        offset: vk::Offset2D::default(),
                        extent: generation.extent,
                    })
                    .layer_count(1)
                    .color_attachments(&attachments),
            );
            raw.cmd_end_rendering(command);
        }
        if transfer || attachment {
            let barrier = barrier
                .src_stage_mask(stage)
                .src_access_mask(access)
                .dst_stage_mask(vk::PipelineStageFlags2::NONE)
                .dst_access_mask(vk::AccessFlags2::NONE)
                .old_layout(layout)
                .new_layout(vk::ImageLayout::PRESENT_SRC_KHR);
            raw.cmd_pipeline_barrier2(
                command,
                &vk::DependencyInfo::default().image_memory_barriers(&[barrier]),
            );
        }
    }

    unsafe fn queue_present(&self) -> Result<bool, vk::Result> {
        let generation = &self.generation;
        let slot = &generation.slots[self.slot];
        let semaphores = [self.present_signal()];
        let swapchains = [generation.raw];
        let indices = [self.image];
        let fences = [slot.present_fence];
        let mut present_fences = vk::SwapchainPresentFenceInfoKHR::default().fences(&fences);
        let mut present = vk::PresentInfoKHR::default()
            .wait_semaphores(&semaphores)
            .swapchains(&swapchains)
            .image_indices(&indices);
        if generation.maintenance.supported() {
            present = present.push(&mut present_fences);
        }
        let _queue = generation.device.state.lock();
        trace_vulkan(format_args!(
            "begin vkQueuePresentKHR image={} slot={} submission={}",
            self.image, self.slot, self.submitted()
        ));
        let result = generation
            .loader
            .queue_present(generation.device.queue, &present);
        trace_vulkan(format_args!("end vkQueuePresentKHR result={result:?}"));
        if matches!(
            result,
            Ok(_) | Err(vk::Result::ERROR_OUT_OF_DATE_KHR | vk::Result::ERROR_SURFACE_LOST_KHR)
        ) {
            // These errors also enqueue semaphore waits and, when supplied,
            // the maintenance fence. Only terminal failures leave ownership unknown.
            slot.present_pending
                .store(generation.maintenance.supported(), Ordering::Release);
            generation.presented[self.image as usize].store(true, Ordering::Release);
        }
        result
    }
}

impl SwapchainGeneration {
    unsafe fn create(
        surface: &Surface,
        device: Arc<Device>,
        config: &At1HalSurfaceConfiguration,
        old: Option<&Arc<Self>>,
    ) -> Result<Arc<Self>, String> {
        if !device.swapchain_enabled {
            return Err(
                "window rendering requires VK_KHR_swapchain; headless rendering does not".into(),
            );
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
        let loader = khr::swapchain::Device::load(&surface.instance.raw, &device.raw);
        let maintenance = SwapchainMaintenance::new(&surface.instance.raw, &device);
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
        trace_vulkan(format_args!(
            "begin vkCreateSwapchainKHR extent={}x{} mode={:?} format={:?} images={} usage={:?}",
            extent.width, extent.height, mode, format, image_count, usage
        ));
        let result = loader.create_swapchain(&create, None);
        trace_vulkan(format_args!("end vkCreateSwapchainKHR result={result:?}"));
        let raw = result.map_err(|error| error.to_string())?;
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
            views: Vec::new(),
            present: Vec::new(),
            presented: Vec::new(),
            reacquire_submission: AtomicU64::new(0),
            predecessors_complete: AtomicBool::new(false),
            presentation_retired: AtomicBool::new(false),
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
        // A transfer-only swapchain has no legal image views. It remains
        // usable for copies without paying for unused default views.
        if usage.intersects(
            vk::ImageUsageFlags::SAMPLED
                | vk::ImageUsageFlags::STORAGE
                | vk::ImageUsageFlags::COLOR_ATTACHMENT,
        ) {
            for &image in &generation.images {
                generation.views.push(
                    generation
                        .device
                        .raw
                        .create_image_view(
                            &vk::ImageViewCreateInfo::default()
                                .image(image)
                                .view_type(vk::ImageViewType::TYPE_2D)
                                .format(format)
                                .subresource_range(
                                    vk::ImageSubresourceRange::default()
                                        .aspect_mask(vk::ImageAspectFlags::COLOR)
                                        .level_count(1)
                                        .layer_count(1),
                                ),
                            None,
                        )
                        .map_err(|error| error.to_string())?,
                );
            }
        }
        for _ in &generation.images {
            generation.presented.push(AtomicBool::new(false));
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
            let fence = if generation.maintenance.supported() {
                match generation
                    .device
                    .raw
                    .create_fence(&vk::FenceCreateInfo::default(), None)
                {
                    Ok(fence) => fence,
                    Err(error) => {
                        generation.device.raw.destroy_semaphore(acquire, None);
                        return Err(error.to_string());
                    }
                }
            } else {
                vk::Fence::null()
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
        if self.needs_successor_retirement() {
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

    fn needs_successor_retirement(&self) -> bool {
        !self.maintenance.supported()
            && !self.presentation_retired.load(Ordering::Acquire)
            && self
                .presented
                .iter()
                .any(|presented| presented.load(Ordering::Acquire))
    }

    unsafe fn completed_reacquisition(&self) -> Result<bool, vk::Result> {
        if self.predecessors_complete.load(Ordering::Acquire) {
            return Ok(true);
        }
        let submission = self.reacquire_submission.load(Ordering::Acquire);
        if submission != 0
            && self
                .device
                .raw
                .get_semaphore_counter_value(self.device.timeline)?
                >= submission
        {
            self.predecessors_complete.store(true, Ordering::Release);
            return Ok(true);
        }
        Ok(false)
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
        if self.needs_successor_retirement() {
            // Final teardown (or an explicit device change/unconfigure) has
            // no successor to provide reacquisition proof. Core WSI has no
            // exact presentation-completion primitive here; follow its usual
            // queue-idle teardown convention. Normal resize retirement uses
            // the successor proof instead and never reaches this wait.
            let _queue = self.device.state.lock();
            self.device.raw.queue_wait_idle(self.device.queue)?;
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
                if slot.present_fence != vk::Fence::null() {
                    self.device.raw.destroy_fence(slot.present_fence, None);
                }
            }
            for semaphore in &self.present {
                self.device.raw.destroy_semaphore(*semaphore, None);
            }
            for view in &self.views {
                self.device.raw.destroy_image_view(*view, None);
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
    trace_vulkan(format_args!("begin native surface creation kind={}", desc.kind));
    let result = match desc.kind {
        At1HalNativeSurfaceKind_Win32
            if enabled(&instance, khr::win32_surface::NAME) && !desc.surface.is_null() =>
        {
            khr::win32_surface::Instance::load(&instance.entry, &instance.raw).create_win32_surface(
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
            khr::xlib_surface::Instance::load(&instance.entry, &instance.raw).create_xlib_surface(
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
            khr::xcb_surface::Instance::load(&instance.entry, &instance.raw).create_xcb_surface(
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
            khr::wayland_surface::Instance::load(&instance.entry, &instance.raw)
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
    trace_vulkan(format_args!("end native surface creation result={result:?}"));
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
    if !adapter.swapchain_enabled {
        eprintln!("[at1-vulkan] window rendering requires VK_KHR_swapchain");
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
        // Once any replacement has completed a present, older generations
        // on this surface are no longer presented. A completed submit counts
        // only if it waited an acquisition of an image presented previously;
        // ordinary rendering completion alone is not presentation completion.
        // Keep the entire chain across resizes before such a reacquisition.
        // See Khronos' swapchain_recreation sample for this core-WSI rule.
        for index in 0..=self.retired.len() {
            let successor = if index == self.retired.len() {
                self.generation.as_ref()
            } else {
                self.retired.get(index)
            };
            if let Some(successor) = successor {
                if !successor.maintenance.supported()
                    && successor.completed_reacquisition().unwrap_or(false)
                {
                    for predecessor in &self.retired[..index] {
                        if Arc::ptr_eq(&predecessor.device, &successor.device) {
                            predecessor
                                .presentation_retired
                                .store(true, Ordering::Release);
                        }
                    }
                }
            }
        }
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
            // oldSwapchain. Retire this device's chain as teardown; another
            // device cannot provide its reacquisition proof. Ordinary
            // same-device resizing never waits here.
            state.retired.clear();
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
    // Explicit unconfiguration may never be followed by another acquisition.
    // Release the old chain with its teardown retirement instead of retaining
    // it indefinitely waiting for a successor which might never be created.
    state.retired.clear();
    // Keep the dormant generation while external views still own it, so a
    // subsequent configure can retire its native handle through oldSwapchain.
    // With no external leases it can be destroyed through normal teardown.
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
    trace_vulkan(format_args!("begin vkAcquireNextImageKHR slot={slot} timeout={timeout}"));
    let result = generation.loader.acquire_next_image(
        generation.raw,
        timeout,
        generation.slots[slot].acquire,
        vk::Fence::null(),
    );
    trace_vulkan(format_args!("end vkAcquireNextImageKHR result={result:?}"));
    match result {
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
                    reacquired_present: generation.presented[image as usize]
                        .load(Ordering::Acquire),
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
    let result = frame.queue_present();
    match result {
        Ok(suboptimal) => {
            frame.retired.store(true, Ordering::Release);
            state.texture = None;
            if suboptimal {
                state.unavailable = At1HalSurfaceGetCurrentTextureStatus_Outdated;
            }
            At1HalStatus_Success
        }
        Err(vk::Result::ERROR_OUT_OF_DATE_KHR | vk::Result::ERROR_SURFACE_LOST_KHR) => {
            // These rejected requests still enqueue their semaphore waits;
            // queue_present records the matching retirement mechanism.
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::c_void;

    // Exercise the exported production command path, including its private
    // recording modules, without changing their Rust visibility for tests.
    extern "C" {
        fn at1HalBeginEncoding(
            device: At1HalDevice,
            desc: *const At1HalCommandEncoderDescriptor,
        ) -> At1HalEncoder;
        fn at1HalEncoderBeginRenderPass(
            encoder: At1HalEncoder,
            desc: *const At1HalRenderPassDescriptor,
        ) -> At1HalRenderPass;
        fn at1HalRenderPassEnd(pass: At1HalRenderPass);
        fn at1HalRenderPassRelease(pass: At1HalRenderPass);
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
        fn at1HalQueueWriteTexture(
            queue: At1HalQueue,
            destination: *const At1HalTexelCopyTextureInfo,
            data: *const c_void,
            data_size: usize,
            layout: *const At1HalTexelCopyBufferLayout,
            size: *const At1HalExtent3D,
        );
        fn at1HalDevicePoll(
            device: At1HalDevice,
            wait: At1HalBool,
            index: *const At1HalSubmissionIndex,
        ) -> At1HalBool;
    }

    unsafe extern "system" fn validation(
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
                        "[wsi-test-validation] {}",
                        CStr::from_ptr(data.p_message).to_string_lossy()
                    );
                }
            }
        }
        vk::FALSE
    }

    struct ValidationOwner {
        raw: vk::DebugUtilsMessengerEXT,
        loader: ext::debug_utils::Instance,
        _instance: Arc<Instance>,
        _errors: Arc<AtomicUsize>,
    }
    impl Drop for ValidationOwner {
        fn drop(&mut self) {
            unsafe { self.loader.destroy_debug_utils_messenger(self.raw, None) }
        }
    }

    unsafe fn test_surface(
        errors: Arc<AtomicUsize>,
        api_version: u32,
        maintenance: bool,
    ) -> (Arc<Instance>, At1HalSurface, ValidationOwner) {
        let entry =
            ash::Entry::load().expect("Vulkan loader is required for the WSI integration test");
        let mut extensions = vec![
            khr::surface::NAME,
            khr::get_surface_capabilities2::NAME,
            ext::headless_surface::NAME,
            ext::debug_utils::NAME,
            ext::validation_features::NAME,
        ];
        let available = entry.enumerate_instance_extension_properties(None).unwrap();
        for name in [
            khr::surface_maintenance1::NAME,
            ext::surface_maintenance1::NAME,
        ] {
            if maintenance
                && available.iter().any(|extension| {
                    extension
                        .extension_name_as_c_str()
                        .is_ok_and(|found| found == name)
                })
            {
                extensions.push(name);
            }
        }
        let names: Vec<_> = extensions.iter().map(|name| name.as_ptr()).collect();
        let layers = [c"VK_LAYER_KHRONOS_validation".as_ptr()];
        let features = [vk::ValidationFeatureEnableEXT::SYNCHRONIZATION_VALIDATION];
        let mut validation_features =
            vk::ValidationFeaturesEXT::default().enabled_validation_features(&features);
        let mut debug_info = vk::DebugUtilsMessengerCreateInfoEXT::default()
            .message_severity(vk::DebugUtilsMessageSeverityFlagsEXT::ERROR)
            .message_type(
                vk::DebugUtilsMessageTypeFlagsEXT::GENERAL
                    | vk::DebugUtilsMessageTypeFlagsEXT::VALIDATION
                    | vk::DebugUtilsMessageTypeFlagsEXT::PERFORMANCE,
            )
            .pfn_user_callback(Some(validation))
            .user_data(Arc::as_ptr(&errors).cast_mut().cast());
        let app = vk::ApplicationInfo::default()
            .application_name(c"at1-native-wsi-test")
            .api_version(api_version);
        let raw = entry
            .create_instance(
                &vk::InstanceCreateInfo::default()
                    .application_info(&app)
                    .enabled_extension_names(&names)
                    .enabled_layer_names(&layers)
                    .push(&mut validation_features)
                    .push(&mut debug_info),
                None,
            )
            .expect("EXT_headless_surface and Khronos validation are required");
        let loader = ext::debug_utils::Instance::load(&entry, &raw);
        let messenger = loader
            .create_debug_utils_messenger(&debug_info, None)
            .unwrap();
        let instance = Instance::test_from_raw_with_api(entry, raw, extensions, api_version);
        let raw_surface = ext::headless_surface::Instance::load(&instance.entry, &instance.raw)
            .create_headless_surface(&vk::HeadlessSurfaceCreateInfoEXT::default(), None)
            .unwrap();
        let surface = arc_handle(Arc::new(Surface {
            raw: raw_surface,
            instance: instance.clone(),
            native: Arc::new(NativeSurface {
                raw: raw_surface,
                instance: instance.clone(),
            }),
            state: Mutex::default(),
        }));
        let validation = ValidationOwner {
            raw: messenger,
            loader,
            _instance: instance.clone(),
            _errors: errors,
        };
        (instance, surface, validation)
    }

    unsafe fn acquire(surface: At1HalSurface) -> At1HalTexture {
        let mut acquired = At1HalSurfaceTexture::default();
        at1HalSurfaceGetCurrentTexture(surface, 1, &mut acquired);
        assert!(
            matches!(
                acquired.status,
                At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal
                    | At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal
            ),
            "acquire status {}",
            acquired.status
        );
        assert!(!acquired.texture.is_null());
        acquired.texture
    }

    unsafe fn clear_submit(device: At1HalDevice, queue: At1HalQueue, texture: At1HalTexture) {
        let view = at1HalTextureCreateView(texture, ptr::null());
        assert!(!view.is_null());
        let encoder = at1HalBeginEncoding(device, ptr::null());
        assert!(!encoder.is_null());
        let attachment = At1HalRenderPassColorAttachment {
            view,
            resolveTarget: ptr::null_mut(),
            loadOp: At1HalLoadOp_Clear,
            storeOp: At1HalStoreOp_Store,
            clearValue: At1HalColor {
                r: 0.125,
                g: 0.25,
                b: 0.5,
                a: 1.0,
            },
        };
        let pass = at1HalEncoderBeginRenderPass(
            encoder,
            &At1HalRenderPassDescriptor {
                colorAttachmentCount: 1,
                colorAttachments: &attachment,
                ..Default::default()
            },
        );
        assert!(!pass.is_null());
        at1HalRenderPassEnd(pass);
        at1HalRenderPassRelease(pass);
        let command = at1HalEncoderFinish(encoder, ptr::null());
        assert!(!command.is_null());
        let submitted = at1HalSubmit(queue, 1, &command);
        assert_ne!(submitted, 0);
        at1HalCommandBufferRelease(command);
        at1HalEncoderRelease(encoder);
        at1HalTextureViewRelease(view);
    }

    /// Runs on a real software or hardware ICD; no mocked semaphore outcomes.
    /// Native window creation and physical-display latency need platform tests.
    #[test]
    #[ignore = "requires EXT_headless_surface, swapchain maintenance1 and Khronos validation"]
    fn native_wsi_acquire_present_discard_and_resize() {
        run_native_wsi(vk::API_VERSION_1_4, true);
    }

    #[test]
    #[ignore = "requires Vulkan 1.3, EXT_headless_surface and Khronos validation"]
    fn native_wsi_vulkan13_without_maintenance() {
        run_native_wsi(vk::API_VERSION_1_3, false);
    }

    #[test]
    #[ignore = "requires Vulkan 1.4, EXT_headless_surface and Khronos validation"]
    fn native_wsi_vulkan14_without_maintenance() {
        run_native_wsi(vk::API_VERSION_1_4, false);
    }

    fn run_native_wsi(api_version: u32, maintenance: bool) {
        unsafe {
            let errors = Arc::new(AtomicUsize::new(0));
            let (instance, surface, validation) =
                test_surface(errors.clone(), api_version, maintenance);
            let context = arc_handle(instance.clone());
            let adapter = at1HalSelectAdapter(
                context,
                &At1HalAdapterOptions {
                    compatibleSurface: surface,
                    ..Default::default()
                },
            );
            assert!(!adapter.is_null());
            let device = at1HalOpenDevice(adapter, ptr::null());
            assert!(!device.is_null());
            assert_eq!(
                ref_handle::<Device, _>(device).swapchain_maintenance1,
                maintenance,
                "the integration run must exercise its requested WSI capability path"
            );
            let queue = at1HalDeviceGetQueue(device);
            let mut capabilities = At1HalSurfaceCapabilities::default();
            assert_eq!(
                at1HalSurfaceGetCapabilities(surface, adapter, &mut capabilities),
                At1HalStatus_Success
            );
            let formats = slice(capabilities.formats, capabilities.formatCount);
            let format = [
                At1HalTextureFormat_RGBA8Unorm,
                At1HalTextureFormat_BGRA8Unorm,
            ]
            .into_iter()
            .find(|candidate| formats.contains(candidate))
            .expect("8-bit color surface format");
            let surface_usages = capabilities.usages;
            at1HalSurfaceCapabilitiesFreeMembers(capabilities);
            let mut config = At1HalSurfaceConfiguration {
                device,
                maximumFrameLatency: 2,
                width: 32,
                height: 24,
                format,
                usage: At1HalTextureUsage_RenderAttachment,
                presentMode: At1HalPresentMode_Fifo,
                alphaMode: At1HalCompositeAlphaMode_Auto,
                ..Default::default()
            };
            at1HalSurfaceConfigure(surface, &config);
            // A new image can be abandoned before it has ever been rendered.
            // Core WSI initializes and minimally presents it, then continued
            // acquires must work without requiring an intervening Configure.
            for _ in 0..8 {
                at1HalTextureRelease(acquire(surface));
            }
            let mut retained_default = ptr::null_mut();
            for frame in 0..12 {
                let texture = acquire(surface);
                // Multiple HAL views may lease the same native image view.
                // Dropping one must not invalidate another or a later reuse
                // of that swapchain image. Keep the first view across presents
                // so native lifetime is exercised independently of its lease.
                let transient = at1HalTextureCreateView(texture, ptr::null());
                assert!(!transient.is_null());
                at1HalTextureViewRelease(transient);
                if frame == 0 {
                    retained_default = at1HalTextureCreateView(texture, ptr::null());
                    assert!(!retained_default.is_null());
                    let array_view = at1HalTextureCreateView(
                        texture,
                        &At1HalTextureViewDescriptor {
                            dimension: At1HalTextureViewDimension_2DArray,
                            mipLevelCount: 1,
                            arrayLayerCount: 1,
                            ..Default::default()
                        },
                    );
                    assert!(!array_view.is_null());
                    at1HalTextureViewRelease(array_view);
                }
                clear_submit(device, queue, texture);
                assert_eq!(at1HalSurfacePresent(surface), At1HalStatus_Success);
                at1HalTextureRelease(texture);
                at1HalDevicePoll(device, 0, ptr::null());
            }
            at1HalTextureViewRelease(retained_default);

            if surface_usages & At1HalTextureUsage_CopyDst != 0 {
                // Copy-only configurations do not support native image views.
                config.usage = At1HalTextureUsage_CopyDst;
                at1HalSurfaceConfigure(surface, &config);
                at1HalTextureRelease(acquire(surface));
                let transfer_only = acquire(surface);
                // The first upload only initializes one texel. The untouched
                // image area must be cleared without using an attachment.
                let texel = [17u8, 34, 51, 255];
                at1HalQueueWriteTexture(
                    queue,
                    &At1HalTexelCopyTextureInfo {
                        texture: transfer_only,
                        origin: At1HalOrigin3D { x: 1, y: 2, z: 0 },
                        ..Default::default()
                    },
                    texel.as_ptr().cast(),
                    texel.len(),
                    &At1HalTexelCopyBufferLayout {
                        bytesPerRow: 4,
                        rowsPerImage: 1,
                        ..Default::default()
                    },
                    &At1HalExtent3D {
                        width: 1,
                        height: 1,
                        depthOrArrayLayers: 1,
                    },
                );
                assert_ne!(at1HalSubmit(queue, 0, ptr::null()), 0);
                assert_eq!(at1HalSurfacePresent(surface), At1HalStatus_Success);
                at1HalTextureRelease(transfer_only);
                config.usage = At1HalTextureUsage_RenderAttachment;
                at1HalSurfaceConfigure(surface, &config);
            }

            // Both cancellation cases consume the appropriate binary signal
            // and release the image; neither may exhaust subsequent acquires.
            for _ in 0..16 {
                let unused = acquire(surface);
                at1HalTextureRelease(unused);
                let unpresented = acquire(surface);
                clear_submit(device, queue, unpresented);
                at1HalTextureRelease(unpresented);
            }

            // Recreate again before the replacement's first presentation has
            // been reacquired. Older swapchains must travel with the chain,
            // and retire only once a later generation establishes progress.
            for size in 0..12 {
                config.width = 32 + size;
                config.height = 24 + size;
                at1HalSurfaceConfigure(surface, &config);
                let texture = acquire(surface);
                clear_submit(device, queue, texture);
                assert_eq!(at1HalSurfacePresent(surface), At1HalStatus_Success);
                at1HalTextureRelease(texture);
            }
            for _ in 0..12 {
                let texture = acquire(surface);
                clear_submit(device, queue, texture);
                assert_eq!(at1HalSurfacePresent(surface), At1HalStatus_Success);
                at1HalTextureRelease(texture);
                at1HalDevicePoll(device, 1, ptr::null());
            }

            let old = acquire(surface);
            let old_view = at1HalTextureCreateView(old, ptr::null());
            config.width = 48;
            config.height = 36;
            at1HalSurfaceConfigure(surface, &config);
            // Old image views remain legal objects until their last lease;
            // their native swapchain must survive the replacement operation.
            at1HalTextureRelease(old);
            at1HalTextureViewRelease(old_view);

            config.width = 0;
            at1HalSurfaceConfigure(surface, &config);
            let mut minimized = At1HalSurfaceTexture::default();
            at1HalSurfaceGetCurrentTexture(surface, 0, &mut minimized);
            assert_eq!(
                minimized.status,
                At1HalSurfaceGetCurrentTextureStatus_Occluded
            );
            assert!(minimized.texture.is_null());
            config.width = 48;
            config.maximumFrameLatency = 1;
            at1HalSurfaceConfigure(surface, &config);
            for _ in 0..4 {
                let texture = acquire(surface);
                clear_submit(device, queue, texture);
                assert_eq!(at1HalSurfacePresent(surface), At1HalStatus_Success);
                at1HalTextureRelease(texture);
            }

            let retained = acquire(surface);
            let retained_view = at1HalTextureCreateView(retained, ptr::null());
            clear_submit(device, queue, retained);
            // Destroy the public surface before polling this submission. Its
            // final generation lease may be released by queue retirement;
            // teardown must not reenter a still-held queue-state mutex.
            at1HalSurfaceUnconfigure(surface);
            at1HalSurfaceRelease(surface);
            at1HalTextureRelease(retained);
            at1HalTextureViewRelease(retained_view);
            assert_ne!(at1HalDevicePoll(device, 1, ptr::null()), 0);
            at1HalQueueRelease(queue);
            at1HalDeviceRelease(device);
            at1HalAdapterRelease(adapter);
            at1HalContextRelease(context);
            drop(validation);
            drop(instance);
            assert_eq!(
                errors.load(Ordering::Acquire),
                0,
                "Vulkan validation reported WSI errors"
            );
        }
    }
}
