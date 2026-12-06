//! Vulkan operations acquire their declared operands and release them to their
//! allocation's stable read layout/scope. Independently recorded command lists
//! only retain resource lifetimes, so cancelling one cannot affect another.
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
mod packet;
use packet::Command;
mod queue;
mod recording;
mod render;
mod transfer;
mod upload_stream;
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

enum Keep {
    Image(Arc<Texture>),
    Group(Arc<DescriptorSet>),
    Compute(Arc<ComputePipeline>),
    Render(Arc<RenderPipeline>),
    Upload(Arc<Buffer>),
}

/// Idle pools contain Vulkan handles and reusable CPU capacity, never device leases.
pub(crate) type EncoderPool = Arc<Mutex<Vec<PooledEncoder>>>;
#[derive(Default)]
pub(crate) struct PooledEncoder {
    pool: vk::CommandPool,
    command: vk::CommandBuffer,
    buffers: FastMap<usize, Arc<Buffer>>,
    textures: FastMap<usize, Arc<Texture>>,
    acquired_images: Vec<usize>,
    display_writes: Vec<usize>,
    keep: Vec<Keep>,
    uploads: Vec<UploadLease>,
    compute: compute::ComputeBindings,
    bind_offsets: Vec<u32>,
    packet: packet::Packet,
    buffer_barriers: Vec<vk::BufferMemoryBarrier2<'static>>,
    image_barriers: Vec<vk::ImageMemoryBarrier2<'static>>,
    buffer_releases: Vec<vk::BufferMemoryBarrier2<'static>>,
    image_releases: Vec<vk::ImageMemoryBarrier2<'static>>,
    pending_buffers: Vec<vk::BufferMemoryBarrier2<'static>>,
    pending_images: Vec<vk::ImageMemoryBarrier2<'static>>,
}
pub(crate) unsafe fn destroy_pool(pool: &EncoderPool, device: &Device) {
    for native in pool.lock().drain(..) {
        if native.pool != vk::CommandPool::null() {
            device.raw.destroy_command_pool(native.pool, None);
            device.counters.encoders.fetch_sub(1, Ordering::Relaxed);
        }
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
            if native.pool != vk::CommandPool::null() && !native.packet.deferred {
                unsafe { let _ = self.raw.reset_command_pool(native.pool, vk::CommandPoolResetFlags::empty()); }
            }
            native.packet.clear();
            native.buffers.clear();
            for key in native.display_writes.drain(..) {
                native.textures[&key].display_paint.as_ref().unwrap().writers.fetch_sub(1, Ordering::Release);
            }
            native.textures.clear();
            native.acquired_images.clear();
            native.keep.clear();
            native.uploads.clear();
            native.compute.reset();
            native.buffer_barriers.clear();
            native.image_barriers.clear();
            native.buffer_releases.clear();
            native.image_releases.clear();
            native.pending_buffers.clear();
            native.pending_images.clear();
            self.recycle.lock().push(native);
        }
    }
}
struct EncoderState {
    native: Option<PooledEncoder>,
    recycle: EncoderPool,
    raw: ash::Device,
    failed: bool,
}
/// A recorder has one CPU owner, transferred only at the engine handoff.
/// Like VkCommandPool, its mutation is externally synchronized.
pub(crate) struct Encoder {
    state: UnsafeCell<EncoderState>,
    uploads: UnsafeCell<UploadSource>,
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
// Each cut names a prefix of the device's authored uploads. The device keeps
// the latest cut even if the encoder that requested it is cancelled.
#[derive(Default, Clone)]
struct UploadCut(Option<Arc<Mutex<Option<UploadPrefix>>>>);
struct UploadPrefix {
    earlier: UploadCut,
    commands: EncoderState,
}
impl UploadCut {
    fn pending(&self) -> bool {
        self.0.as_ref().is_some_and(|node| node.lock().is_some())
    }

    fn validate(&self, resources: &mut impl FnMut(&PooledEncoder) -> Result<(), &'static str>,
        seen: &mut Option<FastMap<usize, ()>>) -> Result<(), &'static str> {
        let mut cut = self.clone();
        while let Some(node) = cut.0 {
            if let Some(seen) = seen {
                if seen.insert(Arc::as_ptr(&node) as usize, ()).is_some() { break; }
            }
            let guard = node.lock();
            let Some(prefix) = guard.as_ref() else { break; };
            resources(prefix.commands.native.as_ref().unwrap())?;
            cut = prefix.earlier.clone();
        }
        Ok(())
    }

    // Graphics ownership serializes consumption. Take each packet once,
    // release its predecessor, and place the native lists in author order.
    unsafe fn finish_into(&self, lists: &mut Vec<Recorded>) -> Result<(), vk::Result> {
        let start = lists.len();
        let mut cut = self.clone();
        while let Some(node) = cut.0 {
            let Some(mut prefix) = node.lock().take() else { break; };
            lists.push(prefix.commands.finish()?);
            cut = prefix.earlier;
        }
        lists[start..].reverse();
        Ok(())
    }

    fn discard_lost(self) {
        let mut cut = self;
        while let Some(node) = cut.0 {
            let Some(prefix) = node.lock().take() else { break; };
            cut = prefix.earlier;
        }
    }
}
#[derive(Default)]
enum UploadSource {
    #[default]
    Device,
    Sealed { source: UploadCut, recording: Option<UploadCut> },
}
pub(crate) struct CommandBuffer {
    // Immutable even after a competing submission takes the one-shot record.
    uploads: UploadSource,
    recorded: UnsafeCell<Option<Recorded>>,
    device: Arc<Device>,
}

#[derive(Clone)]
struct BoundDescriptorSet {
    set: Arc<DescriptorSet>,
    offsets: Vec<u32>,
    retained: bool,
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
    sealed: bool,
}
#[derive(Default)]
pub(crate) struct UploadBatch {
    pending: Option<EncoderState>,
    cut: UploadCut,
    pages: Vec<UploadPage>,
}
impl UploadBatch {
    fn take_pending(&mut self) -> Option<EncoderState> {
        let pending = self.pending.take()?;
        for page in &mut self.pages {
            if page.cursor > 0 {
                page.sealed = true;
            }
        }
        Some(pending)
    }

    fn seal(&mut self) -> UploadCut {
        if let Some(commands) = self.take_pending() {
            let earlier = std::mem::take(&mut self.cut);
            self.cut = UploadCut(Some(Arc::new(Mutex::new(Some(UploadPrefix { earlier, commands })))));
        }
        self.cut.clone()
    }
}
pub(crate) struct QueueState {
    pub last: u64,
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
            inflight: VecDeque::new(),
            callbacks: VecDeque::new(),
            submit_commands: Vec::new(),
            submit_waits: Vec::new(),
            submit_signals: Vec::new(),
            timing: timing.then(queue_timing::QueueTiming::default),
        }
    }
    pub(crate) fn destroy(&mut self, device: &ash::Device) {
        self.inflight.clear();
        self.callbacks.clear();
        if let Some(mut timing) = self.timing.take() {
            unsafe {
                timing.destroy(device);
            }
        }
    }
}
