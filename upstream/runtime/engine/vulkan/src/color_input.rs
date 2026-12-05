//! WGSL has no subpass input type. Translate the one read-only binding named
//! at module creation into a single-sampled Vulkan input attachment.
use spirv::{Capability, Decoration, Dim, ImageFormat, Op, StorageClass};
use std::collections::BTreeSet;

fn instruction(out: &mut Vec<u32>, op: Op, args: &[u32]) {
    out.push(((1 + args.len() as u32) << 16) | op as u32);
    out.extend_from_slice(args);
}

pub fn lower(code: &[u32], binding: naga::ResourceBinding) -> Result<Vec<u32>, String> {
    let mut input = code.get(5..).ok_or("truncated SPIR-V header")?;
    let mut instructions = Vec::new();
    while !input.is_empty() {
        let length = (input[0] >> 16) as usize;
        if length == 0 || length > input.len() { return Err("invalid SPIR-V word count".into()); }
        let op = Op::from_u32(input[0] & 65535).ok_or("unknown SPIR-V opcode")?;
        instructions.push((op, &input[1..length]));
        input = &input[length..];
    }
    let decorated = |kind: Decoration, value| instructions.iter().filter_map(move |&(op, a)| {
        (op == Op::Decorate && a.get(1..) == Some(&[kind as u32, value])).then(|| a[0])
    }).collect::<BTreeSet<_>>();
    let groups = decorated(Decoration::DescriptorSet, binding.group);
    let bindings = decorated(Decoration::Binding, binding.binding);
    let mut slot = groups.intersection(&bindings);
    let variable = *slot.next().ok_or("missing color input binding")?;
    if slot.next().is_some() { return Err("ambiguous color input binding".into()); }
    let pointer = instructions.iter().find_map(|&(op, a)|
        (op == Op::Variable && a.get(1) == Some(&variable)).then(|| a[0])).ok_or("missing image variable")?;
    let image = instructions.iter().find_map(|&(op, a)| {
        (op == Op::TypePointer && a.first() == Some(&pointer)
            && a.get(1) == Some(&(StorageClass::UniformConstant as u32))).then(|| a[2])
    }).ok_or("color input must be an image")?;
    let description = instructions.iter().find_map(|&(op, a)|
        (op == Op::TypeImage && a.first() == Some(&image)).then_some(a)).ok_or("missing color input type")?;
    // OpTypeImage operands after the dimension are Depth, Arrayed, MS and Sampled.
    if description.len() != 8 || description[2] != Dim::Dim2D as u32 ||
        description[3..7] != [0,0,0,2] ||
        !matches!(ImageFormat::from_u32(description[7]), Some(ImageFormat::Rgba8 | ImageFormat::R32ui)) {
        return Err("expected a single-sampled 2D storage image".into());
    }
    // Other variables can share both the emitted image type and its pointer.
    // Give this binding its own SubpassData type and leave them untouched.
    let new_image = code[3];
    let new_pointer = new_image.checked_add(1).ok_or("SPIR-V ID overflow")?;
    let mut result = code[..5].to_vec();
    result[3] = new_pointer.checked_add(1).ok_or("SPIR-V ID overflow")?;
    instruction(&mut result, Op::Capability, &[Capability::InputAttachment as u32]);
    let mut loads = BTreeSet::new();
    let mut zero = BTreeSet::new();
    let mut reads = 0;
    for (op, a) in instructions {
        match op {
            Op::ConstantNull => { zero.insert(a[1]); }
            Op::Constant if a[2..].iter().all(|&v| v == 0) => { zero.insert(a[1]); }
            Op::ConstantComposite if a[2..].iter().all(|v| zero.contains(v)) => { zero.insert(a[1]); }
            Op::Decorate if a[0] == variable => {
                if a[1] == Decoration::NonWritable as u32 { continue; }
                if a[1] == Decoration::Binding as u32 {
                    instruction(&mut result, Op::Decorate, &[variable, Decoration::InputAttachmentIndex as u32, 0]);
                }
            }
            Op::Variable if a[1] == variable => {
                instruction(&mut result, Op::TypeImage, &[new_image, description[1], Dim::DimSubpassData as u32,0,0,0,2,0]);
                instruction(&mut result, Op::TypePointer, &[new_pointer,StorageClass::UniformConstant as u32,new_image]);
                instruction(&mut result, Op::Variable, &[new_pointer,variable,StorageClass::UniformConstant as u32]);
                continue;
            }
            Op::Load if a[2] == variable => {
                loads.insert(a[1]);
                instruction(&mut result, Op::Load, &[new_image,a[1],variable]);
                continue;
            }
            Op::ImageQuerySize | Op::ImageQuerySizeLod | Op::ImageQuerySamples | Op::ImageQueryLevels
                if loads.contains(&a[2]) => return Err("cannot query an input attachment".into()),
            Op::FunctionCall if a[3..].iter().any(|id| *id == variable || loads.contains(id)) =>
                return Err("read an input attachment directly at its declaration".into()),
            Op::ImageRead if loads.contains(&a[2]) => {
                if a.len() != 4 || !zero.contains(&a[3]) {
                    return Err("local color loads require a constant zero coordinate".into());
                }
                reads += 1;
            }
            _ => {}
        }
        instruction(&mut result, op, a);
    }
    if reads == 0 { return Err("local color entry has no input load".into()); }
    Ok(result)
}
