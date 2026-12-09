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
    stage: &'static str,
    file: &'static str,
    bindings: &'static [(u32, u32, &'static str)],
}

include!("shader_fixtures.rs");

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
    ("SurfaceRgb", &[
        Entry { name: "vertex", stage: "Vertex", file: "surface_rgb.vert",
            bindings: &[(0, 2, "STORAGE_BUFFER")] },
        Entry { name: "fragment", stage: "Fragment", file: "surface_rgb.frag",
            bindings: &[(0, 1, "SAMPLED_IMAGE"), (0, 2, "STORAGE_BUFFER")] },
        Entry { name: "words", stage: "Fragment", file: "surface_rgb_words.frag",
            bindings: &[(0, 1, "STORAGE_BUFFER"), (0, 2, "STORAGE_BUFFER")] },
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
    ("MaterialColorLocal", &[
        Entry { name: "fs_coverage_source_over_rgb", stage: "Fragment", file: "material_coverage_local.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER"), (1,0,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_nonzero_source_over_rgb", stage: "Fragment", file: "material_nonzero_local.frag",
            bindings: &[(0,0,"SAMPLED_IMAGE"), (0,1,"SAMPLER"), (1,0,"INPUT_ATTACHMENT")] },
    ]),
    ("Ct24Local", &[
        Entry { name: "fs_ct24_local", stage: "Fragment", file: "ct24_local.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (1,6,"INPUT_ATTACHMENT")] },
    ]),
    ("RasterMaterial", &[
        Entry { name: "fs", stage: "Fragment", file: "raster_rgba_depth.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_stock", stage: "Fragment", file: "raster_rgba_depth_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color", stage: "Fragment", file: "raster_color.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_stock", stage: "Fragment", file: "raster_color_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_depth", stage: "Fragment", file: "raster_color_d32.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_depth_stock", stage: "Fragment", file: "raster_color_d32_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_depth", stage: "Fragment", file: "raster_rgba_d32.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_depth_stock", stage: "Fragment", file: "raster_rgba_d32_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_surface", stage: "Fragment", file: "raster_rgba_depth_surface.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_surface_point", stage: "Fragment", file: "raster_rgba_depth_surface_point.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_surface", stage: "Fragment", file: "raster_color_surface.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_surface_point", stage: "Fragment", file: "raster_color_surface_point.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_depth_surface", stage: "Fragment", file: "raster_color_d32_surface.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_depth_surface_point", stage: "Fragment", file: "raster_color_d32_surface_point.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_depth_surface", stage: "Fragment", file: "raster_rgba_d32_surface.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_depth_surface_point", stage: "Fragment", file: "raster_rgba_d32_surface_point.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_material", stage: "Fragment", file: "raster_pc_d32.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_material_stock", stage: "Fragment", file: "raster_pc_d32_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_color_only", stage: "Fragment", file: "raster_pc_color.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_color_only_stock", stage: "Fragment", file: "raster_pc_color_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_dual", stage: "Fragment", file: "raster_pc_dual_d32.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_repeat_modulate", stage: "Fragment", file: "raster_pc_repeat_modulate.frag", bindings: &[(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER")] },
        Entry { name: "fs_pc_repeat_attachment", stage: "Fragment", file: "raster_pc_repeat_attachment.frag", bindings: &[(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER")] },
        Entry { name: "fs_pc_unlit_dual_stock", stage: "Fragment", file: "raster_pc_unlit_dual_d32_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER")] },
        Entry { name: "fs_pc_dual_stock", stage: "Fragment", file: "raster_pc_dual_d32_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_dual_color_only", stage: "Fragment", file: "raster_pc_dual_color.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_pc_dual_color_only_stock", stage: "Fragment", file: "raster_pc_dual_color_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
        Entry { name: "fs_color_band", stage: "Fragment", file: "raster_color_band.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE")] },
    ]),
    ("RasterScreenLocal", &[
        Entry { name: "fs_screen_local", stage: "Fragment", file: "raster_screen_local.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE"),(1,6,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_screen_local_stock", stage: "Fragment", file: "raster_screen_local_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE"),(1,6,"INPUT_ATTACHMENT")] },
    ]),
    ("FieldSignedColor", &[
        Entry { name: "fs_field_signed_color", stage: "Fragment", file: "field_signed_color.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE"),(2,6,"INPUT_ATTACHMENT")] },
    ]),
    ("RasterCoveredField", &[
        Entry { name: "fs_covered_field", stage: "Fragment", file: "raster_covered_field.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE"),(2,6,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_covered_unlit_repeat", stage: "Fragment", file: "raster_covered_unlit_repeat.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(2,6,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_covered_unlit_stock", stage: "Fragment", file: "raster_covered_unlit_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(2,6,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_covered_field_stock", stage: "Fragment", file: "raster_covered_field_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(0,6,"SAMPLED_IMAGE"),(0,7,"SAMPLED_IMAGE"),(0,8,"SAMPLED_IMAGE"),(2,6,"INPUT_ATTACHMENT")] },
    ]),
    ("RasterMapOrdered", &[
        Entry { name: "fs_field_ordered", stage: "Fragment", file: "raster_field_ordered.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"),(0,2,"UNIFORM_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),
                        (0,6,"SAMPLED_IMAGE"),(2,9,"STORAGE_IMAGE"),(2,10,"STORAGE_IMAGE")] },
        Entry { name: "fs_map_ordered", stage: "Fragment", file: "raster_map_ordered.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(2,0,"STORAGE_IMAGE"),(2,1,"STORAGE_IMAGE")] },
    ]),
    ("RasterMapLocal", &[
        Entry { name: "fs_pc_repeat_paired", stage: "Fragment", file: "raster_pc_repeat_paired.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(2,0,"INPUT_ATTACHMENT"),(2,1,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_map_local", stage: "Fragment", file: "raster_map_local.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(0,5,"SAMPLER"),(2,0,"INPUT_ATTACHMENT"),(2,1,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_map_local_stock", stage: "Fragment", file: "raster_map_local_stock.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(2,0,"INPUT_ATTACHMENT"),(2,1,"INPUT_ATTACHMENT")] },
        Entry { name: "fs_map_local_repeat_over", stage: "Fragment", file: "raster_map_local_repeat_over.frag", bindings: &[(0,0,"STORAGE_BUFFER"),(0,4,"SAMPLED_IMAGE"),(2,0,"INPUT_ATTACHMENT"),(2,1,"INPUT_ATTACHMENT")] },
    ]),
    ("RasterUtility", &[
        Entry { name: "fs_field_capture", stage: "Fragment", file: "field_capture.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (0,6,"SAMPLED_IMAGE"), (1,0,"STORAGE_BUFFER"), (1,1,"STORAGE_BUFFER"), (2,11,"SAMPLED_IMAGE")] },
        Entry { name: "fs_world_feedback_capture", stage: "Fragment", file: "raster_world_feedback_capture.frag",
            bindings: &[(0,0,"STORAGE_BUFFER"),  (0,4,"SAMPLED_IMAGE"),
                        (0,5,"SAMPLER"), (2,0,"STORAGE_BUFFER"), (2,1,"STORAGE_BUFFER")] },
        Entry { name: "vs_world", stage: "Vertex", file: "world.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_world_model", stage: "Vertex", file: "world_model.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_world_unlit_model", stage: "Vertex", file: "world_unlit_model.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_world_map_model", stage: "Vertex", file: "world_map_model.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_feedback_capture", stage: "Vertex", file: "world_feedback_capture.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_field", stage: "Vertex", file: "world_field.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_world_particle", stage: "Vertex", file: "world_particle.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_world_indirect", stage: "Vertex", file: "world_indirect.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_indirect_model", stage: "Vertex", file: "world_indirect_model.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "vs_paired_world", stage: "Vertex", file: "paired_world.vert",
            bindings: &[(0,2,"UNIFORM_BUFFER"),(0,9,"UNIFORM_BUFFER"),(0,10,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_indirect_unlit_model", stage: "Vertex", file: "world_indirect_unlit_model.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_indirect_field", stage: "Vertex", file: "world_indirect_field.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "vs_world_indirect_particle", stage: "Vertex", file: "world_indirect_particle.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "vs_covered_field", stage: "Vertex", file: "world_covered_field.vert",
            bindings: &[(0,0,"STORAGE_BUFFER"), (0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,2,"UNIFORM_BUFFER")] },
        Entry { name: "resolve_world_uv", stage: "Compute", file: "world_uv.comp",
            bindings: &[(0,1,"STORAGE_BUFFER"), (0,2,"UNIFORM_BUFFER"), (0,9,"UNIFORM_BUFFER"),
                        (0,10,"STORAGE_BUFFER"), (0,11,"STORAGE_BUFFER"), (1,0,"STORAGE_BUFFER"), (1,1,"UNIFORM_BUFFER")] },
        Entry { name: "generate_world_indirect", stage: "Compute", file: "world_indirect.comp",
            bindings: &[(0,12,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER"), (1,4,"STORAGE_BUFFER"), (1,5,"STORAGE_BUFFER")] },
        Entry { name: "compact_world_indirect", stage: "Compute", file: "world_indirect_compact.comp",
            bindings: &[(0,12,"STORAGE_BUFFER"), (1,3,"STORAGE_BUFFER")] },
        Entry { name: "vs", stage: "Vertex", file: "screen.vert",
            bindings: &[(0,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_depth", stage: "Vertex", file: "screen_depth.vert",
            bindings: &[(0,2,"UNIFORM_BUFFER")] },
        Entry { name: "vs_field", stage: "Vertex", file: "screen_field.vert",
            bindings: &[(0,2,"UNIFORM_BUFFER")] },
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
    ]),
    ("Canvas", &[
        Entry { name: "pc_scene_canvas", stage: "Compute", file: "canvas.comp",
            bindings: &[(0,2,"UNIFORM_BUFFER"), (0,3,"STORAGE_BUFFER"), (0,6,"STORAGE_BUFFER"),
                        (1,0,"STORAGE_IMAGE"), (1,2,"STORAGE_BUFFER")] },
        Entry { name: "pc_scene_canvas_capture", stage: "Compute", file: "canvas_capture.comp",
            bindings: &[(0,2,"UNIFORM_BUFFER"), (0,3,"STORAGE_BUFFER"), (0,6,"STORAGE_BUFFER"),
                        (1,2,"STORAGE_BUFFER"),
                        (2,0,"STORAGE_IMAGE")] },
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
fn check_shader_bindings(words: &[u32], entry: &Entry) -> Vec<(u32,u32,&'static str)> {
    use std::collections::{BTreeMap, BTreeSet};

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
    let execution_model = match entry.stage {
        "Vertex" => 0,
        "Fragment" => 4,
        "Compute" => 5,
        _ => panic!("unsupported stage: {}", entry.stage),
    };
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
            _ => {}
        }
        i += count;
    }
    assert_eq!(entry_points, 1, "expected exactly one entry point: {}", entry.file);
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
    let expected: BTreeMap<_, _> = entry.bindings.iter()
        .map(|&(set, binding, kind)| ((set, binding), kind)).collect();
    assert_eq!(expected.len(), entry.bindings.len(), "duplicate registry descriptor");
    // The World vertex profiles share a host layout. Compile-time
    // specialization can erase model-only descriptors. Emit the real
    // optimized interface, but never admit a slot outside that layout.
    if entry.stage == "Vertex" && (entry.name.starts_with("vs_world") || entry.name == "vs_covered_field") {
        assert!(actual.iter().all(|(slot, kind)| expected.get(slot) == Some(kind)),
            "world vertex descriptor outside host ABI: {}: {:?}", entry.file, actual);
        for slot in [(0,0), (0,1)] {
            assert!(actual.contains_key(&slot), "missing required world vertex descriptor: {}: {:?}", entry.file, slot);
        }
        // Unlit HiP takes its sampled camera from the model uniform.
        let required = if entry.name == "vs_world_indirect_unlit_model" {
            &[(0,9), (1,3), (1,4)][..]
        } else if matches!(entry.name, "vs_world_unlit_model" | "vs_world_feedback_capture" | "vs_world_map_model") {
            &[(0,2), (0,9)][..]
        } else if entry.name.starts_with("vs_world_indirect") {
            &[(1,3), (1,4), (1,5)][..]
        } else { &[(0,2), (1,2)][..] };
        for slot in required {
            assert!(actual.contains_key(slot), "missing world pose descriptor: {}: {:?}", entry.file, slot);
        }
    } else if entry.file.starts_with("raster_") && entry.stage == "Fragment" && expected.contains_key(&(0,0)) {
        assert!(actual.iter().all(|(slot,kind)| expected.get(slot)==Some(kind)),
            "raster descriptor outside host ABI: {}: {:?}", entry.file,actual);
        assert!(actual.contains_key(&(0,0)), "missing raster setup descriptor: {}", entry.file);
        for (&slot,&kind) in &expected {
            if slot.0 != 0 {
                assert_eq!(actual.get(&slot),Some(&kind),"missing raster feedback binding: {}",entry.file);
            }
        }
    } else if entry.name == "fs_field_capture" {
        assert!(actual.iter().all(|(slot,kind)| expected.get(slot)==Some(kind)),
            "field capture descriptor outside host ABI: {:?}",actual);
        for slot in [(0,0), (1,0), (1,1), (2,11)] {
            assert!(actual.contains_key(&slot), "missing required field capture descriptor {:?}",slot);
        }
    } else {
        assert_eq!(actual, expected, "descriptor metadata mismatch: {}", entry.file);
    }
    actual.into_iter().map(|((set,binding),kind)| (set,binding,kind)).collect()
}

// Every job writes one distinct binary and validates it before returning. Only
// the serial registry owner assigns IDs, reflects the ABI, and publishes output.
// A worker may run only while holding an additional Cargo jobserver token;
// our caller's implicit slot always makes progress, including under cargo -j1.
fn compile_shaders(files: &[&str], shaders: &std::path::Path, out: &std::path::Path,
                   glslang: &std::path::Path, validator: &std::path::Path,
                   jobs: Option<&jobserver::Client>) {
    use std::sync::atomic::{AtomicUsize, Ordering};
    let next = AtomicUsize::new(0);
    let compile_one = || {
        let id = next.fetch_add(1, Ordering::Relaxed);
        let Some(file) = files.get(id) else { return false; };
        let spv = out.join(format!("shader_{id}.spv"));
        // Vulkan 1.3 devices accept SPIR-V 1.3, independently of the SDK version.
        run_shader_tool(std::process::Command::new(glslang)
            .args(["-V", "--target-env", "vulkan1.1", "-Os", "-o"])
            .arg(&spv).arg(shaders.join(file)));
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
            while workers + next.load(Ordering::Relaxed) + 1 < files.len() {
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

fn build_shader_programs(root: &std::path::Path, jobs: Option<&jobserver::Client>) {
    use std::fmt::Write;
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let shaders = root.join("shaders");
    println!("cargo:rerun-if-changed={}", shaders.display());
    let glslang = shader_tool("glslangValidator", "AT1_GLSLANG");
    let validator = shader_tool("spirv-val", "AT1_SPIRV_VAL");
    let mut generated = String::new();
    let mut arms = String::new();
    let mut binaries = std::collections::BTreeMap::new();
    let target_endian = std::env::var("CARGO_CFG_TARGET_ENDIAN").expect("target byte order");
    let fixtures = if std::env::var_os("CARGO_FEATURE_SHADER_FIXTURES").is_some() { FIXTURE_PROGRAMS } else { &[] };
    let mut files = Vec::new();
    let mut ids = std::collections::BTreeMap::new();
    for &(_, entries) in PROGRAMS.iter().chain(fixtures.iter()) {
        for entry in entries {
            ids.entry(entry.file).or_insert_with(|| {
                let id = files.len();
                files.push(entry.file);
                id
            });
        }
    }
    compile_shaders(&files, &shaders, &out, &glslang, &validator, jobs);
    for &(program, entries) in PROGRAMS.iter().chain(fixtures.iter()) {
        let mut metadata = String::new();
        for entry in entries {
            let (id, actual) = if let Some((id, previous, actual)) = binaries.get(entry.file) {
                let previous: &&Entry = previous;
                assert_eq!(previous.stage, entry.stage, "shared stage mismatch: {}", entry.file);
                assert_eq!(previous.bindings, entry.bindings, "shared descriptor mismatch: {}", entry.file);
                (*id, Vec::clone(actual))
            } else {
                let id = ids[entry.file];
                let spv = out.join(format!("shader_{id}.spv"));
                let bytes = std::fs::read(&spv).expect("read compiled shader");
                assert_eq!(bytes.len() % 4, 0, "SPIR-V word alignment");
                let words: Vec<u32> = bytes.chunks_exact(4)
                    .map(|w| u32::from_le_bytes(w.try_into().unwrap())).collect();
                let actual = check_shader_bindings(&words, entry);
                // Vulkan consumes host-endian words. Keep the validated glslang artifact
                // intact and embed its bytes directly on little-endian targets.
                let file = match target_endian.as_str() {
                    "little" => format!("shader_{id}.spv"),
                    "big" => {
                        let file = format!("shader_{id}.be");
                        let bytes: Vec<_> = words.iter().flat_map(|word| word.to_be_bytes()).collect();
                        std::fs::write(out.join(&file), bytes).expect("write target-endian SPIR-V");
                        file
                    }
                    _ => panic!("unsupported target byte order {target_endian}"),
                };
                writeln!(generated,
                    "static SHADER_{id}: &[u32] = {{ static CODE: SpirvBytes<{}> = SpirvBytes(*include_bytes!(concat!(env!(\"OUT_DIR\"), \"/{file}\"))); CODE.words() }};",
                    bytes.len()).unwrap();
                binaries.insert(entry.file, (id, entry, actual.clone()));
                (id, actual)
            };
            let bindings = actual.iter().map(|(set, binding, kind)|
                format!("({set},{binding},vk::DescriptorType::{kind})")).collect::<Vec<_>>().join(",");
            writeln!(metadata, "PreparedEntry {{ name: {:?}, file: {:?}, stage: ShaderStage::{}, bindings: &[{}], words: SHADER_{} }},",
                entry.name, entry.file, entry.stage, bindings, id).unwrap();
        }
        writeln!(generated, "static PROGRAM_{program}: &[PreparedEntry] = &[{metadata}];").unwrap();
        writeln!(arms, "At1VkShaderProgram_{program} => Some(PROGRAM_{program}),").unwrap();
    }
    writeln!(generated, "fn prepared_program(program: At1VkShaderProgram) -> Option<&'static [PreparedEntry]> {{ match program {{ {arms} _ => None }} }}").unwrap();
    std::fs::write(out.join("shader_programs.rs"), generated).expect("write native shader registry");
}
