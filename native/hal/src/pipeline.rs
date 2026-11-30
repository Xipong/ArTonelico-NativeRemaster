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
    module: naga::Module,
    info: naga::valid::ModuleInfo,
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
    pub buffers: Vec<(Arc<Buffer>, wgt::BufferUses)>,
    pub textures: Vec<(Arc<TextureView>, wgt::TextureUses)>,
    samplers: Vec<Arc<Sampler>>,
    /// Bounds for dynamic buffer bindings in binding-number order.
    pub dynamic: Vec<(u64, u64, u64, u64)>, // base, size, buffer_size, alignment
}
pub(crate) struct ComputePipeline {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynComputePipeline>>,
    pub layout: Arc<PipelineLayout>,
}
pub(crate) struct RenderPipeline {
    pub device: Arc<Device>,
    raw: Option<Box<dyn hal::DynRenderPipeline>>,
    pub layout: Arc<PipelineLayout>,
}

macro_rules! resource {
    ($ty:ident, $raw:ident, $destroy:ident, $add:ident, $release:ident, $handle:ty) => {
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
        #[no_mangle]
        pub unsafe extern "C" fn $add(handle: $handle) {
            add_ref::<$ty, _>(handle);
        }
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
    wgpuShaderModuleAddRef,
    wgpuShaderModuleRelease,
    ffi::WGPUShaderModule
);
resource!(
    BindGroupLayout,
    DynBindGroupLayout,
    destroy_bind_group_layout,
    wgpuBindGroupLayoutAddRef,
    wgpuBindGroupLayoutRelease,
    ffi::WGPUBindGroupLayout
);
resource!(
    PipelineLayout,
    DynPipelineLayout,
    destroy_pipeline_layout,
    wgpuPipelineLayoutAddRef,
    wgpuPipelineLayoutRelease,
    ffi::WGPUPipelineLayout
);
resource!(
    BindGroup,
    DynBindGroup,
    destroy_bind_group,
    wgpuBindGroupAddRef,
    wgpuBindGroupRelease,
    ffi::WGPUBindGroup
);
resource!(
    ComputePipeline,
    DynComputePipeline,
    destroy_compute_pipeline,
    wgpuComputePipelineAddRef,
    wgpuComputePipelineRelease,
    ffi::WGPUComputePipeline
);
resource!(
    RenderPipeline,
    DynRenderPipeline,
    destroy_render_pipeline,
    wgpuRenderPipelineAddRef,
    wgpuRenderPipelineRelease,
    ffi::WGPURenderPipeline
);

fn created<T, H>(device: &Device, value: Result<Arc<T>, String>) -> *mut H {
    match value {
        Ok(object) => arc_handle(object),
        Err(message) => {
            device.report_error(ffi::WGPUErrorType_Validation, &message);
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
    descriptor: *const ffi::WGPUShaderModuleDescriptor,
    checks: wgt::ShaderRuntimeChecks,
) -> Result<Arc<ShaderModule>, String> {
    let desc = descriptor.as_ref().ok_or("null shader descriptor")?;
    let mut chain = desc.nextInChain;
    let mut source = None;
    while let Some(extension) = chain.as_ref() {
        match extension.sType {
            ffi::WGPUSType_ShaderSourceWGSL => {
                if source.is_some() {
                    return Err("multiple shader sources".into());
                }
                source = Some(str_view((*chain.cast::<ffi::WGPUShaderSourceWGSL>()).code));
            }
            _ => {
                return Err(format!(
                    "unsupported shader source extension {}",
                    extension.sType
                ))
            }
        }
        chain = extension.next;
    }
    let source = source.ok_or("WGSL source is required")?;
    let module =
        naga::front::wgsl::parse_str(&source).map_err(|error| error.emit_to_string(&source))?;
    let info = naga::valid::Validator::new(
        naga::valid::ValidationFlags::all(),
        naga_capabilities(&device),
    )
    .validate(&module)
    .map_err(|error| error.emit_to_string(&source))?;
    let label = label_view(desc.label);
    let raw = device
        .raw()
        .create_shader_module(
            &hal::ShaderModuleDescriptor {
                label: label.as_deref(),
                runtime_checks: checks,
            },
            hal::ShaderInput::Naga(hal::NagaShader {
                module: Cow::Owned(module.clone()),
                info: info.clone(),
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
        module,
        info,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateShaderModule(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUShaderModuleDescriptor,
) -> ffi::WGPUShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        create_shader(
            device.clone(),
            descriptor,
            wgt::ShaderRuntimeChecks::checked(),
        ),
    )
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateShaderModuleTrusted(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUShaderModuleDescriptor,
    checks: ffi::WGPUShaderRuntimeChecks,
) -> ffi::WGPUShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let checks = wgt::ShaderRuntimeChecks {
        bounds_checks: checks & ffi::WGPUShaderRuntimeChecks_BoundsChecks != 0,
        force_loop_bounding: checks & ffi::WGPUShaderRuntimeChecks_ForceLoopBounding != 0,
        ray_query_initialization_tracking: checks
            & ffi::WGPUShaderRuntimeChecks_RayQueryInitializationTracking
            != 0,
        task_shader_dispatch_tracking: checks
            & ffi::WGPUShaderRuntimeChecks_TaskShaderDispatchTracking
            != 0,
        mesh_shader_primitive_indices_clamp: checks
            & ffi::WGPUShaderRuntimeChecks_MeshShaderPrimitiveIndicesClamp
            != 0,
    };
    created(&device, create_shader(device.clone(), descriptor, checks))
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
pub unsafe extern "C" fn wgpuDeviceCreateBindGroupLayout(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUBindGroupLayoutDescriptor,
) -> ffi::WGPUBindGroupLayout {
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
            if !desc.nextInChain.is_null() {
                return Err("unsupported bind group layout extension".into());
            }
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
    immediate_size: u32,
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
            immediate_size,
        })
        .map_err(|error| format!("HAL pipeline layout: {error}"))?;
    Ok(Arc::new(PipelineLayout {
        device,
        raw: Some(raw),
        groups,
    }))
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreatePipelineLayout(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUPipelineLayoutDescriptor,
) -> ffi::WGPUPipelineLayout {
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
            if !desc.nextInChain.is_null() {
                return Err("unsupported pipeline layout extension".into());
            }
            if desc.immediateSize != 0 {
                return Err("immediate data is not used by the game HAL interface".into());
            }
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
            make_layout(device.clone(), groups, 0, label_view(desc.label).as_deref())
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateBindGroup(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUBindGroupDescriptor,
) -> ffi::WGPUBindGroup {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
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
            let mut ranges = Vec::new();
            let mut entries = Vec::new();
            let mut dynamic = Vec::new();
            for (input, binding) in source.iter().zip(&layout.entries) {
                if input.binding != binding.binding {
                    return Err("bind group bindings differ from its layout".into());
                }
                if !input.nextInChain.is_null() {
                    return Err("bind group arrays/extensions are not supported".into());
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
                        if buffer.destroyed.load(Ordering::Acquire) {
                            return Err("bind group refers to a destroyed buffer".into());
                        }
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
                                ffi::WGPUBufferUsage_Uniform,
                                device.limits.min_uniform_buffer_offset_alignment as u64,
                            ),
                            wgt::BufferBindingType::Storage { read_only } => (
                                if read_only {
                                    wgt::BufferUses::STORAGE_READ_ONLY
                                } else {
                                    wgt::BufferUses::STORAGE_READ_WRITE
                                },
                                ffi::WGPUBufferUsage_Storage,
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
                        samplers.push(sampler);
                        index
                    }
                    wgt::BindingType::Texture { .. } | wgt::BindingType::StorageTexture { .. } => {
                        if input.textureView.is_null() {
                            return Err("texture binding is null".into());
                        }
                        let view = clone_handle::<TextureView, _>(input.textureView);
                        same_device(&device, &view.texture.device)?;
                        if view.texture.destroyed.load(Ordering::Acquire) {
                            return Err("bind group refers to a destroyed texture".into());
                        }
                        let usage = match binding.ty {
                            wgt::BindingType::StorageTexture {
                                access,
                                format,
                                view_dimension,
                            } => {
                                if view.format != format
                                    || view.dimension != view_dimension
                                    || view.texture.usage & ffi::WGPUTextureUsage_StorageBinding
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
                                    || view.texture.usage & ffi::WGPUTextureUsage_TextureBinding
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
        .module
        .entry_points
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
        (naga::ImageDimension::D1, false) => wgt::TextureViewDimension::D1,
        (naga::ImageDimension::D2, false) => wgt::TextureViewDimension::D2,
        (naga::ImageDimension::D2, true) => wgt::TextureViewDimension::D2Array,
        (naga::ImageDimension::D3, false) => wgt::TextureViewDimension::D3,
        (naga::ImageDimension::Cube, false) => wgt::TextureViewDimension::Cube,
        (naga::ImageDimension::Cube, true) => wgt::TextureViewDimension::CubeArray,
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
    shader: &ShaderModule,
    index: usize,
) -> Result<Vec<(u32, wgt::BindGroupLayoutEntry)>, String> {
    let entry = &shader.module.entry_points[index];
    let info = shader.info.get_entry_point(index);
    let visibility = match entry.stage {
        naga::ShaderStage::Vertex => wgt::ShaderStages::VERTEX,
        naga::ShaderStage::Fragment => wgt::ShaderStages::FRAGMENT,
        naga::ShaderStage::Compute => wgt::ShaderStages::COMPUTE,
        _ => return Err("unsupported programmable stage".into()),
    };
    let mut bindings = Vec::new();
    for (handle, variable) in shader.module.global_variables.iter() {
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
            naga::AddressSpace::Handle => match shader.module.types[variable.ty].inner {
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
    explicit: ffi::WGPUPipelineLayout,
    stages: &[(&ShaderModule, usize)],
) -> Result<Arc<PipelineLayout>, String> {
    let mut entries = BTreeMap::<(u32, u32), wgt::BindGroupLayoutEntry>::new();
    for &(shader, index) in stages {
        for (group, next) in reflect(shader, index)? {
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
        for ((group, binding), required) in entries {
            let actual = layout
                .groups
                .get(group as usize)
                .and_then(|group| group.entries.iter().find(|entry| entry.binding == binding))
                .ok_or_else(|| format!("pipeline layout is missing binding {group}:{binding}"))?;
            if !actual.visibility.contains(required.visibility)
                || !binding_compatible(&actual.ty, &required.ty)
            {
                return Err(format!(
                    "pipeline layout binding {group}:{binding} differs from shader"
                ));
            }
        }
        return Ok(layout);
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
    make_layout(device, groups, 0, None)
}

unsafe fn constants(
    values: *const ffi::WGPUConstantEntry,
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
pub unsafe extern "C" fn wgpuDeviceCreateComputePipeline(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPUComputePipelineDescriptor,
) -> ffi::WGPUComputePipeline {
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
            if !desc.nextInChain.is_null() || !desc.compute.nextInChain.is_null() {
                return Err("unsupported compute pipeline extension".into());
            }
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
            let layout = pipeline_layout(device.clone(), desc.layout, &[(shader, index)])?;
            let constants = constants(desc.compute.constants, desc.compute.constantCount)?;
            let label = label_view(desc.label);
            let raw = device
                .raw()
                .create_compute_pipeline(&hal::ComputePipelineDescriptor {
                    label: label.as_deref(),
                    layout: layout.raw(),
                    stage: hal::ProgrammableStage {
                        module: shader.raw(),
                        entry_point: &shader.module.entry_points[index].name,
                        constants: &constants,
                        zero_initialize_workgroup_memory: true,
                    },
                    cache: None,
                })
                .map_err(|error| format!("HAL compute pipeline: {error}"))?;
            Ok(Arc::new(ComputePipeline {
                device: device.clone(),
                raw: Some(raw),
                layout,
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn wgpuDeviceCreateRenderPipeline(
    device: ffi::WGPUDevice,
    descriptor: *const ffi::WGPURenderPipelineDescriptor,
) -> ffi::WGPURenderPipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(
        &device,
        (|| {
            let desc = descriptor
                .as_ref()
                .ok_or("null render pipeline descriptor")?;
            if !desc.nextInChain.is_null() || !desc.vertex.nextInChain.is_null() {
                return Err("unsupported render pipeline extension".into());
            }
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
                if fragment.module.is_null() || !fragment.nextInChain.is_null() {
                    return Err("invalid fragment stage".into());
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
            let layout = pipeline_layout(device.clone(), desc.layout, &stages)?;
            let vertex_constants = constants(desc.vertex.constants, desc.vertex.constantCount)?;
            let fragment_constants = if let Some((descriptor, _, _)) = fragment {
                constants(descriptor.constants, descriptor.constantCount)?
            } else {
                naga::back::PipelineConstants::default()
            };
            let source_buffers = slice(desc.vertex.buffers, desc.vertex.bufferCount);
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
                .map(|(buffer, attributes)| hal::VertexBufferLayout {
                    array_stride: buffer.arrayStride,
                    step_mode: if buffer.stepMode == ffi::WGPUVertexStepMode_Instance {
                        wgt::VertexStepMode::Instance
                    } else {
                        wgt::VertexStepMode::Vertex
                    },
                    attributes,
                })
                .collect();
            let targets = if let Some((descriptor, _, _)) = fragment {
                slice(descriptor.targets, descriptor.targetCount)
                    .iter()
                    .map(|target| {
                        if target.format == ffi::WGPUTextureFormat_Undefined {
                            return Ok(None);
                        }
                        if !target.nextInChain.is_null() {
                            return Err("unsupported color target extension".to_string());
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
            let depth_stencil = if let Some(depth) = desc.depthStencil.as_ref() {
                if !depth.nextInChain.is_null() {
                    return Err("unsupported depth/stencil extension".into());
                }
                Some(convert::depth_stencil(depth).ok_or("unsupported depth/stencil format")?)
            } else {
                None
            };
            let mut primitive = convert::primitive(&desc.primitive);
            let mut extension = desc.primitive.nextInChain;
            while let Some(chain) = extension.as_ref() {
                if chain.sType != ffi::WGPUSType_PrimitiveStateExtras {
                    return Err("unsupported primitive state extension".into());
                }
                let extras = &*extension.cast::<ffi::WGPUPrimitiveStateExtras>();
                primitive.polygon_mode = match extras.polygonMode {
                    ffi::WGPUPolygonMode_Fill => wgt::PolygonMode::Fill,
                    ffi::WGPUPolygonMode_Line
                        if device.features.contains(wgt::Features::POLYGON_MODE_LINE) =>
                    {
                        wgt::PolygonMode::Line
                    }
                    ffi::WGPUPolygonMode_Point
                        if device.features.contains(wgt::Features::POLYGON_MODE_POINT) =>
                    {
                        wgt::PolygonMode::Point
                    }
                    _ => return Err("unsupported polygon mode or required feature missing".into()),
                };
                primitive.conservative = extras.conservative != 0;
                if primitive.conservative
                    && (!device
                        .features
                        .contains(wgt::Features::CONSERVATIVE_RASTERIZATION)
                        || primitive.polygon_mode != wgt::PolygonMode::Fill)
                {
                    return Err("unsupported conservative rasterization".into());
                }
                extension = chain.next;
            }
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
                            entry_point: &vertex.module.entry_points[vertex_index].name,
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
                        module: shader.raw(),
                        entry_point: &shader.module.entry_points[index].name,
                        constants: &fragment_constants,
                        zero_initialize_workgroup_memory: true,
                    }),
                    color_targets: &targets,
                    multiview_mask: None,
                    cache: None,
                })
                .map_err(|error| format!("HAL render pipeline: {error}"))?;
            Ok(Arc::new(RenderPipeline {
                device: device.clone(),
                raw: Some(raw),
                layout,
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn wgpuComputePipelineGetBindGroupLayout(
    pipeline: ffi::WGPUComputePipeline,
    index: u32,
) -> ffi::WGPUBindGroupLayout {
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
            .ok_or_else(|| "compute pipeline bind group index out of range".into()),
    )
}
#[no_mangle]
pub unsafe extern "C" fn wgpuRenderPipelineGetBindGroupLayout(
    pipeline: ffi::WGPURenderPipeline,
    index: u32,
) -> ffi::WGPUBindGroupLayout {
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
            .ok_or_else(|| "render pipeline bind group index out of range".into()),
    )
}
