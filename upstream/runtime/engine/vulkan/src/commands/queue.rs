use super::*;
use parking_lot::MutexGuard;
use smallvec::SmallVec;

struct SubmissionClaims<'a, 'frame> {
    writer: MutexGuard<'a, SubmitState>,
    // Most submissions have zero or one acquired image.
    frames: SmallVec<[MutexGuard<'frame, ()>; 1]>,
}

fn fail_submission(
    device: &Device,
    claims: SubmissionClaims<'_, '_>,
    message: &str,
    admitted: impl FnOnce(u64),
) -> u64 {
    // Release native queue ownership before invoking caller-controlled loss handling.
    let notify = device.mark_lost();
    drop(claims);
    admitted(0);
    if notify {
        device.notify_lost(message);
    }
    0
}

pub(super) unsafe fn submit(device: &Arc<Device>, handles: &[At1VkCommandBuffer]) -> u64 {
    submit_with(device, handles, |_| {}, |graphics, info|
        device.raw.queue_submit2(graphics, &[info], vk::Fence::null()))
}

unsafe fn submit_with(
    device: &Arc<Device>,
    handles: &[At1VkCommandBuffer],
    admitted: impl FnOnce(u64),
    issue: impl FnOnce(vk::Queue, vk::SubmitInfo2<'_>) -> Result<(), vk::Result>,
) -> u64 {
    let uses_device_uploads = handles.is_empty() || handles.iter().any(|&handle|
        !handle.is_null() && matches!(ref_handle::<CommandBuffer, _>(handle).uploads, UploadSource::Device));
    let (writer, mut staged) = if uses_device_uploads {
        let (writer, staged) = device.lock_submission();
        (writer, Some(staged))
    } else {
        (device.submission.lock(), None)
    };
    if device.lost.load(Ordering::Acquire) {
        drop((staged, writer));
        admitted(0);
        return 0;
    }
    let mut surfaces = SmallVec::<[Arc<Texture>; 1]>::new();
    // Validate the one-shot command and acquired image ownership before moving
    // any lists. A concurrent discard waits for this writer to publish its receipt.
    let preflight = (|| -> Result<(), &'static str> {
        let mut resources = |native: &PooledEncoder| -> Result<(), &'static str> {
            for &key in &native.acquired_images {
                let image = &native.textures[&key];
                if !surfaces.iter().any(|retained| Arc::ptr_eq(retained, image)) {
                    surfaces.push(image.clone());
                }
            }
            Ok(())
        };
        let mut seen = (handles.len() > 1).then(FastMap::default);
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
            if let UploadSource::Sealed { source, recording } = &command.uploads {
                source.validate(&mut resources, &mut seen)?;
                if let Some(cut) = recording { cut.validate(&mut resources, &mut seen)?; }
            }
            resources(record.native.as_ref().unwrap())?;
        }
        if let Some(batch) = &staged {
            batch.cut.validate(&mut resources, &mut seen)?;
            if let Some(pending) = &batch.pending {
                resources(pending.native.as_ref().unwrap())?;
            }
        }
        Ok(())
    })();
    if let Err(message) = preflight {
        drop((staged, writer));
        admitted(0);
        fail(device, message);
        return 0;
    }
    let mut claims = SubmissionClaims { writer, frames: SmallVec::new() };
    for texture in &surfaces {
        let Some(claim) = texture.surface_frame().unwrap().claim_submission() else {
            drop((staged, claims));
            admitted(0);
            fail(device, "Swapchain acquisition already retired or submitted");
            return 0;
        };
        claims.frames.push(claim);
    }
    if let Some(detail) = claims.writer.detail.as_mut() {
        detail.harvest_if_needed(device);
    }
    let previous = device.committed.load(Ordering::Relaxed);
    let index = match previous.checked_add(1) {
        Some(index) => index,
        None => {
            drop(staged);
            return fail_submission(device, claims, "Timeline submission index exhausted", admitted);
        }
    };
    let mut live = staged.as_mut().map(|batch| (std::mem::take(&mut batch.cut), batch.take_pending()));
    drop(staged);
    let mut lists = SubmittedLists::with_capacity(handles.len());
    let mut finish_live = |lists: &mut SubmittedLists| -> Result<(), vk::Result> {
        if let Some((cut, pending)) = live.take() {
            cut.finish_into(device, lists)?;
            if let Some(mut commands) = pending { lists.push(commands.finish(device)?); }
        }
        Ok(())
    };
    let result = (|| -> Result<(), vk::Result> {
        for &handle in handles {
            let command = ref_handle::<CommandBuffer, _>(handle);
            match &command.uploads {
                UploadSource::Device => finish_live(&mut lists)?,
                UploadSource::Sealed { source, recording } => {
                    source.finish_into(device, &mut lists)?;
                    if let Some(cut) = recording { cut.finish_into(device, &mut lists)?; }
                }
            }
            lists.push((&mut *command.recorded.get()).take().unwrap());
        }
        // An empty submission flushes pending device uploads on its own.
        finish_live(&mut lists)
    })();
    if let Err(error) = result {
        return fail_submission(device, claims,
            &format!("Cannot finish sealed upload commands: {error}"), admitted);
    }
    let timing_pair = if let Some(timing) = claims.writer.timing.as_mut() {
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
                    claims,
                    &format!("Cannot encode final transitions: {error}"), admitted,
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
                match state.finish(device) {
                    Ok(record) => start = Some(record),
                    Err(error) => {
                        return fail_submission(device, claims,
                            &format!("Cannot finish submission prologue: {error}"), admitted);
                    }
                }
            }
            Err(error) => {
                return fail_submission(device, claims,
                    &format!("Cannot encode submission prologue: {error}"), admitted);
            }
        }
    }
    let tail = match tail.take() {
        Some(mut state) => match state.finish(device) {
            Ok(record) => Some(record),
            Err(error) => {
                return fail_submission(
                    device,
                    claims,
                    &format!("Cannot finish submitted batch: {error}"), admitted,
                );
            }
        },
        None => None,
    };
    let SubmitState { commands: command_infos, waits, signals, .. } = &mut *claims.writer;
    command_infos.clear();
    if let Some(record) = &start {
        command_infos.push(
            vk::CommandBufferSubmitInfo::default()
                .command_buffer(record.native.as_ref().unwrap().command),
        );
    }
    for record in &lists {
        let native = record.native.as_ref().unwrap();
        if !native.packet.deferred {
            command_infos.push(vk::CommandBufferSubmitInfo::default().command_buffer(native.command));
        }
    }
    if let Some(record) = &tail {
        command_infos.push(
            vk::CommandBufferSubmitInfo::default()
                .command_buffer(record.native.as_ref().unwrap().command),
        );
    }
    waits.clear();
    signals.clear();
    for texture in &surfaces {
        let frame = texture.surface_frame().unwrap();
        // A timing capture must wait before its opening TOP_OF_PIPE timestamp.
        let stage = if timing_pair.is_some() {
            vk::PipelineStageFlags2::ALL_COMMANDS
        } else {
            texture.boundary().stage
        };
        waits.push(vk::SemaphoreSubmitInfo::default().semaphore(frame.acquire_wait()).stage_mask(stage));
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
        .wait_semaphore_infos(waits)
        .command_buffer_infos(command_infos)
        .signal_semaphore_infos(signals);
    trace_vulkan(format_args!(
        "begin vkQueueSubmit2 index={} commands={} waits={} signals={}",
        index,
        command_infos.len(),
        waits.len(),
        signals.len()
    ));
    // Single-queue devices share this handle with Present. Upload finalization,
    // query recording and submission preflight require no native queue access.
    let graphics = device.graphics_queue.lock();
    admitted(index);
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
        drop((graphics, claims));
        if notify {
            device.notify_lost(&format!("vkQueueSubmit2 failed: {error}"));
        }
        return 0;
    }
    drop(graphics);
    for list in &mut lists {
        let native = list.native.as_mut().unwrap();
        for key in native.display_writes.drain(..) {
            native.textures[&key].display_paint.as_ref().unwrap().submitted();
        }
    }
    // The successful native submit owns these pools. Attach the actual
    // command buffer ordinal (including the optional prologue) and receipt.
    if let Some(detail) = claims.writer.detail.as_mut() {
        let mut ordinal = if start.is_some() { 1 } else { 0 };
        for record in &mut lists {
            let native = record.native.as_mut().unwrap();
            if !native.packet.deferred {
                detail.record(index, ordinal, &mut native.detail);
                ordinal += 1;
            }
        }
    }
    let mut queue = device.state.lock();
    for texture in &surfaces {
        texture.surface_frame().unwrap().mark_submitted(index);
    }
    if let Some(record) = start {
        lists.push(record);
    }
    queue.inflight.push_back(Submission { index, _lists: lists, _tail: tail });
    if timing_pair.is_some() {
        claims.writer.timing.as_mut().unwrap().record(index);
    }
    // A native timeline signal alone does not grant a host receipt. Publish
    // only after its complete resource ownership enters the ordered ledger.
    device.committed.store(index, Ordering::Release);
    drop((queue, claims));
    index
}
#[no_mangle]
pub unsafe extern "C" fn at1VkSubmit(
    q: At1VkDevice,
    count: usize,
    commands: *const At1VkCommandBuffer,
) -> At1VkSubmissionIndex {
    at1VkSubmitWithAdmission(q, count, commands, None, ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn at1VkSubmitWithAdmission(
    q: At1VkDevice,
    count: usize,
    commands: *const At1VkCommandBuffer,
    callback: At1VkSubmissionAdmissionCallback,
    userdata: *mut c_void,
) -> At1VkSubmissionIndex {
    let admitted = |index| {
        if let Some(callback) = callback {
            callback(index, userdata);
        }
    };
    if q.is_null() || (count != 0 && commands.is_null()) {
        admitted(0);
        return 0;
    }
    let device = clone_handle::<Device, _>(q);
    submit_with(&device, slice(commands, count), admitted, |graphics, info|
        device.raw.queue_submit2(graphics, &[info], vk::Fence::null()))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkOnSubmissionComplete(
    h: At1VkDevice,
    index: At1VkSubmissionIndex,
    info: At1VkSubmissionCallbackInfo,
) {
    let device = ref_handle::<Device, _>(h);
    let mut queue = device.state.lock();
    if index > device.committed.load(Ordering::Relaxed) || device.lost.load(Ordering::Acquire) {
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
    let last = device.committed.load(Ordering::Acquire);
    let wait_index = target.unwrap_or(last);
    if wait_index > last {
        fail(device, "Submission receipt has not been submitted to this device");
        return false;
    }
    let observed = (|| {
        if wait && !device.wait_for_timeline(wait_index, u64::MAX)? {
            return Err(vk::Result::TIMEOUT);
        }
        device.observe_timeline(last)
    })();
    let value = match observed {
        Ok(value) => value,
        Err(error) => {
            driver_error(device, error);
            if error == vk::Result::ERROR_DEVICE_LOST { cancel_lost(device); }
            return false;
        }
    };
    let mut queue = device.state.lock();
    // Counter samples can arrive at this lock out of time order; all
    // writers retire under this mutex and the published prefix is monotonic.
    // A fast GPU can already have signalled the submission whose driver
    // call has not returned. Only published receipts may retire their pages,
    // invoke callbacks or become visible to readers.
    let committed = device.committed.load(Ordering::Relaxed);
    let completed = device.completed.load(Ordering::Relaxed).max(value.min(committed));
    device.completed.store(completed, Ordering::Release);
    let mut retired = SmallVec::<[Submission; 2]>::new();
    while queue.inflight.front().is_some_and(|s| s.index <= completed) {
        retired.push(queue.inflight.pop_front().unwrap());
    }
    let mut callbacks = SmallVec::<[DoneCallback; 1]>::new();
    while queue
        .callbacks
        .front()
        .is_some_and(|s| s.index <= completed)
    {
        callbacks.push(queue.callbacks.pop_front().unwrap());
    }
    let ready = completed >= target.unwrap_or(committed);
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
    let (callbacks, submissions, pending, cut, uploads) = {
        // A submit that reported success must publish its owned command lists
        // before cancellation drains them. Invoke callbacks after both locks.
        let (_writer, mut staged) = device.lock_submission();
        let mut queue = device.state.lock();
        (
            std::mem::take(&mut queue.callbacks),
            std::mem::take(&mut queue.inflight),
            staged.take_pending(),
            std::mem::take(&mut staged.cut),
            std::mem::take(&mut staged.pages),
        )
    };
    drop(submissions);
    drop(pending);
    cut.discard_lost();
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
            let _writer = device.submission.lock();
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
    let flush = {
        let staged = device.uploads.lock();
        staged.pending.is_some() || staged.cut.pending()
    };
    if flush { submit(device, &[]); }
    if wait_idle(device) {
        let mut uploads = device.uploads.lock();
        // The entire active prefix has a lease in its recorder. Retaining
        // leased pages preserves it even if another producer started writing.
        uploads.pages.retain(|page| Arc::strong_count(&page.buffer) > 1);
    }
}
pub(crate) unsafe fn finish_timing(device: &Device) {
    // Keep a pending driver's timestamp pair alive through its receipt commit.
    let mut writer = device.submission.lock();
    if device.completed.load(Ordering::Acquire) < device.committed.load(Ordering::Acquire) {
        return;
    }
    let detail = writer.detail.take();
    let timing = writer.timing.take();
    drop(writer);
    if let Some(mut timing) = timing {
        timing.report(device);
        timing.destroy(&device.raw);
    }
    if let Some(mut detail) = detail {
        detail.report(device);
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

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceObserveCompletedPrefix(
    handle: At1VkDevice,
    submitted: At1VkSubmissionIndex,
) -> At1VkSubmissionIndex {
    let device = ref_handle::<Device, _>(handle);
    match device.observe_timeline(submitted) {
        Ok(value) => value.min(submitted),
        Err(error) => {
            driver_error(device, error);
            device.completed.load(Ordering::Acquire).min(submitted)
        }
    }
}

// Wait for one already published receipt, without visiting the queue
// ledger, dropping command lists, or running unrelated success callbacks.
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceWaitSubmitted(
    handle: At1VkDevice,
    submitted: At1VkSubmissionIndex,
) -> At1VkBool {
    if handle.is_null() || submitted == 0 { return 0; }
    let device = ref_handle::<Device, _>(handle);
    if submitted > device.committed.load(Ordering::Acquire) { return 0; }
    match device.wait_for_timeline(submitted, u64::MAX) {
        Ok(ready) => ready as At1VkBool,
        Err(error) => {
            driver_error(device, error);
            0
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn record_admission(value: u64, userdata: *mut c_void) {
        (&mut *userdata.cast::<Vec<u64>>()).push(value);
    }

    #[test]
    fn invalid_submission_notifies_the_waiter_once() {
        let mut calls = Vec::<u64>::new();
        let userdata = (&mut calls as *mut Vec<u64>).cast();
        unsafe {
            assert_eq!(at1VkSubmitWithAdmission(ptr::null_mut(), 1, ptr::null(),
                Some(record_admission), userdata), 0);
        }
        assert_eq!(calls, [0]);
    }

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
    fn stalled_upload_finish_leaves_prior_receipts_and_the_shared_native_queue_available() {
        use std::{cell::Cell, sync::mpsc, time::Duration};

        type Gate = (vk::PFN_vkEndCommandBuffer, mpsc::Sender<()>, mpsc::Receiver<()>);
        thread_local! { static GATE: Cell<Option<Gate>> = const { Cell::new(None) }; }
        unsafe extern "system" fn gated_end(command: vk::CommandBuffer) -> vk::Result {
            let Some((driver, entered, resume)) = GATE.take() else {
                return vk::Result::ERROR_INITIALIZATION_FAILED;
            };
            let _ = entered.send(());
            let _ = resume.recv_timeout(Duration::from_secs(10));
            driver(command)
        }

        unsafe {
            let context = at1VkCreateInstance(ptr::null());
            let handle = at1VkCreateDevice(context, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let buffer = resources::create_buffer_named(device.clone(), 4, At1VkBufferUsage_CopyDst,
                At1VkMemory_Readback, "upload finish readback").unwrap();
            let write = |byte| transfer::record_buffer_upload(&mut device.uploads.lock(),
                &device, &buffer, 0, &[byte; 4]).unwrap();
            let read = || {
                buffer.invalidate(0, 4).unwrap();
                *buffer.mapped_ptr().unwrap().as_ptr().cast::<[u8; 4]>()
            };
            write(17);
            let first = submit(&device, &[]);
            assert_ne!(first, 0);
            write(34);
            // Interpose only the active upload recorder's dispatch table.
            let driver = {
                let mut staged = device.uploads.lock();
                let raw = Arc::make_mut(&mut staged.pending.as_mut().unwrap().raw);
                let mut core = raw.fp_v1_0().clone();
                let driver = core.end_command_buffer;
                core.end_command_buffer = gated_end;
                *raw = ash::Device::from_parts_1_3(raw.handle(), core, raw.fp_v1_1().clone(),
                    raw.fp_v1_2().clone(), raw.fp_v1_3().clone(), raw.fp_v1_4().clone());
                driver
            };
            let (entered, waiting) = mpsc::channel();
            let (release, resume) = mpsc::channel();
            let writer = device.clone();
            let worker = std::thread::spawn(move || {
                GATE.set(Some((driver, entered, resume)));
                submit(&writer, &[])
            });
            waiting.recv_timeout(Duration::from_secs(5)).unwrap();
            assert!(poll(&device, true, Some(first)));
            assert_eq!(read(), [17; 4]);
            // A single-queue adapter uses this same handle for WSI. Issue and
            // wait for independent native work while the CPU upload is stopped.
            let fence = device.raw.create_fence(&vk::FenceCreateInfo::default(), None).unwrap();
            device.raw.queue_submit2(*device.present_queue.lock(), &[], fence).unwrap();
            device.raw.wait_for_fences(&[fence], true, u64::MAX).unwrap();
            device.raw.destroy_fence(fence, None);
            release.send(()).expect("unrelated work waited for upload finalization");
            let second = worker.join().unwrap();
            assert_eq!(second, first + 1);
            assert!(poll(&device, true, Some(second)));
            assert_eq!(read(), [34; 4]);
            drop((buffer, device));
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
            let second = submit_with(&device, &[], |_| {}, |queue, info| {
                let wait = [vk::SemaphoreSubmitInfo::default().semaphore(gate).value(1)
                    .stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)];
                device.raw.queue_submit2(queue, &[info.wait_semaphore_infos(&wait)], vk::Fence::null())
            });
            assert_ne!(second, 0);
            // A capture reader needs its own native completion, not the
            // renderer's ledger or the later blocked submission.
            let (sent, received) = std::sync::mpsc::channel();
            let ledger = device.state.lock();
            let reader_device = device.clone();
            let reader = std::thread::spawn(move || {
                let reader_handle = Arc::as_ptr(&reader_device).cast_mut().cast();
                sent.send((
                    at1VkDeviceWaitSubmitted(reader_handle, first),
                    at1VkDeviceWaitSubmitted(reader_handle, 0),
                    at1VkDeviceWaitSubmitted(reader_handle, second + 1),
                )).unwrap();
            });
            let receipt = received.recv_timeout(std::time::Duration::from_secs(2));
            let retired_before_poll = device.completed.load(Ordering::Acquire);
            drop(ledger);
            if receipt.is_err() {
                // Release the blocked native submit even if the contract
                // regresses, so the failing test can cleanly unwind.
                device.raw.signal_semaphore(&vk::SemaphoreSignalInfo::default().semaphore(gate).value(1)).unwrap();
                reader.join().unwrap();
                assert_ne!(at1VkDevicePoll(handle, 1, &second), 0);
                device.raw.destroy_semaphore(gate, None);
                drop(device);
                at1VkDeviceRelease(handle);
                at1VkInstanceRelease(context);
                panic!("receipt-only wait blocked on the ledger or a later submission");
            }
            reader.join().unwrap();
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
            assert_eq!(receipt.unwrap(), (1, 0, 0));
            assert_eq!(retired_before_poll, 0, "receipt-only wait retired the ledger");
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
                let receipt = submit_with(&worker, &[], |index| {
                    assert_eq!(index, 1);
                    assert!(worker.uploads.try_lock().is_some());
                    assert!(worker.state.try_lock().is_some());
                    entered.send(index).unwrap();
                }, |graphics, info| {
                    // An ordinary image allocation and upload must finish
                    // while the driver is blocked on this submission.
                    staging.recv_timeout(limit).unwrap();
                    worker.raw.queue_submit2(graphics, &[info], vk::Fence::null())?;
                    // The GPU can signal before submit publishes its command
                    // ownership. Even a witnessed native completion must not
                    // release that unpublished receipt through the host API.
                    assert!(worker.wait_for_timeline(1, u64::MAX)?);
                    signalled.send(()).unwrap();
                    committing.recv_timeout(limit).unwrap();
                    Ok(())
                });
                published.send(receipt).unwrap();
            });
            assert_eq!(entering.recv_timeout(limit).unwrap(), 1);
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
                assert_eq!(batch.active_pages, 1);
                assert_eq!(device.committed.load(Ordering::Acquire), 0);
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
    fn producer_seals_its_uploads_while_presentation_holds_the_queue() {
        use std::{sync::mpsc, time::Duration};

        unsafe {
            let instance = at1VkCreateInstance(ptr::null());
            assert!(!instance.is_null());
            let handle = at1VkCreateDevice(instance, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let buffer = resources::create_buffer_named(device.clone(), 4, At1VkBufferUsage_CopyDst,
                At1VkMemory_Readback, "sealed packet test").unwrap();
            let write = |byte| transfer::record_buffer_upload(&mut device.uploads.lock(),
                &device, &buffer, 0, &[byte; 4]).unwrap();
            let read = || {
                buffer.invalidate(0, 4).unwrap();
                *buffer.mapped_ptr().unwrap().as_ptr().cast::<[u8; 4]>()
            };
            let limit = Duration::from_secs(5);
            write(11);
            let present = device.graphics_queue.lock();
            let owner = device.clone();
            let destination = buffer.clone();
            let (ready, command) = mpsc::channel();
            let producer = std::thread::spawn(move || {
                let enc = at1VkBeginEncoding(Arc::as_ptr(&owner).cast_mut().cast());
                assert_eq!(at1VkEncoderSealPendingUploads(enc), 1);
                transfer::record_buffer_upload(&mut owner.uploads.lock(), &owner, &destination, 0, &[22; 4]).unwrap();
                assert_eq!(at1VkEncoderSealPendingUploads(enc), 1);
                let command = at1VkEncoderFinish(enc);
                at1VkEncoderRelease(enc);
                assert!(!command.is_null());
                ready.send(command as usize).unwrap();
            });
            let command = command.recv_timeout(limit);
            drop(present);
            producer.join().unwrap();
            let command = command.unwrap();

            // The packet owns its complete prefix even when a future writer
            // holds the staging allocator through this worker's entire submit.
            let uploading = device.uploads.lock();
            let worker = device.clone();
            let (sent, received) = mpsc::channel();
            let issuing = std::thread::spawn(move || {
                let command = command as At1VkCommandBuffer;
                sent.send(submit(&worker, &[command])).unwrap();
                at1VkCommandBufferRelease(command);
            });
            let receipt = received.recv_timeout(limit);
            drop(uploading);
            issuing.join().unwrap();
            assert_eq!(receipt.unwrap(), 1);
            assert!(poll(&device, true, Some(1)));
            assert_eq!(read(), [11; 4]);
            assert_eq!(submit(&device, &[]), 2);
            assert!(poll(&device, true, Some(2)));
            assert_eq!(read(), [22; 4]);

            for (iteration, finish) in [false, true].into_iter().enumerate() {
                let extent = At1VkExtent3D { width: 1, height: 1, depthOrArrayLayers: 1 };
                let texture = at1VkDeviceCreateTexture(handle, &At1VkTextureDescriptor {
                    size: extent, mipLevelCount: 1, format: At1VkTextureFormat_RGBA8Unorm,
                    usage: At1VkTextureUsage_CopyDst | At1VkTextureUsage_CopySrc,
                    ..Default::default()
                });
                assert!(!texture.is_null());
                let region = At1VkTexelCopyTextureInfo { texture, ..Default::default() };
                let layout = At1VkTexelCopyBufferLayout::default();
                let pixels = [31 + iteration as u8; 4];
                assert_eq!(transfer::at1VkUploadTexture(handle, &region, pixels.as_ptr().cast(),
                    pixels.len(), &layout, &extent), 1);
                let enc = at1VkBeginEncoding(handle);
                assert_eq!(at1VkEncoderSealPendingUploads(enc), 1);
                let command = if finish { at1VkEncoderFinish(enc) } else { ptr::null_mut() };
                at1VkEncoderRelease(enc);
                at1VkCommandBufferRelease(command);

                // Releasing the consumer cannot discard the published texture's
                // initial layout or pixels. A later sealed or unsealed reader
                // inherits the writes, without a native submit in Release.
                assert_eq!(device.committed.load(Ordering::Acquire), iteration as u64 + 2);
                assert!(Arc::strong_count(&device.uploads.lock().pages[0].buffer) > 1);
                let reader = at1VkBeginEncoding(handle);
                if finish { assert_eq!(at1VkEncoderSealPendingUploads(reader), 1); }
                transfer::at1VkEncoderCopyTextureToBuffer(reader, &region, &At1VkTexelCopyBufferInfo {
                    buffer: Arc::as_ptr(&buffer).cast_mut().cast(), layout,
                }, &extent);
                let command = at1VkEncoderFinish(reader);
                at1VkEncoderRelease(reader);
                let index = submit(&device, &[command]);
                at1VkCommandBufferRelease(command);
                assert_eq!(index, iteration as u64 + 3);
                assert!(poll(&device, true, Some(index)));
                assert_eq!(read(), pixels);
                assert_eq!(Arc::strong_count(&device.uploads.lock().pages[0].buffer), 1);
                at1VkTextureRelease(texture);
            }
            write(44);
            assert_eq!(device.uploads.lock().pages[0].cursor, 4);
            assert_eq!(submit(&device, &[]), 5);
            assert!(poll(&device, true, Some(5)));
            assert_eq!(read(), [44; 4]);

            // A newer consumer also includes all older uploads. A subsequently
            // submitted older cut cannot replay stale writes over newer values.
            for (i, sealed_first) in [true, false].into_iter().enumerate() {
                write(55);
                let enc = at1VkBeginEncoding(handle);
                assert_eq!(at1VkEncoderSealPendingUploads(enc), 1);
                let sealed = at1VkEncoderFinish(enc);
                at1VkEncoderRelease(enc);
                write(66);
                let enc = at1VkBeginEncoding(handle);
                let live = at1VkEncoderFinish(enc);
                at1VkEncoderRelease(enc);
                let lists = if sealed_first { [sealed, live] } else { [live, sealed] };
                let index = submit(&device, &lists);
                for list in lists { at1VkCommandBufferRelease(list); }
                assert_eq!(index, i as u64 + 6);
                assert!(poll(&device, true, Some(index)));
                assert_eq!(read(), [66; 4]);
            }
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
            device.committed.store(u64::MAX, Ordering::Release);
            let mut admissions = Vec::<u64>::new();
            let userdata = (&mut admissions as *mut Vec<u64>).cast();
            for _ in 0..2 {
                assert_eq!(at1VkSubmitWithAdmission(handle, 0, ptr::null(),
                    Some(record_admission), userdata), 0);
                assert_eq!(callbacks.load(Ordering::Acquire), 1);
            }
            assert_eq!(admissions, [0, 0]);
            device.committed.store(0, Ordering::Release);
            drop(device);
            at1VkDeviceRelease(handle);
            at1VkInstanceRelease(context);
        }
    }
}
