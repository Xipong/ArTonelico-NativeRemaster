use crate::*;
use ffi::*;
use std::{cell::UnsafeCell, ptr, sync::{atomic::AtomicUsize, Weak}};

pub(crate) struct BufferState {
    pub usage: wgt::BufferUses,
    pub initialized: bool,
}

pub(crate) struct Buffer {
    pub raw: Option<Box<dyn hal::DynBuffer>>,
    pub device: Arc<Device>,
    pub size: u64,
    pub allocation_size: u64,
    pub usage: u64,
    // Queue submission is the sole reader/writer of this state. Recording keeps
    // its own first/last uses until the device queue lock establishes order.
    pub state: UnsafeCell<BufferState>,
    pub map_generation: std::sync::atomic::AtomicU64,
    cpu_owned: Option<AtomicBool>,
    pub mapping: Mutex<commands::Mapping>,
    pub prefix_staging: Mutex<Option<Arc<commands::PrefixStaging>>>,
}
// `state` is protected by device.state; `mapping` retains its separate lock
// because map completion and CPU unmap also run outside the queue lock.
unsafe impl Sync for Buffer {}
impl Buffer {
    pub fn raw(&self) -> &dyn hal::DynBuffer {
        self.raw.as_deref().unwrap()
    }
    pub fn can_be_cpu_owned(&self) -> bool {
        self.usage & (At1HalBufferUsage_MapRead | At1HalBufferUsage_MapWrite) != 0
            || self.is_cpu_owned()
    }
    pub fn is_cpu_owned(&self) -> bool {
        self.cpu_owned.as_ref().is_some_and(|flag| flag.load(Ordering::Acquire))
    }
    pub fn set_cpu_owned(&self, value: bool) {
        self.cpu_owned.as_ref().unwrap().store(value, Ordering::Release);
    }
}
impl Drop for Buffer {
    fn drop(&mut self) {
        unsafe {
            commands::cleanup_mapping(self);
            self.device.raw.destroy_buffer(self.raw.take().unwrap());
        }
    }
}

/// The public texture handles collectively own the acquisition. Views and
/// recorded commands only retain resources until their submission fence.
pub(crate) struct SurfaceFrame {
    raw: UnsafeCell<Option<Box<dyn hal::DynSurfaceTexture>>>,
    surface: Weak<Surface>,
    public_refs: AtomicUsize,
    retired: AtomicBool,
}
// Acquisition consumption and submission are serialized by the device queue.
// The renderer carries a public handle throughout recording and presentation.
unsafe impl Send for SurfaceFrame {}
unsafe impl Sync for SurfaceFrame {}
impl SurfaceFrame {
    pub fn new(raw: Box<dyn hal::DynSurfaceTexture>, surface: Weak<Surface>) -> Self {
        Self {
            raw: UnsafeCell::new(Some(raw)),
            surface,
            public_refs: AtomicUsize::new(1),
            retired: AtomicBool::new(false),
        }
    }

    /// The caller holds the device queue lock, or is retiring an idle surface.
    pub unsafe fn take(&self) -> Option<Box<dyn hal::DynSurfaceTexture>> {
        self.retired.store(true, Ordering::Release);
        (*self.raw.get()).take()
    }
}
pub(crate) enum TextureStorage {
    Owned(Option<Box<dyn hal::DynTexture>>),
    Surface(SurfaceFrame),
}
#[derive(Clone, Copy)]
pub(crate) struct TextureState {
    pub usage: wgt::TextureUses,
    pub initialized: hal::FormatAspects,
}
impl TextureState {
    pub const NEW: Self = Self {
        usage: wgt::TextureUses::UNINITIALIZED,
        initialized: hal::FormatAspects::empty(),
    };
}
pub(crate) struct Texture {
    pub storage: TextureStorage,
    pub device: Arc<Device>,
    pub size: wgt::Extent3d,
    pub mip_count: u32,
    pub sample_count: u32,
    pub format: wgt::TextureFormat,
    pub usage: u64,
    // Access only while holding device.state, including present transitions.
    pub states: UnsafeCell<Vec<TextureState>>,
}
unsafe impl Sync for Texture {}
impl Texture {
    pub fn raw(&self) -> &dyn hal::DynTexture {
        match &self.storage {
            TextureStorage::Owned(raw) => raw.as_deref().unwrap(),
            TextureStorage::Surface(frame) => unsafe {
                (*frame.raw.get())
                    .as_deref()
                    .expect("surface acquisition already retired")
                    .borrow()
            },
        }
    }
    pub fn surface_raw(&self) -> Option<&dyn hal::DynSurfaceTexture> {
        match &self.storage {
            TextureStorage::Owned(_) => None,
            TextureStorage::Surface(frame) => unsafe { (*frame.raw.get()).as_deref() },
        }
    }
    pub fn is_surface(&self) -> bool {
        matches!(self.storage, TextureStorage::Surface(_))
    }
    pub fn surface_is_retired(&self) -> bool {
        matches!(&self.storage, TextureStorage::Surface(frame) if frame.retired.load(Ordering::Acquire))
    }
    pub fn layers(&self) -> u32 {
        self.size.depth_or_array_layers
    }
}
impl Drop for Texture {
    fn drop(&mut self) {
        if let TextureStorage::Owned(raw) = &mut self.storage {
            unsafe {
                self.device.raw.destroy_texture(raw.take().unwrap());
            }
        }
    }
}
pub(crate) struct TextureView {
    pub raw: Option<Box<dyn hal::DynTextureView>>,
    pub texture: Arc<Texture>,
    pub range: wgt::ImageSubresourceRange,
    pub format: wgt::TextureFormat,
    pub dimension: wgt::TextureViewDimension,
}
impl TextureView {
    pub fn raw(&self) -> &dyn hal::DynTextureView {
        self.raw.as_deref().unwrap()
    }
}
impl Drop for TextureView {
    fn drop(&mut self) {
        unsafe {
            self.texture
                .device
                .raw
                .destroy_texture_view(self.raw.take().unwrap());
        }
    }
}
pub(crate) struct Sampler {
    pub raw: Option<Box<dyn hal::DynSampler>>,
    pub device: Arc<Device>,
}
impl Sampler {
    pub fn raw(&self) -> &dyn hal::DynSampler {
        self.raw.as_deref().unwrap()
    }
}
impl Drop for Sampler {
    fn drop(&mut self) {
        unsafe {
            self.device.raw.destroy_sampler(self.raw.take().unwrap());
        }
    }
}
pub(crate) struct QuerySet {
    pub raw: Option<Box<dyn hal::DynQuerySet>>,
    pub device: Arc<Device>,
    pub count: u32,
    pub ty: wgt::QueryType,
}
impl QuerySet {
    pub fn raw(&self) -> &dyn hal::DynQuerySet {
        self.raw.as_deref().unwrap()
    }
}
impl Drop for QuerySet {
    fn drop(&mut self) {
        unsafe {
            self.device.raw.destroy_query_set(self.raw.take().unwrap());
        }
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
    if d.size > device.limits.max_buffer_size {
        eprintln!("[at1-hal] {}", "buffer exceeds device limit");
        return ptr::null_mut();
    }
    let label = label_view(d.label);
    // HAL may make a uniform's accessible range wider than its logical C
    // binding. Initialize that padding as well as the public buffer bytes.
    let alignment = if d.usage & At1HalBufferUsage_Uniform != 0 {
        device
            .adapter
            .capabilities
            .alignments
            .uniform_bounds_check_alignment
            .get()
            .max(4)
    } else {
        4
    };
    let actual_size = d.size.max(4).next_multiple_of(alignment);
    let descriptor = hal::BufferDescriptor {
        label: label.as_deref(),
        size: actual_size,
        usage: convert::buffer_uses(d.usage) | wgt::BufferUses::COPY_DST,
        memory_flags: hal::MemoryFlags::PREFER_COHERENT,
    };
    match device.raw.create_buffer(&descriptor) {
        Ok(raw) => {
            let mapping = if d.mappedAtCreation != 0 {
                commands::Mapping::initial(d.size as usize)
            } else {
                commands::Mapping::default()
            };
            arc_handle(Arc::new(Buffer {
                raw: Some(raw),
                device,
                size: d.size,
                allocation_size: actual_size,
                usage: d.usage,
                state: UnsafeCell::new(BufferState { usage: wgt::BufferUses::empty(), initialized: false }),
                map_generation: std::sync::atomic::AtomicU64::new(1),
                cpu_owned: (d.mappedAtCreation != 0 || d.usage & (At1HalBufferUsage_MapRead | At1HalBufferUsage_MapWrite) != 0)
                    .then(|| AtomicBool::new(d.mappedAtCreation != 0)),
                mapping: Mutex::new(mapping),
                prefix_staging: Mutex::new(None),
            }))
        }
        Err(e) => {
            eprintln!("[at1-hal] {}", &format!("create buffer: {e}"));
            ptr::null_mut()
        }
    }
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
    let d = &*desc;
    let Some(format) = convert::format(d.format) else {
        eprintln!("[at1-hal] {}", "unsupported texture format");
        return ptr::null_mut();
    };
    if format.is_compressed() && !device.features.contains(wgt::Features::TEXTURE_COMPRESSION_BC) {
        device.report_error(At1HalErrorType_Validation, "compressed texture feature was not enabled");
        return ptr::null_mut();
    }
    let size = wgt::Extent3d {
        width: d.size.width,
        height: d.size.height,
        depth_or_array_layers: d.size.depthOrArrayLayers,
    };
    if size.width == 0
        || size.height == 0
        || size.depth_or_array_layers == 0
        || d.mipLevelCount == 0
        || d.sampleCount == 0
    {
        device.report_error(
            At1HalErrorType_Validation,
            "empty texture extent, mip count or sample count",
        );
        return ptr::null_mut();
    }
    let label = label_view(d.label);
    let scratch = d.usage & At1HalTextureUsage_ScratchWriteBeforeRead != 0;
    let declared_usage = d.usage & !At1HalTextureUsage_ScratchWriteBeforeRead;
    if scratch && (declared_usage != (At1HalTextureUsage_StorageBinding | At1HalTextureUsage_CopySrc)
        || format != wgt::TextureFormat::Rgba8Unorm || d.sampleCount != 1
        || d.mipLevelCount != 1 || size.depth_or_array_layers != 1)
    {
        device.report_error(At1HalErrorType_Validation, "invalid write-before-read scratch texture");
        return ptr::null_mut();
    }
    let mut usage = convert::texture_uses(declared_usage, format);
    if d.sampleCount == 1 && !scratch {
        usage |= wgt::TextureUses::COPY_DST;
    }
    // Depth and multisample resources are initialized by a clear attachment.
    if format.is_depth_stencil_format() {
        usage |= wgt::TextureUses::DEPTH_STENCIL_WRITE;
    }
    if d.sampleCount > 1 && !format.is_depth_stencil_format() {
        usage |= wgt::TextureUses::COLOR_TARGET;
    }
    let descriptor = hal::TextureDescriptor {
        label: label.as_deref(),
        size,
        mip_level_count: d.mipLevelCount,
        sample_count: d.sampleCount,
        dimension: wgt::TextureDimension::D2,
        format,
        usage,
        memory_flags: hal::MemoryFlags::empty(),
        view_formats: slice(d.viewFormats, d.viewFormatCount)
            .iter()
            .filter_map(|f| convert::format(*f))
            .collect(),
    };
    match device.raw.create_texture(&descriptor) {
        Ok(raw) => {
            // Vulkan HAL 30.0.2 decrements this counter on destruction but
            // increments it only through add_raw_texture. Other backends
            // already count an owned texture when creating it.
            if device.adapter.info.backend == wgt::Backend::Vulkan {
                device.raw.add_raw_texture(raw.as_ref());
            }
            let count = (d.mipLevelCount * size.depth_or_array_layers) as usize;
            arc_handle(Arc::new(Texture {
                storage: TextureStorage::Owned(Some(raw)),
                device,
                size,
                mip_count: d.mipLevelCount,
                sample_count: d.sampleCount,
                format,
                usage: declared_usage,
                states: UnsafeCell::new(vec![if scratch {
                    // Waive only the software zero-content guarantee. The
                    // initial native layout/state transition remains required.
                    TextureState { initialized: hal::FormatAspects::COLOR, ..TextureState::NEW }
                } else { TextureState::NEW }; count]),
            }))
        }
        Err(e) => {
            eprintln!("[at1-hal] {}", &format!("create texture: {e}"));
            ptr::null_mut()
        }
    }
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
    if texture.surface_is_retired() {
        texture.device.report_error(At1HalErrorType_Validation, "view of a retired surface acquisition");
        return ptr::null_mut();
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
        let Some(f) = convert::format(d.format) else {
            texture
                .device
                .report_error(At1HalErrorType_Validation, "unsupported texture view format");
            return ptr::null_mut();
        };
        f
    };
    let dimension = if d.dimension == At1HalTextureViewDimension_Undefined && texture.layers() > 1 {
        wgt::TextureViewDimension::D2Array
    } else {
        convert::view_dimension(d.dimension)
    };
    let mip_count = if d.mipLevelCount == u32::MAX {
        texture.mip_count.saturating_sub(d.baseMipLevel)
    } else {
        d.mipLevelCount
    };
    let layers = if d.arrayLayerCount == u32::MAX {
        texture.layers().saturating_sub(d.baseArrayLayer)
    } else {
        d.arrayLayerCount
    };
    if mip_count == 0
        || layers == 0
        || d.baseMipLevel + mip_count > texture.mip_count
        || d.baseArrayLayer + layers > texture.layers()
    {
        texture
            .device
            .report_error(At1HalErrorType_Validation, "texture view range out of bounds");
        return ptr::null_mut();
    }
    let range = wgt::ImageSubresourceRange {
        aspect: convert::aspect(d.aspect),
        base_mip_level: d.baseMipLevel,
        mip_level_count: Some(mip_count),
        base_array_layer: d.baseArrayLayer,
        array_layer_count: Some(layers),
    };
    let label = label_view(d.label);
    let descriptor = hal::TextureViewDescriptor {
        label: label.as_deref(),
        format,
        dimension,
        range,
        usage: convert::texture_uses(if d.usage == 0 { texture.usage } else { d.usage }, format),
    };
    match texture
        .device
        .raw
        .create_texture_view(texture.raw(), &descriptor)
    {
        Ok(raw) => arc_handle(Arc::new(TextureView {
            raw: Some(raw),
            texture,
            range,
            format,
            dimension,
        })),
        Err(e) => {
            texture
                .device
                .report_error(At1HalErrorType_OutOfMemory, &format!("create view: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateSampler(
    device: At1HalDevice,
    desc: *const At1HalSamplerDescriptor,
) -> At1HalSampler {
    let device = clone_handle::<Device, _>(device);
    let default = At1HalSamplerDescriptor {
        lodMaxClamp: 32.0,
        maxAnisotropy: 1,
        ..Default::default()
    };
    let d = desc.as_ref().unwrap_or(&default);
    let address = |v| match v {
        At1HalAddressMode_Repeat => wgt::AddressMode::Repeat,
        At1HalAddressMode_MirrorRepeat => wgt::AddressMode::MirrorRepeat,
        _ => wgt::AddressMode::ClampToEdge,
    };
    let filter = |v| {
        if v == At1HalFilterMode_Linear {
            wgt::FilterMode::Linear
        } else {
            wgt::FilterMode::Nearest
        }
    };
    let label = label_view(d.label);
    let descriptor = hal::SamplerDescriptor {
        label: label.as_deref(),
        address_modes: [
            address(d.addressModeU),
            address(d.addressModeV),
            address(d.addressModeW),
        ],
        mag_filter: filter(d.magFilter),
        min_filter: filter(d.minFilter),
        mipmap_filter: if d.mipmapFilter == At1HalMipmapFilterMode_Linear {
            wgt::MipmapFilterMode::Linear
        } else {
            wgt::MipmapFilterMode::Nearest
        },
        lod_clamp: d.lodMinClamp..d.lodMaxClamp,
        compare: if d.compare == At1HalCompareFunction_Undefined {
            None
        } else {
            Some(convert::compare(d.compare))
        },
        anisotropy_clamp: d.maxAnisotropy.max(1),
        border_color: None,
    };
    match device.raw.create_sampler(&descriptor) {
        Ok(raw) => arc_handle(Arc::new(Sampler {
            raw: Some(raw),
            device,
        })),
        Err(e) => {
            eprintln!("[at1-hal] {}", &format!("create sampler: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateQuerySet(
    device: At1HalDevice,
    desc: *const At1HalQuerySetDescriptor,
) -> At1HalQuerySet {
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let ty = match d.type_ {
        At1HalQueryType_Timestamp => wgt::QueryType::Timestamp,
        At1HalQueryType_Occlusion => wgt::QueryType::Occlusion,
        _ => {
            eprintln!("[at1-hal] {}", "unsupported query type");
            return ptr::null_mut();
        }
    };
    let label = label_view(d.label);
    let descriptor = wgt::QuerySetDescriptor {
        label: label.as_deref(),
        ty,
        count: d.count,
    };
    match device.raw.create_query_set(&descriptor) {
        Ok(raw) => arc_handle(Arc::new(QuerySet {
            raw: Some(raw),
            device,
            count: d.count,
            ty,
        })),
        Err(e) => {
            eprintln!("[at1-hal] {}", &format!("create query set: {e}"));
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
refs!(Buffer, At1HalBuffer, at1HalBufferAddRef, at1HalBufferRelease);
#[no_mangle]
pub unsafe extern "C" fn at1HalTextureAddRef(h: At1HalTexture) {
    if h.is_null() {
        return;
    }
    if let TextureStorage::Surface(frame) = &ref_handle::<Texture, _>(h).storage {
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
    if let TextureStorage::Surface(frame) = &texture.storage {
        if frame.public_refs.fetch_sub(1, Ordering::AcqRel) == 1
            && !frame.retired.load(Ordering::Acquire)
        {
            if let Some(surface) = frame.surface.upgrade() {
                surface.discard_if_current(&texture);
            }
        }
    }
}
refs!(
    TextureView,
    At1HalTextureView,
    at1HalTextureViewAddRef,
    at1HalTextureViewRelease
);
refs!(Sampler, At1HalSampler, at1HalSamplerAddRef, at1HalSamplerRelease);
refs!(
    QuerySet,
    At1HalQuerySet,
    at1HalQuerySetAddRef,
    at1HalQuerySetRelease
);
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
    ref_handle::<Texture, _>(h).size.depth_or_array_layers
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
    convert::format_to_c(ref_handle::<Texture, _>(h).format)
}
