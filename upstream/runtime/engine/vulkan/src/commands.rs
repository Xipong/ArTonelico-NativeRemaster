//! An encoder owns the access history of its operands. Explicit operations
//! transition directly from the last use of each resource; implicit readers and
//! Finish publish the allocation's stable read layout/scope. Independently
//! recorded lists share no mutable access state, including on cancellation.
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
mod state;
mod render;
mod transfer;
mod upload_stream;
pub(crate) use queue::{drain, finish_timing};
use recording::*;
pub(crate) use transfer::initialize_texture;

#[cfg(test)]
pub(crate) mod test_api {
    pub use super::{
        compute::at1VkEncoderDispatch,
        queue::{at1VkDevicePoll, at1VkSubmit},
        recording::{at1VkBeginDeferredEncoding, at1VkBeginEncoding, at1VkCommandBufferRelease,
            at1VkEncoderFinish, at1VkEncoderRelease, at1VkEncoderSealPendingUploads,
            at1VkEncoderGetWorkCounts},
        render::{at1VkEncoderBeginRenderPass, at1VkRenderPassDraw, at1VkRenderPassEnd,
            at1VkRenderPassSetPipeline, at1VkRenderPassSetDescriptorSet, at1VkRenderPassSetVertexBuffer},
        transfer::{at1VkEncoderClearBuffer, at1VkEncoderCopyBufferToBuffer,
            at1VkEncoderCopyTextureToBuffer, at1VkUploadTexture, at1VkUploadBuffer},
    };

    pub(super) unsafe fn device(desc: *const crate::ffi::At1VkDeviceDescriptor)
        -> crate::ffi::At1VkDevice
    {
        use crate::device::*;
        let instance = at1VkCreateInstance(std::ptr::null());
        assert!(!instance.is_null());
        let device = at1VkCreateDevice(instance, desc);
        at1VkInstanceRelease(instance);
        assert!(!device.is_null());
        device
    }
}

const INDIRECT_STRIDE: u32 = std::mem::size_of::<vk::DrawIndirectCommand>() as u32;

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
        self.write_u64(value as u64);
    }
    fn write_u64(&mut self, value: u64) {
        // Vulkan non-dispatchable handles are u64, including on a 32-bit host.
        // Mix a handle once rather than routing it through eight byte writes.
        self.0 = (self.0.rotate_left(5) ^ value).wrapping_mul(0x517cc1b727220a95);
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

#[allow(dead_code, reason = "recorded commands retain their Vulkan resources until completion")]
enum Keep {
    Image(Arc<Texture>),
    Group(Arc<DescriptorSet>),
    Compute(Arc<ComputePipeline>),
    Render(Arc<RenderPipeline>),
    Upload(Arc<Buffer>),
}

// The pool owns each native recorder allocation for its entire lifetime. A submission
// transfers the box, including its packet and resource leases, without moving them.
pub(crate) type EncoderPool = Arc<Mutex<Vec<Box<PooledEncoder>>>>;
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
    upload_receipts: Vec<UploadCut>,
    upload_receipt_keys: FastMap<usize, ()>,
    compute: compute::ComputeBindings,
    bind_offsets: Vec<u32>,
    packet: packet::Packet,
    detail: Option<pass_timing::RecorderTiming>,
    buffer_barriers: Vec<vk::BufferMemoryBarrier2<'static>>,
    image_barriers: Vec<vk::ImageMemoryBarrier2<'static>>,
    buffer_releases: Vec<vk::BufferMemoryBarrier2<'static>>,
    image_releases: Vec<vk::ImageMemoryBarrier2<'static>>,
    pending_buffers: FastMap<vk::Buffer, vk::BufferMemoryBarrier2<'static>>,
    pending_images: FastMap<vk::Image, smallvec::SmallVec<[vk::ImageMemoryBarrier2<'static>; 1]>>,
    image_overlap_releases: Vec<vk::ImageMemoryBarrier2<'static>>,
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
    native: Option<Box<PooledEncoder>>,
    recycle: EncoderPool,
    raw: Arc<ash::Device>,
}
impl Drop for Recorded {
    fn drop(&mut self) {
        if let Some(mut native) = self.native.take() {
            if native.pool != vk::CommandPool::null() && !native.packet.deferred {
                unsafe { let _ = self.raw.reset_command_pool(native.pool, vk::CommandPoolResetFlags::empty()); }
            }
            native.packet.clear();
            native.detail = None;
            native.buffers.clear();
            for key in native.display_writes.drain(..) {
                native.textures[&key].display_paint.as_ref().unwrap().writers.fetch_sub(1, Ordering::Release);
            }
            native.textures.clear();
            native.acquired_images.clear();
            native.keep.clear();
            native.uploads.clear();
            native.upload_receipts.clear();
            native.upload_receipt_keys.clear();
            native.compute.reset();
            native.buffer_barriers.clear();
            native.image_barriers.clear();
            native.buffer_releases.clear();
            native.image_releases.clear();
            native.pending_buffers.clear();
            native.pending_images.clear();
            native.image_overlap_releases.clear();
            self.recycle.lock().push(native);
        }
    }
}
// Full three-plane copies retain all six images in this command buffer. The
// proof never crosses an encoder or an intervening recording operation.
type CopiedPlanes = [[vk::Image; 3]; 2];
struct EncoderState {
    copied_planes: Option<CopiedPlanes>,
    native: Option<Box<PooledEncoder>>,
    recycle: EncoderPool,
    raw: Arc<ash::Device>,
    failed: bool,
}
/// A recorder has one CPU owner, transferred only at the engine handoff.
/// Like VkCommandPool, its mutation is externally synchronized.
pub(crate) struct Encoder {
    recording_id: u64,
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
struct UploadCut(Option<Arc<UploadNode>>);
struct UploadNode {
    prefix: Mutex<Option<UploadPrefix>>,
    pending: AtomicBool,
}
impl UploadNode {
    fn take(&self) -> Option<UploadPrefix> {
        if !self.pending.load(Ordering::Acquire) { return None; }
        let prefix = self.prefix.lock().take();
        self.pending.store(false, Ordering::Release);
        prefix
    }
}
struct UploadPrefix {
    earlier: UploadCut,
    commands: EncoderState,
}
impl UploadCut {
    fn pending(&self) -> bool {
        self.0.as_ref().is_some_and(|node| node.pending.load(Ordering::Acquire))
    }

    fn validate(&self, resources: &mut impl FnMut(&PooledEncoder) -> Result<(), &'static str>,
        seen: &mut Option<FastMap<usize, ()>>) -> Result<(), &'static str> {
        let mut cut = self.clone();
        while let Some(node) = cut.0 {
            if !node.pending.load(Ordering::Acquire) { break; }
            if let Some(seen) = seen {
                if seen.insert(Arc::as_ptr(&node) as usize, ()).is_some() { break; }
            }
            let guard = node.prefix.lock();
            let Some(prefix) = guard.as_ref() else { break; };
            resources(prefix.commands.native.as_ref().unwrap())?;
            cut = prefix.earlier.clone();
        }
        Ok(())
    }

    // Graphics ownership serializes consumption. Take each packet once and
    // feed independent initializers to the same native list in author order.
    unsafe fn finish_into(&self, device: &Device, lists: &mut SubmittedLists,
        uploads: &mut SubmissionUploads) -> Result<(), vk::Result> {
        let mut pending = smallvec::SmallVec::<[EncoderState; 1]>::new();
        let mut cut = self.clone();
        while let Some(node) = cut.0 {
            let Some(prefix) = node.take() else { break; };
            pending.push(prefix.commands);
            cut = prefix.earlier;
        }
        for commands in pending.into_iter().rev() { uploads.append(device, lists, commands)?; }
        Ok(())
    }

    fn discard_lost(self) {
        let mut cut = self;
        while let Some(node) = cut.0 {
            let Some(prefix) = node.take() else { break; };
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
    // The batched draw API supplies at most two dynamic offsets per set.
    offsets: smallvec::SmallVec<[u32; 2]>,
    retained: bool,
}

struct DoneCallback {
    index: u64,
    info: At1VkSubmissionCallbackInfo,
}
// A native turn normally owns its recorder and at most one upload recorder.
type SubmittedLists = smallvec::SmallVec<[Recorded; 2]>;

// Receipts remain independent cancellation/lifetime owners. Only their native
// recording is combined: one upload list before the next consuming command
// list, with every packet's stable resource boundaries preserved.
#[derive(Default)]
struct SubmissionUploads {
    recording: Option<EncoderState>,
}
impl SubmissionUploads {
    unsafe fn append(&mut self, device: &Device, lists: &mut SubmittedLists,
        mut commands: EncoderState) -> Result<(), vk::Result> {
        if commands.failed { return Err(vk::Result::ERROR_VALIDATION_FAILED_EXT); }
        if !commands.native.as_ref().unwrap().packet.deferred {
            self.finish(device, lists)?;
            lists.push(commands.finish(device)?);
            return Ok(());
        }
        commands.emit_access_barriers(AccessDomain::Both);
        let native = commands.native.as_mut().unwrap();
        if !native.packet.is_empty() {
            if self.recording.is_none() { self.recording = Some(new_state(device)?); }
            let output = self.recording.as_mut().unwrap().native.as_mut().unwrap();
            native.packet.replay(&commands.raw, output.command, &mut output.detail);
            // This record now retains resources only. Its pooled native
            // command buffer, if any, was never begun by this capture.
            native.packet.deferred = true;
        }
        lists.push(Recorded {
            native: commands.native.take(), recycle: commands.recycle.clone(), raw: commands.raw.clone(),
        });
        Ok(())
    }

    unsafe fn finish(&mut self, device: &Device, lists: &mut SubmittedLists) -> Result<(), vk::Result> {
        if let Some(mut commands) = self.recording.take() { lists.push(commands.finish(device)?); }
        Ok(())
    }
}

struct Submission {
    index: u64,
    _lists: SubmittedLists,
    _tail: Option<Recorded>,
}
struct UploadPage {
    buffer: Arc<Buffer>,
    cursor: u64,
}
#[derive(Default)]
pub(crate) struct UploadBatch {
    pending: Option<EncoderState>,
    cut: UploadCut,
    pages: Vec<UploadPage>,
    // Immutable captures seal many small resource packets before one submit.
    // Their stream may append into unused tails of its still-retained pages.
    append_sealed_pages: bool,
    // Only the prefix belongs to pending. Each page is retained once by its
    // command list, through cancellation or GPU retirement.
    active_pages: usize,
}
impl UploadBatch {
    fn take_pending(&mut self) -> Option<EncoderState> {
        self.active_pages = 0;
        self.pending.take()
    }

    fn seal(&mut self) -> UploadCut {
        // A cancelled recorder leaves a live upload prefix here for the next
        // consumer. Once a submit has taken that prefix, however, new turns
        // need neither its lease nor its empty validation/finish traversals.
        // Never block a recording thread on the submit owner's preflight.
        if !self.cut.pending() {
            self.cut = UploadCut::default();
        }
        if let Some(commands) = self.take_pending() {
            let earlier = std::mem::take(&mut self.cut);
            self.cut = UploadCut(Some(Arc::new(UploadNode {
                prefix: Mutex::new(Some(UploadPrefix { earlier, commands })),
                pending: AtomicBool::new(true),
            })));
        }
        self.cut.clone()
    }
}
/// Committed receipts only. Completion readers never join native recording or WSI.
#[derive(Default)]
pub(crate) struct QueueState {
    inflight: VecDeque<Submission>,
    callbacks: VecDeque<DoneCallback>,
}
unsafe impl Send for QueueState {}

/// One writer assigns timeline values, consumes one-shot command lists and
/// publishes receipts in submit order. The VkQueue itself is shared with WSI.
#[derive(Default)]
pub(crate) struct SubmitState {
    commands: Vec<vk::CommandBufferSubmitInfo<'static>>,
    waits: Vec<vk::SemaphoreSubmitInfo<'static>>,
    signals: Vec<vk::SemaphoreSubmitInfo<'static>>,
    pub timing: Option<queue_timing::QueueTiming>,
    pub detail: Option<pass_timing::Journal>,
}
unsafe impl Send for SubmitState {}
impl SubmitState {
    pub(crate) fn new(timing: bool, detail: bool) -> Self {
        Self { timing: timing.then(queue_timing::QueueTiming::default),
            detail: detail.then(pass_timing::Journal::default), ..Default::default() }
    }
}
