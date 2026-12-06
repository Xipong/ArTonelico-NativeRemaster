//! Native Vulkan descriptors and pipelines. WGSL is parsed once; each selected
//! entry/override variant is emitted once and shared across fixed-function PSOs.
use crate::ffi::*;
use crate::*;
use ash::vk::{self, TaggedStructure};
use naga::back::{spv, PipelineConstants};
use std::{borrow::Cow, collections::BTreeMap, ffi::CString, ptr, sync::OnceLock};

type ShaderBindings = Vec<(naga::ResourceBinding, vk::DescriptorType)>;
type StageConstants = Vec<(String, u64)>;
struct ShaderEntry {
    name: String,
    stage: naga::ShaderStage,
    bindings: Result<ShaderBindings, String>,
    prepared: Option<PreparedShader>,
    // Owned by the caller's WGSL module. On a device without maintenance5,
    // each specialized entry also caches its native shader module, avoiding
    // repeated driver-object creation for fixed-function pipeline variants.
    spirv: Mutex<BTreeMap<StageConstants, Arc<OnceLock<Result<Arc<ShaderBinary>, String>>>>>,
}
struct PreparedShader {
    words: &'static [u32],
    // A native driver object and graphics-library owner, never a source compiler.
    binary: OnceLock<Result<Arc<ShaderBinary>, String>>,
}
impl ShaderEntry {
    fn driver_name(&self) -> &str {
        if self.prepared.is_some() { "main" } else { &self.name }
    }
}
struct PreparedEntry {
    name: &'static str,
    stage: naga::ShaderStage,
    bindings: &'static [(u32, u32, vk::DescriptorType)],
    words: &'static [u32],
}
include!(concat!(env!("OUT_DIR"), "/shader_programs.rs"));

struct ShaderBinary {
    words: Cow<'static, [u32]>,
    module: Option<NativeShaderModule>,
    libraries: Mutex<BTreeMap<(Vec<vk::DescriptorSetLayout>, u32, StageRasterState), LibrarySlot>>,
}

type LibrarySlot = Arc<OnceLock<Result<Arc<StageLibrary>, String>>>;

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum StageRasterState {
    Vertex { cull_mode: u32, front_face: i32 },
    Fragment,
}

struct StageLibrary {
    layout: Arc<PipelineLayout>,
    raw: vk::Pipeline,
}
impl Drop for StageLibrary {
    fn drop(&mut self) {
        unsafe { self.layout.device.raw.destroy_pipeline(self.raw, None) }
    }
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
    // Each binary represents exactly one compiled entry and override set.
    // Retaining the library layout pins each descriptor set layout handle
    // used as a cache key for the lifetime of this shader.
    fn library(
        &self,
        layout: &Arc<PipelineLayout>,
        state: StageRasterState,
        compile: impl FnOnce(vk::PipelineLayout) -> Result<vk::Pipeline, String>,
    ) -> Result<Arc<StageLibrary>, String> {
        // The pre-raster library keeps the complete public layout. Its union
        // with the fragment library therefore retains even empty/compute-only
        // sets in the caller's binding interface.
        let count = match state {
            StageRasterState::Vertex { .. } => layout.sets.len(),
            StageRasterState::Fragment => layout.sets.iter().rposition(|set| {
                set.entries.iter().any(|binding| binding.visibility & At1VkShaderStage_Fragment != 0)
            }).map_or(0, |index| index + 1),
        };
        let sets = &layout.sets[..count];
        let handles = sets.iter().map(|set| set.raw).collect();
        let key = (handles, layout.push_constant_bytes, state);
        let slot = self.libraries.lock().entry(key).or_default().clone();
        let library = slot.get_or_init(|| {
            let layout = if count == layout.sets.len() {
                layout.clone()
            } else {
                unsafe {
                    make_layout(layout.device.clone(), sets.to_vec(), layout.push_constant_bytes,
                                vk::PipelineLayoutCreateFlags::INDEPENDENT_SETS_EXT)
                }?
            };
            compile(layout.raw).map(|raw| Arc::new(StageLibrary { layout, raw }))
        });
        library.clone()
    }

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
    source: Option<Arc<interlock::Shader>>,
    ordered_fragment: bool,
    color_input: Option<(naga::ResourceBinding, naga::StorageFormat)>,
    entries: Vec<ShaderEntry>,
}
#[derive(Default)]
struct DescriptorPools {
    pages: Vec<vk::DescriptorPool>,
    unallocated_in_last: u32,
    available: Vec<vk::DescriptorSet>,
}
pub(crate) struct DescriptorSetLayout {
    pub device: Arc<Device>,
    pub raw: vk::DescriptorSetLayout,
    pub entries: Vec<At1VkDescriptorSetLayoutEntry>,
    pools: Mutex<DescriptorPools>,
}
pub(crate) struct PipelineLayout {
    pub device: Arc<Device>,
    pub raw: vk::PipelineLayout,
    pub sets: Vec<Arc<DescriptorSetLayout>>,
    pub push_constant_bytes: u32,
    library_layout: OnceLock<Result<Arc<PipelineLayout>, String>>,
}
pub(crate) struct DescriptorSet {
    pub device: Arc<Device>,
    pub raw: vk::DescriptorSet,
    pub layout: Arc<DescriptorSetLayout>,
    resources: Vec<BindingResource>,
    /// Dynamic buffer bounds in ascending binding-number order.
    pub dynamic: Vec<(u64, u64, u64, u64)>,
}
impl DescriptorSet {
    pub(crate) fn input_attachment(&self, binding: u32) -> Option<&Texture> {
        let index = self.layout.entries.binary_search_by_key(&binding, |entry| entry.binding).ok()?;
        match self.resources.get(index)? {
            BindingResource::Texture(image) => Some(image),
            _ => None,
        }
    }
}
enum BindingResource {
    Buffer(Arc<Buffer>),
    Texture(Arc<Texture>),
    Sampler(Arc<Sampler>),
}
pub(crate) struct ComputePipeline {
    pub device: Arc<Device>,
    pub raw: vk::Pipeline,
    pub layout: Arc<PipelineLayout>,
    pub used_sets: u64,
}
pub(crate) struct RenderProgram {
    _libraries: Option<[Arc<StageLibrary>; 2]>,
    pub color_input: Option<naga::ResourceBinding>,
    pub device: Arc<Device>,
    pub raw: vk::Pipeline,
    pub layout: Arc<PipelineLayout>,
    pub used_sets: u64,
    pub used_vertex_slots: u32,
    pub color_formats: Vec<vk::Format>,
    pub depth_format: Option<vk::Format>,
}

#[derive(Clone)]
pub(crate) struct RasterState {
    pub parameters: [u32; AT1_VK_RASTER_PARAMETER_WORDS as usize],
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
        let mut parameters = [0; AT1_VK_RASTER_PARAMETER_WORDS as usize];
        parameters[15] = 4; // Generic authored vertex path; every material sets its own value.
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

reference_api!(ShaderModule, at1VkShaderModuleRelease, At1VkShaderModule);
reference_api!(
    DescriptorSetLayout,
    at1VkDescriptorSetLayoutRelease,
    At1VkDescriptorSetLayout
);
reference_api!(
    PipelineLayout,
    at1VkPipelineLayoutRelease,
    At1VkPipelineLayout
);
reference_api!(
    DescriptorSet,
    at1VkDescriptorSetRelease,
    At1VkDescriptorSet,
    at1VkDescriptorSetAddRef
);
reference_api!(
    ComputePipeline,
    at1VkComputePipelineRelease,
    At1VkComputePipeline
);
reference_api!(
    RenderPipeline,
    at1VkRenderPipelineRelease,
    At1VkRenderPipeline,
    at1VkRenderPipelineAddRef
);

impl Drop for ShaderModule {
    fn drop(&mut self) {
        self.device
            .counters
            .shader_modules
            .fetch_sub(1, Ordering::Relaxed);
    }
}
impl Drop for DescriptorSetLayout {
    fn drop(&mut self) {
        unsafe {
            for pool in self.pools.get_mut().pages.drain(..) {
                self.device.raw.destroy_descriptor_pool(pool, None);
            }
            self.device
                .raw
                .destroy_descriptor_set_layout(self.raw, None);
            self.device
                .counters
                .descriptor_set_layouts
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
impl Drop for DescriptorSet {
    fn drop(&mut self) {
        // Recorded commands retain the wrapper through timeline completion.
        // Once its final owner releases it, the next complete descriptor write
        // may reuse the native set without retaining any of the old resources.
        self.layout.pools.lock().available.push(self.raw);
        self.device.counters.descriptor_sets.fetch_sub(1, Ordering::Relaxed);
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
            device.report_error(At1VkErrorType_Validation, &error);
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
    // Conservative depth execution modes are core Vulkan/SPIR-V. They
    // permit early rejection without forcing depth writes before discard.
    let mut caps = C::SHADER_FLOAT16_IN_FLOAT32 | C::IMMEDIATES | C::EARLY_DEPTH_TEST;
    if device.has_feature(At1VkFeatureName_DualSourceBlending) {
        caps |= C::DUAL_SOURCE_BLENDING;
    }
    if device.has_feature(At1VkFeatureName_PrimitiveIndex) {
        caps |= C::PRIMITIVE_INDEX;
    }
    caps
}
unsafe fn create_shader(
    device: Arc<Device>,
    descriptor: *const At1VkShaderModuleDescriptor,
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
            bindings: shader_bindings(&module, info.get_entry_point(index)),
            prepared: None,
            spirv: Mutex::new(BTreeMap::new()),
        })
        .collect();
    device
        .counters
        .shader_modules
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(ShaderModule {
        device,
        source: Some(Arc::new(interlock::Shader { module, info })),
        entries,
        ordered_fragment: false,
        color_input: None,
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkCompileShader(
    device: At1VkDevice,
    descriptor: *const At1VkShaderModuleDescriptor,
) -> At1VkShaderModule {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    created(&device, create_shader(device.clone(), descriptor))
}
/// Load a finite, build-validated program. The runtime cannot supply source,
/// request new variants or rewrite the embedded words through this API.
#[no_mangle]
pub unsafe extern "C" fn at1VkLoadShaderProgram(
    handle: At1VkDevice, program: At1VkShaderProgram,
) -> At1VkShaderModule {
    if handle.is_null() { return ptr::null_mut(); }
    let device = clone_handle::<Device, _>(handle);
    let Some(prepared) = prepared_program(program) else {
        return created::<ShaderModule, _>(&device, Err("unknown prepared shader program".into()));
    };
    let color_input = match program {
        At1VkShaderProgram_Ct24Local | At1VkShaderProgram_RasterScreenLocal =>
            Some((naga::ResourceBinding { group: 1, binding: 6 }, naga::StorageFormat::Rgba8Unorm)),
        At1VkShaderProgram_RasterCoveredField =>
            Some((naga::ResourceBinding { group: 2, binding: 6 }, naga::StorageFormat::R32Uint)),
        At1VkShaderProgram_FixtureLocalColor =>
            Some((naga::ResourceBinding { group: 0, binding: 0 }, naga::StorageFormat::Rgba8Unorm)),
        At1VkShaderProgram_FixtureLocalInteger =>
            Some((naga::ResourceBinding { group: 0, binding: 0 }, naga::StorageFormat::R32Uint)),
        _ => None,
    };
    if color_input.is_some() && !device.has_feature(At1VkFeatureName_OrderedColorAttachmentRead) {
        return created::<ShaderModule, _>(&device, Err("ordered attachment read unavailable".into()));
    }
    if program == At1VkShaderProgram_RasterMapOrdered && !device.ordered_fragment_interlock {
        return created::<ShaderModule, _>(&device, Err("ordered fragment interlock unavailable".into()));
    }
    let entries = prepared.iter().map(|entry| ShaderEntry {
        name: entry.name.into(),
        stage: entry.stage,
        bindings: Ok(entry.bindings.iter().map(|&(group, binding, kind)|
            (naga::ResourceBinding { group, binding }, kind)).collect()),
        prepared: Some(PreparedShader { words: entry.words, binary: OnceLock::new() }),
        spirv: Mutex::new(BTreeMap::new()),
    }).collect();
    device.counters.shader_modules.fetch_add(1, Ordering::Relaxed);
    arc_handle(Arc::new(ShaderModule {
        device, source: None, ordered_fragment: false, color_input, entries,
    }))
}
fn color_input_shader(
    shader: &ShaderModule, name: String, group: u32, binding: u32,
) -> Result<Arc<ShaderModule>, String> {
    if !shader.device.has_feature(At1VkFeatureName_OrderedColorAttachmentRead) {
        return Err("ordered attachment read unavailable".into());
    }
    if shader.ordered_fragment || shader.color_input.is_some() {
        return Err("color input requires a regular shader module".into());
    }
    let entry = shader.entries.iter().find(|entry| {
        entry.stage == naga::ShaderStage::Fragment && entry.name == name
    }).ok_or("missing local fragment entry")?;
    let slot = naga::ResourceBinding { group, binding };
    let mut bindings = entry.bindings.clone()?;
    let (_, kind) = bindings.iter_mut().find(|(key, _)| *key == slot).ok_or("unused attachment binding")?;
    if *kind != vk::DescriptorType::STORAGE_IMAGE { return Err("expected a storage image local input".into()); }
    let source = shader.source.as_ref().ok_or("prepared programs declare attachment inputs at build time")?;
    let format = source.module.global_variables.iter().find_map(|(_, v)| {
        if v.binding != Some(slot) { return None; }
        match source.module.types[v.ty].inner {
            naga::TypeInner::Image { dim: naga::ImageDimension::D2, arrayed: false,
                class: naga::ImageClass::Storage {
                    format: format @ (naga::StorageFormat::Rgba8Unorm | naga::StorageFormat::R32Uint),
                    access: naga::StorageAccess::LOAD } } => Some(format),
            _ => None,
        }
    }).ok_or("local color input requires read-only rgba8unorm or r32uint")?;
    *kind = vk::DescriptorType::INPUT_ATTACHMENT;
    shader.device.counters.shader_modules.fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(ShaderModule {
        device: shader.device.clone(),
        source: shader.source.clone(),
        ordered_fragment: false,
        color_input: Some((slot, format)),
        entries: vec![ShaderEntry {
            name, stage: entry.stage, bindings: Ok(bindings),
            prepared: None,
            spirv: Mutex::new(BTreeMap::new()),
        }],
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkShaderColorInput(
    handle: At1VkShaderModule, entry: At1VkStringView, group: u32, binding: u32,
) -> At1VkShaderModule {
    if handle.is_null() { return ptr::null_mut(); }
    let shader = clone_handle::<ShaderModule, _>(handle);
    created(&shader.device, color_input_shader(&shader, str_view(entry), group, binding))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkCompileColorInputShader(
    handle: At1VkDevice, descriptor: *const At1VkShaderModuleDescriptor,
    entry: At1VkStringView, group: u32, binding: u32,
) -> At1VkShaderModule {
    if handle.is_null() { return ptr::null_mut(); }
    let device = clone_handle::<Device, _>(handle);
    let result = if device.has_feature(At1VkFeatureName_OrderedColorAttachmentRead) {
        create_shader(device.clone(), descriptor).and_then(|shader| {
            color_input_shader(&shader, str_view(entry), group, binding)
        })
    } else {
        Err("ordered attachment read unavailable".into())
    };
    created(&device, result)
}
#[no_mangle]
pub unsafe extern "C" fn at1VkCompileOrderedFragmentShader(
    device: At1VkDevice,
    descriptor: *const At1VkShaderModuleDescriptor,
    entry: At1VkStringView,
) -> At1VkShaderModule {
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
            let bindings = shader_bindings(
                &ordered.module,
                ordered.info.get_entry_point(index),
            );
            device
                .counters
                .shader_modules
                .fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(ShaderModule {
                device: device.clone(),
                source: Some(Arc::new(ordered)),
                ordered_fragment: true,
                color_input: None,
                entries: vec![ShaderEntry {
                    name,
                    stage: naga::ShaderStage::Fragment,
                    bindings,
                    prepared: None,
                    spirv: Mutex::new(BTreeMap::new()),
                }],
            }))
        })(),
    )
}

impl DescriptorSetLayout {
    unsafe fn allocate(&self) -> Result<vk::DescriptorSet, String> {
        const SETS: u32 = 64;
        let layouts = [self.raw];
        let mut pools = self.pools.lock();
        if let Some(set) = pools.available.pop() {
            return Ok(set);
        }
        if pools.unallocated_in_last != 0 {
            let pool = *pools.pages.last().unwrap();
            let info = vk::DescriptorSetAllocateInfo::default()
                .descriptor_pool(pool)
                .set_layouts(&layouts);
            match self.device.raw.allocate_descriptor_sets(&info) {
                Ok(sets) => {
                    pools.unallocated_in_last -= 1;
                    return Ok(sets[0]);
                }
                Err(vk::Result::ERROR_OUT_OF_POOL_MEMORY | vk::Result::ERROR_FRAGMENTED_POOL) => {
                    pools.unallocated_in_last = 0
                }
                Err(e) => return Err(format!("Vulkan descriptor allocation: {e}")),
            }
        }
        let mut counts = BTreeMap::<i32, u32>::new();
        for entry in &self.entries {
            *counts
                .entry(entry.type_ as i32)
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
            .pool_sizes(&sizes);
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
                pools.pages.push(pool);
                pools.unallocated_in_last = SETS - 1;
                Ok(sets[0])
            }
            Err(e) => {
                self.device.raw.destroy_descriptor_pool(pool, None);
                Err(format!("Vulkan descriptor allocation: {e}"))
            }
        }
    }
}
unsafe fn make_bgl(
    device: Arc<Device>,
    mut entries: Vec<At1VkDescriptorSetLayoutEntry>,
) -> Result<Arc<DescriptorSetLayout>, String> {
    for entry in &entries {
        let stages = At1VkShaderStage_Vertex | At1VkShaderStage_Fragment | At1VkShaderStage_Compute;
        if entry.visibility == 0 || entry.visibility & !stages != 0 {
            return Err("invalid descriptor stage visibility".into());
        }
    }
    entries.sort_unstable_by_key(|e| e.binding);
    if entries.windows(2).any(|p| p[0].binding == p[1].binding) {
        return Err("duplicate descriptor binding".into());
    }
    let bindings = entries
        .iter()
        .map(|e| {
            vk::DescriptorSetLayoutBinding::default()
                .binding(e.binding)
                .descriptor_type(vk::DescriptorType::from_raw(e.type_ as i32))
                .descriptor_count(1)
                .stage_flags(vk::ShaderStageFlags::from_raw(e.visibility))
        })
        .collect::<Vec<_>>();
    let info = vk::DescriptorSetLayoutCreateInfo::default().bindings(&bindings);
    let mut support = vk::DescriptorSetLayoutSupport::default();
    device.raw.get_descriptor_set_layout_support(&info, &mut support);
    if support.supported == vk::FALSE {
        return Err("Vulkan device cannot support this descriptor set layout".into());
    }
    let raw = device.raw.create_descriptor_set_layout(&info, None)
        .map_err(|e| format!("Vulkan descriptor layout: {e}"))?;
    device
        .counters
        .descriptor_set_layouts
        .fetch_add(1, Ordering::Relaxed);
    Ok(Arc::new(DescriptorSetLayout {
        device,
        raw,
        entries,
        pools: Mutex::new(DescriptorPools::default()),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateDescriptorSetLayout(
    device: At1VkDevice,
    descriptor: *const At1VkDescriptorSetLayoutDescriptor,
) -> At1VkDescriptorSetLayout {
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
    sets: Vec<Arc<DescriptorSetLayout>>,
    push_constant_bytes: u32,
    flags: vk::PipelineLayoutCreateFlags,
) -> Result<Arc<PipelineLayout>, String> {
    if sets.len() > device.adapter.properties.limits.max_bound_descriptor_sets.min(MAX_DESCRIPTOR_SETS) as usize {
        return Err("pipeline layout exceeds descriptor-set limit".into());
    }
    for group in &sets {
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
    let raw_groups: Vec<_> = sets.iter().map(|g| g.raw).collect();
    let raw = device
        .raw
        .create_pipeline_layout(
            &vk::PipelineLayoutCreateInfo::default()
                .flags(flags)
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
        sets,
        push_constant_bytes,
        library_layout: OnceLock::new(),
    }))
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreatePipelineLayout(
    device: At1VkDevice,
    descriptor: *const At1VkPipelineLayoutDescriptor,
) -> At1VkPipelineLayout {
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
            let sets = slice(desc.descriptorSetLayouts, desc.descriptorSetLayoutCount)
                .iter()
                .map(|&h| {
                    if h.is_null() {
                        Err("null descriptor set layout".to_owned())
                    } else {
                        Ok(clone_handle::<DescriptorSetLayout, _>(h))
                    }
                })
                .collect::<Result<Vec<_>, _>>()?;
            make_layout(device.clone(), sets, desc.pushConstantBytes, vk::PipelineLayoutCreateFlags::empty())
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateDescriptorSet(
    device: At1VkDevice,
    descriptor: *const At1VkDescriptorSetDescriptor,
) -> At1VkDescriptorSet {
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
            let layout = clone_handle::<DescriptorSetLayout, _>(desc.layout);
            same_device(&device, &layout.device)?;
            let mut source: Vec<_> = slice(desc.entries, desc.entryCount).iter().collect();
            source.sort_unstable_by_key(|e| e.binding);
            if source.len() != layout.entries.len() {
                return Err("descriptor count differs from layout".into());
            }
            let mut resources = Vec::with_capacity(source.len());
            let mut dynamic = Vec::new();
            let mut buffer_infos = Vec::new();
            let mut image_infos = Vec::new();
            // Values are stored first so pointers in VkWriteDescriptorSet stay
            // stable when all the writes are assembled in a second pass.
            let mut writes_data = Vec::new();
            for (input, binding) in source.iter().zip(&layout.entries) {
                if input.binding != binding.binding {
                    return Err("descriptor binding numbers differ from layout".into());
                }
                let ty = vk::DescriptorType::from_raw(binding.type_ as i32);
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
                        let uniform = matches!(
                            ty,
                            vk::DescriptorType::UNIFORM_BUFFER
                                | vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC
                        );
                        let required = if uniform {
                            At1VkBufferUsage_Uniform
                        } else {
                            At1VkBufferUsage_Storage
                        };
                        let alignment = (if uniform {
                            device.adapter.properties.limits.min_uniform_buffer_offset_alignment
                        } else {
                            device.adapter.properties.limits.min_storage_buffer_offset_alignment
                        })
                        .max(1);
                        let limit = u64::from(if uniform {
                            device.adapter.properties.limits.max_uniform_buffer_range
                        } else {
                            device.adapter.properties.limits.max_storage_buffer_range
                        });
                        if buffer.usage & required == 0
                            || input.offset % alignment != 0
                            || size > limit
                        {
                            return Err(
                                "buffer descriptor usage, alignment or range limit mismatch".into(),
                            );
                        }
                        if matches!(ty, vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC | vk::DescriptorType::STORAGE_BUFFER_DYNAMIC) {
                            dynamic.push((input.offset, size, buffer.size, alignment));
                        }
                        let index = buffer_infos.len();
                        buffer_infos.push(
                            vk::DescriptorBufferInfo::default()
                                .buffer(buffer.raw)
                                .offset(input.offset)
                                .range(size),
                        );
                        resources.push(BindingResource::Buffer(buffer));
                        (true, index)
                    }
                    vk::DescriptorType::SAMPLER => {
                        if input.sampler.is_null() {
                            return Err("sampler descriptor is null".into());
                        }
                        let sampler = clone_handle::<Sampler, _>(input.sampler);
                        same_device(&device, &sampler.device)?;
                        let index = image_infos.len();
                        image_infos.push(vk::DescriptorImageInfo::default().sampler(sampler.raw));
                        resources.push(BindingResource::Sampler(sampler));
                        (false, index)
                    }
                    vk::DescriptorType::SAMPLED_IMAGE | vk::DescriptorType::STORAGE_IMAGE | vk::DescriptorType::INPUT_ATTACHMENT => {
                        if input.textureView.is_null() {
                            return Err("image descriptor is null".into());
                        }
                        let view = clone_handle::<Texture, _>(input.textureView);
                        same_device(&device, &view.device)?;
                        let required = if ty == vk::DescriptorType::INPUT_ATTACHMENT {
                            At1VkTextureUsage_InputAttachment
                        } else if ty == vk::DescriptorType::STORAGE_IMAGE {
                            At1VkTextureUsage_StorageBinding
                        } else {
                            At1VkTextureUsage_TextureBinding
                        };
                        if view.usage & required == 0 {
                            return Err("image usage does not permit the requested descriptor".into());
                        }
                        let image_layout = if ty == vk::DescriptorType::INPUT_ATTACHMENT {
                            vk::ImageLayout::RENDERING_LOCAL_READ_KHR
                        } else { view.boundary().layout };
                        let index = image_infos.len();
                        image_infos.push(
                            vk::DescriptorImageInfo::default()
                                .image_view(view.image_view())
                                .image_layout(image_layout),
                        );
                        resources.push(BindingResource::Texture(view));
                        (false, index)
                    }
                    _ => return Err("unsupported native descriptor type".into()),
                };
                writes_data.push((binding.binding, ty, is_buffer, index));
            }
            let raw = layout.allocate()?;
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
            device.counters.descriptor_sets.fetch_add(1, Ordering::Relaxed);
            Ok(Arc::new(DescriptorSet {
                device: device.clone(),
                raw,
                layout,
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
/// Only bindings reachable from this entry need a descriptor set or SPIR-V decoration.
fn shader_bindings(
    module: &naga::Module,
    info: &naga::valid::FunctionInfo,
) -> Result<ShaderBindings, String> {
    let mut bindings = Vec::new();
    for (handle, variable) in module.global_variables.iter() {
        let Some(binding) = variable.binding else { continue };
        if info[handle].is_empty() { continue; }
        let ty = match variable.space {
            naga::AddressSpace::Uniform => vk::DescriptorType::UNIFORM_BUFFER,
            naga::AddressSpace::Storage { .. } => vk::DescriptorType::STORAGE_BUFFER,
            naga::AddressSpace::Handle => match module.types[variable.ty].inner {
                naga::TypeInner::Sampler { .. } => vk::DescriptorType::SAMPLER,
                naga::TypeInner::Image { class: naga::ImageClass::Storage { .. }, .. } =>
                    vk::DescriptorType::STORAGE_IMAGE,
                naga::TypeInner::Image { .. } => vk::DescriptorType::SAMPLED_IMAGE,
                _ => return Err("unsupported shader descriptor".into()),
            },
            _ => return Err("unsupported shader binding address space".into()),
        };
        bindings.push((binding, ty));
    }
    Ok(bindings)
}

unsafe fn pipeline_layout(
    device: Arc<Device>,
    explicit: At1VkPipelineLayout,
    stages: &[(&ShaderModule, usize)],
) -> Result<(Arc<PipelineLayout>, u64), String> {
    if explicit.is_null() {
        return Err("native pipeline requires its owner's explicit layout".into());
    }
    let layout = clone_handle::<PipelineLayout, _>(explicit);
    same_device(&device, &layout.device)?;
    let mut used = 0;
    for &(shader, index) in stages {
        let entry = &shader.entries[index];
        let stage = match entry.stage {
            naga::ShaderStage::Vertex => At1VkShaderStage_Vertex,
            naga::ShaderStage::Fragment => At1VkShaderStage_Fragment,
            naga::ShaderStage::Compute => At1VkShaderStage_Compute,
            _ => return Err("unsupported shader stage".into()),
        };
        for &(binding, required) in entry.bindings.as_ref().map_err(Clone::clone)? {
            let group = binding.group as usize;
            let actual = layout.sets.get(group).and_then(|set| {
                set.entries.binary_search_by_key(&binding.binding, |e| e.binding)
                    .ok().map(|i| &set.entries[i])
            }).ok_or_else(|| format!("pipeline layout missing binding {group}:{}", binding.binding))?;
            let ty = match vk::DescriptorType::from_raw(actual.type_ as i32) {
                vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC => vk::DescriptorType::UNIFORM_BUFFER,
                vk::DescriptorType::STORAGE_BUFFER_DYNAMIC => vk::DescriptorType::STORAGE_BUFFER,
                ty => ty,
            };
            if actual.visibility & stage == 0 || ty != required {
                return Err(format!("pipeline layout binding {group}:{} differs from shader", binding.binding));
            }
            used |= 1u64 << group;
        }
    }
    Ok((layout, used))
}

unsafe fn constants(
    values: *const At1VkConstantEntry,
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
    if let Some(prepared) = &entry.prepared {
        if !constants.is_empty() {
            return Err("prepared shader program has no runtime overrides".into());
        }
        return prepared.binary.get_or_init(|| native_binary(
            shader, entry, Cow::Borrowed(prepared.words)
        )).clone();
    }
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
    let source = shader.source.as_ref().ok_or("missing shader source")?;
    let mut binding_map = spv::BindingMap::new();
    // Vulkan descriptors use the shader's group/binding numbers without remapping.
    // The pipeline layout is validated before reaching this point; extra unused
    // bindings, blending, attachment formats and depth state cannot change code.
    for &(binding, _) in entry.bindings.as_ref().map_err(Clone::clone)? {
        binding_map.insert(
            binding,
            spv::BindingInfo {
                descriptor_set: binding.group,
                binding: binding.binding,
                binding_array_size: None,
            },
        );
    }
    let words = if shader.ordered_fragment {
        let words = source.emit(&entry.name, constants, binding_map)?;
        // Write the exact specialized module before entering any native shader
        // or pipeline creation call. The ICD may terminate the process there.
        if let Some(path) = std::env::var_os("AT1_VK_ORDERED_SPIRV_DUMP") {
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
            &source.module,
            &source.info,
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
            let limits = &shader.device.adapter.properties.limits;
            let invocations = u64::from(size[0]) * u64::from(size[1]) * u64::from(size[2]);
            if size.iter().zip(limits.max_compute_work_group_size)
                .any(|(&count, max)| count > max)
                || invocations == 0
                || invocations > u64::from(limits.max_compute_work_group_invocations)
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
    let words = if let Some((binding, _)) = shader.color_input {
        crate::color_input::lower(&words, binding)?
    } else { words };
    native_binary(shader, entry, Cow::Owned(words))
}

fn native_binary(
    shader: &ShaderModule, entry: &ShaderEntry, words: Cow<'static, [u32]>,
) -> Result<Arc<ShaderBinary>, String> {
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
        words,
        module,
        libraries: Mutex::default(),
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
pub unsafe extern "C" fn at1VkDeviceCreateComputePipeline(
    device: At1VkDevice,
    descriptor: *const At1VkComputePipelineDescriptor,
) -> At1VkComputePipeline {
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
            let (layout, used_sets) =
                pipeline_layout(device.clone(), desc.layout, &[(shader, index)])?;
            let native = emit_stage(
                shader,
                index,
                &constants(desc.compute.constants, desc.compute.constantCount)?,
            )?;
            let entry = CString::new(shader.entries[index].driver_name())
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
                used_sets,
            }))
        })(),
    )
}
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateRenderPipeline(
    device: At1VkDevice,
    descriptor: *const At1VkRenderPipelineDescriptor,
) -> At1VkRenderPipeline {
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
            let (layout, used_sets) = pipeline_layout(device.clone(), desc.layout, &selected)?;
            let native_vertex = emit_stage(
                vertex,
                vertex_index,
                &constants(desc.vertex.constants, desc.vertex.constantCount)?,
            )?;
            let vertex_name = CString::new(vertex.entries[vertex_index].driver_name())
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
                    CString::new(shader.entries[index].driver_name())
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
            if source_buffers.len() > device.adapter.properties.limits.max_vertex_input_bindings.min(MAX_VERTEX_BUFFERS) as usize {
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
                if stride > device.adapter.properties.limits.max_vertex_input_binding_stride {
                    return Err("vertex stride exceeds device limit".into());
                }
                vertex_bindings.push(vk::VertexInputBindingDescription {
                    binding: slot as u32,
                    stride,
                    input_rate: if source.stepMode == At1VkVertexStepMode_Instance {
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
                    let format = vk::Format::from_raw(attribute.format as i32);
                    if convert::block_info(format).is_none() {
                        return Err("unsupported vertex attribute format".into());
                    }
                    let features = device.adapter.instance.raw
                        .get_physical_device_format_properties(device.adapter.raw, format);
                    if !features.buffer_features.contains(vk::FormatFeatureFlags::VERTEX_BUFFER) {
                        return Err("format is unavailable for vertex input".into());
                    }
                    attributes.push(vk::VertexInputAttributeDescription {
                        location: attribute.shaderLocation,
                        binding: slot as u32,
                        format,
                        offset: u32::try_from(attribute.offset)
                            .map_err(|_| "vertex attribute offset overflow")?,
                    });
                }
            }
            if attributes.len() > device.adapter.properties.limits.max_vertex_input_attributes as usize {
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
            let cull = match desc.primitive.cullMode {
                At1VkCullMode_Front => vk::CullModeFlags::FRONT,
                At1VkCullMode_Back => vk::CullModeFlags::BACK,
                _ => vk::CullModeFlags::NONE,
            };
            let raster = vk::PipelineRasterizationStateCreateInfo::default()
                .polygon_mode(vk::PolygonMode::FILL)
                .cull_mode(cull)
                .front_face(if desc.primitive.frontFace == At1VkFrontFace_CW {
                    vk::FrontFace::CLOCKWISE
                } else {
                    vk::FrontFace::COUNTER_CLOCKWISE
                })
                .line_width(1.0);
            let multisample = vk::PipelineMultisampleStateCreateInfo::default()
                .rasterization_samples(vk::SampleCountFlags::TYPE_1);
            let (mut color_formats, mut blend_attachments) = (Vec::new(), Vec::new());
            if let Some((f, _, _)) = fragment {
                if f.targetCount > COLOR_PLANES {
                    return Err("color attachment count exceeds device limit".into());
                }
                for target in slice(f.targets, f.targetCount) {
                    if target.format == At1VkTextureFormat_Undefined {
                        color_formats.push(vk::Format::UNDEFINED);
                        blend_attachments.push(vk::PipelineColorBlendAttachmentState::default());
                    } else {
                        let format = vk::Format::from_raw(target.format as i32);
                        if convert::block_info(format).is_none()
                            || convert::aspects(format) != vk::ImageAspectFlags::COLOR {
                            return Err("unsupported color attachment format".into());
                        }
                        color_formats.push(format);
                        blend_attachments.push(convert::color_blend(target));
                    }
                }
            }
            if let Some((_, format)) = fragment.and_then(|(_, shader, _)| shader.color_input) {
                let color = color_formats.first().copied().unwrap_or(vk::Format::UNDEFINED);
                let compatible = match format {
                    naga::StorageFormat::R32Uint => color == vk::Format::R32_UINT,
                    // SubpassData reads float components from normalized and floating-point views.
                    _ => color != vk::Format::UNDEFINED && !convert::unsigned_color(color),
                };
                if !compatible { return Err("local input format differs from color attachment zero".into()); }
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
                vk::PipelineColorBlendStateCreateInfo::default().attachments(&blend_attachments)
                .flags(if fragment.is_some_and(|(_, shader, _)| shader.color_input.is_some()) {
                    vk::PipelineColorBlendStateCreateFlags::RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXT
                } else { vk::PipelineColorBlendStateCreateFlags::empty() });
            let mut depth_state = vk::PipelineDepthStencilStateCreateInfo::default();
            let (mut depth_format, mut stencil_format) = (None, vk::Format::UNDEFINED);
            if let Some(depth) = desc.depthStencil.as_ref() {
                let format = vk::Format::from_raw(depth.format as i32);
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
                        depth.depthCompare != At1VkCompareFunction_Undefined
                            || depth.depthWriteEnabled != 0,
                    )
                    .depth_write_enable(depth.depthWriteEnabled != 0)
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
            }
            let mut dynamic_states = vec![
                vk::DynamicState::VIEWPORT,
                vk::DynamicState::SCISSOR,
                vk::DynamicState::BLEND_CONSTANTS,
                vk::DynamicState::STENCIL_REFERENCE,
            ];
            let raster_state = if desc.nativeRaster != 0 {
                if layout.push_constant_bytes != AT1_VK_RASTER_PARAMETER_WORDS * 4 {
                    return Err(
                        "native raster program requires its 64-byte push constant layout".into(),
                    );
                }
                dynamic_states.extend([
                    vk::DynamicState::DEPTH_TEST_ENABLE,
                    vk::DynamicState::DEPTH_WRITE_ENABLE,
                    vk::DynamicState::DEPTH_COMPARE_OP,
                ]);
                if !blend_attachments.is_empty() && device.dynamic_color.is_some() {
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
            let shared_fragment = native_fragment.as_ref().filter(|_| {
                desc.nativeRaster != 0
                    && device.adapter.fast_pipeline_libraries
                    && depth_state.stencil_test_enable == vk::FALSE
            });
            // INDEPENDENT_SETS_EXT belongs to the linked graphics program. The
            // public layout can also be used to create and bind compute pipelines.
            let layout = if shared_fragment.is_some() {
                layout.library_layout.get_or_init(|| {
                    make_layout(layout.device.clone(), layout.sets.clone(), layout.push_constant_bytes,
                                vk::PipelineLayoutCreateFlags::INDEPENDENT_SETS_EXT)
                }).clone()?
            } else {
                layout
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
            // For the engine's native raster family the vertex static state
            // varies only by culling/front face. Depth test, write and compare
            // are dynamic, and the single-sample fragment stage has no stencil.
            // Input declarations and actual color/depth formats remain per PSO.
            let (result, libraries) = if let Some(fragment) = shared_fragment {
                use vk::GraphicsPipelineLibraryFlagsEXT as Parts;
                let compile = |parts, stage: &[vk::PipelineShaderStageCreateInfo], stage_layout| {
                    let mut subset = vk::GraphicsPipelineLibraryCreateInfoEXT::default().flags(parts);
                    let library_info = info
                        .layout(stage_layout)
                        .flags(vk::PipelineCreateFlags::LIBRARY_KHR)
                        .stages(stage)
                        .push(&mut subset);
                    pipeline_result(
                        &device,
                        device.raw.create_graphics_pipelines(cache, &[library_info], None),
                    )
                };
                let vertex_state = StageRasterState::Vertex {
                    cull_mode: raster.cull_mode.as_raw(),
                    front_face: raster.front_face.as_raw(),
                };
                let libraries = [
                    native_vertex.library(&layout, vertex_state, |stage_layout| {
                        compile(Parts::PRE_RASTERIZATION_SHADERS, &stages[..1], stage_layout)
                    })?,
                    fragment.library(&layout, StageRasterState::Fragment, |stage_layout| {
                        compile(Parts::FRAGMENT_SHADER, &stages[1..], stage_layout)
                    })?,
                ];
                let handles = [libraries[0].raw, libraries[1].raw];
                let mut links = vk::PipelineLibraryCreateInfoKHR::default().libraries(&handles);
                let mut subset = vk::GraphicsPipelineLibraryCreateInfoEXT::default()
                    .flags(Parts::VERTEX_INPUT_INTERFACE | Parts::FRAGMENT_OUTPUT_INTERFACE);
                let linked = info.stages(&[]).push(&mut subset).push(&mut links);
                (device.raw.create_graphics_pipelines(cache, &[linked], None), Some(libraries))
            } else {
                (device.raw.create_graphics_pipelines(cache, &[info], None), None)
            };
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
                    _libraries: libraries,
                    color_input: fragment.and_then(|(_, shader, _)| shader.color_input.map(|(slot, _)| slot)),
                    device: device.clone(),
                    raw,
                    layout,
                    used_vertex_slots,
                    color_formats,
                    depth_format,
                    used_sets,
                }),
            }))
        })(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn at1VkCreateRasterMaterial(
    program: At1VkRenderPipeline,
    descriptor: *const At1VkRasterMaterialState,
) -> At1VkRenderPipeline {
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
