use super::*;
use std::cell::Cell;
use std::sync::mpsc;
use std::time::Duration;

const LIMIT: Duration = Duration::from_secs(10);

thread_local! {
    static FILL: Cell<Option<vk::PFN_vkCmdFillBuffer>> = const { Cell::new(None) };
    static GATE: Cell<Option<(mpsc::Sender<()>, mpsc::Receiver<()>)>> = const { Cell::new(None) };
    static BARRIERS: Cell<Option<vk::PFN_vkCmdPipelineBarrier2>> = const { Cell::new(None) };
    static BARRIER_WORK: Cell<(u32, u32, u32)> = const { Cell::new((0, 0, 0)) };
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

unsafe extern "system" fn counted_barriers(command: vk::CommandBuffer, info: *const vk::DependencyInfo<'_>) {
    let (images, buffers, calls) = BARRIER_WORK.get();
    BARRIER_WORK.set((images + (*info).image_memory_barrier_count,
        buffers + (*info).buffer_memory_barrier_count, calls + 1));
    BARRIERS.get().unwrap()(command, info);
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
        let handle = test_api::device(ptr::null());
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
    }
}


#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn three_plane_copy_is_one_dependency_and_preserves_every_attachment() {
    unsafe {
        let handle = test_api::device(ptr::null());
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
    }
}

#[test]
#[ignore = "requires a Vulkan device and AT1_VK_PASS_TIMING=1"]
fn detailed_timing_keeps_immediate_deferred_and_cancelled_lists_distinct() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let device = clone_handle::<Device, _>(handle);
        assert!(device.pass_timing.is_some(), "set AT1_VK_PASS_TIMING=1");
        let limit = 8usize; // Per-device idle pool budget.
        let buffer = resources::create_buffer_named(device.clone(), 4 * (limit + 1) as u64,
            At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "timed fill").unwrap();
        let target = Arc::as_ptr(&buffer).cast_mut().cast();
        let mut indices = Vec::new();
        // Alternate capacities beyond the old 64-list readback threshold.
        // Every submitted scope must survive successive resets and reuse.
        for round in 0..132 {
            let deferred = round % 2 == 1;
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

        // Overflow the journal and the idle cache. Even if the driver has
        // finished, none of these pools is available until the host observes
        // the completed prefix. A subsequent list must reuse an idle pool.
        let timing = device.pass_timing.as_ref().unwrap();
        device.submission.lock().detail.as_mut().unwrap().test_saturate();
        let submit_fill = |slot: usize| {
            let enc = at1VkBeginDeferredEncoding(handle);
            transfer::at1VkEncoderClearBuffer(enc, target, 4 * slot as u64, 4);
            let commands = at1VkEncoderFinish(enc);
            assert!(!commands.is_null());
            let index = queue::submit(&device, &[commands]);
            assert_ne!(index, 0);
            at1VkCommandBufferRelease(commands);
            at1VkEncoderRelease(enc);
            index
        };
        let mut last = submit_fill(0);
        for slot in 1..=limit { last = submit_fill(slot); }
        assert_eq!(timing.test_idle_count(), 0);
        assert!(queue::poll(&device, true, Some(last)));
        assert_eq!(timing.test_idle_count(), limit);
        last = submit_fill(0);
        assert_eq!(timing.test_idle_count(), limit - 1);
        assert!(queue::poll(&device, true, Some(last)));
        assert_eq!(timing.test_idle_count(), limit);
        let mut writer = device.submission.lock();
        let detail = writer.detail.as_mut().unwrap();
        assert_eq!(detail.test_skipped(), (limit + 2, limit + 2));
        assert_eq!(detail.test_samples(&device), samples);
        drop(writer);
        drop((buffer, device));
        at1VkDeviceRelease(handle);
    }
}

#[test]
#[ignore = "requires a Vulkan 1.3+ device"]
fn interleaved_transfers_preserve_pixels_subresources_and_cancelled_recorders() {
    unsafe {
        let handle = test_api::device(ptr::null());
        let mut device = Arc::from_raw(handle.cast::<Device>());
        let raw = Arc::make_mut(&mut Arc::get_mut(&mut device).unwrap().raw);
        let mut sync = raw.fp_v1_3().clone();
        BARRIERS.set(Some(sync.cmd_pipeline_barrier2));
        sync.cmd_pipeline_barrier2 = counted_barriers;
        *raw = ash::Device::from_parts_1_3(raw.handle(), raw.fp_v1_0().clone(),
            raw.fp_v1_1().clone(), raw.fp_v1_2().clone(), sync, raw.fp_v1_4().clone());
        let extent = At1VkExtent3D { width: 2, height: 2, depthOrArrayLayers: 1 };
        let make_image = |layers| {
            let result = at1VkDeviceCreateTexture(handle, &At1VkTextureDescriptor {
                size: At1VkExtent3D { depthOrArrayLayers: layers, ..extent },
                mipLevelCount: 1, format: At1VkTextureFormat_RGBA8Unorm,
                usage: At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst
                    | At1VkTextureUsage_TextureBinding,
                ..Default::default()
            });
            assert!(!result.is_null());
            result
        };
        let source = make_image(1);
        let first = make_image(1);
        let independent = make_image(1);
        let array = make_image(2);
        let region = |texture, layer| At1VkTexelCopyTextureInfo {
            texture, origin: At1VkOrigin3D { z: layer, ..Default::default() },
            ..Default::default()
        };
        let pixels = [0xff112233u32, 0x7f445566, 0x00010203, 0xfeabcdef];
        let prior = [0xaabbccddu32; 4];
        let upload = |texture, values: &[u32; 4]| {
            assert_ne!(transfer::at1VkUploadTexture(handle, &region(texture, 0),
                values.as_ptr().cast(), 16, &At1VkTexelCopyBufferLayout::default(), &extent), 0);
        };
        // Upload from nonzero offset with a gap between rows. Staging owns
        // the bytes by the time the caller reuses its memory, before submit.
        let mut staging = [0xaaaa_aaaa, pixels[0], pixels[1], 0xbbbb_bbbb, pixels[2], pixels[3]];
        let layout = At1VkTexelCopyBufferLayout { offset: 4, bytesPerRow: 12, rowsPerImage: 2 };
        let bytes = std::mem::size_of_val(&staging);
        assert_eq!(transfer::at1VkUploadTexture(handle, &region(source, 0),
            staging.as_ptr().cast(), bytes - 1, &layout, &extent), 0);
        assert_eq!(transfer::at1VkUploadTexture(handle, &region(source, 0),
            staging.as_ptr().cast(), bytes, &layout, &extent), 1);
        staging.fill(0);
        let input = resources::create_buffer_named(device.clone(), 16,
            At1VkBufferUsage_CopySrc, At1VkMemory_Upload, "transfer source").unwrap();
        ptr::copy_nonoverlapping(pixels.as_ptr(), input.mapped_ptr().unwrap().as_ptr().cast(), 4);
        input.flush(0, 16).unwrap();
        let buffer = |name| resources::create_buffer_named(device.clone(), 16,
            At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst,
            At1VkMemory_Device, name).unwrap();
        let a = buffer("pending transfer A");
        let b = buffer("independent transfer B");
        let output = resources::create_buffer_named(device.clone(), 128,
            At1VkBufferUsage_CopyDst, At1VkMemory_Readback, "ordered transfer observations").unwrap();
        let output_handle = Arc::as_ptr(&output).cast_mut().cast();
        let read = |encoder, texture, layer, layers, offset| {
            transfer::at1VkEncoderCopyTextureToBuffer(encoder, &region(texture, layer),
                &At1VkTexelCopyBufferInfo {
                    buffer: output_handle,
                    layout: At1VkTexelCopyBufferLayout { offset, bytesPerRow: 8, rowsPerImage: 2 },
                }, &At1VkExtent3D { depthOrArrayLayers: layers, ..extent });
        };
        let copy = |encoder, src, dst, layer| {
            transfer::at1VkEncoderCopyTextureToTexture(encoder,
                &region(src, 0), &region(dst, layer), &extent);
        };
        for deferred in [false, true] {
            upload(first, &prior);
            let init = queue::submit(&device, &[]);
            assert_ne!(init, 0);
            assert!(queue::poll(&device, true, Some(init)));
            BARRIER_WORK.set((0, 0, 0));
            // Neither cancellation nor another encoder's recording can change
            // the allocation's actual boundary or the pixels already submitted.
            let cancelled = at1VkBeginDeferredEncoding(handle);
            copy(cancelled, source, first, 0);
            let encoder = if deferred { at1VkBeginDeferredEncoding(handle) }
                else { at1VkBeginEncoding(handle) };
            read(encoder, first, 0, 1, 0);
            at1VkEncoderRelease(cancelled);
            copy(encoder, source, first, 0);
            copy(encoder, source, independent, 0);
            read(encoder, first, 0, 1, 16);
            read(encoder, independent, 0, 1, 32);
            // Disjoint layer writes survive independent buffer work. The
            // following whole-array read overlaps both earlier image ranges.
            copy(encoder, source, array, 0);
            transfer::at1VkEncoderCopyBufferToBuffer(encoder,
                Arc::as_ptr(&input).cast_mut().cast(), 0, Arc::as_ptr(&a).cast_mut().cast(), 0, 16);
            copy(encoder, source, array, 1);
            transfer::at1VkEncoderClearBuffer(encoder, Arc::as_ptr(&b).cast_mut().cast(), 0, 16);
            read(encoder, array, 0, 2, 48);
            transfer::at1VkEncoderCopyBufferToBuffer(encoder,
                Arc::as_ptr(&a).cast_mut().cast(), 0, output_handle, 80, 16);
            transfer::at1VkEncoderCopyBufferToBuffer(encoder,
                Arc::as_ptr(&b).cast_mut().cast(), 0, output_handle, 96, 16);
            let commands = at1VkEncoderFinish(encoder);
            assert!(!commands.is_null());
            if deferred {
                // Observe actual driver commands, including Finish/replay,
                // separately from the independent byte oracle below.
                let (images, buffers, calls) = BARRIER_WORK.get();
                println!("TRANSFER_WORK image_barriers={} buffer_barriers={} barrier_calls={}",
                    images, buffers, calls);
            }
            // A second independent list consumes the first list's final image
            // state without inheriting its private pending-access bookkeeping.
            let next = at1VkBeginEncoding(handle);
            read(next, array, 1, 1, 112);
            let after = at1VkEncoderFinish(next);
            assert!(!after.is_null());
            let fence = queue::submit(&device, &[commands, after]);
            assert_ne!(fence, 0);
            assert!(queue::poll(&device, true, Some(fence)));
            assert_eq!(resources::at1VkBufferFlush(output_handle, 0, 128), 0);
            assert_eq!(resources::at1VkBufferInvalidate(output_handle, 1, 128), 0);
            assert_eq!(resources::at1VkBufferInvalidate(output_handle, 0, 128), 1);
            let actual = &*output.mapped_ptr().unwrap().as_ptr().cast::<[[u32; 4]; 8]>();
            assert_eq!(actual, &[prior, pixels, pixels, pixels, pixels, pixels, [0; 4], pixels]);
            at1VkCommandBufferRelease(commands);
            at1VkCommandBufferRelease(after);
            at1VkEncoderRelease(encoder);
            at1VkEncoderRelease(next);
        }
        for image in [source, first, independent, array] { at1VkTextureRelease(image); }
        drop((input, a, b, output));
        at1VkDeviceRelease(arc_handle(device));
    }
}
