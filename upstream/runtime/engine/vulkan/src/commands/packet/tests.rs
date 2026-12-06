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
        let raw = &mut Arc::get_mut(&mut device).unwrap().raw;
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
