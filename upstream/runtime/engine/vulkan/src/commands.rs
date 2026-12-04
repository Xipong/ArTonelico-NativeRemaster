//! Native Vulkan command lists with stable resource boundary contracts.
//!
//! Resources declare their read scopes and image layout at allocation. Each
//! list enters and leaves that state; only dependencies inside the list are
//! tracked. Submission never rebuilds resource histories, and cancelling an
//! unsubmitted list cannot mutate another list's resource state.
use crate::ffi::*;
use crate::*;
use std::{
    cell::UnsafeCell,
    collections::{HashMap, VecDeque},
    ffi::c_void,
    hash::{BuildHasherDefault, Hasher},
    ptr,
};

mod compute;
mod queue;
mod recording;
mod render;
mod transfer;
pub(crate) use queue::{drain, finish_timing};
use recording::*;
pub(crate) use transfer::initialize_texture;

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
    device.report_error(At1VkErrorType_Validation, &message.to_string());
}
fn driver_error(device: &Device, error: vk::Result) {
    match error {
        vk::Result::ERROR_OUT_OF_DEVICE_MEMORY | vk::Result::ERROR_OUT_OF_HOST_MEMORY => device
            .report_error(
                At1VkErrorType_OutOfMemory,
                &format!("Vulkan allocation: {error}"),
            ),
        vk::Result::ERROR_DEVICE_LOST => device.device_lost("Vulkan device lost"),
        _ => device.report_error(At1VkErrorType_Internal, &format!("Vulkan: {error}")),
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
    last: BufferState,
    render_scope: u64,
}
struct TextureUse {
    texture: Arc<Texture>,
    mip: u32,
    layer: u32,
    first_stage: vk::PipelineStageFlags2,
    last: TextureState,
    render_scope: u64,
}
enum Keep {
    Group(Arc<DescriptorSet>),
    Compute(Arc<ComputePipeline>),
    Render(Arc<RenderPipeline>),
    View(Arc<TextureView>),
    Query(Arc<TimestampPool>),
    Upload(Arc<Buffer>),
}

/// Idle pools contain Vulkan handles and reusable CPU capacity, never device leases.
pub(crate) type EncoderPool = Arc<Mutex<Vec<PooledEncoder>>>;
pub(crate) struct PooledEncoder {
    pool: vk::CommandPool,
    command: vk::CommandBuffer,
    buffers: FastMap<usize, BufferUse>,
    textures: FastMap<(usize, u32, u32), TextureUse>,
    acquired_images: Vec<usize>,
    keep: Vec<Keep>,
    uploads: Vec<UploadLease>,
    compute: compute::ComputeBindings,
    resources: PassResources,
    buffer_barriers: Vec<vk::BufferMemoryBarrier2<'static>>,
    image_barriers: Vec<vk::ImageMemoryBarrier2<'static>>,
}
pub(crate) unsafe fn destroy_pool(pool: &EncoderPool, device: &Device) {
    for native in pool.lock().drain(..) {
        device.raw.destroy_command_pool(native.pool, None);
        device.counters.encoders.fetch_sub(1, Ordering::Relaxed);
    }
}

/// A mapped upload page has one recording/submission owner until retirement.
struct UploadLease {
    buffer: Arc<Buffer>,
    capacity: u64,
    bytes: Option<u64>,
}
impl Drop for UploadLease {
    fn drop(&mut self) {
        self.buffer.upload_reserved.store(false, Ordering::Release);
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
            native.acquired_images.clear();
            native.keep.clear();
            native.uploads.clear();
            native.compute.reset();
            native.resources.clear();
            native.buffer_barriers.clear();
            native.image_barriers.clear();
            self.recycle.lock().push(native);
        }
    }
}
struct EncoderState {
    native: Option<PooledEncoder>,
    recycle: EncoderPool,
    raw: ash::Device,
    failed: bool,
    render_scope: u64,
}
/// A recorder has one CPU owner, transferred only at the engine handoff.
/// Like VkCommandPool, its mutation is externally synchronized.
pub(crate) struct Encoder {
    state: UnsafeCell<EncoderState>,
    pass: UnsafeCell<Option<render::RenderState>>,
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
struct BoundDescriptorSet {
    set: Arc<DescriptorSet>,
    offsets: Vec<u32>,
    retained: bool,
}
#[derive(Clone)]
struct Timestamps {
    set: Arc<TimestampPool>,
    begin: Option<u32>,
    end: Option<u32>,
}

struct DoneCallback {
    index: u64,
    info: At1VkSubmissionCallbackInfo,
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
    submit_commands: Vec<vk::CommandBufferSubmitInfo<'static>>,
    submit_waits: Vec<vk::SemaphoreSubmitInfo<'static>>,
    submit_signals: Vec<vk::SemaphoreSubmitInfo<'static>>,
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
            submit_commands: Vec::new(),
            submit_waits: Vec::new(),
            submit_signals: Vec::new(),
            timing: timing.then(queue_timing::QueueTiming::default),
        }
    }
    pub(crate) fn destroy(&mut self, device: &ash::Device) {
        self.pending.take();
        self.inflight.clear();
        self.uploads.clear();
        self.callbacks.clear();
        if let Some(mut timing) = self.timing.take() {
            unsafe {
                timing.destroy(device);
            }
        }
    }
}

/// Borrowed scratch for one dependency preparation. Bound sets/streams or the
/// dispatch call own these resources until record() completes; the encoder then
/// retains each actual allocation once in its existing resource-use map.
#[derive(Default)]
struct PassResources {
    buffers: Vec<(*const Buffer, BufferState)>,
    textures: Vec<(*const TextureView, TextureState)>,
}
impl PassResources {
    fn clear(&mut self) {
        self.buffers.clear();
        self.textures.clear();
    }
    fn add_buffer(&mut self, buffer: &Buffer, usage: BufferState) {
        let buffer = buffer as *const Buffer;
        if let Some((_, old)) = self
            .buffers
            .iter_mut()
            .find(|(b, _)| *b == buffer)
        {
            old.stage |= usage.stage;
            old.access |= usage.access;
        } else {
            self.buffers.push((buffer, usage));
        }
    }
    fn add_set(&mut self, group: &DescriptorSet, positions: &[usize]) {
        for resource in group.dependencies(positions) {
            match resource {
                BindingResourceRef::Buffer(buffer, stage, access) => {
                    self.add_buffer(buffer, buffer_access(stage, access))
                }
                BindingResourceRef::Texture(view, stage, access, layout) => {
                    let view = Arc::as_ptr(view);
                    if let Some((_, old)) =
                        self.textures.iter_mut().find(|(v, _)| *v == view)
                    {
                        old.stage |= stage;
                        old.access |= access;
                        if old.layout != layout {
                            old.layout = vk::ImageLayout::GENERAL;
                        }
                    } else {
                        self.textures
                            .push((view, image_access(stage, access, layout)));
                    }
                }
            }
        }
    }
    unsafe fn record(&self, encoder: &mut EncoderState) {
        for (buffer, usage) in &self.buffers {
            encoder.use_buffer(&**buffer, *usage);
        }
        for (view, usage) in &self.textures {
            let view = &**view;
            encoder.use_texture(
                &view.texture,
                view.range,
                *usage);
        }
    }
}
