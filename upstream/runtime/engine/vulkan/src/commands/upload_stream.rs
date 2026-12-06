use super::*;
use std::cell::RefCell;

struct UploadStream {
    batch: Mutex<UploadBatch>,
    active: AtomicBool,
    // Release recorded command pools and staging pages while their device is live.
    device: Arc<Device>,
}

struct Active {
    stream: Arc<UploadStream>,
    encoder: At1VkEncoder,
}
impl Drop for Active {
    fn drop(&mut self) {
        self.stream.active.store(false, Ordering::Release);
    }
}

thread_local! {
    static ACTIVE: RefCell<Option<Active>> = const { RefCell::new(None) };
}

pub(super) fn with_batch<T>(device: &Arc<Device>, write: impl FnOnce(&mut UploadBatch) -> T) -> T {
    // Release the TLS borrow before invoking allocation and error reporting.
    let stream = ACTIVE.with_borrow(|active| active.as_ref()
        .filter(|owner| Arc::ptr_eq(device, &owner.stream.device))
        .map(|owner| owner.stream.clone()));
    if let Some(stream) = stream {
        write(&mut stream.batch.lock())
    } else {
        write(&mut device.uploads.lock())
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateUploadStream(handle: At1VkDevice) -> At1VkUploadStream {
    if handle.is_null() { return ptr::null_mut(); }
    arc_handle(Arc::new(UploadStream {
        device: clone_handle::<Device, _>(handle),
        batch: Mutex::new(UploadBatch::default()),
        active: AtomicBool::new(false),
    }))
}
reference_api!(UploadStream, at1VkUploadStreamRelease, At1VkUploadStream);

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadStreamEnter(stream: At1VkUploadStream, handle: At1VkEncoder) -> At1VkBool {
    if stream.is_null() || handle.is_null() { return 0; }
    let stream = clone_handle::<UploadStream, _>(stream);
    let encoder = ref_handle::<Encoder, _>(handle);
    if !Arc::ptr_eq(&stream.device, &encoder.device) || encoder.outside_pass().is_none()
        || !matches!(&*encoder.uploads.get(), UploadSource::Sealed { recording: None, .. }) {
        return 0;
    }
    ACTIVE.with_borrow_mut(|active| {
        if active.is_some() || stream.active.swap(true, Ordering::AcqRel) { return 0; }
        *active = Some(Active { stream, encoder: handle });
        1
    })
}

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadStreamLeave(stream: At1VkUploadStream, handle: At1VkEncoder) -> At1VkBool {
    let owner = ACTIVE.with_borrow_mut(|active| {
        let owner = active.as_ref()?;
        if Arc::as_ptr(&owner.stream) != stream.cast()
            || (!handle.is_null() && handle != owner.encoder) { return None; }
        active.take()
    });
    let Some(owner) = owner else { return 0; };
    if handle.is_null() { return 1; }
    let encoder = ref_handle::<Encoder, _>(handle);
    if encoder.outside_pass().is_none() || owner.stream.device.lost.load(Ordering::Acquire) { return 0; }
    let UploadSource::Sealed { recording, .. } = &mut *encoder.uploads.get() else { return 0; };
    *recording = Some(owner.stream.batch.lock().seal());
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use std::time::Duration;

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn recorders_submit_only_their_own_uploads_and_keep_cancelled_initialization() {
        unsafe {
            let instance = at1VkCreateInstance(ptr::null());
            let handle = at1VkCreateDevice(instance, ptr::null());
            assert!(!handle.is_null());
            let device = clone_handle::<Device, _>(handle);
            let stream = at1VkDeviceCreateUploadStream(handle);
            let buffer = resources::create_buffer_named(device.clone(), 16,
                At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "recorder upload order").unwrap();
            let raw = Arc::as_ptr(&buffer).cast_mut().cast();
            let write = |device, buffer, offset, words: &[u32]| assert_eq!(
                transfer::at1VkUploadBuffer(device,buffer,offset,words.as_ptr().cast(),std::mem::size_of_val(words)), 1);
            let read = || {
                buffer.invalidate(0,16).unwrap();
                *buffer.mapped_ptr().unwrap().as_ptr().cast::<[u32; 4]>()
            };
            let submit_and_wait = |commands: &[At1VkCommandBuffer]| {
                let index = queue::submit(&device, commands);
                assert_ne!(index,0);
                assert!(queue::poll(&device,true,Some(index)));
                for &command in commands { at1VkCommandBufferRelease(command); }
            };
            let finish = |encoder| {
                let command = at1VkEncoderFinish(encoder);
                at1VkEncoderRelease(encoder);
                assert!(!command.is_null());
                command
            };
            write(handle,raw,0,&[1,0,0,0]);
            let cancelled = at1VkBeginEncoding(handle);
            assert_eq!(at1VkEncoderSealPendingUploads(cancelled),1);
            assert_eq!(at1VkUploadStreamEnter(stream,cancelled),1);
            write(handle,raw,4,&[2]);
            assert_eq!(at1VkUploadStreamLeave(stream,ptr::null_mut()),1);
            at1VkEncoderRelease(cancelled);

            let visual = at1VkBeginEncoding(handle);
            assert_eq!(at1VkEncoderSealPendingUploads(visual),1);
            let (ready, recording) = mpsc::sync_channel(1);
            let (release, resume) = mpsc::channel();
            let handles = [handle as usize, raw as usize, stream as usize, visual as usize];
            let worker = std::thread::spawn(move || {
                let [dev, buf, stream, visual] = handles;
                let (stream,visual) = (stream as At1VkUploadStream, visual as At1VkEncoder);
                assert_eq!(at1VkUploadStreamEnter(stream,visual),1);
                write(dev as At1VkDevice,buf as At1VkBuffer,8,&[3]);
                ready.send(()).unwrap();
                resume.recv_timeout(Duration::from_secs(5)).unwrap();
                assert_eq!(at1VkUploadStreamLeave(stream,visual),1);
                finish(visual) as usize
            });
            recording.recv_timeout(Duration::from_secs(5)).unwrap();
            // FIFO submits while the other recorder still owns its private stream.
            write(handle,raw,12,&[4]);
            submit_and_wait(&[]);
            assert_eq!(read(),[1,0,0,4]);
            release.send(()).unwrap();
            let visual = worker.join().unwrap() as At1VkCommandBuffer;

            // A later FIFO write cannot leak into the sealed visual submission.
            write(handle,raw,12,&[5]);
            at1VkUploadStreamRelease(stream);
            submit_and_wait(&[visual]);
            assert_eq!(read(),[1,2,3,4]);
            submit_and_wait(&[]);
            assert_eq!(read(),[1,2,3,5]);
            // Teardown may cancel a pending packet after its allocating thread
            // and public device handle have already retired. Only the private
            // stream should retain the cancelled upload and its destination.
            let pending = at1VkDeviceCreateUploadStream(handle);
            let abandoned = at1VkBeginDeferredEncoding(handle);
            assert_eq!(at1VkEncoderSealPendingUploads(abandoned),1);
            assert_eq!(at1VkUploadStreamEnter(pending,abandoned),1);
            write(handle,raw,0,&[99]);
            assert_eq!(at1VkUploadStreamLeave(pending,abandoned),1);
            at1VkEncoderRelease(abandoned);
            let live_buffer = Arc::downgrade(&buffer);
            let live_device = Arc::downgrade(&device);
            drop((buffer,device));
            at1VkDeviceRelease(handle);
            assert!(live_buffer.upgrade().is_some());
            at1VkUploadStreamRelease(pending);
            assert!(live_buffer.upgrade().is_none());
            assert!(live_device.upgrade().is_none());
            at1VkInstanceRelease(instance);
        }
    }
}
