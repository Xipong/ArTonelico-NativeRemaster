# The only graphics implementation is the project-owned direct HAL adapter.
# The declaration-only WebGPU C interface is shared with renderer fixtures.
set(AT1_HAL_SOURCE_DIR "${AT1_NATIVE_SOURCE_DIR}/hal" CACHE PATH "Direct HAL crate")
set(AT1_WEBGPU_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/webgpu-headers/include"
    CACHE PATH "Canonical graphics C declarations")
set(AT1_HAL_LIBRARY "" CACHE FILEPATH "Source-built at1_wgpu_hal static archive")
# Retained pre-migration CMake caches may still contain these obsolete entries.
# Remove them; they cannot select or link any graphics implementation.
unset(PS2_WGPU_DIR CACHE)
unset(PS2_WGPU_STATIC_LIBRARY CACHE)
unset(PS2_WGPU_LIBRARY CACHE)
if(NOT EXISTS "${AT1_WEBGPU_INCLUDE_DIR}/webgpu/wgpu.h")
    message(FATAL_ERROR "Missing canonical HAL C declarations: ${AT1_WEBGPU_INCLUDE_DIR}")
endif()
if(NOT AT1_HAL_LIBRARY)
    find_program(AT1_CARGO cargo REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(_hal_project "${AT1_HAL_SOURCE_DIR}/../.." ABSOLUTE)
    set(_hal_builder "${_hal_project}/tools/build_wgpu_hal.py")
    set(AT1_HAL_TARGET_DIR "${CMAKE_BINARY_DIR}/hal-target" CACHE PATH "Persistent Cargo build directory")
    set(_hal_target_args)
    if(WIN32)
        set(_hal_target x86_64-pc-windows-gnu)
        set(_hal_target_args --target ${_hal_target} --linker "${CMAKE_CXX_COMPILER}")
        set(_hal_archive "${AT1_HAL_TARGET_DIR}/${_hal_target}/release/libat1_wgpu_hal.a")
    else()
        set(_hal_archive "${AT1_HAL_TARGET_DIR}/release/libat1_wgpu_hal.a")
    endif()
    file(GLOB_RECURSE _hal_sources CONFIGURE_DEPENDS "${AT1_HAL_SOURCE_DIR}/src/*.rs")
    add_custom_command(OUTPUT "${_hal_archive}"
        COMMAND ${Python3_EXECUTABLE} "${_hal_builder}" --project "${_hal_project}"
            --cargo "${AT1_CARGO}" --target-dir "${AT1_HAL_TARGET_DIR}" ${_hal_target_args}
        DEPENDS ${_hal_sources} "${AT1_HAL_SOURCE_DIR}/Cargo.toml"
            "${AT1_HAL_SOURCE_DIR}/Cargo.lock" "${AT1_HAL_SOURCE_DIR}/build.rs" "${_hal_builder}"
            "${AT1_WEBGPU_INCLUDE_DIR}/webgpu/wgpu.h"
            "${AT1_WEBGPU_INCLUDE_DIR}/webgpu/webgpu.h"
        USES_TERMINAL VERBATIM)
    add_custom_target(at1_hal_build DEPENDS "${_hal_archive}")
    set(AT1_HAL_LIBRARY "${_hal_archive}")
elseif(NOT EXISTS "${AT1_HAL_LIBRARY}")
    message(FATAL_ERROR "Missing source-built direct HAL archive: ${AT1_HAL_LIBRARY}")
endif()
add_library(at1_wgpu_hal STATIC IMPORTED GLOBAL)
set_target_properties(at1_wgpu_hal PROPERTIES IMPORTED_LOCATION "${AT1_HAL_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${AT1_WEBGPU_INCLUDE_DIR}")
if(TARGET at1_hal_build)
    add_dependencies(at1_wgpu_hal at1_hal_build)
endif()
if(WIN32)
    target_link_libraries(at1_wgpu_hal INTERFACE ws2_32 userenv ntdll synchronization
        bcrypt dbghelp advapi32 user32 kernel32 shell32 ole32 pthread m)
else()
    target_link_libraries(at1_wgpu_hal INTERFACE dl pthread m)
endif()
if(APPLE)
    target_link_libraries(at1_wgpu_hal INTERFACE "-framework Metal" "-framework QuartzCore"
        "-framework Foundation" "-framework CoreFoundation" "-framework IOKit"
        "-framework IOSurface" objc)
endif()
