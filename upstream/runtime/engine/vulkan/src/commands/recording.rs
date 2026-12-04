use super::*;

pub(super) unsafe fn buffer_barrier(
    raw: &ash::Device,
    command: vk::CommandBuffer,
    buffer: &Buffer,
    from: BufferState,
    to: BufferState,
) {
    let barriers = [vk::BufferMemoryBarrier2::default()
        .src_stage_mask(from.stage)
        .src_access_mask(from.access)
        .dst_stage_mask(to.stage)
        .dst_access_mask(to.access)
        .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .buffer(buffer.raw)
        .offset(0)
        .size(vk::WHOLE_SIZE)];
    raw.cmd_pipeline_barrier2(
        command,
        &vk::DependencyInfo::default().buffer_memory_barriers(&barriers),
    );
}
pub(super) unsafe fn texture_barrier(
    raw: &ash::Device,
    command: vk::CommandBuffer,
    texture: &Texture,
    range: vk::ImageSubresourceRange,
    from: TextureState,
    to: TextureState,
) {
    let barriers = [vk::ImageMemoryBarrier2::default()
        .src_stage_mask(from.stage)
        .src_access_mask(from.access)
        .dst_stage_mask(to.stage)
        .dst_access_mask(to.access)
        .old_layout(from.layout)
        .new_layout(to.layout)
        .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .image(texture.raw)
        .subresource_range(range)];
    raw.cmd_pipeline_barrier2(
        command,
        &vk::DependencyInfo::default().image_memory_barriers(&barriers),
    );
}
impl Encoder {
    pub(super) unsafe fn state_mut(&self) -> &mut EncoderState {
        &mut *self.state.get()
    }
    pub(super) unsafe fn outside_pass(&self) -> Option<&mut EncoderState> {
        let state = self.state_mut();
        if state.native.is_some() && (*self.pass.get()).is_none() && !state.failed {
            return Some(state);
        }
        state.failed = true;
        fail(
            &self.device,
            "Command requires a recording encoder outside a pass",
        );
        None
    }
}
impl EncoderState {
    pub(super) fn command(&self) -> vk::CommandBuffer {
        self.native.as_ref().unwrap().command
    }
    pub(super) fn keep(&mut self, resource: Keep) {
        self.native.as_mut().unwrap().keep.push(resource);
    }
    pub(super) unsafe fn use_buffer(
        &mut self,
        buffer: &Buffer,
        mut next: BufferState,
    ) {
        let native = self.native.as_mut().unwrap();
        let key = buffer as *const Buffer as usize;
        if let Some(old) = native.buffers.get_mut(&key) {
            if writes(old.last.access) && !writes(next.access) {
                let boundary = buffer.boundary();
                next.stage |= boundary.stage;
                next.access |= boundary.access;
            }
            if buffer_hazard(old.last, next) {
                buffer_barrier(&self.raw, native.command, buffer, old.last, next);
            } else {
                next.stage |= old.last.stage;
                next.access |= old.last.access;
            }
            old.last = next;
        } else {
            // Earlier lists published their writes to the declared read scopes.
            // Only a new writer needs to order those outstanding readers here.
            if writes(next.access) {
                buffer_barrier(&self.raw, native.command, buffer, buffer.boundary(), next);
            }
            native.buffers.insert(key, BufferUse { buffer: retain(buffer), last: next, render_scope: 0 });
        }
    }
    pub(super) unsafe fn use_texture(
        &mut self,
        texture: &Texture,
        range: vk::ImageSubresourceRange,
        next: TextureState,
    ) {
        let native = self.native.as_mut().unwrap();
        for mip in range.base_mip_level..range.base_mip_level + range.level_count {
            for layer in range.base_array_layer..range.base_array_layer + range.layer_count {
                let key = (texture as *const Texture as usize, mip, layer);
                let old = match native.textures.entry(key) {
                    std::collections::hash_map::Entry::Occupied(entry) => entry.into_mut(),
                    std::collections::hash_map::Entry::Vacant(slot) => {
                        let entry = texture.boundary();
                        let first_stage = if texture.is_surface() {
                            native.acquired_images.push(key.0);
                            // The acquisition wait must cover the common
                            // entry transition as well as the first access.
                            entry.stage
                        } else { next.stage };
                        slot.insert(TextureUse { texture: retain(texture), mip, layer,
                            first_stage, last: entry, render_scope: 0 })
                    }
                };
                let mut next = next;
                if writes(old.last.access) && !writes(next.access) {
                    let boundary = texture.boundary();
                    next.stage |= boundary.stage;
                    next.access |= boundary.access;
                }
                if image_hazard(old.last, next) {
                    texture_barrier(&self.raw, native.command, texture,
                        image_range(texture, mip, layer), old.last, next);
                } else {
                    next.stage |= old.last.stage;
                    next.access |= old.last.access;
                }
                old.last = next;
            }
        }
    }
    pub(super) unsafe fn finish(mut self) -> Result<Recorded, vk::Result> {
        if self.failed {
            return Err(vk::Result::ERROR_VALIDATION_FAILED_EXT);
        }
        let mut native = self.native.take().unwrap();
        // Publish writes once, to the resource owner's declared consumers.
        // Vulkan entry/exit states make lists independently recordable without
        // a reconciliation command buffer or speculative global state.
        native.buffer_barriers.clear();
        for use_ in native.buffers.values() {
            if writes(use_.last.access) {
                let boundary = use_.buffer.boundary();
                native.buffer_barriers.push(vk::BufferMemoryBarrier2::default()
                    .src_stage_mask(use_.last.stage).src_access_mask(use_.last.access)
                    .dst_stage_mask(boundary.stage).dst_access_mask(boundary.access)
                    .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
                    .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
                    .buffer(use_.buffer.raw).offset(0).size(vk::WHOLE_SIZE));
            }
        }
        native.image_barriers.clear();
        for use_ in native.textures.values() {
            let boundary = use_.texture.boundary();
            if image_hazard(use_.last, boundary) {
                native.image_barriers.push(vk::ImageMemoryBarrier2::default()
                    .src_stage_mask(use_.last.stage).src_access_mask(use_.last.access)
                    .dst_stage_mask(boundary.stage).dst_access_mask(boundary.access)
                    .old_layout(use_.last.layout).new_layout(boundary.layout)
                    .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
                    .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
                    .image(use_.texture.raw)
                    .subresource_range(image_range(&use_.texture, use_.mip, use_.layer)));
            }
        }
        if !native.buffer_barriers.is_empty() || !native.image_barriers.is_empty() {
            self.raw.cmd_pipeline_barrier2(native.command,
                &vk::DependencyInfo::default().buffer_memory_barriers(&native.buffer_barriers)
                    .image_memory_barriers(&native.image_barriers));
        }
        if let Err(error) = self.raw.end_command_buffer(native.command) {
            self.native = Some(native);
            return Err(error);
        }
        Ok(Recorded {
            native: Some(native),
            recycle: self.recycle.clone(),
            raw: self.raw.clone(),
        })
    }
}
pub(super) unsafe fn new_state(device: &Device) -> Result<EncoderState, vk::Result> {
    if device.lost.load(Ordering::Acquire) {
        return Err(vk::Result::ERROR_DEVICE_LOST);
    }
    let recycled = device.encoder_pool.lock().pop();
    let native = match recycled {
        Some(value) => value,
        None => {
            let pool = device.raw.create_command_pool(
                &vk::CommandPoolCreateInfo::default()
                    .queue_family_index(device.adapter.queue_family)
                    .flags(vk::CommandPoolCreateFlags::TRANSIENT),
                None,
            )?;
            let buffers = match device.raw.allocate_command_buffers(
                &vk::CommandBufferAllocateInfo::default()
                    .command_pool(pool)
                    .level(vk::CommandBufferLevel::PRIMARY)
                    .command_buffer_count(1),
            ) {
                Ok(value) => value,
                Err(error) => {
                    device.raw.destroy_command_pool(pool, None);
                    return Err(error);
                }
            };
            device.counters.encoders.fetch_add(1, Ordering::Relaxed);
            PooledEncoder {
                pool,
                command: buffers[0],
                buffers: FastMap::default(),
                textures: FastMap::default(),
                acquired_images: Vec::new(),
                keep: Vec::new(),
                uploads: Vec::new(),
                compute: compute::ComputeBindings::default(),
                resources: PassResources::default(),
                buffer_barriers: Vec::new(),
                image_barriers: Vec::new(),
            }
        }
    };
    let mut state = EncoderState {
        native: Some(native),
        recycle: device.encoder_pool.clone(),
        raw: device.raw.clone(),
        failed: false,
        render_scope: 0,
    };
    if let Err(error) = device.raw.begin_command_buffer(
        state.command(),
        &vk::CommandBufferBeginInfo::default().flags(vk::CommandBufferUsageFlags::ONE_TIME_SUBMIT),
    ) {
        state.failed = true;
        return Err(error);
    }
    Ok(state)
}

#[no_mangle]
pub unsafe extern "C" fn at1VkBeginEncoding(
    device: At1VkDevice) -> At1VkEncoder {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    match new_state(&device) {
        Ok(state) => Box::into_raw(Box::new(Encoder {
            state: UnsafeCell::new(state),
            pass: UnsafeCell::new(None),
            device,
        })).cast(),
        Err(error) => {
            driver_error(&device, error);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderFinish(
    handle: At1VkEncoder) -> At1VkCommandBuffer {
    if handle.is_null() {
        return ptr::null_mut();
    }
    let encoder = ref_handle::<Encoder, _>(handle);
    let Some(locked) = encoder.outside_pass() else {
        return ptr::null_mut();
    };
    if locked
        .native
        .as_ref()
        .unwrap()
        .uploads
        .iter()
        .any(|upload| upload.bytes.is_none())
    {
        locked.failed = true;
        fail(
            &encoder.device,
            "Encoder contains an unpublished upload page",
        );
        return ptr::null_mut();
    }
    let state = EncoderState {
        native: locked.native.take(),
        recycle: locked.recycle.clone(),
        raw: locked.raw.clone(),
        failed: false,
        render_scope: 0,
    };
    match state.finish() {
        Ok(recorded) => arc_handle(Arc::new(CommandBuffer {
            recorded: UnsafeCell::new(Some(recorded)),
            device: encoder.device.clone(),
        })),
        Err(error) => {
            driver_error(&encoder.device, error);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderRelease(handle: At1VkEncoder) {
    if !handle.is_null() {
        drop(Box::from_raw(handle.cast::<Encoder>()));
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkCommandBufferRelease(handle: At1VkCommandBuffer) {
    release::<CommandBuffer, _>(handle);
}

pub(super) fn validate_set(
    device: &Device,
    layout: &PipelineLayout,
    sets: &[Option<BoundDescriptorSet>],
    index: usize,
) -> bool {
    let Some(Some(bound)) = sets.get(index) else {
        fail(device, "Pipeline bind group is missing");
        return false;
    };
    let Some(expected) = layout.sets.get(index) else {
        return false;
    };
    if !same_device(device, &bound.set.device)
        || !Arc::ptr_eq(expected, &bound.set.layout)
    {
        fail(device, "Bind group does not match pipeline layout/device");
        return false;
    }
    if bound.offsets.len() != bound.set.dynamic.len() {
        fail(device, "Dynamic offset count mismatch");
        return false;
    }
    for (&offset, &(base, size, total, alignment)) in bound.offsets.iter().zip(&bound.set.dynamic)
    {
        if u64::from(offset) % alignment.max(1) != 0
            || base
                .checked_add(u64::from(offset))
                .and_then(|v| v.checked_add(size))
                .is_none_or(|v| v > total)
        {
            fail(device, "Dynamic offset is misaligned or out of bounds");
            return false;
        }
    }
    true
}
#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum DescriptorChange {
    Unchanged,
    Offsets,
    Resources,
}
pub(super) unsafe fn update_set(
    sets: &mut [Option<BoundDescriptorSet>],
    index: u32,
    handle: At1VkDescriptorSet,
    offsets: &[u32],
) -> Option<DescriptorChange> {
    let slot = sets.get_mut(index as usize)?;
    let change = if handle.is_null() {
        if slot.take().is_some() {
            DescriptorChange::Resources
        } else {
            DescriptorChange::Unchanged
        }
    } else if let Some(old) = slot {
        let changed = Arc::as_ptr(&old.set) != handle.cast();
        if !changed && old.offsets == offsets {
            return Some(DescriptorChange::Unchanged);
        }
        if changed {
            old.set = clone_handle::<DescriptorSet, _>(handle);
            old.retained = false;
        }
        old.offsets.clear();
        old.offsets.extend_from_slice(offsets);
        if changed {
            DescriptorChange::Resources
        } else {
            DescriptorChange::Offsets
        }
    } else {
        *slot = Some(BoundDescriptorSet {
            set: clone_handle::<DescriptorSet, _>(handle),
            offsets: offsets.to_vec(),
            retained: false,
        });
        DescriptorChange::Resources
    };
    Some(change)
}
impl Timestamps {
    pub(super) unsafe fn read(pointer: *const At1VkPassTimestampWrites) -> Option<Self> {
        let desc = pointer.as_ref()?;
        if desc.timestampPool.is_null() {
            return None;
        }
        Some(Self {
            set: clone_handle::<TimestampPool, _>(desc.timestampPool),
            begin: (desc.beginningOfPassWriteIndex != u32::MAX)
                .then_some(desc.beginningOfPassWriteIndex),
            end: (desc.endOfPassWriteIndex != u32::MAX).then_some(desc.endOfPassWriteIndex),
        })
    }
    pub(super) unsafe fn prepare(&self, encoder: &mut EncoderState) {
        for index in [self.begin, self.end].into_iter().flatten() {
            if index >= self.set.count {
                encoder.failed = true;
                fail(&self.set.device, "Timestamp index out of bounds");
                return;
            }
            encoder
                .raw
                .cmd_reset_query_pool(encoder.command(), self.set.raw, index, 1);
        }
        encoder.keep(Keep::Query(self.set.clone()));
    }
    pub(super) unsafe fn write_begin(&self, encoder: &EncoderState) {
        if let Some(index) = self.begin {
            encoder.raw.cmd_write_timestamp2(
                encoder.command(),
                vk::PipelineStageFlags2::TOP_OF_PIPE,
                self.set.raw,
                index,
            );
        }
    }
    pub(super) unsafe fn write_end(&self, encoder: &EncoderState) {
        if let Some(index) = self.end {
            encoder.raw.cmd_write_timestamp2(
                encoder.command(),
                vk::PipelineStageFlags2::BOTTOM_OF_PIPE,
                self.set.raw,
                index,
            );
        }
    }
}
