use super::*;

struct ColorAttachment<'a> {
    view: &'a Texture,
    layout: vk::ImageLayout,
    load: u32,
    store: u32,
    clear: At1VkColor,
}
struct DepthAttachment<'a> {
    view: &'a Texture,
    depth_load: u32,
    depth_store: u32,
    stencil_load: u32,
    stencil_store: u32,
    clear: vk::ClearDepthStencilValue,
    depth_readonly: bool,
    stencil_readonly: bool,
}
impl DepthAttachment<'_> {
    fn access(&self) -> TextureState {
        let readonly = self.depth_readonly && (self.stencil_readonly
            || !self.view.range().aspect_mask.contains(vk::ImageAspectFlags::STENCIL));
        let stage = vk::PipelineStageFlags2::EARLY_FRAGMENT_TESTS | vk::PipelineStageFlags2::LATE_FRAGMENT_TESTS;
        let read = vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_READ;
        if readonly {
            let sampled = self.view.usage & At1VkTextureUsage_TextureBinding != 0;
            image_access(stage | if sampled { vk::PipelineStageFlags2::FRAGMENT_SHADER }
                         else { vk::PipelineStageFlags2::empty() },
                         read | if sampled { vk::AccessFlags2::SHADER_SAMPLED_READ }
                         else { vk::AccessFlags2::empty() }, vk::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL)
        } else {
            image_access(stage, read | vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_WRITE,
                vk::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
        }
    }

    fn attachments(&self, layout: vk::ImageLayout) -> [Option<vk::RenderingAttachmentInfo<'static>>; 2] {
        let aspects = self.view.range().aspect_mask;
        [
            (vk::ImageAspectFlags::DEPTH, self.depth_load, self.depth_store, self.depth_readonly),
            (vk::ImageAspectFlags::STENCIL, self.stencil_load, self.stencil_store, self.stencil_readonly),
        ].map(|(aspect, load, store, readonly)| aspects.contains(aspect).then(|| {
            vk::RenderingAttachmentInfo::default().image_view(self.view.image_view()).image_layout(layout)
                // STORE may write even a read-only attachment and would need
                // a late-test WRITE dependency. NONE preserves its existing
                // contents without writeback, matching access()'s read scope.
                .load_op(load_op(load)).store_op(if readonly { vk::AttachmentStoreOp::NONE } else { store_op(store) })
                .clear_value(vk::ClearValue { depth_stencil: self.clear })
        }))
    }
}
struct VertexRange {
    buffer: Arc<Buffer>,
    offset: u64,
    size: u64,
}
pub(super) struct RenderTargets<'a> {
    colors: [Option<ColorAttachment<'a>>; COLOR_PLANES],
    depth: Option<DepthAttachment<'a>>,
    field_samples: Option<&'a Buffer>,
    ordered_images: [Option<&'a Texture>; 2],
}
pub(super) struct RenderState {
    // All target allocations are pinned in the encoder from logical begin
    // through retirement. Deferring native begin must not borrow caller handles.
    targets: RenderTargets<'static>,
    profile_label: Option<Arc<str>>,
    opened: bool,
    viewport: vk::Viewport,
    stencil_ref: u32,
    color_formats: [vk::Format; COLOR_PLANES],
    color_count: usize,
    depth_format: Option<vk::Format>,
    extent: vk::Extent2D,
    render_area: vk::Rect2D,
    pipeline: Option<Arc<RenderPipeline>>,
    applied_material: Option<Arc<RenderPipeline>>,
    sets: [Option<BoundDescriptorSet>; MAX_DESCRIPTOR_SETS as usize],
    vertices: [Option<VertexRange>; MAX_VERTEX_BUFFERS as usize],
    scissor: vk::Rect2D,
    blend: [f32; 4],
    pipeline_dirty: bool,
    material_dirty: bool,
    sets_dirty: u64,
    applied_sets: u64,
    vertices_dirty: u32,
    vertex_slots: u32,
}
fn load_op(value: u32) -> vk::AttachmentLoadOp {
    match value {
        At1VkLoadOp_Clear => vk::AttachmentLoadOp::CLEAR,
        At1VkLoadOp_Load => vk::AttachmentLoadOp::LOAD,
        _ => vk::AttachmentLoadOp::DONT_CARE,
    }
}
fn store_op(value: u32) -> vk::AttachmentStoreOp {
    if value == At1VkStoreOp_Discard { vk::AttachmentStoreOp::DONT_CARE }
    else { vk::AttachmentStoreOp::STORE }
}
fn render_rect([x, y, width, height]: [u32; 4], bounds: vk::Extent2D) -> Option<vk::Rect2D> {
    (x <= i32::MAX as u32 && y <= i32::MAX as u32
        && x.checked_add(width).is_some_and(|right| right <= bounds.width)
        && y.checked_add(height).is_some_and(|bottom| bottom <= bounds.height))
        .then_some(vk::Rect2D {
            offset: vk::Offset2D { x: x as i32, y: y as i32 },
            extent: vk::Extent2D { width, height },
        })
}

fn render_error(device: &Device, encoder: &mut EncoderState, message: &str) {
    encoder.failed = true;
    fail(device, message);
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderBeginRenderPass(
    handle: At1VkEncoder,
    desc: *const At1VkRenderPassDescriptor,
) -> At1VkRenderPass {
    begin_render_pass(handle, desc, 0)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderBeginColorInputPass(
    handle: At1VkEncoder, desc: *const At1VkRenderPassDescriptor,
) -> At1VkRenderPass {
    begin_render_pass(handle, desc, 1)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderBeginColorInputsPass(
    handle: At1VkEncoder, desc: *const At1VkRenderPassDescriptor, input_count: u32,
) -> At1VkRenderPass {
    begin_render_pass(handle, desc, input_count as usize)
}
unsafe fn begin_render_pass(handle: At1VkEncoder, desc: *const At1VkRenderPassDescriptor, local_colors: usize) -> At1VkRenderPass {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let encoder = ref_handle::<Encoder, _>(handle);
    let Some(desc) = desc.as_ref() else {
        return ptr::null_mut();
    };
    let Some(locked) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    if desc.colorAttachmentCount > COLOR_PLANES || local_colors > desc.colorAttachmentCount
        || (desc.colorAttachmentCount != 0
            && (desc.colorAttachments.is_null() || !desc.colorAttachments.is_aligned()))
    {
        render_error(
            &encoder.device,
            locked,
            "Invalid native render attachments",
        );
        return ptr::null_mut();
    }
    let attachments = slice(desc.colorAttachments, desc.colorAttachmentCount);
    let colors = std::array::from_fn(|i| attachments.get(i).and_then(|a| {
            (!a.view.is_null()).then(|| {
                let view = ref_handle::<Texture, _>(a.view);
                let layout = if i < local_colors { vk::ImageLayout::RENDERING_LOCAL_READ_KHR }
                else if desc.snapshotFeedback != 0 && view.boundary().layout == vk::ImageLayout::GENERAL {
                    vk::ImageLayout::GENERAL
                } else {
                    vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL
                };
                ColorAttachment { view, layout, load: a.loadOp, store: a.storeOp, clear: a.clearValue }
            })
        }));
    let depth = desc.depthStencilAttachment.as_ref().and_then(|a| {
        (!a.view.is_null()).then(|| DepthAttachment {
            view: ref_handle::<Texture, _>(a.view),
            depth_load: if a.depthReadOnly != 0 {
                At1VkLoadOp_Load
            } else {
                a.depthLoadOp
            },
            depth_store: a.depthStoreOp,
            stencil_load: if a.stencilReadOnly != 0 {
                At1VkLoadOp_Load
            } else {
                a.stencilLoadOp
            },
            stencil_store: a.stencilStoreOp,
            clear: vk::ClearDepthStencilValue {
                depth: a.depthClearValue,
                stencil: a.stencilClearValue,
            },
            depth_readonly: a.depthReadOnly != 0,
            stencil_readonly: a.stencilReadOnly != 0,
        })
    });
    let views = colors.iter().flatten().map(|color| (color.view, At1VkTextureUsage_ColorAttachment))
        .chain(depth.iter().map(|attachment| (attachment.view, At1VkTextureUsage_DepthStencilAttachment)));
    let field_samples = (!desc.fieldSamples.is_null()).then(|| ref_handle::<Buffer, _>(desc.fieldSamples));
    let ordered_images = [desc.orderedColor, desc.orderedDepth]
        .map(|h| (!h.is_null()).then(|| ref_handle::<Texture, _>(h)));
    let mut extent = if let Some((view, _)) = views.clone().next() {
        vk::Extent2D { width: view.size.width, height: view.size.height }
    } else {
        // A color-only ordered shader owns its storage image directly. Use
        // that full chart for the viewport even when renderArea is bounded;
        // no otherwise-unused D32 attachment needs to enter its dependency.
        let (width, height) = if let Some(color) = ordered_images[0] {
            (color.size.width, color.size.height)
        } else {
            // Buffer-only Field capture supplies its full scene extent.
            let [x, y, width, height] = desc.renderArea;
            if field_samples.is_none() || x != 0 || y != 0 {
                render_error(&encoder.device, locked, "Missing attachmentless raster extent");
                return ptr::null_mut();
            }
            (width, height)
        };
        let limits = &encoder.device.adapter.properties.limits;
        if desc.colorAttachmentCount != 0 || width == 0 || height == 0
            || width > limits.max_framebuffer_width || height > limits.max_framebuffer_height
        {
            render_error(&encoder.device, locked, "Invalid attachmentless raster extent");
            return ptr::null_mut();
        }
        vk::Extent2D { width, height }
    };
    for (index, (view, usage)) in views.clone().enumerate() {
        if !same_device(&encoder.device, &view.device)
            || view.usage & usage == 0
            || view.mip_count != 1 || view.layers() != 1
            || views.clone().skip(index + 1).any(|(other, _)| ptr::eq(view, other))
        {
            render_error(&encoder.device, locked, "Invalid or aliased render attachment");
            return ptr::null_mut();
        }
        extent.width = extent.width.min(view.size.width);
        extent.height = extent.height.min(view.size.height);
    }
    let render_area = if desc.renderArea == [0; 4] {
        vk::Rect2D { offset: vk::Offset2D::default(), extent }
    } else if let Some(area) = render_rect(desc.renderArea, extent)
        .filter(|area| area.extent.width != 0 && area.extent.height != 0)
    {
        area
    } else {
        render_error(&encoder.device, locked, "Invalid native render area");
        return ptr::null_mut();
    };
    if field_samples.as_ref().is_some_and(|b| !same_device(&encoder.device, &b.device)
        || b.usage & At1VkBufferUsage_Storage == 0)
        || ordered_images.iter().flatten().any(|i| !same_device(&encoder.device, &i.device)
            || i.usage & At1VkTextureUsage_StorageBinding == 0 || i.mip_count != 1 || i.layers() != 1
            || i.size.width < extent.width || i.size.height < extent.height
            || views.clone().any(|(v, _)| ptr::eq(*i, v)))
        || ordered_images[0].zip(ordered_images[1]).is_some_and(|(a,b)| ptr::eq(a,b))
    {
        render_error(&encoder.device, locked, "Invalid field or ordered map output");
        return ptr::null_mut();
    }
    for (target, _) in views {
        locked.retain_texture(target);
    }
    for target in ordered_images.iter().flatten() {
        locked.retain_texture(target);
    }
    if let Some(buffer) = field_samples {
        locked.retain_input(buffer);
    }
    if local_colors != 0 && (!encoder.device.has_feature(At1VkFeatureName_OrderedColorAttachmentRead)
        || colors[..local_colors].iter().any(|color|
            !color.as_ref().is_some_and(|c| c.view.usage & At1VkTextureUsage_InputAttachment != 0))) {
        render_error(&encoder.device, locked, "missing local input attachment");
        return ptr::null_mut();
    }
    let targets = RenderTargets { colors, depth, field_samples, ordered_images };
    *encoder.pass.get() = Some(RenderState {
        profile_label: encoder.device.pass_timing.is_some().then(||
            label_view(desc.label).filter(|s| !s.is_empty()).map(Arc::<str>::from)).flatten(),
        color_formats: std::array::from_fn(|i| targets.colors[i].as_ref()
            .map_or(vk::Format::UNDEFINED, |color| color.view.format)),
        color_count: desc.colorAttachmentCount,
        depth_format: targets.depth.as_ref().map(|depth| depth.view.format),
        extent,
        render_area,
        targets,
        opened: false,
        viewport: vk::Viewport {
            x: 0., y: 0., width: extent.width as f32, height: extent.height as f32,
            min_depth: 0., max_depth: 1.,
        },
        stencil_ref: 0,
        pipeline: None,
        applied_material: None,
        sets: std::array::from_fn(|_| None),
        vertices: std::array::from_fn(|_| None),
        scissor: render_area,
        blend: [0.; 4],
        pipeline_dirty: true,
        material_dirty: true,
        sets_dirty: 0,
        applied_sets: 0,
        vertices_dirty: u32::MAX,
        vertex_slots: 0,
    });
    handle.cast()
}
// Keep the whole image lease and its published write version in the ordinary
// render encoder. The bounds limit native load/store work around sparse clears.
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderClearRenderRectangles(
    handle: At1VkEncoder, desc: *const At1VkRenderPassDescriptor,
    count: usize, rects: *const At1VkRect2D,
) -> At1VkBool {
    if handle.is_null() || desc.is_null() { return 0; }
    let owner = ref_handle::<Encoder, _>(handle);
    let Some(encoder) = owner.outside_pass() else { return 0 };
    if count == 0 { return 1; }
    if rects.is_null() || count > u32::MAX as usize
        || count > isize::MAX as usize / std::mem::size_of::<At1VkRect2D>()
    {
        render_error(&owner.device, encoder, "Invalid attachment clear rectangle list");
        return 0;
    }
    if begin_render_pass(handle, desc, 0).is_null() { return 0; }
    let pass = (*owner.pass.get()).take().unwrap();
    let encoder = owner.state_mut();
    let targets = &pass.targets;
    let stored = |load, store| (load == At1VkLoadOp_Load || load == At1VkLoadOp_Undefined)
        && store == At1VkStoreOp_Store;
    // Only ordinary color and writable depth attachments have a rectangular
    // clear contract. Stencil, feedback and shader storage require other access.
    if (targets.colors.iter().all(Option::is_none) && targets.depth.is_none())
        || targets.colors.iter().flatten().any(|c| !stored(c.load, c.store))
        || targets.depth.as_ref().is_some_and(|d| d.depth_readonly
            || d.view.range().aspect_mask != vk::ImageAspectFlags::DEPTH
            || !stored(d.depth_load, d.depth_store))
        || targets.field_samples.is_some() || targets.ordered_images.iter().any(Option::is_some)
    {
        render_error(&owner.device, encoder, "Rectangular clears require stored color or writable depth attachments");
        return 0;
    }
    let area = pass.render_area;
    let x0 = area.offset.x as u32;
    let y0 = area.offset.y as u32;
    let right = x0 + area.extent.width;
    let bottom = y0 + area.extent.height;
    let (mut x, mut y, mut x2, mut y2) = (right, bottom, x0, y0);
    let mut clears = smallvec::SmallVec::<[vk::ClearRect; 4]>::new();
    for r in slice(rects, count) {
        if r.width == 0 || r.height == 0 || r.x < x0 || r.y < y0
            || r.x.checked_add(r.width).is_none_or(|end| end > right)
            || r.y.checked_add(r.height).is_none_or(|end| end > bottom)
        {
            render_error(&owner.device, encoder, "Clear rectangle outside render area");
            return 0;
        }
        x = x.min(r.x); y = y.min(r.y);
        x2 = x2.max(r.x + r.width); y2 = y2.max(r.y + r.height);
        clears.push(vk::ClearRect::default().layer_count(1).rect(vk::Rect2D {
            offset: vk::Offset2D { x: r.x as i32, y: r.y as i32 },
            extent: vk::Extent2D { width: r.width, height: r.height },
        }));
    }
    let bounds = vk::Rect2D {
        offset: vk::Offset2D { x: x as i32, y: y as i32 },
        extent: vk::Extent2D { width: x2 - x, height: y2 - y },
    };
    targets.begin(encoder, pass.color_count, bounds, false, &clears, AccessDomain::Images,
        pass.profile_label.clone());
    encoder.emit(Command::EndRendering);
    encoder.end_access(AccessDomain::Images);
    1
}
unsafe fn with_render(
    handle: At1VkRenderPass,
    operation: impl FnOnce(&Device, &mut EncoderState, &mut RenderState),
) {
    if handle.is_null() {
        return;
    }
    let encoder = ref_handle::<Encoder, _>(handle);
    let state = encoder.state_mut();
    if let Some(pass) = (&mut *encoder.pass.get()).as_mut() {
        if !state.failed {
            operation(&encoder.device, state, pass);
        }
    }
}
unsafe fn set_pipeline(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    handle: At1VkRenderPipeline,
) {
    if handle.is_null() {
        render_error(device, encoder, "Missing render pipeline");
        return;
    }
    if state
        .pipeline
        .as_ref()
        .is_some_and(|p| Arc::as_ptr(p) == handle.cast())
    {
        return;
    }
    let pipeline = clone_handle::<RenderPipeline, _>(handle);
    if !same_device(device, &pipeline.device) {
        render_error(device, encoder, "Pipeline belongs to another device");
        return;
    }
    if pipeline.color_formats != state.color_formats[..state.color_count]
        || pipeline.depth_format != state.depth_format
    {
        render_error(
            device,
            encoder,
            "Pipeline attachment formats do not match render pass",
        );
        return;
    }
    let program_changed = state.pipeline.as_ref()
        .is_none_or(|old| !Arc::ptr_eq(&old.program, &pipeline.program));
    let layout_changed = state.pipeline.as_ref()
        .is_none_or(|old| !Arc::ptr_eq(&old.layout, &pipeline.layout));
    state.pipeline = Some(pipeline);
    state.pipeline_dirty |= program_changed;
    state.material_dirty = true;
    if layout_changed { state.applied_sets = 0; }
}
unsafe fn set_group(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    index: u32,
    handle: At1VkDescriptorSet,
    offsets: &[u32],
) {
    let Some(slot) = state.sets.get_mut(index as usize) else {
        render_error(device, encoder, "Render bind group index out of bounds");
        return;
    };
    if update_set(slot, handle, offsets) {
        state.sets_dirty |= 1 << index;
    }
}
unsafe fn set_vertex(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    index: u32,
    handle: At1VkBuffer,
    offset: u64,
    size: u64,
) {
    let Some(slot) = state.vertices.get_mut(index as usize) else {
        render_error(device, encoder, "Vertex slot out of bounds");
        return;
    };
    if handle.is_null() {
        *slot = None;
        state.vertex_slots &= !(1 << index);
        state.vertices_dirty |= 1 << index;
        return;
    }
    let buffer = ref_handle::<Buffer, _>(handle);
    let size = if size == u64::MAX {
        buffer.size.saturating_sub(offset)
    } else {
        size
    };
    if !same_device(device, &buffer.device)
        || buffer.usage & At1VkBufferUsage_Vertex == 0
        || size == 0
        || offset.checked_add(size).is_none_or(|v| v > buffer.size)
    {
        render_error(device, encoder, "Invalid vertex range");
        return;
    }
    if let Some(old) = slot
        .as_mut()
        .filter(|old| Arc::as_ptr(&old.buffer) == handle.cast())
    {
        if old.offset == offset && old.size == size {
            return;
        }
        old.offset = offset;
        old.size = size;
    } else {
        encoder.retain_input(buffer);
        *slot = Some(VertexRange {
            buffer: clone_handle::<Buffer, _>(handle),
            offset,
            size,
        });
    }
    state.vertices_dirty |= 1 << index;
    state.vertex_slots |= 1 << index;
}
unsafe fn set_scissor(device: &Device, encoder: &mut EncoderState, state: &mut RenderState,
    coords: [u32; 4]) {
    let Some(rect) = render_rect(coords, state.extent) else {
        render_error(device, encoder, "Scissor outside render area");
        return;
    };
    if state.scissor != rect {
        state.scissor = rect;
        if state.opened { encoder.emit(Command::Scissor(rect)); }
    }
}
unsafe fn set_blend(encoder: &mut EncoderState, state: &mut RenderState, color: &At1VkColor) {
    let value = [
        color.r as f32,
        color.g as f32,
        color.b as f32,
        color.a as f32,
    ];
    if state.blend == value {
        return;
    }
    state.blend = value;
    if state.opened { encoder.emit(Command::Blend(value)); }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetPipeline(h: At1VkRenderPass, p: At1VkRenderPipeline) {
    with_render(h, |d, e, s| set_pipeline(d, e, s, p));
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetDescriptorSet(
    h: At1VkRenderPass,
    i: u32,
    g: At1VkDescriptorSet,
    n: usize,
    offsets: *const u32,
) {
    with_render(h, |d, e, s| {
        if let Some(offsets) = descriptor_offsets(offsets, n) {
            set_group(d, e, s, i, g, offsets);
        } else {
            render_error(d, e, "Invalid graphics dynamic offset range");
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetVertexBuffer(
    h: At1VkRenderPass,
    i: u32,
    b: At1VkBuffer,
    o: u64,
    n: u64,
) {
    with_render(h, |d, e, s| set_vertex(d, e, s, i, b, o, n));
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetViewport(
    h: At1VkRenderPass,
    x: f32,
    y: f32,
    width: f32,
    height: f32,
    min: f32,
    max: f32,
) {
    with_render(h, |d, e, s| {
        if ![x, y, width, height, min, max]
            .iter()
            .all(|v| v.is_finite())
            || width <= 0.
            || height <= 0.
            || min < 0.
            || max > 1.
            || min > max
        {
            render_error(d, e, "Invalid viewport");
            return;
        }
        let viewport = vk::Viewport {
            x,
            y,
            width,
            height,
            min_depth: min,
            max_depth: max,
        };
        s.viewport = viewport;
        if s.opened { e.emit(Command::Viewport(viewport)); }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetScissorRect(
    h: At1VkRenderPass,
    x: u32,
    y: u32,
    w: u32,
    height: u32,
) {
    with_render(h, |d, e, s| set_scissor(d, e, s, [x, y, w, height]));
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetBlendConstant(
    h: At1VkRenderPass,
    c: *const At1VkColor,
) {
    if let Some(c) = c.as_ref() {
        with_render(h, |_, e, s| set_blend(e, s, c));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassSetStencilReference(h: At1VkRenderPass, value: u32) {
    with_render(h, |_, e, s| {
        s.stencil_ref = value;
        if s.opened {
            e.emit(Command::Stencil(value));
        }
    });
}

impl RenderTargets<'_> {
    fn has_attachment_side_effects(&self) -> bool {
        // A no-draw LOAD/STORE pass leaves owned targets unchanged. Clear and
        // discard are real work even without a draw. Keep the explicit surface
        // pass to preserve its acquire/submit/present ownership.
        let changes = |load, store| load != At1VkLoadOp_Load || store == At1VkStoreOp_Discard;
        self.colors.iter().flatten().any(|color|
            color.view.is_surface() || changes(color.load, color.store))
            || self.depth.as_ref().is_some_and(|depth| {
                let aspects = convert::aspects(depth.view.format);
                (aspects.contains(vk::ImageAspectFlags::DEPTH) && changes(depth.depth_load, depth.depth_store))
                    || (aspects.contains(vk::ImageAspectFlags::STENCIL) && changes(depth.stencil_load, depth.stencil_store))
            })
    }

    unsafe fn begin(&self, encoder: &mut EncoderState, color_count: usize,
                    scissor: vk::Rect2D, pad_colorless: bool, clear_rects: &[vk::ClearRect], domain: AccessDomain,
                    profile_label: Option<Arc<str>>) {
        let fragment = vk::PipelineStageFlags2::FRAGMENT_SHADER;
        if let Some(buffer) = &self.field_samples {
            // The gather writes primitive samples. The subsequent field draw
            // owns color and exact Z as storage images and only reads samples.
            let access = if self.ordered_images[1].is_some() {
                vk::AccessFlags2::SHADER_STORAGE_READ
            } else {
                vk::AccessFlags2::SHADER_STORAGE_WRITE
            };
            encoder.use_buffer(buffer, buffer_access(fragment, access));
        }
        for image in self.ordered_images.iter().flatten() {
            encoder.use_texture(image, image.range(), image_access(fragment,
                vk::AccessFlags2::SHADER_STORAGE_READ | vk::AccessFlags2::SHADER_STORAGE_WRITE,
                vk::ImageLayout::GENERAL));
        }
        for color in self.colors.iter().flatten() {
            encoder.use_texture(color.view, color.view.range(), image_access(
                vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT | if color.layout == vk::ImageLayout::RENDERING_LOCAL_READ_KHR {
                    vk::PipelineStageFlags2::FRAGMENT_SHADER
                } else { vk::PipelineStageFlags2::empty() },
                vk::AccessFlags2::COLOR_ATTACHMENT_READ | vk::AccessFlags2::COLOR_ATTACHMENT_WRITE |
                    if color.layout == vk::ImageLayout::RENDERING_LOCAL_READ_KHR { vk::AccessFlags2::INPUT_ATTACHMENT_READ }
                    else { vk::AccessFlags2::empty() },
                color.layout,
            ));
        }
        let [depth, stencil] = self.depth.as_ref().map_or([None; 2], |depth| {
            let access = depth.access();
            encoder.use_texture(depth.view, depth.view.range(), access);
            depth.attachments(access.layout)
        });
        let mut colors = [vk::RenderingAttachmentInfo::default(); COLOR_PLANES];
        for (native, color) in colors.iter_mut().zip(&self.colors[..color_count]) {
            *native = match color {
                None => vk::RenderingAttachmentInfo::default(),
                Some(color) => {
                    let clear = if convert::unsigned_color(color.view.format) {
                        vk::ClearValue {
                            color: vk::ClearColorValue {
                                uint32: [
                                    color.clear.r as u32,
                                    color.clear.g as u32,
                                    color.clear.b as u32,
                                    color.clear.a as u32,
                                ],
                            },
                        }
                    } else {
                        vk::ClearValue {
                            color: vk::ClearColorValue {
                                float32: [
                                    color.clear.r as f32,
                                    color.clear.g as f32,
                                    color.clear.b as f32,
                                    color.clear.a as f32,
                                ],
                            },
                        }
                    };
                    vk::RenderingAttachmentInfo::default()
                        .image_view(color.view.image_view())
                        .image_layout(color.layout)
                        .load_op(load_op(color.load))
                        .store_op(store_op(color.store))
                        .clear_value(clear)
                }
            };
        }
        // Match the unused native slot in pipeline.rs without adding a logical
        // attachment or a resource dependency to the depth-only pass.
        let native_colors = if color_count == 0 && pad_colorless { 1 }
            else { color_count };
        let pass = packet::PassBegin { area: scissor, colors, count: native_colors,
            profile_label, depth, stencil };
        encoder.emit_access_barriers(domain);
        encoder.begin_rendering(pass, clear_rects);
    }
}
impl RenderState {
    unsafe fn open(&mut self, device: &Device, encoder: &mut EncoderState, drawing: bool) -> AccessDomain {
        // With no draw there are no implicit descriptor/vertex consumers.
        // Still honor an explicitly declared field buffer, if any.
        let domain = if drawing || self.targets.field_samples.is_some() {
            AccessDomain::Both
        } else { AccessDomain::Images };
        self.targets.begin(encoder, self.color_count, self.render_area,
            device.adapter.driver_id == vk::DriverId::MESA_LLVMPIPE, &[], domain,
            self.profile_label.clone());
        if drawing {
            encoder.emit(Command::Viewport(self.viewport));
            encoder.emit(Command::Scissor(self.scissor));
            encoder.emit(Command::Blend(self.blend));
            encoder.emit(Command::Stencil(self.stencil_ref));
        }
        self.opened = true;
        domain
    }

    unsafe fn ready(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        let Some(pipeline) = &self.pipeline else {
            render_error(device, encoder, "Missing render pipeline");
            return false;
        };
        for (index, (binding, _)) in pipeline.color_inputs.iter().enumerate() {
            let source = self.sets.get(binding.group as usize).and_then(Option::as_ref)
                .and_then(|slot| slot.set.input_attachment(binding.binding));
            let attachment = self.targets.colors[index].as_ref().filter(|color|
                color.layout == vk::ImageLayout::RENDERING_LOCAL_READ_KHR);
            if !source.zip(attachment).is_some_and(|(image, color)| ptr::eq(image, color.view)) {
                render_error(device, encoder, "Ordered color input must bind the current attachment");
                return false;
            }
        }
        if pipeline.used_vertex_slots & !self.vertex_slots != 0 {
            render_error(device, encoder, "Missing vertex stream");
            return false;
        }
        let dirty = pipeline.used_sets & (self.sets_dirty | !self.applied_sets);
        let mut pending = dirty;
        while pending != 0 {
            let index = pending.trailing_zeros() as usize;
            pending &= pending - 1;
            if !validate_set(device, &pipeline.layout, &self.sets, index) {
                encoder.failed = true;
                return false;
            }
        }
        if !self.opened { self.open(device, encoder, true); }
        let pipeline = self.pipeline.as_ref().unwrap();
        if self.pipeline_dirty {
            encoder.emit(Command::Pipeline(vk::PipelineBindPoint::GRAPHICS, pipeline.raw,
                pipeline.profile_label.clone()));
            encoder.keep(Keep::Render(pipeline.clone()));
            self.pipeline_dirty = false;
        }
        if self.material_dirty {
            if pipeline.raster.is_some() {
                encoder.emit(Command::Material(pipeline.clone(), self.applied_material.take()));
                self.applied_material = Some(pipeline.clone());
            } else {
                self.applied_material = None;
            }
            self.material_dirty = false;
        }
        bind_sets(encoder, vk::PipelineBindPoint::GRAPHICS, pipeline.layout.raw, &mut self.sets, dirty);
        self.applied_sets |= dirty;
        self.sets_dirty &= !dirty;
        let mut slots = self.vertices_dirty & pipeline.used_vertex_slots;
        self.vertices_dirty &= !slots;
        while slots != 0 {
            let index = slots.trailing_zeros() as usize;
            slots &= slots - 1;
            let stream = self.vertices[index].as_ref().unwrap();
            encoder.emit(Command::Vertex(index as u32, stream.buffer.raw, stream.offset));
        }
        true
    }
}
pub(super) unsafe fn record_material(command: vk::CommandBuffer, pipeline: &RenderPipeline,
                                     prev_pipeline: Option<&Arc<RenderPipeline>>) {
    let material = pipeline.raster.as_ref().unwrap();
    let device = &pipeline.device;
    let prev = prev_pipeline.and_then(|p| p.raster.as_ref());
    if prev_pipeline.is_none_or(|p| !Arc::ptr_eq(&p.layout, &pipeline.layout))
        || prev.is_none_or(|m| m.parameters != material.parameters)
    {
        let parameters = std::slice::from_raw_parts(
            material.parameters.as_ptr().cast::<u8>(),
            std::mem::size_of_val(&material.parameters),
        );
        device.raw.cmd_push_constants(
            command,
            pipeline.layout.raw,
            vk::ShaderStageFlags::VERTEX | vk::ShaderStageFlags::FRAGMENT,
            0,
            parameters,
        );
    }
    if prev.is_none_or(|m| m.depth_test != material.depth_test) {
        device.raw.cmd_set_depth_test_enable(command, material.depth_test);
    }
    if prev.is_none_or(|m| m.depth_write != material.depth_write) {
        device.raw.cmd_set_depth_write_enable(command, material.depth_write);
    }
    if prev.is_none_or(|m| m.depth_compare != material.depth_compare) {
        device.raw.cmd_set_depth_compare_op(command, material.depth_compare);
    }
    if let Some(color) = &device.dynamic_color {
        if !material.blend_enable.is_empty() {
            if prev.is_none_or(|m| m.blend_enable != material.blend_enable) {
                color.cmd_set_color_blend_enable(command, 0, &material.blend_enable);
            }
            let equations_differ = prev.is_none_or(|m| {
                m.blend_equations.len() != material.blend_equations.len()
                    || m.blend_equations.iter().zip(&material.blend_equations).any(|(a, b)| {
                        a.src_color_blend_factor != b.src_color_blend_factor
                            || a.dst_color_blend_factor != b.dst_color_blend_factor
                            || a.color_blend_op != b.color_blend_op
                            || a.src_alpha_blend_factor != b.src_alpha_blend_factor
                            || a.dst_alpha_blend_factor != b.dst_alpha_blend_factor
                            || a.alpha_blend_op != b.alpha_blend_op
                    })
            });
            if equations_differ {
                color.cmd_set_color_blend_equation(command, 0, &material.blend_equations);
            }
            if prev.is_none_or(|m| m.write_masks != material.write_masks) {
                color.cmd_set_color_write_mask(command, 0, &material.write_masks);
            }
        }
    }
}
unsafe fn apply_state(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    pending: *const At1VkRenderDrawState,
) {
    let Some(p) = pending.as_ref() else {
        return;
    };
    if (p.setMask | p.vertexMask) & !3 != 0 {
        render_error(device, encoder, "Invalid batched draw slots");
        return;
    }
    if p.setPipeline != 0 {
        set_pipeline(device, encoder, state, p.pipeline);
    }
    for index in 0..2 {
        if p.setMask & (1 << index) != 0 {
            let binding = &p.sets[index];
            if binding.offsetCount > 2 {
                render_error(device, encoder, "Too many dynamic offsets");
                return;
            }
            set_group(
                device,
                encoder,
                state,
                index as u32,
                binding.set,
                &binding.offsets[..binding.offsetCount as usize],
            );
        }
        if p.vertexMask & (1 << index) != 0 {
            let v = &p.streams[index];
            set_vertex(
                device,
                encoder,
                state,
                index as u32,
                v.buffer,
                v.offset,
                v.size,
            );
        }
    }
    if p.setScissor != 0 {
        set_scissor(device, encoder, state, p.scissor);
        if encoder.failed { return; }
    }
    if p.setBlend != 0 {
        set_blend(encoder, state, &p.blend);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassDraw(
    h: At1VkRenderPass,
    v: u32,
    i: u32,
    first: u32,
    instance: u32,
) {
    with_render(h, |d, e, s| {
        if s.ready(d, e) {
            e.emit(Command::Draw(v, i, first, instance));
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassDrawWithState(
    h: At1VkRenderPass,
    p: *const At1VkRenderDrawState,
    v: u32,
    i: u32,
    first: u32,
    instance: u32,
) {
    with_render(h, |d, e, s| {
        apply_state(d, e, s, p);
        if !e.failed && s.ready(d, e) {
            e.emit(Command::Draw(v, i, first, instance));
        }
    });
}
unsafe fn indirect_buffer(device: &Device, buffer: At1VkBuffer, offset: u64, bytes: u64)
    -> Option<&'static Buffer> {
    if buffer.is_null() || offset % 4 != 0 {
        return None;
    }
    let buffer = ref_handle::<Buffer, _>(buffer);
    (same_device(device, &buffer.device) && buffer.usage & At1VkBufferUsage_Indirect != 0
        && offset.checked_add(bytes).is_some_and(|end| end <= buffer.size)).then_some(buffer)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassDrawIndirectWithState(
    h: At1VkRenderPass,
    p: *const At1VkRenderDrawState,
    b: At1VkBuffer,
    offset: u64,
    count: u32,
) {
    with_render(h, |d, e, s| {
        if count == 0 {
            return;
        }
        let Some(buffer) = indirect_buffer(d, b, offset, u64::from(count) * u64::from(INDIRECT_STRIDE)) else {
            render_error(d, e, "Invalid indirect draw range");
            return;
        };
        apply_state(d, e, s, p);
        e.retain_input(buffer);
        if !e.failed && s.ready(d, e) {
            let limit = if d.adapter.vk_features.multi_draw_indirect != 0 {
                d.adapter.properties.limits.max_draw_indirect_count
            } else { 1 };
            let mut first = 0;
            while first < count {
                let batch = (count - first).min(limit);
                e.emit(Command::DrawIndirect(buffer.raw, offset + u64::from(first) * u64::from(INDIRECT_STRIDE), batch));
                first += batch;
            }
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassDrawIndirectCountWithState(
    h: At1VkRenderPass,
    p: *const At1VkRenderDrawState,
    b: At1VkBuffer,
    offset: u64,
    c: At1VkBuffer,
    count_offset: u64,
    max: u32,
) {
    with_render(h, |d, e, s| {
        if max == 0 {
            return;
        }
        let buffers = indirect_buffer(d, b, offset, u64::from(max) * u64::from(INDIRECT_STRIDE))
            .zip(indirect_buffer(d, c, count_offset, 4));
        let Some((draws, count)) = buffers.filter(|_| d.has_feature(At1VkFeatureName_MultiDrawIndirectCount)
            && max <= d.adapter.properties.limits.max_draw_indirect_count) else {
            render_error(d, e, "Invalid indirect count draw");
            return;
        };
        apply_state(d, e, s, p);
        e.retain_input(draws);
        if c != b { e.retain_input(count); }
        if !e.failed && s.ready(d, e) {
            e.emit(Command::DrawCount(draws.raw, offset, count.raw, count_offset, max));
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1VkRenderPassEnd(h: At1VkRenderPass) {
    if h.is_null() {
        return;
    }
    let owner = ref_handle::<Encoder, _>(h);
    let scope = &mut *owner.pass.get();
    if let Some(mut pass) = scope.take() {
        let encoder = owner.state_mut();
        let domain = if pass.opened {
            AccessDomain::Both
        } else if !encoder.failed && pass.targets.has_attachment_side_effects() {
            pass.open(&owner.device, encoder, false)
        } else { return };
        encoder.emit(Command::EndRendering);
        encoder.end_access(domain);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn missing_color_attachment_array_fails_the_encoder() {
        unsafe {
            let device = test_api::device(ptr::null());
            let encoder = at1VkBeginEncoding(device);
            let pass = at1VkEncoderBeginRenderPass(encoder, &At1VkRenderPassDescriptor {
                colorAttachmentCount: 1,
                ..Default::default()
            });
            assert!(pass.is_null());
            assert!(at1VkEncoderFinish(encoder).is_null());
            at1VkEncoderRelease(encoder);
            at1VkDeviceRelease(device);
        }
    }
}
