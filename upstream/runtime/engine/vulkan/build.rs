fn main() {
    let root = std::path::PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let header = root.join("include/at1/vulkan.h");
    build_shader_programs(&root);
    println!("cargo:rerun-if-changed={}", header.display());
    for name in ["LIBCLANG_PATH", "CLANG_PATH", "LLVM_CONFIG_PATH"] {
        println!("cargo:rerun-if-env-changed={name}");
    }
    bindgen::Builder::default()
        .parse_callbacks(Box::new(bindgen::CargoCallbacks::new()))
        .header(header.to_string_lossy())
        .allowlist_type("At1Vk.*")
        .allowlist_var("(At1Vk|AT1_VK_).*")
        .blocklist_function(".*")
        .prepend_enum_name(false)
        .layout_tests(false)
        .derive_default(true)
        .generate_comments(false)
        .generate()
        .expect("Vulkan declarations")
        .write_to_file(
            std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("ffi.rs"),
        )
        .expect("write bindings");
}

#[derive(Clone, Copy)]
struct Entry {
    name: &'static str,
    stage: &'static str,
    file: &'static str,
    bindings: &'static [(u32, u32, &'static str)],
}

const FULLSCREEN: Entry = Entry {
    name: "vertex", stage: "Vertex", file: "fullscreen.vert", bindings: &[],
};

const PROGRAMS: &[(&str, &[Entry])] = &[
    ("CaptureRgb", &[Entry { name: "capture", stage: "Compute", file: "capture_rgb.comp",
        bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER")] }]),
    ("DepthExport", &[Entry { name: "main", stage: "Compute", file: "depth_export.comp",
        bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "UNIFORM_BUFFER"), (0, 2, "STORAGE_IMAGE")] }]),
    ("DepthPreserve", &[Entry { name: "main", stage: "Compute", file: "depth_preserve.comp",
        bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "UNIFORM_BUFFER"), (0, 2, "STORAGE_IMAGE")] }]),
    ("SurfaceResize", &[
        FULLSCREEN,
        Entry { name: "fragment", stage: "Fragment", file: "surface_resize.frag",
            bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER")] },
        Entry { name: "color_only", stage: "Fragment", file: "surface_resize_color.frag",
            bindings: &[(0, 0, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER")] },
        Entry { name: "depth_only", stage: "Fragment", file: "surface_resize_depth.frag",
            bindings: &[(0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER")] },
    ]),
    ("SurfaceRestore", &[
        FULLSCREEN,
        Entry { name: "fragment", stage: "Fragment", file: "surface_restore.frag",
            bindings: &[(0, 0, "STORAGE_BUFFER")] },
        Entry { name: "depth_only", stage: "Fragment", file: "surface_restore_depth.frag",
            bindings: &[(0, 0, "STORAGE_BUFFER")] },
    ]),
    ("SurfaceRgb", &[
        FULLSCREEN,
        Entry { name: "fragment", stage: "Fragment", file: "surface_rgb.frag",
            bindings: &[(0, 0, "STORAGE_BUFFER")] },
        Entry { name: "captured", stage: "Fragment", file: "surface_captured.frag",
            bindings: &[(0, 1, "SAMPLED_IMAGE"), (0, 2, "UNIFORM_BUFFER")] },
    ]),
    ("WindowUi", &[
        Entry { name: "vs", stage: "Vertex", file: "window_ui.vert",
            bindings: &[(0, 0, "UNIFORM_BUFFER"), (0, 1, "STORAGE_BUFFER")] },
        Entry { name: "fs", stage: "Fragment", file: "window_ui.frag",
            bindings: &[(0, 0, "UNIFORM_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER")] },
    ]),
    ("Blit", &[
        Entry { name: "vs", stage: "Vertex", file: "blit.vert", bindings: &[] },
        Entry { name: "vs_area", stage: "Vertex", file: "blit_area.vert",
            bindings: &[(0, 1, "UNIFORM_BUFFER")] },
        Entry { name: "fs", stage: "Fragment", file: "blit.frag",
            bindings: &[(0, 1, "UNIFORM_BUFFER"), (0, 2, "SAMPLED_IMAGE")] },
        Entry { name: "fs_native_size", stage: "Fragment", file: "blit_native_size.frag",
            bindings: &[(0, 0, "SAMPLER"), (0, 2, "SAMPLED_IMAGE")] },
        Entry { name: "fs_area", stage: "Fragment", file: "blit_area.frag",
            bindings: &[(0, 0, "SAMPLER"), (0, 2, "SAMPLED_IMAGE")] },
    ]),
    ("Overlay", &[
        Entry { name: "vs", stage: "Vertex", file: "fullscreen.vert", bindings: &[] },
        Entry { name: "fs", stage: "Fragment", file: "overlay.frag",
            bindings: &[(0, 0, "STORAGE_BUFFER"), (0, 1, "UNIFORM_BUFFER")] },
    ]),
    ("Materials", &[
        Entry { name: "vs", stage: "Vertex", file: "material.vert", bindings: &[] },
        Entry { name: "vs_sprite", stage: "Vertex", file: "material_sprite.vert",
            bindings: &[(2,0,"UNIFORM_BUFFER")] },
        Entry { name: "fs", stage: "Fragment", file: "material.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER")] },
        Entry { name: "fs_paired_depth", stage: "Fragment", file: "material_paired_depth.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER")] },
        Entry { name: "fs_surface", stage: "Fragment", file: "material_surface.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER")] },
        Entry { name: "fs_modulated_add_rgb", stage: "Fragment", file: "material_add.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER")] },
        Entry { name: "fs_subtractive_rgb", stage: "Fragment", file: "material_subtract.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER")] },
        Entry { name: "fs_coverage_source_over_rgb", stage: "Fragment", file: "material_coverage.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER"), (1,0,"SAMPLED_IMAGE")] },
        Entry { name: "fs_nonzero_source_over_rgb", stage: "Fragment", file: "material_nonzero.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER"), (1,0,"SAMPLED_IMAGE")] },
    ]),
    ("Ct24Local", &[
        Entry { name: "fs_ct24_local", stage: "Fragment", file: "ct24_local.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (1,6,"INPUT_ATTACHMENT")] },
    ]),
    ("RasterUtility", &[
        Entry { name: "vs_ct24_sprite", stage: "Vertex", file: "ct24_sprite.vert",
            bindings: &[(0,2,"UNIFORM_BUFFER")] },
        Entry { name: "fs_ct24_pair", stage: "Fragment", file: "ct24_pair.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,7,"SAMPLED_IMAGE")] },
        Entry { name: "fs_ct24_sprite", stage: "Fragment", file: "ct24_sprite.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (0,7,"SAMPLED_IMAGE")] },
        Entry { name: "fs_ct24_depth_sprite", stage: "Fragment", file: "ct24_depth_sprite.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (0,7,"SAMPLED_IMAGE")] },
        Entry { name: "fs_surface_rgb", stage: "Fragment", file: "ct24_surface_rgb.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,6,"SAMPLED_IMAGE")] },
        Entry { name: "vs_solid_screen", stage: "Vertex", file: "solid_screen.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_ct24_fork", stage: "Vertex", file: "solid_fork.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER")] },
        Entry { name: "fs_solid_screen", stage: "Fragment", file: "solid_screen.frag", bindings: &[] },
        Entry { name: "fs_solid_screen_color", stage: "Fragment", file: "solid_color.frag", bindings: &[] },
        Entry { name: "fs_ct24_fork", stage: "Fragment", file: "solid_fork.frag",
            bindings: &[(0,7,"SAMPLED_IMAGE")] },
        Entry { name: "vs_field_write", stage: "Vertex", file: "field_fullscreen.vert", bindings: &[] },
        Entry { name: "fs_field_fold", stage: "Fragment", file: "field_fold.frag",
            bindings: &[(0,9,"STORAGE_IMAGE"), (0,10,"STORAGE_IMAGE"),
                        (1,0,"STORAGE_BUFFER"), (1,1,"STORAGE_BUFFER")] },
        Entry { name: "cs_field_resolve_d32", stage: "Compute", file: "field_resolve.comp",
            bindings: &[(0,9,"STORAGE_IMAGE"), (0,10,"SAMPLED_IMAGE"), (0,11,"STORAGE_BUFFER"),
                        (1,0,"STORAGE_BUFFER"), (1,1,"STORAGE_BUFFER")] },
        Entry { name: "fs_field_write_depth", stage: "Fragment", file: "field_write.frag",
            bindings: &[(0,11,"STORAGE_BUFFER"), (1,0,"STORAGE_BUFFER")] },
    ]),
    ("Canvas", &[
        Entry { name: "pc_scene_canvas", stage: "Compute", file: "canvas.comp",
            bindings: &[(0,2,"UNIFORM_BUFFER"), (0,3,"STORAGE_BUFFER"), (0,6,"STORAGE_BUFFER"),
                        (1,0,"STORAGE_IMAGE"), (1,2,"STORAGE_BUFFER")] },
        Entry { name: "pc_scene_canvas_capture", stage: "Compute", file: "canvas_capture.comp",
            bindings: &[(0,2,"UNIFORM_BUFFER"), (0,3,"STORAGE_BUFFER"), (0,6,"STORAGE_BUFFER"),
                        (1,0,"STORAGE_IMAGE"), (1,2,"STORAGE_BUFFER"),
                        (2,0,"STORAGE_IMAGE"), (2,1,"STORAGE_BUFFER")] },
        Entry { name: "pc_scene_canvas_replay", stage: "Compute", file: "canvas_replay.comp",
            bindings: &[(0,7,"STORAGE_IMAGE"), (0,8,"SAMPLED_IMAGE"), (0,10,"UNIFORM_BUFFER")] },
    ]),
];

fn shader_tool(name: &str, variable: &str) -> std::path::PathBuf {
    println!("cargo:rerun-if-env-changed={variable}");
    if let Some(path) = std::env::var_os(variable) {
        return path.into();
    }
    println!("cargo:rerun-if-env-changed=VULKAN_SDK");
    if let Some(sdk) = std::env::var_os("VULKAN_SDK") {
        let path = std::path::PathBuf::from(sdk)
            .join(if cfg!(windows) { "Bin" } else { "bin" })
            .join(format!("{name}{}", std::env::consts::EXE_SUFFIX));
        if path.is_file() { return path; }
    }
    name.into()
}

fn run_shader_tool(command: &mut std::process::Command) {
    let output = command.output().unwrap_or_else(|e|
        panic!("cannot execute {command:?}: {e}; install the host Vulkan SDK shader tools"));
    assert!(output.status.success(), "{command:?} failed:\n{}\n{}",
        String::from_utf8_lossy(&output.stdout), String::from_utf8_lossy(&output.stderr));
}

// Inspect descriptor decorations during the build, not in the game.
// Reject stale metadata rather than allowing
// an optimized-away or newly introduced binding to drift from the host ABI.
fn check_shader_bindings(words: &[u32], entry: &Entry) {
    use std::collections::{BTreeMap, BTreeSet};
    assert!(words.len() >= 5 && words[0] == 0x07230203, "invalid SPIR-V header");
    let (mut sets, mut bindings) = (BTreeMap::new(), BTreeMap::new());
    let mut i = 5;
    while i < words.len() {
        let count = (words[i] >> 16) as usize;
        assert!(count > 0 && i + count <= words.len(), "malformed SPIR-V instruction");
        // OpDecorate; Binding = 33, DescriptorSet = 34.
        if words[i] & 0xffff == 71 && count == 4 {
            match words[i+2] {
                33 => { bindings.insert(words[i+1], words[i+3]); },
                34 => { sets.insert(words[i+1], words[i+3]); },
                _ => {}
            }
        }
        i += count;
    }
    let actual: BTreeSet<_> = bindings.iter().map(|(id, binding)|
        (*sets.get(id).expect("descriptor set decoration"), *binding)).collect();
    let expected: BTreeSet<_> = entry.bindings.iter().map(|&(set, binding, _)| (set, binding)).collect();
    assert_eq!(actual, expected, "descriptor metadata mismatch: {}", entry.file);
}

fn build_shader_programs(root: &std::path::Path) {
    use std::fmt::Write;
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let shaders = root.join("shaders");
    println!("cargo:rerun-if-changed={}", shaders.display());
    let glslang = shader_tool("glslangValidator", "AT1_GLSLANG");
    let validator = shader_tool("spirv-val", "AT1_SPIRV_VAL");
    let mut generated = String::new();
    let mut arms = String::new();
    let mut binaries = std::collections::BTreeMap::new();
    for &(program, entries) in PROGRAMS {
        let mut metadata = String::new();
        for entry in entries {
            let id = if let Some(&id) = binaries.get(entry.file) { id } else {
                let id = binaries.len();
                let source = shaders.join(entry.file);
                let spv = out.join(format!("shader_{id}.spv"));
                // Vulkan 1.3 devices accept SPIR-V 1.3; don't introduce a
                // feature requirement just because the build SDK is newer.
                run_shader_tool(std::process::Command::new(&glslang)
                    .args(["-V", "--target-env", "vulkan1.1", "-Os", "-o"])
                    .arg(&spv).arg(&source));
                run_shader_tool(std::process::Command::new(&validator)
                    .args(["--target-env", "vulkan1.3"]).arg(&spv));
                let bytes = std::fs::read(&spv).expect("read compiled shader");
                assert_eq!(bytes.len() % 4, 0, "SPIR-V word alignment");
                let words: Vec<u32> = bytes.chunks_exact(4)
                    .map(|w| u32::from_le_bytes(w.try_into().unwrap())).collect();
                check_shader_bindings(&words, entry);
                writeln!(generated, "static SHADER_{id}: &[u32] = &{words:?};").unwrap();
                binaries.insert(entry.file, id);
                id
            };
            let bindings = entry.bindings.iter().map(|(set, binding, kind)|
                format!("({set},{binding},vk::DescriptorType::{kind})")).collect::<Vec<_>>().join(",");
            writeln!(metadata, "PreparedEntry {{ name: {:?}, stage: naga::ShaderStage::{}, bindings: &[{}], words: SHADER_{} }},",
                entry.name, entry.stage, bindings, id).unwrap();
        }
        writeln!(generated, "static PROGRAM_{program}: &[PreparedEntry] = &[{metadata}];").unwrap();
        writeln!(arms, "At1VkShaderProgram_{program} => Some(PROGRAM_{program}),").unwrap();
    }
    writeln!(generated, "fn prepared_program(program: At1VkShaderProgram) -> Option<&'static [PreparedEntry]> {{ match program {{ {arms} _ => None }} }}").unwrap();
    std::fs::write(out.join("shader_programs.rs"), generated).expect("write native shader registry");
}
