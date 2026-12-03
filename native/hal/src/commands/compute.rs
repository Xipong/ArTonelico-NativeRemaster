use super::*;

struct ComputeState {
    timestamps: Option<Timestamps>,
    pipeline: Option<Arc<ComputePipeline>>,
    groups: Vec<Option<BoundGroup>>,
    dirty: u64,
    pipeline_dirty: bool,
    dependencies_dirty: bool,
    resources: PassResources,
    ended: bool,
}
pub(crate) struct ComputePass {
    encoder: Arc<Encoder>,
    state: UnsafeCell<ComputeState>,
}
unsafe impl Sync for ComputePass {}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderBeginComputePass(
    handle: At1HalEncoder,
    desc: *const At1HalComputePassDescriptor,
) -> At1HalComputePass {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let encoder = clone_handle::<Encoder, _>(handle);
    let Some(mut locked) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    let timestamps = desc
        .as_ref()
        .and_then(|d| Timestamps::read(d.timestampWrites));
    if let Some(t) = &timestamps {
        t.prepare(&mut locked);
        if !locked.failed {
            t.write_begin(&locked);
        }
    }
    locked.active = true;
    drop(locked);
    arc_handle(Arc::new(ComputePass {
        encoder,
        state: UnsafeCell::new(ComputeState {
            timestamps,
            pipeline: None,
            groups: vec![None; MAX_BIND_GROUPS as usize],
            dirty: 0,
            pipeline_dirty: false,
            dependencies_dirty: true,
            resources: PassResources::default(),
            ended: false,
        }),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassSetPipeline(
    handle: At1HalComputePass,
    pipeline: At1HalComputePipeline,
) {
    let pass = ref_handle::<ComputePass, _>(handle);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended || pipeline.is_null() {
        encoder.failed = true;
        fail(&pass.encoder.device, "Invalid compute pipeline state");
        return;
    }
    if state
        .pipeline
        .as_ref()
        .is_some_and(|p| Arc::as_ptr(p) == pipeline.cast())
    {
        return;
    }
    let next = clone_handle::<ComputePipeline, _>(pipeline);
    if !same_device(&pass.encoder.device, &next.device) {
        encoder.failed = true;
        fail(
            &pass.encoder.device,
            "Compute pipeline belongs to another device",
        );
        return;
    }
    state.pipeline = Some(next);
    state.pipeline_dirty = true;
    state.dependencies_dirty = true;
    state.dirty = u64::MAX;
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassSetBindGroup(
    handle: At1HalComputePass,
    index: u32,
    group: At1HalBindGroup,
    count: usize,
    offsets: *const u32,
) {
    let pass = ref_handle::<ComputePass, _>(handle);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended {
        encoder.failed = true;
        return;
    }
    match update_group(&mut state.groups, index, group, slice(offsets, count)) {
        Some(changed) => {
            state.dependencies_dirty |= changed == GroupChange::Resources;
            if changed != GroupChange::Unchanged {
                state.dirty |= 1u64 << index;
            }
        }
        None => {
            encoder.failed = true;
            fail(&pass.encoder.device, "Compute group index out of bounds");
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassDispatchWorkgroups(
    handle: At1HalComputePass,
    x: u32,
    y: u32,
    z: u32,
) {
    let pass = ref_handle::<ComputePass, _>(handle);
    let device = &pass.encoder.device;
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if state.ended || encoder.failed {
        return;
    }
    if [x, y, z]
        .iter()
        .any(|&v| v > device.limits.maxComputeWorkgroupsPerDimension)
    {
        encoder.failed = true;
        fail(device, "Compute dispatch exceeds device limits");
        return;
    }
    let Some(pipeline) = &state.pipeline else {
        encoder.failed = true;
        fail(device, "Missing compute pipeline");
        return;
    };
    for (index, _) in &pipeline.used_bindings {
        if state.dirty & (1 << index) != 0
            && !validate_group(device, &pipeline.layout, &state.groups, *index)
        {
            encoder.failed = true;
            return;
        }
    }
    if state.dependencies_dirty {
        state.resources.clear();
        for (index, positions) in &pipeline.used_bindings {
            state
                .resources
                .add_group(&state.groups[*index].as_ref().unwrap().group, positions);
        }
        state.dependencies_dirty = false;
    }
    // Vulkan compute has no pass scope. Barriers between dispatches stay in the
    // same native command buffer and are restricted to its actual dependencies.
    state.resources.record(&mut encoder);
    if encoder.failed {
        return;
    }
    let command = encoder.command();
    if state.pipeline_dirty {
        device
            .raw
            .cmd_bind_pipeline(command, vk::PipelineBindPoint::COMPUTE, pipeline.raw);
        encoder.keep(Keep::Compute(pipeline.clone()));
        state.pipeline_dirty = false;
    }
    for (index, _) in &pipeline.used_bindings {
        if state.dirty & (1 << index) != 0 {
            let bound = state.groups[*index].as_mut().unwrap();
            device.raw.cmd_bind_descriptor_sets(
                command,
                vk::PipelineBindPoint::COMPUTE,
                pipeline.layout.raw,
                *index as u32,
                &[bound.group.raw],
                &bound.offsets,
            );
            if !bound.retained {
                encoder.keep(Keep::Group(bound.group.clone()));
                bound.retained = true;
            }
        }
    }
    state.dirty = 0;
    device.raw.cmd_dispatch(command, x, y, z);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassEnd(handle: At1HalComputePass) {
    let pass = ref_handle::<ComputePass, _>(handle);
    let mut encoder = pass.encoder.state.lock();
    let state = &mut *pass.state.get();
    if !state.ended {
        if !encoder.failed {
            if let Some(t) = &state.timestamps {
                t.write_end(&encoder);
            }
        }
        state.ended = true;
        encoder.active = false;
    }
}
impl Drop for ComputePass {
    fn drop(&mut self) {
        let mut encoder = self.encoder.state.lock();
        if !self.state.get_mut().ended {
            encoder.failed = true;
            encoder.active = false;
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassRelease(handle: At1HalComputePass) {
    release::<ComputePass, _>(handle);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePassInsertDebugMarker(
    handle: At1HalComputePass,
    label: At1HalStringView,
) {
    let pass = ref_handle::<ComputePass, _>(handle);
    let encoder = pass.encoder.state.lock();
    if !(*pass.state.get()).ended {
        pass.encoder
            .device
            .command_label(encoder.command(), &str_view(label));
    }
}
