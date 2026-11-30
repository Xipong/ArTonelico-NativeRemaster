fn main() {
    let root = std::path::PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let include = root.join("../../third_party/webgpu-headers/include");
    let header = include.join("webgpu/wgpu.h");
    println!("cargo:rerun-if-changed={}", header.display());
    println!(
        "cargo:rerun-if-changed={}",
        include.join("webgpu/webgpu.h").display()
    );
    // These are declaration-only C ABI types. No wgpu-native or wgpu-core code
    // is built or linked; the exported subset is implemented in this crate.
    bindgen::Builder::default()
        .header(header.to_string_lossy())
        .allowlist_type("WGPU.*")
        .allowlist_var("WGPU.*")
        .blocklist_function(".*")
        .prepend_enum_name(false)
        .layout_tests(false)
        .derive_default(true)
        .generate_comments(false)
        .generate()
        .expect("WebGPU declaration bindings")
        .write_to_file(
            std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("ffi.rs"),
        )
        .expect("write bindings");
}
