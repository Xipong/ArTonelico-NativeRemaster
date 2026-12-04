//! Vulkan resources with explicit allocation policy and submission-owned lifetime.
use crate::*;
use ash::vk::TaggedStructure;
use ffi::*;
use gpu_allocator::{
    vulkan::{Allocation, AllocationCreateDesc, AllocationScheme},
    MemoryLocation,
};
use std::{
    ptr::{self, NonNull},
    sync::atomic::AtomicU64,
};

#[derive(Clone, Copy, Default)]
pub(crate) struct BufferState {
    pub stage: vk::PipelineStageFlags2,
    pub access: vk::AccessFlags2,
}

pub(crate) struct Buffer {
    pub raw: vk::Buffer,
    pub device: Arc<Device>,
    pub size: u64,
    pub allocation_size: u64,
    pub usage: u64,
    pub memory: u32,
    pub allocation: Option<Allocation>,
    boundary: BufferState,
    pub upload_reserved: AtomicBool,
    pub map_generation: AtomicU64,
    cpu_owned: AtomicBool,
    pub mapping: Mutex<commands::Mapping>,
}
unsafe impl Sync for Buffer {}
impl Buffer {
    pub fn boundary(&self) -> BufferState { self.boundary }
    pub fn raw(&self) -> vk::Buffer {
        self.raw
    }
    pub fn can_be_cpu_owned(&self) -> bool {
        self.usage & (At1HalBufferUsage_MapRead | At1HalBufferUsage_MapWrite) != 0
            || self.is_cpu_owned()
    }
    pub fn is_cpu_owned(&self) -> bool {
        self.cpu_owned.load(Ordering::Acquire)
    }
    pub fn set_cpu_owned(&self, value: bool) {
        self.cpu_owned.store(value, Ordering::Release)
    }
    pub fn mapped_ptr(&self) -> Option<NonNull<u8>> {
        self.allocation.as_ref()?.mapped_ptr().map(NonNull::cast)
    }
    pub fn flush(&self, offset: u64, size: u64) -> Result<(), vk::Result> {
        self.mapped_memory_operation(offset, size, false)
    }
    pub fn invalidate(&self, offset: u64, size: u64) -> Result<(), vk::Result> {
        self.mapped_memory_operation(offset, size, true)
    }
    fn mapped_memory_operation(
        &self,
        offset: u64,
        size: u64,
        invalidate: bool,
    ) -> Result<(), vk::Result> {
        let allocation = self
            .allocation
            .as_ref()
            .ok_or(vk::Result::ERROR_MEMORY_MAP_FAILED)?;
        if allocation.mapped_ptr().is_none()
            || offset > self.allocation_size
            || size > self.allocation_size - offset
        {
            return Err(vk::Result::ERROR_MEMORY_MAP_FAILED);
        }
        if size == 0
            || allocation
                .memory_properties()
                .contains(vk::MemoryPropertyFlags::HOST_COHERENT)
        {
            return Ok(());
        }
        let atom = self
            .device
            .adapter
            .properties
            .limits
            .non_coherent_atom_size
            .max(1);
        let begin = allocation.offset() + offset;
        let end = begin + size;
        let aligned_begin = begin / atom * atom;
        let aligned_end = end.div_ceil(atom) * atom;
        // Host suballocations are padded and aligned at creation so an atom
        // never overlaps another resource. Dedicated allocations can end on
        // a partial final atom, for which Vulkan specifies WHOLE_SIZE.
        let span = if aligned_end > allocation.offset() + allocation.size() {
            if !allocation.is_dedicated() {
                return Err(vk::Result::ERROR_MEMORY_MAP_FAILED);
            }
            vk::WHOLE_SIZE
        } else {
            aligned_end - aligned_begin
        };
        unsafe {
            let ranges = [vk::MappedMemoryRange::default()
                .memory(allocation.memory())
                .offset(aligned_begin)
                .size(span)];
            if invalidate {
                self.device.raw.invalidate_mapped_memory_ranges(&ranges)
            } else {
                self.device.raw.flush_mapped_memory_ranges(&ranges)
            }
        }
    }
}
impl Drop for Buffer {
    fn drop(&mut self) {
        unsafe {
            commands::cleanup_mapping(self);
            self.device.raw.destroy_buffer(self.raw, None);
        }
        if let Some(allocation) = self.allocation.take() {
            if let Err(e) = self.device.allocator.lock().free(allocation) {
                self.device.report_error(
                    At1HalErrorType_Internal,
                    &format!("free buffer allocation: {e}"),
                );
            }
        }
        self.device.counters.buffers.fetch_sub(1, Ordering::Relaxed);
    }
}

pub(crate) enum TextureStorage {
    Owned(Option<Allocation>),
    Surface(wsi::SurfaceFrame),
}
#[derive(Clone, Copy)]
pub(crate) struct TextureState {
    pub stage: vk::PipelineStageFlags2,
    pub access: vk::AccessFlags2,
    pub layout: vk::ImageLayout,
}
impl TextureState {
    pub const NEW: Self = Self {
        stage: vk::PipelineStageFlags2::NONE,
        access: vk::AccessFlags2::NONE,
        layout: vk::ImageLayout::UNDEFINED,
    };
}
pub(crate) struct Texture {
    pub raw: vk::Image,
    pub storage: TextureStorage,
    pub device: Arc<Device>,
    // This ABI only creates 2D and 2D-array images; depth is the array count.
    pub size: vk::Extent3D,
    pub mip_count: u32,
    pub sample_count: u32,
    pub format: vk::Format,
    pub format_c: u32,
    pub usage: u64,
    pub view_formats: Vec<vk::Format>,
    pub boundary: TextureState,
}
unsafe impl Sync for Texture {}
impl Texture {
    pub fn boundary(&self) -> TextureState {
        if self.is_surface() { TextureState {
            stage: vk::PipelineStageFlags2::NONE, access: vk::AccessFlags2::NONE,
            layout: vk::ImageLayout::PRESENT_SRC_KHR,
        } } else { self.boundary }
    }
    pub fn entry(&self) -> TextureState {
        if self.is_surface() { TextureState::NEW } else { self.boundary }
    }
    pub fn raw(&self) -> vk::Image {
        self.raw
    }
    pub fn is_surface(&self) -> bool {
        matches!(self.storage, TextureStorage::Surface(_))
    }
    pub fn surface_frame(&self) -> Option<&wsi::SurfaceFrame> {
        if let TextureStorage::Surface(frame) = &self.storage {
            Some(frame)
        } else {
            None
        }
    }
    pub fn surface_is_retired(&self) -> bool {
        self.surface_frame()
            .is_some_and(|frame| frame.retired.load(Ordering::Acquire))
    }
    pub fn layers(&self) -> u32 {
        self.size.depth
    }
}
impl Drop for Texture {
    fn drop(&mut self) {
        if let TextureStorage::Owned(allocation) = &mut self.storage {
            unsafe { self.device.raw.destroy_image(self.raw, None) }
            if let Some(allocation) = allocation.take() {
                if let Err(e) = self.device.image_allocator.lock().free(allocation) {
                    self.device.report_error(
                        At1HalErrorType_Internal,
                        &format!("free image allocation: {e}"),
                    );
                }
            }
            self.device
                .counters
                .textures
                .fetch_sub(1, Ordering::Relaxed);
        }
    }
}
pub(crate) struct TextureView {
    pub raw: vk::ImageView,
    // Default swapchain views belong to the generation retained by `texture`.
    // Counters still track HAL view leases, including these shared native views.
    pub owns_raw: bool,
    pub texture: Arc<Texture>,
    pub range: vk::ImageSubresourceRange,
    pub format: vk::Format,
    pub dimension: u32,
}
impl TextureView {
    pub fn raw(&self) -> vk::ImageView {
        self.raw
    }
}
impl Drop for TextureView {
    fn drop(&mut self) {
        if self.owns_raw {
            unsafe { self.texture.device.raw.destroy_image_view(self.raw, None) }
        }
        self.texture
            .device
            .counters
            .texture_views
            .fetch_sub(1, Ordering::Relaxed);
    }
}
pub(crate) struct Sampler {
    pub raw: vk::Sampler,
    pub device: Arc<Device>,
}
impl Sampler {
    pub fn raw(&self) -> vk::Sampler {
        self.raw
    }
}
impl Drop for Sampler {
    fn drop(&mut self) {
        unsafe { self.device.raw.destroy_sampler(self.raw, None) }
    }
}
pub(crate) struct QuerySet {
    pub raw: vk::QueryPool,
    pub device: Arc<Device>,
    pub count: u32,
    pub ty: u32,
}
impl QuerySet {
    pub fn raw(&self) -> vk::QueryPool {
        self.raw
    }
}
impl Drop for QuerySet {
    fn drop(&mut self) {
        unsafe { self.device.raw.destroy_query_pool(self.raw, None) }
        self.device
            .counters
            .query_sets
            .fetch_sub(1, Ordering::Relaxed);
    }
}

/// Native command-list entry/exit contract. Upload writes are made available
/// by vkQueueSubmit2; device writes publish to these declared reader roles.
fn buffer_read_scope(usage: u64, memory: u32) -> BufferState {
    let mut state = BufferState::default();
    let shaders = vk::PipelineStageFlags2::VERTEX_SHADER
        | vk::PipelineStageFlags2::FRAGMENT_SHADER | vk::PipelineStageFlags2::COMPUTE_SHADER;
    if usage & At1HalBufferUsage_Uniform != 0 {
        state.stage |= shaders; state.access |= vk::AccessFlags2::UNIFORM_READ;
    }
    if usage & At1HalBufferUsage_Storage != 0 {
        state.stage |= shaders; state.access |= vk::AccessFlags2::SHADER_STORAGE_READ;
    }
    if usage & At1HalBufferUsage_Vertex != 0 {
        state.stage |= vk::PipelineStageFlags2::VERTEX_INPUT;
        state.access |= vk::AccessFlags2::VERTEX_ATTRIBUTE_READ;
    }
    if usage & At1HalBufferUsage_Index != 0 {
        state.stage |= vk::PipelineStageFlags2::INDEX_INPUT;
        state.access |= vk::AccessFlags2::INDEX_READ;
    }
    if usage & At1HalBufferUsage_Indirect != 0 {
        state.stage |= vk::PipelineStageFlags2::DRAW_INDIRECT;
        state.access |= vk::AccessFlags2::INDIRECT_COMMAND_READ;
    }
    if usage & At1HalBufferUsage_CopySrc != 0 {
        state.stage |= vk::PipelineStageFlags2::COPY;
        state.access |= vk::AccessFlags2::TRANSFER_READ;
    }
    if memory == At1HalMemory_Readback {
        state.stage |= vk::PipelineStageFlags2::HOST;
        state.access |= vk::AccessFlags2::HOST_READ;
    }
    // Copy-only destinations have no shader reader. Their transfer scope also
    // forms the execution chain for a later overwrite of the same allocation.
    if state.stage.is_empty() {
        state.stage = vk::PipelineStageFlags2::COPY;
        state.access = vk::AccessFlags2::TRANSFER_READ;
    }
    state
}
fn image_read_scope(usage: u64, aspects: vk::ImageAspectFlags) -> TextureState {
    let shaders = vk::PipelineStageFlags2::VERTEX_SHADER
        | vk::PipelineStageFlags2::FRAGMENT_SHADER | vk::PipelineStageFlags2::COMPUTE_SHADER;
    let (stage, access, layout) = if usage & At1HalTextureUsage_StorageBinding != 0 {
        (shaders, vk::AccessFlags2::SHADER_STORAGE_READ, vk::ImageLayout::GENERAL)
    } else if usage & At1HalTextureUsage_TextureBinding != 0 {
        (shaders, vk::AccessFlags2::SHADER_SAMPLED_READ, vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL)
    } else if usage & At1HalTextureUsage_RenderAttachment != 0 {
        if aspects.intersects(vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL) {
            (vk::PipelineStageFlags2::EARLY_FRAGMENT_TESTS | vk::PipelineStageFlags2::LATE_FRAGMENT_TESTS,
             vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_READ, vk::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
        } else {
            (vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT, vk::AccessFlags2::COLOR_ATTACHMENT_READ,
             vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL)
        }
    } else {
        (vk::PipelineStageFlags2::COPY, vk::AccessFlags2::TRANSFER_READ,
         vk::ImageLayout::TRANSFER_SRC_OPTIMAL)
    };
    TextureState { stage, access, layout }
}

// Copy-only uploads are consumed once by the transfer engine. Prefer system
// memory over a discrete GPU's BAR aperture, while allowing primary mapped
// uniforms/vertices to use device-local host-visible memory. Readback prefers
// cached host memory. This policy is independent of allocator block sizing.
fn buffer_memory_policy(
    properties: &vk::PhysicalDeviceMemoryProperties,
    compatible: u32,
    usage: u64,
    memory: u32,
) -> (u32, MemoryLocation) {
    if memory == At1HalMemory_Device {
        return (compatible, MemoryLocation::GpuOnly);
    }
    let mut visible = 0;
    let mut coherent = 0;
    let mut cached = 0;
    let mut host_only = 0;
    for (index, memory) in properties.memory_types[..properties.memory_type_count as usize]
        .iter()
        .enumerate()
    {
        let flags = memory.property_flags;
        let bit = 1u32 << index;
        if compatible & bit == 0 || !flags.contains(vk::MemoryPropertyFlags::HOST_VISIBLE) {
            continue;
        }
        visible |= bit;
        if flags.contains(vk::MemoryPropertyFlags::HOST_COHERENT) {
            coherent |= bit;
        }
        if flags.contains(vk::MemoryPropertyFlags::HOST_CACHED) {
            cached |= bit;
        }
        if !flags.contains(vk::MemoryPropertyFlags::DEVICE_LOCAL) {
            host_only |= bit;
        }
    }
    let readback = memory == At1HalMemory_Readback;
    let copy_only =
        !readback && usage & !(At1HalBufferUsage_MapWrite | At1HalBufferUsage_CopySrc) == 0;
    let selected = if copy_only && host_only != 0 {
        host_only
    } else {
        visible
    };
    if selected & coherent == 0 {
        // gpu-allocator's CpuToGpu/GpuToCpu require coherent memory. Native
        // Vulkan can also use non-coherent mapped heaps with our atom-aligned
        // flush/invalidate path; Unknown is safe after the explicit type mask.
        let selected = if readback && selected & cached != 0 {
            selected & cached
        } else {
            selected
        };
        (selected, MemoryLocation::Unknown)
    } else {
        (
            selected,
            if readback {
                MemoryLocation::GpuToCpu
            } else {
                MemoryLocation::CpuToGpu
            },
        )
    }
}

pub(crate) fn create_buffer(
    device: Arc<Device>,
    size: u64,
    usage: u64,
    mapped: bool,
) -> Result<Arc<Buffer>, String> {
    let memory = if usage & At1HalBufferUsage_MapRead != 0 {
        At1HalMemory_Readback
    } else if mapped || usage & At1HalBufferUsage_MapWrite != 0 {
        At1HalMemory_Upload
    } else {
        At1HalMemory_Device
    };
    create_buffer_named(device, size, usage, memory, mapped, "AT1 buffer")
}
fn create_buffer_named(
    device: Arc<Device>,
    size: u64,
    usage: u64,
    memory: u32,
    mapped: bool,
    label: &str,
) -> Result<Arc<Buffer>, String> {
    if device.lost.load(Ordering::Acquire) {
        return Err("buffer creation on a lost device".into());
    }
    if size > device.limits.maxBufferSize || size > isize::MAX as u64 {
        return Err("buffer exceeds device/host address limit".into());
    }
    let actual_size = size.max(4).checked_add(3).ok_or("buffer size overflow")? & !3;
    if actual_size > device.limits.maxBufferSize {
        return Err("aligned buffer exceeds device limit".into());
    }
    if !matches!(
        memory,
        At1HalMemory_Device | At1HalMemory_Upload | At1HalMemory_Readback
    ) {
        return Err("invalid Vulkan buffer memory class".into());
    }
    let host = memory != At1HalMemory_Device;
    if mapped && !host {
        return Err("mapped creation requires explicit host-visible memory".into());
    }
    let buffer_usage = convert::buffer_usage(usage);
    unsafe {
        let raw = device
            .raw
            .create_buffer(
                &vk::BufferCreateInfo::default()
                    .size(actual_size)
                    .usage(buffer_usage)
                    .sharing_mode(vk::SharingMode::EXCLUSIVE),
                None,
            )
            .map_err(|e| format!("vkCreateBuffer: {e}"))?;
        let mut dedicated = vk::MemoryDedicatedRequirements::default();
        let mut requirements2 = vk::MemoryRequirements2::default().push(&mut dedicated);
        device.raw.get_buffer_memory_requirements2(
            &vk::BufferMemoryRequirementsInfo2::default().buffer(raw),
            &mut requirements2,
        );
        let mut requirements = requirements2.memory_requirements;
        let (memory_types, location) = buffer_memory_policy(
            &device.adapter.memory_properties,
            requirements.memory_type_bits,
            usage,
            memory,
        );
        if memory_types == 0 {
            device.raw.destroy_buffer(raw, None);
            return Err("no compatible memory type for this buffer's host/GPU access".into());
        }
        requirements.memory_type_bits = memory_types;

        if host && dedicated.requires_dedicated_allocation == 0 {
            let atom = device
                .adapter
                .properties
                .limits
                .non_coherent_atom_size
                .max(1);
            requirements.alignment = requirements.alignment.max(atom);
            requirements.size = requirements.size.div_ceil(atom) * atom;
        }
        let scheme = if dedicated.requires_dedicated_allocation != 0 {
            AllocationScheme::DedicatedBuffer(raw)
        } else {
            AllocationScheme::GpuAllocatorManaged
        };
        let allocation = match device.allocator.lock().allocate(&AllocationCreateDesc {
            name: label,
            requirements,
            location,
            linear: true,
            allocation_scheme: scheme,
        }) {
            Ok(value) => value,
            Err(e) => {
                device.raw.destroy_buffer(raw, None);
                return Err(format!("allocate buffer memory: {e}"));
            }
        };
        if let Err(e) = device
            .raw
            .bind_buffer_memory(raw, allocation.memory(), allocation.offset())
        {
            device.raw.destroy_buffer(raw, None);
            let _ = device.allocator.lock().free(allocation);
            return Err(format!("bind buffer memory: {e}"));
        }
        if host && allocation.mapped_ptr().is_none() {
            device.raw.destroy_buffer(raw, None);
            let _ = device.allocator.lock().free(allocation);
            return Err("host-visible buffer allocation was not mapped".into());
        }
        device.debug_name(raw, label);
        device.counters.buffers.fetch_add(1, Ordering::Relaxed);
        let buffer = Arc::new(Buffer {
            raw,
            device,
            size,
            allocation_size: actual_size,
            usage,
            memory,
            allocation: Some(allocation),
            boundary: buffer_read_scope(usage, memory),
            upload_reserved: AtomicBool::new(false),
            map_generation: AtomicU64::new(1),
            cpu_owned: AtomicBool::new(mapped),
            mapping: Mutex::new(if mapped {
                commands::Mapping::initial(size as usize)
            } else {
                commands::Mapping::default()
            }),
        });
        if mapped {
            ptr::write_bytes(
                buffer.mapped_ptr().unwrap().as_ptr(),
                0,
                actual_size as usize,
            );
            buffer
                .flush(0, actual_size)
                .map_err(|e| format!("flush initial mapped buffer: {e}"))?;

        }
        Ok(buffer)
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateBuffer(
    device: At1HalDevice,
    desc: *const At1HalBufferDescriptor,
) -> At1HalBuffer {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let label = label_view(d.label).unwrap_or_else(|| "AT1 buffer".into());
    match create_buffer_named(
        device.clone(),
        d.size,
        d.usage,
        d.memory,
        d.mappedAtCreation != 0,
        &label,
    ) {
        Ok(buffer) => arc_handle(buffer),
        Err(e) => {
            device.report_error(At1HalErrorType_Validation, &e);
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalBufferHostPointer(handle: At1HalBuffer) -> *mut std::ffi::c_void {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory == At1HalMemory_Device {
        return ptr::null_mut();
    }
    buffer
        .mapped_ptr()
        .map_or(ptr::null_mut(), |p| p.as_ptr().cast())
}

#[no_mangle]
pub unsafe extern "C" fn at1HalBufferFlush(
    handle: At1HalBuffer,
    offset: u64,
    size: u64,
) -> At1HalBool {
    if handle.is_null() {
        return 0;
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory != At1HalMemory_Upload || offset > buffer.size || size > buffer.size - offset {
        return 0;
    }
    match buffer.flush(offset, size) {
        Ok(()) => 1,
        Err(error) => {
            buffer.device.report_error(
                At1HalErrorType_Internal,
                &format!("flush upload memory: {error}"),
            );
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalBufferInvalidate(
    handle: At1HalBuffer,
    offset: u64,
    size: u64,
) -> At1HalBool {
    if handle.is_null() {
        return 0;
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory != At1HalMemory_Readback || offset > buffer.size || size > buffer.size - offset
    {
        return 0;
    }
    match buffer.invalidate(offset, size) {
        Ok(()) => 1,
        Err(error) => {
            buffer.device.report_error(
                At1HalErrorType_Internal,
                &format!("invalidate readback memory: {error}"),
            );
            0
        }
    }
}

fn sample_flags(count: u32) -> Option<vk::SampleCountFlags> {
    Some(match count {
        1 => vk::SampleCountFlags::TYPE_1,
        2 => vk::SampleCountFlags::TYPE_2,
        4 => vk::SampleCountFlags::TYPE_4,
        8 => vk::SampleCountFlags::TYPE_8,
        16 => vk::SampleCountFlags::TYPE_16,
        32 => vk::SampleCountFlags::TYPE_32,
        64 => vk::SampleCountFlags::TYPE_64,
        _ => return None,
    })
}
fn compatible_format(a: vk::Format, b: vk::Format) -> bool {
    a == b
        || matches!(
            (a, b),
            (vk::Format::R8G8B8A8_UNORM, vk::Format::R8G8B8A8_SRGB)
                | (vk::Format::R8G8B8A8_SRGB, vk::Format::R8G8B8A8_UNORM)
                | (vk::Format::B8G8R8A8_UNORM, vk::Format::B8G8R8A8_SRGB)
                | (vk::Format::B8G8R8A8_SRGB, vk::Format::B8G8R8A8_UNORM)
        )
}
unsafe fn create_texture(
    device: Arc<Device>,
    d: &At1HalTextureDescriptor,
) -> Result<Arc<Texture>, String> {
    if device.lost.load(Ordering::Acquire) {
        return Err("image creation on a lost device".into());
    }
    let format = convert::format(d.format).ok_or("unsupported texture format")?;
    let (block_width, _, _) = convert::block_info(format);
    if block_width > 1 && !device.has_feature(At1HalFeatureName_TextureCompressionBC) {
        return Err("BC texture compression is unavailable".into());
    }
    let size = vk::Extent3D {
        width: d.size.width,
        height: d.size.height,
        depth: d.size.depthOrArrayLayers,
    };
    if size.width == 0 || size.height == 0 || size.depth == 0 || d.mipLevelCount == 0 {
        return Err("empty texture extent or mip count".into());
    }
    if size.width > device.limits.maxTextureDimension2D
        || size.height > device.limits.maxTextureDimension2D
        || size.depth > device.limits.maxTextureArrayLayers
        || d.mipLevelCount > 32 - size.width.max(size.height).leading_zeros()
    {
        return Err("texture dimensions/mip levels exceed limits".into());
    }
    let samples = sample_flags(d.sampleCount).ok_or("invalid texture sample count")?;
    let scratch = d.usage & At1HalTextureUsage_ScratchWriteBeforeRead != 0;
    let usage = d.usage & !At1HalTextureUsage_ScratchWriteBeforeRead;
    if scratch
        && (usage != (At1HalTextureUsage_StorageBinding | At1HalTextureUsage_CopySrc)
            || format != vk::Format::R8G8B8A8_UNORM
            || d.sampleCount != 1
            || d.mipLevelCount != 1
            || size.depth != 1)
    {
        return Err("invalid write-before-read scratch texture".into());
    }
    let aspects = convert::aspects(format);
    let depth = aspects.intersects(vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL);
    let mut vk_usage = convert::texture_usage(usage);
    if depth {
        vk_usage &= !vk::ImageUsageFlags::COLOR_ATTACHMENT;
        vk_usage |= vk::ImageUsageFlags::DEPTH_STENCIL_ATTACHMENT;
    } else if d.sampleCount > 1 {
        vk_usage |= vk::ImageUsageFlags::COLOR_ATTACHMENT;
    }
    if vk_usage.is_empty() {
        return Err("texture has no Vulkan usage".into());
    }
    if d.viewFormatCount != 0 && d.viewFormats.is_null() {
        return Err("null texture view format list".into());
    }
    let mut view_formats = vec![format];
    for &view in slice(d.viewFormats, d.viewFormatCount) {
        let view = convert::format(view).ok_or("unsupported texture view format")?;
        if !compatible_format(format, view) {
            return Err("incompatible texture view format".into());
        }
        if !view_formats.contains(&view) {
            view_formats.push(view);
        }
    }
    let flags = if view_formats.len() > 1 {
        vk::ImageCreateFlags::MUTABLE_FORMAT
    } else {
        vk::ImageCreateFlags::empty()
    };
    let supported = device
        .adapter
        .instance
        .raw
        .get_physical_device_image_format_properties(
            device.adapter.raw,
            format,
            vk::ImageType::TYPE_2D,
            vk::ImageTiling::OPTIMAL,
            vk_usage,
            flags,
        )
        .map_err(|e| format!("unsupported image format/usage combination: {e}"))?;
    if !supported.sample_counts.contains(samples)
        || d.mipLevelCount > supported.max_mip_levels
        || size.depth > supported.max_array_layers
        || size.width > supported.max_extent.width
        || size.height > supported.max_extent.height
    {
        return Err("image format does not support requested dimensions or samples".into());
    }
    let mut format_list = vk::ImageFormatListCreateInfo::default().view_formats(&view_formats);
    let mut info = vk::ImageCreateInfo::default()
        .flags(flags)
        .image_type(vk::ImageType::TYPE_2D)
        .format(format)
        .extent(vk::Extent3D {
            width: size.width,
            height: size.height,
            depth: 1,
        })
        .mip_levels(d.mipLevelCount)
        .array_layers(size.depth)
        .samples(samples)
        .tiling(vk::ImageTiling::OPTIMAL)
        .usage(vk_usage)
        .sharing_mode(vk::SharingMode::EXCLUSIVE)
        .initial_layout(vk::ImageLayout::UNDEFINED);
    if view_formats.len() > 1 {
        info = info.push(&mut format_list);
    }
    let raw = device
        .raw
        .create_image(&info, None)
        .map_err(|e| format!("vkCreateImage: {e}"))?;
    let mut dedicated = vk::MemoryDedicatedRequirements::default();
    let mut requirements = vk::MemoryRequirements2::default().push(&mut dedicated);
    device.raw.get_image_memory_requirements2(
        &vk::ImageMemoryRequirementsInfo2::default().image(raw),
        &mut requirements,
    );
    let memory_requirements = requirements.memory_requirements;
    let label = label_view(d.label).unwrap_or_else(|| "AT1 image".into());
    let scheme = if dedicated.requires_dedicated_allocation != 0 {
        AllocationScheme::DedicatedImage(raw)
    } else {
        AllocationScheme::GpuAllocatorManaged
    };
    let allocation = match device
        .image_allocator
        .lock()
        .allocate(&AllocationCreateDesc {
            name: &label,
            requirements: memory_requirements,
            location: MemoryLocation::GpuOnly,
            linear: false,
            allocation_scheme: scheme,
        }) {
        Ok(value) => value,
        Err(e) => {
            device.raw.destroy_image(raw, None);
            return Err(format!("allocate image memory: {e}"));
        }
    };
    if let Err(e) = device
        .raw
        .bind_image_memory(raw, allocation.memory(), allocation.offset())
    {
        device.raw.destroy_image(raw, None);
        let _ = device.image_allocator.lock().free(allocation);
        return Err(format!("bind image memory: {e}"));
    }
    device.debug_name(raw, &label);
    device.counters.textures.fetch_add(1, Ordering::Relaxed);
    let texture = Arc::new(Texture {
        raw,
        storage: TextureStorage::Owned(Some(allocation)),
        device: device.clone(),
        size,
        mip_count: d.mipLevelCount,
        sample_count: d.sampleCount,
        format,
        format_c: d.format,
        usage,
        view_formats,
        boundary: image_read_scope(usage, aspects),
    });
    commands::initialize_texture(&device, &texture)?;
    Ok(texture)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateTexture(
    device: At1HalDevice,
    desc: *const At1HalTextureDescriptor,
) -> At1HalTexture {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    match create_texture(device.clone(), &*desc) {
        Ok(texture) => arc_handle(texture),
        Err(e) => {
            device.report_error(At1HalErrorType_Validation, &e);
            ptr::null_mut()
        }
    }
}

unsafe fn create_view(
    texture: Arc<Texture>,
    desc: *const At1HalTextureViewDescriptor,
) -> Result<Arc<TextureView>, String> {
    if texture.surface_is_retired() {
        return Err("view of a retired surface acquisition".into());
    }
    let default = At1HalTextureViewDescriptor {
        mipLevelCount: u32::MAX,
        arrayLayerCount: u32::MAX,
        ..Default::default()
    };
    let d = desc.as_ref().unwrap_or(&default);
    let format = if d.format == At1HalTextureFormat_Undefined {
        texture.format
    } else {
        convert::format(d.format).ok_or("unsupported view format")?
    };
    if !texture.view_formats.contains(&format) {
        return Err("view format was not enabled on this image".into());
    }
    let dimension = if d.dimension == At1HalTextureViewDimension_Undefined {
        if texture.layers() > 1 {
            At1HalTextureViewDimension_2DArray
        } else {
            At1HalTextureViewDimension_2D
        }
    } else {
        d.dimension
    };
    let view_type = match dimension {
        At1HalTextureViewDimension_2D => vk::ImageViewType::TYPE_2D,
        At1HalTextureViewDimension_2DArray => vk::ImageViewType::TYPE_2D_ARRAY,
        _ => return Err("only native 2D/2D-array image views are supported".into()),
    };
    let mips = if d.mipLevelCount == u32::MAX {
        texture.mip_count.saturating_sub(d.baseMipLevel)
    } else {
        d.mipLevelCount
    };
    let layers = if d.arrayLayerCount == u32::MAX {
        texture.layers().saturating_sub(d.baseArrayLayer)
    } else {
        d.arrayLayerCount
    };
    if mips == 0
        || layers == 0
        || d.baseMipLevel >= texture.mip_count
        || mips > texture.mip_count - d.baseMipLevel
        || d.baseArrayLayer >= texture.layers()
        || layers > texture.layers() - d.baseArrayLayer
        || (view_type == vk::ImageViewType::TYPE_2D && layers != 1)
    {
        return Err("image view subresource range is invalid".into());
    }
    let all_aspects = convert::aspects(format);
    let aspects = match d.aspect {
        At1HalTextureAspect_DepthOnly => vk::ImageAspectFlags::DEPTH,
        At1HalTextureAspect_StencilOnly => vk::ImageAspectFlags::STENCIL,
        At1HalTextureAspect_Undefined | At1HalTextureAspect_All => all_aspects,
        _ => return Err("invalid view aspect".into()),
    };
    if !all_aspects.contains(aspects) {
        return Err("view aspect is not present in the format".into());
    }
    let range = vk::ImageSubresourceRange::default()
        .aspect_mask(aspects)
        .base_mip_level(d.baseMipLevel)
        .level_count(mips)
        .base_array_layer(d.baseArrayLayer)
        .layer_count(layers);
    if d.usage & !texture.usage != 0 {
        return Err("view usage exceeds image usage".into());
    }
    // A native swapchain image always has one color mip and one layer. Keep
    // its ordinary 2D view for the whole generation instead of allocating and
    // destroying a driver object on every presentation. Other view shapes or
    // usage restrictions keep their independent native ownership.
    let shared = texture
        .surface_frame()
        .filter(|_| {
            view_type == vk::ImageViewType::TYPE_2D
                && format == texture.format
                && aspects == vk::ImageAspectFlags::COLOR
                && d.baseMipLevel == 0
                && mips == 1
                && d.baseArrayLayer == 0
                && layers == 1
                && (d.usage == 0 || d.usage == texture.usage)
        })
        .and_then(|frame| frame.default_view());
    let mut info = vk::ImageViewCreateInfo::default()
        .image(texture.raw)
        .view_type(view_type)
        .format(format)
        .subresource_range(range);
    let mut usage_info = vk::ImageViewUsageCreateInfo::default();
    if d.usage != 0 {
        let mut usage = convert::texture_usage(d.usage);
        if all_aspects.intersects(vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL)
            && usage.contains(vk::ImageUsageFlags::COLOR_ATTACHMENT)
        {
            usage &= !vk::ImageUsageFlags::COLOR_ATTACHMENT;
            usage |= vk::ImageUsageFlags::DEPTH_STENCIL_ATTACHMENT;
        }
        usage_info = usage_info.usage(usage);
        info = info.push(&mut usage_info);
    }
    let raw = if let Some(raw) = shared {
        raw
    } else {
        let raw = texture
            .device
            .raw
            .create_image_view(&info, None)
            .map_err(|e| format!("vkCreateImageView: {e}"))?;
        if let Some(label) = label_view(d.label) {
            texture.device.debug_name(raw, &label);
        }
        raw
    };
    texture
        .device
        .counters
        .texture_views
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(TextureView {
        raw,
        owns_raw: shared.is_none(),
        texture,
        range,
        format,
        dimension,
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureCreateView(
    texture: At1HalTexture,
    desc: *const At1HalTextureViewDescriptor,
) -> At1HalTextureView {
    if texture.is_null() {
        return ptr::null_mut();
    }
    let texture = clone_handle::<Texture, _>(texture);
    match create_view(texture.clone(), desc) {
        Ok(view) => arc_handle(view),
        Err(e) => {
            texture.device.report_error(At1HalErrorType_Validation, &e);
            ptr::null_mut()
        }
    }
}

unsafe fn create_sampler(
    device: Arc<Device>,
    desc: *const At1HalSamplerDescriptor,
) -> Result<Arc<Sampler>, String> {
    let default = At1HalSamplerDescriptor {
        lodMaxClamp: 32.0,
        maxAnisotropy: 1,
        ..Default::default()
    };
    let d = desc.as_ref().unwrap_or(&default);
    if !d.lodMinClamp.is_finite()
        || !d.lodMaxClamp.is_finite()
        || d.lodMinClamp < 0.0
        || d.lodMaxClamp < d.lodMinClamp
    {
        return Err("invalid sampler LOD range".into());
    }
    let anisotropy = d.maxAnisotropy.max(1) as f32;
    if anisotropy > 1.0
        && (device.vk_features.sampler_anisotropy == 0
            || anisotropy > device.adapter.properties.limits.max_sampler_anisotropy)
    {
        return Err("requested sampler anisotropy is unsupported".into());
    }
    let address = |v| match v {
        At1HalAddressMode_Repeat => vk::SamplerAddressMode::REPEAT,
        At1HalAddressMode_MirrorRepeat => vk::SamplerAddressMode::MIRRORED_REPEAT,
        _ => vk::SamplerAddressMode::CLAMP_TO_EDGE,
    };
    let filter = |v| {
        if v == At1HalFilterMode_Linear {
            vk::Filter::LINEAR
        } else {
            vk::Filter::NEAREST
        }
    };
    let info = vk::SamplerCreateInfo::default()
        .mag_filter(filter(d.magFilter))
        .min_filter(filter(d.minFilter))
        .mipmap_mode(if d.mipmapFilter == At1HalMipmapFilterMode_Linear {
            vk::SamplerMipmapMode::LINEAR
        } else {
            vk::SamplerMipmapMode::NEAREST
        })
        .address_mode_u(address(d.addressModeU))
        .address_mode_v(address(d.addressModeV))
        .address_mode_w(address(d.addressModeW))
        .min_lod(d.lodMinClamp)
        .max_lod(d.lodMaxClamp)
        .anisotropy_enable(anisotropy > 1.0)
        .max_anisotropy(anisotropy)
        .compare_enable(d.compare != At1HalCompareFunction_Undefined)
        .compare_op(convert::compare(d.compare));
    let raw = device
        .raw
        .create_sampler(&info, None)
        .map_err(|e| format!("vkCreateSampler: {e}"))?;
    if let Some(label) = label_view(d.label) {
        device.debug_name(raw, &label);
    }
    Ok(Arc::new(Sampler { raw, device }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateSampler(
    device: At1HalDevice,
    desc: *const At1HalSamplerDescriptor,
) -> At1HalSampler {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    match create_sampler(device.clone(), desc) {
        Ok(sampler) => arc_handle(sampler),
        Err(e) => {
            device.report_error(At1HalErrorType_Validation, &e);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateQuerySet(
    device: At1HalDevice,
    desc: *const At1HalQuerySetDescriptor,
) -> At1HalQuerySet {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let ty = match d.type_ {
        At1HalQueryType_Timestamp if device.has_feature(At1HalFeatureName_TimestampQuery) => {
            vk::QueryType::TIMESTAMP
        }
        At1HalQueryType_Occlusion => vk::QueryType::OCCLUSION,
        _ => {
            device.report_error(At1HalErrorType_Validation, "unsupported query type");
            return ptr::null_mut();
        }
    };
    if d.count == 0 {
        device.report_error(At1HalErrorType_Validation, "query count is zero");
        return ptr::null_mut();
    }
    match device.raw.create_query_pool(
        &vk::QueryPoolCreateInfo::default()
            .query_type(ty)
            .query_count(d.count),
        None,
    ) {
        Ok(raw) => {
            if let Some(label) = label_view(d.label) {
                device.debug_name(raw, &label);
            }
            device.counters.query_sets.fetch_add(1, Ordering::Relaxed);
            arc_handle(Arc::new(QuerySet {
                raw,
                device,
                count: d.count,
                ty: d.type_,
            }))
        }
        Err(e) => {
            device.report_error(
                At1HalErrorType_OutOfMemory,
                &format!("vkCreateQueryPool: {e}"),
            );
            ptr::null_mut()
        }
    }
}

macro_rules! refs {
    ($ty:ty, $h:ty, $add:ident, $release:ident) => {
        #[no_mangle]
        pub unsafe extern "C" fn $add(h: $h) {
            add_ref::<$ty, _>(h)
        }
        #[no_mangle]
        pub unsafe extern "C" fn $release(h: $h) {
            release::<$ty, _>(h)
        }
    };
}
refs!(
    Buffer,
    At1HalBuffer,
    at1HalBufferAddRef,
    at1HalBufferRelease
);
refs!(
    TextureView,
    At1HalTextureView,
    at1HalTextureViewAddRef,
    at1HalTextureViewRelease
);
refs!(
    Sampler,
    At1HalSampler,
    at1HalSamplerAddRef,
    at1HalSamplerRelease
);
refs!(
    QuerySet,
    At1HalQuerySet,
    at1HalQuerySetAddRef,
    at1HalQuerySetRelease
);
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureAddRef(h: At1HalTexture) {
    if h.is_null() {
        return;
    }
    if let Some(frame) = ref_handle::<Texture, _>(h).surface_frame() {
        frame.public_refs.fetch_add(1, Ordering::Relaxed);
    }
    add_ref::<Texture, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureRelease(h: At1HalTexture) {
    if h.is_null() {
        return;
    }
    let texture = Arc::from_raw(h.cast::<Texture>());
    if let Some(frame) = texture.surface_frame() {
        if frame.public_refs.fetch_sub(1, Ordering::AcqRel) == 1
            && !frame.retired.load(Ordering::Acquire)
        {
            if let Some(surface) = frame.surface.upgrade() {
                surface.discard_if_current(&texture);
            }
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetSize(h: At1HalBuffer) -> u64 {
    ref_handle::<Buffer, _>(h).size
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetUsage(h: At1HalBuffer) -> u64 {
    ref_handle::<Buffer, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetWidth(h: At1HalTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.width
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetHeight(h: At1HalTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.height
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetDepthOrArrayLayers(h: At1HalTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.depth
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetMipLevelCount(h: At1HalTexture) -> u32 {
    ref_handle::<Texture, _>(h).mip_count
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetSampleCount(h: At1HalTexture) -> u32 {
    ref_handle::<Texture, _>(h).sample_count
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetUsage(h: At1HalTexture) -> u64 {
    ref_handle::<Texture, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureGetFormat(h: At1HalTexture) -> At1HalTextureFormat {
    ref_handle::<Texture, _>(h).format_c
}
