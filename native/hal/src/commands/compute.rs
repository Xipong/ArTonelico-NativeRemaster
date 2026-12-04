use super::*;

/// Vulkan compute has no pass object. The command pool retains only its last
/// applied bindings and reusable dependency capacity, cleared at retirement.
#[derive(Default)]
pub(super) struct ComputeBindings {
    pipeline: Option<Arc<ComputePipeline>>,
    groups: Vec<Option<BoundGroup>>,
}
impl ComputeBindings {
    pub(super) fn reset(&mut self) {
        self.pipeline = None;
        for group in &mut self.groups { *group = None; }
    }
    unsafe fn record(&mut self, device: &Device, encoder: &mut EncoderState,
                    dispatch: &At1HalComputeDispatch) {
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
        for (index, _) in &pipeline.used_bindings {
            let set = &dispatch.sets[*index];
            match update_group(&mut self.groups, *index as u32, set.set,
                slice(set.offsets, set.offsetCount)) {
                Some(change) => {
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
        device.raw.cmd_dispatch(command, dispatch.workgroups[0], dispatch.workgroups[1], dispatch.workgroups[2]);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderDispatch(h: At1HalEncoder,
    dispatches: *const At1HalComputeDispatch, count: usize) {
    if count == 0 { return; }
    let encoder = ref_handle::<Encoder, _>(h);
    let Some(state) = encoder.outside_pass() else { return; };
    if dispatches.is_null() {
        state.failed = true;
        fail(&encoder.device, "Missing native compute dispatch batch"); return;
    }
    let dispatches = slice(dispatches, count);
    let mut bindings = std::mem::take(&mut state.native.as_mut().unwrap().compute);
    let mut resources = std::mem::take(&mut state.native.as_mut().unwrap().resources);
    // Set dependencies are immutable. Aggregate the owner's independent batch
    // before recording any dispatch, so disjoint output blocks never acquire
    // a false write-after-write dependency through their shared allocation.
    resources.clear();
    for dispatch in dispatches {
        if dispatch.pipeline.is_null() || dispatch.workgroups.iter()
            .any(|&v| v > encoder.device.limits.maxComputeWorkgroupsPerDimension) {
            state.failed = true;
            fail(&encoder.device, "Invalid native compute dispatch"); break;
        }
        let pipeline = ref_handle::<ComputePipeline, _>(dispatch.pipeline);
        for (index, positions) in &pipeline.used_bindings {
            let set = dispatch.sets[*index].set;
            if set.is_null() {
                state.failed = true;
                fail(&encoder.device, "Missing native compute descriptor set"); break;
            }
            resources.add_group(ref_handle::<BindGroup, _>(set), positions);
        }
        if state.failed { break; }
    }
    if !state.failed {
        resources.record(state);
        for dispatch in dispatches {
            bindings.record(&encoder.device, state, dispatch);
            if state.failed { break; }
        }
    }
    resources.clear();
    state.native.as_mut().unwrap().compute = bindings;
    state.native.as_mut().unwrap().resources = resources;
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderInsertDebugMarker(h: At1HalEncoder, label: At1HalStringView) {
    let encoder = ref_handle::<Encoder, _>(h);
    let state = encoder.state_mut();
    if state.native.is_some() && !state.failed {
        encoder.device.command_label(state.command(), &str_view(label));
    }
}
