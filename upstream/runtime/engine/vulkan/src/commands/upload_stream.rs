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
    kind: Scope,
}
enum Scope { Recording(At1VkEncoder), Capture }
impl Drop for Active {
    fn drop(&mut self) {
        self.stream.active.store(false, Ordering::Release);
    }
}

thread_local! {
    static ACTIVE: RefCell<Vec<Active>> = const { RefCell::new(Vec::new()) };
}

pub(super) fn with_batch<T>(device: &Arc<Device>, write: impl FnOnce(&mut UploadBatch) -> T) -> T {
    // Release the TLS borrow before invoking allocation and error reporting.
    let stream = ACTIVE.with_borrow(|active| active.last()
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
        if !active.is_empty() || stream.active.swap(true, Ordering::AcqRel) { return 0; }
        // Immutable initializers have independent receipts, unlike a private
        // recording's cumulative mutable writes. Keep those owners separate.
        if stream.batch.lock().append_sealed_pages {
            stream.active.store(false, Ordering::Release);
            return 0;
        }
        active.push(Active { stream, kind: Scope::Recording(handle) });
        1
    })
}

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadStreamLeave(stream: At1VkUploadStream, handle: At1VkEncoder) -> At1VkBool {
    let owner = ACTIVE.with_borrow_mut(|active| {
        let owner = active.last()?;
        let Scope::Recording(encoder) = owner.kind else { return None; };
        if Arc::as_ptr(&owner.stream) != stream.cast()
            || (!handle.is_null() && handle != encoder) { return None; }
        active.pop()
    });
    let Some(owner) = owner else { return 0; };
    if handle.is_null() { return 1; }
    let encoder = ref_handle::<Encoder, _>(handle);
    if encoder.outside_pass().is_none() || owner.stream.device.lost.load(Ordering::Acquire) { return 0; }
    let UploadSource::Sealed { recording, .. } = &mut *encoder.uploads.get() else { return 0; };
    *recording = Some(owner.stream.batch.lock().seal());
    1
}

// The logical C++ resource owns this receipt; native allocations never point
// back to it. Its cut retains initialization resources without an Arc cycle.
struct UploadReceipt {
    cut: UploadCut,
    device: Arc<Device>,
}
reference_api!(UploadReceipt, at1VkUploadReceiptRelease, At1VkUploadReceipt, at1VkUploadReceiptAddRef);

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadStreamBeginCapture(handle: At1VkUploadStream) -> At1VkBool {
    if handle.is_null() { return 0; }
    let stream = clone_handle::<UploadStream, _>(handle);
    if stream.device.lost.load(Ordering::Acquire) { return 0; }
    ACTIVE.with_borrow_mut(|active| {
        if active.last().is_some_and(|parent| !Arc::ptr_eq(&parent.stream.device, &stream.device))
            || stream.active.swap(true, Ordering::AcqRel) { return 0; }
        {
            let mut batch = stream.batch.lock();
            // A dedicated initializer cannot implicitly capture mutable
            // writes left by an ordinary recording on this stream.
            if batch.pending.is_some() || batch.cut.pending() {
                stream.active.store(false, Ordering::Release);
                return 0;
            }
            batch.append_sealed_pages = true;
        }
        active.push(Active { stream, kind: Scope::Capture });
        1
    })
}

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadStreamEndCapture(handle: At1VkUploadStream) -> At1VkUploadReceipt {
    if handle.is_null() { return ptr::null_mut(); }
    let owner = ACTIVE.with_borrow_mut(|active| {
        let owner = active.last()?;
        if !matches!(owner.kind, Scope::Capture) || Arc::as_ptr(&owner.stream) != handle.cast() {
            return None;
        }
        active.pop()
    });
    let Some(owner) = owner else { return ptr::null_mut(); };
    let cut = {
        let mut batch = owner.stream.batch.lock();
        batch.seal();
        // Each resource owns exactly its initialization. A later capture must
        // neither submit it nor retain it after that resource is abandoned.
        // Staging pages still share their unused tails.
        std::mem::take(&mut batch.cut)
    };
    arc_handle(Arc::new(UploadReceipt { cut, device: owner.stream.device.clone() }))
}

#[no_mangle]
pub unsafe extern "C" fn at1VkUploadReceiptPending(handle: At1VkUploadReceipt) -> At1VkBool {
    if handle.is_null() { return 0; }
    ref_handle::<UploadReceipt, _>(handle).cut.pending().into()
}

#[no_mangle]
pub unsafe extern "C" fn at1VkEncoderUseUploadReceipt(
    handle: At1VkEncoder, receipt: At1VkUploadReceipt,
) -> At1VkBool {
    if handle.is_null() || receipt.is_null() { return 0; }
    let encoder = ref_handle::<Encoder, _>(handle);
    let receipt = ref_handle::<UploadReceipt, _>(receipt);
    if !Arc::ptr_eq(&encoder.device, &receipt.device) || encoder.device.lost.load(Ordering::Acquire) { return 0; }
    let Some(state) = encoder.upload_state() else { return 0; };
    if !receipt.cut.pending() { return 1; }
    let key = Arc::as_ptr(receipt.cut.0.as_ref().unwrap()) as usize;
    let native = state.native.as_mut().unwrap();
    if native.upload_receipt_keys.insert(key, ()).is_none() {
        native.upload_receipts.push(receipt.cut.clone());
    }
    1
}

#[cfg(test)]
#[path = "upload_receipt_tests.rs"]
mod receipt_tests;

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use std::time::Duration;

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn promote_buffer_into_image_on_selected_upload_stream() {
        unsafe {
            let handle = test_api::device(ptr::null());
            let device = clone_handle::<Device, _>(handle);
            let extent = At1VkExtent3D { width: 2, height: 2, depthOrArrayLayers: 1 };
            let output = resources::create_buffer_named(device.clone(), 16, At1VkBufferUsage_CopyDst,
                At1VkMemory_Readback, "image promotion output").unwrap();
            let stream = at1VkDeviceCreateUploadStream(handle);

            for scoped in [true, false] {
                let encoder = at1VkBeginEncoding(handle);
                if scoped {
                    assert_eq!(at1VkEncoderSealPendingUploads(encoder), 1);
                    assert_eq!(at1VkUploadStreamEnter(stream, encoder), 1);
                }
                let texture = at1VkDeviceCreateTexture(handle, &At1VkTextureDescriptor {
                    size: extent, mipLevelCount: 1, format: At1VkTextureFormat_RGBA8Unorm,
                    usage: At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst,
                    ..Default::default()
                });
                assert!(!texture.is_null());
                let destination = At1VkTexelCopyTextureInfo { texture, ..Default::default() };
                let layout = At1VkTexelCopyBufferLayout { offset: 4, bytesPerRow: 12, rowsPerImage: 2 };
                let source = resources::create_buffer_named(device.clone(), 24,
                    At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst | At1VkBufferUsage_Storage,
                    At1VkMemory_Upload, "image promotion source").unwrap();
                let words = [0xaaaaaaaau32, 0x00112233, 0x40445566, 0xbbbbbbbb, 0x8099aabb, 0xffccddee]
                    .map(|word| if scoped { word } else { !word });
                let raw = Arc::as_ptr(&source).cast_mut().cast();
                if scoped {
                    ptr::copy_nonoverlapping(words.as_ptr(), source.mapped_ptr().unwrap().as_ptr().cast(), words.len());
                    source.flush(0, 24).unwrap();
                } else {
                    // A preceding transfer, rather than a host write, supplies this source.
                    assert_eq!(transfer::at1VkUploadBuffer(handle, raw, 0, words.as_ptr().cast(), 24), 1);
                }
                let invalid = At1VkTexelCopyBufferLayout { offset: 8, ..layout };
                assert_eq!(transfer::at1VkUploadTextureFromBuffer(handle, &destination, raw, &invalid, &extent), 0);
                assert_eq!(transfer::at1VkUploadTextureFromBuffer(handle, &destination, raw, &layout, &extent), 1);
                let live_source = Arc::downgrade(&source);
                drop(source);
                assert!(live_source.upgrade().is_some());

                if scoped {
                    // Only the selected recorder owns the copy, with no staging allocation.
                    let private = ref_handle::<UploadStream, _>(stream);
                    assert!(private.batch.lock().pages.is_empty());
                    assert!(device.uploads.lock().pending.is_none());
                    assert_eq!(at1VkUploadStreamLeave(stream, encoder), 1);
                }
                transfer::at1VkEncoderCopyTextureToBuffer(encoder, &destination, &At1VkTexelCopyBufferInfo {
                    buffer: Arc::as_ptr(&output).cast_mut().cast(), layout: Default::default(),
                }, &extent);
                at1VkTextureRelease(texture);
                let commands = at1VkEncoderFinish(encoder);
                at1VkEncoderRelease(encoder);
                assert!(!commands.is_null());
                let fence = queue::submit(&device, &[commands]);
                at1VkCommandBufferRelease(commands);
                assert_ne!(fence, 0);
                assert!(queue::poll(&device, true, Some(fence)));
                output.invalidate(0, 16).unwrap();
                assert_eq!(*output.mapped_ptr().unwrap().as_ptr().cast::<[u32; 4]>(),
                    [words[1], words[2], words[4], words[5]]);
                assert!(live_source.upgrade().is_none());
            }

            at1VkUploadStreamRelease(stream);
            drop((output, device));
            at1VkDeviceRelease(handle);
        }
    }

    #[test]
    #[ignore = "requires a Vulkan 1.3+ device"]
    fn recorders_submit_only_their_own_uploads_and_keep_cancelled_initialization() {
        unsafe {
            let handle = test_api::device(ptr::null());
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
        }
    }
}
