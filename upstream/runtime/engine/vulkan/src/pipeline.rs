//! Native Vulkan descriptors and pipelines. Shader programs are validated during
//! the build and shared across fixed-function PSOs as immutable binaries.
use crate::ffi::*;
use crate::*;
use ash::vk::{self, TaggedStructure};
use std::{collections::BTreeMap, ptr, sync::{OnceLock, Weak}};

// Binding compatibility belongs to the immutable interface, not to the caller
// that happened to request it. One live interface shares its native layout,
// descriptor pools and pipeline-library identity across all scene owners.
// Weak values leave retirement with the last actual pipeline/descriptor user.
type InterfaceSlot<T> = Arc<Mutex<Weak<T>>>;
struct InterfaceCache<K, T> {
    entries: Mutex<BTreeMap<K, InterfaceSlot<T>>>,
}
impl<K, T> Default for InterfaceCache<K, T> {
    fn default() -> Self { Self { entries: Mutex::default() } }
}
impl<K: Ord, T> InterfaceCache<K, T> {
    fn acquire(&self, key: K, create: impl FnOnce() -> Result<Arc<T>, String>) -> Result<Arc<T>, String> {
        let slot = {
            let mut entries = self.entries.lock();
            if let Some(slot) = entries.get(&key) {
                slot.clone()
            } else {
                // Only a slot with no caller and no live value may disappear.
                // A concurrent creator owns a slot even before publishing its
                // value, so pruning cannot introduce a second creator.
                if entries.len() >= 64 && entries.len() % 64 == 0 {
                    entries.retain(|_, slot| Arc::strong_count(slot) != 1 || slot.lock().strong_count() != 0);
                }
                let slot = Arc::new(Mutex::new(Weak::new()));
                entries.insert(key, slot.clone());
                slot
            }
        };
        // Driver calls serialize only identical requests. No device-wide map
        // lock is held during validation, allocation or another interface's work.
        let mut current = slot.lock();
        if let Some(value) = current.upgrade() { return Ok(value); }
        let value = create()?;
        *current = Arc::downgrade(&value);
        Ok(value)
    }
}

type DescriptorInterface = Vec<(u32, At1VkShaderStage, At1VkDescriptorType)>;
type PipelineInterface = (Vec<vk::DescriptorSetLayout>, u32, u32);
#[derive(Default)]
pub(crate) struct BindingInterfaces {
    descriptors: InterfaceCache<DescriptorInterface, DescriptorSetLayout>,
    pipelines: InterfaceCache<PipelineInterface, PipelineLayout>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ShaderStage { Vertex, Fragment, Compute }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct BindingSlot {
    pub group: u32,
    pub binding: u32,
}

struct PreparedEntry {
    name: &'static str,
    file: &'static str,
    stage: ShaderStage,
    bindings: &'static [(u32, u32, vk::DescriptorType)],
    words: &'static [u32],
}
// The offline compiler emits complete words in the target's byte order.
#[repr(C, align(4))]
struct SpirvBytes<const N: usize>([u8; N]);

impl<const N: usize> SpirvBytes<N> {
    const fn words(&'static self) -> &'static [u32] {
        assert!(N % 4 == 0);
        // The first field starts at the aligned address of this immutable static.
        // Every four initialized bytes are a valid u32 for the entire borrow.
        unsafe { std::slice::from_raw_parts(self.0.as_ptr().cast::<u32>(), N / 4) }
    }
}

include!(concat!(env!("OUT_DIR"), "/shader_programs.rs"));

struct ShaderBinary {
    words: &'static [u32],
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
impl StageRasterState {
    // INDEPENDENT_SETS_EXT permits a shorter prefix for a stage library.
    // The union used at final link must *still* contain every public set,
    // including empty and compute-only ones. Leave these with the vertex
    // library; a trailing fragment-visible, non-vertex set belongs to fragment.
    fn set_count(self, mut visibility: impl DoubleEndedIterator<Item = At1VkShaderStage> + ExactSizeIterator) -> usize {
        visibility.rposition(|stages| {
            let fragment = stages & At1VkShaderStage_Fragment != 0;
            match self {
                Self::Vertex { .. } => !fragment || stages & At1VkShaderStage_Vertex != 0,
                Self::Fragment => fragment,
            }
        }).map_or(0, |index| index + 1)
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
        let count = state.set_count(layout.sets.iter().map(|set| {
            set.entries.iter().fold(0, |stages, binding| stages | binding.visibility)
        }));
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
    color_inputs: &'static [(BindingSlot, vk::Format)],
    entries: &'static [PreparedEntry],
    binaries: Box<[OnceLock<Result<Arc<ShaderBinary>, String>>]>,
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
#[allow(dead_code, reason = "the descriptor set owns all resources bound by its Vulkan descriptors")]
enum BindingResource {
    Buffer(Arc<Buffer>),
    Texture(Arc<Texture>),
    Sampler(Arc<Sampler>),
}
pub(crate) struct ComputePipeline {
    pub device: Arc<Device>,
    pub raw: vk::Pipeline,
    pub profile_label: Option<Arc<str>>,
    pub layout: Arc<PipelineLayout>,
    pub used_sets: u64,
    pub buffer_only: bool,
}
pub(crate) struct RenderProgram {
    _libraries: Option<[Arc<StageLibrary>; 2]>,
    pub profile_label: Option<Arc<str>>,
    pub color_inputs: &'static [(BindingSlot, vk::Format)],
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
        // Input-attachment passes use a second color target. Clear that lane
        // for single-target draws so prior feedback state cannot specialize
        // an otherwise identical fragment program in software drivers.
        let unused = vk::PipelineColorBlendAttachmentState::default();
        let attachments = || colors.iter().chain((colors.len() == 1).then_some(&unused));
        Self {
            parameters,
            depth_test: depth.depth_test_enable != 0,
            depth_write: depth.depth_write_enable != 0,
            depth_compare: depth.depth_compare_op,
            blend_enable: attachments().map(|c| c.blend_enable).collect(),
            blend_equations: attachments()
                .map(|c| vk::ColorBlendEquationEXT {
                    src_color_blend_factor: c.src_color_blend_factor,
                    dst_color_blend_factor: c.dst_color_blend_factor,
                    color_blend_op: c.color_blend_op,
                    src_alpha_blend_factor: c.src_alpha_blend_factor,
                    dst_alpha_blend_factor: c.dst_alpha_blend_factor,
                    alpha_blend_op: c.alpha_blend_op,
                })
                .collect(),
            write_masks: attachments().map(|c| c.color_write_mask).collect(),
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

fn same_device(device: &Arc<Device>, other: &Arc<Device>) -> Result<(), String> {
    if Arc::ptr_eq(device, other) {
        Ok(())
    } else {
        Err("resource belongs to a different device".into())
    }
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
    let color_inputs: &'static [(BindingSlot, vk::Format)] = match program {
        At1VkShaderProgram_Ct24Local | At1VkShaderProgram_RasterScreenLocal =>
            &[(BindingSlot { group: 1, binding: 6 }, vk::Format::R8G8B8A8_UNORM)],
        At1VkShaderProgram_MaterialColorLocal =>
            &[(BindingSlot { group: 1, binding: 0 }, vk::Format::R8G8B8A8_UNORM)],
        At1VkShaderProgram_FieldSignedColor =>
            &[(BindingSlot { group: 2, binding: 6 }, vk::Format::R8G8B8A8_UNORM)],
        At1VkShaderProgram_RasterCoveredField =>
            &[(BindingSlot { group: 2, binding: 6 }, vk::Format::R32_UINT)],
        At1VkShaderProgram_RasterMapLocal =>
            &[(BindingSlot { group: 2, binding: 0 }, vk::Format::R8G8B8A8_UNORM),
              (BindingSlot { group: 2, binding: 1 }, vk::Format::R32_UINT)],
        At1VkShaderProgram_FixtureLocalColor =>
            &[(BindingSlot { group: 0, binding: 0 }, vk::Format::R8G8B8A8_UNORM)],
        At1VkShaderProgram_FixtureLocalInteger =>
            &[(BindingSlot { group: 0, binding: 0 }, vk::Format::R32_UINT)],
        _ => &[],
    };
    if !color_inputs.is_empty() && !device.has_feature(At1VkFeatureName_OrderedColorAttachmentRead) {
        return created::<ShaderModule, _>(&device, Err("ordered attachment read unavailable".into()));
    }
    if program == At1VkShaderProgram_RasterMapOrdered && !device.adapter.ordered_fragment_interlock {
        return created::<ShaderModule, _>(&device, Err("ordered fragment interlock unavailable".into()));
    }
    let binaries = (0..prepared.len()).map(|_| OnceLock::new()).collect();
    device.counters.shader_modules.fetch_add(1, Ordering::Relaxed);
    arc_handle(Arc::new(ShaderModule { device, color_inputs, entries: prepared, binaries }))
}
impl DescriptorSetLayout {
    unsafe fn allocate(&self) -> Result<vk::DescriptorSet, String> {
        const SETS: u32 = 64;
        let layouts = [self.raw];
        let allocate = |pool| {
            self.device.raw.allocate_descriptor_sets(&vk::DescriptorSetAllocateInfo::default()
                .descriptor_pool(pool).set_layouts(&layouts)).map(|sets| sets[0])
        };
        let mut pools = self.pools.lock();
        if let Some(set) = pools.available.pop() {
            return Ok(set);
        }
        if pools.unallocated_in_last != 0 {
            match allocate(*pools.pages.last().unwrap()) {
                Ok(set) => {
                    pools.unallocated_in_last -= 1;
                    return Ok(set);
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
        match allocate(pool) {
            Ok(set) => {
                pools.pages.push(pool);
                pools.unallocated_in_last = SETS - 1;
                Ok(set)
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
        if !matches!(entry.type_, At1VkDescriptor_Sampler | At1VkDescriptor_SampledImage |
            At1VkDescriptor_StorageImage | At1VkDescriptor_UniformBuffer | At1VkDescriptor_StorageBuffer |
            At1VkDescriptor_DynamicUniformBuffer | At1VkDescriptor_DynamicStorageBuffer |
            At1VkDescriptor_InputAttachment)
        {
            return Err("unsupported native descriptor type".into());
        }
    }
    entries.sort_unstable_by_key(|e| e.binding);
    if entries.windows(2).any(|p| p[0].binding == p[1].binding) {
        return Err("duplicate descriptor binding".into());
    }
    // The public ABI fixes descriptorCount=1, no binding flags and no immutable
    // samplers. Every supported semantic field participates in this key.
    let key = entries.iter().map(|e| (e.binding, e.visibility, e.type_)).collect();
    device.binding_interfaces.descriptors.acquire(key, || {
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
            device: device.clone(),
            raw,
            entries,
            pools: Mutex::new(DescriptorPools::default()),
        }))
    })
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
            if desc.entryCount != 0 && desc.entries.is_null() {
                return Err("null descriptor layout entries".into());
            }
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
    // Set order and empty slots are observable shader locations. Library
    // layouts also retain INDEPENDENT_SETS_EXT as part of their identity.
    let key = (raw_groups.clone(), push_constant_bytes, flags.as_raw());
    device.binding_interfaces.pipelines.acquire(key, || {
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
            device: device.clone(),
            raw,
            sets,
            push_constant_bytes,
            library_layout: OnceLock::new(),
        }))
    })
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
            if desc.descriptorSetLayoutCount != 0 && desc.descriptorSetLayouts.is_null() {
                return Err("null descriptor layout sequence".into());
            }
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
            enum Info {
                Buffer(vk::DescriptorBufferInfo),
                Image(vk::DescriptorImageInfo),
            }
            // Keep descriptor values immobile while Vulkan borrows them.
            let mut infos = Vec::with_capacity(source.len());
            for (input, binding) in source.iter().zip(&layout.entries) {
                if input.binding != binding.binding {
                    return Err("descriptor binding numbers differ from layout".into());
                }
                let ty = vk::DescriptorType::from_raw(binding.type_ as i32);
                let info = match ty {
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
                        let info = vk::DescriptorBufferInfo::default()
                            .buffer(buffer.raw).offset(input.offset).range(size);
                        resources.push(BindingResource::Buffer(buffer));
                        Info::Buffer(info)
                    }
                    vk::DescriptorType::SAMPLER => {
                        if input.sampler.is_null() {
                            return Err("sampler descriptor is null".into());
                        }
                        let sampler = clone_handle::<Sampler, _>(input.sampler);
                        same_device(&device, &sampler.device)?;
                        let info = vk::DescriptorImageInfo::default().sampler(sampler.raw);
                        resources.push(BindingResource::Sampler(sampler));
                        Info::Image(info)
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
                        let info = vk::DescriptorImageInfo::default()
                            .image_view(view.image_view()).image_layout(image_layout);
                        resources.push(BindingResource::Texture(view));
                        Info::Image(info)
                    }
                    _ => return Err("unsupported native descriptor type".into()),
                };
                infos.push(info);
            }
            let raw = layout.allocate()?;
            let writes: Vec<_> = layout.entries.iter().zip(&infos).map(|(binding, info)| {
                let write = vk::WriteDescriptorSet::default().dst_set(raw).dst_binding(binding.binding)
                    .descriptor_type(vk::DescriptorType::from_raw(binding.type_ as i32));
                match info {
                    Info::Buffer(value) => write.buffer_info(std::slice::from_ref(value)),
                    Info::Image(value) => write.image_info(std::slice::from_ref(value)),
                }
            }).collect();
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
    stage: ShaderStage,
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
            ShaderStage::Vertex => At1VkShaderStage_Vertex,
            ShaderStage::Fragment => At1VkShaderStage_Fragment,
            ShaderStage::Compute => At1VkShaderStage_Compute,
        };
        for &(group, binding, required) in entry.bindings {
            let group = group as usize;
            let actual = layout.sets.get(group).and_then(|set| {
                set.entries.binary_search_by_key(&binding, |e| e.binding)
                    .ok().map(|i| &set.entries[i])
            }).ok_or_else(|| format!("pipeline layout missing binding {group}:{}", binding))?;
            let ty = match vk::DescriptorType::from_raw(actual.type_ as i32) {
                vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC => vk::DescriptorType::UNIFORM_BUFFER,
                vk::DescriptorType::STORAGE_BUFFER_DYNAMIC => vk::DescriptorType::STORAGE_BUFFER,
                ty => ty,
            };
            if actual.visibility & stage == 0 || ty != required {
                return Err(format!("pipeline layout binding {group}:{} differs from shader", binding));
            }
            used |= 1u64 << group;
        }
    }
    Ok((layout, used))
}

fn emit_stage(shader: &ShaderModule, index: usize) -> Result<Arc<ShaderBinary>, String> {
    shader.binaries[index].get_or_init(|| native_binary(shader, &shader.entries[index])).clone()
}

fn native_binary(
    shader: &ShaderModule, entry: &PreparedEntry,
) -> Result<Arc<ShaderBinary>, String> {
    let words = entry.words;
    let module = if shader.device.adapter.maintenance5 {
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
                ShaderStage::Compute,
            )?;
            let (layout, used_sets) =
                pipeline_layout(device.clone(), desc.layout, &[(shader, index)])?;
            let native = emit_stage(shader, index)?;
            let entry = c"main";
            // Inline SPIR-V is selected only when maintenance5 was enabled;
            // baseline devices use the entry's cached VkShaderModule instead.
            let mut module = vk::ShaderModuleCreateInfo::default();
            let stage = native.stage(vk::ShaderStageFlags::COMPUTE, entry, &mut module);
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
                    shader.entries[index].file,
                    native.words.len(),
                    device.adapter.maintenance5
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
                profile_label: device.pass_timing.is_some().then(|| {
                    let label = label_view(desc.label).filter(|s| !s.is_empty());
                    format!("{} [cs={}]", label.as_deref().unwrap_or("compute"),
                        shader.entries[index].file).into()
                }),
                layout,
                used_sets,
                // Entry-specific, checked against the compiled SPIR-V at build time.
                // New or unknown descriptor kinds conservatively retain image ordering.
                buffer_only: shader.entries[index].bindings.iter().all(|&(_, _, ty)|
                    matches!(ty, vk::DescriptorType::UNIFORM_BUFFER | vk::DescriptorType::STORAGE_BUFFER)),
            }))
        })(),
    )
}
fn graphics_timing_label(owner: Option<&str>, vertex: &str, fragment: Option<&str>) -> Arc<str> {
    format!("{} [vs={} fs={}]", owner.unwrap_or("graphics"), vertex, fragment.unwrap_or("-")).into()
}

#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceCreateRenderPipeline(
    device: At1VkDevice,
    descriptor: *const At1VkRenderPipelineDescriptor,
) -> At1VkRenderPipeline {
    create_render_pipeline(device, descriptor, false)
}

/// Optional material programs can recover from a returned creation error.
/// Device loss still follows the ordinary notification and error paths.
#[no_mangle]
pub unsafe extern "C" fn at1VkDeviceTryCreateRenderPipeline(
    device: At1VkDevice,
    descriptor: *const At1VkRenderPipelineDescriptor,
) -> At1VkRenderPipeline {
    create_render_pipeline(device, descriptor, true)
}

unsafe fn create_render_pipeline(
    device: At1VkDevice,
    descriptor: *const At1VkRenderPipelineDescriptor,
    optional: bool,
) -> At1VkRenderPipeline {
    if device.is_null() {
        return ptr::null_mut();
    }
    let device = clone_handle::<Device, _>(device);
    let result = (|| {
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
                ShaderStage::Vertex,
            )?;
            let fragment = if let Some(f) = desc.fragment.as_ref() {
                if f.module.is_null() {
                    return Err("fragment shader is required".into());
                }
                let shader = ref_handle::<ShaderModule, _>(f.module);
                same_device(&device, &shader.device)?;
                let index =
                    entry_point(shader, &str_view(f.entryPoint), ShaderStage::Fragment)?;
                Some((f, shader, index))
            } else {
                None
            };
            let mut selected: smallvec::SmallVec<[_; 2]> = smallvec::smallvec![(vertex, vertex_index)];
            if let Some((_, shader, index)) = fragment {
                selected.push((shader, index));
            }
            let (layout, used_sets) = pipeline_layout(device.clone(), desc.layout, &selected)?;
            let native_vertex = emit_stage(vertex, vertex_index)?;
            let native_fragment = fragment.map(|(_, shader, index)| emit_stage(shader, index)).transpose()?;
            let mut vertex_module = vk::ShaderModuleCreateInfo::default();
            let mut fragment_module = vk::ShaderModuleCreateInfo::default();
            let mut stages: smallvec::SmallVec<[_; 2]> = smallvec::smallvec![
                native_vertex.stage(vk::ShaderStageFlags::VERTEX, c"main", &mut vertex_module),
            ];
            if let Some(binary) = &native_fragment {
                stages.push(binary.stage(vk::ShaderStageFlags::FRAGMENT, c"main", &mut fragment_module));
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
            let color_inputs = fragment.map_or(&[][..], |(_, shader, _)| shader.color_inputs);
            for (index, (_, format)) in color_inputs.iter().enumerate() {
                let color = color_formats.get(index).copied().unwrap_or(vk::Format::UNDEFINED);
                let compatible = match *format {
                    vk::Format::R32_UINT => color == vk::Format::R32_UINT,
                    // SubpassData reads float components from normalized and floating-point views.
                    _ => color != vk::Format::UNDEFINED && !convert::unsigned_color(color),
                };
                if !compatible { return Err("local input format differs from its color attachment".into()); }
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
                .flags(if !color_inputs.is_empty() {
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
                    vertex.entries[vertex_index].file,
                    fragment.map(|(_, shader, index)| shader.entries[index].file),
                    native_vertex.words.len(),
                    native_fragment.as_ref().map_or(0, |b| b.words.len()),
                    device.adapter.maintenance5,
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
                    profile_label: device.pass_timing.is_some().then(|| {
                        let label = label_view(desc.label).filter(|s| !s.is_empty());
                        graphics_timing_label(label.as_deref(), vertex.entries[vertex_index].file,
                            fragment.map(|(_, shader, index)| shader.entries[index].file))
                    }),
                    color_inputs,
                    device: device.clone(),
                    raw,
                    layout,
                    used_vertex_slots,
                    color_formats,
                    depth_format,
                    used_sets,
                }),
            }))
        })();
    if optional && !device.lost.load(Ordering::Acquire) {
        match result {
            Ok(pipeline) => arc_handle(pipeline),
            Err(error) => {
                // Production's uncaptured-error callback terminates the
                // process. An optional caller must receive control back to
                // select its already available material fallback.
                eprintln!("[at1-vulkan] optional graphics pipeline unavailable: {error}");
                ptr::null_mut()
            }
        }
    } else {
        created(&device, result)
    }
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


#[cfg(test)]
#[path = "pipeline/interface_tests.rs"]
mod interface_tests;

#[cfg(test)]
pub(crate) use interface_tests::canonical_binding_interfaces;

#[cfg(test)]
mod profile_stage_tests {
    use super::*;

    #[test]
    fn linked_library_prefixes_preserve_public_set_identity() {
        let v = At1VkShaderStage_Vertex;
        let f = At1VkShaderStage_Fragment;
        let c = At1VkShaderStage_Compute;
        let vertex = StageRasterState::Vertex { cull_mode: 0, front_face: 0 };
        let counts = |sets: &[At1VkShaderStage]| (
            vertex.set_count(sets.iter().copied()),
            StageRasterState::Fragment.set_count(sets.iter().copied()),
        );
        // Screen/World and local-read routes can share exactly the same
        // vertex binary/layout prefix, without omitting the new fragment set.
        assert_eq!(counts(&[v | f]), (1, 1));
        assert_eq!(counts(&[v | f, f]), (1, 2));
        assert_eq!(counts(&[v | f, f, f | c]), (1, 3));
        // Empty and compute-only public tails cannot disappear from the union.
        assert_eq!(counts(&[f, 0, c]), (3, 1));
        assert_eq!(counts(&[0, c, f]), (2, 3));
        assert_eq!(counts(&[f, v | f]), (2, 2));
        assert_eq!(counts(&[]), (0, 0));
    }

    #[test]
    fn ordered_map_profiles_identify_the_selected_shader_under_a_shared_label() {
        let entries = prepared_program(At1VkShaderProgram_RasterMapLocal).unwrap();
        let label = |name| {
            let entry = entries.iter().find(|entry| entry.name == name).unwrap();
            graphics_timing_label(Some("native HiP ordered feedback"), "world.vert", Some(entry.file))
        };
        assert_eq!(&*label("fs_map_local"), "native HiP ordered feedback [vs=world.vert fs=raster_map_local.frag]");
        assert_eq!(&*label("fs_map_local_stock"), "native HiP ordered feedback [vs=world.vert fs=raster_map_local_stock.frag]");
        assert_eq!(&*graphics_timing_label(None, "world.vert", None), "graphics [vs=world.vert fs=-]");
    }
}
