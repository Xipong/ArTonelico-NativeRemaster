# AT's build driver records the source binding and prepares the Vulkan archive.
set(AT1_VULKAN_SOURCE_DIR "${PS2_RUNTIME_ROOT}/engine/vulkan")
set(AT1_VULKAN_INCLUDE_DIR "${AT1_VULKAN_SOURCE_DIR}/include")
if(NOT AT1_VULKAN_LIBRARY)
    find_program(AT1_CARGO cargo REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(_vulkan_project "${AT1_NATIVE_SOURCE_DIR}/.." ABSOLUTE)
    set(_vulkan_builder "${_vulkan_project}/tools/build_vulkan.py")
    set(AT1_VULKAN_TARGET_DIR "${CMAKE_BINARY_DIR}/vulkan-target" CACHE PATH "Persistent Cargo build directory")
    set(_vulkan_target_args)
    if(WIN32)
        set(_vulkan_target x86_64-pc-windows-gnu)
        set(_vulkan_target_args --target ${_vulkan_target} --linker "${CMAKE_CXX_COMPILER}")
    endif()
    # The shared Cargo target is mutable. Link only this build's published copy.
    set(_vulkan_archive "${CMAKE_BINARY_DIR}/libat1_vulkan.a")
    file(GLOB_RECURSE _vulkan_sources CONFIGURE_DEPENDS "${AT1_VULKAN_SOURCE_DIR}/src/*.rs" "${AT1_VULKAN_SOURCE_DIR}/shaders/*")
    add_custom_command(OUTPUT "${_vulkan_archive}"
        COMMAND ${Python3_EXECUTABLE} "${_vulkan_builder}" --project "${_vulkan_project}"
            --cargo "${AT1_CARGO}" --target-dir "${AT1_VULKAN_TARGET_DIR}" ${_vulkan_target_args}
            --copy-to "${_vulkan_archive}"
        DEPENDS "${PS2_RUNTIME_ROOT}/tools/tkte_vulkan.py" "${_vulkan_project}/tools/native_sources.py"
            "${_vulkan_project}/tools/build_workspace.py" ${_vulkan_sources} "${AT1_VULKAN_SOURCE_DIR}/Cargo.toml"
            "${AT1_VULKAN_SOURCE_DIR}/Cargo.lock" "${AT1_VULKAN_SOURCE_DIR}/build.rs" "${_vulkan_builder}"
            "${AT1_VULKAN_INCLUDE_DIR}/at1/vulkan.h"
        USES_TERMINAL VERBATIM)
    add_custom_target(at1_vulkan_build DEPENDS "${_vulkan_archive}")
    set(AT1_VULKAN_LIBRARY "${_vulkan_archive}")
endif()
