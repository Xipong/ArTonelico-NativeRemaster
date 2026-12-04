//! Native Vulkan descriptors and pipelines. WGSL is parsed once; each selected
//! entry/override variant is emitted once and shared across fixed-function PSOs.
use crate::ffi::*;
use crate::*;
use ash::vk::{self, TaggedStructure};
use naga::back::{spv, PipelineConstants};
use std::{collections::BTreeMap, ffi::CString, ptr, sync::OnceLock};

type ShaderBindings = Vec<(u32, At1HalBindGroupLayoutEntry)>;
type UsedBindings = Vec<(usize, Vec<usize>)>;
type StageConstants = Vec<(String, u64)>;
struct ShaderEntry {
    name: String,
    stage: naga::ShaderStage,
    bindings: Result<ShaderBindings, String>,
    // Owned by the caller's WGSL module. On a device without maintenance5,
    // each specialized entry also caches its native shader module, avoiding
    // repeated driver-object creation for fixed-function pipeline variants.
    spirv: Mutex<BTreeMap<StageConstants, Arc<OnceLock<Result<Arc<ShaderBinary>, String>>>>>,
}
struct ShaderBinary {
    words: Box<[u32]>,
    module: Option<NativeShaderModule>,
}
struct NativeShaderModule {
    device: Arc<Device>,
    raw: vk::ShaderModule,
}
impl Drop for NativeShaderModule {
    fn drop(&mut self) {
        unsafe { self.device.raw.destroy_shader_module(self.raw, None) }
    }
}
impl ShaderBinary {
    fn stage<'a>(
        &'a self,
        stage: vk::ShaderStageFlags,
        name: &'a std::ffi::CStr,
        inline: &'a mut vk::ShaderModuleCreateInfo<'a>,
    ) -> vk::PipelineShaderStageCreateInfo<'a> {
        let info = vk::PipelineShaderStageCreateInfo::default()
            .stage(stage)
            .name(name);
        if let Some(module) = &self.module {
            info.module(module.raw)
        } else {
            *inline = vk::ShaderModuleCreateInfo::default().code(&self.words);
            info.push(inline)
        }
    }
}
pub(crate) struct ShaderModule {
    pub device: Arc<Device>,
    source: interlock::Shader,
    ordered_fragment: bool,
    entries: Vec<ShaderEntry>,
}
struct DescriptorPage {
    raw: vk::DescriptorPool,
    free: u32,
}
pub(crate) struct BindGroupLayout {
    pub device: Arc<Device>,
    pub raw: vk::DescriptorSetLayout,
    pub entries: Vec<At1HalBindGroupLayoutEntry>,
    pools: Mutex<Vec<DescriptorPage>>,
}
pub(crate) struct PipelineLayout {
    pub device: Arc<Device>,
    pub raw: vk::PipelineLayout,
    pub groups: Vec<Arc<BindGroupLayout>>,
    pub push_constant_bytes: u32,
}
pub(crate) struct BindGroup {
    pub device: Arc<Device>,
    pub raw: vk::DescriptorSet,
    pub layout: Arc<BindGroupLayout>,
    pool: vk::DescriptorPool,
    buffers: Vec<(Arc<Buffer>, vk::PipelineStageFlags2, vk::AccessFlags2)>,
    textures: Vec<(
        Arc<TextureView>,
        vk::PipelineStageFlags2,
        vk::AccessFlags2,
        vk::ImageLayout,
    )>,
    samplers: Vec<Arc<Sampler>>,
    resources: Vec<BindingResource>,
    /// Dynamic buffer bounds in ascending binding-number order.
    pub dynamic: Vec<(u64, u64, u64, u64)>,
}
enum BindingResource {
    Buffer(usize),
    Texture(usize),
    Sampler,
}
pub(crate) enum BindingResourceRef<'a> {
    Buffer(&'a Arc<Buffer>, vk::PipelineStageFlags2, vk::AccessFlags2),
    Texture(
        &'a Arc<TextureView>,
        vk::PipelineStageFlags2,
        vk::AccessFlags2,
        vk::ImageLayout,
    ),
}
impl BindGroup {
    pub fn dependencies<'a>(
        &'a self,
        positions: &'a [usize],
    ) -> impl Iterator<Item = BindingResourceRef<'a>> + 'a {
        positions
            .iter()
            .filter_map(|&position| match self.resources[position] {
                BindingResource::Buffer(index) => {
                    let (buffer, stage, access) = &self.buffers[index];
                    Some(BindingResourceRef::Buffer(buffer, *stage, *access))
                }
                BindingResource::Texture(index) => {
                    let (view, stage, access, layout) = &self.textures[index];
                    Some(BindingResourceRef::Texture(view, *stage, *access, *layout))
                }
                BindingResource::Sampler => None,
            })
    }
}
pub(crate) struct ComputePipeline {
    pub device: Arc<Device>,
    pub raw: vk::Pipeline,
    pub layout: Arc<PipelineLayout>,
    pub used_bindings: UsedBindings,
    pub used_groups: u64,
}
pub(crate) struct RenderProgram {
    pub device: Arc<Device>,
    pub raw: vk::Pipeline,
    pub layout: Arc<PipelineLayout>,
    pub used_bindings: UsedBindings,
    pub used_groups: u64,
    pub used_vertex_slots: u32,
    pub color_formats: Vec<vk::Format>,
    pub depth_format: Option<vk::Format>,
    pub sample_count: u32,
}

#[derive(Clone)]
pub(crate) struct RasterState {
    pub parameters: [u32; AT1_HAL_RASTER_PARAMETER_WORDS as usize],
    pub depth_test: bool,
    pub depth_write: bool,
    pub depth_compare: vk::CompareOp,
    pub blend_enable: Vec<vk::Bool32>,
    pub blend_equations: Vec<vk::ColorBlendEquationEXT>,
    pub write_masks: Vec<vk::ColorComponentFlags>,
}
impl RasterState {
    fn new(
        colors: &[vk::PipelineColorBlendAttachmentState],
        depth: &vk::PipelineDepthStencilStateCreateInfo,
    ) -> Self {
        let mut parameters = [0; AT1_HAL_RASTER_PARAMETER_WORDS as usize];
        parameters[16] = 4; // Generic authored vertex path; every material sets its own value.
        Self {
            parameters,
            depth_test: depth.depth_test_enable != 0,
            depth_write: depth.depth_write_enable != 0,
            depth_compare: depth.depth_compare_op,
            blend_enable: colors.iter().map(|c| c.blend_enable).collect(),
            blend_equations: colors
                .iter()
                .map(|c| vk::ColorBlendEquationEXT {
                    src_color_blend_factor: c.src_color_blend_factor,
                    dst_color_blend_factor: c.dst_color_blend_factor,
                    color_blend_op: c.color_blend_op,
                    src_alpha_blend_factor: c.src_alpha_blend_factor,
                    dst_alpha_blend_factor: c.dst_alpha_blend_factor,
                    alpha_blend_op: c.alpha_blend_op,
                })
                .collect(),
            write_masks: colors.iter().map(|c| c.color_write_mask).collect(),
        }
    }
}
pub(crate) struct RenderPipeline {
    pub program: Arc<RenderProgram>,
    pub raster: Option<RasterState>,
}
impl std::ops::Deref for RenderPipeline {
    type Target = RenderProgram;
    fn deref(&self) -> &RenderProgram {
        &self.program
    }
}
impl Drop for RenderProgram {
    fn drop(&mut self) {
        unsafe {
            self.device.raw.destroy_pipeline(self.raw, None);
        }
    }
}

macro_rules! reference_api {
    ($ty:ident, $release:ident, $handle:ty $(,$add:ident)?) => {
        #[no_mangle]
        pub unsafe extern "C" fn $release(handle: $handle) { release::<$ty,_>(handle); }
        $(#[no_mangle]
        pub unsafe extern "C" fn $add(handle: $handle) { add_ref::<$ty,_>(handle); })?
    };
}
reference_api!(ShaderModule, at1HalShaderModuleRelease, At1HalShaderModule);
reference_api!(
    BindGroupLayout,
    at1HalBindGroupLayoutRelease,
    At1HalBindGroupLayout
);
reference_api!(
    PipelineLayout,
    at1HalPipelineLayoutRelease,
    At1HalPipelineLayout
);
reference_api!(
    BindGroup,
    at1HalBindGroupRelease,
    At1HalBindGroup,
    at1HalBindGroupAddRef
);
reference_api!(
    ComputePipeline,
    at1HalComputePipelineRelease,
    At1HalComputePipeline,
    at1HalComputePipelineAddRef
);
reference_api!(
    RenderPipeline,
    at1HalRenderPipelineRelease,
    At1HalRenderPipeline,
    at1HalRenderPipelineAddRef
);

impl Drop for ShaderModule {
    fn drop(&mut self) {
        self.device
            .counters
            .shader_modules
            .fetch_sub(1, Ordering::Relaxed);
    }
}
impl Drop for BindGroupLayout {
    fn drop(&mut self) {
        unsafe {
            for page in self.pools.get_mut().drain(..) {
                self.device.raw.destroy_descriptor_pool(page.raw, None);
            }
            self.device
                .raw
                .destroy_descriptor_set_layout(self.raw, None);
            self.device
                .counters
                .bind_group_layouts
                .fetch_sub(1, Ordering::Relaxed);
        }
    }
}
impl Drop for PipelineLayout {
    fn drop(&mut self) {
        unsafe {
            self.device.raw.destroy_pipeline_layout(self.raw, None);
            self.device
                .counters
                .pipeline_layouts
                .fetch_sub(1, Ordering::Relaxed);
        }
    }
}
impl Drop for BindGroup {
    fn drop(&mut self) {
        unsafe {
            let mut pools = self.layout.pools.lock();
            if self
                .device
                .raw
                .free_descriptor_sets(self.pool, &[self.raw])
                .is_ok()
            {
                if let Some(page) = pools.iter_mut().find(|p| p.raw == self.pool) {
                    page.free += 1;
                }
            }
            self.device
                .counters
                .bind_groups
                .fetch_sub(1, Ordering::Relaxed);
        }
    }
}
impl Drop for ComputePipeline {
    fn drop(&mut self) {
        unsafe {
            self.device.raw.destroy_pipeline(self.raw, None);
            self.device
                .counters
                .compute_pipelines
                .fetch_sub(1, Ordering::Relaxed);
        }
    }
}
impl Drop for RenderPipeline {
    fn drop(&mut self) {
        self.device
            .counters
            .render_pipelines
            .fetch_sub(1, Ordering::Relaxed);
    }
}

fn created<T, H>(device: &Device, result: Result<Arc<T>, String>) -> *mut H {
    match result {
        Ok(value) => arc_handle(value),
        Err(error) => {
            device.report_error(At1HalErrorType_Validation, &error);
            ptr::null_mut()
        }
    }
}
fn same_device(device: &Arc<Device>, other: &Arc<Device>) -> Result<(), String> {
    if Arc::ptr_eq(device, other) {
        Ok(())
    } else {
        Err("resource belongs to a different device".into())
    }
}
fn naga_capabilities(device: &Device) -> naga::valid::Capabilities {
    use naga::valid::Capabilities as C;
    let mut caps = C::SHADER_FLOAT16_IN_FLOAT32 | C::IMMEDIATES;
    if device.vk_features.sample_rate_shading != 0 {
        caps |= C::MULTISAMPLED_SHADING;
    }
    if device.has_feature(At1HalFeatureName_DualSourceBlending) {
        caps |= C::DUAL_SOURCE_BLENDING;
    }
    if device.has_feature(At1HalFeatureName_PrimitiveIndex) {
        caps |= C::PRIMITIVE_INDEX;
    }
    caps
}
unsafe fn create_shader(
    device: Arc<Device>,
    descriptor: *const At1HalShaderModuleDescriptor,
) -> Result<Arc<ShaderModule>, String> {
    let desc = descriptor.as_ref().ok_or("null shader descriptor")?;
    let source = str_view(desc.code);
    let module = naga::front::wgsl::parse_str(&source).map_err(|e| e.emit_to_string(&source))?;
    let info = naga::valid::Validator::new(
        naga::valid::ValidationFlags::all(),
        naga_capabilities(&device),
    )
    .validate(&module)
    .map_err(|e| e.emit_to_string(&source))?;
    let entries = module
        .entry_points
        .iter()
        .enumerate()
        .map(|(index, entry)| ShaderEntry {
            name: entry.name.clone(),
            stage: entry.stage,
            bindings: reflect(&module, info.get_entry_point(index), entry.stage),
            spirv: Mutex::new(BTreeMap::new()),
        })
        .collect();
    device
        .counters
        .shader_modules
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(ShaderModule {
        device,
        source: interlock::Shader { module, info },
        entries,
        ordered_fragment: false,
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalCompileShader(
    device: At1HalDevice,
    descriptor: *const At1HalShaderModuleDescriptor,
) -> At1HalShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(&device, create_shader(device.clone(), descriptor))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalCompileOrderedFragmentShader(
    device: At1HalDevice,
    descriptor: *const At1HalShaderModuleDescriptor,
    entry: At1HalStringView,
) -> At1HalShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            if !device.ordered_fragment_interlock {
                return Err("ordered fragment interlock is unavailable".into());
            }
            let desc = descriptor.as_ref().ok_or("null shader descriptor")?;
            let source = str_view(desc.code);
            let name = str_view(entry);
            let (ordered, index) =
                interlock::Shader::parse(&source, &name, naga_capabilities(&device))?;
            let bindings = reflect(
                &ordered.module,
                ordered.info.get_entry_point(index),
                naga::ShaderStage::Fragment,
            );
            device
                .counters
                .shader_modules
                .fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(ShaderModule {
                device: device.clone(),
                source: ordered,
                ordered_fragment: true,
                entries: vec![ShaderEntry {
                    name,
                    stage: naga::ShaderStage::Fragment,
                    bindings,
                    spirv: Mutex::new(BTreeMap::new()),
                }],
            }))
        })(),
    )
}

impl BindGroupLayout {
    /// Vulkan set compatibility includes stages, types and binding numbers.
    pub fn compatible(&self, other: &Self) -> bool {
        self.entries.len() == other.entries.len()
            && self.entries.iter().zip(&other.entries).all(|(a, b)| {
                a.binding == b.binding
                    && a.visibility == b.visibility
                    && convert::descriptor_type(a).ok() == convert::descriptor_type(b).ok()
            })
    }
    unsafe fn allocate(&self) -> Result<(vk::DescriptorPool, vk::DescriptorSet), String> {
        const SETS: u32 = 64;
        let layouts = [self.raw];
        let mut pools = self.pools.lock();
        for page in pools.iter_mut().filter(|p| p.free != 0) {
            let info = vk::DescriptorSetAllocateInfo::default()
                .descriptor_pool(page.raw)
                .set_layouts(&layouts);
            match self.device.raw.allocate_descriptor_sets(&info) {
                Ok(sets) => {
                    page.free -= 1;
                    return Ok((page.raw, sets[0]));
                }
                Err(vk::Result::ERROR_OUT_OF_POOL_MEMORY | vk::Result::ERROR_FRAGMENTED_POOL) => {
                    page.free = 0
                }
                Err(e) => return Err(format!("Vulkan descriptor allocation: {e}")),
            }
        }
        let mut counts = BTreeMap::<i32, u32>::new();
        for entry in &self.entries {
            *counts
                .entry(convert::descriptor_type(entry)?.as_raw())
                .or_default() += SETS;
        }
        let sizes: Vec<_> = counts
            .into_iter()
            .map(|(ty, count)| vk::DescriptorPoolSize {
                ty: vk::DescriptorType::from_raw(ty),
                descriptor_count: count,
            })
            .collect();
        let info = vk::DescriptorPoolCreateInfo::default()
            .max_sets(SETS)
            .pool_sizes(&sizes)
            .flags(vk::DescriptorPoolCreateFlags::FREE_DESCRIPTOR_SET);
        let pool = self
            .device
            .raw
            .create_descriptor_pool(&info, None)
            .map_err(|e| format!("Vulkan descriptor pool: {e}"))?;
        let info = vk::DescriptorSetAllocateInfo::default()
            .descriptor_pool(pool)
            .set_layouts(&layouts);
        match self.device.raw.allocate_descriptor_sets(&info) {
            Ok(sets) => {
                pools.push(DescriptorPage {
                    raw: pool,
                    free: SETS - 1,
                });
                Ok((pool, sets[0]))
            }
            Err(e) => {
                self.device.raw.destroy_descriptor_pool(pool, None);
                Err(format!("Vulkan descriptor allocation: {e}"))
            }
        }
    }
}
fn normalize_binding(entry: &mut At1HalBindGroupLayoutEntry) -> Result<(), String> {
    let types = usize::from(entry.buffer.type_ != At1HalBufferBindingType_BindingNotUsed)
        + usize::from(entry.sampler.type_ != At1HalSamplerBindingType_BindingNotUsed)
        + usize::from(entry.texture.sampleType != At1HalTextureSampleType_BindingNotUsed)
        + usize::from(entry.storageTexture.access != At1HalStorageTextureAccess_BindingNotUsed);
    if types != 1 || entry.visibility == 0 || entry.visibility & !7 != 0 {
        return Err(
            "descriptor binding requires one resource type and valid stage visibility".into(),
        );
    }
    if entry.buffer.type_ == At1HalBufferBindingType_Undefined {
        entry.buffer.type_ = At1HalBufferBindingType_Uniform;
    }
    if entry.sampler.type_ == At1HalSamplerBindingType_Undefined {
        entry.sampler.type_ = At1HalSamplerBindingType_Filtering;
    }
    if entry.texture.sampleType == At1HalTextureSampleType_Undefined {
        entry.texture.sampleType = At1HalTextureSampleType_Float;
    }
    if entry.texture.sampleType != At1HalTextureSampleType_BindingNotUsed
        && entry.texture.viewDimension == At1HalTextureViewDimension_Undefined
    {
        entry.texture.viewDimension = At1HalTextureViewDimension_2D;
    }
    if entry.storageTexture.access == At1HalStorageTextureAccess_Undefined {
        entry.storageTexture.access = At1HalStorageTextureAccess_WriteOnly;
    }
    if entry.storageTexture.access != At1HalStorageTextureAccess_BindingNotUsed {
        if convert::format(entry.storageTexture.format).is_none() {
            return Err("unsupported storage image format".into());
        }
        if entry.storageTexture.viewDimension == At1HalTextureViewDimension_Undefined {
            entry.storageTexture.viewDimension = At1HalTextureViewDimension_2D;
        }
    }
    Ok(())
}

unsafe fn make_bgl(
    device: Arc<Device>,
    mut entries: Vec<At1HalBindGroupLayoutEntry>,
) -> Result<Arc<BindGroupLayout>, String> {
    for entry in &mut entries {
        normalize_binding(entry)?;
    }
    entries.sort_unstable_by_key(|e| e.binding);
    if entries.windows(2).any(|p| p[0].binding == p[1].binding) {
        return Err("duplicate descriptor binding".into());
    }
    if entries.len() > device.limits.maxBindingsPerBindGroup as usize {
        return Err("descriptor layout exceeds device limit".into());
    }
    let bindings = entries
        .iter()
        .map(|e| {
            Ok(vk::DescriptorSetLayoutBinding::default()
                .binding(e.binding)
                .descriptor_type(convert::descriptor_type(e)?)
                .descriptor_count(1)
                .stage_flags(convert::shader_stages(e.visibility)))
        })
        .collect::<Result<Vec<_>, String>>()?;
    let raw = device
        .raw
        .create_descriptor_set_layout(
            &vk::DescriptorSetLayoutCreateInfo::default().bindings(&bindings),
            None,
        )
        .map_err(|e| format!("Vulkan descriptor layout: {e}"))?;
    device
        .counters
        .bind_group_layouts
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(BindGroupLayout {
        device,
        raw,
        entries,
        pools: Mutex::new(Vec::new()),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateBindGroupLayout(
    device: At1HalDevice,
    descriptor: *const At1HalBindGroupLayoutDescriptor,
) -> At1HalBindGroupLayout {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null bind group layout descriptor")?;
            make_bgl(
                device.clone(),
                slice(desc.entries, desc.entryCount).to_vec(),
            )
        })(),
    )
}
unsafe fn make_layout(
    device: Arc<Device>,
    groups: Vec<Arc<BindGroupLayout>>,
    push_constant_bytes: u32,
) -> Result<Arc<PipelineLayout>, String> {
    if groups.len() > device.limits.maxBindGroups.min(64) as usize {
        return Err("pipeline layout exceeds descriptor-set limit".into());
    }
    for group in &groups {
        same_device(&device, &group.device)?;
    }
    if push_constant_bytes % 4 != 0
        || push_constant_bytes > device.adapter.properties.limits.max_push_constants_size
    {
        return Err("invalid native push constant range".into());
    }
    let ranges = [vk::PushConstantRange::default()
        .stage_flags(vk::ShaderStageFlags::VERTEX | vk::ShaderStageFlags::FRAGMENT)
        .size(push_constant_bytes)];
    let raw_groups: Vec<_> = groups.iter().map(|g| g.raw).collect();
    let raw = device
        .raw
        .create_pipeline_layout(
            &vk::PipelineLayoutCreateInfo::default()
                .set_layouts(&raw_groups)
                .push_constant_ranges(if push_constant_bytes == 0 {
                    &[]
                } else {
                    &ranges
                }),
            None,
        )
        .map_err(|e| format!("Vulkan pipeline layout: {e}"))?;
    device
        .counters
        .pipeline_layouts
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(PipelineLayout {
        device,
        raw,
        groups,
        push_constant_bytes,
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreatePipelineLayout(
    device: At1HalDevice,
    descriptor: *const At1HalPipelineLayoutDescriptor,
) -> At1HalPipelineLayout {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null pipeline layout descriptor")?;
            let groups = slice(desc.bindGroupLayouts, desc.bindGroupLayoutCount)
                .iter()
                .map(|&h| {
                    if h.is_null() {
                        Err("null descriptor set layout".to_owned())
                    } else {
                        Ok(clone_handle::<BindGroupLayout, _>(h))
                    }
                })
                .collect::<Result<Vec<_>, _>>()?;
            make_layout(device.clone(), groups, desc.pushConstantBytes)
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateBindGroup(
    device: At1HalDevice,
    descriptor: *const At1HalBindGroupDescriptor,
) -> At1HalBindGroup {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor.as_ref().ok_or("null bind group descriptor")?;
            if desc.layout.is_null() {
                return Err("descriptor layout is required".into());
            }
            let layout = clone_handle::<BindGroupLayout, _>(desc.layout);
            same_device(&device, &layout.device)?;
            let mut source: Vec<_> = slice(desc.entries, desc.entryCount).iter().collect();
            source.sort_unstable_by_key(|e| e.binding);
            if source.len() != layout.entries.len() {
                return Err("descriptor count differs from layout".into());
            }
            let (mut buffers, mut textures, mut samplers, mut resources, mut dynamic) =
                (Vec::new(), Vec::new(), Vec::new(), Vec::new(), Vec::new());
            let mut buffer_infos = Vec::new();
            let mut image_infos = Vec::new();
            // Values are stored first so pointers in VkWriteDescriptorSet stay
            // stable when all the writes are assembled in a second pass.
            let mut writes_data = Vec::new();
            for (input, binding) in source.iter().zip(&layout.entries) {
                if input.binding != binding.binding {
                    return Err("descriptor binding numbers differ from layout".into());
                }
                let ty = convert::descriptor_type(binding)?;
                let stage = convert::pipeline_stages(binding.visibility);
                let (is_buffer, index) = match ty {
                    vk::DescriptorType::UNIFORM_BUFFER
                    | vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC
                    | vk::DescriptorType::STORAGE_BUFFER
                    | vk::DescriptorType::STORAGE_BUFFER_DYNAMIC => {
                        if input.buffer.is_null() {
                            return Err("buffer descriptor is null".into());
                        }
                        let buffer = clone_handle::<Buffer, _>(input.buffer);
                        same_device(&device, &buffer.device)?;
                        let size = if input.size == u64::MAX {
                            buffer
                                .size
                                .checked_sub(input.offset)
                                .ok_or("buffer offset exceeds size")?
                        } else {
                            input.size
                        };
                        if size == 0
                            || input
                                .offset
                                .checked_add(size)
                                .filter(|&end| end <= buffer.size)
                                .is_none()
                        {
                            return Err("buffer descriptor exceeds its resource".into());
                        }
                        if size < binding.buffer.minBindingSize {
                            return Err("buffer descriptor smaller than layout minimum".into());
                        }
                        let uniform = matches!(
                            ty,
                            vk::DescriptorType::UNIFORM_BUFFER
                                | vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC
                        );
                        let required = if uniform {
                            At1HalBufferUsage_Uniform
                        } else {
                            At1HalBufferUsage_Storage
                        };
                        let alignment = u64::from(if uniform {
                            device.limits.minUniformBufferOffsetAlignment
                        } else {
                            device.limits.minStorageBufferOffsetAlignment
                        })
                        .max(1);
                        let limit = if uniform {
                            device.limits.maxUniformBufferBindingSize
                        } else {
                            device.limits.maxStorageBufferBindingSize
                        };
                        if buffer.usage & required == 0
                            || input.offset % alignment != 0
                            || size > limit
                        {
                            return Err(
                                "buffer descriptor usage, alignment or range limit mismatch".into(),
                            );
                        }
                        if binding.buffer.hasDynamicOffset != 0 {
                            dynamic.push((input.offset, size, buffer.size, alignment));
                        }
                        let access = if uniform {
                            vk::AccessFlags2::UNIFORM_READ
                        } else if binding.buffer.type_ == At1HalBufferBindingType_ReadOnlyStorage {
                            vk::AccessFlags2::SHADER_STORAGE_READ
                        } else {
                            vk::AccessFlags2::SHADER_STORAGE_READ
                                | vk::AccessFlags2::SHADER_STORAGE_WRITE
                        };
                        resources.push(BindingResource::Buffer(buffers.len()));
                        buffers.push((buffer.clone(), stage, access));
                        let index = buffer_infos.len();
                        buffer_infos.push(
                            vk::DescriptorBufferInfo::default()
                                .buffer(buffer.raw)
                                .offset(input.offset)
                                .range(size),
                        );
                        (true, index)
                    }
                    vk::DescriptorType::SAMPLER => {
                        if input.sampler.is_null() {
                            return Err("sampler descriptor is null".into());
                        }
                        let sampler = clone_handle::<Sampler, _>(input.sampler);
                        same_device(&device, &sampler.device)?;
                        resources.push(BindingResource::Sampler);
                        let index = image_infos.len();
                        image_infos.push(vk::DescriptorImageInfo::default().sampler(sampler.raw));
                        samplers.push(sampler);
                        (false, index)
                    }
                    vk::DescriptorType::SAMPLED_IMAGE | vk::DescriptorType::STORAGE_IMAGE => {
                        if input.textureView.is_null() {
                            return Err("image descriptor is null".into());
                        }
                        let view = clone_handle::<TextureView, _>(input.textureView);
                        same_device(&device, &view.texture.device)?;
                        let storage = ty == vk::DescriptorType::STORAGE_IMAGE;
                        let (dimension, access, image_layout) = if storage {
                            if view.texture.usage & At1HalTextureUsage_StorageBinding == 0
                                || Some(view.format)
                                    != convert::format(binding.storageTexture.format)
                            {
                                return Err(
                                    "storage image format or usage differs from layout".into()
                                );
                            }
                            let access = match binding.storageTexture.access {
                                At1HalStorageTextureAccess_ReadOnly => {
                                    vk::AccessFlags2::SHADER_STORAGE_READ
                                }
                                At1HalStorageTextureAccess_ReadWrite => {
                                    vk::AccessFlags2::SHADER_STORAGE_READ
                                        | vk::AccessFlags2::SHADER_STORAGE_WRITE
                                }
                                _ => vk::AccessFlags2::SHADER_STORAGE_WRITE,
                            };
                            (
                                binding.storageTexture.viewDimension,
                                access,
                                vk::ImageLayout::GENERAL,
                            )
                        } else {
                            if view.texture.usage & At1HalTextureUsage_TextureBinding == 0
                                || (view.texture.sample_count > 1)
                                    != (binding.texture.multisampled != 0)
                            {
                                return Err(
                                    "sampled image usage or sample count differs from layout"
                                        .into(),
                                );
                            }
                            let sample = sample_type(&device, view.format, view.range.aspect_mask);
                            let expected = binding.texture.sampleType;
                            if sample != expected
                                && !(sample == At1HalTextureSampleType_Float
                                    && matches!(
                                        expected,
                                        At1HalTextureSampleType_UnfilterableFloat
                                            | At1HalTextureSampleType_Undefined
                                    ))
                            {
                                return Err("sampled image numeric type differs from layout".into());
                            }
                            (
                                binding.texture.viewDimension,
                                vk::AccessFlags2::SHADER_SAMPLED_READ,
                                vk::ImageLayout::SHADER_READ_ONLY_OPTIMAL,
                            )
                        };
                        let dimension = if dimension == At1HalTextureViewDimension_Undefined {
                            At1HalTextureViewDimension_2D
                        } else {
                            dimension
                        };
                        if view.dimension != dimension {
                            return Err("image view dimension differs from layout".into());
                        }
                        resources.push(BindingResource::Texture(textures.len()));
                        let index = image_infos.len();
                        image_infos.push(
                            vk::DescriptorImageInfo::default()
                                .image_view(view.raw)
                                .image_layout(image_layout),
                        );
                        textures.push((view, stage, access, image_layout));
                        (false, index)
                    }
                    _ => return Err("unsupported native descriptor type".into()),
                };
                writes_data.push((binding.binding, ty, is_buffer, index));
            }
            let (pool, raw) = layout.allocate()?;
            let writes: Vec<_> = writes_data
                .iter()
                .map(|&(binding, ty, buffer, index)| {
                    let write = vk::WriteDescriptorSet::default()
                        .dst_set(raw)
                        .dst_binding(binding)
                        .descriptor_type(ty);
                    if buffer {
                        write.buffer_info(&buffer_infos[index..index + 1])
                    } else {
                        write.image_info(&image_infos[index..index + 1])
                    }
                })
                .collect();
            device.raw.update_descriptor_sets(&writes, &[]);
            device.counters.bind_groups.fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(BindGroup {
                device: device.clone(),
                raw,
                layout,
                pool,
                buffers,
                textures,
                samplers,
                resources,
                dynamic,
            }))
        })(),
    )
}
fn sample_type(device: &Device, format: vk::Format, aspect: vk::ImageAspectFlags) -> u32 {
    if aspect.contains(vk::ImageAspectFlags::DEPTH) {
        return At1HalTextureSampleType_Depth;
    }
    match format {
        vk::Format::R8_UINT
        | vk::Format::R16_UINT
        | vk::Format::R32_UINT
        | vk::Format::R32G32_UINT
        | vk::Format::R32G32B32A32_UINT => At1HalTextureSampleType_Uint,
        _ => {
            let properties = unsafe {
                device
                    .adapter
                    .instance
                    .raw
                    .get_physical_device_format_properties(device.adapter.raw, format)
            };
            if properties
                .optimal_tiling_features
                .contains(vk::FormatFeatureFlags::SAMPLED_IMAGE_FILTER_LINEAR)
            {
                At1HalTextureSampleType_Float
            } else {
                At1HalTextureSampleType_UnfilterableFloat
            }
        }
    }
}

fn entry_point(
    shader: &ShaderModule,
    requested: &str,
    stage: naga::ShaderStage,
) -> Result<usize, String> {
    let mut candidates = shader
        .entries
        .iter()
        .enumerate()
        .filter(|(_, e)| e.stage == stage && (requested.is_empty() || e.name == requested));
    let selected = candidates
        .next()
        .map(|(i, _)| i)
        .ok_or_else(|| format!("missing {stage:?} entry point {requested:?}"))?;
    if candidates.next().is_some() {
        return Err(format!("ambiguous {stage:?} entry point"));
    }
    Ok(selected)
}
fn reflected_dimension(dimension: naga::ImageDimension, arrayed: bool) -> Result<u32, String> {
    match (dimension, arrayed) {
        (naga::ImageDimension::D2, false) => Ok(At1HalTextureViewDimension_2D),
        (naga::ImageDimension::D2, true) => Ok(At1HalTextureViewDimension_2DArray),
        _ => Err("unsupported shader image dimension".into()),
    }
}
fn storage_format(format: naga::StorageFormat) -> Result<u32, String> {
    use naga::StorageFormat as N;
    Ok(match format {
        N::R8Unorm => At1HalTextureFormat_R8Unorm,
        N::R8Uint => At1HalTextureFormat_R8Uint,
        N::R16Uint => At1HalTextureFormat_R16Uint,
        N::R16Float => At1HalTextureFormat_R16Float,
        N::Rg8Unorm => At1HalTextureFormat_RG8Unorm,
        N::R32Uint => At1HalTextureFormat_R32Uint,
        N::Rgba8Unorm => At1HalTextureFormat_RGBA8Unorm,
        N::Bgra8Unorm => At1HalTextureFormat_BGRA8Unorm,
        N::Rg32Float => At1HalTextureFormat_RG32Float,
        N::Rg32Uint => At1HalTextureFormat_RG32Uint,
        N::Rgba16Float => At1HalTextureFormat_RGBA16Float,
        N::Rgba32Float => At1HalTextureFormat_RGBA32Float,
        N::Rgba32Uint => At1HalTextureFormat_RGBA32Uint,
        _ => return Err(format!("unsupported shader storage format {format:?}")),
    })
}
/// Reflect only globals reachable from the selected entry point. Other helpers
/// in the same source may use completely different descriptor sets.
fn reflect(
    module: &naga::Module,
    info: &naga::valid::FunctionInfo,
    stage: naga::ShaderStage,
) -> Result<ShaderBindings, String> {
    let visibility = match stage {
        naga::ShaderStage::Vertex => At1HalShaderStage_Vertex,
        naga::ShaderStage::Fragment => At1HalShaderStage_Fragment,
        naga::ShaderStage::Compute => At1HalShaderStage_Compute,
        _ => return Err("unsupported programmable stage".into()),
    };
    let mut bindings = Vec::new();
    for (handle, variable) in module.global_variables.iter() {
        if info[handle].is_empty() {
            continue;
        }
        let Some(binding) = &variable.binding else {
            continue;
        };
        let mut entry = At1HalBindGroupLayoutEntry {
            binding: binding.binding,
            visibility,
            ..Default::default()
        };
        match variable.space {
            naga::AddressSpace::Uniform => entry.buffer.type_ = At1HalBufferBindingType_Uniform,
            naga::AddressSpace::Storage { access } => {
                entry.buffer.type_ = if access.contains(naga::StorageAccess::STORE) {
                    At1HalBufferBindingType_Storage
                } else {
                    At1HalBufferBindingType_ReadOnlyStorage
                };
            }
            naga::AddressSpace::Handle => match module.types[variable.ty].inner {
                naga::TypeInner::Sampler { comparison } => {
                    entry.sampler.type_ = if comparison {
                        At1HalSamplerBindingType_Comparison
                    } else {
                        At1HalSamplerBindingType_Filtering
                    }
                }
                naga::TypeInner::Image {
                    dim,
                    arrayed,
                    class,
                } => {
                    let dimension = reflected_dimension(dim, arrayed)?;
                    match class {
                        naga::ImageClass::Sampled { kind, multi } => {
                            entry.texture.sampleType = match kind {
                                naga::ScalarKind::Float => {
                                    if info.sampling_set.iter().any(|p| p.image == handle) {
                                        At1HalTextureSampleType_Float
                                    } else {
                                        At1HalTextureSampleType_UnfilterableFloat
                                    }
                                }
                                naga::ScalarKind::Sint => At1HalTextureSampleType_Sint,
                                naga::ScalarKind::Uint => At1HalTextureSampleType_Uint,
                                _ => return Err("unsupported image scalar type".into()),
                            };
                            entry.texture.viewDimension = dimension;
                            entry.texture.multisampled = u32::from(multi);
                        }
                        naga::ImageClass::Depth { multi } => {
                            entry.texture.sampleType = At1HalTextureSampleType_Depth;
                            entry.texture.viewDimension = dimension;
                            entry.texture.multisampled = u32::from(multi);
                        }
                        naga::ImageClass::Storage { format, access } => {
                            if access.contains(naga::StorageAccess::ATOMIC) {
                                return Err(
                                    "atomic image binding is not part of this renderer ABI".into(),
                                );
                            }
                            entry.storageTexture.access = if access
                                .contains(naga::StorageAccess::LOAD | naga::StorageAccess::STORE)
                            {
                                At1HalStorageTextureAccess_ReadWrite
                            } else if access.contains(naga::StorageAccess::STORE) {
                                At1HalStorageTextureAccess_WriteOnly
                            } else {
                                At1HalStorageTextureAccess_ReadOnly
                            };
                            entry.storageTexture.format = storage_format(format)?;
                            entry.storageTexture.viewDimension = dimension;
                        }
                        _ => return Err("unsupported shader image class".into()),
                    }
                }
                _ => return Err("unsupported shader handle binding".into()),
            },
            _ => return Err("unsupported shader resource address space".into()),
        }
        bindings.push((binding.group, entry));
    }
    Ok(bindings)
}
fn binding_compatible(
    layout: &At1HalBindGroupLayoutEntry,
    shader: &At1HalBindGroupLayoutEntry,
) -> bool {
    if layout.buffer.type_ != At1HalBufferBindingType_BindingNotUsed {
        return layout.buffer.type_ == shader.buffer.type_;
    }
    if layout.sampler.type_ != At1HalSamplerBindingType_BindingNotUsed {
        return layout.sampler.type_ == shader.sampler.type_
            || (layout.sampler.type_ == At1HalSamplerBindingType_NonFiltering
                && shader.sampler.type_ == At1HalSamplerBindingType_Filtering);
    }
    if layout.texture.sampleType != At1HalTextureSampleType_BindingNotUsed {
        return layout.texture.viewDimension == shader.texture.viewDimension
            && layout.texture.multisampled == shader.texture.multisampled
            && (layout.texture.sampleType == shader.texture.sampleType
                || (layout.texture.sampleType == At1HalTextureSampleType_Float
                    && shader.texture.sampleType == At1HalTextureSampleType_UnfilterableFloat));
    }
    layout.storageTexture.access == shader.storageTexture.access
        && layout.storageTexture.format == shader.storageTexture.format
        && layout.storageTexture.viewDimension == shader.storageTexture.viewDimension
}
unsafe fn pipeline_layout(
    device: Arc<Device>,
    explicit: At1HalPipelineLayout,
    stages: &[(&ShaderModule, usize)],
) -> Result<(Arc<PipelineLayout>, UsedBindings), String> {
    let mut entries = BTreeMap::<(u32, u32), At1HalBindGroupLayoutEntry>::new();
    for &(shader, index) in stages {
        for &(group, next) in shader.entries[index]
            .bindings
            .as_ref()
            .map_err(Clone::clone)?
        {
            match entries.entry((group, next.binding)) {
                std::collections::btree_map::Entry::Vacant(slot) => {
                    slot.insert(next);
                }
                std::collections::btree_map::Entry::Occupied(mut slot) => {
                    let current = slot.get_mut();
                    if !binding_compatible(current, &next) {
                        if binding_compatible(&next, current) {
                            current.texture.sampleType = next.texture.sampleType;
                        } else {
                            return Err("shader stages disagree on a descriptor binding".into());
                        }
                    }
                    current.visibility |= next.visibility;
                }
            }
        }
    }
    if !explicit.is_null() {
        let layout = clone_handle::<PipelineLayout, _>(explicit);
        same_device(&device, &layout.device)?;
        let mut used = UsedBindings::new();
        for ((group, binding), required) in entries {
            let group = group as usize;
            let actual = layout
                .groups
                .get(group)
                .and_then(|g| {
                    g.entries
                        .binary_search_by_key(&binding, |e| e.binding)
                        .ok()
                        .map(|i| (i, &g.entries[i]))
                })
                .ok_or_else(|| format!("pipeline layout missing binding {group}:{binding}"))?;
            if actual.1.visibility & required.visibility != required.visibility
                || !binding_compatible(actual.1, &required)
            {
                return Err(format!(
                    "pipeline layout binding {group}:{binding} differs from shader"
                ));
            }
            if used.last().is_none_or(|(index, _)| *index != group) {
                used.push((group, Vec::new()));
            }
            used.last_mut().unwrap().1.push(actual.0);
        }
        return Ok((layout, used));
    }
    let count = entries.keys().next_back().map_or(0, |(g, _)| g + 1);
    if count > device.limits.maxBindGroups.min(64) {
        return Err("shader exceeds descriptor set limit".into());
    }
    let mut groups = Vec::with_capacity(count as usize);
    for group in 0..count {
        let bindings = entries
            .range((group, 0)..=(group, u32::MAX))
            .map(|(_, e)| *e)
            .collect();
        groups.push(make_bgl(device.clone(), bindings)?);
    }
    let used = groups
        .iter()
        .enumerate()
        .filter(|(_, g)| !g.entries.is_empty())
        .map(|(i, g)| (i, (0..g.entries.len()).collect()))
        .collect();
    Ok((make_layout(device, groups, 0)?, used))
}

pub(crate) fn compatible_layouts(a: &BindGroupLayout, b: &BindGroupLayout) -> bool {
    a.compatible(b)
        && a.entries.iter().zip(&b.entries).all(|(a, b)| {
            a.buffer.type_ == b.buffer.type_
                && a.buffer.hasDynamicOffset == b.buffer.hasDynamicOffset
                && a.buffer.minBindingSize == b.buffer.minBindingSize
                && a.sampler.type_ == b.sampler.type_
                && a.texture.sampleType == b.texture.sampleType
                && a.texture.viewDimension == b.texture.viewDimension
                && a.texture.multisampled == b.texture.multisampled
                && a.storageTexture.access == b.storageTexture.access
                && a.storageTexture.format == b.storageTexture.format
                && a.storageTexture.viewDimension == b.storageTexture.viewDimension
        })
}
unsafe fn constants(
    values: *const At1HalConstantEntry,
    count: usize,
) -> Result<PipelineConstants, String> {
    let mut result = PipelineConstants::default();
    for constant in slice(values, count) {
        if result
            .insert(str_view(constant.key), constant.value)
            .is_some()
        {
            return Err("duplicate shader override".into());
        }
    }
    Ok(result)
}
fn emit_stage(
    shader: &ShaderModule,
    index: usize,
    constants: &PipelineConstants,
) -> Result<Arc<ShaderBinary>, String> {
    let entry = &shader.entries[index];
    let mut key: StageConstants = constants
        .iter()
        .map(|(name, value)| (name.clone(), value.to_bits()))
        .collect();
    key.sort_unstable_by(|a, b| a.0.cmp(&b.0));
    // The map publishes a compilation owner for exactly one specialization.
    // Distinct variants of the same shader can compile concurrently; identical
    // requests share the result, including a deterministic compilation error.
    let variant = entry.spirv.lock().entry(key).or_default().clone();
    variant
        .get_or_init(|| compile_stage(shader, entry, constants))
        .clone()
}

fn compile_stage(
    shader: &ShaderModule,
    entry: &ShaderEntry,
    constants: &PipelineConstants,
) -> Result<Arc<ShaderBinary>, String> {
    let mut binding_map = spv::BindingMap::new();
    // HAL descriptors use the shader's group/binding numbers without remapping.
    // The pipeline layout is validated before reaching this point; extra unused
    // bindings, blending, attachment formats and depth state cannot change code.
    for (group, binding) in entry.bindings.as_ref().map_err(Clone::clone)? {
        binding_map.insert(
            naga::ResourceBinding {
                group: *group,
                binding: binding.binding,
            },
            spv::BindingInfo {
                descriptor_set: *group,
                binding: binding.binding,
                binding_array_size: None,
            },
        );
    }
    let words = if shader.ordered_fragment {
        let words = shader.source.emit(&entry.name, constants, binding_map)?;
        // Write the exact specialized module before entering any native shader
        // or pipeline creation call. The ICD may terminate the process there.
        if let Some(path) = std::env::var_os("AT1_HAL_ORDERED_SPIRV_DUMP") {
            let bytes: Vec<u8> = words.iter().flat_map(|word| word.to_le_bytes()).collect();
            match std::fs::write(&path, bytes) {
                Ok(()) => eprintln!(
                    "[at1-vulkan] ordered SPIR-V entry={} dumped to {:?}",
                    entry.name, path
                ),
                Err(error) => eprintln!("[at1-vulkan] ordered SPIR-V dump failed: {error}"),
            }
        }
        words
    } else {
        let (module, info) = naga::back::pipeline_constants::process_overrides(
            &shader.source.module,
            &shader.source.info,
            Some((entry.stage, &entry.name)),
            constants,
        )
        .map_err(|e| format!("shader specialization: {e}"))?;
        if entry.stage == naga::ShaderStage::Compute {
            let selected = module
                .entry_points
                .iter()
                .find(|e| e.stage == entry.stage && e.name == entry.name)
                .ok_or("specialized compute entry missing")?;
            let size = selected.workgroup_size;
            let limits = &shader.device.limits;
            let invocations = u64::from(size[0]) * u64::from(size[1]) * u64::from(size[2]);
            if size[0] > limits.maxComputeWorkgroupSizeX
                || size[1] > limits.maxComputeWorkgroupSizeY
                || size[2] > limits.maxComputeWorkgroupSizeZ
                || invocations == 0
                || invocations > u64::from(limits.maxComputeInvocationsPerWorkgroup)
            {
                return Err("specialized workgroup exceeds device limits".into());
            }
        }
        let policy = naga::proc::BoundsCheckPolicy::Unchecked;
        let options = spv::Options {
            // Naga 30 shares decorated array/struct types between buffer
            // storage and Function/Private values. Vulkan permits that only
            // through SPIR-V 1.4 (VUID-StandaloneSpirv-None-10684). Keep the
            // physical layouts intact; Vulkan 1.3+ accepts SPIR-V 1.4.
            lang_version: (1, 4),
            // Naga flips vertex Y here. Vulkan viewport height remains positive;
            // fragment position and native texture coordinates are unchanged.
            flags: spv::WriterFlags::ADJUST_COORDINATE_SPACE
                | spv::WriterFlags::CLAMP_FRAG_DEPTH
                | spv::WriterFlags::FORCE_POINT_SIZE,
            fake_missing_bindings: false,
            binding_map,
            bounds_check_policies: naga::proc::BoundsCheckPolicies {
                index: policy,
                buffer: policy,
                image_load: policy,
                binding_array: policy,
            },
            force_loop_bounding: false,
            zero_initialize_workgroup_memory: spv::ZeroInitializeWorkgroupMemoryMode::None,
            ..Default::default()
        };
        spv::write_vec(
            &module,
            &info,
            &options,
            Some(&spv::PipelineOptions {
                shader_stage: entry.stage,
                entry_point: entry.name.clone(),
            }),
        )
        .map_err(|e| format!("SPIR-V emission: {e}"))?
    };
    let module = if shader.device.maintenance5 {
        None
    } else {
        trace_vulkan(format_args!(
            "begin vkCreateShaderModule entry={} stage={:?} words={}",
            entry.name,
            entry.stage,
            words.len()
        ));
        let result = unsafe {
            shader
                .device
                .raw
                .create_shader_module(&vk::ShaderModuleCreateInfo::default().code(&words), None)
        };
        trace_vulkan(format_args!(
            "end vkCreateShaderModule entry={} result={:?}",
            entry.name, result
        ));
        let raw = result.map_err(|error| format!("Vulkan shader module creation: {error}"))?;
        Some(NativeShaderModule {
            device: shader.device.clone(),
            raw,
        })
    };
    let binary = Arc::new(ShaderBinary {
        words: words.into_boxed_slice(),
        module,
    });
    Ok(binary)
}
fn pipeline_result(
    device: &Device,
    result: Result<Vec<vk::Pipeline>, (Vec<vk::Pipeline>, vk::Result)>,
) -> Result<vk::Pipeline, String> {
    match result {
        Ok(pipelines) => Ok(pipelines[0]),
        Err((pipelines, error)) => {
            for pipeline in pipelines {
                unsafe {
                    device.raw.destroy_pipeline(pipeline, None);
                }
            }
            if error == vk::Result::ERROR_DEVICE_LOST {
                device.device_lost("device lost during pipeline compilation");
            }
            Err(format!("Vulkan pipeline creation: {error}"))
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateComputePipeline(
    device: At1HalDevice,
    descriptor: *const At1HalComputePipelineDescriptor,
) -> At1HalComputePipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null compute pipeline descriptor")?;
            if desc.compute.module.is_null() {
                return Err("compute shader is required".into());
            }
            let shader = ref_handle::<ShaderModule, _>(desc.compute.module);
            same_device(&device, &shader.device)?;
            let index = entry_point(
                shader,
                &str_view(desc.compute.entryPoint),
                naga::ShaderStage::Compute,
            )?;
            let (layout, used_bindings) =
                pipeline_layout(device.clone(), desc.layout, &[(shader, index)])?;
            let native = emit_stage(
                shader,
                index,
                &constants(desc.compute.constants, desc.compute.constantCount)?,
            )?;
            let entry = CString::new(shader.entries[index].name.as_str())
                .map_err(|_| "shader entry contains NUL")?;
            // Inline SPIR-V is selected only when maintenance5 was enabled;
            // baseline devices use the entry's cached VkShaderModule instead.
            let mut module = vk::ShaderModuleCreateInfo::default();
            let stage = native.stage(vk::ShaderStageFlags::COMPUTE, &entry, &mut module);
            let info = vk::ComputePipelineCreateInfo::default()
                .stage(stage)
                .layout(layout.raw);
            // The cache is immutable after setup and lives with this Device.
            // Ordinary VkPipelineCache access is internally synchronized by
            // Vulkan; holding the host mutex across compilation serializes
            // otherwise independent worker jobs for no correctness benefit.
            let cache = device
                .pipeline_cache
                .lock()
                .as_ref()
                .map_or(vk::PipelineCache::null(), |c| c.raw);
            if trace_vulkan_enabled() {
                trace_vulkan(format_args!(
                    "begin vkCreateComputePipelines label={:?} entry={:?} words={} inline={}",
                    label_view(desc.label),
                    entry,
                    native.words.len(),
                    device.maintenance5
                ));
            }
            let result = device.raw.create_compute_pipelines(cache, &[info], None);
            trace_vulkan(format_args!(
                "end vkCreateComputePipelines result={:?}",
                result
            ));
            let raw = pipeline_result(&device, result)?;
            if let Some(label) = label_view(desc.label) {
                device.debug_name(raw, &label);
            }
            device
                .counters
                .compute_pipelines
                .fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(ComputePipeline {
                device: device.clone(),
                raw,
                layout,
                used_groups: used_bindings
                    .iter()
                    .fold(0, |mask, (index, _)| mask | 1 << index),
                used_bindings,
            }))
        })(),
    )
}
#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateRenderPipeline(
    device: At1HalDevice,
    descriptor: *const At1HalRenderPipelineDescriptor,
) -> At1HalRenderPipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null graphics pipeline descriptor")?;
            if desc.vertex.module.is_null() {
                return Err("vertex shader is required".into());
            }
            let vertex = ref_handle::<ShaderModule, _>(desc.vertex.module);
            same_device(&device, &vertex.device)?;
            let vertex_index = entry_point(
                vertex,
                &str_view(desc.vertex.entryPoint),
                naga::ShaderStage::Vertex,
            )?;
            let fragment = if let Some(f) = desc.fragment.as_ref() {
                if f.module.is_null() {
                    return Err("fragment shader is required".into());
                }
                let shader = ref_handle::<ShaderModule, _>(f.module);
                same_device(&device, &shader.device)?;
                let index =
                    entry_point(shader, &str_view(f.entryPoint), naga::ShaderStage::Fragment)?;
                Some((f, shader, index))
            } else {
                None
            };
            let mut selected = vec![(vertex, vertex_index)];
            if let Some((_, shader, index)) = fragment {
                selected.push((shader, index));
            }
            let (layout, used_bindings) = pipeline_layout(device.clone(), desc.layout, &selected)?;
            let native_vertex = emit_stage(
                vertex,
                vertex_index,
                &constants(desc.vertex.constants, desc.vertex.constantCount)?,
            )?;
            let vertex_name = CString::new(vertex.entries[vertex_index].name.as_str())
                .map_err(|_| "vertex entry contains NUL")?;
            let native_fragment = if let Some((f, shader, index)) = fragment {
                Some(emit_stage(
                    shader,
                    index,
                    &constants(f.constants, f.constantCount)?,
                )?)
            } else {
                None
            };
            let fragment_name = fragment
                .map(|(_, shader, index)| {
                    CString::new(shader.entries[index].name.as_str())
                        .map_err(|_| "fragment entry contains NUL")
                })
                .transpose()?;
            let mut vertex_module = vk::ShaderModuleCreateInfo::default();
            let mut fragment_module = vk::ShaderModuleCreateInfo::default();
            let mut stages = vec![native_vertex.stage(
                vk::ShaderStageFlags::VERTEX,
                &vertex_name,
                &mut vertex_module,
            )];
            if let (Some(binary), Some(name)) = (&native_fragment, &fragment_name) {
                stages.push(binary.stage(
                    vk::ShaderStageFlags::FRAGMENT,
                    name,
                    &mut fragment_module,
                ));
            }
            let source_buffers = slice(desc.vertex.buffers, desc.vertex.bufferCount);
            if source_buffers.len() > device.limits.maxVertexBuffers.min(32) as usize {
                return Err("vertex buffer layout exceeds slot limit".into());
            }
            let (mut vertex_bindings, mut attributes, mut used_vertex_slots) =
                (Vec::new(), Vec::new(), 0u32);
            for (slot, source) in source_buffers.iter().enumerate() {
                if source.attributeCount == 0 {
                    continue;
                }
                let stride =
                    u32::try_from(source.arrayStride).map_err(|_| "vertex stride overflow")?;
                if stride > device.limits.maxVertexBufferArrayStride {
                    return Err("vertex stride exceeds device limit".into());
                }
                vertex_bindings.push(vk::VertexInputBindingDescription {
                    binding: slot as u32,
                    stride,
                    input_rate: if source.stepMode == At1HalVertexStepMode_Instance {
                        vk::VertexInputRate::INSTANCE
                    } else {
                        vk::VertexInputRate::VERTEX
                    },
                });
                used_vertex_slots |= 1 << slot;
                for attribute in slice(source.attributes, source.attributeCount) {
                    if attributes
                        .iter()
                        .any(|a: &vk::VertexInputAttributeDescription| {
                            a.location == attribute.shaderLocation
                        })
                    {
                        return Err("duplicate vertex attribute location".into());
                    }
                    attributes.push(vk::VertexInputAttributeDescription {
                        location: attribute.shaderLocation,
                        binding: slot as u32,
                        format: convert::vertex_format(attribute.format)
                            .ok_or("unsupported vertex attribute format")?,
                        offset: u32::try_from(attribute.offset)
                            .map_err(|_| "vertex attribute offset overflow")?,
                    });
                }
            }
            if attributes.len() > device.limits.maxVertexAttributes as usize {
                return Err("vertex attributes exceed device limit".into());
            }
            let vertex_input = vk::PipelineVertexInputStateCreateInfo::default()
                .vertex_binding_descriptions(&vertex_bindings)
                .vertex_attribute_descriptions(&attributes);
            let assembly = vk::PipelineInputAssemblyStateCreateInfo::default()
                .topology(convert::topology(desc.primitive.topology));
            let viewport = vk::PipelineViewportStateCreateInfo::default()
                .viewport_count(1)
                .scissor_count(1);
            if desc.primitive.unclippedDepth != 0 && device.vk_features.depth_clamp == 0 {
                return Err("depth clamp is unsupported".into());
            }
            let cull = match desc.primitive.cullMode {
                At1HalCullMode_Front => vk::CullModeFlags::FRONT,
                At1HalCullMode_Back => vk::CullModeFlags::BACK,
                _ => vk::CullModeFlags::NONE,
            };
            let mut raster = vk::PipelineRasterizationStateCreateInfo::default()
                .polygon_mode(vk::PolygonMode::FILL)
                .cull_mode(cull)
                .front_face(if desc.primitive.frontFace == At1HalFrontFace_CW {
                    vk::FrontFace::CLOCKWISE
                } else {
                    vk::FrontFace::COUNTER_CLOCKWISE
                })
                .line_width(1.0)
                .depth_clamp_enable(desc.primitive.unclippedDepth != 0);
            let sample_count = desc.multisample.count.max(1);
            if !sample_count.is_power_of_two() || sample_count > 64 {
                return Err("invalid sample count".into());
            }
            let sample_mask = [desc.multisample.mask, u32::MAX];
            let multisample = vk::PipelineMultisampleStateCreateInfo::default()
                .rasterization_samples(vk::SampleCountFlags::from_raw(sample_count))
                .sample_mask(&sample_mask)
                .alpha_to_coverage_enable(desc.multisample.alphaToCoverageEnabled != 0);
            let (mut color_formats, mut blend_attachments) = (Vec::new(), Vec::new());
            if let Some((f, _, _)) = fragment {
                if f.targetCount > device.limits.maxColorAttachments as usize {
                    return Err("color attachment count exceeds device limit".into());
                }
                for target in slice(f.targets, f.targetCount) {
                    if target.format == At1HalTextureFormat_Undefined {
                        color_formats.push(vk::Format::UNDEFINED);
                        blend_attachments.push(vk::PipelineColorBlendAttachmentState::default());
                    } else {
                        let format = convert::format(target.format)
                            .ok_or("unsupported color attachment format")?;
                        if convert::aspects(format) != vk::ImageAspectFlags::COLOR {
                            return Err("color target uses a depth format".into());
                        }
                        color_formats.push(format);
                        blend_attachments.push(convert::color_blend(target));
                    }
                }
            }
            if device.vk_features.independent_blend == vk::FALSE
                && blend_attachments.windows(2).any(|pair| {
                    let (a, b) = (&pair[0], &pair[1]);
                    a.blend_enable != b.blend_enable
                        || a.src_color_blend_factor != b.src_color_blend_factor
                        || a.dst_color_blend_factor != b.dst_color_blend_factor
                        || a.color_blend_op != b.color_blend_op
                        || a.src_alpha_blend_factor != b.src_alpha_blend_factor
                        || a.dst_alpha_blend_factor != b.dst_alpha_blend_factor
                        || a.alpha_blend_op != b.alpha_blend_op
                        || a.color_write_mask != b.color_write_mask
                })
            {
                return Err("independentBlend is required for differing color attachment blend states or write masks".into());
            }
            let blend =
                vk::PipelineColorBlendStateCreateInfo::default().attachments(&blend_attachments);
            let mut depth_state = vk::PipelineDepthStencilStateCreateInfo::default();
            let (mut depth_format, mut stencil_format) = (None, vk::Format::UNDEFINED);
            if let Some(depth) = desc.depthStencil.as_ref() {
                let format =
                    convert::format(depth.format).ok_or("unsupported depth/stencil format")?;
                let aspects = convert::aspects(format);
                if !aspects.contains(vk::ImageAspectFlags::DEPTH) {
                    return Err("depth target uses a color format".into());
                }
                depth_format = Some(format);
                let has_stencil = aspects.contains(vk::ImageAspectFlags::STENCIL);
                if has_stencil {
                    stencil_format = format;
                }
                depth_state = depth_state
                    .depth_test_enable(
                        depth.depthCompare != At1HalCompareFunction_Undefined
                            || depth.depthWriteEnabled == At1HalOptionalBool_True,
                    )
                    .depth_write_enable(depth.depthWriteEnabled == At1HalOptionalBool_True)
                    .depth_compare_op(convert::compare(depth.depthCompare))
                    .stencil_test_enable(
                        has_stencil && (depth.stencilReadMask != 0 || depth.stencilWriteMask != 0),
                    )
                    .front(convert::stencil_face(
                        &depth.stencilFront,
                        depth.stencilReadMask,
                        depth.stencilWriteMask,
                    ))
                    .back(convert::stencil_face(
                        &depth.stencilBack,
                        depth.stencilReadMask,
                        depth.stencilWriteMask,
                    ));
                if depth.depthBiasClamp != 0.0 && device.vk_features.depth_bias_clamp == 0 {
                    return Err("depth bias clamp is unsupported".into());
                }
                raster = raster
                    .depth_bias_enable(
                        depth.depthBias != 0
                            || depth.depthBiasSlopeScale != 0.0
                            || depth.depthBiasClamp != 0.0,
                    )
                    .depth_bias_constant_factor(depth.depthBias as f32)
                    .depth_bias_slope_factor(depth.depthBiasSlopeScale)
                    .depth_bias_clamp(depth.depthBiasClamp);
            }
            let mut dynamic_states = vec![
                vk::DynamicState::VIEWPORT,
                vk::DynamicState::SCISSOR,
                vk::DynamicState::BLEND_CONSTANTS,
                vk::DynamicState::STENCIL_REFERENCE,
            ];
            let raster_state = if desc.nativeRaster != 0 {
                if layout.push_constant_bytes != AT1_HAL_RASTER_PARAMETER_WORDS * 4 {
                    return Err(
                        "native raster program requires its 68-byte push constant layout".into(),
                    );
                }
                dynamic_states.extend([
                    vk::DynamicState::DEPTH_TEST_ENABLE,
                    vk::DynamicState::DEPTH_WRITE_ENABLE,
                    vk::DynamicState::DEPTH_COMPARE_OP,
                ]);
                if device.dynamic_color.is_some() {
                    dynamic_states.extend([
                        vk::DynamicState::COLOR_BLEND_ENABLE_EXT,
                        vk::DynamicState::COLOR_BLEND_EQUATION_EXT,
                        vk::DynamicState::COLOR_WRITE_MASK_EXT,
                    ]);
                }
                Some(RasterState::new(&blend_attachments, &depth_state))
            } else {
                None
            };
            let dynamic =
                vk::PipelineDynamicStateCreateInfo::default().dynamic_states(&dynamic_states);
            // Lavapipe 25.0.7 and 26.1.6 clear independent_blend_enable when a
            // zero-color pipeline is bound, then fail to restore it for MRT.
            // A single unused slot avoids that driver path; logical formats
            // remain empty and hardware drivers keep the ordinary depth pass.
            let unused_color = [vk::Format::UNDEFINED];
            let pad_colorless =
                color_formats.is_empty() && device.adapter.driver_id == vk::DriverId::MESA_LLVMPIPE;
            let native_colors = if pad_colorless {
                unused_color.as_slice()
            } else {
                color_formats.as_slice()
            };
            let mut rendering = vk::PipelineRenderingCreateInfo::default()
                .color_attachment_formats(native_colors)
                .depth_attachment_format(depth_format.unwrap_or(vk::Format::UNDEFINED))
                .stencil_attachment_format(stencil_format);
            let mut info = vk::GraphicsPipelineCreateInfo::default()
                .stages(&stages)
                .vertex_input_state(&vertex_input)
                .input_assembly_state(&assembly)
                .viewport_state(&viewport)
                .rasterization_state(&raster)
                .multisample_state(&multisample)
                .depth_stencil_state(&depth_state)
                .dynamic_state(&dynamic)
                .layout(layout.raw)
                .push(&mut rendering);
            if !color_formats.is_empty() {
                info = info.color_blend_state(&blend);
            }
            // The cache is immutable after setup and lives with this Device.
            // Ordinary VkPipelineCache access is internally synchronized by
            // Vulkan; holding the host mutex across compilation serializes
            // otherwise independent worker jobs for no correctness benefit.
            let cache = device
                .pipeline_cache
                .lock()
                .as_ref()
                .map_or(vk::PipelineCache::null(), |c| c.raw);
            if trace_vulkan_enabled() {
                trace_vulkan(format_args!(
                    "begin vkCreateGraphicsPipelines label={:?} vs={:?} fs={:?} words={}/{} inline={} colors={:?} depth={:?}",
                    label_view(desc.label),
                    vertex_name,
                    fragment_name,
                    native_vertex.words.len(),
                    native_fragment.as_ref().map_or(0, |b| b.words.len()),
                    device.maintenance5,
                    color_formats,
                    depth_format
                ));
            }
            let result = device.raw.create_graphics_pipelines(cache, &[info], None);
            trace_vulkan(format_args!(
                "end vkCreateGraphicsPipelines result={:?}",
                result
            ));
            let raw = pipeline_result(&device, result)?;
            if let Some(label) = label_view(desc.label) {
                device.debug_name(raw, &label);
            }
            device
                .counters
                .render_pipelines
                .fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(RenderPipeline {
                raster: raster_state,
                program: Arc::new(RenderProgram {
                    device: device.clone(),
                    raw,
                    layout,
                    used_vertex_slots,
                    color_formats,
                    depth_format,
                    sample_count,
                    used_groups: used_bindings
                        .iter()
                        .fold(0, |mask, (index, _)| mask | 1 << index),
                    used_bindings,
                }),
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCreateRasterMaterial(
    program: At1HalRenderPipeline,
    descriptor: *const At1HalRasterMaterialState,
) -> At1HalRenderPipeline {
    let program = ref_handle::<RenderPipeline, _>(program);
    created(
        &program.device,
        (|| {
            let desc = descriptor.as_ref().ok_or("null raster material state")?;
            let mut state = program
                .raster
                .clone()
                .ok_or("material requires a native raster program")?;
            if desc.colorCount != program.color_formats.len() {
                return Err("material attachment signature differs from its program".into());
            }
            state.parameters = desc.parameters;
            state.depth_test = desc.depthTestEnabled != 0;
            state.depth_write = desc.depthWriteEnabled != 0;
            state.depth_compare = convert::compare(desc.depthCompare);
            if program.device.dynamic_color.is_some() {
                let colors: Vec<_> = slice(desc.colors, desc.colorCount)
                    .iter()
                    .map(convert::color_blend)
                    .collect();
                let color =
                    RasterState::new(&colors, &vk::PipelineDepthStencilStateCreateInfo::default());
                state.blend_enable = color.blend_enable;
                state.blend_equations = color.blend_equations;
                state.write_masks = color.write_masks;
            }
            program
                .device
                .counters
                .render_pipelines
                .fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(RenderPipeline {
                program: program.program.clone(),
                raster: Some(state),
            }))
        })(),
    )
}
#[no_mangle]
pub unsafe extern "C" fn at1HalComputePipelineGetBindGroupLayout(
    pipeline: At1HalComputePipeline,
    index: u32,
) -> At1HalBindGroupLayout {
    if pipeline.is_null() {
        return ptr::null_mut();
    }
    let pipeline = ref_handle::<ComputePipeline, _>(pipeline);
    created(
        &pipeline.device,
        pipeline
            .layout
            .groups
            .get(index as usize)
            .cloned()
            .ok_or_else(|| "compute descriptor set index out of range".into()),
    )
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPipelineGetBindGroupLayout(
    pipeline: At1HalRenderPipeline,
    index: u32,
) -> At1HalBindGroupLayout {
    if pipeline.is_null() {
        return ptr::null_mut();
    }
    let pipeline = ref_handle::<RenderPipeline, _>(pipeline);
    created(
        &pipeline.device,
        pipeline
            .layout
            .groups
            .get(index as usize)
            .cloned()
            .ok_or_else(|| "graphics descriptor set index out of range".into()),
    )
}
