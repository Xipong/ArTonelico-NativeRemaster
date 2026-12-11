//! The visual owner resolves and validates resources while publishing a picture.
//! Its encoder owns the same resource leases as an immediate encoder. Only
//! native command recording moves to the submission worker. Borrowed Vulkan
//! arrays live in reusable packet storage until that worker consumes them.
use super::*;
use std::ops::Range;

pub(super) enum Command {
    Viewport(vk::Viewport),
    Scissor(vk::Rect2D),
    Blend([f32; 4]),
    Stencil(u32),
    Graphics(Arc<RenderPipeline>),
    Compute(Arc<ComputePipeline>),
    Vertex(u32, vk::Buffer, u64),
    Material(Arc<RenderPipeline>, state::MaterialChanges),
    Draw(u32, u32, u32, u32),
    DrawIndirect(vk::Buffer, u64, u32),
    DrawCount(vk::Buffer, u64, vk::Buffer, u64, u32),
    Dispatch([u32; 3]),
    EndRendering,
    Fill(vk::Buffer, u64, u64),
    CopyBuffer(vk::Buffer, vk::Buffer, vk::BufferCopy),
    UploadBuffer(vk::Buffer, vk::Buffer, vk::BufferCopy),
    Label(Arc<Device>, String),
}
impl Command {
    unsafe fn record(&self, raw: &ash::Device, cb: vk::CommandBuffer) {
        use Command::*;
        match self {
            Viewport(value) => raw.cmd_set_viewport(cb, 0, std::slice::from_ref(value)),
            Scissor(value) => raw.cmd_set_scissor(cb, 0, std::slice::from_ref(value)),
            Blend(value) => raw.cmd_set_blend_constants(cb, value),
            Stencil(value) => raw.cmd_set_stencil_reference(cb, vk::StencilFaceFlags::FRONT_AND_BACK, *value),
            Graphics(pipeline) => raw.cmd_bind_pipeline(cb, vk::PipelineBindPoint::GRAPHICS, pipeline.raw),
            Compute(pipeline) => raw.cmd_bind_pipeline(cb, vk::PipelineBindPoint::COMPUTE, pipeline.raw),
            Vertex(slot, buffer, offset) => raw.cmd_bind_vertex_buffers(cb, *slot,
                std::slice::from_ref(buffer), std::slice::from_ref(offset)),
            Material(pipeline, changes) => render::record_material(cb, pipeline, *changes),
            Draw(v, i, first, instance) => raw.cmd_draw(cb, *v, *i, *first, *instance),
            DrawIndirect(b, offset, count) => raw.cmd_draw_indirect(cb, *b, *offset, *count, INDIRECT_STRIDE),
            DrawCount(b, offset, c, count_offset, max) =>
                raw.cmd_draw_indirect_count(cb, *b, *offset, *c, *count_offset, *max, INDIRECT_STRIDE),
            Dispatch([x, y, z]) => raw.cmd_dispatch(cb, *x, *y, *z),
            EndRendering => raw.cmd_end_rendering(cb),
            Fill(buffer, offset, size) => raw.cmd_fill_buffer(cb, *buffer, *offset, *size, 0),
            CopyBuffer(source, dest, region) | UploadBuffer(source, dest, region) =>
                raw.cmd_copy_buffer(cb, *source, *dest, std::slice::from_ref(region)),
            Label(device, name) => device.command_label(cb, name),
        }
    }
}

pub(super) enum ImageCopy {
    ToImage(vk::Buffer, vk::Image, vk::BufferImageCopy),
    ToBuffer(vk::Image, vk::Buffer, vk::BufferImageCopy),
    Image(vk::Image, vk::ImageLayout, vk::Image, vk::ImageLayout, vk::ImageCopy),
}
impl ImageCopy {
    unsafe fn record(&self, raw: &ash::Device, cb: vk::CommandBuffer) {
        use std::slice::from_ref;
        match self {
            Self::ToImage(b, i, region) => raw.cmd_copy_buffer_to_image(cb, *b, *i,
                vk::ImageLayout::TRANSFER_DST_OPTIMAL, from_ref(region)),
            Self::ToBuffer(i, b, region) => raw.cmd_copy_image_to_buffer(cb, *i,
                vk::ImageLayout::TRANSFER_SRC_OPTIMAL, *b, from_ref(region)),
            Self::Image(src, from, dst, to, region) =>
                raw.cmd_copy_image(cb, *src, *from, *dst, *to, from_ref(region)),
        }
    }
}

// Attachments and barriers are constructed by this backend without pNext
// chains. Their image views, buffers and descriptor sets are retained by the
// encoder, including on cancellation before replay.
#[derive(Default)]
pub(super) struct PassBegin {
    pub profile_label: Option<Arc<str>>,
    pub area: vk::Rect2D,
    pub colors: [vk::RenderingAttachmentInfo<'static>; COLOR_PLANES],
    pub count: usize,
    pub depth: Option<vk::RenderingAttachmentInfo<'static>>,
    pub stencil: Option<vk::RenderingAttachmentInfo<'static>>,
}
impl PassBegin {
    unsafe fn record(&self, raw: &ash::Device, cb: vk::CommandBuffer, clear_rects: &[vk::ClearRect]) {
        let mut info = vk::RenderingInfo::default().render_area(self.area).layer_count(1)
            .color_attachments(&self.colors[..self.count]);
        if let Some(depth) = &self.depth { info = info.depth_attachment(depth); }
        if let Some(stencil) = &self.stencil { info = info.stencil_attachment(stencil); }
        raw.cmd_begin_rendering(cb, &info);
        if !clear_rects.is_empty() {
            let mut attachments = smallvec::SmallVec::<[vk::ClearAttachment; COLOR_PLANES + 1]>::new();
            for (slot, color) in self.colors[..self.count].iter().enumerate() {
                if color.image_view != vk::ImageView::null() {
                    attachments.push(vk::ClearAttachment::default().aspect_mask(vk::ImageAspectFlags::COLOR)
                        .color_attachment(slot as u32).clear_value(color.clear_value));
                }
            }
            if let Some(depth) = &self.depth {
                attachments.push(vk::ClearAttachment::default().aspect_mask(vk::ImageAspectFlags::DEPTH)
                    .clear_value(depth.clear_value));
            }
            raw.cmd_clear_attachments(cb, &attachments, clear_rects);
        }
    }
}

enum Entry {
    Command(Command),
    ImageCopy(usize),
    Begin(usize),
    BeginClear(usize, Range<usize>),
    Barriers(Range<usize>, Range<usize>),
    Sets(vk::PipelineBindPoint, vk::PipelineLayout, u32, Range<usize>, Range<usize>),
    UploadImage(vk::Buffer, vk::Image, Range<usize>, &'static str),
}
#[derive(Default)]
pub(super) struct Packet {
    pub deferred: bool,
    pub state: state::CommandState,
    entries: Vec<Entry>,
    buffers: Vec<vk::BufferMemoryBarrier2<'static>>,
    images: Vec<vk::ImageMemoryBarrier2<'static>>,
    sets: Vec<vk::DescriptorSet>,
    offsets: Vec<u32>,
    passes: Vec<PassBegin>,
    clear_rects: Vec<vk::ClearRect>,
    copies: Vec<ImageCopy>,
    upload_regions: Vec<vk::BufferImageCopy>,
}
fn append<T: Copy>(dst: &mut Vec<T>, values: &[T]) -> Range<usize> {
    let first = dst.len();
    dst.extend_from_slice(values);
    first..dst.len()
}
impl Packet {
    pub(super) fn is_empty(&self) -> bool { self.entries.is_empty() }
    pub unsafe fn barriers(&mut self, raw: &ash::Device, cb: vk::CommandBuffer,
        buffers: &[vk::BufferMemoryBarrier2<'static>], images: &[vk::ImageMemoryBarrier2<'static>]) {
        if self.deferred {
            self.entries.push(Entry::Barriers(append(&mut self.buffers, buffers), append(&mut self.images, images)));
        } else {
            raw.cmd_pipeline_barrier2(cb, &vk::DependencyInfo::default()
                .buffer_memory_barriers(buffers).image_memory_barriers(images));
        }
    }
    pub unsafe fn bind(&mut self, raw: &ash::Device, cb: vk::CommandBuffer,
        point: vk::PipelineBindPoint, layout: vk::PipelineLayout, first: u32,
        sets: &[vk::DescriptorSet], offsets: &[u32]) {
        self.state.work.descriptorBindCommands += 1;
        if self.deferred {
            self.entries.push(Entry::Sets(point, layout, first,
                append(&mut self.sets, sets), append(&mut self.offsets, offsets)));
        } else {
            raw.cmd_bind_descriptor_sets(cb, point, layout, first, sets, offsets);
        }
    }
    pub(super) fn timing_query_count(&self) -> u32 {
        // Each entry can open at most one two-query interval.
        self.entries.len().saturating_mul(2).clamp(2, 65_536) as u32
    }
    pub unsafe fn replay(&mut self, raw: &ash::Device, cb: vk::CommandBuffer,
                         detail: &mut Option<pass_timing::RecorderTiming>) {
        for entry in &self.entries {
            match entry {
                Entry::Command(op) => record_command(op, raw, cb, detail),
                Entry::ImageCopy(i) => record_image_copy(&self.copies[*i], raw, cb, detail),
                Entry::Begin(i) => record_pass(&self.passes[*i], raw, cb, &[], detail),
                Entry::BeginClear(i, rects) => record_pass(&self.passes[*i], raw, cb, &self.clear_rects[rects.clone()], detail),
                Entry::Barriers(b, i) => raw.cmd_pipeline_barrier2(cb, &vk::DependencyInfo::default()
                    .buffer_memory_barriers(&self.buffers[b.clone()]).image_memory_barriers(&self.images[i.clone()])),
                Entry::Sets(p, l, first, s, o) =>
                    raw.cmd_bind_descriptor_sets(cb, *p, *l, *first, &self.sets[s.clone()], &self.offsets[o.clone()]),
                Entry::UploadImage(source, target, regions, label) =>
                    record_upload_image(raw, cb, *source, *target, &self.upload_regions[regions.clone()], label, detail),
            }
        }
        self.clear();
    }
    pub fn clear(&mut self) {
        self.state.clear();
        self.entries.clear();
        self.buffers.clear();
        self.images.clear();
        self.sets.clear();
        self.offsets.clear();
        self.passes.clear();
        self.clear_rects.clear();
        self.copies.clear();
        self.upload_regions.clear();
        self.deferred = false;
    }
}

// One instrumentation path for immediate recording and deferred replay.
unsafe fn record_command(op: &Command, raw: &ash::Device, cb: vk::CommandBuffer,
                         detail: &mut Option<pass_timing::RecorderTiming>) {
    let Some(detail) = detail.as_mut() else { op.record(raw, cb); return; };
    let slot = match op {
        Command::Graphics(pipeline) => {
            detail.bind(cb, vk::PipelineBindPoint::GRAPHICS, pipeline.raw, pipeline.profile_label.as_ref()); None
        }
        Command::Compute(pipeline) => {
            detail.bind(cb, vk::PipelineBindPoint::COMPUTE, pipeline.raw, pipeline.profile_label.as_ref()); None
        }
        Command::Draw(..) | Command::DrawIndirect(..) | Command::DrawCount(..) => {
            detail.draw(cb); None
        }
        Command::Dispatch(..) => detail.dispatch(cb),
        Command::EndRendering => { detail.end_graphics(cb); None }
        Command::Fill(..) => detail.transfer(cb, "fill-buffer", None),
        Command::CopyBuffer(..) => detail.transfer(cb, "copy-buffer", None),
        Command::UploadBuffer(..) => detail.transfer(cb, "upload-buffer", Some("device-upload")),
        Command::Label(_, label) => { detail.marker(label); None }
        _ => None,
    };
    op.record(raw, cb);
    detail.end(cb, slot);
    if matches!(op, Command::EndRendering) { detail.end_render(cb); }
}
unsafe fn record_pass(pass: &PassBegin, raw: &ash::Device, cb: vk::CommandBuffer,
                      clear_rects: &[vk::ClearRect], detail: &mut Option<pass_timing::RecorderTiming>) {
    if let Some(detail) = detail.as_mut() { detail.begin_render(cb, pass.profile_label.as_ref()); }
    pass.record(raw, cb, clear_rects);
}
unsafe fn record_image_copy(op: &ImageCopy, raw: &ash::Device, cb: vk::CommandBuffer,
                            detail: &mut Option<pass_timing::RecorderTiming>) {
    let slot = detail.as_mut().and_then(|detail| detail.transfer(cb, match op {
        ImageCopy::ToImage(..) => "buffer-to-image",
        ImageCopy::ToBuffer(..) => "image-to-buffer",
        ImageCopy::Image(..) => "copy-image",
    }, None));
    op.record(raw, cb);
    if let Some(detail) = detail.as_mut() { detail.end(cb, slot); }
}
unsafe fn record_upload_image(raw: &ash::Device, cb: vk::CommandBuffer,
    source: vk::Buffer, target: vk::Image, regions: &[vk::BufferImageCopy], label: &str,
    detail: &mut Option<pass_timing::RecorderTiming>) {
    let slot = detail.as_mut().and_then(|detail| detail.transfer(cb, label, Some("device-upload")));
    raw.cmd_copy_buffer_to_image(cb, source, target, vk::ImageLayout::TRANSFER_DST_OPTIMAL, regions);
    if let Some(detail) = detail.as_mut() { detail.end(cb, slot); }
}
impl EncoderState {
    pub(super) unsafe fn emit(&mut self, mut op: Command) -> bool {
        let native = self.native.as_mut().unwrap();
        if !native.packet.state.compile(&mut op) { return false; }
        if native.packet.deferred { native.packet.entries.push(Entry::Command(op)); }
        else { record_command(&op, &self.raw, native.command, &mut native.detail); }
        true
    }
    pub(super) unsafe fn begin_rendering(&mut self, pass: PassBegin, clear_rects: &[vk::ClearRect]) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred {
            let index = native.packet.passes.len();
            let entry = if clear_rects.is_empty() { Entry::Begin(index) }
                else { Entry::BeginClear(index, append(&mut native.packet.clear_rects, clear_rects)) };
            native.packet.entries.push(entry);
            native.packet.passes.push(pass);
        } else { record_pass(&pass, &self.raw, native.command, clear_rects, &mut native.detail); }
    }
    pub(super) unsafe fn copy_image(&mut self, op: ImageCopy) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred {
            native.packet.entries.push(Entry::ImageCopy(native.packet.copies.len()));
            native.packet.copies.push(op);
        } else { record_image_copy(&op, &self.raw, native.command, &mut native.detail); }
    }
    pub(super) unsafe fn upload_image(&mut self, source: vk::Buffer, target: vk::Image,
        regions: &[vk::BufferImageCopy], label: &'static str) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred {
            let regions = append(&mut native.packet.upload_regions, regions);
            native.packet.entries.push(Entry::UploadImage(source, target, regions, label));
        } else {
            record_upload_image(&self.raw, native.command, source, target, regions, label, &mut native.detail);
        }
    }
}

#[cfg(test)]
mod tests;
