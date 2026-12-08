use super::*;
use std::cell::Cell;
use std::sync::mpsc;
use std::time::Duration;

const LIMIT: Duration = Duration::from_secs(10);

thread_local! {
    static FILL: Cell<Option<vk::PFN_vkCmdFillBuffer>> = const { Cell::new(None) };
    static GATE: Cell<Option<(mpsc::Sender<()>, mpsc::Receiver<()>)>> = const { Cell::new(None) };
}

// Replace one driver entry in this test device only. The non-paused lane
// calls the same real Vulkan implementation and reads back its own result.
unsafe extern "system" fn gated_fill(command: vk::CommandBuffer, buffer: vk::Buffer,
    offset: u64, size: u64, value: u32) {
    if let Some((entered, resume)) = GATE.take() {
        let _ = entered.send(());
        // A blocked peer fails the subsequent send even if it recovers after
        // this timeout. Never unwind through the Vulkan ABI.
        let _ = resume.recv_timeout(LIMIT);
    }
    FILL.get().unwrap()(command, buffer, offset, size, value);
}

unsafe fn finish_and_read(device: &Arc<Device>, encoder: At1VkEncoder, buffer: &Buffer) {
    let commands = at1VkEncoderFinish(encoder);
    assert!(!commands.is_null());
    let fence = queue::submit(device, &[commands]);
    assert_ne!(fence, 0);
    assert!(queue::poll(device, true, Some(fence)));
    buffer.invalidate(0, 4).unwrap();
    assert_eq!(*buffer.mapped_ptr().unwrap().as_ptr().cast::<u32>(), 0);
    at1VkCommandBufferRelease(commands);
    at1VkEncoderRelease(encoder);
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn each_recorder_reaches_gpu_readback_while_other_native_recording_is_blocked() {
    unsafe {
        let instance = at1VkCreateInstance(ptr::null());
        let handle = at1VkCreateDevice(instance, ptr::null());
        assert!(!handle.is_null());
        let mut device = Arc::from_raw(handle.cast::<Device>());
        let raw = Arc::make_mut(&mut Arc::get_mut(&mut device).unwrap().raw);
        let mut core = raw.fp_v1_0().clone();
        let driver = core.cmd_fill_buffer;
        core.cmd_fill_buffer = gated_fill;
        *raw = ash::Device::from_parts_1_3(raw.handle(), core, raw.fp_v1_1().clone(),
            raw.fp_v1_2().clone(), raw.fp_v1_3().clone(), raw.fp_v1_4().clone());
        FILL.set(Some(driver));

        let make_buffer = |name| resources::create_buffer_named(device.clone(), 4,
            At1VkBufferUsage_CopyDst, At1VkMemory_Readback, name).unwrap();
        let visual = make_buffer("visual output");
        let fifo = make_buffer("FIFO output");
        for hold_visual in [true, false] {
            for buffer in [&visual, &fifo] {
                let raw = Arc::as_ptr(buffer).cast_mut().cast();
                assert_ne!(transfer::at1VkUploadBuffer(handle, raw, 0, [0x7fu8; 4].as_ptr().cast(), 4), 0);
            }
            let init = queue::submit(&device, &[]);
            assert_ne!(init, 0);
            assert!(queue::poll(&device, true, Some(init)));
            for buffer in [&visual, &fifo] {
                buffer.invalidate(0, 4).unwrap();
                assert_eq!(*buffer.mapped_ptr().unwrap().as_ptr().cast::<u32>(), 0x7f7f7f7f);
            }
            let packet = at1VkBeginDeferredEncoding(handle);
            assert_ne!(at1VkEncoderSealPendingUploads(packet), 0);
            transfer::at1VkEncoderClearBuffer(packet, Arc::as_ptr(&visual).cast_mut().cast(), 0, 4);
            let packet = packet as usize;
            let record = |is_visual| {
                if is_visual {
                    finish_and_read(&device, packet as At1VkEncoder, &visual);
                } else {
                    let immediate = at1VkBeginEncoding(Arc::as_ptr(&device).cast_mut().cast());
                    transfer::at1VkEncoderClearBuffer(immediate, Arc::as_ptr(&fifo).cast_mut().cast(), 0, 4);
                    finish_and_read(&device, immediate, &fifo);
                }
            };
            let (entered, waiting) = mpsc::channel();
            let (release, resume) = mpsc::channel();
            std::thread::scope(|threads| {
                threads.spawn(|| {
                    FILL.set(Some(driver));
                    GATE.set(Some((entered, resume)));
                    record(hold_visual);
                });
                waiting.recv_timeout(LIMIT).unwrap();
                record(!hold_visual);
                release.send(()).expect("peer could not reach the GPU while native recording was held");
            });
        }
        drop((fifo, visual));
        at1VkDeviceRelease(arc_handle(device));
        at1VkInstanceRelease(instance);
    }
}


#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn three_plane_copy_is_one_dependency_and_preserves_every_attachment() {
    unsafe {
        let instance = at1VkCreateInstance(ptr::null());
        let handle = at1VkCreateDevice(instance, ptr::null());
        assert!(!handle.is_null());
        let device = clone_handle::<Device, _>(handle);
        let extent = At1VkExtent3D { width: 2, height: 2, depthOrArrayLayers: 1 };
        let formats = [At1VkTextureFormat_RGBA8Unorm, At1VkTextureFormat_R32Uint,
            At1VkTextureFormat_Depth32Float];
        let make_images = || formats.map(|format| {
            let image = at1VkDeviceCreateTexture(handle, &At1VkTextureDescriptor {
                size: extent, mipLevelCount: 1, format,
                usage: At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst,
                ..Default::default()
            });
            assert!(!image.is_null());
            image
        });
        let source = make_images();
        let target = make_images();
        let regions = |images: [At1VkTexture; 3]| std::array::from_fn::<_, 3, _>(|i|
            At1VkTexelCopyTextureInfo {
                texture: images[i],
                aspect: if i == 2 { At1VkTextureAspect_DepthOnly } else { At1VkTextureAspect_All },
                ..Default::default()
            });
        let src = regions(source);
        let dst = regions(target);
        let words = [
            [0xff112233u32, 0x7f445566, 0x00010203, 0xfeabcdef],
            [0, 0x12345678, u32::MAX, 0x80000000],
            [0.125f32.to_bits(), 0.25f32.to_bits(), 0.5f32.to_bits(), 1.0f32.to_bits()],
        ];
        for (region, data) in src.iter().zip(&words) {
            assert_ne!(transfer::at1VkUploadTexture(handle, region, data.as_ptr().cast(),
                std::mem::size_of_val(data), &At1VkTexelCopyBufferLayout::default(), &extent), 0);
        }
        let init = queue::submit(&device, &[]);
        assert_ne!(init, 0);
        assert!(queue::poll(&device, true, Some(init)));
        let output = resources::create_buffer_named(device.clone(), 48,
            At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "three exact scene planes").unwrap();
        for deferred in [false, true] {
            let enc = if deferred { at1VkBeginDeferredEncoding(handle) } else { at1VkBeginEncoding(handle) };
            assert!(!enc.is_null());
            transfer::at1VkEncoderCopyTextureTriple(enc, src.as_ptr(), dst.as_ptr(), &extent);
            if deferred {
                let state = &*ref_handle::<Encoder, _>(enc).state.get();
                let packet = &state.native.as_ref().unwrap().packet;
                // Copy-only sources already own their read layout. All
                // three destinations acquire their write layouts together.
                assert_eq!(packet.entries.len(), 4);
                assert!(matches!(&packet.entries[0], Entry::Barriers(b, i) if b.is_empty() && i.len() == 3));
                assert!(packet.entries[1..].iter().all(|e| matches!(e, Entry::ImageCopy(_))));
            }
            for (i, region) in dst.iter().enumerate() {
                transfer::at1VkEncoderCopyTextureToBuffer(enc, region, &At1VkTexelCopyBufferInfo {
                    buffer: Arc::as_ptr(&output).cast_mut().cast(),
                    layout: At1VkTexelCopyBufferLayout { offset: (i * 16) as u64, ..Default::default() },
                }, &extent);
            }
            let commands = at1VkEncoderFinish(enc);
            assert!(!commands.is_null());
            let fence = queue::submit(&device, &[commands]);
            assert_ne!(fence, 0);
            assert!(queue::poll(&device, true, Some(fence)));
            output.invalidate(0, 48).unwrap();
            assert_eq!(*output.mapped_ptr().unwrap().as_ptr().cast::<[[u32; 4]; 3]>(), words);
            at1VkCommandBufferRelease(commands);
            at1VkEncoderRelease(enc);
        }
        // A bad third member must reject the entire group before emitting
        // a native copy or retaining any of the earlier members.
        let invalid = at1VkBeginDeferredEncoding(handle);
        let mut aliased = dst;
        aliased[2] = aliased[0];
        let mut matching_source = src;
        matching_source[2] = matching_source[0];
        transfer::at1VkEncoderCopyTextureTriple(invalid, matching_source.as_ptr(), aliased.as_ptr(), &extent);
        let state = &*ref_handle::<Encoder, _>(invalid).state.get();
        let native = state.native.as_ref().unwrap();
        assert!(state.failed && native.packet.entries.is_empty() && native.textures.is_empty());
        at1VkEncoderRelease(invalid);
        for image in source.into_iter().chain(target) { at1VkTextureRelease(image); }
        drop((output, device));
        at1VkDeviceRelease(handle);
        at1VkInstanceRelease(instance);
    }
}

#[test]
#[ignore = "requires a Vulkan device and AT1_VK_PASS_TIMING=1"]
fn detailed_timing_keeps_immediate_deferred_and_cancelled_lists_distinct() {
    unsafe {
        let instance = at1VkCreateInstance(ptr::null());
        let handle = at1VkCreateDevice(instance, ptr::null());
        assert!(!handle.is_null());
        let device = clone_handle::<Device, _>(handle);
        assert!(device.pass_timing.is_some(), "set AT1_VK_PASS_TIMING=1");
        let buffer = resources::create_buffer_named(device.clone(), 4,
            At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "timed fill").unwrap();
        let target = Arc::as_ptr(&buffer).cast_mut().cast();
        let mut indices = Vec::new();
        for deferred in [false, true] {
            let cancelled = if deferred { at1VkBeginDeferredEncoding(handle) } else { at1VkBeginEncoding(handle) };
            transfer::at1VkEncoderClearBuffer(cancelled, target, 0, 4);
            at1VkEncoderRelease(cancelled);
            let enc = if deferred { at1VkBeginDeferredEncoding(handle) } else { at1VkBeginEncoding(handle) };
            transfer::at1VkEncoderClearBuffer(enc, target, 0, 4);
            let commands = at1VkEncoderFinish(enc);
            assert!(!commands.is_null());
            let index = queue::submit(&device, &[commands]);
            assert_ne!(index, 0);
            indices.push(index);
            // Existing test-only completion/readback, never a production wait.
            assert!(queue::poll(&device, true, Some(index)));
            buffer.invalidate(0, 4).unwrap();
            assert_eq!(*buffer.mapped_ptr().unwrap().as_ptr().cast::<u32>(), 0);
            at1VkCommandBufferRelease(commands);
            at1VkEncoderRelease(enc);
        }
        let samples = device.submission.lock().detail.as_mut().unwrap().test_samples(&device);
        assert_eq!(samples, indices.into_iter().map(|index| (index, "transfer", true)).collect::<Vec<_>>());
        drop((buffer, device));
        at1VkDeviceRelease(handle);
        at1VkInstanceRelease(instance);
    }
}
