//! Vulkan lowering for a single trusted ordered fragment entry point.
use crate::*;
use ash::{ext::fragment_shader_interlock, vk};
use naga::back::{spv, PipelineConstants};
use spirv::{Capability, Decoration, ExecutionMode, MemoryModel, Op};

const BEGIN: &str = "map_interlock_begin";
const END: &str = "map_interlock_end";
const FORMATS: [wgt::TextureFormat; 2] =
    [wgt::TextureFormat::Rgba8Unorm, wgt::TextureFormat::R32Uint];

pub unsafe fn open_device(
    adapter: &Adapter,
    required: wgt::Features,
    limits: &wgt::Limits,
) -> Result<(hal::DynOpenDevice, bool), hal::DeviceError> {
    let hints = &wgt::MemoryHints::Performance;
    if std::env::var_os("AT1_VULKAN_MAP_INTERLOCK_QA").is_some_and(|value| value == "1") {
        if let Some(vulkan) = adapter.raw.as_any().downcast_ref::<hal::vulkan::Adapter>() {
            if supports_ordered_images(adapter, vulkan) {
                let mut feature = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default()
                    .fragment_shader_pixel_interlock(true);
                let feature = &mut feature;
                let opened = vulkan.open_with_callback(
                    required,
                    limits,
                    hints,
                    Some(Box::new(move |args| {
                        args.extensions.push(fragment_shader_interlock::NAME);
                        *args.create_info = args.create_info.push_next(feature);
                    })),
                )?;
                return Ok((opened.into(), true));
            }
        }
    }
    adapter
        .raw
        .open(required, limits, hints)
        .map(|d| (d, false))
}

unsafe fn supports_ordered_images(adapter: &Adapter, vulkan: &hal::vulkan::Adapter) -> bool {
    if vulkan.shared_instance().instance_api_version() < vk::API_VERSION_1_1
        || !vulkan
            .physical_device_capabilities()
            .supports_extension(fragment_shader_interlock::NAME)
        || !adapter
            .capabilities
            .downlevel
            .flags
            .contains(wgt::DownlevelFlags::FRAGMENT_WRITABLE_STORAGE)
        || adapter
            .capabilities
            .limits
            .max_storage_textures_per_shader_stage
            < 2
        || !FORMATS.iter().all(|format| {
            adapter
                .raw
                .texture_format_capabilities(*format)
                .contains(hal::TextureFormatCapabilities::STORAGE_READ_WRITE)
        })
    {
        return false;
    }
    let mut feature = vk::PhysicalDeviceFragmentShaderInterlockFeaturesEXT::default();
    let mut features = vk::PhysicalDeviceFeatures2::default().push_next(&mut feature);
    vulkan
        .shared_instance()
        .raw_instance()
        .get_physical_device_features2(vulkan.raw_physical_device(), &mut features);
    feature.fragment_shader_pixel_interlock == vk::TRUE
}

pub struct Shader {
    pub module: naga::Module,
    pub info: naga::valid::ModuleInfo,
}

impl Shader {
    pub fn parse(
        source: &str,
        name: &str,
        caps: naga::valid::Capabilities,
    ) -> Result<(Self, usize), String> {
        let module =
            naga::front::wgsl::parse_str(source).map_err(|error| error.emit_to_string(source))?;
        let info = naga::valid::Validator::new(naga::valid::ValidationFlags::all(), caps)
            .validate(&module)
            .map_err(|error| error.emit_to_string(source))?;
        let index = module
            .entry_points
            .iter()
            .position(|entry| entry.stage == naga::ShaderStage::Fragment && entry.name == name)
            .ok_or("ordered fragment entry point missing")?;
        let entry = &module.entry_points[index];
        let markers = entry
            .function
            .body
            .iter()
            .filter_map(|statement| match statement {
                naga::Statement::Call {
                    function,
                    arguments,
                    result,
                } if arguments.is_empty() && result.is_none() => {
                    module.functions[*function].name.as_deref()
                }
                _ => None,
            })
            .filter(|name| matches!(*name, BEGIN | END));
        if !markers.eq([BEGIN, END]) || entry.early_depth_test.is_some() {
            return Err(
                "ordered fragment requires one top-level begin/end pair and late depth".into(),
            );
        }
        Ok((Self { module, info }, index))
    }

    pub fn emit(
        &self,
        entry: &str,
        constants: &PipelineConstants,
        binding_map: spv::BindingMap,
    ) -> Result<Vec<u32>, String> {
        let stage = naga::ShaderStage::Fragment;
        let (module, info) = naga::back::pipeline_constants::process_overrides(
            &self.module,
            &self.info,
            Some((stage, entry)),
            constants,
        )
        .map_err(|error| format!("ordered fragment constants: {error}"))?;
        let ordered_images: Vec<_> = module
            .global_variables
            .iter()
            .filter_map(|(_, var)| match module.types[var.ty].inner {
                naga::TypeInner::Image {
                    class: naga::ImageClass::Storage { access, .. },
                    ..
                } if access.contains(naga::StorageAccess::LOAD | naga::StorageAccess::STORE) => {
                    var.name.as_deref()
                }
                _ => None,
            })
            .collect();

        let options = spv::Options {
            flags: spv::WriterFlags::DEBUG | spv::WriterFlags::CLAMP_FRAG_DEPTH,
            fake_missing_bindings: false,
            binding_map,
            ..Default::default()
        };
        let pipeline = spv::PipelineOptions {
            shader_stage: stage,
            entry_point: entry.to_owned(),
        };
        let words = spv::write_vec(&module, &info, &options, Some(&pipeline))
            .map_err(|error| format!("ordered SPIR-V emission: {error}"))?;
        lower(&words, &ordered_images).ok_or("unexpected SPIR-V shape for ordered fragment".into())
    }
}

fn instruction(words: &[u32]) -> Option<(u32, &[u32], &[u32])> {
    let header = *words.first()?;
    let len = (header >> 16) as usize;
    if len == 0 || len > words.len() {
        return None;
    }
    Some((header & 0xffff, &words[..len], &words[len..]))
}

fn matches_name(words: &[u32], name: &str) -> bool {
    words
        .iter()
        .flat_map(|word| word.to_le_bytes())
        .take_while(|byte| *byte != 0)
        .eq(name.bytes())
}

fn append(out: &mut Vec<u32>, op: Op, operands: &[u32]) {
    out.push(((1 + operands.len() as u32) << 16) | op as u32);
    out.extend_from_slice(operands);
}

fn lower(words: &[u32], image_names: &[&str]) -> Option<Vec<u32>> {
    const HEADER_WORDS: usize = 5;
    let mut rest = words.get(HEADER_WORDS..)?;
    let mut entry = None;
    let mut begin = None;
    let mut end = None;
    let mut images = Vec::new();
    while !rest.is_empty() {
        let (op, inst, next) = instruction(rest)?;
        match Op::from_u32(op)? {
            Op::EntryPoint if entry.is_none() => entry = Some(*inst.get(2)?),
            Op::EntryPoint => return None,
            Op::MemoryModel if *inst.get(2)? != MemoryModel::GLSL450 as u32 => return None,
            Op::Name => {
                let id = *inst.get(1)?;
                let words = inst.get(2..)?;
                if matches_name(words, BEGIN) {
                    begin = Some(id);
                } else if matches_name(words, END) {
                    end = Some(id);
                } else if image_names.iter().any(|name| matches_name(words, name)) {
                    images.push(id);
                }
            }
            _ => (),
        }
        rest = next;
    }
    let (entry, begin, end) = (entry?, begin?, end?);
    if images.len() != image_names.len() || images.is_empty() {
        return None;
    }

    let mut output = words[..HEADER_WORDS].to_vec();
    let mut rest = &words[HEADER_WORDS..];
    let mut before_capability = true;
    let mut before_extension = true;
    let mut coherent = false;
    let mut function = 0;
    let mut next_marker = Some(begin);
    while !rest.is_empty() {
        let (op, inst, next) = instruction(rest)?;
        let op = Op::from_u32(op)?;
        if before_capability && op != Op::Capability {
            append(
                &mut output,
                Op::Capability,
                &[Capability::FragmentShaderPixelInterlockEXT as u32],
            );
            before_capability = false;
        }
        if before_extension && !matches!(op, Op::Capability | Op::Extension) {
            let bytes = *b"SPV_EXT_fragment_shader_interlock\0\0\0";
            let literal: Vec<_> = bytes
                .chunks_exact(4)
                .map(|word| {
                    u32::from_le_bytes(word.try_into().expect("four-byte SPIR-V string word"))
                })
                .collect();
            append(&mut output, Op::Extension, &literal);
            before_extension = false;
        }
        if !coherent && op == Op::Decorate {
            // In the GLSL450 memory model, coherent accesses let later
            // invocations observe storage writes ordered by the interlock.
            for image in &images {
                append(
                    &mut output,
                    Op::Decorate,
                    &[*image, Decoration::Coherent as u32],
                );
            }
            coherent = true;
        }
        match op {
            Op::EntryPoint => {
                output.extend_from_slice(inst);
                append(
                    &mut output,
                    Op::ExecutionMode,
                    &[entry, ExecutionMode::PixelInterlockOrderedEXT as u32],
                );
            }
            Op::Function => {
                function = *inst.get(2)?;
                output.extend_from_slice(inst);
            }
            Op::FunctionCall if matches!(*inst.get(3)?, id if id == begin || id == end) => {
                let called = *inst.get(3)?;
                if function != entry || next_marker != Some(called) || inst.len() != 4 {
                    return None;
                }
                let replacement = if called == begin {
                    next_marker = Some(end);
                    Op::BeginInvocationInterlockEXT
                } else {
                    next_marker = None;
                    Op::EndInvocationInterlockEXT
                };
                append(&mut output, replacement, &[]);
            }
            _ => output.extend_from_slice(inst),
        }
        rest = next;
    }
    (coherent && next_marker.is_none()).then_some(output)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ordered_fragment_lowers_markers_and_coherent_image() {
        let (shader, _) = Shader::parse(
            r#"
@group(1) @binding(7) var color: texture_storage_2d<rgba8unorm, read_write>;
fn map_interlock_begin() {}
fn map_interlock_end() {}
override write_color: bool = false;
@fragment fn fs(@builtin(position) pixel: vec4f) -> @builtin(frag_depth) f32 {
    map_interlock_begin();
    let at = vec2i(pixel.xy);
    let texel = textureLoad(color, at);
    if write_color { textureStore(color, at, texel * 0.5); }
    map_interlock_end();
    return 0.5;
}
"#,
            "fs",
            naga::valid::Capabilities::all(),
        )
        .unwrap();
        let mut constants = PipelineConstants::default();
        constants.insert("write_color".to_owned(), 1.0);
        let mut map = spv::BindingMap::new();
        map.insert(
            naga::ResourceBinding {
                group: 1,
                binding: 7,
            },
            spv::BindingInfo {
                descriptor_set: 1,
                binding: 0,
                binding_array_size: None,
            },
        );
        let words = shader.emit("fs", &constants, map).unwrap();
        let mut rest = &words[5..];
        let mut seen = Vec::new();
        while let Some((op, inst, next)) = instruction(rest) {
            if op == Op::Decorate as u32 && inst.get(2) == Some(&(Decoration::Coherent as u32)) {
                seen.push(Op::Decorate);
            } else if op == Op::BeginInvocationInterlockEXT as u32 {
                seen.push(Op::BeginInvocationInterlockEXT);
            } else if op == Op::EndInvocationInterlockEXT as u32 {
                seen.push(Op::EndInvocationInterlockEXT);
            }
            rest = next;
        }
        assert_eq!(
            seen,
            [
                Op::Decorate,
                Op::BeginInvocationInterlockEXT,
                Op::EndInvocationInterlockEXT
            ]
        );
    }
}
