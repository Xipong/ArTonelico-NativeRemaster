use super::*;

struct ColorAttachment {
    view: Arc<TextureView>,
    resolve: Option<Arc<TextureView>>,
    load: u32,
    store: u32,
    clear: At1HalColor,
}
struct DepthAttachment {
    view: Arc<TextureView>,
    depth_load: u32,
    depth_store: u32,
    stencil_load: u32,
    stencil_store: u32,
    clear: vk::ClearDepthStencilValue,
    depth_readonly: bool,
    stencil_readonly: bool,
}
struct VertexRange {
    buffer: Arc<Buffer>,
    offset: u64,
    size: u64,
}
struct RenderState {
    colors: Vec<Option<ColorAttachment>>,
    pad_colorless: bool,
    depth: Option<DepthAttachment>,
    extent: vk::Extent2D,
    samples: u32,
    timestamps: Option<Timestamps>,
    pipeline: Option<Arc<RenderPipeline>>,
    groups: Vec<Option<BoundGroup>>,
    vertices: Vec<Option<VertexRange>>,
    indirect: [Option<Arc<Buffer>>; 2],
    viewport: vk::Viewport,
    scissor: vk::Rect2D,
    blend: [f32; 4],
    stencil: u32,
    dependencies: PassResources,
    segment_buffers: HashSet<usize>,
    segment_images: HashSet<(usize, u32, u32)>,
    dependencies_dirty: bool,
    pipeline_dirty: bool,
    material_dirty: bool,
    groups_dirty: u64,
    applied_groups: u64,
    vertices_dirty: u32,
    native_open: bool,
    continued: bool,
    ended: bool,
}
pub(crate) struct RenderPass {
    encoder: Arc<Encoder>,
    state: UnsafeCell<RenderState>,
}
unsafe impl Sync for RenderPass {}
fn load_op(value: u32) -> vk::AttachmentLoadOp {
    match value {
        At1HalLoadOp_Clear => vk::AttachmentLoadOp::CLEAR,
        At1HalLoadOp_Load => vk::AttachmentLoadOp::LOAD,
        _ => vk::AttachmentLoadOp::DONT_CARE,
    }
}
fn overlap(a: &TextureView, b: &TextureView) -> bool {
    Arc::ptr_eq(&a.texture, &b.texture)
        && a.range.base_mip_level < b.range.base_mip_level + b.range.level_count
        && b.range.base_mip_level < a.range.base_mip_level + a.range.level_count
        && a.range.base_array_layer < b.range.base_array_layer + b.range.layer_count
        && b.range.base_array_layer < a.range.base_array_layer + a.range.layer_count
        && a.range.aspect_mask.intersects(b.range.aspect_mask)
}
fn render_error(device: &Device, encoder: &mut EncoderState, message: &str) {
    encoder.failed = true;
    fail(device, message);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderBeginRenderPass(
    handle: At1HalEncoder,
    desc: *const At1HalRenderPassDescriptor,
) -> At1HalRenderPass {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let encoder = clone_handle::<Encoder, _>(handle);
    let Some(desc) = desc.as_ref() else {
        return ptr::null_mut();
    };
    let Some(locked) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    if desc.colorAttachmentCount > 8 || !desc.occlusionQuerySet.is_null() {
        render_error(
            &encoder.device,
            locked,
            "Invalid render attachment count or unsupported occlusion query scope",
        );
        return ptr::null_mut();
    }
    let colors: Vec<_> = slice(desc.colorAttachments, desc.colorAttachmentCount)
        .iter()
        .map(|a| {
            (!a.view.is_null()).then(|| ColorAttachment {
                view: clone_handle::<TextureView, _>(a.view),
                resolve: (!a.resolveTarget.is_null())
                    .then(|| clone_handle::<TextureView, _>(a.resolveTarget)),
                load: a.loadOp,
                store: a.storeOp,
                clear: a.clearValue,
            })
        })
        .collect();
    let depth = desc.depthStencilAttachment.as_ref().and_then(|a| {
        (!a.view.is_null()).then(|| DepthAttachment {
            view: clone_handle::<TextureView, _>(a.view),
            depth_load: if a.depthReadOnly != 0 {
                At1HalLoadOp_Load
            } else {
                a.depthLoadOp
            },
            depth_store: a.depthStoreOp,
            stencil_load: if a.stencilReadOnly != 0 {
                At1HalLoadOp_Load
            } else {
                a.stencilLoadOp
            },
            stencil_store: a.stencilStoreOp,
            clear: vk::ClearDepthStencilValue {
                depth: if a.depthClearValue.is_finite() {
                    a.depthClearValue
                } else {
                    0.0
                },
                stencil: a.stencilClearValue,
            },
            depth_readonly: a.depthReadOnly != 0,
            stencil_readonly: a.stencilReadOnly != 0,
        })
    });
    let views: Vec<_> = colors
        .iter()
        .flatten()
        .flat_map(|a| std::iter::once(&a.view).chain(a.resolve.iter()))
        .chain(depth.iter().map(|a| &a.view))
        .collect();
    for (i, view) in views.iter().enumerate() {
        if !same_device(&encoder.device, &view.texture.device)
            || view.range.level_count != 1
            || view.range.layer_count != 1
            || views[i + 1..].iter().any(|b| overlap(view, b))
        {
            render_error(
                &encoder.device,
                locked,
                "Render attachments alias or have incompatible device/subresources",
            );
            return ptr::null_mut();
        }
    }
    let targets: Vec<_> = colors
        .iter()
        .flatten()
        .map(|a| &a.view)
        .chain(depth.iter().map(|a| &a.view))
        .collect();
    let Some(first) = targets.first() else {
        render_error(
            &encoder.device,
            locked,
            "Render pass requires an attachment",
        );
        return ptr::null_mut();
    };
    let mut extent = vk::Extent2D {
        width: u32::MAX,
        height: u32::MAX,
    };
    let samples = first.texture.sample_count;
    for view in &targets {
        if view.texture.sample_count != samples {
            render_error(
                &encoder.device,
                locked,
                "Render attachment sample counts differ",
            );
            return ptr::null_mut();
        }
        extent.width = extent
            .width
            .min((view.texture.size.width >> view.range.base_mip_level).max(1));
        extent.height = extent
            .height
            .min((view.texture.size.height >> view.range.base_mip_level).max(1));
    }
    for color in colors.iter().flatten() {
        if let Some(resolve) = &color.resolve {
            if samples == 1
                || resolve.texture.sample_count != 1
                || resolve.format != color.view.format
            {
                render_error(
                    &encoder.device,
                    locked,
                    "Invalid multisample resolve target",
                );
                return ptr::null_mut();
            }
        }
    }
    locked.active = true;
    let pad_colorless = encoder.device.adapter.driver_id == vk::DriverId::MESA_LLVMPIPE;
    arc_handle(Arc::new(RenderPass {
        encoder,
        state: UnsafeCell::new(RenderState {
            colors,
            pad_colorless,
            depth,
            extent,
            samples,
            timestamps: Timestamps::read(desc.timestampWrites),
            pipeline: None,
            groups: vec![None; MAX_BIND_GROUPS as usize],
            vertices: (0..MAX_VERTEX_BUFFERS).map(|_| None).collect(),
            indirect: [None, None],
            viewport: vk::Viewport {
                x: 0.,
                y: 0.,
                width: extent.width as f32,
                height: extent.height as f32,
                min_depth: 0.,
                max_depth: 1.,
            },
            scissor: vk::Rect2D {
                offset: vk::Offset2D { x: 0, y: 0 },
                extent,
            },
            blend: [0.; 4],
            stencil: 0,
            dependencies: PassResources::default(),
            segment_buffers: HashSet::new(),
            segment_images: HashSet::new(),
            dependencies_dirty: true,
            pipeline_dirty: true,
            material_dirty: true,
            groups_dirty: 0,
            applied_groups: 0,
            vertices_dirty: u32::MAX,
            native_open: false,
            continued: false,
            ended: false,
        }),
    }))
}
unsafe fn with_render(
    handle: At1HalRenderPass,
    operation: impl FnOnce(&Device, &mut EncoderState, &mut RenderState),
) {
    if handle.is_null() {
        return;
    }
    let pass = ref_handle::<RenderPass, _>(handle);
    let encoder = pass.encoder.state_mut();
    let state = &mut *pass.state.get();
    if !state.ended && !encoder.failed {
        operation(&pass.encoder.device, encoder, state);
    }
}
unsafe fn set_pipeline(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    handle: At1HalRenderPipeline,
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
    if pipeline.sample_count != state.samples
        || pipeline.color_formats.len() != state.colors.len()
        || pipeline
            .color_formats
            .iter()
            .zip(&state.colors)
            .any(|(format, color)| {
                *format
                    != color
                        .as_ref()
                        .map_or(vk::Format::UNDEFINED, |c| c.view.format)
            })
        || pipeline.depth_format != state.depth.as_ref().map(|d| d.view.format)
    {
        render_error(
            device,
            encoder,
            "Pipeline attachment formats or sample count do not match render pass",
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
    state.dependencies_dirty |= program_changed;
    if layout_changed { state.applied_groups = 0; }
}
unsafe fn set_group(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    index: u32,
    handle: At1HalBindGroup,
    offsets: &[u32],
) {
    match update_group(&mut state.groups, index, handle, offsets) {
        Some(changed) => {
            state.dependencies_dirty |= changed == GroupChange::Resources;
            if changed != GroupChange::Unchanged {
                state.groups_dirty |= 1u64 << index;
            }
        }
        None => render_error(device, encoder, "Render bind group index out of bounds"),
    }
}
unsafe fn set_vertex(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    index: u32,
    handle: At1HalBuffer,
    offset: u64,
    size: u64,
) {
    let Some(slot) = state.vertices.get_mut(index as usize) else {
        render_error(device, encoder, "Vertex slot out of bounds");
        return;
    };
    if handle.is_null() {
        state.dependencies_dirty |= slot.take().is_some();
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
        || buffer.usage & At1HalBufferUsage_Vertex == 0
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
        *slot = Some(VertexRange {
            buffer: clone_handle::<Buffer, _>(handle),
            offset,
            size,
        });
        state.dependencies_dirty = true;
    }
    state.vertices_dirty |= 1 << index;
}
unsafe fn set_scissor(encoder: &EncoderState, state: &mut RenderState, rect: vk::Rect2D) {
    if state.scissor == rect {
        return;
    }
    state.scissor = rect;
    if state.native_open {
        encoder.raw.cmd_set_scissor(encoder.command(), 0, &[rect]);
    }
}
unsafe fn set_blend(encoder: &EncoderState, state: &mut RenderState, color: &At1HalColor) {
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
    if state.native_open {
        encoder
            .raw
            .cmd_set_blend_constants(encoder.command(), &value);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetPipeline(h: At1HalRenderPass, p: At1HalRenderPipeline) {
    with_render(h, |d, e, s| set_pipeline(d, e, s, p));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetBindGroup(
    h: At1HalRenderPass,
    i: u32,
    g: At1HalBindGroup,
    n: usize,
    offsets: *const u32,
) {
    with_render(h, |d, e, s| set_group(d, e, s, i, g, slice(offsets, n)));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetVertexBuffer(
    h: At1HalRenderPass,
    i: u32,
    b: At1HalBuffer,
    o: u64,
    n: u64,
) {
    with_render(h, |d, e, s| set_vertex(d, e, s, i, b, o, n));
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetViewport(
    h: At1HalRenderPass,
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
        s.viewport = vk::Viewport {
            x,
            y,
            width,
            height,
            min_depth: min,
            max_depth: max,
        };
        if s.native_open {
            e.raw.cmd_set_viewport(e.command(), 0, &[s.viewport]);
        }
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
    with_render(h, |d, e, s| {
        if x > i32::MAX as u32
            || y > i32::MAX as u32
            || x.checked_add(w).is_none_or(|v| v > s.extent.width)
            || y.checked_add(height).is_none_or(|v| v > s.extent.height)
        {
            render_error(d, e, "Scissor outside render area");
            return;
        }
        set_scissor(
            e,
            s,
            vk::Rect2D {
                offset: vk::Offset2D {
                    x: x as i32,
                    y: y as i32,
                },
                extent: vk::Extent2D { width: w, height },
            },
        );
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetBlendConstant(
    h: At1HalRenderPass,
    c: *const At1HalColor,
) {
    if let Some(c) = c.as_ref() {
        with_render(h, |_, e, s| set_blend(e, s, c));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassSetStencilReference(h: At1HalRenderPass, value: u32) {
    with_render(h, |_, e, s| {
        s.stencil = value;
        if s.native_open {
            e.raw.cmd_set_stencil_reference(
                e.command(),
                vk::StencilFaceFlags::FRONT_AND_BACK,
                value,
            );
        }
    });
}

impl RenderState {
    fn covers_view(&self, view: &TextureView) -> bool {
        self.extent.width == (view.texture.size.width >> view.range.base_mip_level).max(1)
            && self.extent.height == (view.texture.size.height >> view.range.base_mip_level).max(1)
    }
    unsafe fn begin_native(&mut self, encoder: &mut EncoderState) -> bool {
        let color_access = image_access(
            vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT,
            vk::AccessFlags2::COLOR_ATTACHMENT_READ | vk::AccessFlags2::COLOR_ATTACHMENT_WRITE,
            vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL,
        );
        for color in self.colors.iter().flatten() {
            let full = !self.continued
                && color.load == At1HalLoadOp_Clear
                && self.covers_view(&color.view);
            encoder.use_texture(
                &color.view.texture,
                color.view.range,
                color_access,
                if full {
                    vk::ImageAspectFlags::COLOR
                } else {
                    vk::ImageAspectFlags::empty()
                },
            );
            if !self.continued {
                encoder.keep(Keep::View(color.view.clone()));
            }
            if let Some(resolve) = &color.resolve {
                encoder.use_texture(
                    &resolve.texture,
                    resolve.range,
                    color_access,
                    if self.covers_view(resolve) {
                        vk::ImageAspectFlags::COLOR
                    } else {
                        vk::ImageAspectFlags::empty()
                    },
                );
                if !self.continued {
                    encoder.keep(Keep::View(resolve.clone()));
                }
            }
        }
        if let Some(depth) = &self.depth {
            let mut overwritten = vk::ImageAspectFlags::empty();
            if !self.continued && self.covers_view(&depth.view) {
                if depth.depth_load == At1HalLoadOp_Clear {
                    overwritten |= vk::ImageAspectFlags::DEPTH;
                }
                if depth.stencil_load == At1HalLoadOp_Clear {
                    overwritten |= vk::ImageAspectFlags::STENCIL;
                }
            }
            let readonly = depth.depth_readonly
                && (!depth
                    .view
                    .range
                    .aspect_mask
                    .contains(vk::ImageAspectFlags::STENCIL)
                    || depth.stencil_readonly);
            let usage = image_access(
                vk::PipelineStageFlags2::EARLY_FRAGMENT_TESTS
                    | vk::PipelineStageFlags2::LATE_FRAGMENT_TESTS,
                vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_READ
                    | if readonly {
                        vk::AccessFlags2::empty()
                    } else {
                        vk::AccessFlags2::DEPTH_STENCIL_ATTACHMENT_WRITE
                    },
                if readonly {
                    vk::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL
                } else {
                    vk::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                },
            );
            encoder.use_texture(
                &depth.view.texture,
                depth.view.range,
                usage,
                overwritten & depth.view.range.aspect_mask,
            );
            if !self.continued {
                encoder.keep(Keep::View(depth.view.clone()));
            }
        }
        if !self.continued {
            if let Some(t) = &self.timestamps {
                t.prepare(encoder);
                if !encoder.failed {
                    t.write_begin(encoder);
                }
            }
        }
        if encoder.failed {
            return false;
        }
        let mut colors: Vec<_> = self
            .colors
            .iter()
            .map(|color| match color {
                None => vk::RenderingAttachmentInfo::default(),
                Some(color) => {
                    let clear = if matches!(
                        color.view.format,
                        vk::Format::R32_UINT
                            | vk::Format::R8_UINT
                            | vk::Format::R16_UINT
                            | vk::Format::R32G32_UINT
                            | vk::Format::R32G32B32A32_UINT
                    ) {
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
                    let mut info = vk::RenderingAttachmentInfo::default()
                        .image_view(color.view.raw)
                        .image_layout(vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL)
                        .load_op(if self.continued {
                            vk::AttachmentLoadOp::LOAD
                        } else {
                            load_op(color.load)
                        })
                        .store_op(vk::AttachmentStoreOp::STORE)
                        .clear_value(clear);
                    if let Some(resolve) = &color.resolve {
                        info = info
                            .resolve_image_view(resolve.raw)
                            .resolve_image_layout(vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL)
                            .resolve_mode(
                                if matches!(
                                    color.view.format,
                                    vk::Format::R8_UINT
                                        | vk::Format::R16_UINT
                                        | vk::Format::R32_UINT
                                        | vk::Format::R32G32_UINT
                                        | vk::Format::R32G32B32A32_UINT
                                ) {
                                    vk::ResolveModeFlags::SAMPLE_ZERO
                                } else {
                                    vk::ResolveModeFlags::AVERAGE
                                },
                            );
                    }
                    info
                }
            })
            .collect();
        // Match the unused native slot in pipeline.rs without adding a logical
        // attachment or a resource dependency to the depth-only pass.
        if colors.is_empty() && self.pad_colorless {
            colors.push(vk::RenderingAttachmentInfo::default());
        }
        let depth_info;
        let stencil_info;
        let mut info = vk::RenderingInfo::default()
            .render_area(vk::Rect2D {
                offset: vk::Offset2D { x: 0, y: 0 },
                extent: self.extent,
            })
            .layer_count(1)
            .color_attachments(&colors);
        if let Some(depth) = &self.depth {
            let readonly = depth.depth_readonly
                && (!depth
                    .view
                    .range
                    .aspect_mask
                    .contains(vk::ImageAspectFlags::STENCIL)
                    || depth.stencil_readonly);
            let layout = if readonly {
                vk::ImageLayout::DEPTH_STENCIL_READ_ONLY_OPTIMAL
            } else {
                vk::ImageLayout::DEPTH_STENCIL_ATTACHMENT_OPTIMAL
            };
            if depth
                .view
                .range
                .aspect_mask
                .contains(vk::ImageAspectFlags::DEPTH)
            {
                depth_info = vk::RenderingAttachmentInfo::default()
                    .image_view(depth.view.raw)
                    .image_layout(layout)
                    .load_op(if self.continued {
                        vk::AttachmentLoadOp::LOAD
                    } else {
                        load_op(depth.depth_load)
                    })
                    .store_op(vk::AttachmentStoreOp::STORE)
                    .clear_value(vk::ClearValue {
                        depth_stencil: depth.clear,
                    });
                info = info.depth_attachment(&depth_info);
            }
            if depth
                .view
                .range
                .aspect_mask
                .contains(vk::ImageAspectFlags::STENCIL)
            {
                stencil_info = vk::RenderingAttachmentInfo::default()
                    .image_view(depth.view.raw)
                    .image_layout(layout)
                    .load_op(if self.continued {
                        vk::AttachmentLoadOp::LOAD
                    } else {
                        load_op(depth.stencil_load)
                    })
                    .store_op(vk::AttachmentStoreOp::STORE)
                    .clear_value(vk::ClearValue {
                        depth_stencil: depth.clear,
                    });
                info = info.stencil_attachment(&stencil_info);
            }
        }
        let command = encoder.command();
        encoder.raw.cmd_begin_rendering(command, &info);
        encoder.raw.cmd_set_viewport(command, 0, &[self.viewport]);
        encoder.raw.cmd_set_scissor(command, 0, &[self.scissor]);
        encoder.raw.cmd_set_blend_constants(command, &self.blend);
        encoder.raw.cmd_set_stencil_reference(
            command,
            vk::StencilFaceFlags::FRONT_AND_BACK,
            self.stencil,
        );
        self.native_open = true;
        true
    }
    unsafe fn record_dependencies(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        let pipeline = self.pipeline.as_ref().unwrap();
        self.dependencies.clear();
        for (index, positions) in &pipeline.used_bindings {
            self.dependencies
                .add_group(&self.groups[*index].as_ref().unwrap().group, positions);
        }
        for slot in 0..self.vertices.len() {
            if pipeline.used_vertex_slots & (1 << slot) != 0 {
                let Some(stream) = &self.vertices[slot] else {
                    render_error(device, encoder, "Missing vertex stream");
                    return false;
                };
                self.dependencies.add_buffer(
                    &stream.buffer,
                    buffer_access(
                        vk::PipelineStageFlags2::VERTEX_INPUT,
                        vk::AccessFlags2::VERTEX_ATTRIBUTE_READ,
                    ),
                );
            }
        }
        for buffer in self.indirect.iter().flatten() {
            self.dependencies.add_buffer(
                buffer,
                buffer_access(
                    vk::PipelineStageFlags2::DRAW_INDIRECT,
                    vk::AccessFlags2::INDIRECT_COMMAND_READ,
                ),
            );
        }
        if self.dependencies.textures.iter().any(|(view, _)| {
            self.colors.iter().flatten().any(|color| {
                overlap(view, &color.view)
                    || color.resolve.as_ref().is_some_and(|r| overlap(view, r))
            }) || self.depth.as_ref().is_some_and(|d| overlap(view, &d.view))
        }) {
            render_error(device, encoder, "Render shader aliases an attachment");
            return false;
        }
        let native = encoder.native.as_ref().unwrap();
        let mut barrier = false;
        for (buffer, usage) in &self.dependencies.buffers {
            let key = Arc::as_ptr(buffer) as usize;
            if let Some(old) = native.buffers.get(&key) {
                let same = old.last.stage == usage.stage && old.last.access == usage.access;
                barrier |= buffer_hazard(old.last, *usage)
                    && !(same && self.segment_buffers.contains(&key));
            } else {
                barrier |= writes(usage.access);
            }
        }
        for (view, usage) in &self.dependencies.textures {
            for mip in view.range.base_mip_level..view.range.base_mip_level + view.range.level_count
            {
                for layer in view.range.base_array_layer
                    ..view.range.base_array_layer + view.range.layer_count
                {
                    let key = (Arc::as_ptr(&view.texture) as usize, mip, layer);
                    if let Some(old) = native.textures.get(&key) {
                        let same = old.last.layout == usage.layout
                            && old.last.access == usage.access
                            && old.last.stage == usage.stage;
                        barrier |= image_hazard(old.last, *usage)
                            && !(same && self.segment_images.contains(&key));
                    } else {
                        barrier |= image_hazard(view.texture.entry(), *usage);
                    }
                }
            }
        }
        if barrier && self.native_open {
            encoder.raw.cmd_end_rendering(encoder.command());
            self.native_open = false;
            self.continued = true;
            self.pipeline_dirty = true;
            self.applied_groups = 0;
            self.vertices_dirty = u32::MAX;
            self.segment_buffers.clear();
            self.segment_images.clear();
        }
        for (buffer, usage) in &self.dependencies.buffers {
            let key = Arc::as_ptr(buffer) as usize;
            let same = encoder
                .native
                .as_ref()
                .unwrap()
                .buffers
                .get(&key)
                .is_some_and(|old| {
                    old.last.stage == usage.stage && old.last.access == usage.access
                });
            if !same || !self.segment_buffers.contains(&key) {
                encoder.use_buffer(buffer, *usage, false);
                self.segment_buffers.insert(key);
            }
        }
        for (view, usage) in &self.dependencies.textures {
            for mip in view.range.base_mip_level..view.range.base_mip_level + view.range.level_count
            {
                for layer in view.range.base_array_layer
                    ..view.range.base_array_layer + view.range.layer_count
                {
                    let key = (Arc::as_ptr(&view.texture) as usize, mip, layer);
                    let same = encoder
                        .native
                        .as_ref()
                        .unwrap()
                        .textures
                        .get(&key)
                        .is_some_and(|old| {
                            old.last.stage == usage.stage
                                && old.last.access == usage.access
                                && old.last.layout == usage.layout
                        });
                    if !same || !self.segment_images.contains(&key) {
                        let mut range = image_range(&view.texture, mip, layer);
                        range.aspect_mask = view.range.aspect_mask;
                        encoder.use_texture(
                            &view.texture,
                            range,
                            *usage,
                            vk::ImageAspectFlags::empty(),
                        );
                        self.segment_images.insert(key);
                    }
                }
            }
        }
        self.dependencies_dirty = false;
        !encoder.failed
    }
    unsafe fn ready(&mut self, device: &Device, encoder: &mut EncoderState) -> bool {
        let Some(pipeline) = &self.pipeline else {
            render_error(device, encoder, "Missing render pipeline");
            return false;
        };
        for (index, _) in &pipeline.used_bindings {
            if (self.groups_dirty | !self.applied_groups) & (1 << index) != 0
                && !validate_group(device, &pipeline.layout, &self.groups, *index)
            {
                encoder.failed = true;
                return false;
            }
        }
        if self.dependencies_dirty && !self.record_dependencies(device, encoder) {
            return false;
        }
        if !self.native_open && !self.begin_native(encoder) {
            return false;
        }
        let command = encoder.command();
        let pipeline = self.pipeline.as_ref().unwrap();
        if self.pipeline_dirty {
            device
                .raw
                .cmd_bind_pipeline(command, vk::PipelineBindPoint::GRAPHICS, pipeline.raw);
            encoder.keep(Keep::Render(pipeline.clone()));
            self.pipeline_dirty = false;
        }
        if self.material_dirty {
            if let Some(material) = &pipeline.raster {
                let parameters = std::slice::from_raw_parts(
                    material.parameters.as_ptr().cast::<u8>(),
                    std::mem::size_of_val(&material.parameters));
                device.raw.cmd_push_constants(command, pipeline.layout.raw,
                    vk::ShaderStageFlags::VERTEX | vk::ShaderStageFlags::FRAGMENT,
                    0, parameters);
                device.raw.cmd_set_depth_test_enable(command, material.depth_test);
                device.raw.cmd_set_depth_write_enable(command, material.depth_write);
                device.raw.cmd_set_depth_compare_op(command, material.depth_compare);
                if let Some(color) = &device.dynamic_color {
                    color.cmd_set_color_blend_enable(command, 0, &material.blend_enable);
                    color.cmd_set_color_blend_equation(command, 0, &material.blend_equations);
                    color.cmd_set_color_write_mask(command, 0, &material.write_masks);
                }
            }
            self.material_dirty = false;
        }
        for (index, _) in &pipeline.used_bindings {
            let bit = 1 << index;
            if (self.groups_dirty | !self.applied_groups) & bit != 0 {
                let bound = self.groups[*index].as_mut().unwrap();
                device.raw.cmd_bind_descriptor_sets(
                    command,
                    vk::PipelineBindPoint::GRAPHICS,
                    pipeline.layout.raw,
                    *index as u32,
                    &[bound.group.raw],
                    &bound.offsets,
                );
                if !bound.retained {
                    encoder.keep(Keep::Group(bound.group.clone()));
                    bound.retained = true;
                }
                self.applied_groups |= bit;
                self.groups_dirty &= !bit;
            }
        }
        let mut slots = self.vertices_dirty & pipeline.used_vertex_slots;
        self.vertices_dirty &= !slots;
        while slots != 0 {
            let index = slots.trailing_zeros() as usize;
            slots &= slots - 1;
            let stream = self.vertices[index].as_ref().unwrap();
            device.raw.cmd_bind_vertex_buffers(
                command,
                index as u32,
                &[stream.buffer.raw],
                &[stream.offset],
            );
        }
        true
    }
}
unsafe fn apply_state(
    device: &Device,
    encoder: &mut EncoderState,
    state: &mut RenderState,
    pending: *const At1HalRenderDrawState,
) {
    let Some(p) = pending.as_ref() else {
        return;
    };
    if (p.groupMask | p.vertexMask) & !3 != 0 {
        render_error(device, encoder, "Invalid batched draw slots");
        return;
    }
    if p.setPipeline != 0 {
        set_pipeline(device, encoder, state, p.pipeline);
    }
    for index in 0..2 {
        if p.groupMask & (1 << index) != 0 {
            let binding = &p.groups[index];
            if binding.offsetCount > 2 {
                render_error(device, encoder, "Too many dynamic offsets");
                return;
            }
            set_group(
                device,
                encoder,
                state,
                index as u32,
                binding.group,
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
        let [x, y, width, height] = p.scissor;
        if x > i32::MAX as u32
            || y > i32::MAX as u32
            || x.checked_add(width).is_none_or(|v| v > state.extent.width)
            || y.checked_add(height)
                .is_none_or(|v| v > state.extent.height)
        {
            render_error(device, encoder, "Invalid batched scissor");
            return;
        }
        set_scissor(
            encoder,
            state,
            vk::Rect2D {
                offset: vk::Offset2D {
                    x: x as i32,
                    y: y as i32,
                },
                extent: vk::Extent2D { width, height },
            },
        );
    }
    if p.setBlend != 0 {
        set_blend(encoder, state, &p.blend);
    }
}
unsafe fn set_indirect(state: &mut RenderState, handles: [At1HalBuffer; 2]) {
    for (slot, handle) in state.indirect.iter_mut().zip(handles) {
        if slot.as_ref().map_or(ptr::null(), Arc::as_ptr) != handle.cast() {
            *slot = (!handle.is_null()).then(|| clone_handle::<Buffer, _>(handle));
            state.dependencies_dirty = true;
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDraw(
    h: At1HalRenderPass,
    v: u32,
    i: u32,
    first: u32,
    instance: u32,
) {
    with_render(h, |d, e, s| {
        set_indirect(s, [ptr::null_mut(); 2]);
        if s.ready(d, e) {
            d.raw.cmd_draw(e.command(), v, i, first, instance);
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawWithState(
    h: At1HalRenderPass,
    p: *const At1HalRenderDrawState,
    v: u32,
    i: u32,
    first: u32,
    instance: u32,
) {
    with_render(h, |d, e, s| {
        apply_state(d, e, s, p);
        set_indirect(s, [ptr::null_mut(); 2]);
        if !e.failed && s.ready(d, e) {
            d.raw.cmd_draw(e.command(), v, i, first, instance);
        }
    });
}
unsafe fn indirect_valid(device: &Device, buffer: At1HalBuffer, offset: u64, bytes: u64) -> bool {
    if buffer.is_null() || offset % 4 != 0 {
        return false;
    }
    let buffer = ref_handle::<Buffer, _>(buffer);
    same_device(device, &buffer.device)
        && buffer.usage & At1HalBufferUsage_Indirect != 0
        && offset
            .checked_add(bytes)
            .is_some_and(|end| end <= buffer.size)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawIndirectWithState(
    h: At1HalRenderPass,
    p: *const At1HalRenderDrawState,
    b: At1HalBuffer,
    offset: u64,
    count: u32,
) {
    with_render(h, |d, e, s| {
        if count == 0 {
            return;
        }
        if !indirect_valid(d, b, offset, u64::from(count) * 16) {
            render_error(d, e, "Invalid indirect draw range");
            return;
        }
        apply_state(d, e, s, p);
        set_indirect(s, [b, ptr::null_mut()]);
        if !e.failed && s.ready(d, e) {
            let buffer = ref_handle::<Buffer, _>(b);
            if d.has_feature(At1HalFeatureName_MultiDrawIndirectCount) {
                d.raw
                    .cmd_draw_indirect(e.command(), buffer.raw, offset, count, 16);
            } else {
                for n in 0..count {
                    d.raw.cmd_draw_indirect(
                        e.command(),
                        buffer.raw,
                        offset + u64::from(n) * 16,
                        1,
                        16,
                    );
                }
            }
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassDrawIndirectCountWithState(
    h: At1HalRenderPass,
    p: *const At1HalRenderDrawState,
    b: At1HalBuffer,
    offset: u64,
    c: At1HalBuffer,
    count_offset: u64,
    max: u32,
) {
    with_render(h, |d, e, s| {
        if max == 0 {
            return;
        }
        if !d.has_feature(At1HalFeatureName_MultiDrawIndirectCount)
            || !indirect_valid(d, b, offset, u64::from(max) * 16)
            || !indirect_valid(d, c, count_offset, 4)
        {
            render_error(d, e, "Invalid indirect count draw");
            return;
        }
        apply_state(d, e, s, p);
        set_indirect(s, [b, c]);
        if !e.failed && s.ready(d, e) {
            d.raw.cmd_draw_indirect_count(
                e.command(),
                ref_handle::<Buffer, _>(b).raw,
                offset,
                ref_handle::<Buffer, _>(c).raw,
                count_offset,
                max,
                16,
            );
        }
    });
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPassEnd(h: At1HalRenderPass) {
    if h.is_null() {
        return;
    }
    let pass = ref_handle::<RenderPass, _>(h);
    let encoder = pass.encoder.state_mut();
    let state = &mut *pass.state.get();
    if state.ended {
        return;
    }
    if state.native_open || (!encoder.failed && state.begin_native(encoder)) {
        encoder.raw.cmd_end_rendering(encoder.command());
        state.native_open = false;
        if let Some(t) = &state.timestamps {
            t.write_end(&encoder);
        }
    }
    state.ended = true;
    encoder.active = false;
}
impl Drop for RenderPass {
    fn drop(&mut self) {
        let encoder = unsafe { self.encoder.state_mut() };
        let state = self.state.get_mut();
        if !state.ended {
            if state.native_open {
                unsafe {
                    encoder.raw.cmd_end_rendering(encoder.command());
                }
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
