use super::*;

pub(super) fn image_barrier(
    texture: &Texture,
    range: vk::ImageSubresourceRange,
    from: TextureState,
    to: TextureState,
) -> vk::ImageMemoryBarrier2<'static> {
    vk::ImageMemoryBarrier2::default()
        .src_stage_mask(from.stage)
        .src_access_mask(from.access)
        .dst_stage_mask(to.stage)
        .dst_access_mask(to.access)
        .old_layout(from.layout)
        .new_layout(to.layout)
        .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
        .image(texture.raw)
        .subresource_range(range)
}
fn same_range(a: vk::ImageSubresourceRange, b: vk::ImageSubresourceRange) -> bool {
    a.aspect_mask == b.aspect_mask && a.base_mip_level == b.base_mip_level
        && a.level_count == b.level_count && a.base_array_layer == b.base_array_layer
        && a.layer_count == b.layer_count
}

fn overlaps(a: vk::ImageSubresourceRange, b: vk::ImageSubresourceRange) -> bool {
    a.aspect_mask.intersects(b.aspect_mask)
        && a.base_mip_level < b.base_mip_level + b.level_count
        && b.base_mip_level < a.base_mip_level + a.level_count
        && a.base_array_layer < b.base_array_layer + b.layer_count
        && b.base_array_layer < a.base_array_layer + a.layer_count
}

// Domains with implicit descriptor/vertex readers must publish every pending
// operand of that kind before recording. Transfers declare all their operands
// and can leave unrelated resources at their last use until an actual reader.
// Host-private upload staging is not an application buffer operand.
#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum AccessDomain { Explicit, Buffers, Both }

impl Encoder {
    pub(super) unsafe fn state_mut(&self) -> &mut EncoderState {
        &mut *self.state.get()
    }
    // Upload leases only protect host-visible memory through submission.
    // No Vulkan command or pass state changes while reserving or publishing one.
    pub(super) unsafe fn upload_state(&self) -> Option<&mut EncoderState> {
        let state = self.state_mut();
        if state.native.is_some() && !state.failed {
            return Some(state);
        }
        state.failed = true;
        fail(&self.device, "Upload requires a recording encoder");
        None
    }
    pub(super) unsafe fn outside_pass(&self) -> Option<&mut EncoderState> {
        let state = self.state_mut();
        if state.native.is_some() && (*self.pass.get()).is_none() && !state.failed {
            // Only physically adjacent attachment copies can share a proof.
            // Render passes, compute and transfer operations all enter here.
            state.copied_planes = None;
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
    pub(super) unsafe fn retain_input(&mut self, buffer: &Buffer) {
        self.native.as_mut().unwrap().buffers.entry(buffer as *const Buffer as usize)
            .or_insert_with(|| retain(buffer));
    }
    pub(super) unsafe fn use_buffer(&mut self, buffer: &Buffer, access: BufferState) {
        self.retain_input(buffer);
        self.access_retained_buffer(buffer, access);
    }
    pub(super) fn access_retained_buffer(&mut self, buffer: &Buffer, access: BufferState) {
        let native = self.native.as_mut().unwrap();
        let boundary = buffer.boundary();
        let before = native.pending_buffers.remove(&buffer.raw);
        let from = before.map_or(boundary, |old| buffer_access(old.src_stage_mask, old.src_access_mask));
        let barrier = |src: BufferState, dst: BufferState| vk::BufferMemoryBarrier2::default()
            .src_stage_mask(src.stage).src_access_mask(src.access)
            .dst_stage_mask(dst.stage).dst_access_mask(dst.access)
            .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .buffer(buffer.raw).offset(0).size(vk::WHOLE_SIZE);
        if buffer_hazard(from, access) {
            // Buffers have no layout. Also publish to implicit shader/vertex
            // readers of this operation when consuming a pending write.
            let dst = if before.is_some() {
                buffer_access(access.stage | boundary.stage, access.access | boundary.access)
            } else { access };
            native.buffer_barriers.push(barrier(from, dst));
        }
        // A matched producer has just made its writes visible to every
        // implicit boundary reader. If this read is itself covered there,
        // future writers already wait for it through the ordinary boundary;
        // carrying the producer forward would publish the same writes twice.
        let covered_read = !writes(access.access)
            && boundary.stage.contains(access.stage) && boundary.access.contains(access.access);
        let source = if before.is_some() && !covered_read {
            buffer_access(access.stage | from.stage, access.access | from.access)
        } else { access };
        if buffer_hazard(source, boundary) {
            native.buffer_releases.push(barrier(source, boundary));
        }
    }
    pub(super) unsafe fn retain_texture(&mut self, texture: &Texture) {
        let native = self.native.as_mut().unwrap();
        let key = texture as *const Texture as usize;
        if let std::collections::hash_map::Entry::Vacant(slot) = native.textures.entry(key) {
            if texture.is_surface() { native.acquired_images.push(key); }
            slot.insert(retain(texture));
        }
    }
    pub(super) fn note_texture_write(&mut self, texture: &Texture) {
        let native = self.native.as_mut().unwrap();
        if let Some(paint) = &texture.display_paint {
            let key = texture as *const Texture as usize;
            if !native.display_writes.contains(&key) {
                paint.writers.fetch_add(1, Ordering::AcqRel);
                native.display_writes.push(key);
            }
        }
    }
    pub(super) unsafe fn use_texture(&mut self, texture: &Texture,
                                     range: vk::ImageSubresourceRange, access: TextureState) {
        self.retain_texture(texture);
        self.access_retained_texture(texture, range, access);
    }
    pub(super) fn access_retained_texture(&mut self, texture: &Texture,
                                          range: vk::ImageSubresourceRange, access: TextureState) {
        if texture.display_paint.is_some() && writes(access.access) { self.note_texture_write(texture); }
        let native = self.native.as_mut().unwrap();
        let boundary = texture.boundary();
        // Combined depth/stencil formats use one layout for both aspects.
        let range = range.aspect_mask(convert::aspects(texture.format));
        let mut pending = native.pending_images.remove(&texture.raw).unwrap_or_default();
        let before = pending.iter().position(|old| same_range(old.subresource_range, range))
            .map(|index| pending.swap_remove(index));
        // A different range may overlap several earlier uses. Restore only
        // those ranges before acquiring from the stable boundary. This also
        // applies to a boundary read that needs no acquire barrier of its own.
        pending.retain(|old| {
            if overlaps(old.subresource_range, range) {
                native.image_overlap_releases.push(*old);
                false
            } else { true }
        });
        if !pending.is_empty() { native.pending_images.insert(texture.raw, pending); }
        let from = before.map_or(boundary, |old| image_access(old.src_stage_mask, old.src_access_mask, old.old_layout));
        let publish_boundary = before.is_some() && access.layout == boundary.layout;
        let dependency = image_hazard(from, access);
        if dependency {
            let dst = if publish_boundary {
                image_access(access.stage | boundary.stage, access.access | boundary.access, access.layout)
            } else { access };
            native.image_barriers.push(image_barrier(texture, range, from, dst));
        }
        // A read already covered by the stable boundary needs no release
        // when the dependency above also published all predecessor writes
        // to that boundary, on the same subresources. Otherwise carry the
        // predecessor scopes forward for later implicit readers.
        let stable_read = dependency && publish_boundary
            && !image_hazard(access, boundary)
            && boundary.stage.contains(access.stage)
            && boundary.access.contains(access.access);
        let source = if before.is_some() && !stable_read {
            image_access(access.stage | from.stage, access.access | from.access, access.layout)
        } else { access };
        if image_hazard(source, boundary) {
            native.image_releases.push(image_barrier(texture, range, source, boundary));
        }
    }
    pub(super) unsafe fn emit_access_barriers(&mut self, domain: AccessDomain) {
        let native = self.native.as_mut().unwrap();
        if !native.image_overlap_releases.is_empty() {
            native.packet.barriers(&self.raw, native.command, &[], &native.image_overlap_releases);
            native.image_overlap_releases.clear();
        }
        if domain == AccessDomain::Both {
            for (_, ranges) in native.pending_images.drain() {
                native.image_barriers.extend(ranges);
            }
        }
        if matches!(domain, AccessDomain::Buffers | AccessDomain::Both) {
            native.buffer_barriers.extend(native.pending_buffers.drain().map(|(_, access)| access));
        }
        if !native.image_barriers.is_empty() || !native.buffer_barriers.is_empty() {
            native.packet.barriers(&self.raw, native.command, &native.buffer_barriers, &native.image_barriers);
            native.buffer_barriers.clear();
            native.image_barriers.clear();
        }
    }
    pub(super) fn end_access(&mut self) {
        // An operation changes only its own operands. Carry all other pending
        // uses through independent work instead of restoring/reacquiring them.
        let native = self.native.as_mut().unwrap();
        for release in native.buffer_releases.drain(..) {
            native.pending_buffers.insert(release.buffer, release);
        }
        for release in native.image_releases.drain(..) {
            native.pending_images.entry(release.image).or_default().push(release);
        }
    }
    pub(super) unsafe fn finish(&mut self, device: &Device) -> Result<Recorded, vk::Result> {
        if self.failed { return Err(vk::Result::ERROR_VALIDATION_FAILED_EXT); }
        self.emit_access_barriers(AccessDomain::Both);
        let native = self.native.as_mut().unwrap();
        if native.packet.deferred && !native.packet.is_empty() {
            if let Err(error) = native.begin(device) {
                // A driver may have touched the pool before returning its error.
                native.packet.deferred = false;
                return Err(error);
            }
            native.packet.replay(&self.raw, native.command, &mut native.detail);
        }
        // A deferred list may contain only resource ownership, e.g. a
        // reacquired drawable which already holds the requested picture.
        // Its semaphore waits and signals still belong to the submission.
        if !native.packet.deferred {
            self.raw.end_command_buffer(native.command)?;
        }
        Ok(Recorded {
            native: self.native.take(),
            recycle: self.recycle.clone(),
            raw: self.raw.clone(),
        })
    }
}
impl PooledEncoder {
    unsafe fn begin(&mut self, device: &Device) -> Result<(), vk::Result> {
        if self.pool == vk::CommandPool::null() {
            let pool = device.raw.create_command_pool(
                &vk::CommandPoolCreateInfo::default().queue_family_index(device.adapter.queue_family)
                    .flags(vk::CommandPoolCreateFlags::TRANSIENT), None)?;
            let info = vk::CommandBufferAllocateInfo::default().command_pool(pool)
                .level(vk::CommandBufferLevel::PRIMARY).command_buffer_count(1);
            match device.raw.allocate_command_buffers(&info) {
                Ok(buffers) => { self.pool = pool; self.command = buffers[0]; }
                Err(error) => { device.raw.destroy_command_pool(pool, None); return Err(error); }
            }
            device.counters.encoders.fetch_add(1, Ordering::Relaxed);
        }
        device.raw.begin_command_buffer(self.command, &vk::CommandBufferBeginInfo::default()
            .flags(vk::CommandBufferUsageFlags::ONE_TIME_SUBMIT))?;
        self.detail = device.pass_timing.as_ref().map(|config| {
            let capacity = config.capacity;
            let capacity = if self.packet.deferred {
                capacity.min(self.packet.timing_query_count())
            } else { capacity };
            pass_timing::RecorderTiming::new(device.raw.clone(), config, capacity, device.vk_features.pipeline_statistics_query != 0)
        });
        Ok(())
    }
}

pub(super) unsafe fn new_state(device: &Device) -> Result<EncoderState, vk::Result> {
    new_recording(device, false)
}

pub(super) unsafe fn new_recording(device: &Device, deferred: bool) -> Result<EncoderState, vk::Result> {
    if device.lost.load(Ordering::Acquire) { return Err(vk::Result::ERROR_DEVICE_LOST); }
    let native = device.encoder_pool.lock().pop().unwrap_or_default();
    let mut state = EncoderState {
        copied_planes: None,
        native: Some(native), recycle: device.encoder_pool.clone(), raw: device.raw.clone(), failed: false,
    };
    let native = state.native.as_mut().unwrap();
    native.packet.deferred = deferred;
    if !deferred { native.begin(device)?; }
    Ok(state)
}

#[no_mangle]
pub unsafe extern "C" fn at1VkBeginEncoding(
    device: At1VkDevice) -> At1VkEncoder {
    begin_encoding(device, false)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkBeginDeferredEncoding(device: At1VkDevice) -> At1VkEncoder {
    begin_encoding(device, true)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderGetRecordingId(handle: At1VkEncoder) -> u64 {
    if handle.is_null() { return 0; }
    ref_handle::<Encoder, _>(handle).recording_id
}
unsafe fn begin_encoding(device: At1VkDevice, deferred: bool) -> At1VkEncoder {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    static NEXT_RECORDING: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
    let Ok(recording_id) = NEXT_RECORDING.fetch_update(Ordering::Relaxed, Ordering::Relaxed,
        |value| value.checked_add(1)) else {
        fail(&device, "Native recording identity exhausted");
        return ptr::null_mut();
    };
    match new_recording(&device, deferred) {
        Ok(state) => Box::into_raw(Box::new(Encoder {
            recording_id,
            state: UnsafeCell::new(state),
            uploads: UnsafeCell::new(UploadSource::Device),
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
pub unsafe extern "C" fn at1VkEncoderReusePresentation(
    handle: At1VkEncoder, image: At1VkTexture, content: u64,
) -> At1VkBool {
    if handle.is_null() || image.is_null() || content == 0 { return 0; }
    let encoder = ref_handle::<Encoder, _>(handle);
    let texture = ref_handle::<Texture, _>(image);
    let Some(state) = encoder.outside_pass() else { return 0 };
    if !same_device(&encoder.device, &texture.device)
        || crate::wsi::at1VkTextureSetPresentationContent(image, content) != content {
        return 0;
    }
    // A reacquired image is already in PRESENT_SRC_KHR. Queue submission
    // consumes its acquire semaphore and signals the normal present semaphore.
    state.retain_texture(texture);
    1
}

/// Read before Finish while this encoder's single host owner is recording.
/// Deferred and immediate encoders count the same compiled native commands.
#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderGetWorkCounts(handle: At1VkEncoder,
    out: *mut At1VkEncodingWorkCounts) -> At1VkBool {
    if handle.is_null() || out.is_null() { return 0; }
    let encoder = ref_handle::<Encoder, _>(handle);
    let state = &*encoder.state.get();
    let Some(native) = &state.native else { return 0; };
    *out = native.packet.state.work;
    1
}

#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderSealPendingUploads(handle: At1VkEncoder) -> At1VkBool {
    if handle.is_null() { return 0; }
    let encoder = ref_handle::<Encoder, _>(handle);
    if encoder.outside_pass().is_none() || encoder.device.lost.load(Ordering::Acquire) { return 0; }
    let uploads = &mut *encoder.uploads.get();
    if matches!(uploads, UploadSource::Device) {
        *uploads = UploadSource::Sealed { source: encoder.device.uploads.lock().seal(), recording: None };
    }
    1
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
    let mut state = EncoderState {
        copied_planes: None,
        native: locked.native.take(),
        recycle: locked.recycle.clone(),
        raw: locked.raw.clone(),
        failed: false,
    };
    match state.finish(&encoder.device) {
        Ok(recorded) => arc_handle(Arc::new(CommandBuffer {
            uploads: std::mem::take(&mut *encoder.uploads.get()),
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

/// Vulkan accepts consecutive descriptor sets and all their dynamic offsets in
/// one command. Clean or unused slots split the run, preserving their bindings.
pub(super) unsafe fn bind_sets(
    encoder: &mut EncoderState,
    point: vk::PipelineBindPoint,
    layout: &Arc<PipelineLayout>,
    sets: &mut [Option<BoundDescriptorSet>],
    dirty: u64,
) {
    let native = encoder.native.as_mut().unwrap();
    let mut dirty = native.packet.state.descriptor_changes(point, layout, sets, dirty);
    while dirty != 0 {
        let first = dirty.trailing_zeros();
        let count = (dirty >> first).trailing_ones() as usize;
        let range = &mut sets[first as usize..first as usize + count];
        let mut handles = [vk::DescriptorSet::null(); MAX_DESCRIPTOR_SETS as usize];
        if count > 1 { native.bind_offsets.clear(); }
        for (handle, slot) in handles.iter_mut().zip(range.iter_mut()) {
            let bound = slot.as_mut().unwrap();
            *handle = bound.set.raw;
            if count > 1 { native.bind_offsets.extend_from_slice(&bound.offsets); }
            if !bound.retained {
                native.keep.push(Keep::Group(bound.set.clone()));
                bound.retained = true;
            }
        }
        let offsets: &[u32] = if count == 1 { &range[0].as_ref().unwrap().offsets }
                      else { &native.bind_offsets };
        native.packet.bind(&encoder.raw, native.command, point, layout.raw, first,
            &handles[..count], offsets);
        dirty &= !(((1 << count) - 1) << first);
    }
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
pub(super) unsafe fn descriptor_offsets<'a>(offsets: *const u32, count: usize) -> Option<&'a [u32]> {
    if count > isize::MAX as usize / std::mem::size_of::<u32>()
        || (count != 0 && (offsets.is_null() || !offsets.is_aligned()))
    {
        return None;
    }
    Some(slice(offsets, count))
}

pub(super) unsafe fn update_set(
    slot: &mut Option<BoundDescriptorSet>,
    handle: At1VkDescriptorSet,
    offsets: &[u32],
) -> bool {
    if handle.is_null() {
        return slot.take().is_some();
    }
    if let Some(old) = slot {
        if Arc::as_ptr(&old.set) != handle.cast() {
            old.set = clone_handle::<DescriptorSet, _>(handle);
            old.retained = false;
        } else if old.offsets.as_slice() == offsets {
            return false;
        }
        old.offsets.clear();
        old.offsets.extend_from_slice(offsets);
    } else {
        *slot = Some(BoundDescriptorSet {
            set: clone_handle::<DescriptorSet, _>(handle),
            offsets: smallvec::SmallVec::from_slice(offsets),
            retained: false,
        });
    }
    true
}
