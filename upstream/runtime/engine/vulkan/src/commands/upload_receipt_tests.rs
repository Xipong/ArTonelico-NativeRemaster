use super::*;

unsafe fn begin(device: At1VkDevice, deferred: bool) -> At1VkEncoder {
    let encoder = if deferred { at1VkBeginDeferredEncoding(device) } else { at1VkBeginEncoding(device) };
    assert!(!encoder.is_null());
    assert_eq!(at1VkEncoderSealPendingUploads(encoder), 1);
    encoder
}

unsafe fn finish(encoder: At1VkEncoder) -> At1VkCommandBuffer {
    let commands = at1VkEncoderFinish(encoder);
    at1VkEncoderRelease(encoder);
    assert!(!commands.is_null());
    commands
}

unsafe fn submit(device: &Arc<Device>, commands: &[At1VkCommandBuffer]) {
    let index = queue::submit(device, commands);
    assert_ne!(index, 0);
    for &command in commands { at1VkCommandBufferRelease(command); }
    assert!(queue::poll(device, true, Some(index)));
}

unsafe fn buffer(device: &Arc<Device>, words: u64, memory: At1VkMemory) -> Arc<Buffer> {
    resources::create_buffer_named(device.clone(), words * 4,
        At1VkBufferUsage_CopyDst | At1VkBufferUsage_CopySrc, memory, "immutable receipt test").unwrap()
}

fn raw(buffer: &Arc<Buffer>) -> At1VkBuffer { Arc::as_ptr(buffer).cast_mut().cast() }

unsafe fn write(device: At1VkDevice, buffer: &Arc<Buffer>, offset: u64, word: u32) {
    assert_eq!(transfer::at1VkUploadBuffer(device, raw(buffer), offset, (&word as *const u32).cast(), 4), 1);
}

unsafe fn image(device: At1VkDevice, usage: At1VkTextureUsage) -> At1VkTexture {
    let texture = at1VkDeviceCreateTexture(device, &At1VkTextureDescriptor {
        size: At1VkExtent3D { width: 1, height: 1, depthOrArrayLayers: 1 },
        mipLevelCount: 1, format: At1VkTextureFormat_RGBA8Unorm,
        usage: At1VkTextureUsage_CopyDst | At1VkTextureUsage_CopySrc | usage,
        ..Default::default()
    });
    assert!(!texture.is_null());
    texture
}

unsafe fn paint(device: At1VkDevice, texture: At1VkTexture, word: u32) {
    assert_eq!(transfer::at1VkUploadTexture(device,
        &At1VkTexelCopyTextureInfo { texture, ..Default::default() }, (&word as *const u32).cast(), 4,
        &Default::default(), &At1VkExtent3D { width: 1, height: 1, depthOrArrayLayers: 1 }), 1);
}

unsafe fn copy_image(encoder: At1VkEncoder, texture: At1VkTexture, output: &Arc<Buffer>, offset: u64) {
    transfer::at1VkEncoderCopyTextureToBuffer(encoder,
        &At1VkTexelCopyTextureInfo { texture, ..Default::default() },
        &At1VkTexelCopyBufferInfo {
            buffer: raw(output), layout: At1VkTexelCopyBufferLayout { offset, ..Default::default() },
        }, &At1VkExtent3D { width: 1, height: 1, depthOrArrayLayers: 1 });
}

unsafe fn read<const N: usize>(buffer: &Arc<Buffer>) -> [u32; N] {
    buffer.invalidate(0, (N * 4) as u64).unwrap();
    *buffer.mapped_ptr().unwrap().as_ptr().cast::<[u32; N]>()
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn independent_receipts_neither_submit_nor_retain_abandoned_initializations() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let device = clone_handle::<Device, _>(handle);
        let initializer = at1VkDeviceCreateUploadStream(handle);
        let first = image(handle, At1VkTextureUsage_TextureBinding);
        let second = image(handle, At1VkTextureUsage_TextureBinding);
        paint(handle, first, 0x11111111);
        paint(handle, second, 0x22222222);
        submit(&device, &[]);

        assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
        paint(handle, first, 0x33333333);
        let abandoned = buffer(&device, 1, At1VkMemory_Device);
        write(handle, &abandoned, 0, 0x44444444);
        let live_abandoned = Arc::downgrade(&abandoned);
        drop(abandoned);
        let unused = at1VkUploadStreamEndCapture(initializer);
        assert!(!unused.is_null());

        assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
        paint(handle, second, 0x55555555);
        let selected = at1VkUploadStreamEndCapture(initializer);
        assert!(!selected.is_null());
        let output = buffer(&device, 2, At1VkMemory_Readback);
        let reader = begin(handle, true);
        assert_eq!(at1VkUploadStreamEnter(initializer, reader), 0);
        assert_eq!(at1VkEncoderUseUploadReceipt(reader, selected), 1);
        copy_image(reader, first, &output, 0);
        copy_image(reader, second, &output, 4);
        submit(&device, &[finish(reader)]);
        assert_eq!(read::<2>(&output), [0x11111111, 0x55555555]);
        assert_eq!(at1VkUploadReceiptPending(unused), 1);
        assert_eq!(at1VkUploadReceiptPending(selected), 0);
        assert!(live_abandoned.upgrade().is_some());
        at1VkUploadReceiptRelease(unused);
        // Neither the live initializer nor a later receipt owns the abandoned
        // resource. Its unsubmitted packet disappears with its sole receipt.
        assert!(live_abandoned.upgrade().is_none());
        at1VkUploadReceiptRelease(selected);

        // Converting a stream with abandoned mutable writes must not silently
        // adopt those writes into an immutable resource's dependency.
        let private = at1VkDeviceCreateUploadStream(handle);
        let cancelled = begin(handle, false);
        assert_eq!(at1VkUploadStreamEnter(private, cancelled), 1);
        paint(handle, first, 0x66666666);
        assert_eq!(at1VkUploadStreamLeave(private, ptr::null_mut()), 1);
        assert_eq!(at1VkUploadStreamBeginCapture(private), 0);
        at1VkEncoderRelease(cancelled);
        let reader = begin(handle, false);
        copy_image(reader, first, &output, 0);
        submit(&device, &[finish(reader)]);
        assert_eq!(read::<1>(&output), [0x11111111]);

        at1VkUploadStreamRelease(private);
        at1VkUploadStreamRelease(initializer);
        at1VkTextureRelease(first);
        at1VkTextureRelease(second);
        drop((output, device));
        at1VkDeviceRelease(handle);
    }
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn immutable_receipts_survive_cancelled_consumers_and_cross_stream_readers() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let device = clone_handle::<Device, _>(handle);
        for deferred in [false, true] {
            for private_origin in [false, true] {
                for fresh in [false, true] {
                    let output = buffer(&device, 2, At1VkMemory_Readback);
                    let private = at1VkDeviceCreateUploadStream(handle);
                    let initializer = at1VkDeviceCreateUploadStream(handle);
                    let mut texture = ptr::null_mut();
                    if !fresh {
                        texture = image(handle, At1VkTextureUsage_TextureBinding);
                        paint(handle, texture, 0x11223344);
                        submit(&device, &[]);
                        let reused = at1VkTakeRetiredSampledTexture(&mut texture,
                            At1VkTextureFormat_RGBA8Unorm, 1, 1, 1);
                        assert!(!reused.is_null() && texture.is_null());
                        texture = reused;
                    }
                    let cancelled = begin(handle, deferred);
                    if private_origin { assert_eq!(at1VkUploadStreamEnter(private, cancelled), 1); }
                    assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
                    if fresh { texture = image(handle, At1VkTextureUsage_TextureBinding); }
                    let data = buffer(&device, 1, At1VkMemory_Device);
                    paint(handle, texture, 0x55667788);
                    write(handle, &data, 0, 0xaabbccdd);
                    let receipt = at1VkUploadStreamEndCapture(initializer);
                    assert!(!receipt.is_null());
                    assert_eq!(at1VkUploadReceiptPending(receipt), 1);
                    assert_eq!(at1VkEncoderUseUploadReceipt(cancelled, receipt), 1);
                    // The initializer's public lifetime is independent of its
                    // published receipt and the selected consumer's lifetime.
                    at1VkUploadStreamRelease(initializer);
                    if private_origin {
                        assert_eq!(at1VkUploadStreamLeave(private,
                            if deferred { cancelled } else { ptr::null_mut() }), 1);
                    }
                    if deferred { at1VkCommandBufferRelease(finish(cancelled)); }
                    else { at1VkEncoderRelease(cancelled); }
                    assert_eq!(at1VkUploadReceiptPending(receipt), 1);

                    let reader = begin(handle, deferred);
                    if !private_origin { assert_eq!(at1VkUploadStreamEnter(private, reader), 1); }
                    at1VkUploadReceiptAddRef(receipt);
                    assert_eq!(at1VkEncoderUseUploadReceipt(reader, receipt), 1);
                    assert_eq!(at1VkEncoderUseUploadReceipt(reader, receipt), 1);
                    at1VkUploadReceiptRelease(receipt);
                    assert_eq!(ref_handle::<Encoder, _>(reader).state_mut().native.as_ref().unwrap()
                        .upload_receipts.len(), 1);
                    copy_image(reader, texture, &output, 0);
                    transfer::at1VkEncoderCopyBufferToBuffer(reader, raw(&data), 0, raw(&output), 4, 4);
                    if !private_origin { assert_eq!(at1VkUploadStreamLeave(private, reader), 1); }
                    let commands = finish(reader);
                    let live_data = Arc::downgrade(&data);
                    let image_owner = clone_handle::<Texture, _>(texture);
                    let live_image = Arc::downgrade(&image_owner);
                    drop(image_owner);
                    drop(data);
                    at1VkTextureRelease(texture);
                    assert!(live_data.upgrade().is_some() && live_image.upgrade().is_some());
                    submit(&device, &[commands]);
                    assert_eq!(at1VkUploadReceiptPending(receipt), 0);
                    assert_eq!(read::<2>(&output), [0x55667788, 0xaabbccdd]);
                    assert!(live_data.upgrade().is_none() && live_image.upgrade().is_none());
                    at1VkUploadReceiptRelease(receipt);
                    at1VkUploadStreamRelease(private);
                }
            }
        }
        drop(device);
        at1VkDeviceRelease(handle);
    }
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn immutable_receipts_precede_private_copies_and_never_replay_after_reverse_submission() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let device = clone_handle::<Device, _>(handle);
        for deferred in [false, true] {
            for reverse in [false, true] {
                let private = at1VkDeviceCreateUploadStream(handle);
                let initializer = at1VkDeviceCreateUploadStream(handle);
                let output = buffer(&device, 2, At1VkMemory_Readback);
                let first = begin(handle, deferred);
                assert_eq!(at1VkUploadStreamEnter(private, first), 1);
                assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
                let texture = image(handle, At1VkTextureUsage_TextureBinding);
                let data = buffer(&device, 1, At1VkMemory_Device);
                paint(handle, texture, 0x11112222);
                write(handle, &data, 0, 0x33334444);
                let receipt = at1VkUploadStreamEndCapture(initializer);
                assert!(!receipt.is_null());
                assert_eq!(at1VkEncoderUseUploadReceipt(first, receipt), 1);
                // This ordinary private write consumes BOTH the initialized
                // device buffer and the initialized image layout. Receipt
                // commands must precede the restored private upload stream.
                assert_eq!(transfer::at1VkUploadTextureFromBuffer(handle,
                    &At1VkTexelCopyTextureInfo { texture, ..Default::default() }, raw(&data),
                    &Default::default(), &At1VkExtent3D { width: 1, height: 1, depthOrArrayLayers: 1 }), 1);
                assert!(device.uploads.lock().pending.is_none());
                assert!(ref_handle::<UploadStream, _>(private).batch.lock().pending.is_some());
                copy_image(first, texture, &output, 0);
                assert_eq!(at1VkUploadStreamLeave(private, first), 1);
                let first = finish(first);

                let second = begin(handle, deferred);
                assert_eq!(at1VkEncoderUseUploadReceipt(second, receipt), 1);
                copy_image(second, texture, &output, 4);
                let second = finish(second);
                if reverse {
                    submit(&device, &[second]);
                    assert_eq!(read::<2>(&output)[1], 0x11112222);
                    assert_eq!(at1VkUploadReceiptPending(receipt), 0);
                    submit(&device, &[first]);
                } else {
                    submit(&device, &[first]);
                    assert_eq!(at1VkUploadReceiptPending(receipt), 0);
                    submit(&device, &[second]);
                    assert_eq!(read::<2>(&output)[1], 0x33334444);
                }
                assert_eq!(read::<2>(&output)[0], 0x33334444);
                paint(handle, texture, 0x55556666);
                submit(&device, &[]);
                let last = begin(handle, deferred);
                assert_eq!(at1VkEncoderUseUploadReceipt(last, receipt), 1);
                assert!(ref_handle::<Encoder, _>(last).state_mut().native.as_ref().unwrap().upload_receipts.is_empty());
                copy_image(last, texture, &output, 0);
                submit(&device, &[finish(last)]);
                assert_eq!(read::<2>(&output)[0], 0x55556666);
                at1VkUploadReceiptRelease(receipt);
                at1VkTextureRelease(texture);
                at1VkUploadStreamRelease(initializer);
                at1VkUploadStreamRelease(private);
            }
        }
        drop(device);
        at1VkDeviceRelease(handle);
    }
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn immutable_captures_nest_validate_and_share_staging_across_live_receipts() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let device = clone_handle::<Device, _>(handle);
        let foreign_handle = test_api::device(ptr::null());
        let foreign = at1VkDeviceCreateUploadStream(foreign_handle);
        let foreign_encoder = begin(foreign_handle, false);
        let private = at1VkDeviceCreateUploadStream(handle);
        let initializer = at1VkDeviceCreateUploadStream(handle);
        let nested = at1VkDeviceCreateUploadStream(handle);
        let target = image(handle, At1VkTextureUsage_ColorAttachment);
        let output = buffer(&device, 17, At1VkMemory_Readback);
        let data = buffer(&device, 17, At1VkMemory_Device);
        let encoder = begin(handle, true);
        assert_eq!(at1VkUploadStreamEnter(private, encoder), 1);
        let mut receipts = Vec::new();
        for index in 0..16u64 {
            assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
            if index == 0 {
                assert_eq!(at1VkUploadStreamBeginCapture(initializer), 0);
                assert_eq!(at1VkUploadStreamBeginCapture(foreign), 0);
                assert_eq!(at1VkUploadStreamLeave(initializer, ptr::null_mut()), 0);
                assert_eq!(at1VkUploadStreamLeave(private, encoder), 0);
                assert!(at1VkUploadStreamEndCapture(private).is_null());
                assert_eq!(at1VkUploadStreamBeginCapture(nested), 1);
                assert!(at1VkUploadStreamEndCapture(initializer).is_null());
                let empty = at1VkUploadStreamEndCapture(nested);
                assert!(!empty.is_null());
                assert_eq!(at1VkUploadReceiptPending(empty), 0);
                at1VkUploadReceiptRelease(empty);
            }
            write(handle, &data, index * 4, 100 + index as u32);
            let receipt = at1VkUploadStreamEndCapture(initializer);
            assert!(!receipt.is_null());
            assert_eq!(at1VkUploadReceiptPending(receipt), 1);
            assert_eq!(at1VkEncoderUseUploadReceipt(foreign_encoder, receipt), 0);
            receipts.push(receipt);
        }
        assert!(at1VkUploadStreamEndCapture(initializer).is_null());
        {
            let batch = ref_handle::<UploadStream, _>(initializer).batch.lock();
            assert_eq!(batch.pages.len(), 1, "sealed cuts must share unused staging tails");
            let atom = device.adapter.properties.limits.non_coherent_atom_size.max(4);
            assert_eq!(batch.pages[0].cursor, atom * 15 + 4);
        }
        // Verify restored parent selection separately from immutable fills.
        write(handle, &data, 16 * 4, 999);
        let attachment = At1VkRenderPassColorAttachment {
            view: target, loadOp: At1VkLoadOp_Clear, storeOp: At1VkStoreOp_Store,
            ..Default::default()
        };
        let pass = render::at1VkEncoderBeginRenderPass(encoder, &At1VkRenderPassDescriptor {
            colorAttachmentCount: 1, colorAttachments: &attachment, ..Default::default()
        });
        assert!(!pass.is_null());
        for &receipt in receipts.iter().rev() {
            assert_eq!(at1VkEncoderUseUploadReceipt(encoder, receipt), 1);
        }
        render::at1VkRenderPassEnd(pass);
        transfer::at1VkEncoderCopyBufferToBuffer(encoder, raw(&data), 0, raw(&output), 0, 17 * 4);
        assert_eq!(at1VkUploadStreamLeave(private, encoder), 1);
        submit(&device, &[finish(encoder)]);
        let mut expected = [0; 17];
        for (index, word) in expected[..16].iter_mut().enumerate() { *word = 100 + index as u32; }
        expected[16] = 999;
        assert_eq!(read::<17>(&output), expected);
        for receipt in receipts {
            assert_eq!(at1VkUploadReceiptPending(receipt), 0);
            at1VkUploadReceiptRelease(receipt);
        }
        // Once all submissions retire, the same page can restart at offset 0.
        assert_eq!(at1VkUploadStreamBeginCapture(initializer), 1);
        write(handle, &data, 0, 777);
        let last = at1VkUploadStreamEndCapture(initializer);
        assert_eq!(ref_handle::<UploadStream, _>(initializer).batch.lock().pages[0].cursor, 4);
        let reader = begin(handle, false);
        assert_eq!(at1VkEncoderUseUploadReceipt(reader, last), 1);
        transfer::at1VkEncoderCopyBufferToBuffer(reader, raw(&data), 0, raw(&output), 0, 4);
        submit(&device, &[finish(reader)]);
        assert_eq!(read::<1>(&output), [777]);
        at1VkUploadReceiptRelease(last);
        at1VkEncoderRelease(foreign_encoder);
        at1VkTextureRelease(target);
        for stream in [foreign, nested, initializer, private] { at1VkUploadStreamRelease(stream); }
        at1VkDeviceRelease(foreign_handle);
        drop((data, output, device));
        at1VkDeviceRelease(handle);
    }
}
