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
    pub usage: u32,
    pub memory: u32,
    pub allocation: Option<Allocation>,
    boundary: BufferState,
    pub upload_reserved: AtomicBool,
}
unsafe impl Sync for Buffer {}
impl Buffer {
    pub fn boundary(&self) -> BufferState { self.boundary }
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
            self.device.raw.destroy_buffer(self.raw, None);
        }
        if let Some(allocation) = self.allocation.take() {
            self.device.counters.buffer_bytes.fetch_sub(allocation.size(), Ordering::Relaxed);
            if let Err(e) = self.device.allocator.lock().free(allocation) {
                self.device.report_error(
                    At1VkErrorType_Internal,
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
#[derive(Default)]
pub(crate) struct DisplayPaint {
    pub writers: std::sync::atomic::AtomicUsize,
    pub serial: std::sync::atomic::AtomicU64,
}
impl DisplayPaint {
    pub fn submitted(&self) {
        static NEXT: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
        self.serial.store(NEXT.fetch_add(1, Ordering::Relaxed), Ordering::Release);
        self.writers.fetch_sub(1, Ordering::Release);
    }
}
pub(crate) struct Texture {
    pub raw: vk::Image,
    pub storage: TextureStorage,
    pub display_paint: Option<DisplayPaint>,
    pub device: Arc<Device>,
    // This ABI only creates 2D and 2D-array images; depth is the array count.
    pub size: vk::Extent3D,
    pub mip_count: u32,
    pub format: vk::Format,
    pub usage: u32,
    pub(super) view: Option<vk::ImageView>,
    pub boundary: TextureState,
}
unsafe impl Sync for Texture {}
impl Texture {
    pub fn boundary(&self) -> TextureState { self.boundary }
    pub fn range(&self) -> vk::ImageSubresourceRange {
        vk::ImageSubresourceRange::default().aspect_mask(convert::aspects(self.format))
            .level_count(self.mip_count).layer_count(self.layers())
    }
    pub fn image_view(&self) -> vk::ImageView { self.view.unwrap() }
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
    pub fn layers(&self) -> u32 {
        self.size.depth
    }
}
impl Drop for Texture {
    fn drop(&mut self) {
        let view = self.view.take();
        if view.is_some() && !self.is_surface() {
            self.device.counters.texture_views.fetch_sub(1, Ordering::Relaxed);
        }
        if let TextureStorage::Owned(allocation) = &mut self.storage {
            unsafe {
                if let Some(view) = view {
                    self.device.raw.destroy_image_view(view, None);
                }
                self.device.raw.destroy_image(self.raw, None);
            }
            if let Some(allocation) = allocation.take() {
                self.device.counters.image_bytes.fetch_sub(allocation.size(), Ordering::Relaxed);
                if let Err(e) = self.device.image_allocator.lock().free(allocation) {
                    self.device.report_error(
                        At1VkErrorType_Internal,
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
pub(crate) struct Sampler {
    pub raw: vk::Sampler,
    pub device: Arc<Device>,
}
impl Drop for Sampler {
    fn drop(&mut self) {
        unsafe { self.device.raw.destroy_sampler(self.raw, None) }
    }
}
fn buffer_read_scope(usage: u32, memory: u32) -> BufferState {
    let mut state = BufferState::default();
    let shaders = vk::PipelineStageFlags2::VERTEX_SHADER
        | vk::PipelineStageFlags2::FRAGMENT_SHADER | vk::PipelineStageFlags2::COMPUTE_SHADER;
    if usage & At1VkBufferUsage_Uniform != 0 {
        state.stage |= shaders; state.access |= vk::AccessFlags2::UNIFORM_READ;
    }
    if usage & At1VkBufferUsage_Storage != 0 {
        state.stage |= shaders; state.access |= vk::AccessFlags2::SHADER_STORAGE_READ;
    }
    if usage & At1VkBufferUsage_Vertex != 0 {
        state.stage |= vk::PipelineStageFlags2::VERTEX_INPUT;
        state.access |= vk::AccessFlags2::VERTEX_ATTRIBUTE_READ;
    }
    if usage & At1VkBufferUsage_Index != 0 {
        state.stage |= vk::PipelineStageFlags2::INDEX_INPUT;
        state.access |= vk::AccessFlags2::INDEX_READ;
    }
    if usage & At1VkBufferUsage_Indirect != 0 {
        state.stage |= vk::PipelineStageFlags2::DRAW_INDIRECT;
        state.access |= vk::AccessFlags2::INDIRECT_COMMAND_READ;
    }
    if usage & At1VkBufferUsage_CopySrc != 0 {
        state.stage |= vk::PipelineStageFlags2::COPY;
        state.access |= vk::AccessFlags2::TRANSFER_READ;
    }
    if memory == At1VkMemory_Readback {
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
// All command lists use one stable swapchain-image boundary, just as
// ordinary textures do. Restrict its execution scope to the configured usage;
// a second list may load pixels written by the first list in the same submit.
pub(crate) fn surface_boundary(usage: u32) -> TextureState {
    let mut stage=vk::PipelineStageFlags2::empty();
    if usage & At1VkTextureUsage_ColorAttachment != 0 {
        stage |= vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT;
    }
    if usage & (At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst) != 0 {
        stage |= vk::PipelineStageFlags2::ALL_TRANSFER;
    }
    if usage & (At1VkTextureUsage_StorageBinding | At1VkTextureUsage_TextureBinding) != 0 {
        stage |= vk::PipelineStageFlags2::VERTEX_SHADER | vk::PipelineStageFlags2::FRAGMENT_SHADER |
            vk::PipelineStageFlags2::COMPUTE_SHADER;
    }
    TextureState {
        stage,
        access: vk::AccessFlags2::MEMORY_READ | vk::AccessFlags2::MEMORY_WRITE,
        layout: vk::ImageLayout::PRESENT_SRC_KHR,
    }
}
fn image_read_scope(usage: u32) -> TextureState {
    let shaders = vk::PipelineStageFlags2::VERTEX_SHADER
        | vk::PipelineStageFlags2::FRAGMENT_SHADER | vk::PipelineStageFlags2::COMPUTE_SHADER;
    let (stage, access, layout) = if usage & At1VkTextureUsage_StorageBinding != 0 {
        (shaders, vk::AccessFlags2::SHADER_STORAGE_READ
            | if usage & At1VkTextureUsage_TextureBinding != 0 {
                vk::AccessFlags2::SHADER_SAMPLED_READ
            } else { vk::AccessFlags2::empty() }, vk::ImageLayout::GENERAL)
    } else if usage & (At1VkTextureUsage_TextureBinding | At1VkTextureUsage_DepthStencilAttachment)
        == (At1VkTextureUsage_TextureBinding | At1VkTextureUsage_DepthStencilAttachment) {
        // A sampled depth plane may also be the stable read-only attachment
        // during ordered storage composition. One layout serves both readers.
        (shaders | vk::PipelineStageFlags2::EARLY_FRAGMENT_TESTS | vk::PipelineStageFlags2::LATE_FRAGMENT_TESTS,
         vk::AccessFlags2::SHADER_SAMPLED_READ | vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_READ,
         vk::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL)
    } else if usage & At1VkTextureUsage_TextureBinding != 0 {
        (shaders, vk::AccessFlags2::SHADER_SAMPLED_READ, vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL)
    } else if usage & At1VkTextureUsage_DepthStencilAttachment != 0 {
        (vk::PipelineStageFlags2::EARLY_FRAGMENT_TESTS | vk::PipelineStageFlags2::LATE_FRAGMENT_TESTS,
         vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_READ, vk::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
    } else if usage & At1VkTextureUsage_ColorAttachment != 0 {
        (vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT, vk::AccessFlags2::COLOR_ATTACHMENT_READ,
         vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL)
    } else if usage & At1VkTextureUsage_InputAttachment != 0 {
        (vk::PipelineStageFlags2::FRAGMENT_SHADER, vk::AccessFlags2::INPUT_ATTACHMENT_READ,
         vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL)
    } else if usage & At1VkTextureUsage_CopySrc != 0 {
        (vk::PipelineStageFlags2::COPY, vk::AccessFlags2::TRANSFER_READ,
         vk::ImageLayout::TRANSFER_SRC_OPTIMAL)
    } else {
        // A transfer-only destination has no reader and cannot transition
        // to TRANSFER_SRC_OPTIMAL without the corresponding usage bit.
        (vk::PipelineStageFlags2::COPY, vk::AccessFlags2::NONE,
         vk::ImageLayout::TRANSFER_DST_OPTIMAL)
    };
    // A storage-backed scene plane can be read by a later copy while
    // staying in GENERAL. Publish that reader even if an independent
    // operation ended the local transition chain before the copy.
    let stable_copy = layout == vk::ImageLayout::GENERAL && usage & At1VkTextureUsage_CopySrc != 0;
    TextureState {
        stage: stage | if stable_copy { vk::PipelineStageFlags2::COPY } else { vk::PipelineStageFlags2::empty() },
        access: access | if stable_copy { vk::AccessFlags2::TRANSFER_READ } else { vk::AccessFlags2::empty() },
        layout,
    }
}

#[test]
fn transfer_boundaries_require_the_corresponding_usage() {
    for usage in [At1VkTextureUsage_CopyDst, At1VkTextureUsage_CopySrc,
                  At1VkTextureUsage_CopyDst | At1VkTextureUsage_CopySrc,
                  At1VkTextureUsage_InputAttachment | At1VkTextureUsage_CopyDst] {
        let scope = image_read_scope(usage);
        match scope.layout {
            vk::ImageLayout::TRANSFER_SRC_OPTIMAL => assert_ne!(usage & At1VkTextureUsage_CopySrc, 0),
            vk::ImageLayout::TRANSFER_DST_OPTIMAL => assert_ne!(usage & At1VkTextureUsage_CopyDst, 0),
            vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL => assert_ne!(usage & At1VkTextureUsage_InputAttachment, 0),
            _ => panic!("unexpected transfer boundary layout"),
        }
    }
}

// Copy-only uploads are consumed once by the transfer engine. Prefer system
// memory over a discrete GPU's BAR aperture, while allowing primary mapped
// uniforms/vertices to use device-local host-visible memory. Readback prefers
// cached host memory. This policy is independent of allocator block sizing.
fn buffer_memory_policy(
    properties: &vk::PhysicalDeviceMemoryProperties,
    compatible: u32,
    usage: u32,
    memory: u32,
) -> (u32, MemoryLocation) {
    if memory == At1VkMemory_Device {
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
    let readback = memory == At1VkMemory_Readback;
    let copy_only =
        !readback && usage == At1VkBufferUsage_CopySrc;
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

pub(crate) fn create_buffer_named(
    device: Arc<Device>,
    size: u64,
    usage: u32,
    memory: u32,
    label: &str,
) -> Result<Arc<Buffer>, String> {
    if device.lost.load(Ordering::Acquire) {
        return Err("buffer creation on a lost device".into());
    }
    if size > device.adapter.max_buffer_size || size > isize::MAX as u64 {
        return Err("buffer exceeds device/host address limit".into());
    }
    let actual_size = size.max(4).checked_add(3).ok_or("buffer size overflow")? & !3;
    if actual_size > device.adapter.max_buffer_size {
        return Err("aligned buffer exceeds device limit".into());
    }
    if !matches!(
        memory,
        At1VkMemory_Device | At1VkMemory_Upload | At1VkMemory_Readback
    ) {
        return Err("invalid Vulkan buffer memory class".into());
    }
    let host = memory != At1VkMemory_Device;
    let buffer_usage = vk::BufferUsageFlags::from_raw(usage);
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
        // The resource owns its native handle as soon as creation succeeds.
        // Allocation, binding and mapping failures use the ordinary destructor.
        device.counters.buffers.fetch_add(1, Ordering::Relaxed);
        let mut buffer = Buffer {
            raw,
            device: device.clone(),
            size,
            allocation_size: actual_size,
            usage,
            memory,
            allocation: None,
            boundary: buffer_read_scope(usage, memory),
            upload_reserved: AtomicBool::new(false),
        };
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
        let allocation = device.allocator.lock().allocate(&AllocationCreateDesc {
            name: label,
            requirements,
            location,
            linear: true,
            allocation_scheme: scheme,
        }).map_err(|error| format!("allocate buffer memory: {error}"))?;
        device.counters.buffer_bytes.fetch_add(allocation.size(), Ordering::Relaxed);
        let allocation = buffer.allocation.insert(allocation);
        device.raw.bind_buffer_memory(raw, allocation.memory(), allocation.offset())
            .map_err(|error| format!("bind buffer memory: {error}"))?;
        if host && allocation.mapped_ptr().is_none() {
            return Err("host-visible buffer allocation was not mapped".into());
        }
        device.debug_name(raw, label);
        Ok(Arc::new(buffer))
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateBuffer(
    device: At1VkDevice,
    desc: *const At1VkBufferDescriptor,
) -> At1VkBuffer {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let label = label_view(d.label).unwrap_or_else(|| "AT1 buffer".into());
    created(&device, create_buffer_named(device.clone(), d.size, d.usage, d.memory, &label))
}

#[no_mangle]
pub unsafe extern "C" fn at1VkBufferHostPointer(handle: At1VkBuffer) -> *mut std::ffi::c_void {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory == At1VkMemory_Device {
        return ptr::null_mut();
    }
    buffer
        .mapped_ptr()
        .map_or(ptr::null_mut(), |p| p.as_ptr().cast())
}

#[no_mangle]
pub unsafe extern "C" fn at1VkBufferFlush(
    handle: At1VkBuffer,
    offset: u64,
    size: u64,
) -> At1VkBool {
    if handle.is_null() {
        return 0;
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory != At1VkMemory_Upload || offset > buffer.size || size > buffer.size - offset {
        return 0;
    }
    match buffer.flush(offset, size) {
        Ok(()) => 1,
        Err(error) => {
            buffer.device.report_error(
                At1VkErrorType_Internal,
                &format!("flush upload memory: {error}"),
            );
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkBufferInvalidate(
    handle: At1VkBuffer,
    offset: u64,
    size: u64,
) -> At1VkBool {
    if handle.is_null() {
        return 0;
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    if buffer.memory != At1VkMemory_Readback || offset > buffer.size || size > buffer.size - offset
    {
        return 0;
    }
    match buffer.invalidate(offset, size) {
        Ok(()) => 1,
        Err(error) => {
            buffer.device.report_error(
                At1VkErrorType_Internal,
                &format!("invalidate readback memory: {error}"),
            );
            0
        }
    }
}

unsafe fn create_texture(
    device: Arc<Device>,
    d: &At1VkTextureDescriptor,
) -> Result<Arc<Texture>, String> {
    if device.lost.load(Ordering::Acquire) {
        return Err("image creation on a lost device".into());
    }
    let format = vk::Format::from_raw(d.format as i32);
    let (block_width, _, _) = convert::block_info(format).ok_or("unsupported texture format")?;
    if block_width > 1 && !device.has_feature(At1VkFeatureName_TextureCompressionBC) {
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
    if size.width > device.adapter.properties.limits.max_image_dimension2_d
        || size.height > device.adapter.properties.limits.max_image_dimension2_d
        || size.depth > device.adapter.properties.limits.max_image_array_layers
        || d.mipLevelCount > 32 - size.width.max(size.height).leading_zeros()
    {
        return Err("texture dimensions/mip levels exceed limits".into());
    }
    let usage = d.usage;
    let mut boundary = image_read_scope(usage);
    if d.sceneSnapshot != 0 {
        if usage != (At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst)
            || size.depth != 1 || d.mipLevelCount != 1
            || !matches!(format, vk::Format::R8G8B8A8_UNORM | vk::Format::R32_UINT)
        {
            return Err("Scene snapshots require a single sampled/copy-destination color plane".into());
        }
        // Leave the scratch in the same layout for copies and descriptor reads.
        // Transfer writes still publish visibility to shader reads.
        boundary.layout = vk::ImageLayout::GENERAL;
    }
    let vk_usage = vk::ImageUsageFlags::from_raw(usage);
    if vk_usage.is_empty() {
        return Err("texture has no Vulkan usage".into());
    }
    let supported = device.adapter.image_limits(format, vk_usage)
        .map_err(|e| format!("unsupported image format/usage combination: {e}"))?;
    if !supported.sample_counts.contains(vk::SampleCountFlags::TYPE_1)
        || d.mipLevelCount > supported.max_mip_levels
        || size.depth > supported.max_array_layers
        || size.width > supported.max_extent.width
        || size.height > supported.max_extent.height
    {
        return Err("image format does not support requested dimensions or samples".into());
    }
    let info = vk::ImageCreateInfo::default()
        .image_type(vk::ImageType::TYPE_2D)
        .format(format)
        .extent(vk::Extent3D {
            width: size.width,
            height: size.height,
            depth: 1,
        })
        .mip_levels(d.mipLevelCount)
        .array_layers(size.depth)
        .samples(vk::SampleCountFlags::TYPE_1)
        .tiling(vk::ImageTiling::OPTIMAL)
        .usage(vk_usage)
        .sharing_mode(vk::SharingMode::EXCLUSIVE)
        .initial_layout(vk::ImageLayout::UNDEFINED);
    let raw = device
        .raw
        .create_image(&info, None)
        .map_err(|e| format!("vkCreateImage: {e}"))?;
    device.counters.textures.fetch_add(1, Ordering::Relaxed);
    let mut texture = Texture {
        raw,
        storage: TextureStorage::Owned(None),
        display_paint: (d.trackDisplayPaint != 0).then(DisplayPaint::default),
        device: device.clone(),
        size,
        mip_count: d.mipLevelCount,
        format,
        usage,
        view: None,
        boundary,
    };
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
    let allocation = device.image_allocator.lock().allocate(&AllocationCreateDesc {
        name: &label,
        requirements: memory_requirements,
        location: MemoryLocation::GpuOnly,
        linear: false,
        allocation_scheme: scheme,
    }).map_err(|error| format!("allocate image memory: {error}"))?;
    device.counters.image_bytes.fetch_add(allocation.size(), Ordering::Relaxed);
    let bound = device.raw.bind_image_memory(raw, allocation.memory(), allocation.offset());
    texture.storage = TextureStorage::Owned(Some(allocation));
    bound.map_err(|error| format!("bind image memory: {error}"))?;
    device.debug_name(raw, &label);
    if usage & (At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_DepthStencilAttachment | At1VkTextureUsage_TextureBinding
        | At1VkTextureUsage_StorageBinding) != 0 {
        let view_type = if texture.layers() == 1 { vk::ImageViewType::TYPE_2D }
                        else { vk::ImageViewType::TYPE_2D_ARRAY };
        let info = vk::ImageViewCreateInfo::default().image(raw).view_type(view_type)
            .format(format).subresource_range(texture.range());
        texture.view = Some(device.raw.create_image_view(&info, None)
            .map_err(|error| format!("vkCreateImageView: {error}"))?);
        device.counters.texture_views.fetch_add(1, Ordering::Relaxed);
    }
    let texture = Arc::new(texture);
    commands::initialize_texture(&device, &texture)?;
    Ok(texture)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateTexture(
    device: At1VkDevice,
    desc: *const At1VkTextureDescriptor,
) -> At1VkTexture {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(&device, create_texture(device.clone(), &*desc))
}

unsafe fn create_sampler(
    device: Arc<Device>,
    desc: *const At1VkSamplerDescriptor,
) -> Result<Arc<Sampler>, String> {
    let default = At1VkSamplerDescriptor {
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
        At1VkAddressMode_Repeat => vk::SamplerAddressMode::REPEAT,
        At1VkAddressMode_MirrorRepeat => vk::SamplerAddressMode::MIRRORED_REPEAT,
        _ => vk::SamplerAddressMode::CLAMP_TO_EDGE,
    };
    let filter = |v| {
        if v == At1VkFilterMode_Linear {
            vk::Filter::LINEAR
        } else {
            vk::Filter::NEAREST
        }
    };
    let info = vk::SamplerCreateInfo::default()
        .mag_filter(filter(d.magFilter))
        .min_filter(filter(d.minFilter))
        .mipmap_mode(if d.mipmapFilter == At1VkMipmapFilterMode_Linear {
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
        .compare_enable(d.compare != At1VkCompareFunction_Undefined)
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
pub unsafe extern "C" fn at1VkDeviceCreateSampler(
    device: At1VkDevice,
    desc: *const At1VkSamplerDescriptor,
) -> At1VkSampler {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(&device, create_sampler(device.clone(), desc))
}
reference_api!(Buffer, at1VkBufferRelease, At1VkBuffer, at1VkBufferAddRef);
reference_api!(Sampler, at1VkSamplerRelease, At1VkSampler);
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureAddRef(h: At1VkTexture) -> At1VkTexture {
    if h.is_null() {
        return h;
    }
    if let Some(frame) = ref_handle::<Texture, _>(h).surface_frame() {
        frame.public_refs.fetch_add(1, Ordering::Relaxed);
    }
    add_ref::<Texture, _>(h);
    h
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTakeRetiredSampledTexture(
    owner: *mut At1VkTexture,
    format: At1VkTextureFormat,
    width: u32,
    height: u32,
    levels: u32,
) -> At1VkTexture {
    let Some(slot) = owner.as_mut() else { return ptr::null_mut(); };
    if slot.is_null() { return ptr::null_mut(); }
    // Borrow the caller's reference itself. Cloning would introduce a second
    // owner. get_mut also excludes a weak reference that could be upgraded.
    let mut handle = std::mem::ManuallyDrop::new(Arc::from_raw((*slot).cast::<Texture>()));
    let Some(image) = Arc::get_mut(&mut handle) else { return ptr::null_mut(); };
    let required = At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst;
    if image.is_surface() || image.display_paint.is_some()
        || image.usage & !At1VkTextureUsage_CopySrc != required
        || image.format.as_raw() != format as i32 || image.layers() != 1
        || image.size.width != width || image.size.height != height || image.mip_count != levels
    {
        return ptr::null_mut();
    }
    std::mem::replace(slot, ptr::null_mut())
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureRelease(h: At1VkTexture) {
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
pub unsafe extern "C" fn at1VkBufferGetSize(h: At1VkBuffer) -> u64 {
    ref_handle::<Buffer, _>(h).size
}
#[no_mangle]
pub unsafe extern "C" fn at1VkBufferGetUsage(h: At1VkBuffer) -> At1VkBufferUsage {
    ref_handle::<Buffer, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetWidth(h: At1VkTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.width
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetHeight(h: At1VkTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.height
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetDepthOrArrayLayers(h: At1VkTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.depth
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetMipLevelCount(h: At1VkTexture) -> u32 {
    ref_handle::<Texture, _>(h).mip_count
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureDisplayPaint(h: At1VkTexture) -> u64 {
    let Some(texture) = h.cast::<Texture>().as_ref() else { return 0 };
    match &texture.display_paint {
        Some(paint) if paint.writers.load(Ordering::Acquire) == 0 => paint.serial.load(Ordering::Acquire),
        _ => 0,
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetUsage(h: At1VkTexture) -> At1VkTextureUsage {
    ref_handle::<Texture, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn at1VkTextureGetFormat(h: At1VkTexture) -> At1VkTextureFormat {
    ref_handle::<Texture, _>(h).format.as_raw() as u32
}
