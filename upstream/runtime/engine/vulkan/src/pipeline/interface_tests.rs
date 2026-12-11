use super::*;
use crate::commands::test_api::*;
use std::sync::{atomic::AtomicUsize, Barrier};

#[test]
fn interface_creation_is_per_key_and_failure_is_retryable() {
    let cache = InterfaceCache::<u32, u32>::default();
    let calls = AtomicUsize::new(0);
    let start = Barrier::new(12);
    let values = std::thread::scope(|scope| {
        (0..12).map(|_| scope.spawn(|| {
            start.wait();
            cache.acquire(7, || {
                calls.fetch_add(1, Ordering::Relaxed);
                // Creating an unrelated interface from a creator must not
                // encounter a held map lock or serialize behind this key.
                let other = cache.acquire(31, || Ok(Arc::new(31)))?;
                assert_eq!(*other, 31);
                Ok(Arc::new(7))
            }).unwrap()
        })).collect::<Vec<_>>().into_iter().map(|job| job.join().unwrap()).collect::<Vec<_>>()
    });
    assert_eq!(calls.load(Ordering::Relaxed), 1);
    assert!(values.iter().all(|value| Arc::ptr_eq(value, &values[0])));
    assert!(cache.acquire(99, || Err("transient allocation failure".into())).is_err());
    assert_eq!(*cache.acquire(99, || Ok(Arc::new(99))).unwrap(), 99);

    let expired = Arc::downgrade(&values[0]);
    drop(values);
    assert!(expired.upgrade().is_none());
    let held = cache.acquire(7, || Ok(Arc::new(17))).unwrap();
    for key in 100..400 { drop(cache.acquire(key, || Ok(Arc::new(key))).unwrap()); }
    assert!(cache.entries.lock().len() <= 64, "dead interfaces cannot accumulate indefinitely");
    assert!(Arc::ptr_eq(&held, &cache.acquire(7, || panic!("a live interface was pruned")).unwrap()));
}

// Used by both native Vulkan baseline/readback tests. They exercise actual
// descriptor binding after releasing all public layout/module handles and
// check that the complete device retires, in both inline and module modes.
pub(crate) unsafe fn canonical_binding_interfaces(handle: At1VkDevice, expected_errors: &AtomicUsize)
    -> (At1VkComputePipeline, At1VkDescriptorSetLayout)
{
    let device = clone_handle::<Device, _>(handle);
    let counts = || (
        device.counters.descriptor_set_layouts.load(Ordering::Relaxed),
        device.counters.pipeline_layouts.load(Ordering::Relaxed),
    );
    let before = counts();
    let entry = At1VkDescriptorSetLayoutEntry {
        binding: 0, visibility: At1VkShaderStage_Compute,
        type_: At1VkDescriptor_StorageBuffer,
    };

    // Independent clients racing a cold request must converge before any
    // driver creation. Reversed source entries have the same normalized ABI.
    let start = Barrier::new(12);
    let layouts = std::thread::scope(|scope| {
        (0..12).map(|i| {
            let device = &device;
            let start = &start;
            scope.spawn(move || {
                let mut entries = vec![entry, At1VkDescriptorSetLayoutEntry { binding: 3, ..entry }];
                if i % 2 == 0 { entries.reverse(); }
                start.wait();
                let group = make_bgl(device.clone(), entries).unwrap();
                let layout = make_layout(device.clone(), vec![group.clone()], 0,
                    vk::PipelineLayoutCreateFlags::empty()).unwrap();
                (group, layout)
            })
        }).collect::<Vec<_>>().into_iter().map(|job| job.join().unwrap()).collect::<Vec<_>>()
    });
    assert_eq!(counts(), (before.0 + 1, before.1 + 1));
    assert!(layouts.iter().all(|(group, layout)|
        Arc::ptr_eq(group, &layouts[0].0) && Arc::ptr_eq(layout, &layouts[0].1)));
    let retired_group = Arc::downgrade(&layouts[0].0);
    let retired_layout = Arc::downgrade(&layouts[0].1);
    drop(layouts);
    assert!(retired_group.upgrade().is_none() && retired_layout.upgrade().is_none());
    assert_eq!(counts(), before);

    // Reject malformed interfaces even if they resemble an existing key.
    assert!(make_bgl(device.clone(), vec![entry, entry]).is_err());
    for visibility in [0, At1VkShaderStage_Compute | 0x80000000] {
        assert!(make_bgl(device.clone(), vec![At1VkDescriptorSetLayoutEntry { visibility, ..entry }]).is_err());
    }
    assert!(make_bgl(device.clone(), vec![At1VkDescriptorSetLayoutEntry { type_: u32::MAX, ..entry }]).is_err());
    assert_eq!(counts(), before);

    let expected = make_bgl(device.clone(), vec![entry]).unwrap();
    let supplied = make_bgl(device.clone(), vec![entry]).unwrap();
    assert!(Arc::ptr_eq(&expected, &supplied));
    let layout = make_layout(device.clone(), vec![expected.clone()], 0,
        vk::PipelineLayoutCreateFlags::empty()).unwrap();
    let repeated = make_layout(device.clone(), vec![supplied.clone()], 0,
        vk::PipelineLayoutCreateFlags::empty()).unwrap();
    assert!(Arc::ptr_eq(&layout, &repeated));

    {
        let empty = make_bgl(device.clone(), vec![]).unwrap();
        let variants = [
            make_layout(device.clone(), vec![expected.clone(), empty.clone()], 0, vk::PipelineLayoutCreateFlags::empty()).unwrap(),
            make_layout(device.clone(), vec![empty, expected.clone()], 0, vk::PipelineLayoutCreateFlags::empty()).unwrap(),
            make_layout(device.clone(), vec![expected.clone()], 16, vk::PipelineLayoutCreateFlags::empty()).unwrap(),
        ];
        for (i, candidate) in variants.iter().enumerate() {
            assert!(!Arc::ptr_eq(&layout, candidate));
            assert!(variants[..i].iter().all(|prior| !Arc::ptr_eq(prior, candidate)));
        }
        if device.adapter.fast_pipeline_libraries {
            let library = make_layout(device.clone(), vec![expected.clone()], 0,
                vk::PipelineLayoutCreateFlags::INDEPENDENT_SETS_EXT).unwrap();
            assert!(!Arc::ptr_eq(&layout, &library));
        }
        assert!(make_layout(device.clone(), vec![expected.clone()], 3,
            vk::PipelineLayoutCreateFlags::empty()).is_err());
        assert!(make_layout(device.clone(), vec![expected.clone(); MAX_DESCRIPTOR_SETS as usize + 1], 0,
            vk::PipelineLayoutCreateFlags::empty()).is_err());
        for different in [
            At1VkDescriptorSetLayoutEntry { binding: 1, ..entry },
            At1VkDescriptorSetLayoutEntry { visibility: At1VkShaderStage_Fragment, ..entry },
            At1VkDescriptorSetLayoutEntry { type_: At1VkDescriptor_DynamicStorageBuffer, ..entry },
        ] {
            let other = make_bgl(device.clone(), vec![different]).unwrap();
            assert!(!Arc::ptr_eq(&expected, &other));
        }
    }

    let shader = at1VkLoadShaderProgram(handle, At1VkShaderProgram_FixtureBaseline);
    let layout_handle = arc_handle(layout);
    let pipeline = at1VkDeviceCreateComputePipeline(handle, &At1VkComputePipelineDescriptor {
        layout: layout_handle,
        compute: At1VkComputeState { module: shader, entryPoint: message_view("cs7") },
        ..Default::default()
    });
    assert!(!pipeline.is_null());
    at1VkShaderModuleRelease(shader);
    at1VkPipelineLayoutRelease(layout_handle);
    drop(repeated);

    // An incompatible visibility contract must still fail at command
    // admission; interning must not turn structural equality into a wildcard.
    let other = make_bgl(device.clone(), vec![At1VkDescriptorSetLayoutEntry {
        visibility: At1VkShaderStage_Compute | At1VkShaderStage_Fragment, ..entry
    }]).unwrap();
    let other_handle = arc_handle(other);
    let output = at1VkDeviceCreateBuffer(handle, &At1VkBufferDescriptor {
        size: 4, usage: At1VkBufferUsage_Storage, ..Default::default()
    });
    let resource = At1VkDescriptorSetEntry { buffer: output, size: 4, ..Default::default() };
    let bad_set = at1VkDeviceCreateDescriptorSet(handle, &At1VkDescriptorSetDescriptor {
        layout: other_handle, entryCount: 1, entries: &resource, ..Default::default()
    });
    assert!(!output.is_null() && !bad_set.is_null());
    let encoder = at1VkBeginEncoding(handle);
    let mut dispatch = At1VkComputeDispatch { pipeline, workgroups: [1, 1, 1], ..Default::default() };
    dispatch.sets[0].set = bad_set;
    let usage = At1VkComputeUse { buffer: output, writable: 1, ..Default::default() };
    let before_rejection = expected_errors.load(Ordering::Acquire);
    at1VkEncoderDispatch(encoder, &dispatch, 1, &usage, 1);
    assert_eq!(expected_errors.load(Ordering::Acquire), before_rejection + 1);
    at1VkEncoderRelease(encoder);
    at1VkDescriptorSetRelease(bad_set);
    at1VkDescriptorSetLayoutRelease(other_handle);
    at1VkBufferRelease(output);
    drop(expected);
    assert_eq!(counts(), (before.0 + 1, before.1 + 1));
    (pipeline, arc_handle(supplied))
}
