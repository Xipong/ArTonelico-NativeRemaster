use super::*;

fn fail_submission(
    device: &Device,
    graphics: parking_lot::MutexGuard<'_, vk::Queue>,
    queue: parking_lot::MutexGuard<'_, QueueState>,
    message: &str,
) -> u64 {
    // Release native queue ownership before invoking caller-controlled loss handling.
    let notify = device.mark_lost();
    drop((queue, graphics));
    if notify {
        device.notify_lost(message);
    }
    0
}

pub(super) unsafe fn submit(
    device: &Arc<Device>,
    handles: &[At1VkCommandBuffer],
) -> u64 {
    submit_with(device, handles, |graphics, info|
        device.raw.queue_submit2(graphics, &[info], vk::Fence::null()))
}

unsafe fn submit_with(
    device: &Arc<Device>,
    handles: &[At1VkCommandBuffer],
    issue: impl FnOnce(vk::Queue, vk::SubmitInfo2<'_>) -> Result<(), vk::Result>,
) -> u64 {
    let (graphics, mut staged) = device.lock_submission();
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    let mut surfaces = Vec::<Arc<Texture>>::new();
    // Validate the one-shot command and acquired image ownership before moving
    // any lists. Queue ownership also serializes presentation retirement.
    let preflight = (|| -> Result<(), &'static str> {
        let mut resources = |native: &PooledEncoder| -> Result<(), &'static str> {
            for &key in &native.acquired_images {
                let image = &native.textures[&key];
                let frame = image.surface_frame().unwrap();
                if frame.retired.load(Ordering::Acquire) || frame.submitted() != 0 {
                    return Err("Swapchain acquisition already retired or submitted");
                }
                if !surfaces.iter().any(|retained| Arc::ptr_eq(retained, image)) {
                    surfaces.push(image.clone());
                }
            }
            Ok(())
        };
        for (index, &handle) in handles.iter().enumerate() {
            if handle.is_null() || handles[..index].contains(&handle) {
                return Err("Null or duplicate submitted command list");
            }
            let command = ref_handle::<CommandBuffer, _>(handle);
            if !same_device(device, &command.device) {
                return Err("Command list belongs to another device");
            }
            let recorded = &*command.recorded.get();
            let record = recorded
                .as_ref()
                .ok_or("Command list was already submitted")?;
            resources(record.native.as_ref().unwrap())?;
        }
        if let Some(pending) = &staged.pending {
            resources(pending.native.as_ref().unwrap())?;
        }
        Ok(())
    })();
    if let Err(message) = preflight {
        drop((staged, graphics));
        fail(device, message);
        return 0;
    }
    let mut queue = device.state.lock();
    let index = match queue.last.checked_add(1) {
        Some(index) => index,
        None => {
            drop(staged);
            return fail_submission(device, graphics, queue, "Timeline submission index exhausted");
        }
    };
    // All transfers up to this admission belong to index. The next source may
    // start a new upload batch throughout native recording, submission and
    // receipt publication, without claiming any of these staging pages.
    let pending = staged.seal(index);
    drop(staged);
    let mut lists = Vec::with_capacity(handles.len() + 2);
    if let Some(mut pending) = pending {
        match pending.finish() {
            Ok(recorded) => lists.push(recorded),
            Err(error) => {
                return fail_submission(device, graphics, queue,
                    &format!("Cannot finish sealed upload commands: {error}"));
            }
        }
    }
    for &handle in handles {
        lists.push(
            (&mut *ref_handle::<CommandBuffer, _>(handle).recorded.get())
                .take()
                .unwrap(),
        );
    }
    let timing_pair = if let Some(timing) = queue.timing.as_mut() {
        match timing.next(&device.raw) {
            Ok(pair) => Some(pair),
            Err(error) => {
                timing.fail(error);
                None
            }
        }
    } else {
        None
    };
    let mut tail = if timing_pair.is_some() {
        match new_state(device) {
            Ok(state) => Some(state),
            Err(error) => {
                return fail_submission(
                    device,
                    graphics,
                    queue,
                    &format!("Cannot encode final transitions: {error}"),
                );
            }
        }
    } else {
        None
    };
    let mut start = None;
    // A freshly created swapchain image has no PRESENT layout yet.
    // Establish it once, before all independently recorded lists. Reacquired
    // images already have that layout and need no extra command buffer.
    let initialize_surface = surfaces.iter().any(|texture|
        texture.surface_frame().unwrap().needs_initial_layout());
    if timing_pair.is_some() || initialize_surface {
        match new_state(device) {
            Ok(mut state) => {
                if let Some((pool, query)) = timing_pair {
                    device.raw.cmd_reset_query_pool(state.command(), pool, query, 2);
                    device.raw.cmd_write_timestamp2(state.command(),
                        vk::PipelineStageFlags2::TOP_OF_PIPE, pool, query);
                    device.raw.cmd_write_timestamp2(tail.as_ref().unwrap().command(),
                        vk::PipelineStageFlags2::BOTTOM_OF_PIPE, pool, query + 1);
                }
                for texture in &surfaces {
                    if !texture.surface_frame().unwrap().needs_initial_layout() { continue; }
                    let boundary = texture.boundary();
                    let from = TextureState { stage: boundary.stage, ..TextureState::NEW };
                    let barriers = [image_barrier(texture, image_range(texture, 0, 0), from, boundary)];
                    device.raw.cmd_pipeline_barrier2(state.command(),
                        &vk::DependencyInfo::default().image_memory_barriers(&barriers));
                }
                match state.finish() {
                    Ok(record) => start = Some(record),
                    Err(error) => {
                        return fail_submission(device, graphics, queue,
                            &format!("Cannot finish submission prologue: {error}"));
                    }
                }
            }
            Err(error) => {
                return fail_submission(device, graphics, queue,
                    &format!("Cannot encode submission prologue: {error}"));
            }
        }
    }
    let tail = match tail.take() {
        Some(mut state) => match state.finish() {
            Ok(record) => Some(record),
            Err(error) => {
                return fail_submission(
                    device,
                    graphics,
                    queue,
                    &format!("Cannot finish submitted batch: {error}"),
                );
            }
        },
        None => None,
    };
    let mut command_infos = std::mem::take(&mut queue.submit_commands);
    command_infos.clear();
    if let Some(record) = &start {
        command_infos.push(
            vk::CommandBufferSubmitInfo::default()
                .command_buffer(record.native.as_ref().unwrap().command),
        );
    }
    for record in &lists {
        let native = record.native.as_ref().unwrap();
        command_infos.push(vk::CommandBufferSubmitInfo::default().command_buffer(native.command));
    }
    if let Some(record) = &tail {
        command_infos.push(
            vk::CommandBufferSubmitInfo::default()
                .command_buffer(record.native.as_ref().unwrap().command),
        );
    }
    let mut waits = std::mem::take(&mut queue.submit_waits);
    let mut signals = std::mem::take(&mut queue.submit_signals);
    waits.clear();
    signals.clear();
    for texture in &surfaces {
        let frame = texture.surface_frame().unwrap();
        if let Some(semaphore) = frame.acquire_wait() {
            // A display may hold the image until a previous presentation retires.
            // In a timing capture that wait must complete before the opening
            // TOP_OF_PIPE timestamp, even when the first image use is much later.
            let stage = if timing_pair.is_some() {
                vk::PipelineStageFlags2::ALL_COMMANDS
            } else {
                texture.boundary().stage
            };
            waits.push(vk::SemaphoreSubmitInfo::default().semaphore(semaphore).stage_mask(stage));
        }
        signals.push(
            vk::SemaphoreSubmitInfo::default()
                .semaphore(frame.present_signal())
                .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS),
        );
    }
    signals.push(
        vk::SemaphoreSubmitInfo::default()
            .semaphore(device.timeline)
            .value(index)
            .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS),
    );
    let submission = vk::SubmitInfo2::default()
        .wait_semaphore_infos(&waits)
        .command_buffer_infos(&command_infos)
        .signal_semaphore_infos(&signals);
    trace_vulkan(format_args!(
        "begin vkQueueSubmit2 index={} commands={} waits={} signals={}",
        index,
        command_infos.len(),
        waits.len(),
        signals.len()
    ));
    // Graphics ownership orders native submissions and their receipts. Polls
    // and callback registration need only the last committed queue state.
    drop(queue);
    let result = issue(*graphics, submission);
    trace_vulkan(format_args!("end vkQueueSubmit2 index={index} result={result:?}"));
    if let Err(error) = result {
        for texture in &surfaces {
            texture.surface_frame().unwrap().mark_submission_failed();
        }
        let notify = device.mark_lost();
        if device
            .wait_all_queues_idle(&graphics)
            .is_err_and(|e| e != vk::Result::ERROR_DEVICE_LOST)
        {
            std::mem::forget(lists);
            std::mem::forget(tail);
            std::mem::forget(start);
            std::mem::forget(device.clone());
        }
        drop(graphics);
        if notify {
            device.notify_lost(&format!("vkQueueSubmit2 failed: {error}"));
        }
        return 0;
    }
    for list in &mut lists {
        let native = list.native.as_mut().unwrap();
        for key in native.display_writes.drain(..) {
            native.textures[&key].display_paint.as_ref().unwrap().submitted();
        }
    }
    let mut queue = device.state.lock();
    queue.submit_commands = command_infos;
    queue.submit_waits = waits;
    queue.submit_signals = signals;
    queue.last = index;
    for texture in &surfaces {
        texture.surface_frame().unwrap().mark_submitted(index);
    }
    if let Some(record) = start {
        lists.push(record);
    }
    queue.inflight.push_back(Submission { index, lists, tail });
    if timing_pair.is_some() {
        queue.timing.as_mut().unwrap().record(index);
    }
    drop((queue, graphics));
    index
}
#[no_mangle]
pub unsafe extern "C" fn at1VkSubmit(
    q: At1VkDevice,
    count: usize,
    commands: *const At1VkCommandBuffer,
) -> At1VkSubmissionIndex {
    if q.is_null() || (count != 0 && commands.is_null()) {
        return 0;
    }
    let device = clone_handle::<Device, _>(q);
    submit(&device, slice(commands, count))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkOnSubmissionComplete(
    h: At1VkDevice,
    index: At1VkSubmissionIndex,
    info: At1VkSubmissionCallbackInfo,
) {
    let device = ref_handle::<Device, _>(h);
    let mut queue = device.state.lock();
    if index > queue.last || device.lost.load(Ordering::Acquire) {
        drop(queue);
        if let Some(callback) = info.callback {
            callback(At1VkSubmissionStatus_Error,
                message_view("Invalid or lost submission timeline"), info.userdata1);
        }
        return;
    }
    let at = queue.callbacks.partition_point(|pending| pending.index <= index);
    queue.callbacks.insert(at, DoneCallback { index, info });
    drop(queue);
    poll(device, false, None);
}
pub(crate) unsafe fn poll(device: &Device, wait: bool, target: Option<u64>) -> bool {
    let wait_index = {
        let queue = device.state.lock();
        let target = target.unwrap_or(queue.last);
        if target > queue.last {
            drop(queue);
            fail(device, "Submission receipt has not been submitted to this device");
            return false;
        }
        target
    };
    if wait {
        let semaphores = [device.timeline];
        let values = [wait_index];
        if let Err(error) = device.raw.wait_semaphores(
            &vk::SemaphoreWaitInfo::default()
                .semaphores(&semaphores)
                .values(&values),
            u64::MAX,
        ) {
            driver_error(device, error);
            if error == vk::Result::ERROR_DEVICE_LOST {
                cancel_lost(device);
            }
            return false;
        }
    }
    let value = match device.raw.get_semaphore_counter_value(device.timeline) {
        Ok(value) => value,
        Err(error) => {
            driver_error(device, error);
            if error == vk::Result::ERROR_DEVICE_LOST {
                cancel_lost(device);
            }
            return false;
        }
    };
    let mut queue = device.state.lock();
    // Counter samples can arrive at this lock out of time order; all
    // writers retire under this mutex and the published prefix is monotonic.
    // A fast GPU can already have signalled the submission whose driver
    // call has not returned. Only published receipts may retire their pages,
    // invoke callbacks or become visible to readers.
    let completed = device.completed.load(Ordering::Relaxed).max(value.min(queue.last));
    device.completed.store(completed, Ordering::Release);
    let mut retired = Vec::new();
    while queue.inflight.front().is_some_and(|s| s.index <= completed) {
        retired.push(queue.inflight.pop_front().unwrap());
    }
    let mut callbacks = Vec::new();
    while queue
        .callbacks
        .front()
        .is_some_and(|s| s.index <= completed)
    {
        callbacks.push(queue.callbacks.pop_front().unwrap());
    }
    let ready = completed >= target.unwrap_or(queue.last);
    drop(queue);
    drop(retired);
    for done in callbacks {
        if let Some(callback) = done.info.callback {
            callback(
                At1VkSubmissionStatus_Success,
                message_view(""),
                done.info.userdata1,
            );
        }
    }
    ready
}
unsafe fn cancel_lost(device: &Device) {
    let (callbacks, submissions, pending, uploads) = {
        // A submit that reported success must publish its owned command lists
        // before cancellation drains them. Invoke callbacks after both locks.
        let (_graphics, mut staged) = device.lock_submission();
        let mut queue = device.state.lock();
        (
            std::mem::take(&mut queue.callbacks),
            std::mem::take(&mut queue.inflight),
            staged.pending.take(),
            std::mem::take(&mut staged.pages),
        )
    };
    drop(submissions);
    drop(pending);
    drop(uploads);
    for done in callbacks {
        if let Some(callback) = done.info.callback {
            callback(
                At1VkSubmissionStatus_Error,
                message_view("Vulkan device lost"),
                done.info.userdata1,
            );
        }
    }
}
pub(crate) fn wait_idle(device: &Device) -> bool {
    unsafe {
        let result = {
            let graphics = device.graphics_queue.lock();
            device.wait_all_queues_idle(&graphics)
        };
        match result {
            Ok(()) if device.lost.load(Ordering::Acquire) => {
                cancel_lost(device);
                true
            }
            Ok(()) => poll(device, false, None),
            Err(vk::Result::ERROR_DEVICE_LOST) => {
                device.device_lost("Vulkan device lost during teardown");
                cancel_lost(device);
                true
            }
            Err(error) => {
                driver_error(device, error);
                false
            }
        }
    }
}
pub(crate) unsafe fn drain(device: &Arc<Device>) {
    if device.uploads.lock().pending.is_some() {
        submit(device, &[]);
    }
    if wait_idle(device) {
        let completed = device.completed.load(Ordering::Acquire);
        let mut uploads = device.uploads.lock();
        let pending = uploads.pending.is_some();
        // A smaller completed page may already have been reset and skipped
        // by a larger write. Only pending bytes and in-flight receipts still
        // need their pages in the pool. Idle buffers would pin the device.
        uploads.pages.retain(|page| page.retire > completed ||
            (pending && page.retire == 0 && page.cursor != 0));
    }
}
pub(crate) unsafe fn finish_timing(device: &Device) {
    // Keep a pending driver's timestamp pair alive through its receipt commit.
    let graphics = device.graphics_queue.lock();
    let mut queue = device.state.lock();
    if device.completed.load(Ordering::Acquire) < queue.last {
        return;
    }
    if let Some(mut timing) = queue.timing.take() {
        drop((queue, graphics));
        timing.report(device);
        timing.destroy(&device.raw);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDevicePoll(
    h: At1VkDevice,
    wait: At1VkBool,
    index: *const At1VkSubmissionIndex,
) -> At1VkBool {
    poll(
        ref_handle::<Device, _>(h),
        wait != 0,
        index.as_ref().copied(),
    ) as At1VkBool
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceGetCompletedSubmissionIndex(
    h: At1VkDevice,
) -> At1VkSubmissionIndex {
    ref_handle::<Device, _>(h).completed.load(Ordering::Acquire)
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn lost_callback(
        handle: At1VkDevice,
        _: At1VkStringView,
        userdata: *mut c_void,
    ) {
        let device = ref_handle::<Device, _>(handle);
        assert!(device.lost.load(Ordering::Acquire));
        assert!(device.graphics_queue.try_lock().is_some());
        assert!(device.uploads.try_lock().is_some());
        assert!(device.state.try_lock().is_some());
        assert_eq!(at1VkDeviceGetCompletedSubmissionIndex(handle), 0);
        (&*userdata.cast::<std::sync::atomic::AtomicUsize>()).fetch_add(1, Ordering::Relaxed);
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn waiting_submit_leaves_the_other_queue_owner_free() {
        use std::{sync::mpsc, time::Duration};

        unsafe {
            let context = at1VkCreateInstance(ptr::null());
            assert!(!context.is_null());
            let handle = at1VkCreateDevice(context, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            for present_busy in [true, false] {
                // Model a single native queue, even on a multi-queue adapter.
                let present = present_busy.then(|| device.graphics_queue.lock());
                let upload = (!present_busy).then(|| device.uploads.lock());
                let worker_device = device.clone();
                let (started, entering) = mpsc::channel();
                let (sent, receipt) = mpsc::channel();
                let worker = std::thread::spawn(move || {
                    started.send(()).unwrap();
                    sent.send(submit(&worker_device, &[])).unwrap();
                });
                entering.recv().unwrap();
                let blocked = receipt.recv_timeout(Duration::from_millis(30)).is_err();
                let deadline = Duration::from_millis(100);
                let other_free = if present_busy {
                    device.uploads.try_lock_for(deadline).is_some()
                } else {
                    device.graphics_queue.try_lock_for(deadline).is_some()
                };
                drop((present, upload));
                worker.join().unwrap();
                assert!(blocked);
                assert!(other_free, "waiting submit held the other owner, present_busy={present_busy}");
                let index = receipt.recv().unwrap();
                assert_eq!(index, if present_busy { 1 } else { 2 });
                assert!(poll(&device, true, Some(index)));
            }
            // Reading a completed GPU prefix while preparing a HUD or a
            // source is independent of unrelated upload / submission work.
            let staging = device.uploads.lock();
            let reader = device.clone();
            let (sent, receipt) = mpsc::channel();
            let observer = std::thread::spawn(move ||
                sent.send(at1VkDeviceGetCompletedSubmissionIndex(Arc::as_ptr(&reader).cast_mut().cast())).unwrap()
            );
            let observed = receipt.recv_timeout(Duration::from_secs(2));
            drop(staging);
            observer.join().unwrap();
            assert_eq!(observed.unwrap(), 2);
            drop(device);
            at1VkDeviceRelease(handle);
            at1VkInstanceRelease(context);
        }
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn targeted_poll_reports_its_receipt_while_the_next_submission_is_blocked() {
        use ash::vk::TaggedStructure;

        unsafe {
            let context = at1VkCreateInstance(ptr::null());
            assert!(!context.is_null());
            let handle = at1VkCreateDevice(context, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let mut timeline = vk::SemaphoreTypeCreateInfo::default().semaphore_type(vk::SemaphoreType::TIMELINE);
            let gate = device.raw.create_semaphore(
                &vk::SemaphoreCreateInfo::default().push(&mut timeline), None).unwrap();

            let first = submit(&device, &[]);
            assert_ne!(first, 0);
            let second = submit_with(&device, &[], |queue, info| {
                let wait = [vk::SemaphoreSubmitInfo::default().semaphore(gate).value(1)
                    .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)];
                device.raw.queue_submit2(queue, &[info.wait_semaphore_infos(&wait)], vk::Fence::null())
            });
            assert_ne!(second, 0);
            let waited = at1VkDevicePoll(handle, 1, &first);
            let first_ready = at1VkDevicePoll(handle, 0, &first);
            let second_ready = at1VkDevicePoll(handle, 0, &second);
            let queue_idle = at1VkDevicePoll(handle, 0, ptr::null());

            device.raw.signal_semaphore(&vk::SemaphoreSignalInfo::default().semaphore(gate).value(1)).unwrap();
            assert_ne!(at1VkDevicePoll(handle, 1, &second), 0);
            device.raw.destroy_semaphore(gate, None);
            drop(device);
            at1VkDeviceRelease(handle);
            at1VkInstanceRelease(context);
            assert_eq!((waited, first_ready, second_ready, queue_idle), (1, 1, 0, 0));
        }
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn releasing_device_frees_reusable_upload_pages_of_all_sizes() {
        unsafe {
            let context = at1VkCreateInstance(ptr::null());
            assert!(!context.is_null());
            let handle = at1VkCreateDevice(context, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let owner = Arc::downgrade(&device);
            let bytes = vec![42; (1 << 20) + 4];
            let buffer = resources::create_buffer_named(device.clone(), bytes.len() as u64,
                At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "upload page retirement").unwrap();
            // The second write leaves the first completed page idle because
            // its allocation is too small to hold the new transfer.
            for data in [&bytes[..4], &bytes[..]] {
                transfer::record_buffer_upload(&mut device.uploads.lock(), &device, &buffer, 0, data).unwrap();
                let index = submit(&device, &[]);
                assert_ne!(index, 0);
                assert!(poll(&device, true, Some(index)));
            }
            drop((buffer, device));
            at1VkDeviceRelease(handle);
            assert!(owner.upgrade().is_none(), "an unused staging buffer kept the device alive");
            at1VkInstanceRelease(context);
        }
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn submit_driver_wait_leaves_uploads_independent_and_preserves_the_receipt() {
        use std::{sync::mpsc, time::Duration};

        unsafe {
            let instance = at1VkCreateInstance(ptr::null());
            assert!(!instance.is_null());
            let handle = at1VkCreateDevice(instance, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let buffer = resources::create_buffer_named(device.clone(), 4, At1VkBufferUsage_CopyDst,
                At1VkMemory_Readback, "queue receipt test").unwrap();
            transfer::record_buffer_upload(&mut device.uploads.lock(), &device, &buffer, 0, &[11; 4]).unwrap();

            let (entered, entering) = mpsc::channel();
            let (staged, staging) = mpsc::channel();
            let (signalled, signalling) = mpsc::channel();
            let (commit, committing) = mpsc::channel();
            let (published, publishing) = mpsc::channel();
            let limit = Duration::from_secs(5);
            let worker = device.clone();
            let thread = std::thread::spawn(move || {
                let receipt = submit_with(&worker, &[], |graphics, info| {
                    entered.send(()).unwrap();
                    // An ordinary image allocation and upload must finish
                    // while the driver is blocked on this submission.
                    staging.recv_timeout(limit).unwrap();
                    worker.raw.queue_submit2(graphics, &[info], vk::Fence::null())?;
                    worker.raw.wait_semaphores(&vk::SemaphoreWaitInfo::default()
                        .semaphores(&[worker.timeline]).values(&[1]), u64::MAX)?;
                    signalled.send(()).unwrap();
                    committing.recv_timeout(limit).unwrap();
                    Ok(())
                });
                published.send(receipt).unwrap();
            });
            entering.recv_timeout(limit).unwrap();
            let texture = at1VkDeviceCreateTexture(handle, &At1VkTextureDescriptor {
                size: At1VkExtent3D { width: 16, height: 16, depthOrArrayLayers: 1 },
                mipLevelCount: 1,
                format: At1VkTextureFormat_RGBA8Unorm,
                usage: At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst,
                ..Default::default()
            });
            assert!(!texture.is_null());
            transfer::record_buffer_upload(&mut device.uploads.lock(), &device, &buffer, 0, &[22; 4]).unwrap();
            {
                let batch = device.uploads.lock();
                assert!(batch.pending.is_some());
                assert_eq!(batch.pages.len(), 2);
                assert_eq!((batch.pages[0].retire, batch.pages[1].retire), (1, 0));
                assert_eq!(device.state.lock().last, 0);
            }
            staged.send(()).unwrap();
            signalling.recv_timeout(limit).unwrap();
            assert!(poll(&device, false, None));
            assert_eq!(at1VkDeviceGetCompletedSubmissionIndex(handle), 0);
            let next_producer = device.uploads.lock();
            commit.send(()).unwrap();
            let first_receipt = publishing.recv_timeout(limit);
            drop(next_producer);
            thread.join().unwrap();
            assert_eq!(first_receipt.unwrap(), 1);
            assert!(poll(&device, true, Some(1)));
            let read = || {
                buffer.invalidate(0, 4).unwrap();
                *buffer.mapped_ptr().unwrap().as_ptr().cast::<[u8; 4]>()
            };
            assert_eq!(read(), [11; 4]);
            assert_eq!(submit(&device, &[]), 2);
            assert!(poll(&device, true, Some(2)));
            assert_eq!(read(), [22; 4]);
            at1VkTextureRelease(texture);
            drop((buffer, device));
            at1VkDeviceRelease(handle);
            at1VkInstanceRelease(instance);
        }
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn terminal_submit_loss_callback_reenters_completion() {
        unsafe {
            let callbacks = std::sync::atomic::AtomicUsize::new(0);
            let context = at1VkCreateInstance(ptr::null());
            assert!(!context.is_null());
            let handle = at1VkCreateDevice(
                context,
                &At1VkDeviceDescriptor {
                    deviceLostCallbackInfo: At1VkDeviceLostCallbackInfo {
                        callback: Some(lost_callback),
                        userdata1: (&callbacks as *const std::sync::atomic::AtomicUsize)
                            .cast_mut()
                            .cast(),
                    },
                    ..Default::default()
                },
            );
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            // Exhaust the counter only in this test. The next call exercises
            // the production terminal-submit path without a driver fault or
            // a production-only failure-injection switch.
            device.state.lock().last = u64::MAX;
            assert_eq!(submit(&device, &[]), 0);
            assert_eq!(callbacks.load(Ordering::Acquire), 1);
            assert_eq!(submit(&device, &[]), 0);
            assert_eq!(callbacks.load(Ordering::Acquire), 1);
            device.state.lock().last = 0;
            drop(device);
            at1VkDeviceRelease(handle);
            at1VkInstanceRelease(context);
        }
    }
}
