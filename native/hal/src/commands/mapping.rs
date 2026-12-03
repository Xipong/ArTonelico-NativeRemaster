use super::*;

pub(super) fn cancel_map(buffer: &Buffer, generation: u64) {
    let mut mapping = buffer.mapping.lock();
    if matches!(*mapping,Mapping::Pending(current)if current==generation) {
        *mapping = Mapping::Unmapped;
        buffer.set_cpu_owned(false);
    }
}
pub(super) unsafe fn complete_map(pending: &PendingMap) -> bool {
    let buffer = &pending.buffer;
    let mut mapping = buffer.mapping.lock();
    if !matches!(*mapping,Mapping::Pending(current)if current==pending.generation) {
        return false;
    }
    if buffer.mapped_ptr().is_none() {
        *mapping = Mapping::Unmapped;
        buffer.set_cpu_owned(false);
        return false;
    }
    if pending.mode == At1HalMapMode_Read {
        if let Err(error) = buffer.invalidate(pending.offset, pending.size) {
            *mapping = Mapping::Unmapped;
            buffer.set_cpu_owned(false);
            drop(mapping);
            driver_error(&buffer.device, error);
            return false;
        }
    }
    *mapping = Mapping::Ready {
        range: pending.offset..pending.offset + pending.size,
        mode: pending.mode,
    };
    true
}
pub(crate) unsafe fn cleanup_mapping(buffer: &Buffer) {
    let previous = std::mem::replace(&mut *buffer.mapping.lock(), Mapping::Unmapped);
    if let Mapping::Ready { range, mode } = previous {
        if mode == At1HalMapMode_Write {
            let _ = buffer.flush(range.start, range.end - range.start);
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferMapAsync(
    b: At1HalBuffer,
    mode: At1HalMapMode,
    offset: usize,
    size: usize,
    info: At1HalBufferMapCallbackInfo,
) {
    if b.is_null() {
        if let Some(callback) = info.callback {
            callback(
                At1HalMapAsyncStatus_Error,
                message_view("Missing map buffer"),
                info.userdata1,
            );
        }
        return;
    }
    let buffer = clone_handle::<Buffer, _>(b);
    let device = buffer.device.clone();
    let queue = device.state.lock();
    let mut mapping = buffer.mapping.lock();
    let size = if size == usize::MAX {
        buffer.size.saturating_sub(offset as u64) as usize
    } else {
        size
    };
    let allowed = (mode == At1HalMapMode_Read && buffer.usage & At1HalBufferUsage_MapRead != 0)
        || (mode == At1HalMapMode_Write && buffer.usage & At1HalBufferUsage_MapWrite != 0);
    if !allowed
        || !matches!(*mapping, Mapping::Unmapped)
        || buffer.is_cpu_owned()
        || offset % 8 != 0
        || size % 4 != 0
        || size == 0
        || offset
            .checked_add(size)
            .is_none_or(|end| end as u64 > buffer.size)
    {
        drop(mapping);
        drop(queue);
        if let Some(callback) = info.callback {
            callback(
                At1HalMapAsyncStatus_Error,
                message_view("Invalid map mode, range or ownership"),
                info.userdata1,
            );
        }
        return;
    }
    let generation = buffer.map_generation.fetch_add(1, Ordering::Relaxed);
    *mapping = Mapping::Pending(generation);
    buffer.set_cpu_owned(true);
    drop(mapping);
    drop(queue);
    let recorded = (|| {
        let mut state = new_state(&device)?;
        state.use_buffer(
            &buffer,
            buffer_access(
                vk::PipelineStageFlags2::HOST,
                if mode == At1HalMapMode_Read {
                    vk::AccessFlags2::HOST_READ
                } else {
                    vk::AccessFlags2::HOST_WRITE
                },
            ),
            false,
        );
        state.finish()
    })();
    let record = match recorded {
        Ok(record) => record,
        Err(error) => {
            cancel_map(&buffer, generation);
            driver_error(&device, error);
            if let Some(callback) = info.callback {
                callback(
                    At1HalMapAsyncStatus_Error,
                    message_view("Cannot encode map visibility"),
                    info.userdata1,
                );
            }
            return;
        }
    };
    let pending = PendingMap {
        index: 0,
        generation,
        buffer: buffer.clone(),
        offset: offset as u64,
        size: size as u64,
        mode,
        info,
    };
    if queue::submit(&device, &[], Some((record, pending))) == 0 {
        cancel_map(&buffer, generation);
        if let Some(callback) = info.callback {
            callback(
                At1HalMapAsyncStatus_Error,
                message_view("Cannot submit map visibility"),
                info.userdata1,
            );
        }
    }
}
unsafe fn mapped_range(b: At1HalBuffer, offset: usize, size: usize, writable: bool) -> *mut c_void {
    if b.is_null() {
        return ptr::null_mut();
    }
    let buffer = ref_handle::<Buffer, _>(b);
    let mapping = buffer.mapping.lock();
    let size = if size == usize::MAX {
        buffer.size.saturating_sub(offset as u64) as usize
    } else {
        size
    };
    let permitted = match &*mapping {
        Mapping::Initial(len) => offset.checked_add(size).is_some_and(|end| end <= *len),
        Mapping::Ready { range, mode } => {
            (!writable || *mode == At1HalMapMode_Write)
                && offset as u64 >= range.start
                && offset
                    .checked_add(size)
                    .is_some_and(|end| end as u64 <= range.end)
        }
        _ => false,
    };
    if !permitted {
        return ptr::null_mut();
    }
    buffer
        .mapped_ptr()
        .map_or(ptr::null_mut(), |p| p.as_ptr().add(offset).cast())
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetMappedRange(
    b: At1HalBuffer,
    offset: usize,
    size: usize,
) -> *mut c_void {
    mapped_range(b, offset, size, true)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferGetConstMappedRange(
    b: At1HalBuffer,
    offset: usize,
    size: usize,
) -> *const c_void {
    mapped_range(b, offset, size, false)
}
#[no_mangle]
pub unsafe extern "C" fn at1HalBufferUnmap(b: At1HalBuffer) {
    if b.is_null() {
        return;
    }
    let buffer = clone_handle::<Buffer, _>(b);
    let queue = buffer.device.state.lock();
    let previous = std::mem::replace(&mut *buffer.mapping.lock(), Mapping::Unmapped);
    let write = match previous {
        Mapping::Initial(size) => Some(0..size as u64),
        Mapping::Ready { range, mode } if mode == At1HalMapMode_Write => Some(range),
        _ => None,
    };
    let flush_error = if let Some(range) = write {
        let error = buffer.flush(range.start, range.end - range.start).err();
        *buffer.state.get() = host_write();
        error
    } else {
        None
    };
    buffer.set_cpu_owned(false);
    let notify = flush_error.is_some() && buffer.device.mark_lost();
    drop(queue);
    if let Some(error) = flush_error {
        driver_error(&buffer.device, error);
        if notify {
            buffer.device.notify_lost("Mapped write flush failed");
        }
    }
}
