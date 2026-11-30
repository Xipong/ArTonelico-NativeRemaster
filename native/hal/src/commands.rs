//! Direct command recording and the one queue's ownership boundary.
//!
//! An encoder owns one native command list. Its first-use transitions are
//! reconciled at submission, so recording order never stands in for queue
//! order. Everything referenced by a list stays alive through its fence.
use crate::ffi::*;
use crate::*;
use std::{
    collections::{HashMap, HashSet, VecDeque},
    ffi::c_void,
    num::NonZeroU64,
    ops::Range,
    ptr,
};

fn fail(device: &Device, message: impl std::fmt::Display) {
    device.report_error(WGPUErrorType_Validation, &message.to_string());
}
fn backend_error(device: &Device, error: hal::DeviceError) {
    match error {
        hal::DeviceError::OutOfMemory => {
            device.report_error(WGPUErrorType_OutOfMemory, "HAL allocation failed")
        }
        hal::DeviceError::Lost => device.device_lost("HAL device was lost"),
        hal::DeviceError::Unexpected => {
            device.report_error(WGPUErrorType_Internal, "Unexpected HAL driver failure");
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
    first_initializes: bool,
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

struct NativeList {
    encoder: Box<dyn hal::DynCommandEncoder>,
    command: Option<Box<dyn hal::DynCommandBuffer>>,
}
impl Drop for NativeList {
    fn drop(&mut self) {
        if let Some(command) = self.command.take() {
            unsafe {
                self.encoder.reset_all(vec![command]);
            }
        }
    }
}

struct Recorded {
    native: NativeList,
    buffers: HashMap<usize, BufferUse>,
    textures: HashMap<(usize, u32, u32), TextureUse>,
    keep: Vec<Keep>,
    uploads: Vec<UploadBuffer>,
    init_views: Vec<InitView>,
}

struct EncoderState {
    raw: Option<Box<dyn hal::DynCommandEncoder>>,
    buffers: HashMap<usize, BufferUse>,
    textures: HashMap<(usize, u32, u32), TextureUse>,
    keep: Vec<Keep>,
    uploads: Vec<UploadBuffer>,
    active: bool,
    failed: bool,
}
pub(crate) struct Encoder {
    device: Arc<Device>,
    state: Mutex<EncoderState>,
}
impl Drop for Encoder {
    fn drop(&mut self) {
        if let Some(raw) = self.state.get_mut().raw.as_mut() {
            unsafe {
                raw.discard_encoding();
            }
        }
    }
}
pub(crate) struct CommandBuffer {
    device: Arc<Device>,
    recorded: Mutex<Option<Recorded>>,
}

fn texture_layers(texture: &Texture) -> u32 {
    if texture.dimension == wgt::TextureDimension::D2 {
        texture.size.depth_or_array_layers
    } else {
        1
    }
}
fn subresource(texture: &Texture, mip: u32, layer: u32) -> usize {
    (mip * texture_layers(texture) + layer) as usize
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
        array_layer_count: Some(texture_layers(texture)),
    }
}
fn buffer_hazard(from: wgt::BufferUses, to: wgt::BufferUses) -> bool {
    from != to || from.intersects(wgt::BufferUses::EXCLUSIVE | wgt::BufferUses::QUERY_RESOLVE)
}
fn texture_hazard(from: wgt::TextureUses, to: wgt::TextureUses) -> bool {
    from != to || from.intersects(wgt::TextureUses::EXCLUSIVE)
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
        if buffer.destroyed.load(Ordering::Acquire) {
            self.failed = true;
            fail(&buffer.device, "Destroyed buffer used for encoding");
        }
        let key = Arc::as_ptr(buffer) as usize;
        if let Some(old) = self.buffers.get_mut(&key) {
            if buffer_hazard(old.last, usage) {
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
        if texture.destroyed.load(Ordering::Acquire) {
            self.failed = true;
            fail(&texture.device, "Destroyed texture used for encoding");
        }
        let mips = selected
            .mip_level_count
            .unwrap_or(texture.mip_count - selected.base_mip_level);
        let layers = selected
            .array_layer_count
            .unwrap_or(texture_layers(texture) - selected.base_array_layer);
        for mip in selected.base_mip_level..selected.base_mip_level + mips {
            for layer in selected.base_array_layer..selected.base_array_layer + layers {
                let key = (Arc::as_ptr(texture) as usize, mip, layer);
                if let Some(old) = self.textures.get_mut(&key) {
                    if texture_hazard(old.last, usage) {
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
                            first_initializes,
                        },
                    );
                }
            }
        }
    }
    unsafe fn use_group(&mut self, group: &Arc<BindGroup>) {
        for (buffer, usage) in &group.buffers {
            self.use_buffer(buffer, *usage);
        }
        for (view, usage) in &group.textures {
            self.use_texture(&view.texture, view.range, *usage);
        }
        self.keep.push(Keep::Group(group.clone()));
    }
    unsafe fn finish(mut self) -> Result<Recorded, hal::DeviceError> {
        let mut encoder = self.raw.take().unwrap();
        if self.failed {
            encoder.discard_encoding();
            return Err(hal::DeviceError::Unexpected);
        }
        let command = encoder.end_encoding()?;
        Ok(Recorded {
            native: NativeList {
                encoder,
                command: Some(command),
            },
            buffers: self.buffers,
            textures: self.textures,
            keep: self.keep,
            uploads: self.uploads,
            init_views: Vec::new(),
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
    let mut raw = device
        .raw()
        .create_command_encoder(&hal::CommandEncoderDescriptor {
            label,
            queue: device.queue.as_ref(),
        })?;
    raw.begin_encoding(label)?;
    Ok(EncoderState {
        raw: Some(raw),
        buffers: HashMap::new(),
        textures: HashMap::new(),
        keep: Vec::new(),
        uploads: Vec::new(),
        active: false,
        failed: false,
    })
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateCommandEncoder(
    device: WGPUDevice,
    desc: *const WGPUCommandEncoderDescriptor,
) -> WGPUCommandEncoder {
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
pub unsafe extern "C" fn wgpuCommandEncoderFinish(
    encoder: WGPUCommandEncoder,
    _: *const WGPUCommandBufferDescriptor,
) -> WGPUCommandBuffer {
    let encoder = ref_handle::<Encoder, _>(encoder);
    let mut locked = encoder.state.lock();
    if locked.active || locked.failed || locked.raw.is_none() {
        fail(
            &encoder.device,
            "Cannot finish an invalid, finished, or active-pass encoder",
        );
        return ptr::null_mut();
    }
    let state = EncoderState {
        raw: locked.raw.take(),
        buffers: std::mem::take(&mut locked.buffers),
        textures: std::mem::take(&mut locked.textures),
        keep: std::mem::take(&mut locked.keep),
        uploads: std::mem::take(&mut locked.uploads),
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
pub unsafe extern "C" fn wgpuCommandEncoderRelease(h: WGPUCommandEncoder) {
    release::<Encoder, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderAddRef(h: WGPUCommandEncoder) {
    add_ref::<Encoder, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandBufferRelease(h: WGPUCommandBuffer) {
    release::<CommandBuffer, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandBufferAddRef(h: WGPUCommandBuffer) {
    add_ref::<CommandBuffer, _>(h);
}

#[derive(Clone)]
struct BoundGroup {
    group: Arc<BindGroup>,
    offsets: Vec<u32>,
}
fn validate_groups(
    device: &Device,
    layout: &PipelineLayout,
    groups: &[Option<BoundGroup>],
) -> bool {
    for (index, expected) in layout.groups.iter().enumerate() {
        if expected.entries.is_empty() {
            continue;
        }
        let Some(Some(bound)) = groups.get(index) else {
            fail(device, "Pipeline bind group is missing");
            return false;
        };
        if !std::ptr::eq(device, bound.group.device.as_ref())
            || expected.entries != bound.group.layout.entries
        {
            fail(
                device,
                "Bind group does not match the pipeline layout/device",
            );
            return false;
        }
        if bound.offsets.len() != bound.group.dynamic.len() {
            fail(device, "Dynamic binding offset count mismatch");
            return false;
        }
        for (offset, (base, size, total, alignment)) in
            bound.offsets.iter().zip(&bound.group.dynamic)
        {
            if *offset as u64 % alignment != 0
                || base
                    .checked_add(*offset as u64)
                    .and_then(|start| start.checked_add(*size))
                    .is_none_or(|end| end > *total)
            {
                fail(
                    device,
                    "Dynamic binding offset is misaligned or out of bounds",
                );
                return false;
            }
        }
    }
    true
}
#[derive(Clone)]
struct Timestamps {
    set: Arc<QuerySet>,
    begin: Option<u32>,
    end: Option<u32>,
}
impl Timestamps {
    unsafe fn read(p: *const WGPUPassTimestampWrites) -> Option<Self> {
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
    pipeline: Option<Arc<ComputePipeline>>,
    groups: Vec<Option<BoundGroup>>,
    ended: bool,
}
pub(crate) struct ComputePass {
    encoder: Arc<Encoder>,
    state: Mutex<ComputeState>,
}

#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderBeginComputePass(
    encoder: WGPUCommandEncoder,
    desc: *const WGPUComputePassDescriptor,
) -> WGPUComputePassEncoder {
    let encoder = clone_handle::<Encoder, _>(encoder);
    let mut state = encoder.state.lock();
    if state.active || state.raw.is_none() {
        fail(&encoder.device, "Encoder already has an active pass");
        return ptr::null_mut();
    }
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
            timestamp_writes: timestamps.as_ref().map(Timestamps::descriptor),
        });
    state.active = true;
    drop(state);
    arc_handle(Arc::new(ComputePass {
        encoder,
        state: Mutex::new(ComputeState {
            pipeline: None,
            groups: Vec::new(),
            ended: false,
        }),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderSetPipeline(
    pass: WGPUComputePassEncoder,
    pipeline: WGPUComputePipeline,
) {
    ref_handle::<ComputePass, _>(pass).state.lock().pipeline =
        Some(clone_handle::<ComputePipeline, _>(pipeline));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderSetBindGroup(
    pass: WGPUComputePassEncoder,
    index: u32,
    group: WGPUBindGroup,
    count: usize,
    offsets: *const u32,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let mut state = pass.state.lock();
    if state.groups.len() <= index as usize {
        state.groups.resize(index as usize + 1, None);
    }
    state.groups[index as usize] = (!group.is_null()).then(|| BoundGroup {
        group: clone_handle::<BindGroup, _>(group),
        offsets: slice(offsets, count).to_vec(),
    });
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderDispatchWorkgroups(
    pass: WGPUComputePassEncoder,
    x: u32,
    y: u32,
    z: u32,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let state = pass.state.lock();
    let Some(pipeline) = &state.pipeline else {
        fail(&pass.encoder.device, "Compute dispatch has no pipeline");
        return;
    };
    if state.ended {
        fail(&pass.encoder.device, "Compute pass has ended");
        return;
    }
    if !validate_groups(&pass.encoder.device, &pipeline.layout, &state.groups) {
        return;
    }
    let limit = pass
        .encoder
        .device
        .limits
        .max_compute_workgroups_per_dimension;
    if x > limit || y > limit || z > limit {
        fail(
            &pass.encoder.device,
            "Compute dispatch dimensions exceed the device limits",
        );
        return;
    }
    let mut encoder = pass.encoder.state.lock();
    for group in state
        .groups
        .iter()
        .take(pipeline.layout.groups.len())
        .flatten()
    {
        encoder.use_group(&group.group);
    }
    let raw = encoder.raw.as_mut().unwrap();
    raw.set_compute_pipeline(pipeline.raw());
    for (index, group) in state
        .groups
        .iter()
        .take(pipeline.layout.groups.len())
        .enumerate()
    {
        if let Some(group) = group {
            raw.set_bind_group(
                pipeline.layout.raw(),
                index as u32,
                group.group.raw(),
                &group.offsets,
            );
        }
    }
    raw.dispatch([x, y, z]);
    encoder.keep.push(Keep::Compute(pipeline.clone()));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderEnd(pass: WGPUComputePassEncoder) {
    let pass = ref_handle::<ComputePass, _>(pass);
    let mut state = pass.state.lock();
    if !state.ended {
        let mut encoder = pass.encoder.state.lock();
        encoder.raw.as_mut().unwrap().end_compute_pass();
        encoder.active = false;
        state.ended = true;
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderRelease(h: WGPUComputePassEncoder) {
    release::<ComputePass, _>(h);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuComputePassEncoderInsertDebugMarker(
    pass: WGPUComputePassEncoder,
    label: WGPUStringView,
) {
    let pass = ref_handle::<ComputePass, _>(pass);
    pass.encoder
        .state
        .lock()
        .raw
        .as_mut()
        .unwrap()
        .insert_debug_marker(&str_view(label));
}

enum RenderOp {
    Pipeline(Arc<RenderPipeline>),
    Group(u32, Option<BoundGroup>),
    Vertex(u32, Arc<Buffer>, u64, u64),
    Index(Arc<Buffer>, u64, u64, wgt::IndexFormat),
    Viewport(hal::Rect<f32>, Range<f32>),
    Scissor(hal::Rect<u32>),
    Blend([f32; 4]),
    Stencil(u32),
    Draw(u32, u32, u32, u32),
    DrawIndexed(u32, u32, i32, u32, u32),
    Marker(String),
}
struct RenderColor {
    view: Arc<TextureView>,
    resolve: Option<Arc<TextureView>>,
    depth_slice: Option<u32>,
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
struct RenderState {
    label: Option<String>,
    colors: Vec<Option<RenderColor>>,
    depth: Option<RenderDepth>,
    timestamps: Option<Timestamps>,
    operations: Vec<RenderOp>,
    ended: bool,
}
pub(crate) struct RenderPass {
    encoder: Arc<Encoder>,
    state: Mutex<RenderState>,
}

fn attachment_ops(load: WGPULoadOp, store: WGPUStoreOp) -> hal::AttachmentOps {
    let load = if load == WGPULoadOp_Clear {
        hal::AttachmentOps::LOAD_CLEAR
    } else if load == WGPULoadOp_Load {
        hal::AttachmentOps::LOAD
    } else {
        hal::AttachmentOps::LOAD_DONT_CARE
    };
    load | if store == WGPUStoreOp_Store {
        hal::AttachmentOps::STORE
    } else {
        hal::AttachmentOps::STORE_DISCARD
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderBeginRenderPass(
    encoder: WGPUCommandEncoder,
    desc: *const WGPURenderPassDescriptor,
) -> WGPURenderPassEncoder {
    let encoder = clone_handle::<Encoder, _>(encoder);
    let Some(desc) = desc.as_ref() else {
        fail(&encoder.device, "Render pass descriptor is required");
        return ptr::null_mut();
    };
    let mut locked = encoder.state.lock();
    if locked.active || locked.raw.is_none() {
        fail(&encoder.device, "Encoder already has an active pass");
        return ptr::null_mut();
    }
    locked.active = true;
    drop(locked);
    let colors = slice(desc.colorAttachments, desc.colorAttachmentCount)
        .iter()
        .map(|a| {
            (!a.view.is_null()).then(|| RenderColor {
                view: clone_handle::<TextureView, _>(a.view),
                resolve: (!a.resolveTarget.is_null())
                    .then(|| clone_handle::<TextureView, _>(a.resolveTarget)),
                depth_slice: (a.depthSlice != u32::MAX).then_some(a.depthSlice),
                ops: attachment_ops(a.loadOp, a.storeOp),
                clear: wgt::Color {
                    r: a.clearValue.r,
                    g: a.clearValue.g,
                    b: a.clearValue.b,
                    a: a.clearValue.a,
                },
            })
        })
        .collect();
    let depth = desc.depthStencilAttachment.as_ref().map(|a| {
        let view = clone_handle::<TextureView, _>(a.view);
        let read_only = (!view.format.has_depth_aspect() || a.depthReadOnly != 0)
            && (!view.format.has_stencil_aspect() || a.stencilReadOnly != 0);
        RenderDepth {
            view,
            depth_ops: if a.depthReadOnly != 0 {
                hal::AttachmentOps::LOAD | hal::AttachmentOps::STORE
            } else {
                attachment_ops(a.depthLoadOp, a.depthStoreOp)
            },
            stencil_ops: if a.stencilReadOnly != 0 {
                hal::AttachmentOps::LOAD | hal::AttachmentOps::STORE
            } else {
                attachment_ops(a.stencilLoadOp, a.stencilStoreOp)
            },
            clear: (a.depthClearValue, a.stencilClearValue),
            read_only,
        }
    });
    arc_handle(Arc::new(RenderPass {
        encoder,
        state: Mutex::new(RenderState {
            label: label_view(desc.label),
            colors,
            depth,
            timestamps: Timestamps::read(desc.timestampWrites),
            operations: Vec::new(),
            ended: false,
        }),
    }))
}
fn render_op(pass: &RenderPass, op: RenderOp) {
    let mut state = pass.state.lock();
    if state.ended {
        fail(&pass.encoder.device, "Render pass has ended");
    } else {
        state.operations.push(op);
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetPipeline(
    h: WGPURenderPassEncoder,
    p: WGPURenderPipeline,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Pipeline(clone_handle::<RenderPipeline, _>(p)),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetBindGroup(
    h: WGPURenderPassEncoder,
    index: u32,
    group: WGPUBindGroup,
    count: usize,
    offsets: *const u32,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Group(
            index,
            (!group.is_null()).then(|| BoundGroup {
                group: clone_handle::<BindGroup, _>(group),
                offsets: slice(offsets, count).to_vec(),
            }),
        ),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetVertexBuffer(
    h: WGPURenderPassEncoder,
    index: u32,
    b: WGPUBuffer,
    offset: u64,
    size: u64,
) {
    if !b.is_null() {
        render_op(
            ref_handle::<RenderPass, _>(h),
            RenderOp::Vertex(index, clone_handle::<Buffer, _>(b), offset, size),
        );
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetIndexBuffer(
    h: WGPURenderPassEncoder,
    b: WGPUBuffer,
    format: WGPUIndexFormat,
    offset: u64,
    size: u64,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Index(
            clone_handle::<Buffer, _>(b),
            offset,
            size,
            if format == WGPUIndexFormat_Uint16 {
                wgt::IndexFormat::Uint16
            } else {
                wgt::IndexFormat::Uint32
            },
        ),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetViewport(
    h: WGPURenderPassEncoder,
    x: f32,
    y: f32,
    w: f32,
    z: f32,
    min: f32,
    max: f32,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Viewport(hal::Rect { x, y, w, h: z }, min..max),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetScissorRect(
    h: WGPURenderPassEncoder,
    x: u32,
    y: u32,
    w: u32,
    z: u32,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Scissor(hal::Rect { x, y, w, h: z }),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetBlendConstant(
    h: WGPURenderPassEncoder,
    c: *const WGPUColor,
) {
    let c = &*c;
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Blend([c.r as f32, c.g as f32, c.b as f32, c.a as f32]),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderSetStencilReference(
    h: WGPURenderPassEncoder,
    v: u32,
) {
    render_op(ref_handle::<RenderPass, _>(h), RenderOp::Stencil(v));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderDraw(
    h: WGPURenderPassEncoder,
    vertices: u32,
    instances: u32,
    first_vertex: u32,
    first_instance: u32,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Draw(first_vertex, vertices, first_instance, instances),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderDrawIndexed(
    h: WGPURenderPassEncoder,
    indices: u32,
    instances: u32,
    first_index: u32,
    base_vertex: i32,
    first_instance: u32,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::DrawIndexed(first_index, indices, base_vertex, first_instance, instances),
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderInsertDebugMarker(
    h: WGPURenderPassEncoder,
    label: WGPUStringView,
) {
    render_op(
        ref_handle::<RenderPass, _>(h),
        RenderOp::Marker(str_view(label)),
    );
}

unsafe fn encode_render(pass: &RenderPass, state: &mut RenderState) {
    let mut encoder = pass.encoder.state.lock();
    let mut buffers: HashMap<usize, (Arc<Buffer>, wgt::BufferUses)> = HashMap::new();
    let mut textures: HashMap<(usize, u32, u32), (Arc<Texture>, wgt::TextureUses)> = HashMap::new();
    let add_texture =
        |textures: &mut HashMap<(usize, u32, u32), (Arc<Texture>, wgt::TextureUses)>,
         view: &Arc<TextureView>,
         usage: wgt::TextureUses| {
            let r = view.range;
            for mip in r.base_mip_level
                ..r.base_mip_level
                    + r.mip_level_count
                        .unwrap_or(view.texture.mip_count - r.base_mip_level)
            {
                for layer in r.base_array_layer
                    ..r.base_array_layer
                        + r.array_layer_count
                            .unwrap_or(texture_layers(&view.texture) - r.base_array_layer)
                {
                    textures
                        .entry((Arc::as_ptr(&view.texture) as usize, mip, layer))
                        .and_modify(|x| x.1 |= usage)
                        .or_insert((view.texture.clone(), usage));
                }
            }
        };
    let mut extent = wgt::Extent3d {
        width: u32::MAX,
        height: u32::MAX,
        depth_or_array_layers: 1,
    };
    let mut sample_count = 1;
    for color in state.colors.iter().flatten() {
        add_texture(&mut textures, &color.view, wgt::TextureUses::COLOR_TARGET);
        let mip = color.view.range.base_mip_level;
        extent.width = extent
            .width
            .min((color.view.texture.size.width >> mip).max(1));
        extent.height = extent
            .height
            .min((color.view.texture.size.height >> mip).max(1));
        sample_count = color.view.texture.sample_count;
        encoder.keep.push(Keep::View(color.view.clone()));
        if let Some(resolve) = &color.resolve {
            add_texture(&mut textures, resolve, wgt::TextureUses::COLOR_TARGET);
            encoder.keep.push(Keep::View(resolve.clone()));
        }
    }
    if let Some(depth) = &state.depth {
        add_texture(
            &mut textures,
            &depth.view,
            if depth.read_only {
                wgt::TextureUses::DEPTH_STENCIL_READ
            } else {
                wgt::TextureUses::DEPTH_STENCIL_WRITE
            },
        );
        let mip = depth.view.range.base_mip_level;
        extent.width = extent
            .width
            .min((depth.view.texture.size.width >> mip).max(1));
        extent.height = extent
            .height
            .min((depth.view.texture.size.height >> mip).max(1));
        sample_count = depth.view.texture.sample_count;
        encoder.keep.push(Keep::View(depth.view.clone()));
    }
    let mut initialized_attachments = HashSet::new();
    let mut mark_attachment = |view: &Arc<TextureView>, overwrites: bool| {
        let mip = view.range.base_mip_level;
        if overwrites
            && view.range.mip_level_count == Some(1)
            && view.range.array_layer_count == Some(1)
            && view.texture.dimension != wgt::TextureDimension::D3
            && extent.width == (view.texture.size.width >> mip).max(1)
            && extent.height == (view.texture.size.height >> mip).max(1)
        {
            initialized_attachments.insert((
                Arc::as_ptr(&view.texture) as usize,
                mip,
                view.range.base_array_layer,
            ));
        }
    };
    for color in state.colors.iter().flatten() {
        mark_attachment(
            &color.view,
            color.ops.contains(hal::AttachmentOps::LOAD_CLEAR),
        );
        if let Some(resolve) = &color.resolve {
            mark_attachment(resolve, true);
        }
    }
    if let Some(depth) = &state.depth {
        mark_attachment(
            &depth.view,
            (!depth.view.format.has_depth_aspect()
                || depth.depth_ops.contains(hal::AttachmentOps::LOAD_CLEAR))
                && (!depth.view.format.has_stencil_aspect()
                    || depth.stencil_ops.contains(hal::AttachmentOps::LOAD_CLEAR)),
        );
    }
    let mut groups: Vec<Option<BoundGroup>> = Vec::new();
    let mut active_pipeline: Option<&Arc<RenderPipeline>> = None;
    let mut vertices: HashMap<u32, Arc<Buffer>> = HashMap::new();
    let mut index_buffer: Option<Arc<Buffer>> = None;
    for op in &state.operations {
        match op {
            RenderOp::Pipeline(p) => active_pipeline = Some(p),
            RenderOp::Group(i, g) => {
                if groups.len() <= *i as usize {
                    groups.resize(*i as usize + 1, None);
                }
                groups[*i as usize] = g.clone();
            }
            RenderOp::Vertex(i, b, _, _) => {
                vertices.insert(*i, b.clone());
            }
            RenderOp::Index(b, _, _, _) => {
                index_buffer = Some(b.clone());
            }
            RenderOp::Draw(..) | RenderOp::DrawIndexed(..) => {
                let Some(p) = active_pipeline else {
                    encoder.failed = true;
                    fail(&pass.encoder.device, "Render draw has no pipeline");
                    return;
                };
                if !validate_groups(&pass.encoder.device, &p.layout, &groups) {
                    encoder.failed = true;
                    return;
                }
                for g in groups.iter().take(p.layout.groups.len()).flatten() {
                    for (b, u) in &g.group.buffers {
                        buffers
                            .entry(Arc::as_ptr(b) as usize)
                            .and_modify(|x| x.1 |= *u)
                            .or_insert((b.clone(), *u));
                    }
                    for (v, u) in &g.group.textures {
                        add_texture(&mut textures, v, *u);
                    }
                }
                for b in vertices.values() {
                    buffers
                        .entry(Arc::as_ptr(b) as usize)
                        .and_modify(|x| x.1 |= wgt::BufferUses::VERTEX)
                        .or_insert((b.clone(), wgt::BufferUses::VERTEX));
                }
                if matches!(op, RenderOp::DrawIndexed(..)) {
                    if let Some(b) = &index_buffer {
                        buffers
                            .entry(Arc::as_ptr(b) as usize)
                            .and_modify(|x| x.1 |= wgt::BufferUses::INDEX)
                            .or_insert((b.clone(), wgt::BufferUses::INDEX));
                    }
                }
            }
            _ => {}
        }
    }
    for (b, u) in buffers.values() {
        encoder.use_buffer(b, *u);
    }
    for (key @ (_, mip, layer), (t, u)) in &textures {
        encoder.use_texture_overwrite(
            t,
            range(*mip, *layer),
            *u,
            initialized_attachments.contains(key),
        );
    }
    if let Some(t) = &state.timestamps {
        t.prepare(&mut encoder);
    }
    let colors: Vec<Option<hal::ColorAttachment<dyn hal::DynTextureView>>> = state
        .colors
        .iter()
        .map(|a| {
            a.as_ref().map(|a| hal::ColorAttachment {
                target: hal::Attachment {
                    view: a.view.raw(),
                    usage: wgt::TextureUses::COLOR_TARGET,
                },
                depth_slice: a.depth_slice,
                resolve_target: a.resolve.as_ref().map(|v| hal::Attachment {
                    view: v.raw(),
                    usage: wgt::TextureUses::COLOR_TARGET,
                }),
                ops: a.ops,
                clear_value: a.clear,
            })
        })
        .collect();
    let depth = state.depth.as_ref().map(|a| hal::DepthStencilAttachment {
        target: hal::Attachment {
            view: a.view.raw(),
            usage: if a.read_only {
                wgt::TextureUses::DEPTH_STENCIL_READ
            } else {
                wgt::TextureUses::DEPTH_STENCIL_WRITE
            },
        },
        depth_ops: a.depth_ops,
        stencil_ops: a.stencil_ops,
        clear_value: a.clear,
    });
    let desc = hal::RenderPassDescriptor {
        label: state.label.as_deref(),
        extent,
        sample_count,
        color_attachments: &colors,
        depth_stencil_attachment: depth,
        multiview_mask: None,
        timestamp_writes: state.timestamps.as_ref().map(Timestamps::descriptor),
        occlusion_query_set: None,
    };
    if let Err(error) = encoder.raw.as_mut().unwrap().begin_render_pass(&desc) {
        encoder.failed = true;
        backend_error(&pass.encoder.device, error);
        return;
    }
    encoder.raw.as_mut().unwrap().set_viewport(
        &hal::Rect {
            x: 0.0,
            y: 0.0,
            w: extent.width as f32,
            h: extent.height as f32,
        },
        0.0..1.0,
    );
    encoder.raw.as_mut().unwrap().set_scissor_rect(&hal::Rect {
        x: 0,
        y: 0,
        w: extent.width,
        h: extent.height,
    });
    encoder.raw.as_mut().unwrap().set_blend_constants(&[0.0; 4]);
    encoder.raw.as_mut().unwrap().set_stencil_reference(0);
    let mut pipeline: Option<Arc<RenderPipeline>> = None;
    groups.clear();
    for op in &state.operations {
        match op {
            RenderOp::Pipeline(p) => {
                encoder.raw.as_mut().unwrap().set_render_pipeline(p.raw());
                pipeline = Some(p.clone());
                encoder.keep.push(Keep::Render(p.clone()));
            }
            RenderOp::Group(i, g) => {
                if groups.len() <= *i as usize {
                    groups.resize(*i as usize + 1, None);
                }
                groups[*i as usize] = g.clone();
                if let Some(g) = g {
                    encoder.keep.push(Keep::Group(g.group.clone()));
                }
            }
            RenderOp::Vertex(i, b, o, s) => encoder.raw.as_mut().unwrap().set_vertex_buffer(
                *i,
                hal::BufferBinding::new_unchecked(
                    b.raw(),
                    *o,
                    NonZeroU64::new(if *s == u64::MAX { b.size - *o } else { *s }),
                ),
            ),
            RenderOp::Index(b, o, s, f) => encoder.raw.as_mut().unwrap().set_index_buffer(
                hal::BufferBinding::new_unchecked(
                    b.raw(),
                    *o,
                    NonZeroU64::new(if *s == u64::MAX { b.size - *o } else { *s }),
                ),
                *f,
            ),
            RenderOp::Viewport(r, d) => encoder.raw.as_mut().unwrap().set_viewport(r, d.clone()),
            RenderOp::Scissor(r) => encoder.raw.as_mut().unwrap().set_scissor_rect(r),
            RenderOp::Blend(c) => encoder.raw.as_mut().unwrap().set_blend_constants(c),
            RenderOp::Stencil(v) => encoder.raw.as_mut().unwrap().set_stencil_reference(*v),
            RenderOp::Marker(s) => encoder.raw.as_mut().unwrap().insert_debug_marker(s),
            RenderOp::Draw(..) | RenderOp::DrawIndexed(..) => {
                let Some(p) = &pipeline else {
                    encoder.failed = true;
                    fail(&pass.encoder.device, "Render draw has no pipeline");
                    continue;
                };
                for (i, g) in groups.iter().take(p.layout.groups.len()).enumerate() {
                    if let Some(g) = g {
                        encoder.raw.as_mut().unwrap().set_bind_group(
                            p.layout.raw(),
                            i as u32,
                            g.group.raw(),
                            &g.offsets,
                        );
                    }
                }
                match op {
                    RenderOp::Draw(a, b, c, d) => {
                        encoder.raw.as_mut().unwrap().draw(*a, *b, *c, *d)
                    }
                    RenderOp::DrawIndexed(a, b, c, d, e) => encoder
                        .raw
                        .as_mut()
                        .unwrap()
                        .draw_indexed(*a, *b, *c, *d, *e),
                    _ => unreachable!(),
                }
            }
        }
    }
    encoder.raw.as_mut().unwrap().end_render_pass();
    encoder.active = false;
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderEnd(pass: WGPURenderPassEncoder) {
    let pass = ref_handle::<RenderPass, _>(pass);
    let mut state = pass.state.lock();
    if !state.ended {
        encode_render(pass, &mut state);
        state.ended = true;
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPassEncoderRelease(h: WGPURenderPassEncoder) {
    release::<RenderPass, _>(h);
}

fn buffer_bounds(device: &Device, buffer: &Buffer, offset: u64, size: u64) -> bool {
    if buffer.destroyed.load(Ordering::Acquire) {
        fail(device, "Destroyed buffer used for a transfer");
        false
    } else if offset.checked_add(size).is_none_or(|end| end > buffer.size)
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
pub unsafe extern "C" fn wgpuCommandEncoderClearBuffer(
    h: WGPUCommandEncoder,
    b: WGPUBuffer,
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
    let mut state = encoder.state.lock();
    state.use_buffer_overwrite(
        &buffer,
        wgt::BufferUses::COPY_DST,
        offset == 0 && size == buffer.allocation_size,
    );
    state
        .raw
        .as_mut()
        .unwrap()
        .clear_buffer(buffer.raw(), offset..offset + size);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderCopyBufferToBuffer(
    h: WGPUCommandEncoder,
    s: WGPUBuffer,
    so: u64,
    d: WGPUBuffer,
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
    let mut state = encoder.state.lock();
    state.use_buffer(&source, wgt::BufferUses::COPY_SRC);
    state.use_buffer_overwrite(
        &dest,
        wgt::BufferUses::COPY_DST,
        do_ == 0 && size == dest.allocation_size,
    );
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
    texture: &Texture,
    info: &WGPUTexelCopyTextureInfo,
    size: &WGPUExtent3D,
) -> wgt::ImageSubresourceRange {
    let mut r = range(
        info.mipLevel,
        if texture.dimension == wgt::TextureDimension::D2 {
            info.origin.z
        } else {
            0
        },
    );
    r.array_layer_count = Some(if texture.dimension == wgt::TextureDimension::D2 {
        size.depthOrArrayLayers
    } else {
        1
    });
    r
}
fn copy_base(
    texture: &Texture,
    info: &WGPUTexelCopyTextureInfo,
    layer: u32,
) -> hal::TextureCopyBase {
    hal::TextureCopyBase {
        mip_level: info.mipLevel,
        array_layer: if texture.dimension == wgt::TextureDimension::D2 {
            info.origin.z + layer
        } else {
            0
        },
        origin: wgt::Origin3d {
            x: info.origin.x,
            y: info.origin.y,
            z: if texture.dimension == wgt::TextureDimension::D3 {
                info.origin.z
            } else {
                0
            },
        },
        aspect: hal::FormatAspects::new(texture.format, convert::aspect(info.aspect)),
    }
}
fn copy_extent(texture: &Texture, size: &WGPUExtent3D) -> hal::CopyExtent {
    hal::CopyExtent {
        width: size.width,
        height: size.height,
        depth: if texture.dimension == wgt::TextureDimension::D3 {
            size.depthOrArrayLayers
        } else {
            1
        },
    }
}
fn full_texture_copy(
    texture: &Texture,
    info: &WGPUTexelCopyTextureInfo,
    size: &WGPUExtent3D,
) -> bool {
    info.origin.x == 0
        && info.origin.y == 0
        && size.width == (texture.size.width >> info.mipLevel).max(1)
        && size.height == (texture.size.height >> info.mipLevel).max(1)
        && (texture.dimension != wgt::TextureDimension::D3
            || (info.origin.z == 0
                && size.depthOrArrayLayers
                    == (texture.size.depth_or_array_layers >> info.mipLevel).max(1)))
        && hal::FormatAspects::new(texture.format, convert::aspect(info.aspect))
            == hal::FormatAspects::from(texture.format)
}
fn buffer_texture_regions(
    texture: &Texture,
    info: &WGPUTexelCopyTextureInfo,
    layout: &WGPUTexelCopyBufferLayout,
    size: &WGPUExtent3D,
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
    let layers = if texture.dimension == wgt::TextureDimension::D2 {
        size.depthOrArrayLayers
    } else {
        1
    };
    (0..layers)
        .map(|layer| hal::BufferTextureCopy {
            buffer_layout: wgt::TexelCopyBufferLayout {
                offset: layout.offset + layer as u64 * pitch as u64 * rows as u64,
                bytes_per_row: Some(pitch),
                rows_per_image: Some(rows),
            },
            texture_base: copy_base(texture, info, layer),
            size: copy_extent(texture, size),
        })
        .collect()
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderCopyBufferToTexture(
    h: WGPUCommandEncoder,
    s: *const WGPUTexelCopyBufferInfo,
    d: *const WGPUTexelCopyTextureInfo,
    size: *const WGPUExtent3D,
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
    let mut state = encoder.state.lock();
    state.use_buffer(&buffer, wgt::BufferUses::COPY_SRC);
    state.use_texture_overwrite(
        &texture,
        copy_range(&texture, dest, size),
        wgt::TextureUses::COPY_DST,
        full_texture_copy(&texture, dest, size),
    );
    state
        .raw
        .as_mut()
        .unwrap()
        .copy_buffer_to_texture(buffer.raw(), texture.raw(), &regions);
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderCopyTextureToBuffer(
    h: WGPUCommandEncoder,
    s: *const WGPUTexelCopyTextureInfo,
    d: *const WGPUTexelCopyBufferInfo,
    size: *const WGPUExtent3D,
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
    let mut state = encoder.state.lock();
    state.use_texture(
        &texture,
        copy_range(&texture, source, size),
        wgt::TextureUses::COPY_SRC,
    );
    state.use_buffer(&buffer, wgt::BufferUses::COPY_DST);
    state.raw.as_mut().unwrap().copy_texture_to_buffer(
        texture.raw(),
        wgt::TextureUses::COPY_SRC,
        buffer.raw(),
        &regions,
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderCopyTextureToTexture(
    h: WGPUCommandEncoder,
    s: *const WGPUTexelCopyTextureInfo,
    d: *const WGPUTexelCopyTextureInfo,
    size: *const WGPUExtent3D,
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
    let layers = if source_texture.dimension == wgt::TextureDimension::D2 {
        size.depthOrArrayLayers
    } else {
        1
    };
    let regions: Vec<_> = (0..layers)
        .map(|layer| hal::TextureCopy {
            src_base: copy_base(&source_texture, source, layer),
            dst_base: copy_base(&dest_texture, dest, layer),
            size: copy_extent(&source_texture, size),
        })
        .collect();
    let mut state = encoder.state.lock();
    state.use_texture(
        &source_texture,
        copy_range(&source_texture, source, size),
        wgt::TextureUses::COPY_SRC,
    );
    state.use_texture_overwrite(
        &dest_texture,
        copy_range(&dest_texture, dest, size),
        wgt::TextureUses::COPY_DST,
        full_texture_copy(&dest_texture, dest, size),
    );
    state.raw.as_mut().unwrap().copy_texture_to_texture(
        source_texture.raw(),
        wgt::TextureUses::COPY_SRC,
        dest_texture.raw(),
        &regions,
    );
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderWriteTimestamp(
    h: WGPUCommandEncoder,
    q: WGPUQuerySet,
    index: u32,
) {
    let encoder = ref_handle::<Encoder, _>(h);
    let set = clone_handle::<QuerySet, _>(q);
    let mut state = encoder.state.lock();
    if state.active
        || state.raw.is_none()
        || !Arc::ptr_eq(&encoder.device, &set.device)
        || !matches!(&set.ty, wgt::QueryType::Timestamp)
        || index >= set.count
        || !encoder.device.features.contains(wgt::Features::TIMESTAMP_QUERY_INSIDE_ENCODERS)
    {
        state.failed = true;
        fail(&encoder.device, "Invalid timestamp query in command encoder");
        return;
    }
    let raw = state.raw.as_mut().unwrap();
    raw.reset_queries(set.raw(), index..index + 1);
    raw.write_timestamp(set.raw(), index);
    state.keep.push(Keep::Query(set));
}

#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderResolveQuerySet(
    h: WGPUCommandEncoder,
    q: WGPUQuerySet,
    first: u32,
    count: u32,
    b: WGPUBuffer,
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
    let mut state = encoder.state.lock();
    state.use_buffer(&buffer, wgt::BufferUses::QUERY_RESOLVE);
    state.raw.as_mut().unwrap().copy_query_results(
        set.raw(),
        first..first + count,
        buffer.raw(),
        offset,
        NonZeroU64::new(8).unwrap(),
    );
    state.keep.push(Keep::Query(set));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuCommandEncoderInsertDebugMarker(
    h: WGPUCommandEncoder,
    label: WGPUStringView,
) {
    ref_handle::<Encoder, _>(h)
        .state
        .lock()
        .raw
        .as_mut()
        .unwrap()
        .insert_debug_marker(&str_view(label));
}

/// Mapping at creation is a CPU snapshot, uploaded on unmap. Ordinary mapped
/// readbacks use the HAL allocation after its exact queue prefix completes.
pub(crate) enum Mapping {
    Unmapped,
    Initial(Vec<u8>),
    Pending,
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

enum Upload {
    Buffer {
        buffer: Arc<Buffer>,
        offset: u64,
        source_offset: u64,
        size: u64,
    },
    Texture {
        texture: Arc<Texture>,
        mip: u32,
        origin: WGPUOrigin3D,
        aspect: u32,
        extent: WGPUExtent3D,
        source_offset: u64,
        layer_stride: u64,
        pitch: u32,
        rows: u32,
    },
}
struct DoneCallback {
    index: u64,
    info: WGPUQueueWorkDoneCallbackInfo,
}
struct PendingMap {
    index: u64,
    buffer: Arc<Buffer>,
    offset: u64,
    size: u64,
    mode: u64,
    info: WGPUBufferMapCallbackInfo,
}
struct Submission {
    index: u64,
    lists: Vec<Recorded>,
}
pub(crate) struct QueueState {
    fence: Option<Box<dyn hal::DynFence>>,
    pub last: u64,
    pub completed: u64,
    pending: Vec<Upload>,
    upload_bytes: Vec<u8>,
    inflight: VecDeque<Submission>,
    callbacks: Vec<DoneCallback>,
    maps: Vec<PendingMap>,
}
unsafe impl Send for QueueState {}
impl QueueState {
    pub fn new(fence: Box<dyn hal::DynFence>) -> Self {
        Self {
            fence: Some(fence),
            last: 0,
            completed: 0,
            pending: Vec::new(),
            upload_bytes: Vec::new(),
            inflight: VecDeque::new(),
            callbacks: Vec::new(),
            maps: Vec::new(),
        }
    }
    fn write_buffer(&mut self, buffer: Arc<Buffer>, offset: u64, data: &[u8]) {
        if data.is_empty() {
            return;
        }
        let start = self.upload_bytes.len().next_multiple_of(4);
        self.upload_bytes.resize(start, 0);
        self.upload_bytes.extend_from_slice(data);
        self.pending.push(Upload::Buffer {
            buffer,
            offset,
            source_offset: start as u64,
            size: data.len() as u64,
        });
    }

    fn clear_upload_bytes(&mut self) {
        // Keep common frame-sized allocations, not an entire loading spike.
        if self.upload_bytes.capacity() > 16 * 1024 * 1024 {
            self.upload_bytes = Vec::new();
        } else {
            self.upload_bytes.clear();
        }
    }

    pub fn fence(&self) -> &dyn hal::DynFence {
        self.fence.as_deref().unwrap()
    }
    pub fn fence_mut(&mut self) -> &mut dyn hal::DynFence {
        self.fence.as_deref_mut().unwrap()
    }
    pub fn destroy_fence(&mut self, device: &dyn hal::DynDevice) {
        if let Some(fence) = self.fence.take() {
            unsafe {
                device.destroy_fence(fence);
            }
        }
    }
}

unsafe fn staging(
    device: &Arc<Device>,
    len: usize,
    fill: impl FnOnce(*mut u8),
) -> Result<UploadBuffer, hal::DeviceError> {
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
    let dst = mapped.ptr.as_ptr();
    fill(dst);
    ptr::write_bytes(dst.add(len), 0, size as usize - len);
    if !mapped.is_coherent {
        device.raw().flush_mapped_ranges(upload.raw(), &[0..size]);
    }
    device.raw().unmap_buffer(upload.raw());
    Ok(upload)
}
unsafe fn encode_uploads(
    device: &Arc<Device>,
    queue: &mut QueueState,
) -> Result<Recorded, hal::DeviceError> {
    let data = &queue.upload_bytes;
    let staging = staging(device, data.len(), |dst| {
        ptr::copy_nonoverlapping(data.as_ptr(), dst, data.len())
    })?;
    let mut state = new_state(device, Some("AT1 queued uploads"))?;
    state.raw.as_mut().unwrap().transition_buffers(&[hal::BufferBarrier {
        buffer: staging.raw(),
        usage: hal::StateTransition {
            from: wgt::BufferUses::MAP_WRITE,
            to: wgt::BufferUses::COPY_SRC,
        },
    }]);
    // Preserve write order, including overlapping destinations, while using
    // a single GPU staging allocation and one host map for the entire prefix.
    for upload in queue.pending.drain(..) {
        match upload {
            Upload::Buffer {
                buffer,
                offset,
                source_offset,
                size,
            } => {
                state.use_buffer_overwrite(
                    &buffer,
                    wgt::BufferUses::COPY_DST,
                    offset == 0 && size == buffer.allocation_size,
                );
                state.raw.as_mut().unwrap().copy_buffer_to_buffer(
                    staging.raw(),
                    buffer.raw(),
                    &[hal::BufferCopy {
                        src_offset: source_offset,
                        dst_offset: offset,
                        size: NonZeroU64::new(size).unwrap(),
                    }],
                );
            }
            Upload::Texture {
                texture,
                mip,
                origin,
                aspect,
                extent,
                source_offset,
                layer_stride,
                pitch,
                rows,
            } => {
                let info = WGPUTexelCopyTextureInfo {
                    texture: ptr::null_mut(),
                    mipLevel: mip,
                    origin,
                    aspect,
                };
                let layout = WGPUTexelCopyBufferLayout {
                    offset: source_offset,
                    bytesPerRow: pitch,
                    rowsPerImage: rows,
                };
                let mut regions = buffer_texture_regions(&texture, &info, &layout, &extent);
                for (layer, region) in regions.iter_mut().enumerate() {
                    region.buffer_layout.offset = source_offset + layer as u64 * layer_stride;
                }
                state.use_texture_overwrite(
                    &texture,
                    copy_range(&texture, &info, &extent),
                    wgt::TextureUses::COPY_DST,
                    full_texture_copy(&texture, &info, &extent),
                );
                state.raw.as_mut().unwrap().copy_buffer_to_texture(
                    staging.raw(),
                    texture.raw(),
                    &regions,
                );
            }
        }
    }
    state.uploads.push(staging);
    state.finish()
}

unsafe fn initialize_texture(
    device: &Arc<Device>,
    raw: &mut dyn hal::DynCommandEncoder,
    t: &Texture,
    mip: u32,
    layer: u32,
    old: wgt::TextureUses,
    uploads: &mut Vec<UploadBuffer>,
    views: &mut Vec<InitView>,
) -> Result<wgt::TextureUses, hal::DeviceError> {
    let depth = t.format.is_depth_stencil_format();
    let extent = wgt::Extent3d {
        width: (t.size.width >> mip).max(1),
        height: (t.size.height >> mip).max(1),
        depth_or_array_layers: if t.dimension == wgt::TextureDimension::D3 {
            (t.size.depth_or_array_layers >> mip).max(1)
        } else {
            1
        },
    };
    // Depth and multisampled images cannot be initialized with a buffer copy.
    if depth || t.sample_count > 1 || t.surface_raw().is_some() {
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
        let ops = hal::AttachmentOps::LOAD_CLEAR | hal::AttachmentOps::STORE;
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
                ops,
                clear_value: wgt::Color::TRANSPARENT,
            })
        };
        let colors = if depth { Vec::new() } else { vec![color] };
        let depth_attachment = depth.then(|| hal::DepthStencilAttachment {
            target: hal::Attachment {
                view: view.as_ref(),
                usage,
            },
            depth_ops: ops,
            stencil_ops: ops,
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
        let staging = staging(device, len, |dst| ptr::write_bytes(dst, 0, len))?;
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
    let mut views = Vec::new();
    for use_ in body.buffers.values() {
        let b = &use_.buffer;
        let mut previous = b.state.lock();
        let mut from = *previous;
        if !b.initialized.swap(true, Ordering::AcqRel) && !use_.first_initializes {
            let state = dependency_encoder(device, &mut state)?;
            state
                .raw
                .as_mut()
                .unwrap()
                .transition_buffers(&[hal::BufferBarrier {
                    buffer: b.raw(),
                    usage: hal::StateTransition {
                        from,
                        to: wgt::BufferUses::COPY_DST,
                    },
                }]);
            state
                .raw
                .as_mut()
                .unwrap()
                .clear_buffer(b.raw(), 0..b.allocation_size);
            from = wgt::BufferUses::COPY_DST;
        }
        if buffer_hazard(from, use_.first) {
            dependency_encoder(device, &mut state)?
                .raw
                .as_mut()
                .unwrap()
                .transition_buffers(&[hal::BufferBarrier {
                    buffer: b.raw(),
                    usage: hal::StateTransition {
                        from,
                        to: use_.first,
                    },
                }]);
        }
        *previous = use_.last;
    }
    for use_ in body.textures.values() {
        let t = &use_.texture;
        let index = subresource(t, use_.mip, use_.layer);
        let mut previous = t.states.lock();
        let mut initialized = t.initialized.lock();
        let mut from = previous[index];
        if !initialized[index] {
            if !use_.first_initializes {
                let state = dependency_encoder(device, &mut state)?;
                from = initialize_texture(
                    device,
                    state.raw.as_deref_mut().unwrap(),
                    t,
                    use_.mip,
                    use_.layer,
                    from,
                    &mut state.uploads,
                    &mut views,
                )?;
            }
            initialized[index] = true;
        }
        if texture_hazard(from, use_.first) {
            dependency_encoder(device, &mut state)?
                .raw
                .as_mut()
                .unwrap()
                .transition_textures(&[hal::TextureBarrier {
                    texture: t.raw(),
                    range: range(use_.mip, use_.layer),
                    usage: hal::StateTransition {
                        from,
                        to: use_.first,
                    },
                }]);
        }
        previous[index] = use_.last;
    }
    if let Some(state) = state {
        let mut recorded = state.finish()?;
        recorded.init_views = views;
        Ok(Some(recorded))
    } else {
        Ok(None)
    }
}

unsafe fn submit(device: &Arc<Device>, commands: &[WGPUCommandBuffer]) -> u64 {
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    let mut queue = device.state.lock();
    let mut bodies = Vec::new();
    if !queue.pending.is_empty() {
        let encoded = encode_uploads(device, &mut queue);
        queue.clear_upload_bytes();
        match encoded {
            Ok(body) => bodies.push(body),
            Err(error) => {
                queue.pending.clear();
                backend_error(device, error);
                return 0;
            }
        }
    }
    for command in commands {
        if command.is_null() {
            fail(device, "Null command buffer submitted");
            return 0;
        }
        let command = ref_handle::<CommandBuffer, _>(*command);
        if !Arc::ptr_eq(&command.device, device) {
            fail(device, "Command buffer belongs to another device");
            return 0;
        }
        let Some(body) = command.recorded.lock().take() else {
            fail(device, "Command buffer has already been submitted");
            return 0;
        };
        bodies.push(body);
    }
    let mut lists = Vec::new();
    if bodies.iter().any(|body| {
        body.buffers
            .values()
            .any(|b| b.buffer.destroyed.load(Ordering::Acquire))
            || body
                .textures
                .values()
                .any(|t| t.texture.destroyed.load(Ordering::Acquire))
    }) {
        fail(device, "Submitted commands refer to a destroyed resource");
        return 0;
    }
    for body in bodies {
        match preamble(device, &body) {
            Ok(Some(pre)) => lists.push(pre),
            Ok(None) => {}
            Err(error) => {
                backend_error(device, error);
                device.device_lost("Could not record queue dependencies");
                return 0;
            }
        }
        lists.push(body);
    }
    let mut present: HashMap<usize, Arc<Texture>> = HashMap::new();
    for list in &lists {
        for use_ in list.textures.values() {
            if use_.texture.surface_raw().is_some() {
                present
                    .entry(Arc::as_ptr(&use_.texture) as usize)
                    .or_insert_with(|| use_.texture.clone());
            }
        }
    }
    if !present.is_empty() {
        let mut epilogue = match new_state(device, Some("AT1 present dependencies")) {
            Ok(s) => s,
            Err(error) => {
                backend_error(device, error);
                device.device_lost("Could not record present dependencies");
                return 0;
            }
        };
        for texture in present.values() {
            let mut states = texture.states.lock();
            let from = states[0];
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
            states[0] = wgt::TextureUses::PRESENT;
            epilogue.textures.insert(
                (Arc::as_ptr(texture) as usize, 0, 0),
                TextureUse {
                    texture: texture.clone(),
                    mip: 0,
                    layer: 0,
                    first: from,
                    last: wgt::TextureUses::PRESENT,
                    first_initializes: false,
                },
            );
        }
        match epilogue.finish() {
            Ok(list) => lists.push(list),
            Err(error) => {
                backend_error(device, error);
                device.device_lost("Could not finish present dependencies");
                return 0;
            }
        }
    }
    let mut surface_textures: HashMap<usize, &dyn hal::DynSurfaceTexture> = HashMap::new();
    for list in &lists {
        for use_ in list.textures.values() {
            if let Some(surface) = use_.texture.surface_raw() {
                surface_textures
                    .entry(Arc::as_ptr(&use_.texture) as usize)
                    .or_insert(surface);
            }
        }
    }
    let surfaces: Vec<_> = surface_textures.into_values().collect();
    let native: Vec<&dyn hal::DynCommandBuffer> = lists
        .iter()
        .map(|list| list.native.command.as_deref().unwrap())
        .collect();
    let index = queue.last + 1;
    if let Err(error) = device
        .queue
        .submit(&native, &surfaces, (queue.fence_mut(), index))
    {
        backend_error(device, error);
        device.device_lost("HAL queue submission failed");
        return 0;
    }
    queue.last = index;
    queue.inflight.push_back(Submission { index, lists });
    index
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueSubmitForIndex(
    queue: WGPUQueue,
    count: usize,
    commands: *const WGPUCommandBuffer,
) -> u64 {
    submit(&clone_handle::<Device, _>(queue), slice(commands, count))
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueSubmit(
    queue: WGPUQueue,
    count: usize,
    commands: *const WGPUCommandBuffer,
) {
    let _ = submit(&clone_handle::<Device, _>(queue), slice(commands, count));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueGetTimestampPeriod(queue: WGPUQueue) -> f32 {
    ref_handle::<Device, _>(queue).queue.get_timestamp_period()
}

#[no_mangle]
pub unsafe extern "C" fn wgpuQueueWriteBuffer(
    q: WGPUQueue,
    b: WGPUBuffer,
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
    device
        .state
        .lock()
        .write_buffer(buffer, offset, slice(data.cast::<u8>(), size));
}
#[no_mangle]
pub unsafe extern "C" fn wgpuQueueWriteTexture(
    q: WGPUQueue,
    d: *const WGPUTexelCopyTextureInfo,
    data: *const c_void,
    data_size: usize,
    layout: *const WGPUTexelCopyBufferLayout,
    size: *const WGPUExtent3D,
) {
    let device = ref_handle::<Device, _>(q);
    let info = &*d;
    let layout = &*layout;
    let extent = *size;
    if extent.width == 0 || extent.height == 0 || extent.depthOrArrayLayers == 0 {
        return;
    }
    let texture = clone_handle::<Texture, _>(info.texture);
    if texture.destroyed.load(Ordering::Acquire) {
        fail(device, "Destroyed texture used for a queue upload");
        return;
    }
    let (block_w, block_h) = texture.format.block_dimensions();
    let block_bytes = texture
        .format
        .block_copy_size(Some(convert::aspect(info.aspect)))
        .unwrap_or(4);
    let row_bytes = extent.width.div_ceil(block_w) * block_bytes;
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
    let align = &device.adapter.capabilities.alignments;
    let pitch = row_bytes.next_multiple_of(align.buffer_copy_pitch.get().max(256) as u32);
    let offset_align = align.buffer_copy_offset.get().max(u64::from(block_bytes)).max(4) as usize;
    let slice_bytes = pitch as usize * rows as usize;
    // Array layers are separate HAL buffer-image copies (DX12 needs aligned
    // placement for each); a 3D copy uses a single, tightly strided footprint.
    let layer_stride = if texture.dimension == wgt::TextureDimension::D2 {
        slice_bytes.next_multiple_of(offset_align)
    } else {
        slice_bytes
    };
    let source = slice(data.cast::<u8>(), data_size);
    let mut queue = device.state.lock();
    let start = queue.upload_bytes.len().next_multiple_of(offset_align);
    let depth = extent.depthOrArrayLayers as usize;
    let end = start + (depth - 1) * layer_stride + slice_bytes;
    let additional = end - queue.upload_bytes.len();
    queue.upload_bytes.reserve(additional);
    queue.upload_bytes.resize(start, 0);
    for z in 0..depth {
        if z != 0 {
            queue.upload_bytes.resize(start + z * layer_stride, 0);
        }
        for y in 0..rows as usize {
            let from = layout.offset as usize
                + z * source_pitch as usize * source_rows as usize
                + y * source_pitch as usize;
            queue.upload_bytes.extend_from_slice(&source[from..from + row_bytes as usize]);
            let end = start + z * layer_stride + (y + 1) * pitch as usize;
            queue.upload_bytes.resize(end, 0);
        }
    }
    queue.pending.push(Upload::Texture {
        texture,
        mip: info.mipLevel,
        origin: info.origin,
        aspect: info.aspect,
        extent,
        source_offset: start as u64,
        layer_stride: layer_stride as u64,
        pitch,
        rows,
    });
}

#[no_mangle]
pub unsafe extern "C" fn wgpuQueueOnSubmittedWorkDone(
    q: WGPUQueue,
    info: WGPUQueueWorkDoneCallbackInfo,
) -> WGPUFuture {
    let device = ref_handle::<Device, _>(q);
    let mut queue = device.state.lock();
    let index = queue.last;
    queue.callbacks.push(DoneCallback { index, info });
    WGPUFuture { id: index }
}
unsafe fn complete_map(device: &Device, pending: &PendingMap) -> bool {
    let mut state = pending.buffer.mapping.lock();
    if !matches!(*state, Mapping::Pending) {
        return false;
    }
    match device.raw().map_buffer(
        pending.buffer.raw(),
        pending.offset..pending.offset + pending.size,
    ) {
        Ok(mapping) => {
            if pending.mode & WGPUMapMode_Read != 0 && !mapping.is_coherent {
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
    let mut queue = device.state.lock();
    let target = target.unwrap_or(queue.last).min(queue.last);
    if wait && target > queue.completed {
        if let Err(error) = device.raw().wait(queue.fence(), target, None) {
            backend_error(device, error);
            drop(queue);
            if device.lost.load(Ordering::Acquire) {
                cancel_lost(device);
            }
            return false;
        }
    }
    match device.raw().get_fence_value(queue.fence()) {
        Ok(value) => queue.completed = queue.completed.max(value),
        Err(error) => {
            backend_error(device, error);
            drop(queue);
            if device.lost.load(Ordering::Acquire) {
                cancel_lost(device);
            }
            return false;
        }
    }
    let complete = queue.completed;
    let mut retired = Vec::new();
    while queue.inflight.front().is_some_and(|s| s.index <= complete) {
        retired.push(queue.inflight.pop_front().unwrap());
    }
    let mut callbacks = Vec::new();
    let mut maps = Vec::new();
    let mut i = 0;
    while i < queue.callbacks.len() {
        if queue.callbacks[i].index <= complete {
            callbacks.push(queue.callbacks.remove(i));
        } else {
            i += 1;
        }
    }
    let mut i = 0;
    while i < queue.maps.len() {
        if queue.maps[i].index <= complete {
            maps.push(queue.maps.remove(i));
        } else {
            i += 1;
        }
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
                    WGPUMapAsyncStatus_Success
                } else {
                    WGPUMapAsyncStatus_Error
                },
                message_view(if success {
                    ""
                } else {
                    "Buffer mapping failed or was cancelled"
                }),
                pending.info.userdata1,
                pending.info.userdata2,
            );
        }
    }
    for done in callbacks {
        if let Some(cb) = done.info.callback {
            cb(
                WGPUQueueWorkDoneStatus_Success,
                message_view(""),
                done.info.userdata1,
                done.info.userdata2,
            );
        }
    }
    empty
}
unsafe fn cancel_lost(device: &Device) {
    let (callbacks, maps, pending, inflight) = {
        let mut queue = device.state.lock();
        (
            std::mem::take(&mut queue.callbacks),
            std::mem::take(&mut queue.maps),
            {
                queue.clear_upload_bytes();
                std::mem::take(&mut queue.pending)
            },
            std::mem::take(&mut queue.inflight),
        )
    };
    drop(pending);
    drop(inflight);
    for map in maps {
        *map.buffer.mapping.lock() = Mapping::Unmapped;
        if let Some(cb) = map.info.callback {
            cb(
                WGPUMapAsyncStatus_Error,
                message_view("Device lost before mapping completed"),
                map.info.userdata1,
                map.info.userdata2,
            );
        }
    }
    for done in callbacks {
        if let Some(cb) = done.info.callback {
            cb(
                WGPUQueueWorkDoneStatus_Error,
                message_view("Device lost before queue completion"),
                done.info.userdata1,
                done.info.userdata2,
            );
        }
    }
}
pub(crate) fn wait_idle(device: &Device) {
    unsafe {
        let _ = poll(device, true, None);
    }
}
pub(crate) unsafe fn drain(device: &Arc<Device>) {
    if !device.state.lock().pending.is_empty() {
        let _ = submit(device, &[]);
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
        if mode & WGPUMapMode_Write != 0 && !coherent {
            buffer
                .device
                .raw()
                .flush_mapped_ranges(buffer.raw(), &[range]);
        }
        buffer.device.raw().unmap_buffer(buffer.raw());
    }
}
#[no_mangle]
pub unsafe extern "C" fn wgpuDevicePoll(
    device: WGPUDevice,
    wait: WGPUBool,
    index: *const WGPUSubmissionIndex,
) -> WGPUBool {
    poll(
        ref_handle::<Device, _>(device),
        wait != 0,
        index.as_ref().copied(),
    ) as WGPUBool
}

#[no_mangle]
pub unsafe extern "C" fn wgpuBufferMapAsync(
    b: WGPUBuffer,
    mode: WGPUMapMode,
    offset: usize,
    size: usize,
    info: WGPUBufferMapCallbackInfo,
) -> WGPUFuture {
    let buffer = clone_handle::<Buffer, _>(b);
    let size = if size == usize::MAX {
        buffer.size.saturating_sub(offset as u64) as usize
    } else {
        size
    };
    let mut mapping = buffer.mapping.lock();
    let mode_allowed = (mode == WGPUMapMode_Read && buffer.usage & WGPUBufferUsage_MapRead != 0)
        || (mode == WGPUMapMode_Write && buffer.usage & WGPUBufferUsage_MapWrite != 0);
    if buffer.destroyed.load(Ordering::Acquire)
        || !mode_allowed
        || !matches!(*mapping, Mapping::Unmapped)
        || offset
            .checked_add(size)
            .is_none_or(|end| end as u64 > buffer.size)
        || offset % 8 != 0
        || size % 4 != 0
        || size == 0
    {
        drop(mapping);
        if let Some(cb) = info.callback {
            cb(
                WGPUMapAsyncStatus_Error,
                message_view("Invalid buffer map range or mapping state"),
                info.userdata1,
                info.userdata2,
            );
        }
        return WGPUFuture { id: 0 };
    }
    *mapping = Mapping::Pending;
    drop(mapping);
    // Mapping changes the actual HAL state, not just our book-keeping. Its
    // submission also initializes the entire allocation before a first partial
    // map, and orders pending queue uploads before exposing host memory.
    let device = buffer.device.clone();
    let mapping_commands = (|| -> Result<Recorded, hal::DeviceError> {
        let mut state = new_state(&device, Some("AT1 map visibility"))?;
        state.use_buffer(
            &buffer,
            if mode == WGPUMapMode_Read {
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
            *buffer.mapping.lock() = Mapping::Unmapped;
            backend_error(&device, error);
            if let Some(cb) = info.callback {
                cb(
                    WGPUMapAsyncStatus_Error,
                    message_view("Cannot record mapping barrier"),
                    info.userdata1,
                    info.userdata2,
                );
            }
            return WGPUFuture { id: 0 };
        }
    };
    let command: WGPUCommandBuffer = arc_handle(Arc::new(CommandBuffer {
        device: device.clone(),
        recorded: Mutex::new(Some(recorded)),
    }));
    let index = submit(&device, &[command]);
    release::<CommandBuffer, _>(command);
    if index == 0 {
        *buffer.mapping.lock() = Mapping::Unmapped;
        if let Some(cb) = info.callback {
            cb(
                WGPUMapAsyncStatus_Error,
                message_view("Cannot submit mapping barrier"),
                info.userdata1,
                info.userdata2,
            );
        }
        return WGPUFuture { id: 0 };
    }
    let mut queue = device.state.lock();
    queue.maps.push(PendingMap {
        index,
        buffer: buffer.clone(),
        offset: offset as u64,
        size: size as u64,
        mode,
        info,
    });
    WGPUFuture { id: index }
}
unsafe fn mapped_range(b: WGPUBuffer, offset: usize, size: usize) -> *mut c_void {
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
        Mapping::Ready { pointer, range, .. }
            if offset as u64 >= range.start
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
// The pinned native C API exposes the same completed mapping through both
// getters, including READ mappings. Constness controls the caller's pointer;
// map mode still controls host-cache invalidation and writeback on unmap.
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferGetMappedRange(
    b: WGPUBuffer,
    offset: usize,
    size: usize,
) -> *mut c_void {
    mapped_range(b, offset, size)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferGetConstMappedRange(
    b: WGPUBuffer,
    offset: usize,
    size: usize,
) -> *const c_void {
    mapped_range(b, offset, size)
}
#[no_mangle]
pub unsafe extern "C" fn wgpuBufferUnmap(b: WGPUBuffer) {
    let buffer = clone_handle::<Buffer, _>(b);
    let previous = std::mem::replace(&mut *buffer.mapping.lock(), Mapping::Unmapped);
    match previous {
        Mapping::Initial(data) => {
            buffer.device.state.lock().write_buffer(buffer.clone(), 0, &data);
        }
        Mapping::Ready {
            range,
            mode,
            coherent,
            ..
        } => {
            if mode & WGPUMapMode_Write != 0 && !coherent {
                buffer
                    .device
                    .raw()
                    .flush_mapped_ranges(buffer.raw(), &[range]);
            }
            buffer.device.raw().unmap_buffer(buffer.raw());
        }
        Mapping::Pending | Mapping::Unmapped => {}
    }
}
