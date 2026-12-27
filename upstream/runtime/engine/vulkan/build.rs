use std::{collections::{BTreeMap, BTreeSet}, fmt::Write};

fn main() {
    // SAFETY: claim Cargo's inherited jobserver before opening files or spawning workers.
    // Unknown/non-Cargo hosts still build serially using the caller's slot.
    let jobs = unsafe { jobserver::Client::from_env_ext(true) }.client.ok();
    let root = std::path::PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let header = root.join("include/at1/vulkan.h");
    build_shader_programs(&root, jobs.as_ref());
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
    file: &'static str, // profile label in GPU timing reports
    source: &'static str,
    defines: &'static [&'static str],
    bindings: Bindings,
}

type Bindings = &'static [(u32, u32, &'static str)];
type DescriptorSlot = (u32, u32);
type ShaderInterface = BTreeMap<DescriptorSlot, &'static str>;

#[derive(Debug, PartialEq, Eq)]
enum Stage { Vertex = 0, Fragment = 4, Compute = 5 }

const fn shader(name: &'static str, file: &'static str, bindings: Bindings) -> Entry {
    Entry { name, file, source: file, defines: &[], bindings }
}

impl Entry {
    const fn from_source(mut self, source: &'static str, defines: &'static [&'static str]) -> Self {
        self.source = source;
        self.defines = defines;
        self
    }

    fn key(&self) -> (&'static str, &'static [&'static str]) {
        (self.source, self.defines)
    }

    fn stage(&self) -> Stage {
        match self.source.rsplit_once('.') {
            Some((_, "vert")) => Stage::Vertex,
            Some((_, "frag")) => Stage::Fragment,
            Some((_, "comp")) => Stage::Compute,
            _ => panic!("unknown shader stage: {}", self.file),
        }
    }
}

const MATERIAL_TEXTURE: Bindings = &[
    (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLER"),
];

const STOCK_LOD: &str = "AT1_STOCK_LEVEL_ZERO=true";
const SURFACE_LOD: &str = "AT1_NATIVE_SURFACE_LEVEL_ZERO=1";
const FIXED_POINT: &str = "AT1_NATIVE_SURFACE_FIXED_POINT";
const INTEGER_Z: &str = "AT1_INTEGER_DEPTH";
const D32: &str = "AT1_WRITE_D32";
const DUAL: &str = "AT1_DUAL_SOURCE";
const STOCK: &[&str] = &[STOCK_LOD];

const fn raster(name: &'static str, label: &'static str, bindings: Bindings, flags: &'static [&'static str]) -> Entry {
    shader(name, label, bindings).from_source("raster_color.frag", flags)
}

const fn pc_raster(name: &'static str, label: &'static str, flags: &'static [&'static str]) -> Entry {
    shader(name, label, RASTER_MATERIAL).from_source("raster_pc_color.frag", flags)
}

const RASTER_MATERIAL: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"),
    (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
    (0, 6, "SAMPLED_IMAGE"), (0, 7, "SAMPLED_IMAGE"),
    (0, 8, "SAMPLED_IMAGE"),
];

const RASTER_SURFACE: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"),
    (0, 4, "SAMPLED_IMAGE"), (0, 6, "SAMPLED_IMAGE"),
    (0, 7, "SAMPLED_IMAGE"), (0, 8, "SAMPLED_IMAGE"),
];

const WORLD_DIRECT: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"),
    (0, 2, "UNIFORM_BUFFER"), (0, 9, "UNIFORM_BUFFER"),
    (0, 10, "STORAGE_BUFFER"), (0, 11, "STORAGE_BUFFER"),
    (1, 2, "UNIFORM_BUFFER"),
];

const WORLD_MAP: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"),
    (0, 2, "UNIFORM_BUFFER"), (0, 9, "UNIFORM_BUFFER"),
    (0, 10, "STORAGE_BUFFER"), (0, 11, "STORAGE_BUFFER"),
];

const WORLD_INDIRECT: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"),
    (0, 9, "UNIFORM_BUFFER"), (0, 10, "STORAGE_BUFFER"),
    (0, 11, "STORAGE_BUFFER"), (1, 3, "STORAGE_BUFFER"),
    (1, 4, "STORAGE_BUFFER"), (1, 5, "STORAGE_BUFFER"),
];

const DEPTH_TRANSFER: Bindings = &[
    (0, 0, "SAMPLED_IMAGE"), (0, 1, "UNIFORM_BUFFER"), (0, 2, "STORAGE_IMAGE"),
];
const MATERIAL_COVERAGE: Bindings = &[
    (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLER"), (1, 0, "SAMPLED_IMAGE"),
];
const MATERIAL_COVERAGE_LOCAL: Bindings = &[
    (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLER"), (1, 0, "INPUT_ATTACHMENT"),
];
const PC_REPEAT: Bindings = &[(0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER")];
const RASTER_SCREEN_PAIR: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
    (0, 5, "SAMPLER"), (0, 6, "SAMPLED_IMAGE"),
    (1, 0, "INPUT_ATTACHMENT"), (1, 1, "INPUT_ATTACHMENT"),
];
const RASTER_SCREEN_INPUT: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
    (0, 5, "SAMPLER"), (0, 6, "SAMPLED_IMAGE"), (0, 7, "SAMPLED_IMAGE"),
    (0, 8, "SAMPLED_IMAGE"), (1, 6, "INPUT_ATTACHMENT"),
];
const RASTER_FIELD_INPUT: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
    (0, 5, "SAMPLER"), (0, 6, "SAMPLED_IMAGE"), (0, 7, "SAMPLED_IMAGE"),
    (0, 8, "SAMPLED_IMAGE"), (2, 6, "INPUT_ATTACHMENT"),
];
const RASTER_MAP_COVERAGE: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
    (2, 1, "STORAGE_IMAGE"), (2, 2, "SAMPLED_IMAGE"),
];
const RASTER_MAP_ORDERED: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
    (2, 0, "STORAGE_IMAGE"), (2, 1, "STORAGE_IMAGE"), (2, 2, "SAMPLED_IMAGE"),
];
const RASTER_PAIRED_INPUT: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
    (2, 0, "INPUT_ATTACHMENT"), (2, 1, "INPUT_ATTACHMENT"),
];
const SCREEN_TRANSFORM: Bindings = &[(0, 2, "UNIFORM_BUFFER")];
const SOLID_SCREEN_TRANSFORM: Bindings = &[(0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER")];
const CT24_SPRITE: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
    (0, 5, "SAMPLER"), (0, 7, "SAMPLED_IMAGE"),
];
const CT24_LOCAL: Bindings = &[
    (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
    (0, 5, "SAMPLER"), (1, 6, "INPUT_ATTACHMENT"),
];

include!("shader_fixtures.rs");

const FULLSCREEN: Entry = shader("vertex", "fullscreen.vert", &[]);

const PROGRAMS: &[(&str, &[Entry])] = &[
    ("CaptureRgb", &[shader("capture", "capture_rgb.comp", &[
            (0, 0, "SAMPLED_IMAGE"), (0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER"),
        ])]),
    ("DepthExport", &[shader("main", "depth_export.comp", DEPTH_TRANSFER)]),
    ("DepthPreserve", &[shader("main", "depth_preserve.comp", DEPTH_TRANSFER).from_source("depth_export.comp", &["AT1_PRESERVE_RAW_Z"])]),
    ("DepthImport", &[
        shader("vs_depth_import", "fullscreen.vert", &[]),
        shader("fs_depth_import", "depth_import.frag", &[(0, 0, "SAMPLED_IMAGE")]),
    ]),
    ("SurfaceResize", &[
        FULLSCREEN,
        shader("raster", "surface_resize_raster.frag", &[
            (0, 0, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER"),
        ]).from_source("surface_resize.frag", &["AT1_RASTER_DEPTH"]),
        shader("fragment", "surface_resize.frag", &[
            (0, 0, "SAMPLED_IMAGE"), (0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"),
            (0, 3, "UNIFORM_BUFFER"),
        ]),
        shader("color_only", "surface_resize_color.frag", &[(0, 0, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER")])
            .from_source("surface_resize.frag", &["AT1_RESIZE_COLOR_ONLY"]),
        shader("depth_only", "surface_resize_depth.frag", &[
            (0, 1, "SAMPLED_IMAGE"), (0, 2, "SAMPLED_IMAGE"), (0, 3, "UNIFORM_BUFFER"),
        ]).from_source("surface_resize.frag", &["AT1_RESIZE_DEPTH_ONLY"]),
    ]),
    ("SurfaceRgb", &[
        shader("vertex", "surface_rgb.vert", &[(0, 2, "STORAGE_BUFFER")]),
        shader("fragment", "surface_rgb.frag", &[(0, 1, "SAMPLED_IMAGE"), (0, 2, "STORAGE_BUFFER")]),
        shader("words", "surface_rgb_words.frag", &[(0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER")]),
    ]),
    ("WindowUi", &[
        shader("vs", "window_ui.vert", &[(0, 0, "UNIFORM_BUFFER"), (0, 1, "STORAGE_BUFFER")]),
        shader("fs", "window_ui.frag", &[
            (0, 0, "UNIFORM_BUFFER"), (0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER"),
        ]),
    ]),
    ("Blit", &[
        shader("vs", "blit.vert", &[]),
        shader("vs_area", "blit_area.vert", &[(0, 1, "UNIFORM_BUFFER")]),
        shader("fs", "blit.frag", &[(0, 1, "UNIFORM_BUFFER"), (0, 2, "SAMPLED_IMAGE")]),
        shader("fs_double_area", "blit_double_area.frag", &[(0, 1, "UNIFORM_BUFFER"), (0, 2, "SAMPLED_IMAGE")])
            .from_source("blit.frag", &["AT1_DOUBLE_ONLY"]),
        shader("fs_native_size", "blit_native_size.frag", &[(0, 0, "SAMPLER"), (0, 2, "SAMPLED_IMAGE")]),
        shader("fs_area", "blit_area.frag", &[(0, 0, "SAMPLER"), (0, 2, "SAMPLED_IMAGE")]),
    ]),
    ("Overlay", &[
        shader("vs", "fullscreen.vert", &[]),
        shader("fs", "overlay.frag", &[(0, 0, "STORAGE_BUFFER"), (0, 1, "UNIFORM_BUFFER")]),
        shader("vs_marker", "blit.vert", &[]),
        shader("fs_marker", "field_marker.frag", &[]),
    ]),
    ("Materials", &[
        shader("vs", "material.vert", &[]),
        shader("vs_model", "material_model.vert", &[(2, 0, "UNIFORM_BUFFER")]),
        shader("vs_sprite", "material_sprite.vert", &[(2, 0, "UNIFORM_BUFFER")]),
        shader("fs", "material.frag", MATERIAL_TEXTURE),
        shader("fs_camera", "material_camera.frag", MATERIAL_TEXTURE).from_source("material.frag", &["AT1_CAMERA_MATERIAL"]),
        shader("fs_grade", "material_grade.frag", MATERIAL_COVERAGE),
        shader("fs_reflection", "material_reflection.frag", MATERIAL_COVERAGE),
        shader("fs_paired_depth", "material_paired_depth.frag", MATERIAL_TEXTURE),
        shader("fs_surface", "material_surface.frag", MATERIAL_TEXTURE),
        shader("fs_modulated_add_rgb", "material_add.frag", MATERIAL_TEXTURE),
        shader("fs_subtractive_rgb", "material_subtract.frag", MATERIAL_TEXTURE)
            .from_source("material_add.frag", &["AT1_SUBTRACTIVE_RGB"]),
        shader("fs_coverage_source_over_rgb", "material_coverage.frag", MATERIAL_COVERAGE),
        shader("fs_nonzero_source_over_rgb", "material_nonzero.frag", MATERIAL_COVERAGE),
    ]),
    ("MaterialColorLocal", &[
        shader("fs_reflection", "material_reflection_local.frag", MATERIAL_COVERAGE_LOCAL)
            .from_source("material_reflection.frag", &["AT1_LOCAL_COLOR"]),
        shader("fs_coverage_source_over_rgb", "material_coverage_local.frag", MATERIAL_COVERAGE_LOCAL)
            .from_source("material_coverage.frag", &["AT1_LOCAL_COLOR"]),
        shader("fs_nonzero_source_over_rgb", "material_nonzero_local.frag", MATERIAL_COVERAGE_LOCAL)
            .from_source("material_nonzero.frag", &["AT1_LOCAL_COLOR"]),
    ]),
    ("Ct24Local", &[
        shader("fs_ct24_local", "ct24_local.frag", CT24_LOCAL)
            .from_source("ct24_sprite.frag", &["AT1_CT24_LOCAL"]),
        shader("fs_ct24_local_depth", "ct24_local_depth.frag", CT24_LOCAL)
            .from_source("ct24_sprite.frag", &["AT1_CT24_LOCAL", "AT1_CT24_DEPTH"]),
        shader("fs_ct24_local_depth_point", "ct24_local_depth_point.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (1, 6, "INPUT_ATTACHMENT"),
        ]).from_source("ct24_sprite.frag", &["AT1_CT24_LOCAL", "AT1_CT24_DEPTH", "AT1_CT24_POINT"]),
    ]),
    ("RasterMaterial", &[
        raster("fs", "raster_rgba_depth.frag", RASTER_MATERIAL, &[INTEGER_Z]),
        raster("fs_stock", "raster_rgba_depth_stock.frag", RASTER_MATERIAL, &[INTEGER_Z, STOCK_LOD]),
        raster("fs_color", "raster_color.frag", RASTER_MATERIAL, &[]),
        raster("fs_color_stock", "raster_color_stock.frag", RASTER_MATERIAL, &[STOCK_LOD]),
        raster("fs_color_depth", "raster_color_d32.frag", RASTER_MATERIAL, &[D32]),
        raster("fs_color_depth_stock", "raster_color_d32_stock.frag", RASTER_MATERIAL, &[D32, STOCK_LOD]),
        raster("fs_depth", "raster_rgba_d32.frag", RASTER_MATERIAL, &[INTEGER_Z, D32]),
        raster("fs_depth_stock", "raster_rgba_d32_stock.frag", RASTER_MATERIAL, &[INTEGER_Z, D32, STOCK_LOD]),
        raster("fs_surface", "raster_rgba_depth_surface.frag", RASTER_SURFACE, &[INTEGER_Z, SURFACE_LOD]),
        raster("fs_surface_point", "raster_rgba_depth_surface_point.frag", RASTER_SURFACE, &[INTEGER_Z, SURFACE_LOD, FIXED_POINT]),
        raster("fs_color_surface", "raster_color_surface.frag", RASTER_SURFACE, &[SURFACE_LOD]),
        raster("fs_color_surface_point", "raster_color_surface_point.frag", RASTER_SURFACE, &[SURFACE_LOD, FIXED_POINT]),
        raster("fs_color_depth_surface", "raster_color_d32_surface.frag", RASTER_SURFACE, &[D32, SURFACE_LOD]),
        raster("fs_color_depth_surface_point", "raster_color_d32_surface_point.frag", RASTER_SURFACE, &[D32, SURFACE_LOD, FIXED_POINT]),
        raster("fs_depth_surface", "raster_rgba_d32_surface.frag", RASTER_SURFACE, &[INTEGER_Z, D32, SURFACE_LOD]),
        raster("fs_depth_surface_point", "raster_rgba_d32_surface_point.frag", RASTER_SURFACE, &[INTEGER_Z, D32, SURFACE_LOD, FIXED_POINT]),
        pc_raster("fs_pc_material", "raster_pc_d32.frag", &[D32]),
        pc_raster("fs_pc_material_stock", "raster_pc_d32_stock.frag", &[D32, STOCK_LOD]),
        pc_raster("fs_pc_color_only", "raster_pc_color.frag", &[]),
        pc_raster("fs_pc_color_only_stock", "raster_pc_color_stock.frag", &[STOCK_LOD]),
        pc_raster("fs_pc_dual", "raster_pc_dual_d32.frag", &[DUAL, D32]),
        shader("fs_pc_repeat_modulate", "raster_pc_repeat_modulate.frag", PC_REPEAT),
        shader("fs_pc_repeat_attachment", "raster_pc_repeat_attachment.frag", PC_REPEAT)
            .from_source("raster_pc_repeat_modulate.frag", &["AT1_REPEAT_ATTACHMENT"]),
        shader("fs_pc_unlit_dual_stock", "raster_pc_unlit_dual_d32_stock.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
        ]).from_source("raster_pc_color.frag", &[DUAL, D32, STOCK_LOD, "AT1_STOCK_MODEL_TRIANGLES"]),
        pc_raster("fs_pc_dual_stock", "raster_pc_dual_d32_stock.frag", &[DUAL, D32, STOCK_LOD]),
        pc_raster("fs_pc_dual_color_only", "raster_pc_dual_color.frag", &[DUAL]),
        pc_raster("fs_pc_dual_color_only_stock", "raster_pc_dual_color_stock.frag", &[DUAL, STOCK_LOD]),
        raster("fs_color_band", "raster_color_band.frag", RASTER_MATERIAL, &["AT1_CAPTURED_BAND_ONLY=true"]),
    ]),
    ("RasterScreenPair", &[
        shader("fs_screen_pair", "raster_screen_pair.frag", RASTER_SCREEN_PAIR),
        shader("fs_screen_pair_surface", "raster_screen_pair_surface.frag", RASTER_SCREEN_PAIR)
            .from_source("raster_screen_pair.frag", &[SURFACE_LOD]),
        shader("fs_screen_pair_surface_point", "raster_screen_pair_surface_point.frag", RASTER_SCREEN_PAIR)
            .from_source("raster_screen_pair.frag", &[SURFACE_LOD, FIXED_POINT]),
        shader("fs_screen_pair_d32", "raster_screen_pair_d32.frag", RASTER_SCREEN_PAIR)
            .from_source("raster_screen_pair.frag", &[D32]),
        shader("fs_screen_pair_stock", "raster_screen_pair_stock.frag", RASTER_SCREEN_PAIR)
            .from_source("raster_screen_pair.frag", STOCK),
        shader("fs_screen_pair_d32_stock", "raster_screen_pair_d32_stock.frag", RASTER_SCREEN_PAIR)
            .from_source("raster_screen_pair.frag", &[D32, STOCK_LOD]),
    ]),
    ("RasterScreenLocal", &[
        shader("fs_screen_local", "raster_screen_local.frag", RASTER_SCREEN_INPUT),
        shader("fs_screen_local_band", "raster_screen_local_band.frag", RASTER_SCREEN_INPUT)
            .from_source("raster_screen_local.frag", &["AT1_CAPTURED_BAND_ONLY=true"]),
        shader("fs_screen_local_stock", "raster_screen_local_stock.frag", RASTER_SCREEN_INPUT)
            .from_source("raster_screen_local.frag", STOCK),
    ]),
    ("FieldSignedColor", &[
        shader("fs_field_signed_color", "field_signed_color.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (0, 5, "SAMPLER"), (0, 8, "SAMPLED_IMAGE"),
            (2, 6, "INPUT_ATTACHMENT"),
        ]),
    ]),
    ("RasterCoveredField", &[
        shader("fs_covered_field", "raster_covered_field.frag", RASTER_FIELD_INPUT),
        shader("fs_covered_unlit_repeat", "raster_covered_unlit_repeat.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
            (2, 6, "INPUT_ATTACHMENT"),
        ])
            .from_source("raster_covered_field.frag", &["AT1_COVERED_REPEAT"]),
        shader("fs_covered_unlit_stock", "raster_covered_unlit_stock.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
            (2, 6, "INPUT_ATTACHMENT"),
        ])
            .from_source("raster_covered_field.frag", &["AT1_STOCK_LEVEL_ZERO=true", "AT1_STOCK_MODEL_TRIANGLES", "AT1_STOCK_MODEL_COVERAGE"]),
        shader("fs_covered_billboard", "raster_covered_billboard.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (2, 6, "INPUT_ATTACHMENT"),
        ])
            .from_source("raster_covered_field.frag", &["AT1_STOCK_LEVEL_ZERO=true", "AT1_COVERED_BILLBOARD"]),
        shader("fs_covered_field_stock", "raster_covered_field_stock.frag", RASTER_FIELD_INPUT)
            .from_source("raster_covered_field.frag", STOCK),
    ]),
    ("RasterMapOrdered", &[
        shader("fs_ct24_ordered", "ct24_ordered.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (0, 5, "SAMPLER"), (1, 6, "STORAGE_IMAGE"),
        ]),
        shader("fs_field_ordered", "raster_field_ordered.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (0, 5, "SAMPLER"), (0, 6, "SAMPLED_IMAGE"), (2, 9, "STORAGE_IMAGE"),
            (2, 10, "STORAGE_IMAGE"), (2, 11, "SAMPLED_IMAGE"),
        ]),
        shader("fs_map_coverage", "raster_map_coverage.frag", RASTER_MAP_COVERAGE),
        shader("fs_map_coverage_repeat", "raster_map_coverage_repeat.frag", RASTER_MAP_COVERAGE)
            .from_source("raster_map_coverage.frag", &["AT1_COVERED_REPEAT"]),
        shader("fs_map_ordered", "raster_map_ordered.frag", RASTER_MAP_ORDERED),
        shader("fs_map_ordered_stock", "raster_map_ordered_stock.frag", RASTER_MAP_ORDERED).from_source("raster_map_ordered.frag", STOCK),
        shader("fs_map_ordered_repeat_over", "raster_map_ordered_repeat_over.frag", RASTER_MAP_ORDERED).from_source("raster_map_ordered.frag", &["AT1_MAP_REPEAT_OVER"]),
        shader("fs_map_ordered_read_only", "raster_map_ordered_read_only.frag", RASTER_MAP_ORDERED).from_source("raster_map_ordered.frag", &[STOCK_LOD, "AT1_MAP_READ_ONLY_DEPTH"]),
    ]),
    ("RasterMapLocal", &[
        shader("fs_pc_repeat_paired", "raster_pc_repeat_paired.frag", RASTER_PAIRED_INPUT),
        shader("fs_map_local", "raster_map_local.frag", RASTER_PAIRED_INPUT),
        shader("fs_map_local_stock", "raster_map_local_stock.frag", RASTER_PAIRED_INPUT)
            .from_source("raster_map_local.frag", STOCK),
        shader("fs_map_local_repeat_over", "raster_map_local_repeat_over.frag", RASTER_PAIRED_INPUT),
    ]),
    ("EffectProjection", &[
        shader("vs_effect_camera", "effect_camera.vert", &[(0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER")]),
    ]),
    ("RasterUtility", &[
        shader("fs_field_capture", "field_capture.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (0, 5, "SAMPLER"), (0, 6, "SAMPLED_IMAGE"), (1, 0, "STORAGE_BUFFER"),
            (1, 1, "STORAGE_BUFFER"), (2, 11, "SAMPLED_IMAGE"),
        ]),
        shader("fs_world_feedback_capture", "raster_world_feedback_capture.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 5, "SAMPLER"),
            (0, 8, "SAMPLED_IMAGE"), (2, 0, "STORAGE_BUFFER"), (2, 1, "STORAGE_BUFFER"),
        ]),
        shader("fs_world_feedback_capture_stock", "raster_world_feedback_capture_stock.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 4, "SAMPLED_IMAGE"), (0, 8, "SAMPLED_IMAGE"),
            (2, 0, "STORAGE_BUFFER"), (2, 1, "STORAGE_BUFFER"),
        ]).from_source("raster_world_feedback_capture.frag", STOCK),
        shader("vs_world", "world.vert", WORLD_DIRECT),
        shader("vs_world_model", "world_model.vert", WORLD_DIRECT)
            .from_source("world.vert", &["MODEL_VERTEX=true"]),
        shader("vs_world_unlit_model", "world_unlit_model.vert", WORLD_DIRECT)
            .from_source("world.vert", &["AT1_UNLIT_TRIANGLE_ENTRY", "MODEL_VERTEX=true", "UNLIT_MODEL=true"]),
        shader("vs_world_map_model", "world_map_model.vert", WORLD_MAP)
            .from_source("world.vert", &["AT1_MODEL_TRIANGLES=true", "MODEL_VERTEX=true"]),
        shader("vs_world_map_interlock", "world_map_interlock.vert", WORLD_MAP)
            .from_source("world.vert", &["AT1_MODEL_TRIANGLES=true", "MODEL_VERTEX=true", "AT1_INTERLOCK_DEPTH"]),
        shader("vs_world_unlit_interlock", "world_unlit_interlock.vert", WORLD_DIRECT)
            .from_source("world.vert", &["AT1_UNLIT_TRIANGLE_ENTRY", "MODEL_VERTEX=true", "UNLIT_MODEL=true", "AT1_INTERLOCK_DEPTH"]),
        shader("vs_world_feedback_capture", "world_feedback_capture.vert", WORLD_MAP),
        shader("vs_world_field", "world_field.vert", WORLD_DIRECT)
            .from_source("world.vert", &["FIELD_VERTEX=true"]),
        shader("vs_world_field_interlock", "world_field_interlock.vert", WORLD_DIRECT)
            .from_source("world.vert", &["FIELD_VERTEX=true", "AT1_INTERLOCK_DEPTH"]),
        shader("vs_world_particle", "world_particle.vert", WORLD_DIRECT)
            .from_source("world.vert", &["PARTICLE_VERTEX=true"]),
        shader("vs_world_indirect", "world_indirect.vert", WORLD_INDIRECT),
        shader("vs_world_indirect_model", "world_indirect_model.vert", WORLD_INDIRECT)
            .from_source("world_indirect.vert", &["MODEL_VERTEX=true"]),
        shader("vs_paired_world", "paired_world.vert", &[
            (0, 1, "STORAGE_BUFFER"),
            (0, 2, "UNIFORM_BUFFER"), (0, 9, "UNIFORM_BUFFER"), (0, 10, "STORAGE_BUFFER"),
        ]),
        shader("vs_world_indirect_unlit_model", "world_indirect_unlit_model.vert", WORLD_INDIRECT)
            .from_source("world_indirect.vert", &["AT1_UNLIT_TRIANGLE_ENTRY", "MODEL_VERTEX=true", "UNLIT_MODEL=true"]),
        shader("vs_world_indirect_field", "world_indirect_field.vert", WORLD_INDIRECT)
            .from_source("world_indirect.vert", &["FIELD_VERTEX=true"]),
        shader("vs_world_indirect_field_surface", "world_indirect_field_surface.vert", WORLD_INDIRECT)
            .from_source("world_indirect.vert", &["FIELD_VERTEX=true", "AT1_SIMPLE_FIELD_SURFACE=true"]),
        shader("vs_world_indirect_field_panorama", "world_indirect_field_panorama.vert", &[
            (0, 0, "STORAGE_BUFFER"), (0, 1, "STORAGE_BUFFER"),
            (1, 3, "STORAGE_BUFFER"), (1, 4, "STORAGE_BUFFER"),
        ]).from_source("world_indirect.vert", &["FIELD_VERTEX=true", "AT1_FIELD_PANORAMA_ONLY"]),
        shader("vs_world_indirect_field_floor", "world_indirect_field_floor.vert", &[
            (0, 0, "STORAGE_BUFFER"), (0, 11, "STORAGE_BUFFER"),
            (1, 3, "STORAGE_BUFFER"), (1, 4, "STORAGE_BUFFER"), (1, 5, "STORAGE_BUFFER"),
        ])
            .from_source("world_indirect.vert", &["FIELD_VERTEX=true", "AT1_FIELD_FLOOR_ONLY"]),
        shader("vs_world_indirect_particle", "world_indirect_particle.vert", WORLD_INDIRECT)
            .from_source("world_indirect.vert", &["PARTICLE_VERTEX=true"]),
        shader("vs_covered_field", "world_covered_field.vert", WORLD_DIRECT)
            .from_source("world.vert", &["AT1_COVERED_FIELD", "FIELD_VERTEX=true", "QMAP_BILLBOARD=true"]),
        shader("resolve_world_uv", "world_uv.comp", &[
            (0, 1, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 9, "UNIFORM_BUFFER"),
            (0, 10, "STORAGE_BUFFER"), (0, 11, "STORAGE_BUFFER"), (1, 0, "STORAGE_BUFFER"),
            (1, 1, "UNIFORM_BUFFER"),
        ]),
        shader("generate_world_indirect", "world_indirect.comp", &[
            (0, 12, "STORAGE_BUFFER"), (1, 3, "STORAGE_BUFFER"), (1, 4, "STORAGE_BUFFER"),
            (1, 5, "STORAGE_BUFFER"),
        ]),
        shader("vs", "screen.vert", SCREEN_TRANSFORM),
        shader("vs_field_interlock", "screen_field_interlock.vert", &[(0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER")])
            .from_source("screen.vert", &["AT1_INTERLOCK_DEPTH"]),
        shader("vs_depth", "screen_depth.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_DEPTH"]),
        shader("vs_translated", "screen_translated.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_TRANSLATED"]),
        shader("vs_depth_translated", "screen_depth_translated.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_DEPTH", "AT1_SCREEN_TRANSLATED"]),
        shader("vs_morphed", "screen_morphed.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_MORPHED"]),
        shader("vs_depth_morphed", "screen_depth_morphed.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_DEPTH", "AT1_SCREEN_MORPHED"]),
        shader("vs_perspective", "screen_perspective.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_PERSPECTIVE"]),
        shader("vs_depth_perspective", "screen_depth_perspective.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_DEPTH", "AT1_SCREEN_PERSPECTIVE"]),
        shader("vs_field", "screen_field.vert", SCREEN_TRANSFORM)
            .from_source("screen.vert", &["AT1_SCREEN_FIELD"]),
        shader("vs_ct24_sprite", "ct24_sprite.vert", SCREEN_TRANSFORM),
        shader("fs_ct24_pair", "ct24_pair.frag", &[
            (0, 0, "STORAGE_BUFFER"), (0, 2, "UNIFORM_BUFFER"), (0, 4, "SAMPLED_IMAGE"),
            (0, 7, "SAMPLED_IMAGE"),
        ]),
        shader("fs_ct24_sprite", "ct24_sprite.frag", CT24_SPRITE),
        shader("fs_ct24_depth_sprite", "ct24_depth_sprite.frag", CT24_SPRITE)
            .from_source("ct24_sprite.frag", &["AT1_CT24_DEPTH"]),
        shader("fs_surface_rgb", "ct24_surface_rgb.frag", &[(0, 0, "STORAGE_BUFFER"), (0, 6, "SAMPLED_IMAGE")]),
        shader("vs_solid_screen", "solid_screen.vert", SOLID_SCREEN_TRANSFORM),
        shader("vs_ct24_fork", "solid_fork.vert", SOLID_SCREEN_TRANSFORM),
        shader("fs_solid_screen", "solid_screen.frag", &[]),
        shader("fs_solid_screen_color", "solid_color.frag", &[]),
        shader("fs_ct24_fork", "solid_fork.frag", &[(0, 7, "SAMPLED_IMAGE")]),
        shader("vs_field_write", "field_fullscreen.vert", &[]),
        shader("fs_field_fold", "field_fold.frag", &[
            (0, 9, "STORAGE_IMAGE"), (0, 10, "STORAGE_IMAGE"), (1, 0, "STORAGE_BUFFER"),
            (1, 1, "STORAGE_BUFFER"),
        ]),
    ]),
    ("Canvas", &[
        shader("pc_scene_canvas", "canvas.comp", &[
            (0, 2, "UNIFORM_BUFFER"), (0, 3, "STORAGE_BUFFER"), (0, 6, "STORAGE_BUFFER"),
            (1, 0, "STORAGE_IMAGE"),
        ]),
        shader("pc_scene_canvas_capture", "canvas_capture.comp", &[
            (0, 2, "UNIFORM_BUFFER"), (0, 3, "STORAGE_BUFFER"), (0, 6, "STORAGE_BUFFER"),
            (2, 0, "STORAGE_IMAGE"),
        ]),
        shader("pc_scene_canvas_replay", "canvas_replay.comp", &[
            (0, 7, "STORAGE_IMAGE"), (0, 8, "SAMPLED_IMAGE"), (0, 10, "UNIFORM_BUFFER"),
        ]),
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
fn reflect_shader(words: &[u32], entry: &Entry) -> ShaderInterface {
    #[derive(Clone, Copy)]
    enum Type {
        Sampler,
        Image { dim: u32, sampled: u32 },
        Struct,
        Pointer { storage: u32, pointee: u32 },
    }

    assert!(words.len() >= 5 && words[0] == 0x07230203, "invalid SPIR-V header");
    let (mut sets, mut bindings, mut types, mut variables) =
        (BTreeMap::new(), BTreeMap::new(), BTreeMap::new(), BTreeMap::new());
    let (mut block, mut buffer_block) = (BTreeSet::new(), BTreeSet::new());
    let mut entry_points = 0;
    let mut modes = BTreeSet::new();
    let (mut begin_interlock, mut end_interlock, mut terminates) = (0, 0, false);
    let execution_model = entry.stage() as u32;
    let mut i = 5;
    while i < words.len() {
        let count = (words[i] >> 16) as usize;
        assert!(count > 0 && i + count <= words.len(), "malformed SPIR-V instruction");
        let inst = &words[i..i+count];
        // Inspect only the interface of the validated, optimized module.
        match words[i] & 0xffff {
            15 => { // OpEntryPoint
                entry_points += 1;
                assert!(count >= 5 && inst[1] == execution_model
                    && inst[3] == u32::from_le_bytes(*b"main") && inst[4] == 0,
                    "entry-point ABI mismatch: {}", entry.file);
            }
            16 => { modes.insert(inst[2]); } // OpExecutionMode
            25 => { types.insert(inst[1], Type::Image { dim: inst[3], sampled: inst[7] }); }
            26 => { types.insert(inst[1], Type::Sampler); }
            30 => { types.insert(inst[1], Type::Struct); }
            32 => { types.insert(inst[1], Type::Pointer { storage: inst[2], pointee: inst[3] }); }
            59 => { variables.insert(inst[2], (inst[1], inst[3])); }
            71 => match inst[2] { // OpDecorate
                2 => { block.insert(inst[1]); }
                3 => { buffer_block.insert(inst[1]); }
                33 => { bindings.insert(inst[1], inst[3]); }
                34 => { sets.insert(inst[1], inst[3]); }
                _ => {}
            },
            5364 => { begin_interlock += 1; }
            5365 => { end_interlock += 1; }
            252 | 4416 | 5380 => { terminates = true; } // Kill / TerminateInvocation / DemoteToHelper
            _ => {}
        }
        i += count;
    }
    assert_eq!(entry_points, 1, "expected exactly one entry point: {}", entry.file);
    if matches!(entry.source, "raster_map_ordered.frag" | "raster_field_ordered.frag" | "ct24_ordered.frag") {
        // Keep this compiler contract independent of inlining/DCE choices.
        // No late depth export or invocation termination may reintroduce the
        // historical mixed storage-interlock/depth-export program shape.
        assert!(modes.contains(&9) && modes.contains(&5366) && !modes.contains(&12)
            && begin_interlock == 1 && end_interlock == 1 && !terminates,
            "ordered shader must use early tests, one pixel interlock and no kill/depth export: {}", entry.file);
    }
    assert_eq!(sets.len(), bindings.len(), "incomplete descriptor decorations: {}", entry.file);
    let mut actual = BTreeMap::new();
    for (id, binding) in bindings {
        let set = *sets.get(&id).expect("descriptor set decoration");
        let &(pointer, storage) = variables.get(&id).expect("descriptor variable");
        let &Type::Pointer { storage: pointer_storage, pointee } =
            types.get(&pointer).expect("descriptor pointer type")
            else { panic!("descriptor is not a pointer: {}", entry.file); };
        assert_eq!(pointer_storage, storage, "descriptor storage class mismatch");
        let kind = match (storage, types.get(&pointee)) {
            (0, Some(Type::Sampler)) => "SAMPLER",
            (0, Some(Type::Image { dim: 6, .. })) => "INPUT_ATTACHMENT",
            (0, Some(Type::Image { sampled: 1, .. })) => "SAMPLED_IMAGE",
            (0, Some(Type::Image { sampled: 2, .. })) => "STORAGE_IMAGE",
            (2, Some(Type::Struct)) if buffer_block.contains(&pointee) => "STORAGE_BUFFER",
            (2, Some(Type::Struct)) if block.contains(&pointee) => "UNIFORM_BUFFER",
            (12, Some(Type::Struct)) if block.contains(&pointee) => "STORAGE_BUFFER",
            _ => panic!("unsupported descriptor {set}:{binding} in {}", entry.file),
        };
        assert!(actual.insert((set, binding), kind).is_none(),
            "duplicate descriptor {set}:{binding}: {}", entry.file);
    }
    actual
}

fn verify_shader_bindings(actual: &ShaderInterface, entry: &Entry) {
    let expected: ShaderInterface = entry.bindings.iter()
        .map(|&(set, binding, kind)| ((set, binding), kind)).collect();
    assert_eq!(expected.len(), entry.bindings.len(), "duplicate registry descriptor");
    // Specialized programs can erase unused bindings. Keep the required host ABI
    // slots and reject every new slot or type, including for aliases of a binary.
    let required: &[DescriptorSlot] = if entry.stage() == Stage::Vertex
        && (entry.name.starts_with("vs_world") || entry.name == "vs_covered_field")
    {
        if entry.name == "vs_world_indirect_field_floor" {
            &[(0, 0), (0, 11), (1, 3), (1, 4), (1, 5)]
        } else if entry.name == "vs_world_indirect_field_panorama" {
            &[(0, 0), (0, 1), (1, 3), (1, 4)]
        } else if entry.name == "vs_world_indirect_unlit_model" {
            &[(0, 0), (0, 1), (0, 9), (1, 3), (1, 4)]
        } else if matches!(entry.name, "vs_world_unlit_model" | "vs_world_feedback_capture" | "vs_world_map_model"
            | "vs_world_map_interlock" | "vs_world_unlit_interlock") {
            &[(0, 0), (0, 1), (0, 2), (0, 9)]
        } else if entry.name.starts_with("vs_world_indirect") {
            &[(0, 0), (0, 1), (1, 3), (1, 4), (1, 5)]
        } else {
            &[(0, 0), (0, 1), (0, 2), (1, 2)]
        }
    } else if entry.file.starts_with("raster_") && entry.stage() == Stage::Fragment && expected.contains_key(&(0, 0)) {
        for (&slot, kind) in expected.iter().filter(|(slot, _)| slot.0 != 0) {
            assert_eq!(actual.get(&slot), Some(kind), "missing raster feedback binding {slot:?}: {}", entry.file);
        }
        &[(0, 0)]
    } else if entry.name == "fs_field_capture" {
        &[(0, 0), (1, 0), (1, 1), (2, 11)]
    } else {
        assert_eq!(*actual, expected, "descriptor metadata mismatch: {}", entry.file);
        return;
    };
    assert!(actual.iter().all(|(slot, kind)| expected.get(slot) == Some(kind)),
        "descriptor outside host ABI: {}: {actual:?}", entry.file);
    for slot in required {
        assert!(actual.contains_key(slot), "missing required descriptor {slot:?}: {}", entry.file);
    }
}

// Every job writes one distinct binary and validates it before returning. Only
// the serial registry owner assigns IDs, reflects the ABI, and publishes output.
// A worker may run only while holding an additional Cargo jobserver token;
// our caller's implicit slot always makes progress, including under cargo -j1.
fn compile_shaders(profiles: &[Entry], shaders: &std::path::Path, out: &std::path::Path,
                   glslang: &std::path::Path, validator: &std::path::Path,
                   jobs: Option<&jobserver::Client>) {
    use std::sync::atomic::{AtomicUsize, Ordering};
    let next = AtomicUsize::new(0);
    let compile_one = || {
        let id = next.fetch_add(1, Ordering::Relaxed);
        let Some(entry) = profiles.get(id) else { return false; };
        let spv = out.join(format!("shader_{id}.spv"));
        // Vulkan 1.3 devices accept SPIR-V 1.3, independently of the SDK version.
        run_shader_tool(std::process::Command::new(glslang)
            .args(["-V", "--target-env", "vulkan1.1", "-Os"])
            .args(entry.defines.iter().map(|name| format!("-D{name}")))
            .arg("-o").arg(&spv).arg(shaders.join(entry.source)));
        run_shader_tool(std::process::Command::new(validator)
            .args(["--target-env", "vulkan1.3"]).arg(&spv));
        true
    };
    let compile_one = &compile_one;
    std::thread::scope(|scope| {
        // Acquire opportunistically, never wait on other Cargo targets and never
        // reserve slots for queued work once the input has been drained.
        let mut workers = 0;
        loop {
            while workers + next.load(Ordering::Relaxed) + 1 < profiles.len() {
                let Some(Ok(Some(token))) = jobs.map(|server| server.try_acquire()) else { break; };
                scope.spawn(move || {
                    let _token = token;
                    while compile_one() {}
                });
                workers += 1;
            }
            if !compile_one() { break; }
        }
    });
}

// Cargo reuses OUT_DIR when a profile disappears. Only retire files named by
// this generator, after the new registry and all its binaries are complete.
fn retire_unused_shaders(out: &std::path::Path, count: usize, extension: &str) -> std::io::Result<()> {
    for entry in std::fs::read_dir(out)? {
        let entry = entry?;
        let name = entry.file_name();
        let Some((stem, ext)) = name.to_str().and_then(|n| n.rsplit_once('.')) else { continue };
        if !matches!(ext, "spv" | "be") { continue; }
        let Some(id) = stem.strip_prefix("shader_").and_then(|s| s.parse::<usize>().ok()) else { continue };
        if (id >= count || ext != extension) && stem == format!("shader_{id}") && entry.file_type()?.is_file() {
            std::fs::remove_file(entry.path())?;
        }
    }
    Ok(())
}

fn build_shader_programs(root: &std::path::Path, jobs: Option<&jobserver::Client>) {
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let shaders = root.join("shaders");
    println!("cargo:rerun-if-changed={}", shaders.display());
    let glslang = shader_tool("glslangValidator", "AT1_GLSLANG");
    let validator = shader_tool("spirv-val", "AT1_SPIRV_VAL");
    let target_endian = std::env::var("CARGO_CFG_TARGET_ENDIAN").expect("target byte order");
    let fixtures = if std::env::var_os("CARGO_FEATURE_SHADER_FIXTURES").is_some() { FIXTURE_PROGRAMS } else { &[] };
    let programs = PROGRAMS.iter().chain(fixtures.iter());
    let mut profiles = Vec::new();
    let mut ids = BTreeMap::new();
    for &entry in programs.clone().flat_map(|&(_, entries)| entries) {
        let id = *ids.entry(entry.key()).or_insert_with(|| {
            let id = profiles.len();
            profiles.push(entry);
            id
        });
        assert_eq!(profiles[id].bindings, entry.bindings, "shared descriptor mismatch: {}", entry.file);
    }
    compile_shaders(&profiles, &shaders, &out, &glslang, &validator, jobs);
    let mut generated = String::new();
    let interfaces: Vec<_> = profiles.iter().enumerate().map(|(id, entry)| {
        let mut file = format!("shader_{id}.spv");
        let bytes = std::fs::read(out.join(&file)).expect("read compiled shader");
        assert_eq!(bytes.len() % 4, 0, "SPIR-V word alignment");
        let words: Vec<_> = bytes.chunks_exact(4).map(|w| u32::from_le_bytes(w.try_into().unwrap())).collect();
        let bindings = reflect_shader(&words, entry);
        // Vulkan consumes target-native words. Keep the validated artifact on little-endian targets.
        match target_endian.as_str() {
            "little" => (),
            "big" => {
                file = format!("shader_{id}.be");
                let bytes: Vec<_> = words.iter().flat_map(|word| word.to_be_bytes()).collect();
                std::fs::write(out.join(&file), bytes).expect("write target-endian SPIR-V");
            }
            _ => panic!("unsupported target byte order {target_endian}"),
        }
        writeln!(generated,
            "static SHADER_{id}: &[u32] = {{ static CODE: SpirvBytes<{}> = SpirvBytes(*include_bytes!(concat!(env!(\"OUT_DIR\"), \"/{file}\"))); CODE.words() }};",
            bytes.len()).unwrap();
        bindings
    }).collect();
    let mut arms = String::new();
    for &(program, entries) in programs {
        writeln!(generated, "static PROGRAM_{program}: &[PreparedEntry] = &[").unwrap();
        for entry in entries {
            let id = ids[&entry.key()];
            let bindings = &interfaces[id];
            verify_shader_bindings(bindings, entry);
            write!(generated, "PreparedEntry {{ name: {:?}, file: {:?}, stage: ShaderStage::{:?}, bindings: &[",
                entry.name, entry.file, entry.stage()).unwrap();
            for (&(set, binding), kind) in bindings {
                write!(generated, "({set},{binding},vk::DescriptorType::{kind}),").unwrap();
            }
            writeln!(generated, "], words: SHADER_{id} }},").unwrap();
        }
        writeln!(generated, "];").unwrap();
        writeln!(arms, "At1VkShaderProgram_{program} => Some(PROGRAM_{program}),").unwrap();
    }
    writeln!(generated, "fn prepared_program(program: At1VkShaderProgram) -> Option<&'static [PreparedEntry]> {{ match program {{ {arms} _ => None }} }}").unwrap();
    std::fs::write(out.join("shader_programs.rs"), generated).expect("write native shader registry");
    retire_unused_shaders(&out, profiles.len(), if target_endian == "big" { "be" } else { "spv" })
        .expect("remove obsolete shader binaries");
}
