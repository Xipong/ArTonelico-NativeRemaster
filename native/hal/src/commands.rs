//! Direct command recording and the one queue's ownership boundary.
//!
//! An encoder owns one native command list. Its first-use transitions are
//! reconciled at submission, so recording order never stands in for queue
//! order. Everything referenced by a list stays alive through its fence.
use crate::ffi::*;
use crate::*;
use std::{
    collections::{HashMap, VecDeque},
    ffi::c_void,
    hash::{BuildHasherDefault, Hasher},
    num::NonZeroU64,
    ops::Range,
    ptr,
};

#[derive(Default)]
struct FxHasher(u64);

impl Hasher for FxHasher {
    #[inline]
    fn finish(&self) -> u64 {
        self.0
    }
    #[inline]
    fn write(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.0 = (self.0.rotate_left(5) ^ (b as u64)).wrapping_mul(0x517cc1b727220a95);
        }
    }
    #[inline]
    fn write_u32(&mut self, i: u32) {
        self.0 = (self.0.rotate_left(5) ^ (i as u64)).wrapping_mul(0x517cc1b727220a95);
    }
    #[inline]
    fn write_usize(&mut self, i: usize) {
        self.0 = (self.0.rotate_left(5) ^ (i as u64)).wrapping_mul(0x517cc1b727220a95);
    }
}

type FastHashMap<K, V> = HashMap<K, V, BuildHasherDefault<FxHasher>>;

fn fail(device: &Device, message: impl std::fmt::Display) {
    device.report_error(At1HalErrorType_Validation, &message.to_string());
}
fn backend_error(device: &Device, error: hal::DeviceError) {
    match error {
        hal::DeviceError::OutOfMemory => {
            device.report_error(At1HalErrorType_OutOfMemory, "HAL allocation failed")
        }
        hal::DeviceError::Lost => device.device_lost("HAL device was lost"),
        hal::DeviceError::Unexpected => {
            device.report_error(At1HalErrorType_Internal, "Unexpected HAL driver failure");
            device.device_lost("HAL driver failed");
        }
    }
}

#[derive(Clone)]
struct BufferUse {
    buffer: Arc<Buffer>,
    first: wgt::BufferUses,
    last: wgt::BufferUses,
    first_initializes: bool,
}
#[derive(Clone)]
struct TextureUse {
    texture: Arc<Texture>,
    mip: u32,
    layer: u32,
    first: wgt::TextureUses,
    last: wgt::TextureUses,
    initialize_before: hal::FormatAspects,
    initialized_after: hal::FormatAspects,
    discarded_after: hal::FormatAspects,
}

enum Keep {
    Group(Arc<BindGroup>),
    Compute(Arc<ComputePipeline>),
    Render(Arc<RenderPipeline>),
    View(Arc<TextureView>),
    Query(Arc<QuerySet>),
}

struct UploadBuffer {
    device: Arc<Device>,
    raw: Option<Box<dyn hal::DynBuffer>>,
}
impl UploadBuffer {
    fn raw(&self) -> &dyn hal::DynBuffer {
        self.raw.as_deref().unwrap()
    }
}
impl Drop for UploadBuffer {
    fn drop(&mut self) {
        if let Some(raw) = self.raw.take() {
            unsafe { self.device.raw().destroy_buffer(raw) }
        }
    }
}
// Only this upload path sees the mapped device address. Its lease follows
// the Recorded owner, including cancellation before submission.
pub(crate) struct PrefixStaging {
    buffer: UploadBuffer,
    mapping: hal::BufferMapping,
    reserved: AtomicBool,
}

// Access to the mapped bytes is exclusive until sealing. After that the
// GPU alone reads them until the recorded owner's submission fence retires.
unsafe impl Send for PrefixStaging {}
unsafe impl Sync for PrefixStaging {}

impl Drop for PrefixStaging {
    fn drop(&mut self) {
        unsafe { self.buffer.device.raw().unmap_buffer(self.buffer.raw()) }
    }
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

struct InitView {
    device: Arc<Device>,
    raw: Option<Box<dyn hal::DynTextureView>>,
}
impl Drop for InitView {
    fn drop(&mut self) {
        if let Some(raw) = self.raw.take() {
            unsafe { self.device.raw().destroy_texture_view(raw) }
        }
    }
}

pub(crate) type EncoderPool = Arc<Mutex<Vec<PooledEncoder>>>;

// Recycle the CPU allocation capacity with the native encoder. Values are
// cleared at retirement, so the idle pool never retains resources/devices.
pub(crate) struct PooledEncoder {
    raw: Box<dyn hal::DynCommandEncoder>,
    buffers: FastHashMap<usize, BufferUse>,
    textures: FastHashMap<(usize, u32, u32), TextureUse>,
    surfaces: Vec<Arc<Texture>>,
    mapped_candidates: Vec<usize>,
    keep: Vec<Keep>,
    prefix_uploads: Vec<PrefixUpload>,
}

struct Recorded {
    pool: EncoderPool,
    encoder: Option<Box<dyn hal::DynCommandEncoder>>,
    command: Option<Box<dyn hal::DynCommandBuffer>>,
    buffers: FastHashMap<usize, BufferUse>,
    textures: FastHashMap<(usize, u32, u32), TextureUse>,
    surfaces: Vec<Arc<Texture>>,
    mapped_candidates: Vec<usize>,
    keep: Vec<Keep>,
    prefix_uploads: Vec<PrefixUpload>,
    uploads: Vec<UploadBuffer>,
    init_views: Vec<InitView>,
}
impl Drop for Recorded {
    fn drop(&mut self) {
        if let Some(mut raw) = self.encoder.take() {
            unsafe { raw.reset_all(self.command.take().into_iter().collect()) };
            self.buffers.clear();
            self.textures.clear();
            self.surfaces.clear();
            self.mapped_candidates.clear();
            self.keep.clear();
            self.prefix_uploads.clear();
            self.pool.lock().push(PooledEncoder {
                raw,
                buffers: std::mem::take(&mut self.buffers),
                textures: std::mem::take(&mut self.textures),
                surfaces: std::mem::take(&mut self.surfaces),
                mapped_candidates: std::mem::take(&mut self.mapped_candidates),
                keep: std::mem::take(&mut self.keep),
                prefix_uploads: std::mem::take(&mut self.prefix_uploads),
            });
        }
    }
}

struct EncoderState {
    raw: Option<Box<dyn hal::DynCommandEncoder>>,
    pool: EncoderPool,
    buffers: FastHashMap<usize, BufferUse>,
    textures: FastHashMap<(usize, u32, u32), TextureUse>,
    surfaces: Vec<Arc<Texture>>,
    mapped_candidates: Vec<usize>,
    keep: Vec<Keep>,
    prefix_uploads: Vec<PrefixUpload>,
    uploads: Vec<UploadBuffer>,
    init_views: Vec<InitView>,
    has_discards: bool,
    active: bool,
    failed: bool,
}
pub(crate) struct Encoder {
    // Drop recording resources/recycle the encoder before releasing the
    // device, including an encoder abandoned after its public device handle.
    state: Mutex<EncoderState>,
    device: Arc<Device>,
}
impl Encoder {
    fn outside_pass(&self) -> Option<parking_lot::MutexGuard<'_, EncoderState>> {
        let mut state = self.state.lock();
        if state.raw.is_some() && !state.active && !state.failed {
            return Some(state);
        }
        state.failed = true;
        drop(state);
        fail(&self.device, "Command requires a recording encoder outside a pass");
        None
    }
}
impl Drop for EncoderState {
    fn drop(&mut self) {
        if let Some(mut raw) = self.raw.take() {
            unsafe {
                raw.discard_encoding();
                raw.reset_all(Vec::new());
            }
            self.buffers.clear();
            self.textures.clear();
            self.surfaces.clear();
            self.mapped_candidates.clear();
            self.keep.clear();
            self.prefix_uploads.clear();
            self.pool.lock().push(PooledEncoder {
                raw,
                buffers: std::mem::take(&mut self.buffers),
                textures: std::mem::take(&mut self.textures),
                surfaces: std::mem::take(&mut self.surfaces),
                mapped_candidates: std::mem::take(&mut self.mapped_candidates),
                keep: std::mem::take(&mut self.keep),
                prefix_uploads: std::mem::take(&mut self.prefix_uploads),
            });
        }
    }
}
pub(crate) struct CommandBuffer {
    // An unsubmitted command can outlive every public device/resource handle.
    // Recorded::drop must finish recycling before this final device lease dies.
    recorded: Mutex<Option<Recorded>>,
    device: Arc<Device>,
}

fn subresource(texture: &Texture, mip: u32, layer: u32) -> usize {
    (mip * texture.layers() + layer) as usize
}
fn range(mip: u32, layer: u32) -> wgt::ImageSubresourceRange {
    wgt::ImageSubresourceRange {
        aspect: wgt::TextureAspect::All,
        base_mip_level: mip,
        mip_level_count: Some(1),
        base_array_layer: layer,
        array_layer_count: Some(1),
    }
}
fn all_range(texture: &Texture) -> wgt::ImageSubresourceRange {
    wgt::ImageSubresourceRange {
        aspect: wgt::TextureAspect::All,
        base_mip_level: 0,
        mip_level_count: Some(texture.mip_count),
        base_array_layer: 0,
        array_layer_count: Some(texture.layers()),
    }
}
fn buffer_hazard(device: &Device, from: wgt::BufferUses, to: wgt::BufferUses) -> bool {
    from != to || !device.ordered_buffers.contains(from)
}
fn texture_hazard(device: &Device, from: wgt::TextureUses, to: wgt::TextureUses) -> bool {
    from != to || !device.ordered_textures.contains(from)
}

struct PassBufferUse {
    buffer: Arc<Buffer>,
    usage: wgt::BufferUses,
    record: bool,
}
struct PassTextureUse {
    texture: Arc<Texture>,
    range: wgt::ImageSubresourceRange,
    usage: wgt::TextureUses,
    record: bool,
}

#[derive(Default)]
struct PassResources {
    buffers: Vec<PassBufferUse>,
    textures: Vec<PassTextureUse>,
}
impl PassResources {
    fn clear(&mut self) {
        self.buffers.clear();
        self.textures.clear();
    }

    fn add_group(&mut self, group: &BindGroup, positions: &[usize]) {
        for resource in group.dependencies(positions) {
            match resource {
                BindingResourceRef::Buffer(buffer, usage) => self.add_buffer(buffer, usage),
                BindingResourceRef::Texture(view, usage) => {
                    self.add_texture(&view.texture, view.range, usage);
                }
            }
        }
    }

    fn add_buffer(&mut self, buffer: &Arc<Buffer>, usage: wgt::BufferUses) {
        if let Some(old) = self.buffers.iter_mut().find(|old| Arc::ptr_eq(&old.buffer, buffer)) {
            old.usage |= usage;
        } else {
            self.buffers.push(PassBufferUse { buffer: buffer.clone(), usage, record: true });
        }
    }

    fn add_texture(
        &mut self,
        texture: &Arc<Texture>,
        selected: wgt::ImageSubresourceRange,
        usage: wgt::TextureUses,
    ) {
        let mips = selected.mip_level_count.unwrap_or(texture.mip_count - selected.base_mip_level);
        let layers = selected.array_layer_count.unwrap_or(texture.layers() - selected.base_array_layer);
        for mip in selected.base_mip_level..selected.base_mip_level + mips {
            for layer in selected.base_array_layer..selected.base_array_layer + layers {
                if let Some(old) = self.textures.iter_mut().find(|old| {
                    Arc::ptr_eq(&old.texture, texture)
                        && old.range.base_mip_level == mip
                        && old.range.base_array_layer == layer
                }) {
                    if old.range.aspect != selected.aspect {
                        old.range.aspect = wgt::TextureAspect::All;
                    }
                    old.usage |= usage;
                } else {
                    let mut resource_range = range(mip, layer);
                    resource_range.aspect = selected.aspect;
                    self.textures.push(PassTextureUse {
                        texture: texture.clone(), range: resource_range, usage, record: true,
                    });
                }
            }
        }
    }

    fn valid(&self) -> bool {
        self.buffers.iter().all(|use_| !use_.usage.intersects(wgt::BufferUses::EXCLUSIVE) || use_.usage.bits().is_power_of_two())
            && self.textures.iter().all(|use_| !use_.usage.intersects(wgt::TextureUses::EXCLUSIVE) || use_.usage.bits().is_power_of_two())
    }

    unsafe fn record_uses(&self, encoder: &mut EncoderState) {
        for use_ in &self.buffers {
            encoder.use_buffer(&use_.buffer, use_.usage);
        }
        for use_ in &self.textures {
            encoder.use_texture(&use_.texture, use_.range, use_.usage);
        }
    }

    // Between dispatches with the same dependencies only the unresolved write
    // hazards remain. These resources are already in the required states.
    unsafe fn record_repeated(&self, encoder: &mut dyn hal::DynCommandEncoder) {
        for use_ in &self.buffers {
            encoder.transition_buffers(&[hal::BufferBarrier {
                buffer: use_.buffer.raw(),
                usage: hal::StateTransition { from: use_.usage, to: use_.usage },
            }]);
        }
        for use_ in &self.textures {
            encoder.transition_textures(&[hal::TextureBarrier {
                texture: use_.texture.raw(),
                range: range(use_.range.base_mip_level, use_.range.base_array_layer),
                usage: hal::StateTransition { from: use_.usage, to: use_.usage },
            }]);
        }
    }
}

impl EncoderState {
    unsafe fn use_buffer(&mut self, buffer: &Arc<Buffer>, usage: wgt::BufferUses) {
        self.use_buffer_overwrite(buffer, usage, false);
    }
    unsafe fn use_buffer_overwrite(
        &mut self,
        buffer: &Arc<Buffer>,
        usage: wgt::BufferUses,
        first_initializes: bool,
    ) {
        let key = Arc::as_ptr(buffer) as usize;
        if let Some(old) = self.buffers.get_mut(&key) {
            if buffer_hazard(&buffer.device, old.last, usage) {
                self.raw
                    .as_mut()
                    .unwrap()
                    .transition_buffers(&[hal::BufferBarrier {
                        buffer: buffer.raw(),
                        usage: hal::StateTransition {
                            from: old.last,
                            to: usage,
                        },
                    }]);
            }
            old.last = usage;
        } else {
            if buffer.can_be_cpu_owned() {
                self.mapped_candidates.push(key);
            }
            self.buffers.insert(
                key,
                BufferUse {
                    buffer: buffer.clone(),
                    first: usage,
                    last: usage,
                    first_initializes,
                },
            );
        }
    }
    unsafe fn use_texture(
        &mut self,
        texture: &Arc<Texture>,
        selected: wgt::ImageSubresourceRange,
        usage: wgt::TextureUses,
    ) {
        self.use_texture_overwrite(texture, selected, usage, false);
    }
    unsafe fn use_texture_overwrite(
        &mut self,
        texture: &Arc<Texture>,
        selected: wgt::ImageSubresourceRange,
        usage: wgt::TextureUses,
        first_initializes: bool,
    ) {
        let aspects = hal::FormatAspects::new(texture.format, selected.aspect);
        self.use_texture_contents(
            texture,
            selected,
            usage,
            if first_initializes { aspects } else { hal::FormatAspects::empty() },
        );
    }
    unsafe fn use_texture_contents(
        &mut self,
        texture: &Arc<Texture>,
        selected: wgt::ImageSubresourceRange,
        usage: wgt::TextureUses,
        overwritten: hal::FormatAspects,
    ) {
        if texture.is_surface() {
            if texture.surface_is_retired() {
                self.failed = true;
                fail(&texture.device, "Command refers to a retired swapchain acquisition");
                return;
            }
            if !self.surfaces.iter().any(|surface| Arc::ptr_eq(surface, texture)) {
                self.surfaces.push(texture.clone());
            }
        }
        let mips = selected
            .mip_level_count
            .unwrap_or(texture.mip_count - selected.base_mip_level);
        let layers = selected
            .array_layer_count
            .unwrap_or(texture.layers() - selected.base_array_layer);
        let aspects = hal::FormatAspects::new(texture.format, selected.aspect);
        let needed = aspects - overwritten;
        for mip in selected.base_mip_level..selected.base_mip_level + mips {
            for layer in selected.base_array_layer..selected.base_array_layer + layers {
                let key = (Arc::as_ptr(texture) as usize, mip, layer);
                if let Some(old) = self.textures.get_mut(&key) {
                    let discarded = old.discarded_after & needed;
                    if !discarded.is_empty() {
                        match initialize_texture(
                            &texture.device,
                            self.raw.as_deref_mut().unwrap(),
                            texture,
                            mip,
                            layer,
                            discarded,
                            old.last,
                            &mut self.uploads,
                            &mut self.init_views,
                        ) {
                            Ok(initialized_usage) => old.last = initialized_usage,
                            Err(error) => {
                                self.failed = true;
                                backend_error(&texture.device, error);
                                return;
                            }
                        }
                    }
                    old.initialize_before |= needed - old.initialized_after - old.discarded_after;
                    old.initialized_after |= aspects;
                    old.discarded_after -= aspects;
                    if texture_hazard(&texture.device, old.last, usage) {
                        self.raw
                            .as_mut()
                            .unwrap()
                            .transition_textures(&[hal::TextureBarrier {
                                texture: texture.raw(),
                                range: range(mip, layer),
                                usage: hal::StateTransition {
                                    from: old.last,
                                    to: usage,
                                },
                            }]);
                    }
                    old.last = usage;
                } else {
                    self.textures.insert(
                        key,
                        TextureUse {
                            texture: texture.clone(),
                            mip,
                            layer,
                            first: usage,
                            last: usage,
                            initialize_before: needed,
                            initialized_after: aspects,
                            discarded_after: hal::FormatAspects::empty(),
                        },
                    );
                }
            }
        }
    }
    fn discard_texture(
        &mut self,
        texture: &Arc<Texture>,
        selected: wgt::ImageSubresourceRange,
        aspects: hal::FormatAspects,
    ) {
        self.has_discards |= !aspects.is_empty();
        let mips = selected.mip_level_count.unwrap_or(texture.mip_count - selected.base_mip_level);
        let layers = selected.array_layer_count.unwrap_or(texture.layers() - selected.base_array_layer);
        for mip in selected.base_mip_level..selected.base_mip_level + mips {
            for layer in selected.base_array_layer..selected.base_array_layer + layers {
                if let Some(state) = self.textures.get_mut(&(Arc::as_ptr(texture) as usize, mip, layer)) {
                    state.initialized_after -= aspects;
                    state.discarded_after |= aspects;
                }
            }
        }
    }
    unsafe fn finish(mut self) -> Result<Recorded, hal::DeviceError> {
        if self.failed {
            return Err(hal::DeviceError::Unexpected);
        }
        let mut encoder = self.raw.take().unwrap();
        let command = encoder.end_encoding()?;
        Ok(Recorded {
            pool: self.pool.clone(),
            encoder: Some(encoder),
            command: Some(command),
            buffers: std::mem::take(&mut self.buffers),
            textures: std::mem::take(&mut self.textures),
            surfaces: std::mem::take(&mut self.surfaces),
            mapped_candidates: std::mem::take(&mut self.mapped_candidates),
            keep: std::mem::take(&mut self.keep),
            prefix_uploads: std::mem::take(&mut self.prefix_uploads),
            uploads: std::mem::take(&mut self.uploads),
            init_views: std::mem::take(&mut self.init_views),
        })
    }
}

unsafe fn new_state(
    device: &Device,
    label: Option<&str>,
) -> Result<EncoderState, hal::DeviceError> {
    if device.lost.load(Ordering::Acquire) {
        return Err(hal::DeviceError::Lost);
    }
    let recycled = device.encoder_pool.lock().pop();
    let PooledEncoder { mut raw, buffers, textures, surfaces, mapped_candidates, keep, prefix_uploads } = match recycled {
        Some(encoder) => encoder,
        None => PooledEncoder {
            raw: device.raw().create_command_encoder(&hal::CommandEncoderDescriptor {
                    label,
                    queue: device.queue.as_ref(),
                })?,
            buffers: FastHashMap::default(),
            textures: FastHashMap::default(),
            surfaces: Vec::new(),
            mapped_candidates: Vec::new(),
            keep: Vec::new(),
            prefix_uploads: Vec::new(),
        },
    };
    raw.begin_encoding(label)?;
    Ok(EncoderState {
        raw: Some(raw),
        pool: device.encoder_pool.clone(),
        buffers,
        textures,
        surfaces,
        mapped_candidates,
        keep,
        prefix_uploads,
        uploads: Vec::new(),
        init_views: Vec::new(),
        has_discards: false,
        active: false,
        failed: false,
    })
}

#[no_mangle]
pub unsafe extern "C" fn at1HalBeginEncoding(
    device: At1HalDevice,
    desc: *const At1HalCommandEncoderDescriptor,
) -> At1HalEncoder {
    let device = clone_handle::<Device, _>(device);
    let label = desc.as_ref().and_then(|d| label_view(d.label));
    match new_state(&device, label.as_deref()) {
        Ok(state) => arc_handle(Arc::new(Encoder {
            device,
            state: Mutex::new(state),
        })),
        Err(error) => {
            backend_error(&device, error);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderFinish(
    encoder: At1HalEncoder,
    _: *const At1HalCommandBufferDescriptor,
) -> At1HalCommandBuffer {
    let encoder = ref_handle::<Encoder, _>(encoder);
    let mut locked = encoder.state.lock();
    if locked.active || locked.failed || locked.raw.is_none()
        || locked.prefix_uploads.iter().any(|upload| upload.bytes.is_none())
    {
        locked.failed = true;
        drop(locked);
        fail(
            &encoder.device,
            "Cannot finish an invalid, finished, active-pass, or unsealed-upload encoder",
        );
        return ptr::null_mut();
    }
    let state = EncoderState {
        raw: locked.raw.take(),
        pool: locked.pool.clone(),
        buffers: std::mem::take(&mut locked.buffers),
        textures: std::mem::take(&mut locked.textures),
        surfaces: std::mem::take(&mut locked.surfaces),
        mapped_candidates: std::mem::take(&mut locked.mapped_candidates),
        keep: std::mem::take(&mut locked.keep),
        prefix_uploads: std::mem::take(&mut locked.prefix_uploads),
        uploads: std::mem::take(&mut locked.uploads),
        init_views: std::mem::take(&mut locked.init_views),
        has_discards: false,
        active: false,
        failed: false,
    };
    match state.finish() {
        Ok(recorded) => arc_handle(Arc::new(CommandBuffer {
            device: encoder.device.clone(),
            recorded: Mutex::new(Some(recorded)),
        })),
        Err(error) => {
            backend_error(&encoder.device, error);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderRelease(h: At1HalEncoder) {
    release::<Encoder, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalCommandBufferRelease(h: At1HalCommandBuffer) {
    release::<CommandBuffer, _>(h);
}

#[derive(Clone)]
struct BoundGroup {
    group: Arc<BindGroup>,
    offsets: Vec<u32>,
    // The encoder needs one lease for this binding, not one for every draw
    // that changes a dynamic offset or reapplies the same descriptor table.
    retained: bool,
}
fn validate_group(
    device: &Device,
    layout: &PipelineLayout,
    groups: &[Option<BoundGroup>],
    index: usize,
) -> bool {
    let expected = &layout.groups[index];
    let Some(Some(bound)) = groups.get(index) else {
        fail(device, "Pipeline bind group is missing");
        return false;
    };
    if !std::ptr::eq(device, bound.group.device.as_ref())
        || (!Arc::ptr_eq(expected, &bound.group.layout) && expected.entries != bound.group.layout.entries)
    {
        fail(device, "Bind group does not match the pipeline layout/device");
        return false;
    }
    if bound.offsets.len() != bound.group.dynamic.len() {
        fail(device, "Dynamic binding offset count mismatch");
        return false;
    }
    for (offset, (base, size, total, alignment)) in bound.offsets.iter().zip(&bound.group.dynamic) {
        if *offset as u64 % alignment != 0
            || base.checked_add(*offset as u64).and_then(|start| start.checked_add(*size)).is_none_or(|end| end > *total)
        {
            fail(device, "Dynamic binding offset is misaligned or out of bounds");
            return false;
        }
    }
    true
}
fn validate_groups(device: &Device, layout: &PipelineLayout, groups: &[Option<BoundGroup>]) -> bool {
    layout.groups.iter().enumerate().all(|(index, expected)| {
        expected.entries.is_empty() || validate_group(device, layout, groups, index)
    })
}
#[derive(Clone)]
struct Timestamps {
    set: Arc<QuerySet>,
    begin: Option<u32>,
    end: Option<u32>,
}
impl Timestamps {
    unsafe fn read(p: *const At1HalPassTimestampWrites) -> Option<Self> {
        let p = p.as_ref()?;
        Some(Self {
            set: clone_handle::<QuerySet, _>(p.querySet),
            begin: (p.beginningOfPassWriteIndex != u32::MAX).then_some(p.beginningOfPassWriteIndex),
            end: (p.endOfPassWriteIndex != u32::MAX).then_some(p.endOfPassWriteIndex),
        })
    }
    unsafe fn prepare(&self, state: &mut EncoderState) {
        if let Some(i) = self.begin {
            state
                .raw
                .as_mut()
                .unwrap()
                .reset_queries(self.set.raw(), i..i + 1);
        }
        if let Some(i) = self.end {
            state
                .raw
                .as_mut()
                .unwrap()
                .reset_queries(self.set.raw(), i..i + 1);
        }
        state.keep.push(Keep::Query(self.set.clone()));
    }
    fn descriptor(&self) -> hal::PassTimestampWrites<'_, dyn hal::DynQuerySet> {
        hal::PassTimestampWrites {
            query_set: self.set.raw(),
            beginning_of_pass_write_index: self.begin,
            end_of_pass_write_index: self.end,
        }
    }
}
struct ComputeState {
    label: Option<String>,
    timestamps: Option<Timestamps>,
    pipeline: Option<Arc<ComputePipeline>>,
    applied_pipeline: Option<Arc<ComputePipeline>>,
    groups: Vec<Option<BoundGroup>>,
    dirty_groups: u64,
    applied_groups: u64,
    dependencies_current: bool,
    uses: PassResources,
    raw_active: bool,
    ended: bool,
}
pub(crate) struct ComputePass {
    encoder: Arc<Encoder>,
    // The one active pass and its encoder share one lock, as RenderPass does.
    // Every access to this cell holds encoder.state.
    state: std::cell::UnsafeCell<ComputeState>,
}
unsafe impl Sync for ComputePass {}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderBeginComputePass(
    encoder: At1HalEncoder,
    desc: *const At1HalComputePassDescriptor,
) -> At1HalComputePass {
    let encoder = clone_handle::<Encoder, _>(encoder);
    let Some(mut state) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    let label = desc.as_ref().and_then(|d| label_view(d.label));
    let timestamps = desc
        .as_ref()
        .and_then(|d| Timestamps::read(d.timestampWrites));
    if let Some(t) = &timestamps {
        t.prepare(&mut state);
    }
    state
        .raw
        .as_mut()
        .unwrap()
        .begin_compute_pass(&hal::ComputePassDescriptor {
            label: label.as_deref(),
            timestamp_writes: timestamps.as_ref().map(|timestamps| hal::PassTimestampWrites {
                end_of_pass_write_index: None,
                ..timestamps.descriptor()
            }),
        });
    state.active = true;
    drop(state);
    arc_handle(Arc::new(ComputePass {
        encoder,
        state: std::cell::UnsafeCell::new(ComputeState {
            label,
            timestamps,
            pipeline: None,
            applied_pipeline: None,
            groups: Vec::new(),
            dirty_groups: 0,
            applied_groups: 0,
            dependencies_current: false,
            uses: PassResources::default(),
            raw_active: true,
            ended: false,
        }),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassSetPipeline(
    pass: At1HalComputePass,
    pipeline: At1HalComputePipeline,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let _encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended || pipeline.is_null() {
        fail(&pass.encoder.device, "Cannot set the pipeline for this compute pass");
        return;
    }
    if state.pipeline.as_ref().is_none_or(|current| Arc::as_ptr(current) != pipeline.cast()) {
        state.pipeline = Some(clone_handle::<ComputePipeline, _>(pipeline));
        state.dependencies_current = false;
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassSetBindGroup(
    pass: At1HalComputePass,
    index: u32,
    group: At1HalBindGroup,
    count: usize,
    offsets: *const u32,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let _encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended || index >= pass.encoder.device.limits.max_bind_groups || index >= u64::BITS {
        fail(&pass.encoder.device, "Cannot set this compute bind group");
        return;
    }
    let offsets = slice(offsets, count);
    let index = index as usize;
    if state.groups.len() <= index {
        state.groups.resize(index + 1, None);
    }
    let slot = &mut state.groups[index];
    if group.is_null() {
        if slot.take().is_none() {
            return;
        }
        state.dependencies_current = false;
    } else if let Some(current) = slot {
        if Arc::as_ptr(&current.group) != group.cast() {
            current.group = clone_handle::<BindGroup, _>(group);
            current.retained = false;
            state.dependencies_current = false;
        } else if current.offsets == offsets {
            return;
        }
        current.offsets.clear();
        current.offsets.extend_from_slice(offsets);
    } else {
        *slot = Some(BoundGroup {
            group: clone_handle::<BindGroup, _>(group),
            offsets: offsets.to_vec(),
            retained: false,
        });
        state.dependencies_current = false;
    }
    state.dirty_groups |= 1 << index;
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassDispatchWorkgroups(
    pass: At1HalComputePass,
    x: u32,
    y: u32,
    z: u32,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let device = &pass.encoder.device;
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended {
        fail(device, "Compute pass has ended");
        return;
    }
    let limit = device.limits.max_compute_workgroups_per_dimension;
    if x > limit || y > limit || z > limit {
        fail(device, "Compute dispatch dimensions exceed the device limits");
        return;
    }
    if encoder.failed {
        return;
    }
    let ComputeState { label, pipeline, applied_pipeline, groups, dirty_groups, applied_groups, dependencies_current, uses, raw_active, .. } = &mut *state;
    let Some(pipeline) = pipeline else {
        encoder.failed = true;
        fail(device, "Compute dispatch has no pipeline");
        return;
    };
    let pipeline_changed = applied_pipeline.as_ref().is_none_or(|old| !Arc::ptr_eq(old, pipeline));
    let layout_changed = applied_pipeline.as_ref().is_none_or(|old| !Arc::ptr_eq(&old.layout, &pipeline.layout));
    if layout_changed {
        *applied_groups = 0;
    }
    *applied_groups &= !*dirty_groups;
    let mut bindings_changed = pipeline.used_groups & !*applied_groups;
    if bindings_changed != 0 && !pipeline.used_bindings.iter().all(|&(index, _)| {
        bindings_changed & (1 << index) == 0 || validate_group(device, &pipeline.layout, groups, index)
    }) {
        encoder.failed = true;
        return;
    }
    let mut restart_compute = false;
    if !*dependencies_current {
        uses.clear();
        for (index, positions) in &pipeline.used_bindings {
            let bound = groups[*index].as_ref().unwrap();
            uses.add_group(&bound.group, positions);
        }
        if !uses.valid() {
            encoder.failed = true;
            fail(device, "Compute dispatch has conflicting uses of an aliased resource");
            return;
        }
        if encoder.has_discards && uses.textures.iter().any(|use_| {
            let texture = &use_.texture;
            let selected = use_.range;
            let key = (Arc::as_ptr(texture) as usize, selected.base_mip_level, selected.base_array_layer);
            render_texture_initialization(texture) && encoder.textures.get(&key).is_some_and(|old| {
                old.discarded_after.intersects(hal::FormatAspects::new(texture.format, selected.aspect))
            })
        }) {
            encoder.raw.as_mut().unwrap().end_compute_pass();
            *raw_active = false;
            restart_compute = true;
        }
        uses.record_uses(&mut encoder);
        uses.buffers.retain(|use_| !device.ordered_buffers.contains(use_.usage));
        uses.textures.retain(|use_| !device.ordered_textures.contains(use_.usage));
        *dependencies_current = true;
    } else {
        uses.record_repeated(encoder.raw.as_deref_mut().unwrap());
    }
    if encoder.failed {
        return;
    }
    if restart_compute {
        encoder.raw.as_mut().unwrap().begin_compute_pass(&hal::ComputePassDescriptor {
            label: label.as_deref(),
            timestamp_writes: None,
        });
        *raw_active = true;
        *applied_groups = 0;
        bindings_changed = pipeline.used_groups;
    }
    if pipeline_changed || restart_compute {
        encoder.raw.as_mut().unwrap().set_compute_pipeline(pipeline.raw());
        encoder.keep.push(Keep::Compute(pipeline.clone()));
        *applied_pipeline = Some(pipeline.clone());
    }
    if bindings_changed != 0 {
        for &(index, _) in &pipeline.used_bindings {
            if bindings_changed & (1 << index) != 0 {
                let group = groups[index].as_mut().unwrap();
                encoder.raw.as_mut().unwrap().set_bind_group(
                    pipeline.layout.raw(),
                    index as u32,
                    group.group.raw(),
                    &group.offsets,
                );
                if !group.retained {
                    encoder.keep.push(Keep::Group(group.group.clone()));
                    group.retained = true;
                }
            }
        }
        *applied_groups |= bindings_changed;
    }
    *dirty_groups = 0;
    encoder.raw.as_mut().unwrap().dispatch_workgroups([x, y, z]);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassEnd(pass: At1HalComputePass) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if !state.ended {
        let raw = encoder.raw.as_mut().unwrap();
        if state.raw_active {
            if let Some((set, end)) = state.timestamps.as_ref().and_then(|timestamps| {
                timestamps.end.map(|index| (&timestamps.set, index))
            }) {
                raw.write_timestamp(set.raw(), end);
            }
            raw.end_compute_pass();
        }
        encoder.active = false;
        state.ended = true;
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassRelease(h: At1HalComputePass) {
    release::<ComputePass, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassInsertDebugMarker(
    pass: At1HalComputePass,
    label: At1HalStringView,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let mut encoder = pass.encoder.state.lock();
    let state = &*pass.state.get();
    if !state.ended {
        encoder
            .raw
            .as_mut()
            .unwrap()
            .insert_debug_marker(&str_view(label));
    }
}

struct RenderColor {
    view: Arc<TextureView>,
    resolve: Option<Arc<TextureView>>,
    ops: hal::AttachmentOps,
    clear: wgt::Color,
}

struct RenderDepth {
    view: Arc<TextureView>,
    depth_ops: hal::AttachmentOps,
    stencil_ops: hal::AttachmentOps,
    clear: (f32, u32),
    read_only: bool,
}

struct VertexRange {
    buffer: Arc<Buffer>,
    offset: u64,
    size: Option<NonZeroU64>,
}

impl VertexRange {
    unsafe fn binding(&self) -> hal::BufferBinding<'_, dyn hal::DynBuffer> {
        hal::BufferBinding::new_unchecked(self.buffer.raw(), self.offset, self.size)
    }
}

struct RenderState {
    label: Option<String>,
    colors: [Option<RenderColor>; hal::MAX_COLOR_ATTACHMENTS],
    color_count: usize,
    depth: Option<RenderDepth>,
    timestamps: Option<Timestamps>,
    extent: wgt::Extent3d,
    sample_count: u32,
    pipeline: Option<Arc<RenderPipeline>>,
    groups: [Option<BoundGroup>; hal::MAX_BIND_GROUPS],
    vertices: [Option<VertexRange>; hal::MAX_VERTEX_BUFFERS],
    viewport: Option<(hal::Rect<f32>, Range<f32>)>,
    scissor: Option<hal::Rect<u32>>,
    blend: [f32; 4],
    stencil: u32,
    dependencies: PassResources,
    indirect: [Option<Arc<Buffer>>; 2],
    segment_buffer_writes: Vec<usize>,
    segment_texture_writes: Vec<(usize, u32, u32)>,
    groups_dirty: u32,
    applied_groups: u32,
    pending_groups: u32,
    vertices_dirty: u32,
    pipeline_dirty: bool,
    dependencies_dirty: bool,
    native_open: bool,
    continued: bool,
    ended: bool,
}

pub(crate) struct RenderPass {
    encoder: Arc<Encoder>,
    // All accesses, including Drop, hold encoder.state. There is one active
    // pass on the encoder and no independent pass lock or draw command list.
    state: std::cell::UnsafeCell<RenderState>,
}
unsafe impl Sync for RenderPass {}

fn attachment_ops(load: At1HalLoadOp, store: At1HalStoreOp) -> hal::AttachmentOps {
    let load = match load {
        At1HalLoadOp_Clear => hal::AttachmentOps::LOAD_CLEAR,
        At1HalLoadOp_Load => hal::AttachmentOps::LOAD,
        _ => hal::AttachmentOps::LOAD_DONT_CARE,
    };
    load | if store == At1HalStoreOp_Discard {
        hal::AttachmentOps::STORE_DISCARD
    } else {
        hal::AttachmentOps::STORE
    }
}

fn view_overlaps_texture(
    view: &TextureView,
    texture: &Arc<Texture>,
    range: wgt::ImageSubresourceRange,
) -> bool {
    Arc::ptr_eq(&view.texture, texture)
        && view.range.base_mip_level < range.base_mip_level + range.mip_level_count.unwrap()
        && range.base_mip_level < view.range.base_mip_level + view.range.mip_level_count.unwrap()
        && view.range.base_array_layer < range.base_array_layer + range.array_layer_count.unwrap()
        && range.base_array_layer < view.range.base_array_layer + view.range.array_layer_count.unwrap()
}

fn aspect_ops(
    aspects: hal::FormatAspects,
    depth: hal::AttachmentOps,
    stencil: hal::AttachmentOps,
    kind: hal::AttachmentOps,
) -> hal::FormatAspects {
    let mut selected = hal::FormatAspects::empty();
    if depth.contains(kind) {
        selected |= hal::FormatAspects::DEPTH;
    }
    if stencil.contains(kind) {
        selected |= hal::FormatAspects::STENCIL;
    }
    aspects & selected
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderBeginRenderPass(
    encoder: At1HalEncoder,
    desc: *const At1HalRenderPassDescriptor,
) -> At1HalRenderPass {
    if encoder.is_null() {
        return ptr::null_mut();
    }
    let encoder = clone_handle::<Encoder, _>(encoder);
    let Some(desc) = desc.as_ref() else {
        fail(&encoder.device, "Render pass descriptor is required");
        return ptr::null_mut();
    };
    let Some(mut locked) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    let color_count = desc.colorAttachmentCount;
    if color_count > hal::MAX_COLOR_ATTACHMENTS {
        locked.failed = true;
        fail(&encoder.device, "Render attachments exceed HAL limit");
        return ptr::null_mut();
    }
    let colors_input = slice(desc.colorAttachments, color_count);
    let colors: [_; hal::MAX_COLOR_ATTACHMENTS] = std::array::from_fn(|slot| {
        colors_input.get(slot).and_then(|a| {
            (!a.view.is_null()).then(|| RenderColor {
                view: clone_handle::<TextureView, _>(a.view),
                resolve: (!a.resolveTarget.is_null())
                    .then(|| clone_handle::<TextureView, _>(a.resolveTarget)),
                ops: attachment_ops(a.loadOp, a.storeOp),
                clear: wgt::Color {
                    r: a.clearValue.r,
                    g: a.clearValue.g,
                    b: a.clearValue.b,
                    a: a.clearValue.a,
                },
            })
        })
    });
    let depth = desc.depthStencilAttachment.as_ref().map(|a| {
        let view = clone_handle::<TextureView, _>(a.view);
        let read_only = (!view.format.has_depth_aspect() || a.depthReadOnly != 0)
            && (!view.format.has_stencil_aspect() || a.stencilReadOnly != 0);
        let read = hal::AttachmentOps::LOAD | hal::AttachmentOps::STORE;
        RenderDepth {
            view,
            depth_ops: if a.depthReadOnly != 0 {
                read
            } else {
                attachment_ops(a.depthLoadOp, a.depthStoreOp)
            },
            stencil_ops: if a.stencilReadOnly != 0 {
                read
            } else {
                attachment_ops(a.stencilLoadOp, a.stencilStoreOp)
            },
            clear: (a.depthClearValue, a.stencilClearValue),
            read_only,
        }
    });
    let mut attachments = colors[..color_count]
        .iter()
        .flatten()
        .flat_map(|a| std::iter::once(&a.view).chain(a.resolve.iter()))
        .chain(depth.iter().map(|a| &a.view));
    while let Some(view) = attachments.next() {
        if attachments.clone().any(|other| view_overlaps_texture(view, &other.texture, other.range)) {
            locked.failed = true;
            drop(locked);
            fail(&encoder.device, "Render attachments alias the same texture subresource");
            return ptr::null_mut();
        }
    }
    let mut extent = wgt::Extent3d {
        width: u32::MAX,
        height: u32::MAX,
        depth_or_array_layers: 1,
    };
    let mut sample_count = 1;
    let targets = colors[..color_count]
        .iter()
        .flatten()
        .map(|a| &a.view)
        .chain(depth.iter().map(|a| &a.view));
    for view in targets {
        let mip = view.range.base_mip_level;
        extent.width = extent.width.min((view.texture.size.width >> mip).max(1));
        extent.height = extent.height.min((view.texture.size.height >> mip).max(1));
        sample_count = view.texture.sample_count;
    }
    if extent.width == u32::MAX || extent.height == u32::MAX {
        locked.failed = true;
        fail(&encoder.device, "Render pass has no attachments");
        return ptr::null_mut();
    }
    locked.active = true;
    drop(locked);
    arc_handle(Arc::new(RenderPass {
        encoder,
        state: std::cell::UnsafeCell::new(RenderState {
            label: label_view(desc.label),
            colors,
            color_count,
            depth,
            timestamps: Timestamps::read(desc.timestampWrites),
            extent,
            sample_count,
            pipeline: None,
            groups: std::array::from_fn(|_| None),
            vertices: std::array::from_fn(|_| None),
            viewport: None,
            scissor: None,
            blend: [0.0; 4],
            stencil: 0,
            dependencies: PassResources::default(),
            indirect: [None, None],
            segment_buffer_writes: Vec::new(),
            segment_texture_writes: Vec::new(),
            groups_dirty: 0,
            applied_groups: 0,
            pending_groups: 0,
            vertices_dirty: 0,
            pipeline_dirty: false,
            dependencies_dirty: true,
            native_open: false,
            continued: false,
            ended: false,
        }),
    }))
}

unsafe fn with_render(
    handle: At1HalRenderPass,
    op: impl FnOnce(&Device, &mut EncoderState, &mut RenderState),
) {
    if handle.is_null() {
        return;
    }
    let pass = ref_handle::<RenderPass, _>(handle);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if !state.ended && !encoder.failed {
        op(&pass.encoder.device, &mut encoder, state);
    }
}

fn render_error(device: &Device, encoder: &mut EncoderState, message: &'static str) {
    encoder.failed = true;
    fail(device, message);
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetPipeline(h: At1HalRenderPass, p: At1HalRenderPipeline) {
    with_render(h, |device, encoder, state| set_render_pipeline(device, encoder, state, p));
}

unsafe fn set_render_pipeline(device: &Device, encoder: &mut EncoderState, state: &mut RenderState, p: At1HalRenderPipeline) {
    if p.is_null() {
        return render_error(device, encoder, "Render pipeline is missing");
    }
    if state
        .pipeline
        .as_ref()
        .is_some_and(|old| Arc::as_ptr(old) == p.cast())
    {
        return;
    }
    let next = clone_handle::<RenderPipeline, _>(p);
    let layout_changes = state
        .pipeline
        .as_ref()
        .is_none_or(|old| !Arc::ptr_eq(&old.layout, &next.layout));
    if layout_changes {
        // DX12 clears descriptor tables on a root signature change.
        state.applied_groups = 0;
    }
    state.pending_groups = next.used_groups as u32;
    state.dependencies_dirty |= layout_changes
        || state.pipeline.as_ref().is_some_and(|old| {
            old.used_bindings != next.used_bindings
                || old.used_vertex_slots != next.used_vertex_slots
        });
    state.pipeline = Some(next);
    state.pipeline_dirty = true;
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetBindGroup(
    h: At1HalRenderPass,
    index: u32,
    group: At1HalBindGroup,
    count: usize,
    offsets: *const u32,
) {
    with_render(h, |device, encoder, state| set_render_bind_group(device, encoder, state, index, group, slice(offsets, count)));
}

unsafe fn set_render_bind_group(device: &Device, encoder: &mut EncoderState, state: &mut RenderState, index: u32, group: At1HalBindGroup, offsets: &[u32]) {
    let Some(bound) = state.groups.get_mut(index as usize) else {
        return render_error(device, encoder, "Render bind group slot exceeds HAL limit");
    };
    if group.is_null() {
        if bound.take().is_none() {
            return;
        }
        state.dependencies_dirty = true;
    } else if let Some(old) = bound {
        if Arc::as_ptr(&old.group) != group.cast() {
            old.group = clone_handle::<BindGroup, _>(group);
            old.retained = false;
            state.dependencies_dirty = true;
        } else if old.offsets == offsets {
            return;
        }
        old.offsets.clear();
        old.offsets.extend_from_slice(offsets);
    } else {
        *bound = Some(BoundGroup {
            group: clone_handle::<BindGroup, _>(group),
            offsets: offsets.to_vec(),
            retained: false,
        });
        state.dependencies_dirty = true;
    }
    state.groups_dirty |= 1 << index;
}

unsafe fn render_range(b: At1HalBuffer, offset: u64, size: u64) -> Option<VertexRange> {
    if b.is_null() {
        return None;
    }
    let buffer = clone_handle::<Buffer, _>(b);
    let remaining = buffer.size.checked_sub(offset)?;
    let size = if size == u64::MAX { remaining } else { size };
    if size > remaining || size == 0 {
        return None;
    }
    Some(VertexRange {
        buffer,
        offset,
        size: NonZeroU64::new(size),
    })
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetVertexBuffer(
    h: At1HalRenderPass,
    index: u32,
    b: At1HalBuffer,
    offset: u64,
    size: u64,
) {
    with_render(h, |device, encoder, state| set_render_vertex(device, encoder, state, index, b, offset, size));
}

unsafe fn set_render_vertex(device: &Device, encoder: &mut EncoderState, state: &mut RenderState, index: u32, b: At1HalBuffer, offset: u64, size: u64) {
    let Some(stream) = state.vertices.get_mut(index as usize) else {
        return render_error(device, encoder, "Vertex slot exceeds HAL limit");
    };
    if b.is_null() {
        if stream.take().is_none() {
            return;
        }
        state.dependencies_dirty = true;
    } else if let Some(old) = stream.as_mut().filter(|old| Arc::as_ptr(&old.buffer) == b.cast()) {
        // The pass already owns this immutable buffer. Changing its range
        // needs neither another lease nor another dependency walk.
        let Some(remaining) = old.buffer.size.checked_sub(offset) else {
            return render_error(device, encoder, "Invalid vertex buffer range");
        };
        let size = if size == u64::MAX { remaining } else { size };
        if size == 0 || size > remaining {
            return render_error(device, encoder, "Invalid vertex buffer range");
        }
        let size = NonZeroU64::new(size);
        if old.offset == offset && old.size == size {
            return;
        }
        old.offset = offset;
        old.size = size;
    } else {
        let Some(binding) = render_range(b, offset, size) else {
            return render_error(device, encoder, "Invalid vertex buffer range");
        };
        state.dependencies_dirty |= stream
            .as_ref()
            .is_none_or(|old| !Arc::ptr_eq(&old.buffer, &binding.buffer));
        *stream = Some(binding);
    }
    state.vertices_dirty |= 1 << index;
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetViewport(
    h: At1HalRenderPass,
    x: f32,
    y: f32,
    w: f32,
    height: f32,
    min: f32,
    max: f32,
) {
    with_render(h, |_, encoder, state| {
        let rect = hal::Rect { x, y, w, h: height };
        if state.native_open {
            encoder.raw.as_mut().unwrap().set_viewport(&rect, min..max);
        }
        state.viewport = Some((rect, min..max));
    });
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetScissorRect(
    h: At1HalRenderPass,
    x: u32,
    y: u32,
    w: u32,
    height: u32,
) {
    with_render(h, |_, encoder, state| set_render_scissor(encoder, state, hal::Rect { x, y, w, h: height }));
}

unsafe fn set_render_scissor(encoder: &mut EncoderState, state: &mut RenderState, rect: hal::Rect<u32>) {
    if state.scissor.as_ref().is_some_and(|old| old.x == rect.x && old.y == rect.y && old.w == rect.w && old.h == rect.h) {
        return;
    }
    if state.native_open {
        encoder.raw.as_mut().unwrap().set_scissor_rect(&rect);
    }
    state.scissor = Some(rect);
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetBlendConstant(
    h: At1HalRenderPass,
    color: *const At1HalColor,
) {
    with_render(h, |_, encoder, state| set_render_blend(encoder, state, &*color));
}

unsafe fn set_render_blend(encoder: &mut EncoderState, state: &mut RenderState, c: &At1HalColor) {
    let blend = [c.r as f32, c.g as f32, c.b as f32, c.a as f32];
    if state.blend == blend {
        return;
    }
    state.blend = blend;
    if state.native_open {
        encoder
            .raw
            .as_mut()
            .unwrap()
            .set_blend_constants(&state.blend);
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetStencilReference(h: At1HalRenderPass, value: u32) {
    with_render(h, |_, encoder, state| {
        if state.stencil == value {
            return;
        }
        state.stencil = value;
        if state.native_open {
            encoder.raw.as_mut().unwrap().set_stencil_reference(value);
        }
    });
}

impl RenderState {
    fn discard_aspects(depth: &RenderDepth) -> hal::FormatAspects {
        aspect_ops(
            hal::FormatAspects::new(depth.view.format, depth.view.range.aspect),
            depth.depth_ops,
            depth.stencil_ops,
            hal::AttachmentOps::STORE_DISCARD,
        )
    }

    unsafe fn begin_native(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        for color in self.colors[..self.color_count].iter().flatten() {
            self.prepare_attachment(
                encoder,
                &color.view,
                wgt::TextureUses::COLOR_TARGET,
                if color.ops.contains(hal::AttachmentOps::LOAD_CLEAR) {
                    hal::FormatAspects::COLOR
                } else {
                    hal::FormatAspects::empty()
                },
            );
            if let Some(resolve) = &color.resolve {
                self.prepare_attachment(
                    encoder,
                    resolve,
                    wgt::TextureUses::COLOR_TARGET,
                    hal::FormatAspects::COLOR,
                );
            }
        }
        if let Some(depth) = &self.depth {
            let usage = if depth.read_only {
                wgt::TextureUses::DEPTH_STENCIL_READ
            } else {
                wgt::TextureUses::DEPTH_STENCIL_WRITE
            };
            let clear = aspect_ops(
                hal::FormatAspects::new(depth.view.format, depth.view.range.aspect),
                depth.depth_ops,
                depth.stencil_ops,
                hal::AttachmentOps::LOAD_CLEAR,
            );
            self.prepare_attachment(encoder, &depth.view, usage, clear);
        }
        if !self.continued {
            if let Some(timestamps) = &self.timestamps {
                timestamps.prepare(encoder);
            }
        }
        if encoder.failed {
            return false;
        }
        let ops = |ops| {
            if self.continued {
                hal::AttachmentOps::LOAD | hal::AttachmentOps::STORE
            } else {
                ops
            }
        };
        let colors: [_; hal::MAX_COLOR_ATTACHMENTS] = std::array::from_fn(|slot| {
            self.colors[slot].as_ref().map(|a| hal::ColorAttachment {
                target: hal::Attachment {
                    view: a.view.raw(),
                    usage: wgt::TextureUses::COLOR_TARGET,
                },
                depth_slice: None,
                resolve_target: a.resolve.as_ref().map(|v| hal::Attachment {
                    view: v.raw(),
                    usage: wgt::TextureUses::COLOR_TARGET,
                }),
                ops: ops(a.ops),
                clear_value: a.clear,
            })
        });
        let depth = self.depth.as_ref().map(|a| hal::DepthStencilAttachment {
            target: hal::Attachment {
                view: a.view.raw(),
                usage: if a.read_only {
                    wgt::TextureUses::DEPTH_STENCIL_READ
                } else {
                    wgt::TextureUses::DEPTH_STENCIL_WRITE
                },
            },
            depth_ops: ops(a.depth_ops),
            stencil_ops: ops(a.stencil_ops),
            clear_value: a.clear,
        });
        let desc = hal::RenderPassDescriptor {
            label: self.label.as_deref(),
            extent: self.extent,
            sample_count: self.sample_count,
            color_attachments: &colors[..self.color_count],
            depth_stencil_attachment: depth,
            multiview_mask: None,
            timestamp_writes: self.timestamps.as_ref().map(Timestamps::descriptor),
            occlusion_query_set: None,
        };
        let raw = encoder.raw.as_mut().unwrap();
        if let Err(error) = raw.begin_render_pass(&desc) {
            encoder.failed = true;
            backend_error(device, error);
            return false;
        }
        if let Some((rect, depth)) = &self.viewport {
            raw.set_viewport(rect, depth.clone());
        }
        if let Some(rect) = &self.scissor {
            raw.set_scissor_rect(rect);
        }
        raw.set_blend_constants(&self.blend);
        raw.set_stencil_reference(self.stencil);
        self.native_open = true;
        true
    }

    unsafe fn prepare_attachment(
        &self,
        encoder: &mut EncoderState,
        view: &Arc<TextureView>,
        usage: wgt::TextureUses,
        mut overwritten: hal::FormatAspects,
    ) {
        let mip = view.range.base_mip_level;
        if self.continued
            || view.range.mip_level_count != Some(1)
            || view.range.array_layer_count != Some(1)
            || self.extent.width != (view.texture.size.width >> mip).max(1)
            || self.extent.height != (view.texture.size.height >> mip).max(1)
        {
            overwritten = hal::FormatAspects::empty();
        }
        encoder.use_texture_contents(&view.texture, view.range, usage, overwritten);
        if !self.continued {
            encoder.keep.push(Keep::View(view.clone()));
        }
    }

    fn conflicts_with_attachment(
        &self,
        texture: &Arc<Texture>,
        range: wgt::ImageSubresourceRange,
    ) -> bool {
        let overlaps = |view: &Arc<TextureView>| view_overlaps_texture(view, texture, range);
        self.colors[..self.color_count]
            .iter()
            .flatten()
            .any(|a| overlaps(&a.view) || a.resolve.as_ref().is_some_and(overlaps))
            || self.depth.as_ref().is_some_and(|a| overlaps(&a.view))
    }

    unsafe fn record_dependencies(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        let pipeline = self.pipeline.as_ref().unwrap();
        self.dependencies.clear();
        for (slot, positions) in &pipeline.used_bindings {
            let bound = self.groups[*slot].as_ref().unwrap();
            self.dependencies.add_group(&bound.group, positions);
        }
        let mut streams = pipeline.used_vertex_slots;
        while streams != 0 {
            let slot = streams.trailing_zeros() as usize;
            streams &= streams - 1;
            let Some(stream) = &self.vertices[slot] else {
                render_error(device, encoder, "Render draw is missing a vertex stream");
                return false;
            };
            self.dependencies
                .add_buffer(&stream.buffer, wgt::BufferUses::VERTEX);
        }
        for buffer in self.indirect.iter().flatten() {
            self.dependencies.add_buffer(buffer, wgt::BufferUses::INDIRECT);
        }
        if !self.dependencies.valid()
            || self
                .dependencies
                .textures
                .iter()
                .any(|use_| self.conflicts_with_attachment(&use_.texture, use_.range))
        {
            render_error(device, encoder, "Render draw aliases a writable resource");
            return false;
        }

        let mut needs_barrier = false;
        // Classify each resource from one encoder-map lookup. Established
        // reads or writes within this native pass require no second lookup.
        for PassBufferUse { buffer, usage, record } in &mut self.dependencies.buffers {
            let key = Arc::as_ptr(buffer) as usize;
            *record = true;
            if let Some(previous) = encoder.buffers.get(&key) {
                let same = previous.last == *usage;
                let segment_write = same && self.segment_buffer_writes.contains(&key);
                needs_barrier |= buffer_hazard(device, previous.last, *usage) && !segment_write;
                *record = !same || (usage.intersects(wgt::BufferUses::EXCLUSIVE) && !segment_write);
            }
        }
        for PassTextureUse { texture, range, usage, record } in &mut self.dependencies.textures {
            let key = (
                Arc::as_ptr(texture) as usize,
                range.base_mip_level,
                range.base_array_layer,
            );
            *record = true;
            if let Some(previous) = encoder.textures.get(&key) {
                let discarded = previous.discarded_after.intersects(hal::FormatAspects::new(texture.format, range.aspect));
                let same = previous.last == *usage;
                let segment_write = same && self.segment_texture_writes.contains(&key);
                needs_barrier |= discarded || (texture_hazard(device, previous.last, *usage) && !segment_write);
                *record = discarded || !same || (usage.intersects(wgt::TextureUses::EXCLUSIVE) && !segment_write);
            }
        }
        let restart = needs_barrier && self.native_open;
        if restart {
            // Preserve attachment contents while moving a real barrier to an
            // encoder boundary. Timestamped, resolving, and discarding passes
            // have fixed endpoints and their producers must prepare such reads.
            if self.timestamps.is_some()
                || self.colors[..self.color_count].iter().flatten().any(|a| {
                    a.resolve.is_some() || a.ops.contains(hal::AttachmentOps::STORE_DISCARD)
                })
                || self
                    .depth
                    .as_ref()
                    .is_some_and(|a| !Self::discard_aspects(a).is_empty())
            {
                render_error(
                    device,
                    encoder,
                    "Render dependency must be prepared before this pass",
                );
                return false;
            }
            encoder.raw.as_mut().unwrap().end_render_pass();
            self.native_open = false;
            self.continued = true;
            self.pipeline_dirty = true;
            self.applied_groups = 0;
            self.vertices_dirty = u32::MAX;
            self.segment_buffer_writes.clear();
            self.segment_texture_writes.clear();
        }
        for PassBufferUse { buffer, usage, record } in &self.dependencies.buffers {
            let exclusive = usage.intersects(wgt::BufferUses::EXCLUSIVE);
            if *record || (restart && exclusive) {
                encoder.use_buffer(buffer, *usage);
                if exclusive {
                    self.segment_buffer_writes.push(Arc::as_ptr(buffer) as usize);
                }
            }
        }
        for PassTextureUse { texture, range, usage, record } in &self.dependencies.textures {
            let exclusive = usage.intersects(wgt::TextureUses::EXCLUSIVE);
            if *record || (restart && exclusive) {
                encoder.use_texture(texture, *range, *usage);
                if exclusive {
                    self.segment_texture_writes.push((
                        Arc::as_ptr(texture) as usize,
                        range.base_mip_level,
                        range.base_array_layer,
                    ));
                }
            }
        }
        self.dependencies_dirty = false;
        !encoder.failed
    }

    unsafe fn draw_ready(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        if self.pipeline.is_none() {
            render_error(device, encoder, "Render draw is missing its pipeline");
            return false;
        }
        let groups_to_validate = self.pending_groups & (self.groups_dirty | !self.applied_groups);
        if groups_to_validate != 0 {
            let mut remaining = groups_to_validate;
            let pipeline = self.pipeline.as_ref().unwrap();
            while remaining != 0 {
                let slot = remaining.trailing_zeros() as usize;
                remaining &= remaining - 1;
                if !validate_group(device, &pipeline.layout, &self.groups, slot) {
                    encoder.failed = true;
                    return false;
                }
            }
        }
        if self.dependencies_dirty && !self.record_dependencies(device, encoder) {
            return false;
        }
        if !self.native_open && !self.begin_native(device, encoder) {
            return false;
        }
        let raw = encoder.raw.as_mut().unwrap();
        let pipeline = self.pipeline.as_ref().unwrap();
        if self.pipeline_dirty {
            raw.set_render_pipeline(pipeline.raw());
            encoder.keep.push(Keep::Render(pipeline.clone()));
            self.pipeline_dirty = false;
        }
        let groups_to_apply = self.pending_groups & (self.groups_dirty | !self.applied_groups);
        if groups_to_apply != 0 {
            let mut remaining = groups_to_apply;
            while remaining != 0 {
                let slot = remaining.trailing_zeros() as usize;
                remaining &= remaining - 1;
                let bound = self.groups[slot].as_mut().unwrap();
                raw.set_bind_group(
                    pipeline.layout.raw(),
                    slot as u32,
                    bound.group.raw(),
                    &bound.offsets,
                );
                if !bound.retained {
                    encoder.keep.push(Keep::Group(bound.group.clone()));
                    bound.retained = true;
                }
            }
            self.applied_groups |= groups_to_apply;
            self.groups_dirty &= !groups_to_apply;
        }
        let mut dirty = self.vertices_dirty & pipeline.used_vertex_slots;
        self.vertices_dirty &= !dirty;
        while dirty != 0 {
            let slot = dirty.trailing_zeros() as usize;
            dirty &= dirty - 1;
            if let Some(range) = &self.vertices[slot] {
                raw.set_vertex_buffer(slot as u32, range.binding());
            }
        }
        true
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDraw(
    h: At1HalRenderPass,
    vertices: u32,
    instances: u32,
    first_vertex: u32,
    first_instance: u32,
) {
    with_render(h, |device, encoder, state| draw_render(device, encoder, state, vertices, instances, first_vertex, first_instance));
}

unsafe fn draw_render(device: &Device, encoder: &mut EncoderState, state: &mut RenderState, vertices: u32, instances: u32, first_vertex: u32, first_instance: u32) {
    set_indirect_buffers(state, [ptr::null_mut(), ptr::null_mut()]);
    if state.draw_ready(device, encoder) {
        encoder
            .raw
            .as_mut()
            .unwrap()
            .draw(first_vertex, vertices, first_instance, instances);
    }
}

unsafe fn apply_render_state(device: &Device, encoder: &mut EncoderState, state: &mut RenderState, pending: *const At1HalRenderDrawState) {
    if let Some(pending) = pending.as_ref() {
        if (pending.groupMask | pending.vertexMask) & !0b11 != 0 {
            return render_error(device, encoder, "Invalid batched render state slot");
        }
        if pending.setPipeline != 0 {
            set_render_pipeline(device, encoder, state, pending.pipeline);
        }
        let mut groups = pending.groupMask;
        while groups != 0 && !encoder.failed {
            let slot = groups.trailing_zeros();
            groups &= groups - 1;
            let bound = &pending.groups[slot as usize];
            let Some(offsets) = bound.offsets.get(..bound.offsetCount as usize) else {
                return render_error(device, encoder, "Too many batched dynamic offsets");
            };
            set_render_bind_group(device, encoder, state, slot, bound.group, offsets);
        }
        let mut streams = pending.vertexMask;
        while streams != 0 && !encoder.failed {
            let slot = streams.trailing_zeros();
            streams &= streams - 1;
            let stream = &pending.streams[slot as usize];
            set_render_vertex(device, encoder, state, slot, stream.buffer, stream.offset, stream.size);
        }
        if encoder.failed {
            return;
        }
        if pending.setScissor != 0 {
            let [x, y, w, h] = pending.scissor;
            set_render_scissor(encoder, state, hal::Rect { x, y, w, h });
        }
        if pending.setBlend != 0 {
            set_render_blend(encoder, state, &pending.blend);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawWithState(
    h: At1HalRenderPass,
    pending: *const At1HalRenderDrawState,
    vertices: u32,
    instances: u32,
    first_vertex: u32,
    first_instance: u32,
) {
    with_render(h, |device, encoder, state| {
        apply_render_state(device, encoder, state, pending);
        if !encoder.failed {
            draw_render(device, encoder, state, vertices, instances, first_vertex, first_instance);
        }
    });
}

unsafe fn set_indirect_buffers(state: &mut RenderState, buffers: [At1HalBuffer; 2]) {
    for (old, new) in state.indirect.iter_mut().zip(buffers) {
        let previous = old.as_ref().map_or(ptr::null(), Arc::as_ptr);
        if previous != new.cast::<Buffer>() {
            // Validate ranges at each call, but retain an unchanged command
            // page once for the pass instead of cloning twice per bucket.
            *old = (!new.is_null()).then(|| clone_handle::<Buffer, _>(new));
            state.dependencies_dirty = true;
        }
    }
}

unsafe fn indirect_range(device: &Device, buffer: At1HalBuffer, offset: u64, bytes: u64) -> Option<&'static Buffer> {
    if buffer.is_null() || offset % 4 != 0 || bytes == 0 {
        return None;
    }
    let buffer = ref_handle::<Buffer, _>(buffer);
    if !std::ptr::eq(device, buffer.device.as_ref())
        || buffer.usage & At1HalBufferUsage_Indirect == 0
        || offset.checked_add(bytes).is_none_or(|end| end > buffer.size)
    {
        return None;
    }
    Some(buffer)
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawIndirectWithState(
    h: At1HalRenderPass,
    pending: *const At1HalRenderDrawState,
    arguments: At1HalBuffer,
    offset: u64,
    draws: u32,
) {
    with_render(h, |device, encoder, state| {
        if draws == 0 { return; }
        let Some(argument_buffer) = indirect_range(device, arguments, offset, u64::from(draws) * 16) else {
            return render_error(device, encoder, "Invalid indirect draw argument range");
        };
        apply_render_state(device, encoder, state, pending);
        if encoder.failed { return; }
        set_indirect_buffers(state, [arguments, ptr::null_mut()]);
        if state.draw_ready(device, encoder) {
            let raw = encoder.raw.as_mut().unwrap();
            if draws == 1 || device.features.contains(wgt::Features::MULTI_DRAW_INDIRECT_COUNT) {
                raw.draw_indirect(argument_buffer.raw(), offset, draws);
            } else {
                // Vulkan implementations without multiDrawIndirect may only
                // record one command at a time; the GPU still owns arguments.
                for i in 0..draws {
                    raw.draw_indirect(argument_buffer.raw(), offset + u64::from(i) * 16, 1);
                }
            }
        }
    });
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawIndirectCountWithState(
    h: At1HalRenderPass,
    pending: *const At1HalRenderDrawState,
    arguments: At1HalBuffer,
    offset: u64,
    count: At1HalBuffer,
    count_offset: u64,
    max_draws: u32,
) {
    with_render(h, |device, encoder, state| {
        if max_draws == 0 { return; }
        if !device.features.contains(wgt::Features::MULTI_DRAW_INDIRECT_COUNT) {
            return render_error(device, encoder, "Indirect count feature not enabled");
        }
        let Some(argument_buffer) = indirect_range(device, arguments, offset, u64::from(max_draws) * 16) else {
            return render_error(device, encoder, "Invalid indirect draw argument range");
        };
        let Some(count_buffer) = indirect_range(device, count, count_offset, 4) else {
            return render_error(device, encoder, "Invalid indirect draw count range");
        };
        apply_render_state(device, encoder, state, pending);
        if encoder.failed { return; }
        set_indirect_buffers(state, [arguments, count]);
        if state.draw_ready(device, encoder) {
            encoder.raw.as_mut().unwrap().draw_indirect_count(
                argument_buffer.raw(), offset, count_buffer.raw(), count_offset, max_draws);
        }
    });
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassEnd(h: At1HalRenderPass) {
    if h.is_null() {
        return;
    }
    let pass = ref_handle::<RenderPass, _>(h);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended {
        return;
    }
    if state.native_open
        || (!encoder.failed && state.begin_native(&pass.encoder.device, &mut encoder))
    {
        encoder.raw.as_mut().unwrap().end_render_pass();
        for color in state.colors[..state.color_count].iter().flatten() {
            if color.ops.contains(hal::AttachmentOps::STORE_DISCARD) {
                encoder.discard_texture(
                    &color.view.texture,
                    color.view.range,
                    hal::FormatAspects::COLOR,
                );
            }
        }
        if let Some(depth) = &state.depth {
            let aspects = RenderState::discard_aspects(depth);
            if !aspects.is_empty() {
                encoder.discard_texture(&depth.view.texture, depth.view.range, aspects);
            }
        }
    }
    state.ended = true;
    encoder.active = false;
}

impl Drop for RenderPass {
    fn drop(&mut self) {
        let mut encoder = self.encoder.state.lock();
        let state = self.state.get_mut();
        if !state.ended {
            if state.native_open {
                unsafe { encoder.raw.as_mut().unwrap().end_render_pass() };
            }
            encoder.failed = true;
            encoder.active = false;
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassRelease(h: At1HalRenderPass) {
    release::<RenderPass, _>(h);
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderPrepareSampledView(
    h: At1HalEncoder,
    view: At1HalTextureView,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    if view.is_null() {
        render_error(
            &encoder.device,
            &mut state,
            "Sampled output view is missing",
        );
        return;
    }
    let view = ref_handle::<TextureView, _>(view);
    state.use_texture(&view.texture, view.range, wgt::TextureUses::RESOURCE);
}

fn buffer_bounds(device: &Device, buffer: &Buffer, offset: u64, size: u64) -> bool {
    if offset.checked_add(size).is_none_or(|end| end > buffer.size)
        || offset % 4 != 0
        || size % 4 != 0
    {
        fail(
            device,
            "Buffer transfer range is out of bounds or not four-byte aligned",
        );
        false
    } else {
        true
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderReserveBufferPrefix(
    h: At1HalEncoder,
    b: At1HalBuffer,
    capacity: u64,
) -> *mut c_void {
    let encoder = ref_handle::<Encoder, _>(h);
    let buffer = clone_handle::<Buffer, _>(b);
    if capacity == 0
        || !Arc::ptr_eq(&buffer.device, &encoder.device)
        || buffer.can_be_cpu_owned()
        || buffer.usage & At1HalBufferUsage_CopyDst == 0
        || !buffer_bounds(&encoder.device, &buffer, 0, capacity)
    {
        return ptr::null_mut();
    }
    let mut state = encoder.state.lock();
    if state.failed || state.raw.is_none() || encoder.device.lost.load(Ordering::Acquire) {
        return ptr::null_mut();
    }
    let mut slot = buffer.prefix_staging.lock();
    if slot.is_none() {
        let created = (|| {
            let raw = encoder.device.raw().create_buffer(&hal::BufferDescriptor {
                label: Some("AT1 encoder prefix upload"),
                size: buffer.allocation_size,
                usage: wgt::BufferUses::MAP_WRITE | wgt::BufferUses::COPY_SRC,
                memory_flags: hal::MemoryFlags::PREFER_COHERENT,
            })?;
            let staging = UploadBuffer {
                device: encoder.device.clone(),
                raw: Some(raw),
            };
            let mapping = encoder.device.raw().map_buffer(staging.raw(), 0..buffer.allocation_size)?;
            Ok(Arc::new(PrefixStaging {
                buffer: staging,
                mapping,
                reserved: AtomicBool::new(false),
            }))
        })();
        match created {
            Ok(staging) => *slot = Some(staging),
            Err(error) => {
                drop(slot);
                drop(state);
                backend_error(&encoder.device, error);
                return ptr::null_mut();
            }
        }
    }
    let staging = slot.as_ref().unwrap();
    if staging.reserved.swap(true, Ordering::AcqRel) {
        return ptr::null_mut();
    }
    let pointer = staging.mapping.ptr.as_ptr();
    let staging = staging.clone();
    drop(slot);
    state.prefix_uploads.push(PrefixUpload { destination: buffer, staging, capacity, bytes: None });
    pointer.cast()
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderSealBufferPrefix(
    h: At1HalEncoder,
    b: At1HalBuffer,
    bytes: u64,
) -> At1HalBool {
    let encoder = ref_handle::<Encoder, _>(h);
    let mut state = encoder.state.lock();
    let Some(upload) = state.prefix_uploads.iter_mut().find(|upload| Arc::as_ptr(&upload.destination) == b.cast()) else {
        return false as At1HalBool;
    };
    if upload.bytes.is_some() || bytes > upload.capacity || bytes % 4 != 0 {
        return false as At1HalBool;
    }
    if bytes != 0 && !upload.staging.mapping.is_coherent {
        encoder.device.raw().flush_mapped_ranges(upload.staging.buffer.raw(), &[0..bytes]);
    }
    upload.bytes = Some(bytes);
    true as At1HalBool
}

#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderClearBuffer(
    h: At1HalEncoder,
    b: At1HalBuffer,
    offset: u64,
    size: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let buffer = clone_handle::<Buffer, _>(b);
    let size = if size == u64::MAX {
        buffer.size.saturating_sub(offset)
    } else {
        size
    };
    if size == 0 || !buffer_bounds(&encoder.device, &buffer, offset, size) {
        return;
    }
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    state.use_buffer_overwrite(
        &buffer,
        wgt::BufferUses::COPY_DST,
        offset == 0 && size == buffer.allocation_size,
    );
    if state.failed {
        return;
    }
    state
        .raw
        .as_mut()
        .unwrap()
        .clear_buffer(buffer.raw(), offset..offset + size);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyBufferToBuffer(
    h: At1HalEncoder,
    s: At1HalBuffer,
    so: u64,
    d: At1HalBuffer,
    do_: u64,
    size: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let source = clone_handle::<Buffer, _>(s);
    let dest = clone_handle::<Buffer, _>(d);
    if size == 0
        || !buffer_bounds(&encoder.device, &source, so, size)
        || !buffer_bounds(&encoder.device, &dest, do_, size)
    {
        return;
    }
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    if Arc::ptr_eq(&source, &dest) {
        state.failed = true;
        drop(state);
        fail(&encoder.device, "Buffer copy aliases its destination");
        return;
    }
    state.use_buffer(&source, wgt::BufferUses::COPY_SRC);
    state.use_buffer_overwrite(
        &dest,
        wgt::BufferUses::COPY_DST,
        do_ == 0 && size == dest.allocation_size,
    );
    if state.failed {
        return;
    }
    state.raw.as_mut().unwrap().copy_buffer_to_buffer(
        source.raw(),
        dest.raw(),
        &[hal::BufferCopy {
            src_offset: so,
            dst_offset: do_,
            size: NonZeroU64::new(size).unwrap(),
        }],
    );
}

fn copy_range(
    info: &At1HalTexelCopyTextureInfo,
    size: &At1HalExtent3D,
) -> wgt::ImageSubresourceRange {
    let mut r = range(info.mipLevel, info.origin.z);
    r.array_layer_count = Some(size.depthOrArrayLayers);
    r.aspect = convert::aspect(info.aspect);
    r
}
fn copy_base(
    texture: &Texture,
    info: &At1HalTexelCopyTextureInfo,
    layer: u32,
) -> hal::TextureCopyBase {
    hal::TextureCopyBase {
        mip_level: info.mipLevel,
        array_layer: info.origin.z + layer,
        origin: wgt::Origin3d {
            x: info.origin.x,
            y: info.origin.y,
            z: 0,
        },
        aspect: hal::FormatAspects::new(texture.format, convert::aspect(info.aspect)),
    }
}
fn copy_extent(size: &At1HalExtent3D) -> hal::CopyExtent {
    hal::CopyExtent {
        width: size.width,
        height: size.height,
        depth: 1,
    }
}
fn full_texture_copy(
    texture: &Texture,
    info: &At1HalTexelCopyTextureInfo,
    size: &At1HalExtent3D,
) -> bool {
    info.origin.x == 0
        && info.origin.y == 0
        && size.width == (texture.size.width >> info.mipLevel).max(1)
        && size.height == (texture.size.height >> info.mipLevel).max(1)
}
fn buffer_texture_regions(
    texture: &Texture,
    info: &At1HalTexelCopyTextureInfo,
    layout: &At1HalTexelCopyBufferLayout,
    size: &At1HalExtent3D,
) -> Vec<hal::BufferTextureCopy> {
    let (block_w, block_h) = texture.format.block_dimensions();
    let row_bytes = size.width.div_ceil(block_w)
        * texture
            .format
            .block_copy_size(Some(convert::aspect(info.aspect)))
            .unwrap_or(4);
    let pitch = if layout.bytesPerRow == u32::MAX {
        row_bytes
    } else {
        layout.bytesPerRow
    };
    let rows = if layout.rowsPerImage == u32::MAX {
        size.height.div_ceil(block_h)
    } else {
        layout.rowsPerImage
    };
    (0..size.depthOrArrayLayers)
        .map(|layer| hal::BufferTextureCopy {
            buffer_layout: wgt::TexelCopyBufferLayout {
                offset: layout.offset + layer as u64 * pitch as u64 * rows as u64,
                bytes_per_row: Some(pitch),
                rows_per_image: Some(rows),
            },
            texture_base: copy_base(texture, info, layer),
            size: copy_extent(size),
        })
        .collect()
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyBufferToTexture(
    h: At1HalEncoder,
    s: *const At1HalTexelCopyBufferInfo,
    d: *const At1HalTexelCopyTextureInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let source = &*s;
    let dest = &*d;
    let size = &*size;
    if size.width == 0 || size.height == 0 || size.depthOrArrayLayers == 0 {
        return;
    }
    let buffer = clone_handle::<Buffer, _>(source.buffer);
    let texture = clone_handle::<Texture, _>(dest.texture);
    let regions = buffer_texture_regions(&texture, dest, &source.layout, size);
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    state.use_buffer(&buffer, wgt::BufferUses::COPY_SRC);
    state.use_texture_overwrite(
        &texture,
        copy_range(dest, size),
        wgt::TextureUses::COPY_DST,
        full_texture_copy(&texture, dest, size),
    );
    if state.failed {
        return;
    }
    state
        .raw
        .as_mut()
        .unwrap()
        .copy_buffer_to_texture(buffer.raw(), texture.raw(), &regions);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyTextureToBuffer(
    h: At1HalEncoder,
    s: *const At1HalTexelCopyTextureInfo,
    d: *const At1HalTexelCopyBufferInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let source = &*s;
    let dest = &*d;
    let size = &*size;
    if size.width == 0 || size.height == 0 || size.depthOrArrayLayers == 0 {
        return;
    }
    let texture = clone_handle::<Texture, _>(source.texture);
    let buffer = clone_handle::<Buffer, _>(dest.buffer);
    let regions = buffer_texture_regions(&texture, source, &dest.layout, size);
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    state.use_texture(
        &texture,
        copy_range(source, size),
        wgt::TextureUses::COPY_SRC,
    );
    state.use_buffer(&buffer, wgt::BufferUses::COPY_DST);
    if state.failed {
        return;
    }
    state.raw.as_mut().unwrap().copy_texture_to_buffer(
        texture.raw(),
        wgt::TextureUses::COPY_SRC,
        buffer.raw(),
        &regions,
    );
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderCopyTextureToTexture(
    h: At1HalEncoder,
    s: *const At1HalTexelCopyTextureInfo,
    d: *const At1HalTexelCopyTextureInfo,
    size: *const At1HalExtent3D,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let source = &*s;
    let dest = &*d;
    let size = &*size;
    if size.width == 0 || size.height == 0 || size.depthOrArrayLayers == 0 {
        return;
    }
    let source_texture = clone_handle::<Texture, _>(source.texture);
    let dest_texture = clone_handle::<Texture, _>(dest.texture);
    let layers = size.depthOrArrayLayers;
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    if Arc::ptr_eq(&source_texture, &dest_texture)
        && source.mipLevel == dest.mipLevel
        && source.origin.z.abs_diff(dest.origin.z) < layers
    {
        state.failed = true;
        drop(state);
        fail(&encoder.device, "Texture copy aliases a destination subresource");
        return;
    }
    let regions: Vec<_> = (0..layers)
        .map(|layer| hal::TextureCopy {
            src_base: copy_base(&source_texture, source, layer),
            dst_base: copy_base(&dest_texture, dest, layer),
            size: copy_extent(size),
        })
        .collect();
    state.use_texture(
        &source_texture,
        copy_range(source, size),
        wgt::TextureUses::COPY_SRC,
    );
    state.use_texture_overwrite(
        &dest_texture,
        copy_range(dest, size),
        wgt::TextureUses::COPY_DST,
        full_texture_copy(&dest_texture, dest, size),
    );
    if state.failed {
        return;
    }
    state.raw.as_mut().unwrap().copy_texture_to_texture(
        source_texture.raw(),
        wgt::TextureUses::COPY_SRC,
        dest_texture.raw(),
        &regions,
    );
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderWriteTimestamp(
    h: At1HalEncoder,
    query: At1HalQuerySet,
    index: u32,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let query = clone_handle::<QuerySet, _>(query);
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    if !encoder.device.features.contains(wgt::Features::TIMESTAMP_QUERY_INSIDE_ENCODERS)
        || !Arc::ptr_eq(&encoder.device, &query.device)
        || !matches!(query.ty, wgt::QueryType::Timestamp)
        || index >= query.count
    {
        state.failed = true;
        drop(state);
        fail(&encoder.device, "Invalid encoder timestamp");
        return;
    }
    let raw = state.raw.as_mut().unwrap();
    raw.reset_queries(query.raw(), index..index + 1);
    raw.write_timestamp(query.raw(), index);
    state.keep.push(Keep::Query(query));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderResolveQuerySet(
    h: At1HalEncoder,
    q: At1HalQuerySet,
    first: u32,
    count: u32,
    b: At1HalBuffer,
    offset: u64,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let set = clone_handle::<QuerySet, _>(q);
    let buffer = clone_handle::<Buffer, _>(b);
    if first.checked_add(count).is_none_or(|end| end > set.count)
        || !buffer_bounds(&encoder.device, &buffer, offset, count as u64 * 8)
    {
        fail(&encoder.device, "Query resolve range is invalid");
        return;
    }
    let Some(mut state) = encoder.outside_pass() else {
        return;
    };
    // Vulkan and DX12 write query results as a transfer to the destination.
    state.use_buffer(&buffer, wgt::BufferUses::COPY_DST);
    if state.failed {
        return;
    }
    state.raw.as_mut().unwrap().copy_query_results(
        set.raw(),
        first..first + count,
        buffer.raw(),
        offset,
        NonZeroU64::new(8).unwrap(),
    );
    state.keep.push(Keep::Query(set));
}

/// Mapping at creation is a CPU snapshot, uploaded on unmap. Ordinary mapped
/// readbacks use the HAL allocation after its exact queue prefix completes.
pub(crate) enum Mapping {
    Unmapped,
    Initial(Vec<u8>),
    Pending(u64),
    Ready {
        pointer: usize,
        range: Range<u64>,
        mode: u64,
        coherent: bool,
    },
}
impl Default for Mapping {
    fn default() -> Self {
        Self::Unmapped
    }
}
impl Mapping {
    pub fn initial(size: usize) -> Self {
        Self::Initial(vec![0; size])
    }
}

struct UploadPage {
    raw: Box<dyn hal::DynBuffer>,
    mapping: hal::BufferMapping,
    capacity: u64,
    used: u64,
    fence: u64,
}

#[derive(Default)]
struct UploadArena {
    pages: Vec<UploadPage>,
    pending_pages: Vec<usize>,
}

impl UploadArena {
    unsafe fn reserve(
        &mut self,
        device: &dyn hal::DynDevice,
        size: u64,
        alignment: u64,
        completed: u64,
    ) -> Result<(&UploadPage, u64), hal::DeviceError> {
        const PAGE_BYTES: u64 = 4 * 1024 * 1024;
        let available = self.pages.iter_mut().enumerate().find_map(|(index, page)| {
            if page.fence > completed {
                return None;
            }
            if page.fence != 0 {
                page.fence = 0;
                page.used = 0;
            }
            let offset = page.used.next_multiple_of(alignment);
            (offset <= page.capacity && size <= page.capacity - offset).then_some((index, offset))
        });
        let (index, offset) = match available {
            Some(found) => found,
            None => {
                let capacity = size.max(PAGE_BYTES).next_multiple_of(PAGE_BYTES);
                let raw = device.create_buffer(&hal::BufferDescriptor {
                    label: Some("AT1 upload arena"),
                    size: capacity,
                    usage: wgt::BufferUses::MAP_WRITE | wgt::BufferUses::COPY_SRC,
                    memory_flags: hal::MemoryFlags::PREFER_COHERENT,
                })?;
                let mapping = match device.map_buffer(raw.as_ref(), 0..capacity) {
                    Ok(mapping) => mapping,
                    Err(error) => {
                        device.destroy_buffer(raw);
                        return Err(error);
                    }
                };
                let index = self.pages.len();
                self.pages.push(UploadPage { raw, mapping, capacity, used: 0, fence: 0 });
                (index, 0)
            }
        };
        let page = &mut self.pages[index];
        if offset == 0 {
            self.pending_pages.push(index);
        }
        page.used = offset + size;
        Ok((page, offset))
    }

    unsafe fn submit(&mut self, device: &dyn hal::DynDevice, index: u64) {
        for page_index in self.pending_pages.drain(..) {
            let page = &mut self.pages[page_index];
            if !page.mapping.is_coherent {
                device.flush_mapped_ranges(page.raw.as_ref(), &[0..page.used]);
            }
            page.fence = index;
        }
    }

    fn discard_pending(&mut self) {
        for page_index in self.pending_pages.drain(..) {
            self.pages[page_index].used = 0;
        }
    }

    unsafe fn destroy(&mut self, device: &dyn hal::DynDevice) {
        for page in self.pages.drain(..) {
            device.unmap_buffer(page.raw.as_ref());
            device.destroy_buffer(page.raw);
        }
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
}
pub(crate) struct QueueState {
    pub last: u64,
    pub completed: u64,
    pending: Option<EncoderState>,
    uploads: UploadArena,
    timing: Option<queue_timing::QueueTiming>,
    inflight: VecDeque<Submission>,
    callbacks: VecDeque<DoneCallback>,
    maps: VecDeque<PendingMap>,
}
unsafe impl Send for QueueState {}
impl QueueState {
    pub fn new(timing: bool) -> Self {
        Self {
            last: 0,
            completed: 0,
            pending: None,
            uploads: UploadArena::default(),
            timing: timing.then(queue_timing::QueueTiming::default),
            inflight: VecDeque::new(),
            callbacks: VecDeque::new(),
            maps: VecDeque::new(),
        }
    }
    pub fn destroy(&mut self, device: &dyn hal::DynDevice) {
        self.pending.take();
        unsafe {
            self.uploads.destroy(device);
            if let Some(mut timing) = self.timing.take() {
                timing.destroy(device);
            }
        }
    }

    unsafe fn stage(
        &mut self,
        device: &Device,
        size: u64,
        alignment: u64,
    ) -> Result<(&mut EncoderState, &UploadPage, u64), hal::DeviceError> {
        if self.pending.is_none() {
            self.pending = Some(new_state(device, Some("AT1 queued uploads"))?);
        }
        let state = self.pending.as_mut().unwrap();
        let (page, offset) = self.uploads.reserve(device.raw(), size, alignment, self.completed)?;
        if offset == 0 {
            state.raw.as_mut().unwrap().transition_buffers(&[hal::BufferBarrier {
                buffer: page.raw.as_ref(),
                usage: hal::StateTransition {
                    from: wgt::BufferUses::MAP_WRITE,
                    to: wgt::BufferUses::COPY_SRC,
                },
            }]);
        }
        Ok((state, page, offset))
    }
}

unsafe fn zero_staging(device: &Arc<Device>, len: usize) -> Result<UploadBuffer, hal::DeviceError> {
    let size = (len as u64).max(4).next_multiple_of(4);
    let raw = device.raw().create_buffer(&hal::BufferDescriptor {
        label: Some("AT1 queue upload"),
        size,
        usage: wgt::BufferUses::MAP_WRITE | wgt::BufferUses::COPY_SRC,
        memory_flags: hal::MemoryFlags::TRANSIENT | hal::MemoryFlags::PREFER_COHERENT,
    })?;
    let upload = UploadBuffer {
        device: device.clone(),
        raw: Some(raw),
    };
    let mapped = device.raw().map_buffer(upload.raw(), 0..size)?;
    ptr::write_bytes(mapped.ptr.as_ptr(), 0, size as usize);
    if !mapped.is_coherent {
        device.raw().flush_mapped_ranges(upload.raw(), &[0..size]);
    }
    device.raw().unmap_buffer(upload.raw());
    Ok(upload)
}
fn render_texture_initialization(texture: &Texture) -> bool {
    texture.format.is_depth_stencil_format() || texture.sample_count > 1 || texture.is_surface()
        || texture.usage & At1HalTextureUsage_RenderAttachment != 0
}

unsafe fn initialize_texture(
    device: &Arc<Device>,
    raw: &mut dyn hal::DynCommandEncoder,
    t: &Texture,
    mip: u32,
    layer: u32,
    aspects: hal::FormatAspects,
    old: wgt::TextureUses,
    uploads: &mut Vec<UploadBuffer>,
    views: &mut Vec<InitView>,
) -> Result<wgt::TextureUses, hal::DeviceError> {
    let depth = t.format.is_depth_stencil_format();
    let extent = wgt::Extent3d {
        width: (t.size.width >> mip).max(1),
        height: (t.size.height >> mip).max(1),
        depth_or_array_layers: 1,
    };
    if render_texture_initialization(t) {
        let usage = if depth {
            wgt::TextureUses::DEPTH_STENCIL_WRITE
        } else {
            wgt::TextureUses::COLOR_TARGET
        };
        raw.transition_textures(&[hal::TextureBarrier {
            texture: t.raw(),
            range: range(mip, layer),
            usage: hal::StateTransition {
                from: old,
                to: usage,
            },
        }]);
        let view = device.raw().create_texture_view(
            t.raw(),
            &hal::TextureViewDescriptor {
                label: Some("AT1 initial clear"),
                format: t.format,
                dimension: wgt::TextureViewDimension::D2,
                usage,
                range: range(mip, layer),
            },
        )?;
        let clear = hal::AttachmentOps::LOAD_CLEAR | hal::AttachmentOps::STORE;
        let preserve = hal::AttachmentOps::LOAD | hal::AttachmentOps::STORE;
        let color = if depth {
            None
        } else {
            Some(hal::ColorAttachment {
                target: hal::Attachment {
                    view: view.as_ref(),
                    usage,
                },
                depth_slice: None,
                resolve_target: None,
                ops: clear,
                clear_value: wgt::Color::TRANSPARENT,
            })
        };
        let colors = if depth { Vec::new() } else { vec![color] };
        let depth_attachment = depth.then(|| hal::DepthStencilAttachment {
            target: hal::Attachment {
                view: view.as_ref(),
                usage,
            },
            depth_ops: if aspects.contains(hal::FormatAspects::DEPTH) { clear } else { preserve },
            stencil_ops: if aspects.contains(hal::FormatAspects::STENCIL) { clear } else { preserve },
            clear_value: (0.0, 0),
        });
        raw.begin_render_pass(&hal::RenderPassDescriptor {
            label: Some("AT1 initialize image"),
            extent,
            sample_count: t.sample_count,
            color_attachments: &colors,
            depth_stencil_attachment: depth_attachment,
            multiview_mask: None,
            timestamp_writes: None,
            occlusion_query_set: None,
        })?;
        raw.end_render_pass();
        views.push(InitView {
            device: device.clone(),
            raw: Some(view),
        });
        Ok(usage)
    } else {
        let (block_w, block_h) = t.format.block_dimensions();
        let pitch = (extent.width.div_ceil(block_w) * t.format.block_copy_size(None).unwrap_or(4))
            .next_multiple_of(256);
        let rows = extent.height.div_ceil(block_h);
        let len = pitch as usize * rows as usize * extent.depth_or_array_layers as usize;
        let staging = zero_staging(device, len)?;
        raw.transition_buffers(&[hal::BufferBarrier {
            buffer: staging.raw(),
            usage: hal::StateTransition {
                from: wgt::BufferUses::MAP_WRITE,
                to: wgt::BufferUses::COPY_SRC,
            },
        }]);
        raw.transition_textures(&[hal::TextureBarrier {
            texture: t.raw(),
            range: range(mip, layer),
            usage: hal::StateTransition {
                from: old,
                to: wgt::TextureUses::COPY_DST,
            },
        }]);
        raw.copy_buffer_to_texture(
            staging.raw(),
            t.raw(),
            &[hal::BufferTextureCopy {
                buffer_layout: wgt::TexelCopyBufferLayout {
                    offset: 0,
                    bytes_per_row: Some(pitch),
                    rows_per_image: Some(rows),
                },
                texture_base: hal::TextureCopyBase {
                    mip_level: mip,
                    array_layer: layer,
                    origin: wgt::Origin3d::ZERO,
                    aspect: hal::FormatAspects::from(t.format),
                },
                size: hal::CopyExtent {
                    width: extent.width,
                    height: extent.height,
                    depth: extent.depth_or_array_layers,
                },
            }],
        );
        uploads.push(staging);
        Ok(wgt::TextureUses::COPY_DST)
    }
}

unsafe fn dependency_encoder<'a>(
    device: &Arc<Device>,
    state: &'a mut Option<EncoderState>,
) -> Result<&'a mut EncoderState, hal::DeviceError> {
    if state.is_none() {
        *state = Some(new_state(device, Some("AT1 queue dependencies"))?);
    }
    Ok(state.as_mut().unwrap())
}
unsafe fn preamble(
    device: &Arc<Device>,
    body: &Recorded,
) -> Result<Option<Recorded>, hal::DeviceError> {
    let mut state = None;
    let mut buffer_barriers = Vec::new();
    let mut texture_barriers = Vec::new();
    for upload in &body.prefix_uploads {
        let Some(size) = NonZeroU64::new(upload.bytes.unwrap()) else { continue };
        let b = &upload.destination;
        let previous = &mut *b.state.get();
        let raw = dependency_encoder(device, &mut state)?.raw.as_mut().unwrap();
        let copy_dst = wgt::BufferUses::COPY_DST;
        if buffer_hazard(device, previous.usage, copy_dst) {
            raw.transition_buffers(&[hal::BufferBarrier {
                buffer: b.raw(),
                usage: hal::StateTransition { from: previous.usage, to: copy_dst },
            }]);
        }
        if !previous.initialized && size.get() != b.allocation_size {
            raw.clear_buffer(b.raw(), 0..b.allocation_size);
            if buffer_hazard(device, copy_dst, copy_dst) {
                raw.transition_buffers(&[hal::BufferBarrier {
                    buffer: b.raw(),
                    usage: hal::StateTransition { from: copy_dst, to: copy_dst },
                }]);
            }
        }
        let source = upload.staging.buffer.raw();
        raw.transition_buffers(&[hal::BufferBarrier {
            buffer: source,
            usage: hal::StateTransition { from: wgt::BufferUses::MAP_WRITE, to: wgt::BufferUses::COPY_SRC },
        }]);
        raw.copy_buffer_to_buffer(source, b.raw(), &[hal::BufferCopy { src_offset: 0, dst_offset: 0, size }]);
        previous.usage = copy_dst;
        previous.initialized = true;
    }
    for use_ in body.buffers.values() {
        let b = &use_.buffer;
        // submit() holds this device's queue lock for the complete batch.
        let previous = &mut *b.state.get();
        let mut from = previous.usage;
        if !previous.initialized && !use_.first_initializes {
            let state = dependency_encoder(device, &mut state)?;
            let raw = state.raw.as_mut().unwrap();
            if buffer_hazard(device, from, wgt::BufferUses::COPY_DST) {
                raw.transition_buffers(&[hal::BufferBarrier {
                    buffer: b.raw(),
                    usage: hal::StateTransition {
                        from,
                        to: wgt::BufferUses::COPY_DST,
                    },
                }]);
            }
            raw.clear_buffer(b.raw(), 0..b.allocation_size);
            from = wgt::BufferUses::COPY_DST;
        }
        if buffer_hazard(device, from, use_.first) {
            buffer_barriers.push(hal::BufferBarrier {
                buffer: b.raw(),
                usage: hal::StateTransition { from, to: use_.first },
            });
        }
        previous.usage = use_.last;
        previous.initialized = true;
    }
    for use_ in body.textures.values() {
        let t = &use_.texture;
        let index = subresource(t, use_.mip, use_.layer);
        let states = &mut *t.states.get();
        let previous = &mut states[index];
        let mut from = previous.usage;
        let missing = use_.initialize_before - previous.initialized;
        if !missing.is_empty() {
            let state = dependency_encoder(device, &mut state)?;
            from = initialize_texture(
                device,
                state.raw.as_deref_mut().unwrap(),
                t,
                use_.mip,
                use_.layer,
                missing,
                from,
                &mut state.uploads,
                &mut state.init_views,
            )?;
        }
        if texture_hazard(device, from, use_.first) {
            texture_barriers.push(hal::TextureBarrier {
                texture: t.raw(),
                range: range(use_.mip, use_.layer),
                usage: hal::StateTransition { from, to: use_.first },
            });
        }
        previous.usage = use_.last;
        previous.initialized = (previous.initialized | use_.initialized_after) - use_.discarded_after;
    }
    if !buffer_barriers.is_empty() || !texture_barriers.is_empty() {
        // All first-use resources are distinct here. Initialization above is
        // ordered before publishing their states to the body command list.
        let raw = dependency_encoder(device, &mut state)?.raw.as_mut().unwrap();
        if !buffer_barriers.is_empty() {
            raw.transition_buffers(&buffer_barriers);
        }
        if !texture_barriers.is_empty() {
            raw.transition_textures(&texture_barriers);
        }
    }
    state.map(|state| state.finish()).transpose()
}

unsafe fn time_batch(device: &Device, state: &mut QueueState, lists: &mut Vec<Recorded>) -> bool {
    let Some(timing) = state.timing.as_mut().filter(|timing| timing.available()) else {
        return false;
    };
    if lists.is_empty() {
        return false;
    }
    let result = (|| {
        let (queries, first) = timing.next(device.raw())?;
        let mut begin = new_state(device, Some("AT1 queue timestamp begin"))?;
        let mut end = new_state(device, Some("AT1 queue timestamp end"))?;
        let begin_raw = begin.raw.as_mut().unwrap();
        begin_raw.reset_queries(queries, first..first + 2);
        begin_raw.write_timestamp(queries, first);
        end.raw.as_mut().unwrap().write_timestamp(queries, first + 1);
        let begin = begin.finish()?;
        let end = end.finish()?;
        lists.insert(0, begin);
        lists.push(end);
        Ok(())
    })();
    if let Err(error) = result {
        timing.fail(error);
        return false;
    }
    true
}

pub(crate) unsafe fn finish_timing(device: &Device) {
    let mut state = device.state.lock();
    if !device.lost.load(Ordering::Acquire) && state.completed >= state.last {
        if let Some(mut timing) = state.timing.take() {
            timing.report(device);
            timing.destroy(device.raw());
        }
    }
}

unsafe fn submit(
    device: &Arc<Device>,
    commands: &[At1HalCommandBuffer],
    mapping: Option<(Recorded, PendingMap)>,
) -> u64 {
    let mut queue = device.state.lock();
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    if mapping.as_ref().is_some_and(|(_, map)| {
        !matches!(*map.buffer.mapping.lock(), Mapping::Pending(generation) if generation == map.generation)
    }) {
        return 0;
    }
    let claims = (|| {
        let mut claims = Vec::with_capacity(commands.len());
        let mut present = Vec::new();
        for &command in commands {
            if command.is_null() {
                return Err("Null command buffer submitted");
            }
            let command = ref_handle::<CommandBuffer, _>(command);
            if !Arc::ptr_eq(&command.device, device) {
                return Err("Command buffer belongs to another device");
            }
            let claim = command.recorded.try_lock().ok_or("Repeated command buffer in one submission")?;
            let body = claim.as_ref().ok_or("Command buffer has already been submitted")?;
            if body.mapped_candidates.iter().any(|key| body.buffers[key].buffer.is_cpu_owned()) {
                return Err("Submission refers to a CPU-owned buffer");
            }
            for texture in &body.surfaces {
                if texture.surface_is_retired() {
                    return Err("Submission refers to a retired swapchain acquisition");
                }
                if !present.iter().any(|surface| Arc::ptr_eq(surface, texture)) {
                    present.push(texture.clone());
                }
            }
            claims.push(claim);
        }
        Ok((claims, present))
    })();
    let (claims, present) = match claims {
        Ok(claims) => claims,
        Err(reason) => {
            drop(queue);
            fail(device, reason);
            return 0;
        }
    };
    let pending = match queue.pending.take().map(|pending| pending.finish()).transpose() {
        Ok(pending) => pending,
        Err(error) => {
            queue.uploads.discard_pending();
            drop(queue);
            backend_error(device, error);
            return 0;
        }
    };
    let (map_body, pending_map) = match mapping {
        Some((body, map)) => (Some(body), Some(map)),
        None => (None, None),
    };
    let bodies = pending
        .into_iter()
        .chain(claims.into_iter().map(|mut claim| claim.take().unwrap()))
        .chain(map_body);
    let mut lists = Vec::new();
    for body in bodies {
        match preamble(device, &body) {
            Ok(Some(pre)) => lists.push(pre),
            Ok(None) => {}
            Err(error) => {
                drop(queue);
                backend_error(device, error);
                device.device_lost("Could not record queue dependencies");
                return 0;
            }
        }
        lists.push(body);
    }
    if !present.is_empty() {
        let epilogue = (|| {
            let mut epilogue = new_state(device, Some("AT1 present dependencies"))?;
            for texture in &present {
                let states = &mut *texture.states.get();
                let from = states[0].usage;
                if from != wgt::TextureUses::PRESENT {
                    epilogue
                        .raw
                        .as_mut()
                        .unwrap()
                        .transition_textures(&[hal::TextureBarrier {
                            texture: texture.raw(),
                            range: range(0, 0),
                            usage: hal::StateTransition {
                                from,
                                to: wgt::TextureUses::PRESENT,
                            },
                        }]);
                }
                states[0].usage = wgt::TextureUses::PRESENT;
            }
            epilogue.finish()
        })();
        match epilogue {
            Ok(list) => lists.push(list),
            Err(error) => {
                drop(queue);
                backend_error(device, error);
                device.device_lost("Could not record presentation transitions");
                return 0;
            }
        }
    }
    let timed = time_batch(device, &mut queue, &mut lists);
    let surfaces: Vec<_> = present.iter().map(|texture| texture.surface_raw().unwrap()).collect();
    let native: Vec<&dyn hal::DynCommandBuffer> = lists
        .iter()
        .map(|list| list.command.as_deref().unwrap())
        .collect();
    let index = queue.last + 1;
    queue.uploads.submit(device.raw(), index);
    // The fence is shared, but submission order and index publication remain
    // one queue-locked transaction: fence values must follow actual GPU order.
    if let Err(error) = device.queue.submit(&native, &surfaces, (device.fence(), index)) {
        if device.adapter.info.backend == wgt::Backend::Dx12 && error != hal::DeviceError::Lost {
            // DX12 executes command lists before signaling the fence. Establish a
            // retirement point even when the first signal did not succeed.
            match device.queue.submit(&[], &[], (device.fence(), index)) {
                Ok(()) => {
                    queue.last = index;
                    queue.inflight.push_back(Submission { index, lists });
                }
                Err(hal::DeviceError::Lost) => {}
                Err(_) => {
                    // A live queue without an observable fence may still hold
                    // these resources. They cannot be destroyed or reused.
                    std::mem::forget(lists);
                    std::mem::forget(std::mem::take(&mut queue.uploads));
                }
            }
        }
        drop(queue);
        backend_error(device, error);
        device.device_lost("HAL queue submission failed");
        return 0;
    }
    queue.last = index;
    if timed {
        queue.timing.as_mut().unwrap().record(index);
    }
    queue.inflight.push_back(Submission { index, lists });
    if let Some(mut map) = pending_map {
        map.index = index;
        queue.maps.push_back(map);
    }
    index
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSubmit(
    queue: At1HalQueue,
    count: usize,
    commands: *const At1HalCommandBuffer,
) -> u64 {
    submit(&clone_handle::<Device, _>(queue), slice(commands, count), None)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueGetTimestampPeriod(queue: At1HalQueue) -> f32 {
    ref_handle::<Device, _>(queue).queue.get_timestamp_period()
}

unsafe fn record_buffer_upload(
    queue: &mut QueueState,
    device: &Device,
    buffer: &Arc<Buffer>,
    offset: u64,
    bytes: &[u8],
) -> Result<(), hal::DeviceError> {
    let Some(size) = NonZeroU64::new(bytes.len() as u64) else {
        return Ok(());
    };
    let (state, page, source) = queue.stage(device, size.get(), 4)?;
    ptr::copy_nonoverlapping(
        bytes.as_ptr(),
        page.mapping.ptr.as_ptr().add(source as usize),
        bytes.len(),
    );
    state.use_buffer_overwrite(
        buffer,
        wgt::BufferUses::COPY_DST,
        offset == 0 && size.get() == buffer.allocation_size,
    );
    state.raw.as_mut().unwrap().copy_buffer_to_buffer(
        page.raw.as_ref(),
        buffer.raw(),
        &[hal::BufferCopy { src_offset: source, dst_offset: offset, size }],
    );
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteBuffer(
    q: At1HalQueue,
    b: At1HalBuffer,
    offset: u64,
    data: *const c_void,
    size: usize,
) {
    if size == 0 {
        return;
    }
    let device = ref_handle::<Device, _>(q);
    let buffer = clone_handle::<Buffer, _>(b);
    if !buffer_bounds(device, &buffer, offset, size as u64) {
        return;
    }
    let mut queue = device.state.lock();
    if buffer.is_cpu_owned() {
        drop(queue);
        fail(device, "Upload refers to a CPU-owned buffer");
        return;
    }
    let result = record_buffer_upload(&mut queue, device, &buffer, offset, slice(data.cast::<u8>(), size));
    drop(queue);
    if let Err(error) = result {
        backend_error(device, error);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteTexture(
    q: At1HalQueue,
    d: *const At1HalTexelCopyTextureInfo,
    data: *const c_void,
    data_size: usize,
    layout: *const At1HalTexelCopyBufferLayout,
    size: *const At1HalExtent3D,
) {
    let device = ref_handle::<Device, _>(q);
    let info = &*d;
    let layout = &*layout;
    let extent = *size;
    if extent.width == 0 || extent.height == 0 || extent.depthOrArrayLayers == 0 {
        return;
    }
    let texture = clone_handle::<Texture, _>(info.texture);
    if texture.is_surface() {
        fail(device, "Queue uploads require an owned texture");
        return;
    }
    let (block_w, block_h) = texture.format.block_dimensions();
    let row_bytes = extent.width.div_ceil(block_w)
        * texture
            .format
            .block_copy_size(Some(convert::aspect(info.aspect)))
            .unwrap_or(4);
    let rows = extent.height.div_ceil(block_h);
    let source_pitch = if layout.bytesPerRow == u32::MAX {
        row_bytes
    } else {
        layout.bytesPerRow
    };
    let source_rows = if layout.rowsPerImage == u32::MAX {
        rows
    } else {
        layout.rowsPerImage
    };
    let needed = layout.offset
        + (extent.depthOrArrayLayers - 1) as u64 * source_pitch as u64 * source_rows as u64
        + (rows - 1) as u64 * source_pitch as u64
        + row_bytes as u64;
    if source_pitch < row_bytes || source_rows < rows || needed > data_size as u64 {
        fail(device, "Texture upload data is too short for its layout");
        return;
    }
    let pitch = row_bytes.next_multiple_of(256);
    // DX12 placed footprints need a 512-byte offset for each array layer.
    let image_rows = if extent.depthOrArrayLayers > 1 && pitch % 512 != 0 {
        rows.next_multiple_of(2)
    } else {
        rows
    };
    let upload_bytes = u64::from(pitch) * u64::from(image_rows) * u64::from(extent.depthOrArrayLayers);
    let result = (|| {
        let mut queue = device.state.lock();
        let (state, page, offset) = queue.stage(device, upload_bytes, 512)?;
        let source = data.cast::<u8>().add(layout.offset as usize);
        let target = page.mapping.ptr.as_ptr().add(offset as usize);
        let layers = extent.depthOrArrayLayers as usize;
        if pitch == row_bytes && source_pitch == row_bytes && source_rows == image_rows
            && image_rows == rows
        {
            ptr::copy_nonoverlapping(source, target, upload_bytes as usize);
        } else {
            for z in 0..layers {
                for y in 0..rows as usize {
                    let from = (z * source_rows as usize + y) * source_pitch as usize;
                    let to = (z * image_rows as usize + y) * pitch as usize;
                    ptr::copy_nonoverlapping(source.add(from), target.add(to), row_bytes as usize);
                }
            }
        }
        let regions = buffer_texture_regions(
            &texture,
            info,
            &At1HalTexelCopyBufferLayout {
                offset,
                bytesPerRow: pitch,
                rowsPerImage: image_rows,
            },
            &extent,
        );
        state.use_texture_overwrite(
            &texture,
            copy_range(info, &extent),
            wgt::TextureUses::COPY_DST,
            full_texture_copy(&texture, info, &extent),
        );
        state.raw.as_mut().unwrap().copy_buffer_to_texture(
            page.raw.as_ref(),
            texture.raw(),
            &regions,
        );
        Ok(())
    })();
    if let Err(error) = result {
        backend_error(device, error);
    }
}

// This full-chain operation avoids reacquiring queue ownership and reserving
// a staging range for every mip. Validate before recording any queue work.
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueWriteRgba8MipChain(
    q: At1HalQueue,
    t: At1HalTexture,
    mip_count: u32,
    mips: *const At1HalRgba8MipData,
) -> At1HalBool {
    let device = ref_handle::<Device, _>(q);
    let texture = clone_handle::<Texture, _>(t);
    if texture.is_surface()
        || !std::ptr::eq(device, texture.device.as_ref())
        || texture.format != wgt::TextureFormat::Rgba8Unorm
        || texture.layers() != 1
        || texture.sample_count != 1
        || texture.usage & At1HalTextureUsage_CopyDst == 0
        || mip_count == 0
        || mip_count != texture.mip_count
        || mips.is_null()
    {
        fail(device, "Expected an owned, single-layer RGBA8 texture and its complete mip chain");
        return false as At1HalBool;
    }
    let inputs = slice(mips, mip_count as usize);
    let mut regions = Vec::with_capacity(inputs.len());
    let mut total: u64 = 0;
    for (mip, input) in inputs.iter().enumerate() {
        let width = (texture.size.width >> mip).max(1);
        let height = (texture.size.height >> mip).max(1);
        let words = u64::from(width) * u64::from(height);
        if input.pixels.is_null() || input.wordCount as u64 != words {
            fail(device, "Invalid RGBA8 mip span");
            return false as At1HalBool;
        }
        let pitch = (width * 4).next_multiple_of(256);
        let mip_offset = total.next_multiple_of(512);
        total = mip_offset + u64::from(pitch) * u64::from(height);
        regions.push(hal::BufferTextureCopy {
            buffer_layout: wgt::TexelCopyBufferLayout {
                offset: mip_offset,
                bytes_per_row: Some(pitch),
                rows_per_image: Some(height),
            },
            texture_base: hal::TextureCopyBase {
                mip_level: mip as u32,
                array_layer: 0,
                origin: wgt::Origin3d::ZERO,
                aspect: hal::FormatAspects::COLOR,
            },
            size: hal::CopyExtent { width, height, depth: 1 },
        });
    }
    let result = (|| {
        let mut queue = device.state.lock();
        let (state, page, offset) = queue.stage(device, total, 512)?;
        for (input, region) in inputs.iter().zip(&mut regions) {
            region.buffer_layout.offset += offset;
            let source = input.pixels.cast::<u8>();
            let target = page.mapping.ptr.as_ptr().add(region.buffer_layout.offset as usize);
            let row = region.size.width as usize * 4;
            let pitch = region.buffer_layout.bytes_per_row.unwrap() as usize;
            let height = region.size.height as usize;
            if row == pitch {
                ptr::copy_nonoverlapping(source, target, row * height);
            } else {
                for y in 0..height {
                    ptr::copy_nonoverlapping(source.add(y * row), target.add(y * pitch), row);
                }
            }
        }
        state.use_texture_overwrite(&texture, all_range(&texture), wgt::TextureUses::COPY_DST, true);
        state.raw.as_mut().unwrap().copy_buffer_to_texture(page.raw.as_ref(), texture.raw(), &regions);
        Ok(())
    })();
    match result {
        Ok(()) => true as At1HalBool,
        Err(error) => {
            backend_error(device, error);
            false as At1HalBool
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1HalQueueOnSubmittedWorkDone(
    q: At1HalQueue,
    info: At1HalQueueWorkDoneCallbackInfo,
) {
    let device = ref_handle::<Device, _>(q);
    let mut queue = device.state.lock();
    let index = queue.last;
    queue.callbacks.push_back(DoneCallback { index, info });
}
unsafe fn complete_map(device: &Device, pending: &PendingMap) -> bool {
    let mut state = pending.buffer.mapping.lock();
    if !matches!(*state, Mapping::Pending(generation) if generation == pending.generation) {
        return false;
    }
    match device.raw().map_buffer(
        pending.buffer.raw(),
        pending.offset..pending.offset + pending.size,
    ) {
        Ok(mapping) => {
            if pending.mode & At1HalMapMode_Read != 0 && !mapping.is_coherent {
                device.raw().invalidate_mapped_ranges(
                    pending.buffer.raw(),
                    &[pending.offset..pending.offset + pending.size],
                );
            }
            *state = Mapping::Ready {
                pointer: mapping.ptr.as_ptr() as usize,
                range: pending.offset..pending.offset + pending.size,
                mode: pending.mode,
                coherent: mapping.is_coherent,
            };
            true
        }
        Err(error) => {
            *state = Mapping::Unmapped;
            pending.buffer.set_cpu_owned(false);
            drop(state);
            backend_error(device, error);
            false
        }
    }
}
pub(crate) unsafe fn poll(device: &Device, wait: bool, target: Option<u64>) -> bool {
    if device.lost.load(Ordering::Acquire) {
        cancel_lost(device);
        return false;
    }
    if wait {
        let (target, completed) = {
            let queue = device.state.lock();
            (target.unwrap_or(queue.last).min(queue.last), queue.completed)
        };
        // Wait only for an already-published submission, without preventing
        // another thread from uploading, submitting, presenting or polling.
        if target > completed {
            match device.raw().wait(device.fence(), target, None) {
                Ok(true) => {}
                Ok(false) => return false,
                Err(error) => {
                    backend_error(device, error);
                    if device.lost.load(Ordering::Acquire) {
                        cancel_lost(device);
                    }
                    return false;
                }
            }
        }
    }
    let value = match device.raw().get_fence_value(device.fence()) {
        Ok(u64::MAX) if device.adapter.info.backend == wgt::Backend::Dx12 => {
            device.device_lost("DX12 fence reported device removal");
            cancel_lost(device);
            return false;
        }
        Ok(value) => value,
        Err(error) => {
            backend_error(device, error);
            if device.lost.load(Ordering::Acquire) {
                cancel_lost(device);
            }
            return false;
        }
    };
    let mut queue = device.state.lock();
    if device.lost.load(Ordering::Acquire) {
        drop(queue);
        cancel_lost(device);
        return false;
    }
    // Concurrent pollers can observe the fence in the opposite order from
    // taking this lock. Never move completion backwards or retire twice.
    queue.completed = queue.completed.max(value);
    let complete = queue.completed;
    let mut retired = Vec::new();
    while queue.inflight.front().is_some_and(|s| s.index <= complete) {
        retired.push(queue.inflight.pop_front().unwrap());
    }
    let mut callbacks = Vec::new();
    while queue.callbacks.front().is_some_and(|callback| callback.index <= complete) {
        callbacks.push(queue.callbacks.pop_front().unwrap());
    }
    let mut maps = Vec::new();
    while queue.maps.front().is_some_and(|map| map.index <= complete) {
        maps.push(queue.maps.pop_front().unwrap());
    }
    let empty = queue.completed >= queue.last;
    drop(queue);
    // Callbacks may release resources or submit additional work. Never invoke
    // user code under the queue lock, and only recycle lists after their fence.
    drop(retired);
    for pending in maps {
        let success = complete_map(device, &pending);
        if let Some(cb) = pending.info.callback {
            cb(
                if success {
                    At1HalMapAsyncStatus_Success
                } else {
                    At1HalMapAsyncStatus_Error
                },
                message_view(if success {
                    ""
                } else {
                    "Buffer mapping failed or was cancelled"
                }),
                pending.info.userdata1,
            );
        }
    }
    for done in callbacks {
        if let Some(cb) = done.info.callback {
            cb(
                At1HalQueueWorkDoneStatus_Success,
                message_view(""),
                done.info.userdata1,
            );
        }
    }
    empty
}
unsafe fn cancel_lost(device: &Device) {
    let (last, completed) = {
        let queue = device.state.lock();
        (queue.last, queue.completed)
    };
    // Submission refuses a lost device under the queue lock, so the captured
    // prefix cannot grow. A failed submission may still need a retirement wait.
    let can_retire = completed >= last
        || matches!(device.raw().wait(device.fence(), last, None),
            Ok(true) | Err(hal::DeviceError::Lost));
    let (callbacks, maps, pending, inflight) = {
        let mut queue = device.state.lock();
        let inflight = if can_retire {
            std::mem::take(&mut queue.inflight)
        } else {
            VecDeque::new()
        };
        (
            std::mem::take(&mut queue.callbacks),
            std::mem::take(&mut queue.maps),
            std::mem::take(&mut queue.pending),
            inflight,
        )
    };
    drop(pending);
    drop(inflight);
    for map in maps {
        cancel_map(&map.buffer, map.generation);
        if let Some(cb) = map.info.callback {
            cb(
                At1HalMapAsyncStatus_Error,
                message_view("Device lost before mapping completed"),
                map.info.userdata1,
            );
        }
    }
    for done in callbacks {
        if let Some(cb) = done.info.callback {
            cb(
                At1HalQueueWorkDoneStatus_Error,
                message_view("Device lost before queue completion"),
                done.info.userdata1,
            );
        }
    }
}
pub(crate) fn wait_idle(device: &Device) -> bool {
    unsafe {
        // Lifecycle barriers (surface replacement and shutdown) also cover
        // pending presents. HAL requires these queue operations to be ordered
        // with submit/present; ordinary indexed waits above never use this path.
        let result = {
            let _queue = device.state.lock();
            device.queue.wait_for_idle()
        };
        // Only the backend's Lost result proves outstanding work cannot run.
        // Our software lost flag can also mean an unexpected submission error.
        let native_lost = matches!(result, Err(hal::DeviceError::Lost));
        let idle_ok = result.is_ok();
        if let Err(error) = result {
            backend_error(device, error);
        }
        let retired = poll(device, false, None);
        native_lost || (idle_ok && retired)
    }
}
pub(crate) unsafe fn drain(device: &Arc<Device>) {
    if device.state.lock().pending.is_some() {
        let _ = submit(device, &[], None);
    }
    wait_idle(device);
}
pub(crate) unsafe fn cleanup_mapping(buffer: &Buffer) {
    let previous = std::mem::replace(&mut *buffer.mapping.lock(), Mapping::Unmapped);
    if let Mapping::Ready {
        range,
        mode,
        coherent,
        ..
    } = previous
    {
        if mode & At1HalMapMode_Write != 0 && !coherent {
            buffer
                .device
                .raw()
                .flush_mapped_ranges(buffer.raw(), &[range]);
        }
        buffer.device.raw().unmap_buffer(buffer.raw());
    }
}

fn cancel_map(buffer: &Buffer, generation: u64) {
    let mut mapping = buffer.mapping.lock();
    if matches!(*mapping, Mapping::Pending(current) if current == generation) {
        *mapping = Mapping::Unmapped;
        buffer.set_cpu_owned(false);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDevicePoll(
    device: At1HalDevice,
    wait: At1HalBool,
    index: *const At1HalSubmissionIndex,
) -> At1HalBool {
    poll(
        ref_handle::<Device, _>(device),
        wait != 0,
        index.as_ref().copied(),
    ) as At1HalBool
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetCompletedSubmissionIndex(
    device: At1HalDevice,
) -> At1HalSubmissionIndex {
    ref_handle::<Device, _>(device).state.lock().completed
}

#[no_mangle]
pub unsafe extern "C" fn at1HalBufferMapAsync(
    b: At1HalBuffer,
    mode: At1HalMapMode,
    offset: usize,
    size: usize,
    info: At1HalBufferMapCallbackInfo,
) {
    let buffer = clone_handle::<Buffer, _>(b);
    let queue = buffer.device.state.lock();
    let size = if size == usize::MAX {
        buffer.size.saturating_sub(offset as u64) as usize
    } else {
        size
    };
    let mut mapping = buffer.mapping.lock();
    let mode_allowed = (mode == At1HalMapMode_Read && buffer.usage & At1HalBufferUsage_MapRead != 0)
        || (mode == At1HalMapMode_Write && buffer.usage & At1HalBufferUsage_MapWrite != 0);
    if !mode_allowed
        || buffer.is_cpu_owned()
        || offset
            .checked_add(size)
            .is_none_or(|end| end as u64 > buffer.size)
        || offset % 8 != 0
        || size % 4 != 0
        || size == 0
    {
        drop(mapping);
        drop(queue);
        if let Some(cb) = info.callback {
            cb(
                At1HalMapAsyncStatus_Error,
                message_view("Invalid buffer map range or mapping state"),
                info.userdata1,
            );
        }
        return;
    }
    let generation = buffer.map_generation.fetch_add(1, Ordering::Relaxed);
    *mapping = Mapping::Pending(generation);
    buffer.set_cpu_owned(true);
    drop(mapping);
    drop(queue);
    // Mapping changes the actual HAL state, not just our book-keeping. Its
    // submission also initializes the entire allocation before a first partial
    // map, and orders pending queue uploads before exposing host memory.
    let device = buffer.device.clone();
    let mapping_commands = (|| -> Result<Recorded, hal::DeviceError> {
        let mut state = new_state(&device, Some("AT1 map visibility"))?;
        state.use_buffer(
            &buffer,
            if mode == At1HalMapMode_Read {
                wgt::BufferUses::MAP_READ
            } else {
                wgt::BufferUses::MAP_WRITE
            },
        );
        state.finish()
    })();
    let recorded = match mapping_commands {
        Ok(recorded) => recorded,
        Err(error) => {
            cancel_map(&buffer, generation);
            backend_error(&device, error);
            if let Some(cb) = info.callback {
                cb(
                    At1HalMapAsyncStatus_Error,
                    message_view("Cannot record mapping barrier"),
                    info.userdata1,
                );
            }
            return;
        }
    };
    let pending = PendingMap {
        index: 0,
        generation,
        buffer: buffer.clone(),
        offset: offset as u64,
        size: size as u64,
        mode,
        info,
    };
    let index = submit(&device, &[], Some((recorded, pending)));
    if index == 0 {
        cancel_map(&buffer, generation);
        if let Some(cb) = info.callback {
            cb(
                At1HalMapAsyncStatus_Error,
                message_view("Cannot submit mapping barrier"),
                info.userdata1,
            );
        }
        return;
    }
}
unsafe fn mapped_range(b: At1HalBuffer, offset: usize, size: usize, writable: bool) -> *mut c_void {
    let buffer = ref_handle::<Buffer, _>(b);
    let mut mapping = buffer.mapping.lock();
    let size = if size == usize::MAX {
        buffer.size.saturating_sub(offset as u64) as usize
    } else {
        size
    };
    match &mut *mapping {
        Mapping::Initial(bytes)
            if offset
                .checked_add(size)
                .is_some_and(|end| end <= bytes.len()) =>
        {
            bytes.as_mut_ptr().add(offset).cast()
        }
        Mapping::Ready { pointer, range, mode, .. }
            if (!writable || *mode == At1HalMapMode_Write)
                && offset as u64 >= range.start
                && offset
                    .checked_add(size)
                    .is_some_and(|end| end as u64 <= range.end) =>
        {
            (*pointer as *mut u8)
                .add(offset - range.start as usize)
                .cast()
        }
        _ => ptr::null_mut(),
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetMappedRange(
    b: At1HalBuffer,
    offset: usize,
    size: usize,
) -> *mut c_void {
    mapped_range(b, offset, size, true)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetConstMappedRange(
    b: At1HalBuffer,
    offset: usize,
    size: usize,
) -> *const c_void {
    mapped_range(b, offset, size, false)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferUnmap(b: At1HalBuffer) {
    let buffer = clone_handle::<Buffer, _>(b);
    let mut mapping = buffer.mapping.lock();
    let previous = std::mem::replace(&mut *mapping, Mapping::Unmapped);
    match previous {
        Mapping::Initial(data) => {
            drop(mapping);
            let mut queue = buffer.device.state.lock();
            let result = record_buffer_upload(&mut queue, &buffer.device, &buffer, 0, &data);
            buffer.set_cpu_owned(false);
            drop(queue);
            if let Err(error) = result {
                backend_error(&buffer.device, error);
            }
        }
        Mapping::Ready {
            range,
            mode,
            coherent,
            ..
        } => {
            if mode & At1HalMapMode_Write != 0 && !coherent {
                buffer
                    .device
                    .raw()
                    .flush_mapped_ranges(buffer.raw(), &[range]);
            }
            buffer.device.raw().unmap_buffer(buffer.raw());
            buffer.set_cpu_owned(false);
        }
        Mapping::Pending(_) => buffer.set_cpu_owned(false),
        Mapping::Unmapped => {}
    }
}
