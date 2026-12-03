//! Pipelines and immutable binding dependencies. Reflection is performed once,
//! when a pipeline is created; recording uses the resolved HAL objects directly.
use crate::*;
use std::borrow::Cow;
use std::collections::BTreeMap;
use std::num::NonZeroU64;
use std::ptr;

pub(crate) struct ShaderModule {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynShaderModule>>,
    ordered_fragment: Option<interlock::Shader>,
    entries: Vec<ShaderEntry>,
}

type ShaderBindings = Vec<(u32, wgt::BindGroupLayoutEntry)>;

struct ShaderEntry {
    name: String,
    stage: naga::ShaderStage,
    bindings: Result<ShaderBindings, String>,
}
pub(crate) struct BindGroupLayout {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynBindGroupLayout>>,
    pub entries: Vec<wgt::BindGroupLayoutEntry>,
}
pub(crate) struct PipelineLayout {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynPipelineLayout>>,
    pub groups: Vec<Arc<BindGroupLayout>>,
}
pub(crate) struct BindGroup {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynBindGroup>>,
    pub layout: Arc<BindGroupLayout>,
    buffers: Vec<(Arc<Buffer>, wgt::BufferUses)>,
    textures: Vec<(Arc<TextureView>, wgt::TextureUses)>,
    samplers: Vec<Arc<Sampler>>,
    resources: Vec<BindingResource>,
    /// Bounds for dynamic buffer bindings in binding-number order.
    pub dynamic: Vec<(u64, u64, u64, u64)>, // base, size, buffer_size, alignment
}
enum BindingResource {
    Buffer(usize),
    Texture(usize),
    Sampler,
}
pub(crate) enum BindingResourceRef<'a> {
    Buffer(&'a Arc<Buffer>, wgt::BufferUses),
    Texture(&'a Arc<TextureView>, wgt::TextureUses),
}
impl BindGroup {
    pub fn dependencies<'a>(
        &'a self,
        positions: &'a [usize],
    ) -> impl Iterator<Item = BindingResourceRef<'a>> + 'a {
        positions.iter().filter_map(|&position| match self.resources[position] {
            BindingResource::Buffer(index) => {
                let (buffer, usage) = &self.buffers[index];
                Some(BindingResourceRef::Buffer(buffer, *usage))
            }
            BindingResource::Texture(index) => {
                let (view, usage) = &self.textures[index];
                Some(BindingResourceRef::Texture(view, *usage))
            }
            BindingResource::Sampler => None,
        })
    }
}

type UsedBindings = Vec<(usize, Vec<usize>)>;

pub(crate) struct ComputePipeline {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynComputePipeline>>,
    pub layout: Arc<PipelineLayout>,
    pub used_bindings: UsedBindings,
    pub used_groups: u64,
}
pub(crate) struct RenderPipeline {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynRenderPipeline>>,
    pub layout: Arc<PipelineLayout>,
    pub used_bindings: UsedBindings,
    pub used_groups: u64,
    pub used_vertex_slots: u32,
}

macro_rules! resource {
    ($ty:ident, $raw:ident, $destroy:ident, $release:ident, $handle:ty $(, $add:ident)?) => {
        impl $ty {
            pub(crate) fn raw(&self) -> &dyn hal::$raw {
                self.raw.as_deref().unwrap()
            }
        }
        impl Drop for $ty {
            fn drop(&mut self) {
                if let Some(raw) = self.raw.take() {
                    unsafe {
                        self.device.raw().$destroy(raw);
                    }
                }
            }
        }
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $add(handle: $handle) {
                add_ref::<$ty, _>(handle);
            }
        )?
        #[no_mangle]
        pub unsafe extern "C" fn $release(handle: $handle) {
            release::<$ty, _>(handle);
        }
    };
}
resource!(
    ShaderModule,
    DynShaderModule,
    destroy_shader_module,
    at1HalShaderModuleRelease,
    ffi::At1HalShaderModule
);
resource!(
    BindGroupLayout,
    DynBindGroupLayout,
    destroy_bind_group_layout,
    at1HalBindGroupLayoutRelease,
    ffi::At1HalBindGroupLayout
);
resource!(
    PipelineLayout,
    DynPipelineLayout,
    destroy_pipeline_layout,
    at1HalPipelineLayoutRelease,
    ffi::At1HalPipelineLayout
);
resource!(
    BindGroup,
    DynBindGroup,
    destroy_bind_group,
    at1HalBindGroupRelease,
    ffi::At1HalBindGroup,
    at1HalBindGroupAddRef
);
resource!(
    ComputePipeline,
    DynComputePipeline,
    destroy_compute_pipeline,
    at1HalComputePipelineRelease,
    ffi::At1HalComputePipeline,
    at1HalComputePipelineAddRef
);
resource!(
    RenderPipeline,
    DynRenderPipeline,
    destroy_render_pipeline,
    at1HalRenderPipelineRelease,
    ffi::At1HalRenderPipeline,
    at1HalRenderPipelineAddRef
);

fn created<T, H>(value: Result<Arc<T>, String>) -> *mut H {
    match value {
        Ok(object) => arc_handle(object),
        Err(message) => {
            eprintln!("[at1-hal] {message}");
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
    let mut caps = C::default() | C::SHADER_FLOAT16_IN_FLOAT32;
    for (feature, capability) in [
        (wgt::Features::DUAL_SOURCE_BLENDING, C::DUAL_SOURCE_BLENDING),
        (wgt::Features::SHADER_F16, C::SHADER_FLOAT16),
        (wgt::Features::SHADER_F64, C::FLOAT64),
        (wgt::Features::SHADER_INT64, C::SHADER_INT64),
        (
            wgt::Features::TEXTURE_FORMAT_16BIT_NORM,
            C::STORAGE_TEXTURE_16BIT_NORM_FORMATS,
        ),
        (wgt::Features::MULTIVIEW, C::MULTIVIEW),
        (wgt::Features::PRIMITIVE_INDEX, C::PRIMITIVE_INDEX),
    ] {
        if device.features.contains(feature) {
            caps |= capability;
        }
    }
    caps
}

unsafe fn create_shader(
    device: Arc<Device>,
    descriptor: *const ffi::At1HalShaderModuleDescriptor,
    checks: wgt::ShaderRuntimeChecks,
) -> Result<Arc<ShaderModule>, String> {
    let desc = descriptor.as_ref().ok_or("null shader descriptor")?;
    let source = str_view(desc.code);
    let module =
        naga::front::wgsl::parse_str(&source).map_err(|error| error.emit_to_string(&source))?;
    let info = naga::valid::Validator::new(
        naga::valid::ValidationFlags::all(),
        naga_capabilities(&device),
    )
    .validate(&module)
    .map_err(|error| error.emit_to_string(&source))?;
    let entries = module
        .entry_points
        .iter()
        .enumerate()
        .map(|(index, entry)| ShaderEntry {
            name: entry.name.clone(),
            stage: entry.stage,
            bindings: reflect(&module, info.get_entry_point(index), entry.stage),
        })
        .collect();
    let label = label_view(desc.label);
    let raw = device
        .raw()
        .create_shader_module(
            &hal::ShaderModuleDescriptor {
                label: label.as_deref(),
                runtime_checks: checks,
            },
            hal::ShaderInput::Naga(hal::NagaShader {
                module: Cow::Owned(module),
                info,
                debug_source: Some(hal::DebugSource {
                    file_name: Cow::Owned(label.clone().unwrap_or_else(|| "at1.wgsl".into())),
                    source_code: Cow::Owned(source),
                }),
            }),
        )
        .map_err(|error| format!("HAL shader creation: {error}"))?;
    Ok(Arc::new(ShaderModule {
        device,
        raw: Some(raw),
        ordered_fragment: None,
        entries,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCompileShader(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalShaderModuleDescriptor,
) -> ffi::At1HalShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        create_shader(
            device.clone(),
            descriptor,
            wgt::ShaderRuntimeChecks::checked(),
        ),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCompileTrustedShader(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalShaderModuleDescriptor,
    checks: ffi::At1HalShaderRuntimeChecks,
) -> ffi::At1HalShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let checks = wgt::ShaderRuntimeChecks {
        bounds_checks: checks & ffi::At1HalShaderRuntimeChecks_BoundsChecks != 0,
        force_loop_bounding: checks & ffi::At1HalShaderRuntimeChecks_ForceLoopBounding != 0,
        // Integer division guards were unconditional in Naga 29. Preserve
        // that behavior for trusted shaders as well as checked modules.
        int_div_checks: true,
        ray_query_initialization_tracking: checks
            & ffi::At1HalShaderRuntimeChecks_RayQueryInitializationTracking
            != 0,
        task_shader_dispatch_tracking: checks
            & ffi::At1HalShaderRuntimeChecks_TaskShaderDispatchTracking
            != 0,
        mesh_shader_primitive_indices_clamp: checks
            & ffi::At1HalShaderRuntimeChecks_MeshShaderPrimitiveIndicesClamp
            != 0,
    };
    created(create_shader(device.clone(), descriptor, checks))
}

#[no_mangle]
pub unsafe extern "C" fn at1HalCompileOrderedFragmentShader(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalShaderModuleDescriptor,
    entry: ffi::At1HalStringView,
) -> ffi::At1HalShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    if !device.ordered_fragment_interlock {
        return ptr::null_mut();
    }
    created((|| {
        let desc = descriptor.as_ref().ok_or("null shader descriptor")?;
        let source = str_view(desc.code);
        let name = str_view(entry);
        let (ordered_fragment, index) =
            interlock::Shader::parse(&source, &name, naga_capabilities(&device))?;
        let entry = ShaderEntry {
            name,
            stage: naga::ShaderStage::Fragment,
            bindings: reflect(
                &ordered_fragment.module,
                ordered_fragment.info.get_entry_point(index),
                naga::ShaderStage::Fragment,
            ),
        };
        Ok(Arc::new(ShaderModule {
            device,
            raw: None,
            ordered_fragment: Some(ordered_fragment),
            entries: vec![entry],
        }))
    })())
}

unsafe fn ordered_fragment_stage(
    shader: &ShaderModule,
    index: usize,
    constants: &naga::back::PipelineConstants,
    layout: &PipelineLayout,
) -> Result<Option<ShaderModule>, String> {
    let Some(ordered) = &shader.ordered_fragment else {
        return Ok(None);
    };
    // Vulkan maps the sorted entries of each layout to consecutive native
    // descriptor slots. Raw SPIR-V must use the same map as a Naga stage.
    let mut binding_map = naga::back::spv::BindingMap::new();
    for (group, layout) in layout.groups.iter().enumerate() {
        for (binding, entry) in layout.entries.iter().enumerate() {
            binding_map.insert(
                naga::ResourceBinding { group: group as u32, binding: entry.binding },
                naga::back::spv::BindingInfo {
                    descriptor_set: group as u32,
                    binding: binding as u32,
                    binding_array_size: entry.count.map(|count| count.get()),
                },
            );
        }
    }
    let entry = &shader.entries[index].name;
    let words = ordered.emit(entry, constants, binding_map)?;
    let raw = shader.device.raw().create_shader_module(
        &hal::ShaderModuleDescriptor {
            label: Some(entry),
            runtime_checks: wgt::ShaderRuntimeChecks::checked(),
        },
        hal::ShaderInput::SpirV(&words),
    ).map_err(|error| format!("HAL ordered fragment shader: {error}"))?;
    Ok(Some(ShaderModule {
        device: shader.device.clone(),
        raw: Some(raw),
        ordered_fragment: None,
        entries: Vec::new(),
    }))
}

unsafe fn make_bgl(
    device: Arc<Device>,
    mut entries: Vec<wgt::BindGroupLayoutEntry>,
    label: Option<&str>,
) -> Result<Arc<BindGroupLayout>, String> {
    entries.sort_unstable_by_key(|entry| entry.binding);
    if entries
        .windows(2)
        .any(|pair| pair[0].binding == pair[1].binding)
    {
        return Err("duplicate bind group binding".into());
    }
    let raw = device
        .raw()
        .create_bind_group_layout(&hal::BindGroupLayoutDescriptor {
            label,
            flags: hal::BindGroupLayoutFlags::empty(),
            entries: &entries,
        })
        .map_err(|error| format!("HAL bind group layout: {error}"))?;
    Ok(Arc::new(BindGroupLayout {
        device,
        raw: Some(raw),
        entries,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateBindGroupLayout(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalBindGroupLayoutDescriptor,
) -> ffi::At1HalBindGroupLayout {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null bind group layout descriptor")?;
            let entries = slice(desc.entries, desc.entryCount)
                .iter()
                .map(convert::bgl_entry)
                .collect::<Result<_, _>>()?;
            make_bgl(device.clone(), entries, label_view(desc.label).as_deref())
        })(),
    )
}

unsafe fn make_layout(
    device: Arc<Device>,
    groups: Vec<Arc<BindGroupLayout>>,
    label: Option<&str>,
) -> Result<Arc<PipelineLayout>, String> {
    for group in &groups {
        same_device(&device, &group.device)?;
    }
    let raw_groups: Vec<_> = groups.iter().map(|group| Some(group.raw())).collect();
    let raw = device
        .raw()
        .create_pipeline_layout(&hal::PipelineLayoutDescriptor {
            label,
            flags: hal::PipelineLayoutFlags::FIRST_VERTEX_INSTANCE
                | hal::PipelineLayoutFlags::NUM_WORK_GROUPS,
            bind_group_layouts: &raw_groups,
            immediate_size: 0,
        })
        .map_err(|error| format!("HAL pipeline layout: {error}"))?;
    Ok(Arc::new(PipelineLayout {
        device,
        raw: Some(raw),
        groups,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreatePipelineLayout(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalPipelineLayoutDescriptor,
) -> ffi::At1HalPipelineLayout {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null pipeline layout descriptor")?;
            let groups = slice(desc.bindGroupLayouts, desc.bindGroupLayoutCount)
                .iter()
                .map(|&handle| {
                    if handle.is_null() {
                        Err("null bind group layout".to_string())
                    } else {
                        Ok(clone_handle::<BindGroupLayout, _>(handle))
                    }
                })
                .collect::<Result<Vec<_>, _>>()?;
            make_layout(device.clone(), groups, label_view(desc.label).as_deref())
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateBindGroup(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalBindGroupDescriptor,
) -> ffi::At1HalBindGroup {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        (|| {
            let desc = descriptor.as_ref().ok_or("null bind group descriptor")?;
            if desc.layout.is_null() {
                return Err("bind group layout is required".into());
            }
            let layout = clone_handle::<BindGroupLayout, _>(desc.layout);
            same_device(&device, &layout.device)?;
            let mut source: Vec<_> = slice(desc.entries, desc.entryCount).iter().collect();
            source.sort_unstable_by_key(|entry| entry.binding);
            if source.len() != layout.entries.len() {
                return Err("bind group entry count differs from its layout".into());
            }
            let mut buffers = Vec::new();
            let mut textures = Vec::new();
            let mut samplers = Vec::new();
            let mut resources = Vec::with_capacity(source.len());
            let mut ranges = Vec::new();
            let mut entries = Vec::new();
            let mut dynamic = Vec::new();
            for (input, binding) in source.iter().zip(&layout.entries) {
                if input.binding != binding.binding {
                    return Err("bind group bindings differ from its layout".into());
                }
                let index = match binding.ty {
                    wgt::BindingType::Buffer {
                        ty,
                        has_dynamic_offset,
                        min_binding_size,
                    } => {
                        if input.buffer.is_null() {
                            return Err("buffer binding is null".into());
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
                            return Err("buffer binding exceeds buffer extent".into());
                        }
                        if min_binding_size.is_some_and(|minimum| size < minimum.get()) {
                            return Err("buffer binding smaller than layout minimum".into());
                        }
                        let (usage, required, alignment) = match ty {
                            wgt::BufferBindingType::Uniform => (
                                wgt::BufferUses::UNIFORM,
                                ffi::At1HalBufferUsage_Uniform,
                                device.limits.min_uniform_buffer_offset_alignment as u64,
                            ),
                            wgt::BufferBindingType::Storage { read_only } => (
                                if read_only {
                                    wgt::BufferUses::STORAGE_READ_ONLY
                                } else {
                                    wgt::BufferUses::STORAGE_READ_WRITE
                                },
                                ffi::At1HalBufferUsage_Storage,
                                device.limits.min_storage_buffer_offset_alignment as u64,
                            ),
                        };
                        if buffer.usage & required == 0 || input.offset % alignment != 0 {
                            return Err("buffer binding usage or alignment is incompatible".into());
                        }
                        if has_dynamic_offset {
                            dynamic.push((input.offset, size, buffer.size, alignment));
                        }
                        let index = buffers.len() as u32;
                        resources.push(BindingResource::Buffer(index as usize));
                        ranges.push((input.offset, size));
                        buffers.push((buffer, usage));
                        index
                    }
                    wgt::BindingType::Sampler(_) => {
                        if input.sampler.is_null() {
                            return Err("sampler binding is null".into());
                        }
                        let sampler = clone_handle::<Sampler, _>(input.sampler);
                        same_device(&device, &sampler.device)?;
                        let index = samplers.len() as u32;
                        resources.push(BindingResource::Sampler);
                        samplers.push(sampler);
                        index
                    }
                    wgt::BindingType::Texture { .. } | wgt::BindingType::StorageTexture { .. } => {
                        if input.textureView.is_null() {
                            return Err("texture binding is null".into());
                        }
                        let view = clone_handle::<TextureView, _>(input.textureView);
                        same_device(&device, &view.texture.device)?;
                        let usage = match binding.ty {
                            wgt::BindingType::StorageTexture {
                                access,
                                format,
                                view_dimension,
                            } => {
                                if view.format != format
                                    || view.dimension != view_dimension
                                    || view.texture.usage & ffi::At1HalTextureUsage_StorageBinding
                                        == 0
                                {
                                    return Err(
                                        "storage texture binding differs from layout".into()
                                    );
                                }
                                match access {
                                    wgt::StorageTextureAccess::ReadOnly => {
                                        wgt::TextureUses::STORAGE_READ_ONLY
                                    }
                                    wgt::StorageTextureAccess::WriteOnly => {
                                        wgt::TextureUses::STORAGE_WRITE_ONLY
                                    }
                                    wgt::StorageTextureAccess::ReadWrite => {
                                        wgt::TextureUses::STORAGE_READ_WRITE
                                    }
                                    wgt::StorageTextureAccess::Atomic => {
                                        wgt::TextureUses::STORAGE_ATOMIC
                                    }
                                }
                            }
                            wgt::BindingType::Texture {
                                sample_type,
                                view_dimension,
                                multisampled,
                            } => {
                                if view.dimension != view_dimension
                                    || (view.texture.sample_count > 1) != multisampled
                                    || view.texture.usage & ffi::At1HalTextureUsage_TextureBinding
                                        == 0
                                {
                                    return Err(
                                        "sampled texture binding differs from layout".into()
                                    );
                                }
                                let actual = view
                                    .format
                                    .sample_type(Some(view.range.aspect), Some(device.features));
                                if actual != Some(sample_type)
                                    && !matches!(
                                        (actual, sample_type),
                                        (
                                            Some(wgt::TextureSampleType::Float {
                                                filterable: true
                                            }),
                                            wgt::TextureSampleType::Float { filterable: false }
                                        )
                                    )
                                {
                                    return Err("texture sample type differs from layout".into());
                                }
                                wgt::TextureUses::RESOURCE
                            }
                            _ => unreachable!(),
                        };
                        let index = textures.len() as u32;
                        resources.push(BindingResource::Texture(index as usize));
                        textures.push((view, usage));
                        index
                    }
                    _ => return Err("unsupported binding resource".into()),
                };
                entries.push(hal::BindGroupEntry {
                    binding: binding.binding,
                    resource_index: index,
                    count: 1,
                });
            }
            let raw_buffers: Vec<_> = buffers
                .iter()
                .zip(&ranges)
                .map(|((buffer, _), &(offset, size))| {
                    hal::BufferBinding::new_unchecked(buffer.raw(), offset, NonZeroU64::new(size))
                })
                .collect();
            let raw_samplers: Vec<_> = samplers.iter().map(|sampler| sampler.raw()).collect();
            let raw_textures: Vec<_> = textures
                .iter()
                .map(|(view, usage)| hal::TextureBinding {
                    view: view.raw(),
                    usage: *usage,
                })
                .collect();
            let label = label_view(desc.label);
            let raw = device
                .raw()
                .create_bind_group(&hal::BindGroupDescriptor {
                    label: label.as_deref(),
                    layout: layout.raw(),
                    buffers: &raw_buffers,
                    samplers: &raw_samplers,
                    textures: &raw_textures,
                    entries: &entries,
                    acceleration_structures: &[],
                    external_textures: &[],
                })
                .map_err(|error| format!("HAL bind group: {error}"))?;
            Ok(Arc::new(BindGroup {
                device: device.clone(),
                raw: Some(raw),
                layout,
                buffers,
                textures,
                samplers,
                resources,
                dynamic,
            }))
        })(),
    )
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
        .filter(|(_, entry)| {
            entry.stage == stage && (requested.is_empty() || entry.name == requested)
        });
    let selected = candidates
        .next()
        .map(|(index, _)| index)
        .ok_or_else(|| format!("missing {stage:?} entry point {requested:?}"))?;
    if candidates.next().is_some() {
        return Err(format!("ambiguous {stage:?} entry point"));
    }
    Ok(selected)
}

fn reflected_image_dimension(
    dimension: naga::ImageDimension,
    arrayed: bool,
) -> Result<wgt::TextureViewDimension, String> {
    Ok(match (dimension, arrayed) {
        (naga::ImageDimension::D2, false) => wgt::TextureViewDimension::D2,
        (naga::ImageDimension::D2, true) => wgt::TextureViewDimension::D2Array,
        _ => return Err("unsupported shader texture dimension".into()),
    })
}

fn storage_format(format: naga::StorageFormat) -> wgt::TextureFormat {
    use naga::StorageFormat as N;
    use wgt::TextureFormat as W;
    match format {
        N::R8Unorm => W::R8Unorm,
        N::R8Snorm => W::R8Snorm,
        N::R8Uint => W::R8Uint,
        N::R8Sint => W::R8Sint,
        N::R16Uint => W::R16Uint,
        N::R16Sint => W::R16Sint,
        N::R16Float => W::R16Float,
        N::Rg8Unorm => W::Rg8Unorm,
        N::Rg8Snorm => W::Rg8Snorm,
        N::Rg8Uint => W::Rg8Uint,
        N::Rg8Sint => W::Rg8Sint,
        N::R32Uint => W::R32Uint,
        N::R32Sint => W::R32Sint,
        N::R32Float => W::R32Float,
        N::Rg16Uint => W::Rg16Uint,
        N::Rg16Sint => W::Rg16Sint,
        N::Rg16Float => W::Rg16Float,
        N::Rgba8Unorm => W::Rgba8Unorm,
        N::Rgba8Snorm => W::Rgba8Snorm,
        N::Rgba8Uint => W::Rgba8Uint,
        N::Rgba8Sint => W::Rgba8Sint,
        N::Bgra8Unorm => W::Bgra8Unorm,
        N::Rgb10a2Uint => W::Rgb10a2Uint,
        N::Rgb10a2Unorm => W::Rgb10a2Unorm,
        N::Rg11b10Ufloat => W::Rg11b10Ufloat,
        N::R64Uint => W::R64Uint,
        N::Rg32Uint => W::Rg32Uint,
        N::Rg32Sint => W::Rg32Sint,
        N::Rg32Float => W::Rg32Float,
        N::Rgba16Uint => W::Rgba16Uint,
        N::Rgba16Sint => W::Rgba16Sint,
        N::Rgba16Float => W::Rgba16Float,
        N::Rgba32Uint => W::Rgba32Uint,
        N::Rgba32Sint => W::Rgba32Sint,
        N::Rgba32Float => W::Rgba32Float,
        N::R16Unorm => W::R16Unorm,
        N::R16Snorm => W::R16Snorm,
        N::Rg16Unorm => W::Rg16Unorm,
        N::Rg16Snorm => W::Rg16Snorm,
        N::Rgba16Unorm => W::Rgba16Unorm,
        N::Rgba16Snorm => W::Rgba16Snorm,
    }
}

/// Only globals reachable from this entry point become automatic bindings.
/// A module can contain several copy/composition helpers with disjoint bindings.
fn reflect(
    module: &naga::Module,
    info: &naga::valid::FunctionInfo,
    stage: naga::ShaderStage,
) -> Result<ShaderBindings, String> {
    let visibility = match stage {
        naga::ShaderStage::Vertex => wgt::ShaderStages::VERTEX,
        naga::ShaderStage::Fragment => wgt::ShaderStages::FRAGMENT,
        naga::ShaderStage::Compute => wgt::ShaderStages::COMPUTE,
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
        let ty = match variable.space {
            naga::AddressSpace::Uniform => wgt::BindingType::Buffer {
                ty: wgt::BufferBindingType::Uniform,
                has_dynamic_offset: false,
                min_binding_size: None,
            },
            naga::AddressSpace::Storage { access } => wgt::BindingType::Buffer {
                ty: wgt::BufferBindingType::Storage {
                    read_only: !access.contains(naga::StorageAccess::STORE),
                },
                has_dynamic_offset: false,
                min_binding_size: None,
            },
            naga::AddressSpace::Handle => match module.types[variable.ty].inner {
                naga::TypeInner::Sampler { comparison } => {
                    wgt::BindingType::Sampler(if comparison {
                        wgt::SamplerBindingType::Comparison
                    } else {
                        wgt::SamplerBindingType::Filtering
                    })
                }
                naga::TypeInner::Image {
                    dim,
                    arrayed,
                    class,
                } => {
                    let dimension = reflected_image_dimension(dim, arrayed)?;
                    match class {
                        naga::ImageClass::Sampled { kind, multi } => wgt::BindingType::Texture {
                            sample_type: match kind {
                                naga::ScalarKind::Float => wgt::TextureSampleType::Float {
                                    filterable: info
                                        .sampling_set
                                        .iter()
                                        .any(|pair| pair.image == handle),
                                },
                                naga::ScalarKind::Sint => wgt::TextureSampleType::Sint,
                                naga::ScalarKind::Uint => wgt::TextureSampleType::Uint,
                                _ => return Err("unsupported texture scalar type".into()),
                            },
                            view_dimension: dimension,
                            multisampled: multi,
                        },
                        naga::ImageClass::Depth { multi } => wgt::BindingType::Texture {
                            sample_type: wgt::TextureSampleType::Depth,
                            view_dimension: dimension,
                            multisampled: multi,
                        },
                        naga::ImageClass::Storage { format, access } => {
                            wgt::BindingType::StorageTexture {
                                access: if access.contains(naga::StorageAccess::ATOMIC) {
                                    wgt::StorageTextureAccess::Atomic
                                } else if access.contains(
                                    naga::StorageAccess::LOAD | naga::StorageAccess::STORE,
                                ) {
                                    wgt::StorageTextureAccess::ReadWrite
                                } else if access.contains(naga::StorageAccess::STORE) {
                                    wgt::StorageTextureAccess::WriteOnly
                                } else {
                                    wgt::StorageTextureAccess::ReadOnly
                                },
                                format: storage_format(format),
                                view_dimension: dimension,
                            }
                        }
                        _ => return Err("unsupported shader image binding".into()),
                    }
                }
                _ => return Err("unsupported shader handle binding".into()),
            },
            _ => return Err("unsupported shader binding address space".into()),
        };
        bindings.push((
            binding.group,
            wgt::BindGroupLayoutEntry {
                binding: binding.binding,
                visibility,
                ty,
                count: None,
            },
        ));
    }
    Ok(bindings)
}

fn binding_compatible(layout: &wgt::BindingType, shader: &wgt::BindingType) -> bool {
    match (layout, shader) {
        (wgt::BindingType::Buffer { ty: a, .. }, wgt::BindingType::Buffer { ty: b, .. }) => a == b,
        (
            wgt::BindingType::Texture {
                sample_type: a,
                view_dimension: ad,
                multisampled: am,
            },
            wgt::BindingType::Texture {
                sample_type: b,
                view_dimension: bd,
                multisampled: bm,
            },
        ) => {
            ad == bd
                && am == bm
                && (a == b
                    || matches!(
                        (a, b),
                        (
                            wgt::TextureSampleType::Float { filterable: true },
                            wgt::TextureSampleType::Float { filterable: false }
                        )
                    ))
        }
        (
            wgt::BindingType::Sampler(wgt::SamplerBindingType::NonFiltering),
            wgt::BindingType::Sampler(wgt::SamplerBindingType::Filtering),
        ) => true,
        _ => layout == shader,
    }
}

unsafe fn pipeline_layout(
    device: Arc<Device>,
    explicit: ffi::At1HalPipelineLayout,
    stages: &[(&ShaderModule, usize)],
) -> Result<(Arc<PipelineLayout>, UsedBindings), String> {
    let mut entries = BTreeMap::<(u32, u32), wgt::BindGroupLayoutEntry>::new();
    for &(shader, index) in stages {
        let bindings = shader.entries[index].bindings.as_ref().map_err(Clone::clone)?;
        for (group, next) in bindings.iter().cloned() {
            match entries.entry((group, next.binding)) {
                std::collections::btree_map::Entry::Vacant(slot) => {
                    slot.insert(next);
                }
                std::collections::btree_map::Entry::Occupied(mut slot) => {
                    let current = slot.get_mut();
                    if current.ty != next.ty {
                        match (&mut current.ty, next.ty) {
                            (
                                wgt::BindingType::Texture {
                                    sample_type: wgt::TextureSampleType::Float { filterable: a },
                                    view_dimension: ad,
                                    multisampled: am,
                                },
                                wgt::BindingType::Texture {
                                    sample_type: wgt::TextureSampleType::Float { filterable: b },
                                    view_dimension: bd,
                                    multisampled: bm,
                                },
                            ) if *ad == bd && *am == bm => {
                                *a |= b;
                            }
                            _ => return Err("shader stages disagree on a resource binding".into()),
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
                .and_then(|group| {
                    group.entries.binary_search_by_key(&binding, |entry| entry.binding)
                        .ok().map(|position| (position, &group.entries[position]))
                })
                .ok_or_else(|| format!("pipeline layout is missing binding {group}:{binding}"))?;
            if !actual.1.visibility.contains(required.visibility)
                || !binding_compatible(&actual.1.ty, &required.ty)
            {
                return Err(format!(
                    "pipeline layout binding {group}:{binding} differs from shader"
                ));
            }
            if used.last().is_none_or(|&(index, _)| index != group) {
                used.push((group, Vec::new()));
            }
            used.last_mut().unwrap().1.push(actual.0);
        }
        return Ok((layout, used));
    }
    let count = entries
        .keys()
        .next_back()
        .map_or(0, |&(group, _)| group + 1);
    if count > device.limits.max_bind_groups {
        return Err("shader exceeds device bind group limit".into());
    }
    let mut groups = Vec::with_capacity(count as usize);
    for group in 0..count {
        let bindings = entries
            .range((group, 0)..=(group, u32::MAX))
            .map(|(_, entry)| entry.clone())
            .collect();
        groups.push(make_bgl(device.clone(), bindings, None)?);
    }
    let used = groups.iter().enumerate()
        .filter(|(_, group)| !group.entries.is_empty())
        .map(|(index, group)| (index, (0..group.entries.len()).collect()))
        .collect();
    Ok((make_layout(device, groups, None)?, used))
}

unsafe fn constants(
    values: *const ffi::At1HalConstantEntry,
    count: usize,
) -> Result<naga::back::PipelineConstants, String> {
    let mut result = naga::back::PipelineConstants::default();
    for constant in slice(values, count) {
        let key = str_view(constant.key);
        if result.insert(key, constant.value).is_some() {
            return Err("duplicate shader override constant".into());
        }
    }
    Ok(result)
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateComputePipeline(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalComputePipelineDescriptor,
) -> ffi::At1HalComputePipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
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
            let (layout, used_bindings) = pipeline_layout(device.clone(), desc.layout, &[(shader, index)])?;
            let constants = constants(desc.compute.constants, desc.compute.constantCount)?;
            let label = label_view(desc.label);
            let raw = device
                .raw()
                .create_compute_pipeline(&hal::ComputePipelineDescriptor {
                    label: label.as_deref(),
                    layout: layout.raw(),
                    stage: hal::ProgrammableStage {
                        module: shader.raw(),
                        entry_point: &shader.entries[index].name,
                        constants: &constants,
                        zero_initialize_workgroup_memory: true,
                    },
                    cache: device.pipeline_cache(),
                })
                .map_err(|error| format!("HAL compute pipeline: {error}"))?;
            Ok(Arc::new(ComputePipeline {
                device: device.clone(),
                raw: Some(raw),
                layout,
                used_groups: used_bindings.iter().fold(0, |mask, (index, _)| mask | 1 << index),
                used_bindings,
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalDeviceCreateRenderPipeline(
    device: ffi::At1HalDevice,
    descriptor: *const ffi::At1HalRenderPipelineDescriptor,
) -> ffi::At1HalRenderPipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null render pipeline descriptor")?;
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
            let fragment = if let Some(fragment) = desc.fragment.as_ref() {
                if fragment.module.is_null() {
                    return Err("fragment shader is required".into());
                }
                let shader = ref_handle::<ShaderModule, _>(fragment.module);
                same_device(&device, &shader.device)?;
                let index = entry_point(
                    shader,
                    &str_view(fragment.entryPoint),
                    naga::ShaderStage::Fragment,
                )?;
                Some((fragment, shader, index))
            } else {
                None
            };
            let mut stages = vec![(vertex, vertex_index)];
            if let Some((_, shader, index)) = fragment {
                stages.push((shader, index));
            }
            let (layout, used_bindings) = pipeline_layout(device.clone(), desc.layout, &stages)?;
            let vertex_constants = constants(desc.vertex.constants, desc.vertex.constantCount)?;
            let fragment_constants = if let Some((descriptor, _, _)) = fragment {
                constants(descriptor.constants, descriptor.constantCount)?
            } else {
                naga::back::PipelineConstants::default()
            };
            let source_buffers = slice(desc.vertex.buffers, desc.vertex.bufferCount);
            if source_buffers.len() > hal::MAX_VERTEX_BUFFERS {
                return Err("vertex buffer layout exceeds HAL slot limit".into());
            }
            let used_vertex_slots = source_buffers.iter().enumerate().fold(0, |mask, (slot, entry)| {
                mask | (u32::from(entry.attributeCount != 0) << slot)
            });
            let attributes = source_buffers
                .iter()
                .map(|buffer| {
                    slice(buffer.attributes, buffer.attributeCount)
                        .iter()
                        .map(|attribute| {
                            Ok(wgt::VertexAttribute {
                                format: convert::vertex_format(attribute.format)
                                    .ok_or("unsupported vertex attribute format")?,
                                offset: attribute.offset,
                                shader_location: attribute.shaderLocation,
                            })
                        })
                        .collect::<Result<Vec<_>, String>>()
                })
                .collect::<Result<Vec<_>, String>>()?;
            let buffers: Vec<_> = source_buffers
                .iter()
                .zip(&attributes)
                .map(|(buffer, attributes)| (!attributes.is_empty()).then_some(hal::VertexBufferLayout {
                    array_stride: buffer.arrayStride,
                    step_mode: if buffer.stepMode == ffi::At1HalVertexStepMode_Instance {
                        wgt::VertexStepMode::Instance
                    } else {
                        wgt::VertexStepMode::Vertex
                    },
                    attributes,
                }))
                .collect();
            let targets = if let Some((descriptor, _, _)) = fragment {
                slice(descriptor.targets, descriptor.targetCount)
                    .iter()
                    .map(|target| {
                        if target.format == ffi::At1HalTextureFormat_Undefined {
                            return Ok(None);
                        }
                        Ok(Some(wgt::ColorTargetState {
                            format: convert::format(target.format)
                                .ok_or("unsupported color target format")?,
                            blend: target.blend.as_ref().map(convert::blend),
                            write_mask: wgt::ColorWrites::from_bits_truncate(
                                target.writeMask as u32,
                            ),
                        }))
                    })
                    .collect::<Result<Vec<_>, String>>()?
            } else {
                Vec::new()
            };
            // A colorless Vulkan pipeline still needs an explicit disabled
            // blend target. An empty target list loses later MRT write masks
            // after a depth-only draw on llvmpipe. A trailing unused attachment
            // is compatible with an absent reference (Vulkan render-pass
            // compatibility); it binds no image and writes no color.
            // Normalize only the backend descriptor. Public target counts and
            // the DX12/Metal attachment descriptions remain unchanged.
            let disabled_color = [None];
            let backend_targets = if targets.is_empty()
                && device.adapter.info.backend == wgt::Backend::Vulkan
            {
                &disabled_color[..]
            } else {
                &targets[..]
            };
            let depth_stencil = if let Some(depth) = desc.depthStencil.as_ref() {
                Some(convert::depth_stencil(depth).ok_or("unsupported depth/stencil format")?)
            } else {
                None
            };
            let ordered_fragment = if let Some((_, shader, index)) = fragment {
                ordered_fragment_stage(shader, index, &fragment_constants, &layout)?
            } else {
                None
            };
            let primitive = convert::primitive(&desc.primitive);
            let label = label_view(desc.label);
            let raw = device
                .raw()
                .create_render_pipeline(&hal::RenderPipelineDescriptor {
                    label: label.as_deref(),
                    layout: layout.raw(),
                    vertex_processor: hal::VertexProcessor::Standard {
                        vertex_buffers: &buffers,
                        vertex_stage: hal::ProgrammableStage {
                            module: vertex.raw(),
                            entry_point: &vertex.entries[vertex_index].name,
                            constants: &vertex_constants,
                            zero_initialize_workgroup_memory: true,
                        },
                    },
                    primitive,
                    depth_stencil,
                    multisample: wgt::MultisampleState {
                        count: desc.multisample.count.max(1),
                        mask: desc.multisample.mask as u64,
                        alpha_to_coverage_enabled: desc.multisample.alphaToCoverageEnabled != 0,
                    },
                    fragment_stage: fragment.map(|(_, shader, index)| hal::ProgrammableStage {
                        module: ordered_fragment.as_ref().unwrap_or(shader).raw(),
                        entry_point: &shader.entries[index].name,
                        constants: &fragment_constants,
                        zero_initialize_workgroup_memory: true,
                    }),
                    color_targets: backend_targets,
                    multiview_mask: None,
                    cache: device.pipeline_cache(),
                })
                .map_err(|error| format!("HAL render pipeline: {error}"))?;
            Ok(Arc::new(RenderPipeline {
                device: device.clone(),
                raw: Some(raw),
                layout,
                used_groups: used_bindings.iter().fold(0, |mask, (index, _)| mask | 1 << index),
                used_bindings,
                used_vertex_slots,
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1HalComputePipelineGetBindGroupLayout(
    pipeline: ffi::At1HalComputePipeline,
    index: u32,
) -> ffi::At1HalBindGroupLayout {
    if pipeline.is_null() {
        return ptr::null_mut();
    }
    let pipeline = ref_handle::<ComputePipeline, _>(pipeline);
    created(
        pipeline
            .layout
            .groups
            .get(index as usize)
            .cloned()
            .ok_or_else(|| "compute pipeline bind group index out of range".into()),
    )
}
#[no_mangle]
pub unsafe extern "C" fn at1HalRenderPipelineGetBindGroupLayout(
    pipeline: ffi::At1HalRenderPipeline,
    index: u32,
) -> ffi::At1HalBindGroupLayout {
    if pipeline.is_null() {
        return ptr::null_mut();
    }
    let pipeline = ref_handle::<RenderPipeline, _>(pipeline);
    created(
        pipeline
            .layout
            .groups
            .get(index as usize)
            .cloned()
            .ok_or_else(|| "render pipeline bind group index out of range".into()),
    )
}
