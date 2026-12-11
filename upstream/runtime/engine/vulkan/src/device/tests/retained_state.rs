//! The same authored pixels cross rendering scopes, a compute dispatch,
//! compatible and incompatible layouts, dynamic offsets, static pipelines,
//! cancellation and a delayed worker. Every intermediate result is read back.
use super::*;

unsafe fn counts(encoder: At1VkEncoder) -> At1VkEncodingWorkCounts {
    let mut counts = At1VkEncodingWorkCounts::default();
    assert_eq!(at1VkEncoderGetWorkCounts(encoder, &mut counts), 1);
    counts
}
unsafe fn buffer(device: At1VkDevice, size: u64, usage: At1VkBufferUsage, readback: bool) -> At1VkBuffer {
    let buffer = at1VkDeviceCreateBuffer(device, &At1VkBufferDescriptor {
        size, usage, memory: if readback { At1VkMemory_Readback } else { At1VkMemory_Device },
        ..Default::default()
    });
    assert!(!buffer.is_null());
    buffer
}

pub(super) unsafe fn outputs(device: At1VkDevice) {
    const REPEATS: usize = 64;
    const PIXEL_BYTES: usize = 16;
    const SNAPSHOTS: usize = 11;
    let shader = at1VkLoadShaderProgram(device, At1VkShaderProgram_FixtureRetainedState);
    let baseline = at1VkLoadShaderProgram(device, At1VkShaderProgram_FixtureBaseline);
    assert!(!shader.is_null() && !baseline.is_null());
    let entry = At1VkDescriptorSetLayoutEntry {
        binding: 0, type_: At1VkDescriptor_DynamicUniformBuffer, visibility: At1VkShaderStage_Fragment,
        ..Default::default()
    };
    let uniforms = at1VkDeviceCreateDescriptorSetLayout(device, &At1VkDescriptorSetLayoutDescriptor {
        entryCount: 1, entries: &entry, ..Default::default()
    });
    let empty = at1VkDeviceCreateDescriptorSetLayout(device, &At1VkDescriptorSetLayoutDescriptor::default());
    let make_layout = |sets: &[At1VkDescriptorSetLayout]| {
        let layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor {
            descriptorSetLayoutCount: sets.len(), descriptorSetLayouts: sets.as_ptr(),
            pushConstantBytes: 64, ..Default::default()
        });
        assert!(!layout.is_null());
        layout
    };
    let low_layout = make_layout(&[uniforms]);
    let extended_layout = make_layout(&[uniforms, empty]);
    let high_layout = make_layout(&[empty, uniforms]);
    let attribute = At1VkVertexAttribute { format: vk::Format::R32G32_SFLOAT.as_raw() as u32, ..Default::default() };
    let stream = At1VkVertexBufferLayout {
        arrayStride: 8, attributeCount: 1, attributes: &attribute, ..Default::default()
    };
    let color = At1VkColorTargetState {
        format: At1VkTextureFormat_RGBA8Unorm, writeMask: At1VkColorWriteMask_All, ..Default::default()
    };
    let vertex = At1VkVertexState {
        module: shader, entryPoint: message_view("vs"), bufferCount: 1, buffers: &stream,
        ..Default::default()
    };
    let make_material = |layout, entry: &str, blue: u32| {
        let fragment = At1VkFragmentState {
            module: shader, entryPoint: message_view(entry), targetCount: 1, targets: &color,
            ..Default::default()
        };
        let program = at1VkDeviceCreateRenderPipeline(device, &At1VkRenderPipelineDescriptor {
            layout, vertex, fragment: &fragment, nativeRaster: 1,
            primitive: At1VkPrimitiveState { topology: At1VkPrimitiveTopology_TriangleList, ..Default::default() },
            ..Default::default()
        });
        assert!(!program.is_null());
        let mut state = At1VkRasterMaterialState {
            depthCompare: At1VkCompareFunction_Always, colorCount: 1, colors: &color, ..Default::default()
        };
        state.parameters[0] = blue;
        let material = at1VkCreateRasterMaterial(program, &state);
        at1VkRenderPipelineRelease(program);
        assert!(!material.is_null());
        material
    };
    let red = make_material(low_layout, "low", 85);
    let green = make_material(low_layout, "low", 170);
    let extended = make_material(extended_layout, "low", 170);
    let high = make_material(high_layout, "high", 85);
    let static_layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor::default());
    let static_color = At1VkColorTargetState { writeMask: At1VkColorWriteMask_Red, ..color };
    let static_fragment = At1VkFragmentState {
        module: baseline, entryPoint: message_view("fs"), targetCount: 1, targets: &static_color,
        ..Default::default()
    };
    let static_pipeline = at1VkDeviceCreateRenderPipeline(device, &At1VkRenderPipelineDescriptor {
        layout: static_layout,
        vertex: At1VkVertexState { module: baseline, entryPoint: message_view("vs"), ..Default::default() },
        fragment: &static_fragment,
        primitive: At1VkPrimitiveState { topology: At1VkPrimitiveTopology_TriangleList, ..Default::default() },
        ..Default::default()
    });
    assert!(!static_pipeline.is_null());
    let (compute_layout, compute_group_layout) = storage_pipeline_layout(device);
    let compute = at1VkDeviceCreateComputePipeline(device, &At1VkComputePipelineDescriptor {
        layout: compute_layout,
        compute: At1VkComputeState { module: baseline, entryPoint: message_view("cs7"), ..Default::default() },
        ..Default::default()
    });
    assert!(!compute.is_null());
    for layout in [low_layout, extended_layout, high_layout, static_layout, compute_layout] {
        at1VkPipelineLayoutRelease(layout);
    }
    at1VkShaderModuleRelease(shader);
    at1VkShaderModuleRelease(baseline);

    let stride = ref_handle::<Device, _>(device).adapter.properties.limits
        .min_uniform_buffer_offset_alignment.max(16);
    assert!(stride <= u32::MAX as u64);
    let tint = buffer(device, stride + 16, At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst, false);
    for (offset, rgba) in [(0, [1f32, 0., 0., 1.]), (stride, [0f32, 1., 0., 1.])] {
        assert_ne!(at1VkUploadBuffer(device, tint, offset, rgba.as_ptr().cast(), 16), 0);
    }
    let descriptor_entry = At1VkDescriptorSetEntry { buffer: tint, size: 16, ..Default::default() };
    let group = at1VkDeviceCreateDescriptorSet(device, &At1VkDescriptorSetDescriptor {
        layout: uniforms, entryCount: 1, entries: &descriptor_entry, ..Default::default()
    });
    assert!(!group.is_null());
    let mut before = At1VkDescriptorWorkCounts::default();
    assert_eq!(at1VkDescriptorSetLayoutGetWorkCounts(uniforms, &mut before), 1);
    for _ in 0..128 {
        let same = at1VkDeviceCreateDescriptorSet(device, &At1VkDescriptorSetDescriptor {
            layout: uniforms, entryCount: 1, entries: &descriptor_entry, ..Default::default()
        });
        assert!(!same.is_null());
        at1VkDescriptorSetRelease(same);
    }
    let mut after = At1VkDescriptorWorkCounts::default();
    assert_eq!(at1VkDescriptorSetLayoutGetWorkCounts(uniforms, &mut after), 1);
    assert_eq!(after.requests - before.requests, 128);
    assert_eq!(after.reused - before.reused, 128);
    assert_eq!(after.materializations, before.materializations);
    assert_eq!(after.nativeUpdates, before.nativeUpdates);
    eprintln!("[descriptor-admission] requests={} reused={} materializations={} updates={}",
        after.requests, after.reused, after.materializations, after.nativeUpdates);
    at1VkDescriptorSetLayoutRelease(uniforms);
    at1VkDescriptorSetLayoutRelease(empty);
    at1VkBufferRelease(tint);
    let vertices = [[-1f32, -1.], [3., -1.], [-1., 3.]];
    let full = buffer(device, 24, At1VkBufferUsage_Vertex | At1VkBufferUsage_CopyDst, false);
    let zero = buffer(device, 24, At1VkBufferUsage_Vertex | At1VkBufferUsage_CopyDst, false);
    assert_ne!(at1VkUploadBuffer(device, full, 0, vertices.as_ptr().cast(), 24), 0);
    assert_ne!(at1VkUploadBuffer(device, zero, 0, [0u8; 24].as_ptr().cast(), 24), 0);

    let data = compare_recorders(device, SNAPSHOTS * PIXEL_BYTES + 4, |encoder| {
        let extent = At1VkExtent3D { width: 2, height: 2, depthOrArrayLayers: 1 };
        let texture = at1VkDeviceCreateTexture(device, &At1VkTextureDescriptor {
            size: extent, mipLevelCount: 1, format: At1VkTextureFormat_RGBA8Unorm,
            usage: At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc, ..Default::default()
        });
        assert!(!texture.is_null());
        let output = buffer(device, (SNAPSHOTS * PIXEL_BYTES + 4) as u64, At1VkBufferUsage_CopyDst, true);
        let draw = |pipeline, set_index: u32, offset: u32, vertex, clear| {
            let attachment = At1VkRenderPassColorAttachment {
                view: texture, loadOp: if clear { At1VkLoadOp_Clear } else { At1VkLoadOp_Load },
                storeOp: At1VkStoreOp_Store, ..Default::default()
            };
            let pass = at1VkEncoderBeginRenderPass(encoder, &At1VkRenderPassDescriptor {
                colorAttachmentCount: 1, colorAttachments: &attachment, ..Default::default()
            });
            assert!(!pass.is_null());
            at1VkRenderPassSetPipeline(pass, pipeline);
            if set_index != u32::MAX {
                at1VkRenderPassSetDescriptorSet(pass, set_index, group, 1, &offset);
                at1VkRenderPassSetVertexBuffer(pass, 0, vertex, 0, 24);
            }
            at1VkRenderPassDraw(pass, 3, 1, 0, 0);
            at1VkRenderPassEnd(pass);
        };
        let mut next = 0;
        let mut snapshot = || {
            at1VkEncoderCopyTextureToBuffer(encoder, &At1VkTexelCopyTextureInfo {
                texture, ..Default::default()
            }, &At1VkTexelCopyBufferInfo {
                buffer: output, layout: At1VkTexelCopyBufferLayout {
                    offset: (next * PIXEL_BYTES) as u64, bytesPerRow: 8, rowsPerImage: 2,
                    ..Default::default()
                }
            }, &extent);
            next += 1;
        };
        draw(red, 0, 0, full, true);
        let first = counts(encoder);
        for _ in 1..REPEATS { draw(red, 0, 0, full, false); }
        let repeated = counts(encoder);
        assert!(repeated.stateRequests > first.stateRequests);
        assert_eq!(repeated.stateCommands, first.stateCommands);
        assert_eq!(repeated.materialCommands, first.materialCommands);
        assert_eq!(repeated.descriptorSets, first.descriptorSets);
        assert_eq!(repeated.descriptorBindCommands, first.descriptorBindCommands);
        eprintln!("[retained-state] passes={REPEATS} state={}/{} material={} descriptor_sets={}/{} binds={}",
            repeated.stateCommands, repeated.stateRequests, repeated.materialCommands,
            repeated.descriptorSets, repeated.descriptorSetRequests, repeated.descriptorBindCommands);
        snapshot();

        let storage = buffer(device, 4, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc, false);
        let entry = At1VkDescriptorSetEntry { buffer: storage, size: 4, ..Default::default() };
        let compute_group = at1VkDeviceCreateDescriptorSet(device, &At1VkDescriptorSetDescriptor {
            layout: compute_group_layout, entryCount: 1, entries: &entry, ..Default::default()
        });
        assert!(!compute_group.is_null());
        let mut dispatch = At1VkComputeDispatch { pipeline: compute, workgroups: [1, 1, 1], ..Default::default() };
        dispatch.sets[0].set = compute_group;
        let use_buffer = At1VkComputeUse { buffer: storage, writable: 1, ..Default::default() };
        at1VkEncoderDispatch(encoder, &dispatch, 1, &use_buffer, 1);
        at1VkEncoderCopyBufferToBuffer(encoder, storage, 0, output, (SNAPSHOTS * PIXEL_BYTES) as u64, 4);
        at1VkDescriptorSetRelease(compute_group);
        at1VkBufferRelease(storage);
        let before = counts(encoder);
        draw(red, 0, 0, full, false);
        let after = counts(encoder);
        assert_eq!(after.stateCommands, before.stateCommands, "compute must not disturb graphics state");
        assert_eq!(after.materialCommands, before.materialCommands);
        assert_eq!(after.descriptorSets, before.descriptorSets);
        snapshot();

        draw(red, 0, stride as u32, full, false);
        snapshot();
        draw(green, 0, stride as u32, full, false);
        snapshot();
        let before = counts(encoder);
        draw(extended, 0, stride as u32, full, false);
        assert_eq!(counts(encoder).descriptorSets, before.descriptorSets, "compatible prefix stays bound");
        snapshot();
        draw(high, 1, 0, full, false);
        snapshot();
        draw(green, 0, stride as u32, full, false);
        snapshot();
        draw(high, 1, 0, full, false);
        snapshot();
        draw(static_pipeline, u32::MAX, 0, full, true);
        draw(green, 0, stride as u32, full, false);
        snapshot();
        draw(green, 0, stride as u32, zero, true);
        snapshot();
        draw(green, 0, stride as u32, full, false);
        snapshot();
        assert_eq!(next, SNAPSHOTS);
        at1VkTextureRelease(texture);
        output
    }, || {
        for pipeline in [red, green, extended, high, static_pipeline] { at1VkRenderPipelineRelease(pipeline); }
        at1VkComputePipelineRelease(compute);
        at1VkDescriptorSetRelease(group);
        at1VkDescriptorSetLayoutRelease(compute_group_layout);
        at1VkBufferRelease(full);
        at1VkBufferRelease(zero);
    });
    let expected = [
        [255, 0, 85, 255], [255, 0, 85, 255], [0, 255, 85, 255], [0, 255, 170, 255],
        [0, 255, 170, 255], [255, 0, 85, 255], [0, 255, 170, 255], [255, 0, 85, 255],
        [0, 255, 170, 255], [0, 0, 0, 0], [0, 255, 170, 255],
    ];
    for (index, rgba) in expected.iter().enumerate() {
        for pixel in data[index * PIXEL_BYTES..(index + 1) * PIXEL_BYTES].chunks_exact(4) {
            assert_eq!(pixel, rgba, "intermediate picture {index}");
        }
    }
    assert_eq!(u32::from_ne_bytes(data[SNAPSHOTS * PIXEL_BYTES..].try_into().unwrap()), 7);
}
