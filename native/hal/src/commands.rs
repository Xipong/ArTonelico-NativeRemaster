//! Native Vulkan recording and timeline ownership for the renderer's single queue.
//!
//! Recording tracks only resources actually used by a pipeline. The first use of
//! each resource is reconciled in a small command buffer at submission, so two
//! independently recorded lists remain correct when submitted in either order.
//! No device-wide wait occurs in the ordinary upload/encode/submit path.
use crate::ffi::*;
use crate::*;
use std::{
    cell::UnsafeCell,
    collections::{HashMap, HashSet, VecDeque},
    ffi::c_void,
    hash::{BuildHasherDefault, Hasher},
    ops::Range,
    ptr,
};

mod compute;
mod mapping;
mod queue;
mod recording;
mod render;
mod transfer;
pub(crate) use mapping::cleanup_mapping;
pub(crate) use queue::{drain, finish_timing, wait_idle};
use recording::*;
use transfer::*;

#[derive(Default)]
struct FxHasher(u64);
impl Hasher for FxHasher {
    fn finish(&self) -> u64 {
        self.0
    }
    fn write(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.0 = (self.0.rotate_left(5) ^ u64::from(b)).wrapping_mul(0x517cc1b727220a95);
        }
    }
    fn write_usize(&mut self, value: usize) {
        self.0 = (self.0.rotate_left(5) ^ value as u64).wrapping_mul(0x517cc1b727220a95);
    }
    fn write_u32(&mut self, value: u32) {
        self.write_usize(value as usize);
    }
}
type FastMap<K, V> = HashMap<K, V, BuildHasherDefault<FxHasher>>;

fn fail(device: &Device, message: impl std::fmt::Display) {
    device.report_error(At1HalErrorType_Validation, &message.to_string());
}
fn driver_error(device: &Device, error: vk::Result) {
    match error {
        vk::Result::ERROR_OUT_OF_DEVICE_MEMORY | vk::Result::ERROR_OUT_OF_HOST_MEMORY => device
            .report_error(
                At1HalErrorType_OutOfMemory,
                &format!("Vulkan allocation: {error}"),
            ),
        vk::Result::ERROR_DEVICE_LOST => device.device_lost("Vulkan device lost"),
        _ => device.report_error(At1HalErrorType_Internal, &format!("Vulkan: {error}")),
    }
}
fn writes(access: vk::AccessFlags2) -> bool {
    access.intersects(
        vk::AccessFlags2::MEMORY_WRITE
            | vk::AccessFlags2::SHADER_WRITE
            | vk::AccessFlags2::SHADER_STORAGE_WRITE
            | vk::AccessFlags2::COLOR_ATTACHMENT_WRITE
            | vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_WRITE
            | vk::AccessFlags2::TRANSFER_WRITE
            | vk::AccessFlags2::HOST_WRITE,
    )
}
fn buffer_hazard(from: BufferState, to: BufferState) -> bool {
    writes(from.access) || writes(to.access)
}
fn image_hazard(from: TextureState, to: TextureState) -> bool {
    from.layout != to.layout || writes(from.access) || writes(to.access)
}
fn buffer_access(stage: vk::PipelineStageFlags2, access: vk::AccessFlags2) -> BufferState {
    BufferState {
        stage,
        access,
        initialized: true,
    }
}
fn image_access(
    stage: vk::PipelineStageFlags2,
    access: vk::AccessFlags2,
    layout: vk::ImageLayout,
) -> TextureState {
    TextureState {
        stage,
        access,
        layout,
        initialized: vk::ImageAspectFlags::empty(),
    }
}
fn subresource(texture: &Texture, mip: u32, layer: u32) -> usize {
    (mip * texture.layers() + layer) as usize
}
fn image_range(texture: &Texture, mip: u32, layer: u32) -> vk::ImageSubresourceRange {
    vk::ImageSubresourceRange::default()
        .aspect_mask(convert::aspects(texture.format))
        .base_mip_level(mip)
        .level_count(1)
        .base_array_layer(layer)
        .layer_count(1)
}
fn same_device(device: &Device, other: &Device) -> bool {
    std::ptr::eq(device, other)
}

struct BufferUse {
    buffer: Arc<Buffer>,
    first: BufferState,
    last: BufferState,
    first_initializes: bool,
}
struct TextureUse {
    texture: Arc<Texture>,
    mip: u32,
    layer: u32,
    first: TextureState,
    last: TextureState,
    initialize_before: vk::ImageAspectFlags,
    initialized_after: vk::ImageAspectFlags,
    discarded_after: vk::ImageAspectFlags,
}
enum Keep {
    Group(Arc<BindGroup>),
    Compute(Arc<ComputePipeline>),
    Render(Arc<RenderPipeline>),
    View(Arc<TextureView>),
    Query(Arc<QuerySet>),
    Upload(Arc<Buffer>),
}

/// Idle pools contain Vulkan handles and reusable CPU capacity, never device leases.
pub(crate) type EncoderPool = Arc<Mutex<Vec<PooledEncoder>>>;
pub(crate) struct PooledEncoder {
    pool: vk::CommandPool,
    command: vk::CommandBuffer,
    prepare: vk::CommandBuffer,
    buffers: FastMap<usize, BufferUse>,
    textures: FastMap<(usize, u32, u32), TextureUse>,
    keep: Vec<Keep>,
    prefixes: Vec<PrefixUpload>,
}
pub(crate) unsafe fn destroy_pool(pool: &EncoderPool, device: &Device) {
    for native in pool.lock().drain(..) {
        device.raw.destroy_command_pool(native.pool, None);
        device.counters.encoders.fetch_sub(1, Ordering::Relaxed);
    }
}

/// A staging page reserved for a late-written prefix, reused only after retirement.
pub(crate) struct PrefixStaging {
    buffer: Arc<Buffer>,
    reserved: AtomicBool,
}
struct PrefixUpload {
    destination: Arc<Buffer>,
    staging: Arc<PrefixStaging>,
    capacity: u64,
    bytes: Option<u64>,
}
impl Drop for PrefixUpload {
    fn drop(&mut self) {
        self.staging.reserved.store(false, Ordering::Release);
    }
}
struct Recorded {
    native: Option<PooledEncoder>,
    recycle: EncoderPool,
    raw: ash::Device,
}
impl Drop for Recorded {
    fn drop(&mut self) {
        if let Some(mut native) = self.native.take() {
            unsafe {
                let _ = self
                    .raw
                    .reset_command_pool(native.pool, vk::CommandPoolResetFlags::empty());
            }
            native.buffers.clear();
            native.textures.clear();
            native.keep.clear();
            native.prefixes.clear();
            self.recycle.lock().push(native);
        }
    }
}
struct EncoderState {
    native: Option<PooledEncoder>,
    recycle: EncoderPool,
    raw: ash::Device,
    active: bool,
    failed: bool,
}
/// A recorder has one CPU owner, transferred only at the engine handoff.
/// Like VkCommandPool, its mutation is externally synchronized.
pub(crate) struct Encoder {
    state: UnsafeCell<EncoderState>,
    device: Arc<Device>,
}
impl Drop for EncoderState {
    fn drop(&mut self) {
        if let Some(native) = self.native.take() {
            drop(Recorded {
                native: Some(native),
                recycle: self.recycle.clone(),
                raw: self.raw.clone(),
            });
        }
    }
}
pub(crate) struct CommandBuffer {
    recorded: UnsafeCell<Option<Recorded>>,
    device: Arc<Device>,
}

#[derive(Clone)]
struct BoundGroup {
    group: Arc<BindGroup>,
    offsets: Vec<u32>,
    retained: bool,
}
#[derive(Clone)]
struct Timestamps {
    set: Arc<QuerySet>,
    begin: Option<u32>,
    end: Option<u32>,
}

pub(crate) enum Mapping {
    Unmapped,
    Initial(usize),
    Pending(u64),
    Ready { range: Range<u64>, mode: u64 },
}
impl Default for Mapping {
    fn default() -> Self {
        Self::Unmapped
    }
}
impl Mapping {
    pub(crate) fn initial(size: usize) -> Self {
        Self::Initial(size)
    }
}

struct DoneCallback {
    index: u64,
    info: At1HalQueueWorkDoneCallbackInfo,
}
struct PendingMap {
    index: u64,
    generation: u64,
    buffer: Arc<Buffer>,
    offset: u64,
    size: u64,
    mode: u64,
    info: At1HalBufferMapCallbackInfo,
}
struct Submission {
    index: u64,
    lists: Vec<Recorded>,
    tail: Option<Recorded>,
}
struct UploadPage {
    buffer: Arc<Buffer>,
    cursor: u64,
    retire: u64,
}
pub(crate) struct QueueState {
    pub last: u64,
    pub completed: u64,
    pending: Option<EncoderState>,
    uploads: Vec<UploadPage>,
    inflight: VecDeque<Submission>,
    callbacks: VecDeque<DoneCallback>,
    maps: VecDeque<PendingMap>,
    timing: Option<queue_timing::QueueTiming>,
}
unsafe impl Send for QueueState {}
impl QueueState {
    pub(crate) fn new(timing: bool) -> Self {
        Self {
            last: 0,
            completed: 0,
            pending: None,
            uploads: Vec::new(),
            inflight: VecDeque::new(),
            callbacks: VecDeque::new(),
            maps: VecDeque::new(),
            timing: timing.then(queue_timing::QueueTiming::default),
        }
    }
    pub(crate) fn destroy(&mut self, device: &ash::Device) {
        self.pending.take();
        self.inflight.clear();
        self.uploads.clear();
        self.maps.clear();
        self.callbacks.clear();
        if let Some(mut timing) = self.timing.take() {
            unsafe {
                timing.destroy(device);
            }
        }
    }
}

#[derive(Default)]
struct PassResources {
    buffers: Vec<(Arc<Buffer>, BufferState)>,
    textures: Vec<(Arc<TextureView>, TextureState)>,
}
impl PassResources {
    fn clear(&mut self) {
        self.buffers.clear();
        self.textures.clear();
    }
    fn add_buffer(&mut self, buffer: &Arc<Buffer>, usage: BufferState) {
        if let Some((_, old)) = self
            .buffers
            .iter_mut()
            .find(|(b, _)| Arc::ptr_eq(b, buffer))
        {
            old.stage |= usage.stage;
            old.access |= usage.access;
        } else {
            self.buffers.push((buffer.clone(), usage));
        }
    }
    fn add_group(&mut self, group: &BindGroup, positions: &[usize]) {
        for resource in group.dependencies(positions) {
            match resource {
                BindingResourceRef::Buffer(buffer, stage, access) => {
                    self.add_buffer(buffer, buffer_access(stage, access))
                }
                BindingResourceRef::Texture(view, stage, access, layout) => {
                    if let Some((_, old)) =
                        self.textures.iter_mut().find(|(v, _)| Arc::ptr_eq(v, view))
                    {
                        old.stage |= stage;
                        old.access |= access;
                        if old.layout != layout {
                            old.layout = vk::ImageLayout::GENERAL;
                        }
                    } else {
                        self.textures
                            .push((view.clone(), image_access(stage, access, layout)));
                    }
                }
            }
        }
    }
    unsafe fn record(&self, encoder: &mut EncoderState) {
        for (buffer, usage) in &self.buffers {
            encoder.use_buffer(buffer, *usage, false);
        }
        for (view, usage) in &self.textures {
            encoder.use_texture(
                &view.texture,
                view.range,
                *usage,
                vk::ImageAspectFlags::empty(),
            );
        }
    }
}
