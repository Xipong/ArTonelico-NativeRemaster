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
pub(super) unsafe fn clear_image(
    raw: &ash::Device,
    command: vk::CommandBuffer,
    texture: &Texture,
    mut range: vk::ImageSubresourceRange,
    from: TextureState,
    aspects: vk::ImageAspectFlags,
) -> TextureState {
    let to = image_access(
        vk::PipelineStageFlags2::CLEAR,
        vk::AccessFlags2::TRANSFER_WRITE,
        vk::ImageLayout::TRANSFER_DST_OPTIMAL,
    );
    texture_barrier(raw, command, texture, range, from, to);
    range.aspect_mask = aspects;
    if aspects.intersects(vk::ImageAspectFlags::DEPTH | vk::ImageAspectFlags::STENCIL) {
        raw.cmd_clear_depth_stencil_image(
            command,
            texture.raw,
            to.layout,
            &vk::ClearDepthStencilValue {
                depth: 0.0,
                stencil: 0,
            },
            &[range],
        );
    } else {
        raw.cmd_clear_color_image(
            command,
            texture.raw,
            to.layout,
            &vk::ClearColorValue { uint32: [0; 4] },
            &[range],
        );
    }
    to
}

impl Encoder {
    pub(super) unsafe fn state_mut(&self) -> &mut EncoderState {
        &mut *self.state.get()
    }
    pub(super) unsafe fn outside_pass(&self) -> Option<&mut EncoderState> {
        let state = self.state_mut();
        if state.native.is_some() && !state.active && !state.failed {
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
        buffer: &Arc<Buffer>,
        mut next: BufferState,
        full_overwrite: bool,
    ) {
        let native = self.native.as_mut().unwrap();
        let key = Arc::as_ptr(buffer) as usize;
        if let Some(old) = native.buffers.get_mut(&key) {
            if buffer_hazard(old.last, next) {
                buffer_barrier(&self.raw, native.command, buffer, old.last, next);
            } else {
                next.stage |= old.last.stage;
                next.access |= old.last.access;
                if !writes(old.first.access) {
                    old.first.stage |= next.stage;
                    old.first.access |= next.access;
                }
            }
            old.last = next;
        } else {
            native.buffers.insert(
                key,
                BufferUse {
                    buffer: buffer.clone(),
                    first: next,
                    last: next,
                    first_initializes: full_overwrite,
                },
            );
        }
    }
    pub(super) unsafe fn use_texture(
        &mut self,
        texture: &Arc<Texture>,
        range: vk::ImageSubresourceRange,
        next: TextureState,
        overwritten: vk::ImageAspectFlags,
    ) {
        if texture.surface_is_retired() {
            self.failed = true;
            fail(
                &texture.device,
                "Command refers to a retired swapchain image",
            );
            return;
        }
        let native = self.native.as_mut().unwrap();
        for mip in range.base_mip_level..range.base_mip_level + range.level_count {
            for layer in range.base_array_layer..range.base_array_layer + range.layer_count {
                let key = (Arc::as_ptr(texture) as usize, mip, layer);
                let needed = range.aspect_mask & !overwritten;
                let discarded = native
                    .textures
                    .get(&key)
                    .map_or(vk::ImageAspectFlags::empty(), |old| {
                        old.discarded_after & needed
                    });
                if !discarded.is_empty() {
                    let mut old = native.textures.remove(&key).unwrap();
                    let command = native.command;
                    match queue::initialize_image(
                        &texture.device,
                        native,
                        &old,
                        old.last,
                        discarded,
                        command,
                    ) {
                        Ok(initialized) => old.last = initialized,
                        Err(message) => {
                            native.textures.insert(key, old);
                            self.failed = true;
                            fail(&texture.device, message);
                            return;
                        }
                    }
                    native.textures.insert(key, old);
                }
                if let Some(old) = native.textures.get_mut(&key) {
                    old.initialize_before |= needed & !old.initialized_after & !old.discarded_after;
                    old.initialized_after |= range.aspect_mask;
                    old.discarded_after &= !range.aspect_mask;
                    let mut next = next;
                    if image_hazard(old.last, next) {
                        texture_barrier(
                            &self.raw,
                            native.command,
                            texture,
                            image_range(texture, mip, layer),
                            old.last,
                            next,
                        );
                    } else {
                        next.stage |= old.last.stage;
                        next.access |= old.last.access;
                        if old.first.layout == next.layout && !writes(old.first.access) {
                            old.first.stage |= next.stage;
                            old.first.access |= next.access;
                        }
                    }
                    old.last = next;
                } else {
                    native.textures.insert(
                        key,
                        TextureUse {
                            texture: texture.clone(),
                            mip,
                            layer,
                            first: next,
                            last: next,
                            initialize_before: needed,
                            initialized_after: range.aspect_mask,
                            discarded_after: vk::ImageAspectFlags::empty(),
                        },
                    );
                }
            }
        }
    }
    pub(super) fn discard(
        &mut self,
        texture: &Arc<Texture>,
        range: vk::ImageSubresourceRange,
        aspects: vk::ImageAspectFlags,
    ) {
        let native = self.native.as_mut().unwrap();
        for mip in range.base_mip_level..range.base_mip_level + range.level_count {
            for layer in range.base_array_layer..range.base_array_layer + range.layer_count {
                if let Some(old) =
                    native
                        .textures
                        .get_mut(&(Arc::as_ptr(texture) as usize, mip, layer))
                {
                    old.initialized_after &= !aspects;
                    old.discarded_after |= aspects;
                }
            }
        }
    }
    pub(super) unsafe fn finish(mut self) -> Result<Recorded, vk::Result> {
        if self.failed || self.active {
            return Err(vk::Result::ERROR_VALIDATION_FAILED_EXT);
        }
        let native = self.native.take().unwrap();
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
                    .command_buffer_count(2),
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
                prepare: buffers[1],
                buffers: FastMap::default(),
                textures: FastMap::default(),
                keep: Vec::new(),
                prefixes: Vec::new(),
            }
        }
    };
    let mut state = EncoderState {
        native: Some(native),
        recycle: device.encoder_pool.clone(),
        raw: device.raw.clone(),
        active: false,
        failed: false,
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
pub unsafe extern "C" fn at1HalBeginEncoding(
    device: At1HalDevice,
    _: *const At1HalCommandEncoderDescriptor,
) -> At1HalEncoder {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    match new_state(&device) {
        Ok(state) => arc_handle(Arc::new(Encoder {
            state: UnsafeCell::new(state),
            device,
        })),
        Err(error) => {
            driver_error(&device, error);
            ptr::null_mut()
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalEncoderFinish(
    handle: At1HalEncoder,
    _: *const At1HalCommandBufferDescriptor,
) -> At1HalCommandBuffer {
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
        .prefixes
        .iter()
        .any(|upload| upload.bytes.is_none())
    {
        locked.failed = true;
        fail(
            &encoder.device,
            "Encoder contains an unsealed upload prefix",
        );
        return ptr::null_mut();
    }
    let state = EncoderState {
        native: locked.native.take(),
        recycle: locked.recycle.clone(),
        raw: locked.raw.clone(),
        active: false,
        failed: false,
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
pub unsafe extern "C" fn at1HalEncoderRelease(handle: At1HalEncoder) {
    release::<Encoder, _>(handle);
}
#[no_mangle]
pub unsafe extern "C" fn at1HalCommandBufferRelease(handle: At1HalCommandBuffer) {
    release::<CommandBuffer, _>(handle);
}

pub(super) fn validate_group(
    device: &Device,
    layout: &PipelineLayout,
    groups: &[Option<BoundGroup>],
    index: usize,
) -> bool {
    let Some(Some(bound)) = groups.get(index) else {
        fail(device, "Pipeline bind group is missing");
        return false;
    };
    let Some(expected) = layout.groups.get(index) else {
        return false;
    };
    if !same_device(device, &bound.group.device)
        || !pipeline::compatible_layouts(expected, &bound.group.layout)
    {
        fail(device, "Bind group does not match pipeline layout/device");
        return false;
    }
    if bound.offsets.len() != bound.group.dynamic.len() {
        fail(device, "Dynamic offset count mismatch");
        return false;
    }
    for (&offset, &(base, size, total, alignment)) in bound.offsets.iter().zip(&bound.group.dynamic)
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
pub(super) enum GroupChange {
    Unchanged,
    Offsets,
    Resources,
}
pub(super) unsafe fn update_group(
    groups: &mut [Option<BoundGroup>],
    index: u32,
    handle: At1HalBindGroup,
    offsets: &[u32],
) -> Option<GroupChange> {
    let slot = groups.get_mut(index as usize)?;
    let change = if handle.is_null() {
        if slot.take().is_some() {
            GroupChange::Resources
        } else {
            GroupChange::Unchanged
        }
    } else if let Some(old) = slot {
        let changed = Arc::as_ptr(&old.group) != handle.cast();
        if !changed && old.offsets == offsets {
            return Some(GroupChange::Unchanged);
        }
        if changed {
            old.group = clone_handle::<BindGroup, _>(handle);
            old.retained = false;
        }
        old.offsets.clear();
        old.offsets.extend_from_slice(offsets);
        if changed {
            GroupChange::Resources
        } else {
            GroupChange::Offsets
        }
    } else {
        *slot = Some(BoundGroup {
            group: clone_handle::<BindGroup, _>(handle),
            offsets: offsets.to_vec(),
            retained: false,
        });
        GroupChange::Resources
    };
    Some(change)
}
impl Timestamps {
    pub(super) unsafe fn read(pointer: *const At1HalPassTimestampWrites) -> Option<Self> {
        let desc = pointer.as_ref()?;
        if desc.querySet.is_null() {
            return None;
        }
        Some(Self {
            set: clone_handle::<QuerySet, _>(desc.querySet),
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
