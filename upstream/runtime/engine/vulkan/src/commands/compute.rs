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
        for index in 0..MAX_DESCRIPTOR_SETS as usize {
            if pipeline.used_sets & (1 << index) == 0 { continue; }
            let set = &dispatch.sets[index];
            match update_set(&mut self.sets, index as u32, set.set,
                slice(set.offsets, set.offsetCount)) {
                Some(change) => {
                    if change { dirty |= 1 << index; }
                }
                None => {
                    encoder.failed = true;
                    fail(device, "Compute descriptor set index exceeds native contract"); return;
                }
            }
            if dirty & (1 << index) != 0
                && !validate_set(device, &pipeline.layout, &self.sets, index) {
                encoder.failed = true; return;
            }
        }
        let command = encoder.command();
        if changed {
            device.raw.cmd_bind_pipeline(command, vk::PipelineBindPoint::COMPUTE, pipeline.raw);
            encoder.keep(Keep::Compute(pipeline.clone()));
        }
        for index in 0..MAX_DESCRIPTOR_SETS as usize {
            if pipeline.used_sets & (1 << index) == 0 { continue; }
            if dirty & (1 << index) != 0 {
                let bound = self.sets[index].as_mut().unwrap();
                device.raw.cmd_bind_descriptor_sets(command, vk::PipelineBindPoint::COMPUTE,
                    pipeline.layout.raw, index as u32, &[bound.set.raw], &bound.offsets);
                if !bound.retained {
                    encoder.keep(Keep::Group(bound.set.clone())); bound.retained = true;
                }
            }
        }
        device.raw.cmd_dispatch(command, dispatch.workgroups[0], dispatch.workgroups[1], dispatch.workgroups[2]);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderDispatch(h: At1VkEncoder,
    dispatches: *const At1VkComputeDispatch, count: usize,
    uses: *const At1VkComputeUse, use_count: usize) {
    if count == 0 { return; }
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return; };
    if dispatches.is_null() {
        state.failed = true;
        fail(&encoder.device, "Missing native compute dispatch batch"); return;
    }
    let dispatches = slice(dispatches, count);
    let mut bindings = std::mem::take(&mut state.native.as_mut().unwrap().compute);
    let stage = vk::PipelineStageFlags2::COMPUTE_SHADER;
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
            let image = ref_handle::<Texture, _>(resource.image);
            if !same_device(&encoder.device, &image.device) {
                state.failed = true;
                fail(&encoder.device, "Invalid compute image");
                break;
            }
            let (read, layout) = if image.usage & At1VkTextureUsage_StorageBinding != 0 {
                (vk::AccessFlags2::SHADER_STORAGE_READ | vk::AccessFlags2::SHADER_SAMPLED_READ,
                 vk::ImageLayout::GENERAL)
            } else { (vk::AccessFlags2::SHADER_SAMPLED_READ, vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL) };
            state.use_texture(image, image.range(), image_access(stage, read | write, layout));
        }
    }
    if !state.failed {
        state.emit_access_barriers();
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
        state.end_access();
    }
    state.native.as_mut().unwrap().compute = bindings;
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderInsertDebugMarker(h: At1VkEncoder, label: At1VkStringView) {
    let encoder = ref_handle::<Encoder, _>(h);
    let state = encoder.state_mut();
    if state.native.is_some() && !state.failed {
        encoder.device.command_label(state.command(), &str_view(label));
    }
}
