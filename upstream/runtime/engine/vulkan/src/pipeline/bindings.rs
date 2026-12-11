//! A layout compiles descriptor admission once. Immutable binding tuples share
//! one live descriptor set; new tuples validate their resources and fill the
//! same native update template without rebuilding VkWriteDescriptorSet arrays.
use super::*;
use declarations::LiveDeclarations;
use smallvec::SmallVec;

#[derive(Clone, Copy)]
pub(super) enum BindingRule {
    Buffer { usage: u32, alignment: u64, limit: u64, dynamic: bool },
    Image { usage: u32, local: bool },
    Sampler,
}
impl BindingRule {
    fn identity(self, input: &At1VkDescriptorSetEntry) -> (usize, u64, u64) {
        match self {
            Self::Buffer { .. } => (input.buffer as usize, input.offset, input.size),
            Self::Image { .. } => (input.textureView as usize, 0, 0),
            Self::Sampler => (input.sampler as usize, 0, 0),
        }
    }
}

pub(super) fn compile_bindings(device: &Device, entries: &[At1VkDescriptorSetLayoutEntry])
    -> Result<Vec<BindingRule>, String> {
    let limits = &device.adapter.properties.limits;
    entries.iter().map(|entry| Ok(match vk::DescriptorType::from_raw(entry.type_ as i32) {
        vk::DescriptorType::UNIFORM_BUFFER | vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC => BindingRule::Buffer {
            usage: At1VkBufferUsage_Uniform,
            alignment: limits.min_uniform_buffer_offset_alignment.max(1),
            limit: u64::from(limits.max_uniform_buffer_range),
            dynamic: entry.type_ == At1VkDescriptor_DynamicUniformBuffer,
        },
        vk::DescriptorType::STORAGE_BUFFER | vk::DescriptorType::STORAGE_BUFFER_DYNAMIC => BindingRule::Buffer {
            usage: At1VkBufferUsage_Storage,
            alignment: limits.min_storage_buffer_offset_alignment.max(1),
            limit: u64::from(limits.max_storage_buffer_range),
            dynamic: entry.type_ == At1VkDescriptor_DynamicStorageBuffer,
        },
        vk::DescriptorType::SAMPLED_IMAGE => BindingRule::Image { usage: At1VkTextureUsage_TextureBinding, local: false },
        vk::DescriptorType::STORAGE_IMAGE => BindingRule::Image { usage: At1VkTextureUsage_StorageBinding, local: false },
        vk::DescriptorType::INPUT_ATTACHMENT => BindingRule::Image { usage: At1VkTextureUsage_InputAttachment, local: true },
        vk::DescriptorType::SAMPLER => BindingRule::Sampler,
        _ => return Err("unsupported native descriptor type".into()),
    })).collect()
}

// Both Vulkan info records are C structs containing no host pointers. Every
// template entry reads precisely its initialized union member at this stride.
#[repr(C)]
#[derive(Clone, Copy)]
union DescriptorValue {
    buffer: vk::DescriptorBufferInfo,
    image: vk::DescriptorImageInfo,
}

type BindingKey = SmallVec<[(usize, u64, u64); 8]>;
pub(super) struct BindingPlan {
    rules: Vec<BindingRule>,
    update: Option<vk::DescriptorUpdateTemplate>,
    admitted: LiveDeclarations<BindingKey, DescriptorSet>,
}
impl BindingPlan {
    pub(super) unsafe fn new(device: &Device, raw: vk::DescriptorSetLayout,
        entries: &[At1VkDescriptorSetLayoutEntry], rules: Vec<BindingRule>) -> Result<Self, String> {
        let update = if entries.is_empty() { None } else {
            let stride = std::mem::size_of::<DescriptorValue>();
            let mappings: Vec<_> = entries.iter().enumerate().map(|(index, entry)|
                vk::DescriptorUpdateTemplateEntry::default().dst_binding(entry.binding)
                    .descriptor_count(1).descriptor_type(vk::DescriptorType::from_raw(entry.type_ as i32))
                    .offset(index * stride).stride(stride)).collect();
            Some(device.raw.create_descriptor_update_template(&vk::DescriptorUpdateTemplateCreateInfo::default()
                .template_type(vk::DescriptorUpdateTemplateType::DESCRIPTOR_SET)
                .descriptor_set_layout(raw).descriptor_update_entries(&mappings), None)
                .map_err(|error| format!("Vulkan descriptor update program: {error}"))?)
        };
        Ok(Self { rules, update, admitted: LiveDeclarations::default() })
    }

    pub(super) unsafe fn destroy(&mut self, device: &Device) {
        if let Some(update) = self.update.take() { device.raw.destroy_descriptor_update_template(update, None); }
    }

    unsafe fn admit(&self, layout: &Arc<DescriptorSetLayout>, inputs: &[At1VkDescriptorSetEntry])
        -> Result<Arc<DescriptorSet>, String> {
        if inputs.len() != layout.entries.len() { return Err("descriptor count differs from layout".into()); }
        let mut source: SmallVec<[&At1VkDescriptorSetEntry; 16]> = inputs.iter().collect();
        // Most owners already publish their declared order. Only unordered
        // external input needs sorting; the key never contains padding bytes.
        if !source.is_sorted_by_key(|input| input.binding) { source.sort_unstable_by_key(|input| input.binding); }
        if source.iter().zip(&layout.entries).any(|(input, entry)| input.binding != entry.binding) {
            return Err("descriptor binding numbers differ from layout".into());
        }
        let key = self.rules.iter().zip(&source).map(|(&rule, input)| rule.identity(input)).collect();
        // A live admitted descriptor pins every resource whose address enters
        // its key. A dead weak entry cannot match a reused address. Hits reuse
        // that exact immutable admission, not a mutable native set or view.
        self.admitted.get_or_create(key, || self.materialize(layout, &source))
    }

    unsafe fn materialize(&self, layout: &Arc<DescriptorSetLayout>, source: &[&At1VkDescriptorSetEntry])
        -> Result<Arc<DescriptorSet>, String> {
        let device = &layout.device;
        let mut resources = Vec::with_capacity(source.len());
        let mut dynamic = Vec::new();
        let mut values: SmallVec<[DescriptorValue; 16]> = SmallVec::with_capacity(source.len());
        for (&rule, input) in self.rules.iter().zip(source) {
            values.push(match rule {
                BindingRule::Buffer { usage, alignment, limit, dynamic: is_dynamic } => {
                    if input.buffer.is_null() { return Err("buffer descriptor is null".into()); }
                    let buffer = clone_handle::<Buffer, _>(input.buffer);
                    same_device(device, &buffer.device)?;
                    let size = if input.size == u64::MAX {
                        buffer.size.checked_sub(input.offset).ok_or("buffer offset exceeds size")?
                    } else { input.size };
                    if size == 0 || input.offset.checked_add(size).is_none_or(|end| end > buffer.size) {
                        return Err("buffer descriptor exceeds its resource".into());
                    }
                    if buffer.usage & usage == 0 || input.offset % alignment != 0 || size > limit {
                        return Err("buffer descriptor usage, alignment or range limit mismatch".into());
                    }
                    if is_dynamic { dynamic.push((input.offset, size, buffer.size, alignment)); }
                    let info = vk::DescriptorBufferInfo::default().buffer(buffer.raw).offset(input.offset).range(size);
                    resources.push(BindingResource::Buffer(buffer));
                    DescriptorValue { buffer: info }
                }
                BindingRule::Image { usage, local } => {
                    if input.textureView.is_null() { return Err("image descriptor is null".into()); }
                    let view = clone_handle::<Texture, _>(input.textureView);
                    same_device(device, &view.device)?;
                    if view.usage & usage == 0 { return Err("image usage does not permit the requested descriptor".into()); }
                    let image_layout = if local { vk::ImageLayout::RENDERING_LOCAL_READ_KHR } else { view.boundary().layout };
                    let info = vk::DescriptorImageInfo::default().image_view(view.image_view()).image_layout(image_layout);
                    resources.push(BindingResource::Texture(view));
                    DescriptorValue { image: info }
                }
                BindingRule::Sampler => {
                    if input.sampler.is_null() { return Err("sampler descriptor is null".into()); }
                    let sampler = clone_handle::<Sampler, _>(input.sampler);
                    same_device(device, &sampler.device)?;
                    let info = vk::DescriptorImageInfo::default().sampler(sampler.raw);
                    resources.push(BindingResource::Sampler(sampler));
                    DescriptorValue { image: info }
                }
            });
        }
        // The layout pool returns only unallocated or fully retired sets.
        // A cache hit never reaches this write or mutates a submitted binding.
        let raw = layout.allocate()?;
        if let Some(update) = self.update {
            device.raw.update_descriptor_set_with_template(raw, update, values.as_ptr().cast());
        }
        device.counters.descriptor_sets.fetch_add(1, Ordering::Relaxed);
        Ok(Arc::new(DescriptorSet { device: device.clone(), raw, layout: layout.clone(), resources, dynamic }))
    }
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateDescriptorSet(device: At1VkDevice,
    descriptor: *const At1VkDescriptorSetDescriptor) -> At1VkDescriptorSet {
    if device.is_null() { return ptr::null_mut(); }
    let device = clone_handle::<Device, _>(device);
    created(&device, (|| {
        let desc = descriptor.as_ref().ok_or("null bind group descriptor")?;
        if desc.layout.is_null() { return Err("descriptor layout is required".into()); }
        if desc.entryCount > isize::MAX as usize / std::mem::size_of::<At1VkDescriptorSetEntry>()
            || (desc.entryCount != 0 && (desc.entries.is_null() || !desc.entries.is_aligned())) {
            return Err("invalid native descriptor entry range".into());
        }
        let layout = clone_handle::<DescriptorSetLayout, _>(desc.layout);
        same_device(&device, &layout.device)?;
        layout.binding_plan.admit(&layout, slice(desc.entries, desc.entryCount))
    })())
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDescriptorSetLayoutGetWorkCounts(handle: At1VkDescriptorSetLayout,
    out: *mut At1VkDescriptorWorkCounts) -> At1VkBool {
    if handle.is_null() || out.is_null() { return 0; }
    let layout = ref_handle::<DescriptorSetLayout, _>(handle);
    let counts = layout.binding_plan.admitted.counts();
    *out = At1VkDescriptorWorkCounts {
        requests: counts.requests, reused: counts.reused, materializations: counts.created, failures: counts.failed,
        nativeUpdates: if layout.entries.is_empty() { 0 } else { counts.created },
    };
    1
}
