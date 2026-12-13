//! The native command buffer owns applied state. A logical rendering scope
//! owns validation and attachments, but ending it does not discard Vulkan
//! pipeline, descriptor, vertex or dynamic state. Compile only the changes.
use super::*;

#[derive(Clone, Copy, Default)]
pub(super) struct MaterialChanges(u8);
impl MaterialChanges {
    pub const PARAMETERS: u8 = 1 << 0;
    pub const DEPTH_TEST: u8 = 1 << 1;
    pub const DEPTH_WRITE: u8 = 1 << 2;
    pub const DEPTH_COMPARE: u8 = 1 << 3;
    pub const BLEND_ENABLE: u8 = 1 << 4;
    pub const BLEND_EQUATIONS: u8 = 1 << 5;
    pub const WRITE_MASKS: u8 = 1 << 6;

    pub fn contains(self, bit: u8) -> bool { self.0 & bit != 0 }
    fn set(&mut self, bit: u8, changed: bool) { if changed { self.0 |= bit; } }
    fn between(previous: Option<&RenderPipeline>, next: &RenderPipeline) -> Self {
        let material = next.raster.as_ref().unwrap();
        let old = previous.and_then(|pipeline| pipeline.raster.as_ref());
        let mut changes = Self::default();
        changes.set(Self::PARAMETERS, previous.is_none_or(|pipeline|
            !pipeline.layout.push_constants_compatible(&next.layout))
            || old.is_none_or(|state| state.parameters != material.parameters));
        changes.set(Self::DEPTH_TEST, old.is_none_or(|state| state.depth_test != material.depth_test));
        changes.set(Self::DEPTH_WRITE, old.is_none_or(|state| state.depth_write != material.depth_write));
        changes.set(Self::DEPTH_COMPARE, old.is_none_or(|state| state.depth_compare != material.depth_compare));
        if next.device.dynamic_color.is_some() && !next.color_formats.is_empty() {
            // A depth-only draw did not establish either dynamic color lane.
            let old = previous.filter(|pipeline| !pipeline.color_formats.is_empty()).and(old);
            changes.set(Self::BLEND_ENABLE, old.is_none_or(|state| state.blend_enable != material.blend_enable));
            changes.set(Self::WRITE_MASKS, old.is_none_or(|state| state.write_masks != material.write_masks));
            changes.set(Self::BLEND_EQUATIONS, old.is_none_or(|state|
                state.blend_equations.iter().zip(&material.blend_equations).any(|(a, b)|
                    a.src_color_blend_factor != b.src_color_blend_factor
                    || a.dst_color_blend_factor != b.dst_color_blend_factor
                    || a.color_blend_op != b.color_blend_op
                    || a.src_alpha_blend_factor != b.src_alpha_blend_factor
                    || a.dst_alpha_blend_factor != b.dst_alpha_blend_factor
                    || a.alpha_blend_op != b.alpha_blend_op)));
        }
        changes
    }
}

struct NativeDescriptor {
    layout: Arc<PipelineLayout>,
    raw: vk::DescriptorSet,
    offsets: smallvec::SmallVec<[u32; 2]>,
    valid: bool,
}
#[derive(Default)]
struct DescriptorBindings {
    sets: [Option<NativeDescriptor>; MAX_DESCRIPTOR_SETS as usize],
}
impl DescriptorBindings {
    fn unchanged(&self, layout: &PipelineLayout, index: usize, bound: &BoundDescriptorSet) -> bool {
        self.sets[index].as_ref().is_some_and(|old| old.valid && old.raw == bound.set.raw
            && old.offsets == bound.offsets
            && old.layout.compatible_for_set(layout, index))
    }

    fn write(&mut self, layout: &Arc<PipelineLayout>, index: usize, bound: &BoundDescriptorSet) {
        // Binding set N can poison incompatible lower sets. If N's previous
        // layout is incompatible, it also poisons every higher set. Preserve
        // the disturbing layout even in poisoned slots for subsequent binds.
        // https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html#descriptorsets-compatibility
        let disturb_higher = self.sets[index].as_ref()
            .is_none_or(|old| !old.layout.compatible_for_set(layout, index));
        for (other, slot) in self.sets.iter_mut().enumerate() {
            let Some(old) = slot else { continue };
            if (other < index && !old.layout.compatible_for_set(layout, other))
                || (other > index && disturb_higher) {
                old.valid = false;
                old.layout = layout.clone();
            }
        }
        if let Some(old) = &mut self.sets[index] {
            old.layout = layout.clone();
            old.raw = bound.set.raw;
            old.offsets.clear();
            old.offsets.extend_from_slice(&bound.offsets);
            old.valid = true;
        } else {
            self.sets[index] = Some(NativeDescriptor {
                layout: layout.clone(), raw: bound.set.raw,
                offsets: smallvec::SmallVec::from_slice(&bound.offsets), valid: true,
            });
        }
    }
}

/// These identities never cross a command-buffer reset. The encoder's ordinary
/// leases pin every emitted native resource through its exact submission.
#[derive(Default)]
pub(super) struct CommandState {
    viewport: Option<[u32; 6]>,
    scissor: Option<vk::Rect2D>,
    blend: Option<[u32; 4]>,
    stencil: Option<u32>,
    graphics: Option<vk::Pipeline>,
    compute: Option<vk::Pipeline>,
    vertices: [Option<(vk::Buffer, u64)>; MAX_VERTEX_BUFFERS as usize],
    material: Option<Arc<RenderPipeline>>,
    descriptors: [DescriptorBindings; 2],
    pub work: At1VkEncodingWorkCounts,
}
fn changed<T: PartialEq>(current: &mut Option<T>, value: T) -> bool {
    if current.as_ref() == Some(&value) { false }
    else { *current = Some(value); true }
}
fn bind_point(point: vk::PipelineBindPoint) -> usize {
    if point == vk::PipelineBindPoint::GRAPHICS { 0 } else { 1 }
}
impl CommandState {
    pub fn clear(&mut self) { *self = Self::default(); }

    pub fn compile(&mut self, command: &mut Command) -> bool {
        use Command::*;
        let emit = match command {
            Viewport(view) => changed(&mut self.viewport,
                [view.x, view.y, view.width, view.height, view.min_depth, view.max_depth].map(f32::to_bits)),
            Scissor(rect) => changed(&mut self.scissor, *rect),
            Blend(value) => changed(&mut self.blend, value.map(f32::to_bits)),
            Stencil(value) => changed(&mut self.stencil, *value),
            Graphics(pipeline) => {
                let emit = changed(&mut self.graphics, pipeline.raw);
                // Binding static depth/blend state invalidates prior dynamic
                // material values. Compute and rendering-scope changes do not.
                // All native programs keep viewport/scissor/blend constants/
                // stencil reference dynamic, including non-raster pipelines.
                if emit && pipeline.raster.is_none() { self.material = None; }
                emit
            }
            Compute(pipeline) => changed(&mut self.compute, pipeline.raw),
            Vertex(slot, buffer, offset) => changed(&mut self.vertices[*slot as usize], (*buffer, *offset)),
            Material(pipeline, delta) => {
                self.work.materialRequests += 1;
                *delta = MaterialChanges::between(self.material.as_deref(), pipeline);
                self.work.materialCommands += u64::from(delta.0.count_ones());
                self.material = Some(pipeline.clone());
                return delta.0 != 0;
            }
            // No action or resource dependency is suppressed. In particular,
            // equal targets never imply that two passes are interchangeable.
            _ => return true,
        };
        self.work.stateRequests += 1;
        self.work.stateCommands += u64::from(emit);
        emit
    }

    pub fn descriptor_changes(&mut self, point: vk::PipelineBindPoint,
        layout: &Arc<PipelineLayout>, sets: &mut [Option<BoundDescriptorSet>], mut requested: u64) -> u64 {
        self.work.descriptorSetRequests += u64::from(requested.count_ones());
        let state = &mut self.descriptors[bind_point(point)];
        let mut dirty = 0u64;
        while requested != 0 {
            let index = requested.trailing_zeros() as usize;
            requested &= requested - 1;
            let bound = sets[index].as_mut().unwrap();
            if state.unchanged(layout, index, bound) {
                // The matching native set was already retained by its first
                // emission in this encoder. Avoid another duplicate lease.
                bound.retained = true;
            } else {
                state.write(layout, index, bound);
                dirty |= 1 << index;
            }
        }
        self.work.descriptorSets += u64::from(dirty.count_ones());
        dirty
    }
}
