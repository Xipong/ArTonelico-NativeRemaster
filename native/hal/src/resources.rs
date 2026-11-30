use crate::*;
use ffi::*;
use std::{
    cell::UnsafeCell,
    ptr,
    sync::{atomic::AtomicUsize, Weak},
};

pub(crate) struct Buffer {
    pub raw: Option<Box<dyn hal::DynBuffer>>,
    pub device: Arc<Device>,
    pub size: u64,
    pub allocation_size: u64,
    pub usage: u64,
    pub state: Mutex<wgt::BufferUses>,
    pub initialized: AtomicBool,
    pub destroyed: AtomicBool,
    pub mapping: Mutex<commands::Mapping>,
}
impl Buffer {
    pub fn raw(&self) -> &dyn hal::DynBuffer {
        self.raw.as_deref().unwrap()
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

/// A swapchain acquisition is consumed once, by present or discard. The game
/// serializes acquisition/presentation with submission; encoded work retains
/// Texture and TextureView until the submission fence has completed.
pub(crate) struct SurfaceFrame {
    pub raw: UnsafeCell<Option<Box<dyn hal::DynSurfaceTexture>>>,
    pub surface: Weak<Surface>,
    // Only C texture handles carry the right to present; internal views
    // and queued commands are not extra acquisition owners.
    pub public_refs: AtomicUsize,
}
unsafe impl Send for SurfaceFrame {}
unsafe impl Sync for SurfaceFrame {}
pub(crate) enum TextureStorage {
    Owned(Option<Box<dyn hal::DynTexture>>),
    Surface(SurfaceFrame),
}
pub(crate) struct Texture {
    pub storage: TextureStorage,
    pub device: Arc<Device>,
    pub size: wgt::Extent3d,
    pub mip_count: u32,
    pub sample_count: u32,
    pub format: wgt::TextureFormat,
    pub dimension: wgt::TextureDimension,
    pub usage: u64,
    pub states: Mutex<Vec<wgt::TextureUses>>,
    pub initialized: Mutex<Vec<bool>>,
    pub destroyed: AtomicBool,
}
impl Texture {
    pub fn raw(&self) -> &dyn hal::DynTexture {
        match &self.storage {
            TextureStorage::Owned(raw) => raw.as_deref().unwrap(),
            TextureStorage::Surface(frame) => unsafe {
                (*frame.raw.get())
                    .as_deref()
                    .expect("surface texture already presented")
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
    pub fn layers(&self) -> u32 {
        if self.dimension == wgt::TextureDimension::D3 {
            1
        } else {
            self.size.depth_or_array_layers
        }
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
pub unsafe extern "C" fn wgpuDeviceCreateBuffer(
    device: WGPUDevice,
    desc: *const WGPUBufferDescriptor,
) -> WGPUBuffer {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    if d.size > device.limits.max_buffer_size {
        device.report_error(WGPUErrorType_Validation, "buffer exceeds device limit");
        return ptr::null_mut();
    }
    let label = label_view(d.label);
    // HAL may make a uniform's accessible range wider than its logical C
    // binding. Initialize that padding as well as the public buffer bytes.
    let alignment = if d.usage & WGPUBufferUsage_Uniform != 0 {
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
                state: Mutex::new(wgt::BufferUses::empty()),
                initialized: AtomicBool::new(false),
                destroyed: AtomicBool::new(false),
                mapping: Mutex::new(mapping),
            }))
        }
        Err(e) => {
            device.report_error(WGPUErrorType_OutOfMemory, &format!("create buffer: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateTexture(
    device: WGPUDevice,
    desc: *const WGPUTextureDescriptor,
) -> WGPUTexture {
    if device.is_null() || desc.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let Some(format) = convert::format(d.format) else {
        device.report_error(WGPUErrorType_Validation, "unsupported texture format");
        return ptr::null_mut();
    };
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
            WGPUErrorType_Validation,
            "empty texture extent, mip count or sample count",
        );
        return ptr::null_mut();
    }
    let dimension = convert::dimension(d.dimension);
    let label = label_view(d.label);
    let mut usage = convert::texture_uses(d.usage, format);
    if d.sampleCount == 1 {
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
        dimension,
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
            let layers = if dimension == wgt::TextureDimension::D3 {
                1
            } else {
                size.depth_or_array_layers
            };
            let count = (d.mipLevelCount * layers) as usize;
            arc_handle(Arc::new(Texture {
                storage: TextureStorage::Owned(Some(raw)),
                device,
                size,
                mip_count: d.mipLevelCount,
                sample_count: d.sampleCount,
                format,
                dimension,
                usage: d.usage,
                states: Mutex::new(vec![wgt::TextureUses::UNINITIALIZED; count]),
                initialized: Mutex::new(vec![false; count]),
                destroyed: AtomicBool::new(false),
            }))
        }
        Err(e) => {
            device.report_error(WGPUErrorType_OutOfMemory, &format!("create texture: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuTextureCreateView(
    texture: WGPUTexture,
    desc: *const WGPUTextureViewDescriptor,
) -> WGPUTextureView {
    if texture.is_null() {
        return ptr::null_mut();
    }
    let texture = clone_handle::<Texture, _>(texture);
    if texture.destroyed.load(Ordering::Acquire) {
        texture
            .device
            .report_error(WGPUErrorType_Validation, "view of destroyed texture");
        return ptr::null_mut();
    }
    let default = WGPUTextureViewDescriptor {
        mipLevelCount: u32::MAX,
        arrayLayerCount: u32::MAX,
        ..Default::default()
    };
    let d = desc.as_ref().unwrap_or(&default);
    let format = if d.format == WGPUTextureFormat_Undefined {
        texture.format
    } else {
        let Some(f) = convert::format(d.format) else {
            texture
                .device
                .report_error(WGPUErrorType_Validation, "unsupported texture view format");
            return ptr::null_mut();
        };
        f
    };
    let dimension = if d.dimension == WGPUTextureViewDimension_Undefined {
        match texture.dimension {
            wgt::TextureDimension::D1 => wgt::TextureViewDimension::D1,
            wgt::TextureDimension::D3 => wgt::TextureViewDimension::D3,
            _ if texture.layers() > 1 => wgt::TextureViewDimension::D2Array,
            _ => wgt::TextureViewDimension::D2,
        }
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
            .report_error(WGPUErrorType_Validation, "texture view range out of bounds");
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
                .report_error(WGPUErrorType_OutOfMemory, &format!("create view: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateSampler(
    device: WGPUDevice,
    desc: *const WGPUSamplerDescriptor,
) -> WGPUSampler {
    let device = clone_handle::<Device, _>(device);
    let default = WGPUSamplerDescriptor {
        lodMaxClamp: 32.0,
        maxAnisotropy: 1,
        ..Default::default()
    };
    let d = desc.as_ref().unwrap_or(&default);
    let address = |v| match v {
        WGPUAddressMode_Repeat => wgt::AddressMode::Repeat,
        WGPUAddressMode_MirrorRepeat => wgt::AddressMode::MirrorRepeat,
        _ => wgt::AddressMode::ClampToEdge,
    };
    let filter = |v| {
        if v == WGPUFilterMode_Linear {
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
        mipmap_filter: if d.mipmapFilter == WGPUMipmapFilterMode_Linear {
            wgt::MipmapFilterMode::Linear
        } else {
            wgt::MipmapFilterMode::Nearest
        },
        lod_clamp: d.lodMinClamp..d.lodMaxClamp,
        compare: if d.compare == WGPUCompareFunction_Undefined {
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
            device.report_error(WGPUErrorType_OutOfMemory, &format!("create sampler: {e}"));
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateQuerySet(
    device: WGPUDevice,
    desc: *const WGPUQuerySetDescriptor,
) -> WGPUQuerySet {
    let device = clone_handle::<Device, _>(device);
    let d = &*desc;
    let ty = match d.type_ {
        WGPUQueryType_Timestamp => wgt::QueryType::Timestamp,
        WGPUQueryType_Occlusion => wgt::QueryType::Occlusion,
        _ => {
            device.report_error(WGPUErrorType_Validation, "unsupported query type");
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
            device.report_error(WGPUErrorType_OutOfMemory, &format!("create query set: {e}"));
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
refs!(Buffer, WGPUBuffer, wgpuBufferAddRef, wgpuBufferRelease);
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureAddRef(h: WGPUTexture) {
    if !h.is_null() {
        if let TextureStorage::Surface(frame) = &ref_handle::<Texture, _>(h).storage {
            frame.public_refs.fetch_add(1, Ordering::Relaxed);
        }
        add_ref::<Texture, _>(h);
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureRelease(h: WGPUTexture) {
    if h.is_null() {
        return;
    }
    let texture = Arc::from_raw(h.cast::<Texture>());
    if let TextureStorage::Surface(frame) = &texture.storage {
        if frame.public_refs.fetch_sub(1, Ordering::AcqRel) == 1 {
            if let Some(surface) = frame.surface.upgrade() {
                surface.discard_if_current(&texture);
            }
        }
    }
}
refs!(
    TextureView,
    WGPUTextureView,
    wgpuTextureViewAddRef,
    wgpuTextureViewRelease
);
refs!(Sampler, WGPUSampler, wgpuSamplerAddRef, wgpuSamplerRelease);
refs!(
    QuerySet,
    WGPUQuerySet,
    wgpuQuerySetAddRef,
    wgpuQuerySetRelease
);
// Logical destruction prevents future use. Encoders and submitted work retain
// the physical object until their fence, so destroy never frees in-flight data.
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferDestroy(h: WGPUBuffer) {
    let buffer = ref_handle::<Buffer, _>(h);
    if !buffer.destroyed.swap(true, Ordering::AcqRel) {
        commands::cleanup_mapping(buffer);
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureDestroy(h: WGPUTexture) {
    ref_handle::<Texture, _>(h)
        .destroyed
        .store(true, Ordering::Release);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferGetSize(h: WGPUBuffer) -> u64 {
    ref_handle::<Buffer, _>(h).size
}
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferGetUsage(h: WGPUBuffer) -> u64 {
    ref_handle::<Buffer, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetWidth(h: WGPUTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.width
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetHeight(h: WGPUTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.height
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetDepthOrArrayLayers(h: WGPUTexture) -> u32 {
    ref_handle::<Texture, _>(h).size.depth_or_array_layers
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetMipLevelCount(h: WGPUTexture) -> u32 {
    ref_handle::<Texture, _>(h).mip_count
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetSampleCount(h: WGPUTexture) -> u32 {
    ref_handle::<Texture, _>(h).sample_count
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetUsage(h: WGPUTexture) -> u64 {
    ref_handle::<Texture, _>(h).usage
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetFormat(h: WGPUTexture) -> WGPUTextureFormat {
    convert::format_to_c(ref_handle::<Texture, _>(h).format)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuTextureGetDimension(h: WGPUTexture) -> WGPUTextureDimension {
    match ref_handle::<Texture, _>(h).dimension {
        wgt::TextureDimension::D1 => WGPUTextureDimension_1D,
        wgt::TextureDimension::D2 => WGPUTextureDimension_2D,
        wgt::TextureDimension::D3 => WGPUTextureDimension_3D,
    }
}
