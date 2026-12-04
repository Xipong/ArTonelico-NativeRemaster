use super::*;

fn fail_submission(
    device: &Device,
    queue: parking_lot::MutexGuard<'_, QueueState>,
    message: &str,
) -> u64 {
    // Keep speculative resource states inaccessible before another thread
    // obtains the queue, then permit caller-controlled loss handling to reenter.
    let notify = device.mark_lost();
    drop(queue);
    if notify {
        device.notify_lost(message);
    }
    0
}

pub(super) unsafe fn submit(
    device: &Arc<Device>,
    handles: &[At1HalCommandBuffer],
    mapping: Option<(Recorded, PendingMap)>,
) -> u64 {
    let mut queue = device.state.lock();
    if device.lost.load(Ordering::Acquire) {
        return 0;
    }
    let mut surfaces = Vec::<Arc<Texture>>::new();
    let mut seen = HashSet::new();
    // Rejected submissions leave command lists and queued writes untouched.
    // In particular, a list refused while a CPU map owns its buffer must be
    // retryable after unmap. The queue lock also serializes WSI retirement.
    let preflight = (|| -> Result<(), &'static str> {
        let mut resources = |native: &PooledEncoder| -> Result<(), &'static str> {
            for use_ in native.buffers.values() {
                if use_.buffer.is_cpu_owned()
                    && mapping
                        .as_ref()
                        .is_none_or(|(_, m)| !Arc::ptr_eq(&m.buffer, &use_.buffer))
                {
                    return Err("Submission uses a CPU-mapped buffer");
                }
            }
            for use_ in native.textures.values() {
                if let Some(frame) = use_.texture.surface_frame() {
                    if frame.retired.load(Ordering::Acquire) || frame.submitted() != 0 {
                        return Err("Swapchain acquisition already retired or submitted");
                    }
                    if !surfaces.iter().any(|old| Arc::ptr_eq(old, &use_.texture)) {
                        surfaces.push(use_.texture.clone());
                    }
                }
            }
            Ok(())
        };
        for &handle in handles {
            if handle.is_null() || !seen.insert(handle as usize) {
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
        if let Some(pending) = &queue.pending {
            resources(pending.native.as_ref().unwrap())?;
        }
        if let Some((record, _)) = &mapping {
            resources(record.native.as_ref().unwrap())?;
        }
        Ok(())
    })();
    if let Err(message) = preflight {
        drop(queue);
        fail(device, message);
        return 0;
    }
    let mut lists = Vec::with_capacity(handles.len() + 2);
    if let Some(pending) = queue.pending.take() {
        match pending.finish() {
            Ok(recorded) => lists.push(recorded),
            Err(error) => {
                if error == vk::Result::ERROR_DEVICE_LOST {
                    return fail_submission(
                        device,
                        queue,
                        "Vulkan device lost while finishing uploads",
                    );
                }
                drop(queue);
                driver_error(device, error);
                return 0;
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
    let map = match mapping {
        Some((record, pending)) => {
            lists.push(record);
            Some(pending)
        }
        None => None,
    };
    let index = match queue.last.checked_add(1) {
        Some(index) => index,
        None => {
            return fail_submission(device, queue, "Timeline submission index exhausted");
        }
    };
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
                    queue,
                    &format!("Cannot encode final transitions: {error}"),
                );
            }
        }
    } else {
        None
    };
    let mut start = None;
    if let Some((pool, query)) = timing_pair {
        match new_state(device) {
            Ok(state) => {
                device
                    .raw
                    .cmd_reset_query_pool(state.command(), pool, query, 2);
                device.raw.cmd_write_timestamp2(
                    state.command(),
                    vk::PipelineStageFlags2::TOP_OF_PIPE,
                    pool,
                    query,
                );
                match state.finish() {
                    Ok(record) => start = Some(record),
                    Err(error) => {
                        return fail_submission(
                            device,
                            queue,
                            &format!("Cannot finish submitted batch: {error}"),
                        );
                    }
                }
                device.raw.cmd_write_timestamp2(
                    tail.as_ref().unwrap().command(),
                    vk::PipelineStageFlags2::BOTTOM_OF_PIPE,
                    pool,
                    query + 1,
                );
            }
            Err(error) => {
                return fail_submission(
                    device,
                    queue,
                    &format!("Cannot finish submitted batch: {error}"),
                );
            }
        }
    }
    let tail = match tail.take() {
        Some(state) => match state.finish() {
            Ok(record) => Some(record),
            Err(error) => {
                return fail_submission(
                    device,
                    queue,
                    &format!("Cannot finish submitted batch: {error}"),
                );
            }
        },
        None => None,
    };
    let mut command_infos = Vec::with_capacity(lists.len() + 2);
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
    let mut waits = Vec::with_capacity(surfaces.len());
    let mut signals = Vec::with_capacity(surfaces.len() + 1);
    for texture in &surfaces {
        let frame = texture.surface_frame().unwrap();
        if let Some(semaphore) = frame.acquire_wait() {
            let mut first_stages = vk::PipelineStageFlags2::COLOR_ATTACHMENT_OUTPUT
                | vk::PipelineStageFlags2::ALL_TRANSFER;
            for record in &lists {
                for use_ in record.native.as_ref().unwrap().textures.values() {
                    if Arc::ptr_eq(&use_.texture, texture) {
                        first_stages |= use_.first_stage;
                    }
                }
            }
            waits.push(
                vk::SemaphoreSubmitInfo::default()
                    .semaphore(semaphore)
                    .stage_mask(first_stages),
            );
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
    let result = device
        .raw
        .queue_submit2(device.queue, &[submission], vk::Fence::null());
    trace_vulkan(format_args!("end vkQueueSubmit2 index={index} result={result:?}"));
    if let Err(error) = result {
        for texture in &surfaces {
            texture.surface_frame().unwrap().mark_submission_failed();
        }
        let notify = device.mark_lost();
        if device
            .raw
            .device_wait_idle()
            .is_err_and(|e| e != vk::Result::ERROR_DEVICE_LOST)
        {
            std::mem::forget(lists);
            std::mem::forget(tail);
            std::mem::forget(start);
            std::mem::forget(device.clone());
        }
        drop(queue);
        if notify {
            device.notify_lost(&format!("vkQueueSubmit2 failed: {error}"));
        }
        return 0;
    }
    queue.last = index;
    for texture in &surfaces {
        texture.surface_frame().unwrap().mark_submitted(index);
    }
    for page in &mut queue.uploads {
        if page.retire == 0 && page.cursor > 0 {
            page.retire = index;
        }
    }
    if let Some(record) = start {
        lists.push(record);
    }
    queue.inflight.push_back(Submission { index, lists, tail });
    if let Some(mut map) = map {
        map.index = index;
        queue.maps.push_back(map);
    }
    if timing_pair.is_some() {
        queue.timing.as_mut().unwrap().record(index);
    }
    index
}
#[no_mangle]
pub unsafe extern "C" fn at1HalSubmit(
    q: At1HalDevice,
    count: usize,
    commands: *const At1HalCommandBuffer,
) -> At1HalSubmissionIndex {
    if q.is_null() || (count != 0 && commands.is_null()) {
        return 0;
    }
    let device = clone_handle::<Device, _>(q);
    submit(&device, slice(commands, count), None)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueGetTimestampPeriod(q: At1HalDevice) -> f32 {
    ref_handle::<Device, _>(q)
        .adapter
        .properties
        .limits
        .timestamp_period
}
#[no_mangle]
pub unsafe extern "C" fn at1HalQueueOnSubmittedWorkDone(
    q: At1HalDevice,
    info: At1HalQueueWorkDoneCallbackInfo,
) {
    let device = clone_handle::<Device, _>(q);
    if device.state.lock().pending.is_some() {
        submit(&device, &[], None);
    }
    let mut queue = device.state.lock();
    let index = queue.last;
    queue.callbacks.push_back(DoneCallback { index, info });
    drop(queue);
    poll(&device, false, None);
}
pub(crate) unsafe fn poll(device: &Device, wait: bool, target: Option<u64>) -> bool {
    let target = {
        let queue = device.state.lock();
        target.unwrap_or(queue.last).min(queue.last)
    };
    if wait {
        let semaphores = [device.timeline];
        let values = [target];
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
    queue.completed = queue.completed.max(value);
    let completed = queue.completed;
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
    let mut maps = Vec::new();
    while queue.maps.front().is_some_and(|s| s.index <= completed) {
        maps.push(queue.maps.pop_front().unwrap());
    }
    let empty = queue.completed >= queue.last;
    drop(queue);
    drop(retired);
    for pending in maps {
        let success = mapping::complete_map(&pending);
        if let Some(callback) = pending.info.callback {
            callback(
                if success {
                    At1HalMapAsyncStatus_Success
                } else {
                    At1HalMapAsyncStatus_Error
                },
                message_view(if success {
                    ""
                } else {
                    "Mapping cancelled or unavailable"
                }),
                pending.info.userdata1,
            );
        }
    }
    for done in callbacks {
        if let Some(callback) = done.info.callback {
            callback(
                At1HalQueueWorkDoneStatus_Success,
                message_view(""),
                done.info.userdata1,
            );
        }
    }
    empty
}
unsafe fn cancel_lost(device: &Device) {
    let (callbacks, maps, submissions, pending, uploads) = {
        let mut queue = device.state.lock();
        (
            std::mem::take(&mut queue.callbacks),
            std::mem::take(&mut queue.maps),
            std::mem::take(&mut queue.inflight),
            queue.pending.take(),
            std::mem::take(&mut queue.uploads),
        )
    };
    drop(submissions);
    drop(pending);
    drop(uploads);
    for map in maps {
        mapping::cancel_map(&map.buffer, map.generation);
        if let Some(callback) = map.info.callback {
            callback(
                At1HalMapAsyncStatus_Error,
                message_view("Vulkan device lost"),
                map.info.userdata1,
            );
        }
    }
    for done in callbacks {
        if let Some(callback) = done.info.callback {
            callback(
                At1HalQueueWorkDoneStatus_Error,
                message_view("Vulkan device lost"),
                done.info.userdata1,
            );
        }
    }
}
pub(crate) fn wait_idle(device: &Device) -> bool {
    unsafe {
        let result = {
            let _queue = device.state.lock();
            device.raw.queue_wait_idle(device.queue)
        };
        match result {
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
    if device.state.lock().pending.is_some() {
        submit(device, &[], None);
    }
    if wait_idle(device) {
        device.state.lock().uploads.clear();
    }
}
pub(crate) unsafe fn finish_timing(device: &Device) {
    let mut queue = device.state.lock();
    if let Some(timing) = queue.timing.as_mut() {
        timing.report(device);
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDevicePoll(
    h: At1HalDevice,
    wait: At1HalBool,
    index: *const At1HalSubmissionIndex,
) -> At1HalBool {
    poll(
        ref_handle::<Device, _>(h),
        wait != 0,
        index.as_ref().copied(),
    ) as At1HalBool
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceGetCompletedSubmissionIndex(
    h: At1HalDevice,
) -> At1HalSubmissionIndex {
    ref_handle::<Device, _>(h).state.lock().completed
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn lost_callback(
        handle: At1HalDevice,
        _: At1HalStringView,
        userdata: *mut c_void,
    ) {
        let device = ref_handle::<Device, _>(handle);
        assert!(device.lost.load(Ordering::Acquire));
        assert_eq!(at1HalDeviceGetCompletedSubmissionIndex(handle), 0);
        (&*userdata.cast::<std::sync::atomic::AtomicUsize>()).fetch_add(1, Ordering::Relaxed);
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn terminal_submit_loss_callback_reenters_completion() {
        unsafe {
            let callbacks = std::sync::atomic::AtomicUsize::new(0);
            let context = at1HalCreateInstance(ptr::null());
            assert!(!context.is_null());
            let handle = at1HalCreateDevice(
                context,
                &At1HalDeviceDescriptor {
                    deviceLostCallbackInfo: At1HalDeviceLostCallbackInfo {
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
            assert_eq!(submit(&device, &[], None), 0);
            assert_eq!(callbacks.load(Ordering::Acquire), 1);
            assert_eq!(submit(&device, &[], None), 0);
            assert_eq!(callbacks.load(Ordering::Acquire), 1);
            device.state.lock().last = 0;
            drop(device);
            at1HalDeviceRelease(handle);
            at1HalInstanceRelease(context);
        }
    }
}
