use super::*;

/// Vulkan compute has no pass object. The command pool retains only its last
/// applied bindings and reusable dependency capacity, cleared at retirement.
#[derive(Default)]
pub(super) struct ComputeBindings {
    pipeline: Option<Arc<ComputePipeline>>,
    groups: Vec<Option<BoundGroup>>,
    resources: PassResources,
}
impl ComputeBindings {
    pub(super) fn reset(&mut self) {
        self.pipeline = None;
        for group in &mut self.groups { *group = None; }
        self.resources.clear();
    }
    unsafe fn record(&mut self, device: &Device, encoder: &mut EncoderState,
                    dispatch: &At1HalComputeDispatch, counts: [u32; 3]) {
        if dispatch.pipeline.is_null()
            || counts.iter().any(|&v| v > device.limits.maxComputeWorkgroupsPerDimension) {
            encoder.failed = true;
            fail(device, "Invalid native compute dispatch"); return;
        }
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
        self.groups.resize_with(MAX_BIND_GROUPS as usize, || None);
        let pipeline = self.pipeline.as_ref().unwrap();
        let mut dirty = if changed { pipeline.used_groups } else { 0 };
        let mut dependencies_changed = changed;
        for (index, _) in &pipeline.used_bindings {
            let set = &dispatch.sets[*index];
            match update_group(&mut self.groups, *index as u32, set.set,
                slice(set.offsets, set.offsetCount)) {
                Some(change) => {
                    dependencies_changed |= change == GroupChange::Resources;
                    if change != GroupChange::Unchanged { dirty |= 1 << index; }
                }
                None => {
                    encoder.failed = true;
                    fail(device, "Compute descriptor set index exceeds native contract"); return;
                }
            }
            if dirty & (1 << index) != 0
                && !validate_group(device, &pipeline.layout, &self.groups, *index) {
                encoder.failed = true; return;
            }
        }
        if dependencies_changed {
            self.resources.clear();
            for (index, positions) in &pipeline.used_bindings {
                self.resources.add_group(&self.groups[*index].as_ref().unwrap().group, positions);
            }
        }
        self.resources.record(encoder);
        if encoder.failed { return; }
        let command = encoder.command();
        if changed {
            device.raw.cmd_bind_pipeline(command, vk::PipelineBindPoint::COMPUTE, pipeline.raw);
            encoder.keep(Keep::Compute(pipeline.clone()));
        }
        for (index, _) in &pipeline.used_bindings {
            if dirty & (1 << index) != 0 {
                let bound = self.groups[*index].as_mut().unwrap();
                device.raw.cmd_bind_descriptor_sets(command, vk::PipelineBindPoint::COMPUTE,
                    pipeline.layout.raw, *index as u32, &[bound.group.raw], &bound.offsets);
                if !bound.retained {
                    encoder.keep(Keep::Group(bound.group.clone())); bound.retained = true;
                }
            }
        }
        device.raw.cmd_dispatch(command, counts[0], counts[1], counts[2]);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderDispatch(h: At1HalEncoder,
    dispatch: *const At1HalComputeDispatch, x: u32, y: u32, z: u32) {
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return; };
    let Some(dispatch) = dispatch.as_ref() else {
        state.failed = true;
        fail(&encoder.device, "Missing native compute dispatch"); return;
    };
    let mut bindings = std::mem::take(&mut state.native.as_mut().unwrap().compute);
    bindings.record(&encoder.device, state, dispatch, [x, y, z]);
    state.native.as_mut().unwrap().compute = bindings;
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderInsertDebugMarker(h: At1HalEncoder, label: At1HalStringView) {
    let encoder = ref_handle::<Encoder, _>(h);
    let state = encoder.state_mut();
    if state.native.is_some() && !state.failed {
        encoder.device.command_label(state.command(), &str_view(label));
    }
}
