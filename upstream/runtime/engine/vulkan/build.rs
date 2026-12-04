fn main() {
    let root = std::path::PathBuf::from(std::env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let header = root.join("include/at1/vulkan.h");
    println!("cargo:rerun-if-changed={}", header.display());
    for name in ["LIBCLANG_PATH", "CLANG_PATH", "LLVM_CONFIG_PATH"] {
        println!("cargo:rerun-if-env-changed={name}");
    }
    bindgen::Builder::default()
        .parse_callbacks(Box::new(bindgen::CargoCallbacks::new()))
        .header(header.to_string_lossy())
        .allowlist_type("At1(Hal|Vk).*")
        .allowlist_var("(At1Hal|At1Vk|AT1_HAL_).*")
        .blocklist_function(".*")
        .prepend_enum_name(false)
        .layout_tests(false)
        .derive_default(true)
        .generate_comments(false)
        .generate()
        .expect("HAL declarations")
        .write_to_file(
            std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("ffi.rs"),
        )
        .expect("write bindings");
}
