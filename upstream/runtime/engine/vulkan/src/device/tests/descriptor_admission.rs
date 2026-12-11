//! Mixed texture/sampler/buffer admissions exercise the compiled native update
//! mapping, exact base ranges, reordered inputs and retirement of shared sets.
use super::*;

unsafe fn counts(layout: At1VkDescriptorSetLayout) -> At1VkDescriptorWorkCounts {
    let mut result = At1VkDescriptorWorkCounts::default();
    assert_eq!(at1VkDescriptorSetLayoutGetWorkCounts(layout, &mut result), 1);
    result
}
unsafe fn make_group(device: At1VkDevice, layout: At1VkDescriptorSetLayout,
    entries: &[At1VkDescriptorSetEntry]) -> At1VkDescriptorSet {
    let group = at1VkDeviceCreateDescriptorSet(device, &At1VkDescriptorSetDescriptor {
        layout, entryCount: entries.len(), entries: entries.as_ptr(), ..Default::default()
    });
    assert!(!group.is_null());
    group
}

pub(super) unsafe fn outputs(device: At1VkDevice) {
    let extent = At1VkExtent3D { width: 2, height: 2, depthOrArrayLayers: 1 };
    let texture = |rgba: [u8; 4]| {
        let image = at1VkDeviceCreateTexture(device, &At1VkTextureDescriptor {
            size: extent, format: At1VkTextureFormat_RGBA8Unorm, mipLevelCount: 1,
            usage: At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopyDst, ..Default::default()
        });
        assert!(!image.is_null());
        let pixels = [rgba; 4];
        assert_ne!(at1VkUploadTexture(device, &At1VkTexelCopyTextureInfo {
            texture: image, ..Default::default()
        }, pixels.as_ptr().cast(), 16, &At1VkTexelCopyBufferLayout::default(), &extent), 0);
        image
    };
    let red = texture([255, 0, 0, 255]);
    let blue = texture([0, 0, 255, 255]);
    let sampler = at1VkDeviceCreateSampler(device, ptr::null());
    assert!(!sampler.is_null());
    let stride = ref_handle::<Device, _>(device).adapter.properties.limits
        .min_uniform_buffer_offset_alignment.max(16);
    let tint = at1VkDeviceCreateBuffer(device, &At1VkBufferDescriptor {
        size: stride + 16, usage: At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst, ..Default::default()
    });
    assert!(!tint.is_null());
    for (offset, value) in [(0, 1f32), (stride, 0.5)] {
        assert_ne!(at1VkUploadBuffer(device, tint, offset, [value; 4].as_ptr().cast(), 16), 0);
    }
    let entries = [
        At1VkDescriptorSetLayoutEntry { binding: 7, visibility: At1VkShaderStage_Fragment,
            type_: At1VkDescriptor_UniformBuffer, ..Default::default() },
        At1VkDescriptorSetLayoutEntry { binding: 1, visibility: At1VkShaderStage_Fragment,
            type_: At1VkDescriptor_SampledImage, ..Default::default() },
        At1VkDescriptorSetLayoutEntry { binding: 4, visibility: At1VkShaderStage_Fragment,
            type_: At1VkDescriptor_Sampler, ..Default::default() },
    ];
    let group_layout = at1VkDeviceCreateDescriptorSetLayout(device, &At1VkDescriptorSetLayoutDescriptor {
        entryCount: entries.len(), entries: entries.as_ptr(), ..Default::default()
    });
    assert!(!group_layout.is_null());
    let resources = [
        At1VkDescriptorSetEntry { binding: 4, sampler, ..Default::default() },
        At1VkDescriptorSetEntry { binding: 7, buffer: tint, size: 16, ..Default::default() },
        At1VkDescriptorSetEntry { binding: 1, textureView: red, ..Default::default() },
    ];
    // Releasing every owner expires the weak admission. Recreating the tuple
    // must write its recycled pool slot again instead of trusting an old key.
    let transient = make_group(device, group_layout, &resources);
    let transient_owner = clone_handle::<DescriptorSet, _>(transient);
    let expired = Arc::downgrade(&transient_owner);
    drop(transient_owner);
    at1VkDescriptorSetRelease(transient);
    assert!(expired.upgrade().is_none());
    let before = counts(group_layout);
    let original = make_group(device, group_layout, &resources);
    assert_eq!(counts(group_layout).materializations, before.materializations + 1);
    let mut reordered = resources;
    reordered.rotate_left(1);
    let peer = make_group(device, group_layout, &reordered);
    at1VkDescriptorSetRelease(original);
    let mut blue_resources = resources;
    blue_resources[2].textureView = blue;
    let blue_group = make_group(device, group_layout, &blue_resources);
    let mut half_resources = resources;
    half_resources[1].offset = stride;
    let half_group = make_group(device, group_layout, &half_resources);
    let mut whole_resources = resources;
    whole_resources[1].size = u64::MAX;
    let whole_group = make_group(device, group_layout, &whole_resources);
    let final_counts = counts(group_layout);
    assert_eq!(final_counts.requests - before.requests, 5);
    assert_eq!(final_counts.reused - before.reused, 1);
    assert_eq!(final_counts.nativeUpdates - before.nativeUpdates, 4);

    let shader = at1VkLoadShaderProgram(device, At1VkShaderProgram_FixtureDescriptorAdmission);
    assert!(!shader.is_null());
    let layout = at1VkDeviceCreatePipelineLayout(device, &At1VkPipelineLayoutDescriptor {
        descriptorSetLayoutCount: 1, descriptorSetLayouts: &group_layout, ..Default::default()
    });
    assert!(!layout.is_null());
    let color = At1VkColorTargetState {
        format: At1VkTextureFormat_RGBA8Unorm, writeMask: At1VkColorWriteMask_All, ..Default::default()
    };
    let fragment = At1VkFragmentState {
        module: shader, entryPoint: message_view("fs"), targetCount: 1, targets: &color, ..Default::default()
    };
    let pipeline = at1VkDeviceCreateRenderPipeline(device, &At1VkRenderPipelineDescriptor {
        layout, vertex: At1VkVertexState { module: shader, entryPoint: message_view("vs"), ..Default::default() },
        fragment: &fragment, primitive: At1VkPrimitiveState {
            topology: At1VkPrimitiveTopology_TriangleList, ..Default::default()
        }, ..Default::default()
    });
    assert!(!pipeline.is_null());
    at1VkShaderModuleRelease(shader);
    at1VkPipelineLayoutRelease(layout);
    at1VkDescriptorSetLayoutRelease(group_layout);
    let group_owner = clone_handle::<DescriptorSet, _>(peer);
    let weak_group = Arc::downgrade(&group_owner);
    drop(group_owner);
    let texture_owner = clone_handle::<Texture, _>(red);
    let weak_texture = Arc::downgrade(&texture_owner);
    drop(texture_owner);
    let pixels = compare_recorders(device, 64, |encoder| {
        let target = at1VkDeviceCreateTexture(device, &At1VkTextureDescriptor {
            size: extent, format: At1VkTextureFormat_RGBA8Unorm, mipLevelCount: 1,
            usage: At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc, ..Default::default()
        });
        let output = at1VkDeviceCreateBuffer(device, &At1VkBufferDescriptor {
            size: 64, usage: At1VkBufferUsage_CopyDst, memory: At1VkMemory_Readback, ..Default::default()
        });
        assert!(!target.is_null() && !output.is_null());
        for (index, group) in [peer, blue_group, half_group, whole_group].into_iter().enumerate() {
            let attachment = At1VkRenderPassColorAttachment {
                view: target, loadOp: At1VkLoadOp_Clear, storeOp: At1VkStoreOp_Store, ..Default::default()
            };
            let pass = at1VkEncoderBeginRenderPass(encoder, &At1VkRenderPassDescriptor {
                colorAttachmentCount: 1, colorAttachments: &attachment, ..Default::default()
            });
            at1VkRenderPassSetPipeline(pass, pipeline);
            at1VkRenderPassSetDescriptorSet(pass, 0, group, 0, ptr::null());
            at1VkRenderPassDraw(pass, 3, 1, 0, 0);
            at1VkRenderPassEnd(pass);
            at1VkEncoderCopyTextureToBuffer(encoder, &At1VkTexelCopyTextureInfo {
                texture: target, ..Default::default()
            }, &At1VkTexelCopyBufferInfo {
                buffer: output, layout: At1VkTexelCopyBufferLayout {
                    offset: (index * 16) as u64, bytesPerRow: 8, rowsPerImage: 2, ..Default::default()
                }
            }, &extent);
        }
        at1VkTextureRelease(target);
        output
    }, || {
        at1VkRenderPipelineRelease(pipeline);
        for group in [peer, blue_group, half_group, whole_group] { at1VkDescriptorSetRelease(group); }
        at1VkTextureRelease(red);
        at1VkTextureRelease(blue);
        at1VkSamplerRelease(sampler);
        at1VkBufferRelease(tint);
    });
    for (index, expected) in [[255, 0, 0, 255], [0, 0, 255, 255], [128, 0, 0, 128], [255, 0, 0, 255]]
        .iter().enumerate() {
        for pixel in pixels[index * 16..index * 16 + 16].chunks_exact(4) {
            assert_eq!(pixel, expected, "descriptor admission image {index}");
        }
    }
    assert!(weak_group.upgrade().is_none(), "retirement releases shared descriptor leases");
    assert!(weak_texture.upgrade().is_none(), "weak identity keys must not pin texture resources");
}
