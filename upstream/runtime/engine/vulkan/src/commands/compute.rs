use super::*;

/// Vulkan compute has no pass object. The command pool retains only its last
/// applied bindings, cleared when the submission retires.
#[derive(Default)]
pub(super) struct ComputeBindings {
    pipeline: Option<Arc<ComputePipeline>>,
    sets: [Option<BoundDescriptorSet>; MAX_DESCRIPTOR_SETS as usize],
}
impl ComputeBindings {
    pub(super) fn reset(&mut self) {
        self.pipeline = None;
        for group in &mut self.sets { *group = None; }
    }
    unsafe fn record(&mut self, device: &Device, encoder: &mut EncoderState,
                    dispatch: &At1VkComputeDispatch) {
        let changed = self.pipeline.as_ref()
            .is_none_or(|old| Arc::as_ptr(old) != dispatch.pipeline.cast());
        if changed {
            let pipeline = clone_handle::<ComputePipeline, _>(dispatch.pipeline);
            if !same_device(device, &pipeline.device) {
                encoder.failed = true;
                fail(device, "Compute program belongs to another device"); return;
            }
            self.pipeline = Some(pipeline);
        }
        let pipeline = self.pipeline.as_ref().unwrap();
        let mut dirty = if changed { pipeline.used_sets } else { 0 };
        let mut used = pipeline.used_sets;
        while used != 0 {
            let index = used.trailing_zeros() as usize;
            used &= used - 1;
            let set = &dispatch.sets[index];
            let Some(offsets) = descriptor_offsets(set.offsets, set.offsetCount) else {
                encoder.failed = true;
                fail(device, "Invalid compute dynamic offset range");
                return;
            };
            if update_set(&mut self.sets[index], set.set, offsets) {
                dirty |= 1 << index;
            }
            if dirty & (1 << index) != 0 && !validate_set(device, &pipeline.layout, &self.sets, index) {
                encoder.failed = true;
                return;
            }
        }
        if changed {
            encoder.emit(Command::Pipeline(vk::PipelineBindPoint::COMPUTE, pipeline.raw,
                pipeline.profile_label.clone()));
            encoder.keep(Keep::Compute(pipeline.clone()));
        }
        bind_sets(encoder, vk::PipelineBindPoint::COMPUTE, pipeline.layout.raw, &mut self.sets, dirty);
        encoder.emit(Command::Dispatch(dispatch.workgroups));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderDispatch(h: At1VkEncoder,
    dispatches: *const At1VkComputeDispatch, count: usize,
    uses: *const At1VkComputeUse, use_count: usize) {
    if h.is_null() || count == 0 { return; }
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return; };
    if dispatches.is_null() || (use_count != 0 && uses.is_null()) {
        state.failed = true;
        fail(&encoder.device, "Missing native compute dispatch batch"); return;
    }
    let dispatches = slice(dispatches, count);
    let mut bindings = std::mem::take(&mut state.native.as_mut().unwrap().compute);
    let stage = vk::PipelineStageFlags2::COMPUTE_SHADER;
    let mut declared_image = false;
    for resource in slice(uses, use_count) {
        let write = if resource.writable != 0 { vk::AccessFlags2::SHADER_STORAGE_WRITE }
                    else { vk::AccessFlags2::empty() };
        if !resource.buffer.is_null() {
            let buffer = ref_handle::<Buffer, _>(resource.buffer);
            if !same_device(&encoder.device, &buffer.device) || !resource.image.is_null() {
                state.failed = true;
                fail(&encoder.device, "Invalid compute buffer");
                break;
            }
            let read = if buffer.usage & At1VkBufferUsage_Uniform != 0 {
                vk::AccessFlags2::UNIFORM_READ
            } else { vk::AccessFlags2::empty() } | vk::AccessFlags2::SHADER_STORAGE_READ;
            state.use_buffer(buffer, buffer_access(stage, read | write));
        } else if !resource.image.is_null() {
            declared_image = true;
            let image = ref_handle::<Texture, _>(resource.image);
            if !same_device(&encoder.device, &image.device) {
                state.failed = true;
                fail(&encoder.device, "Invalid compute image");
                break;
            }
            let (read, layout) = if image.usage & At1VkTextureUsage_StorageBinding != 0 {
                (vk::AccessFlags2::SHADER_STORAGE_READ | vk::AccessFlags2::SHADER_SAMPLED_READ,
                 vk::ImageLayout::GENERAL)
            } else { (vk::AccessFlags2::SHADER_SAMPLED_READ, image.boundary().layout) };
            state.use_texture(image, image.range(), image_access(stage, read | write, layout));
        }
    }
    if !state.failed {
        // An image-free dispatch cannot observe the pending image layouts.
        // Leave those releases for their next actual consumer (or Finish), so
        // attachment -> copy -> buffer compute -> attachment transitions directly.
        let image_free = !declared_image && !state.native.as_ref().unwrap().pending_images.is_empty()
            && dispatches.iter().all(|d| !d.pipeline.is_null()
                && ref_handle::<ComputePipeline, _>(d.pipeline).buffer_only);
        let domain = if image_free { AccessDomain::Buffers } else { AccessDomain::Both };
        state.emit_access_barriers(domain);
        for dispatch in dispatches {
            if dispatch.pipeline.is_null() || dispatch.workgroups.iter()
                .zip(encoder.device.adapter.properties.limits.max_compute_work_group_count)
                .any(|(&count, max)| count > max) {
                state.failed = true;
                fail(&encoder.device, "Invalid native compute dispatch"); break;
            }
            bindings.record(&encoder.device, state, dispatch);
            if state.failed { break; }
        }
        state.end_access(domain);
    }
    state.native.as_mut().unwrap().compute = bindings;
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderInsertDebugMarker(h: At1VkEncoder, label: At1VkStringView) {
    let encoder = ref_handle::<Encoder, _>(h);
    let state = encoder.state_mut();
    if state.native.is_some() && !state.failed {
        if encoder.device.debug.is_some() || encoder.device.pass_timing.is_some() {
            state.emit(Command::Label(encoder.device.clone(), str_view(label)));
        }
    }
}
