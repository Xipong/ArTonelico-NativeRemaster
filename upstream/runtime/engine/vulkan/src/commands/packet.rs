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
    Pipeline(vk::PipelineBindPoint, vk::Pipeline),
    Vertex(u32, vk::Buffer, u64),
    Material(Arc<RenderPipeline>, Option<Arc<RenderPipeline>>),
    Draw(u32, u32, u32, u32),
    DrawIndirect(vk::Buffer, u64, u32),
    DrawCount(vk::Buffer, u64, vk::Buffer, u64, u32),
    Dispatch([u32; 3]),
    EndRendering,
    Fill(vk::Buffer, u64, u64),
    CopyBuffer(vk::Buffer, vk::Buffer, vk::BufferCopy),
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
            Pipeline(point, pipeline) => raw.cmd_bind_pipeline(cb, *point, *pipeline),
            Vertex(slot, buffer, offset) => raw.cmd_bind_vertex_buffers(cb, *slot,
                std::slice::from_ref(buffer), std::slice::from_ref(offset)),
            Material(pipeline, previous) => render::record_material(cb, pipeline, previous.as_ref()),
            Draw(v, i, first, instance) => raw.cmd_draw(cb, *v, *i, *first, *instance),
            DrawIndirect(b, offset, count) => raw.cmd_draw_indirect(cb, *b, *offset, *count, 16),
            DrawCount(b, offset, c, count_offset, max) =>
                raw.cmd_draw_indirect_count(cb, *b, *offset, *c, *count_offset, *max, 16),
            Dispatch([x, y, z]) => raw.cmd_dispatch(cb, *x, *y, *z),
            EndRendering => raw.cmd_end_rendering(cb),
            Fill(buffer, offset, size) => raw.cmd_fill_buffer(cb, *buffer, *offset, *size, 0),
            CopyBuffer(source, dest, region) =>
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
}
#[derive(Default)]
pub(super) struct Packet {
    pub deferred: bool,
    entries: Vec<Entry>,
    buffers: Vec<vk::BufferMemoryBarrier2<'static>>,
    images: Vec<vk::ImageMemoryBarrier2<'static>>,
    sets: Vec<vk::DescriptorSet>,
    offsets: Vec<u32>,
    passes: Vec<PassBegin>,
    clear_rects: Vec<vk::ClearRect>,
    copies: Vec<ImageCopy>,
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
        if self.deferred {
            self.entries.push(Entry::Sets(point, layout, first,
                append(&mut self.sets, sets), append(&mut self.offsets, offsets)));
        } else {
            raw.cmd_bind_descriptor_sets(cb, point, layout, first, sets, offsets);
        }
    }
    pub unsafe fn replay(&mut self, raw: &ash::Device, cb: vk::CommandBuffer) {
        for entry in &self.entries {
            match entry {
                Entry::Command(op) => op.record(raw, cb),
                Entry::ImageCopy(i) => self.copies[*i].record(raw, cb),
                Entry::Begin(i) => self.passes[*i].record(raw, cb, &[]),
                Entry::BeginClear(i, rects) => self.passes[*i].record(raw, cb, &self.clear_rects[rects.clone()]),
                Entry::Barriers(b, i) => raw.cmd_pipeline_barrier2(cb, &vk::DependencyInfo::default()
                    .buffer_memory_barriers(&self.buffers[b.clone()]).image_memory_barriers(&self.images[i.clone()])),
                Entry::Sets(p, l, first, s, o) =>
                    raw.cmd_bind_descriptor_sets(cb, *p, *l, *first, &self.sets[s.clone()], &self.offsets[o.clone()]),
            }
        }
        self.clear();
    }
    pub fn clear(&mut self) {
        self.entries.clear();
        self.buffers.clear();
        self.images.clear();
        self.sets.clear();
        self.offsets.clear();
        self.passes.clear();
        self.clear_rects.clear();
        self.copies.clear();
        self.deferred = false;
    }
}

impl EncoderState {
    pub(super) unsafe fn emit(&mut self, op: Command) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred { native.packet.entries.push(Entry::Command(op)); }
        else { op.record(&self.raw, native.command); }
    }
    pub(super) unsafe fn begin_rendering(&mut self, pass: PassBegin, clear_rects: &[vk::ClearRect]) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred {
            let index = native.packet.passes.len();
            let entry = if clear_rects.is_empty() { Entry::Begin(index) }
                else { Entry::BeginClear(index, append(&mut native.packet.clear_rects, clear_rects)) };
            native.packet.entries.push(entry);
            native.packet.passes.push(pass);
        } else { pass.record(&self.raw, native.command, clear_rects); }
    }
    pub(super) unsafe fn copy_image(&mut self, op: ImageCopy) {
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred {
            native.packet.entries.push(Entry::ImageCopy(native.packet.copies.len()));
            native.packet.copies.push(op);
        } else { op.record(&self.raw, native.command); }
    }
}

#[cfg(test)]
mod tests;
