cmake_minimum_required(VERSION 3.20)
project(ps2-native-recomp CXX)

# Only clang builds the project (Clang, AppleClang, llvm-mingw): the vector units use clang builtins such as
# __builtin_elementwise_min and __builtin_reduce_or (ps2/vu.hpp) that GCC and MSVC lack. Stop here with a clear message
# instead of hundreds of compile errors later. The source-build driver selects clang++.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "ps2-native-recomp needs clang++ (Clang, AppleClang, llvm-mingw), but the C++ compiler "
        "is ${CMAKE_CXX_COMPILER_ID} (${CMAKE_CXX_COMPILER}). The code uses clang builtins that other compilers lack. "
        "Install clang and configure again with -DCMAKE_CXX_COMPILER=clang++ in a new build folder.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PS2_GENERATED "" CACHE PATH "Folder with the C++ generated for a game")

set(PS2_RUNTIME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/core" CACHE PATH "PS2NativeRuntime checkout")
include("${PS2_RUNTIME_ROOT}/cmake/PS2NativeRuntime.cmake")

if(WIN32)
    add_link_options(-static-libgcc -static-libstdc++)
endif()

if(EMSCRIPTEN)
    message(FATAL_ERROR "Ar tonelico uses the native desktop player; the browser runtime is retired")
endif()

ps2_add_translator(eerecomp)

if(PS2_TRANSLATOR_ONLY)
    return()
endif()

set(AT1_NATIVE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../native" CACHE PATH "Native project source directory")
# ps2runtime embeds the objects directly. Only standalone consumers need the archive.
include_directories(${PS2_RUNTIME_INTERNALS} "${PS2_RUNTIME_ROOT}/runtime/include"
    "${PS2_RUNTIME_ROOT}/engine/include")
add_subdirectory(engine EXCLUDE_FROM_ALL)

add_library(ps2runtime STATIC
    $<TARGET_OBJECTS:at1_engine_objects>
    runtime/src/system.cpp
    "${AT1_NATIVE_SOURCE_DIR}/at1_text_overlay.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_font_raster.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_ui_text.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/catalog.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/source.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/composed.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/flow.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/labels.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/font.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/dialogue.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/ui/text/state.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_system_menu.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_texture_labels.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_input_prompts.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_name_text.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_story_controls.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_text_bootstrap.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_widescreen.cpp"
    runtime/src/at1_encounter_gauge.cpp
    "${AT1_NATIVE_SOURCE_DIR}/at1_fastboot.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_resources.cpp"
    runtime/src/at1_native_effect_assets.cpp
    "${AT1_NATIVE_SOURCE_DIR}/at1_event_script.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_event_executor.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_archive_io.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_resource_package.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_resource_file.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_lzr.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_strings.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_memory.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_music.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_adx_decoder.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_native_controller.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_card_service.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_movie_file.cpp"
    runtime/src/iop/native_lossless_music.cpp
    runtime/src/iop/native_lossless_game.cpp
    "${AT1_NATIVE_SOURCE_DIR}/at1_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_pointer_runtime.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_crafting_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_dialogue_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/actions.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/battle.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/extras.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/field.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/inventory.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/lifecycle.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/menus.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/input/desktop/presentation.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_items_categories.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_items_target.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_shop_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_confirmation.cpp"
"${AT1_NATIVE_SOURCE_DIR}/at1_items_pointer.cpp"
"${AT1_NATIVE_SOURCE_DIR}/at1_recipe_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_battle_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_game_data_layout.cpp"
    runtime/src/disc.cpp
    runtime/src/vif.cpp
    runtime/src/vu_micro.cpp
    runtime/src/render/renderer.cpp
    runtime/src/render/authored_effect_ingress.cpp
    runtime/src/render/battle_particle_ingress.cpp
    runtime/src/graphics_sync.cpp
    runtime/src/render/queue.cpp
    runtime/src/iop/libs.cpp
    runtime/src/iop/native_adx.cpp
    runtime/src/iop/at1_mono_audio.cpp
    runtime/src/iop/at1_ezmidi_bank.cpp
    runtime/src/iop/at1_sequence_player.cpp
    runtime/src/iop/at1_sequence_source.cpp
    runtime/src/iop/at1_sound_control.cpp
    runtime/src/iop/io.cpp
    runtime/src/iop/cdvd.cpp
    runtime/src/iop/sif.cpp
    runtime/src/iop/cdvdfsv.cpp)
# Common compile contract for the runtime and its renderer object groups.
function(at1_runtime_compile target)
    target_compile_definitions(${target} PUBLIC AT1_LINKED_RAM)
    target_compile_options(${target} PRIVATE -Wall -Wextra)
    at1_apply_player_optimization(${target})
    target_include_directories(${target} PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/engine/include"
        "${AT1_NATIVE_SOURCE_DIR}")
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/host" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
    target_link_libraries(${target} PUBLIC at1_vulkan)
    # Instantiate templates from the shared header once, when writing its PCH.
    set_property(TARGET ${target} PROPERTY PCH_INSTANTIATE_TEMPLATES ON)
endfunction()

if(PS2_GENERATED AND EXISTS "${PS2_GENERATED}/at1-authored-effect-instrumentation.json")
    set(authored_effect_receipt "${PS2_GENERATED}/at1-authored-effect-instrumentation.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${authored_effect_receipt}")
    file(READ "${authored_effect_receipt}" authored_effect_record)
    string(JSON authored_effect_slice GET "${authored_effect_record}" slice)
    if(NOT authored_effect_slice STREQUAL "effect-families")
        message(FATAL_ERROR "Unknown authored effects slice: ${authored_effect_slice}")
    endif()
endif()
if(WIN32)
    target_link_libraries(ps2runtime PUBLIC gdi32 bcrypt)
endif()

include(engine/vulkan.cmake)
include("${PS2_RUNTIME_ROOT}/engine/vulkan.cmake")
ps2_add_native_scene(at1_scene_core OBJECT)

# Native hardware drawing and target caches used by the desktop renderer.
ps2_attach_runtime(ps2runtime)
set_property(SOURCE "${PS2_RUNTIME_ROOT}/runtime/src/ipu/ipu.cpp" APPEND PROPERTY
    COMPILE_DEFINITIONS PS2_IPU_OBSERVER_HEADER="at1_io_tail.hpp")
at1_runtime_compile(ps2runtime)
# Keep project headers out of the general PCH. Editing a renderer or game
# header must not cause unrelated audio, filesystem and UI rebuilds.
set(AT1_STANDARD_HEADERS
    <algorithm> <array> <atomic> <bit> <chrono> <cmath> <cstdint> <cstring>
    <memory> <mutex> <optional> <span> <string> <string_view> <utility> <vector>
    <filesystem> <map> <set> <ranges> <thread> <unordered_set>)
target_precompile_headers(ps2runtime PRIVATE ${AT1_STANDARD_HEADERS})

# Each group already includes this private header in every translation unit.
# Parse it once per group, without merging sources or changing internal linkage.
function(at1_render_objects target header)
    add_library(${target} OBJECT ${ARGN})
    at1_runtime_compile(${target})
    target_precompile_headers(${target} PRIVATE "${header}")
    target_sources(ps2runtime PRIVATE $<TARGET_OBJECTS:${target}>)
endfunction()
at1_render_objects(at1_source_objects runtime/src/render/source/internal.hpp
    runtime/src/render/source/world.cpp
    runtime/src/render/source/ui.cpp
    runtime/src/render/source/screen.cpp
    runtime/src/render/source/material.cpp
    runtime/src/render/source/capture.cpp
    runtime/src/render/source/presentation.cpp
    runtime/src/render/source/checkpoint.cpp)
at1_render_objects(at1_display_objects runtime/src/render/gpu/display/state.hpp
    runtime/src/render/gpu/display/capture.cpp
    runtime/src/render/gpu/display/device.cpp
    runtime/src/render/gpu/display/hud.cpp
    runtime/src/render/gpu/display/images.cpp
    runtime/src/render/gpu/display/presentation.cpp
    runtime/src/render/gpu/display/publication.cpp
    runtime/src/render/gpu/display/source.cpp
    runtime/src/render/gpu/display/state.cpp
    runtime/src/render/gpu/display/submission.cpp
    runtime/src/render/gpu/display/surface.cpp
    runtime/src/render/gpu/display/window_ui.cpp
)

file(GLOB PS2_SCENE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/gpu/scene/*.cpp")
# Only the raster and diagnostic units stop short of the scene source layer.
set_source_files_properties(runtime/src/render/gpu/scene/raster.cpp
    runtime/src/render/gpu/scene/diagnostics.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
at1_render_objects(at1_scene_objects runtime/src/render/gpu/scene/source.hpp ${PS2_SCENE_SOURCES})
target_sources(ps2runtime PRIVATE
    $<TARGET_OBJECTS:at1_scene_core>
    engine/scene_renderer.cpp engine/vulkan_effect.cpp
    runtime/src/render/gpu/authored_painter.cpp runtime/src/render/gpu/at1_hd_textures.cpp
    runtime/src/render/gpu/hwdraw.cpp)

include("${PS2_RUNTIME_ROOT}/cmake/runtime_tests.cmake")
ps2_add_runtime_tests()
# the native message ring between two threads (wrap, full ring, held batches, sleeps and wake-ups), no game needed: ninja ps2queuestresstest
ps2_runtime_test(ps2queuestresstest tests/render_queue_stress.cpp)
# the triangle set-up of the drawing thread (vectors, runtime/src/render/gpu/setup.hpp) against the scalar arithmetic, bit for bit,
# no game needed: ninja ps2drawsetuptest
add_executable(ps2drawsetuptest EXCLUDE_FROM_ALL tests/draw_setup.cpp)
target_include_directories(ps2drawsetuptest PRIVATE runtime/include runtime/src "${AT1_NATIVE_SOURCE_DIR}")

if(PS2_GENERATED)
    file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
    # Reuse only an exact leading sequence of includes. Pulling an adapter
    # ahead of another header can reorder inline variable initialization.
    # Direct Ninja builds must reclassify units whose preamble has changed.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PS2_UNITS})
    set(PS2_ADAPTERS camera input hip projected)
    set(camera_headers at1_effect_camera.hpp)
    set(input_headers at1_guest_source_ram.hpp input/desktop/coordinator.hpp)
    set(hip_headers at1_hip_scene.hpp)
    set(projected_headers at1_projected_source.hpp)
    foreach(adapter IN LISTS PS2_ADAPTERS)
        set(${adapter}_prefix "")
        foreach(header IN LISTS ${adapter}_headers)
            string(APPEND ${adapter}_prefix "#include \"${header}\"\n")
            list(APPEND ${adapter}_pch "<${header}>")
        endforeach()
    endforeach()
    foreach(unit IN LISTS PS2_UNITS)
        file(READ "${unit}" prefix LIMIT 256)
        set(group common)
        foreach(adapter IN LISTS PS2_ADAPTERS)
            string(FIND "${prefix}" "${${adapter}_prefix}" match)
            if(match EQUAL 0)
                set(group ${adapter})
                break()
            endif()
        endforeach()
        list(APPEND ${group}_units "${unit}")
    endforeach()

    function(at1_game_compile target)
        target_include_directories(${target} PRIVATE "${PS2_GENERATED}")
        target_link_libraries(${target} PUBLIC ps2runtime)
        target_compile_options(${target} PRIVATE -Wno-unused-label -Wno-unused-variable)
        at1_apply_player_optimization(${target})
        target_precompile_headers(${target} PRIVATE <ps2/generated.hpp>
            <deque> <map> <set> <unordered_set> <ranges> <sstream> <filesystem> ${ARGN})
        set_property(TARGET ${target} PROPERTY PCH_INSTANTIATE_TEMPLATES ON)
    endfunction()

    add_library(ps2game STATIC ${common_units})
    at1_game_compile(ps2game)
    foreach(adapter IN LISTS PS2_ADAPTERS)
        if(${adapter}_units)
            set(target ps2game_${adapter})
            add_library(${target} OBJECT ${${adapter}_units})
            at1_game_compile(${target} ${${adapter}_pch})
            target_sources(ps2game PRIVATE $<TARGET_OBJECTS:${target}>)
        endif()
    endforeach()

    ps2_add_desktop(host/window/audio_menu.cpp host/window/quick_menu.cpp)
    target_precompile_headers(ps2run PRIVATE ${AT1_STANDARD_HEADERS})
    if(WIN32)
        target_sources(ps2run PRIVATE "${AT1_NATIVE_SOURCE_DIR}/port_launcher.cpp")
        target_compile_definitions(ps2run PRIVATE AT1_EMBEDDED_PLAYER)
        target_link_libraries(ps2run PRIVATE shell32 user32)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
            target_sources(ps2run PRIVATE host/at1_profile_win.cpp)
        endif()
    endif()
    set(AT1_PLAYER_ASSETS "${AT1_NATIVE_SOURCE_DIR}/../assets" CACHE PATH "Player window resources")
    include(cmake/window-assets.cmake)
    set(AT1_CURSOR_ASSETS "${AT1_PLAYER_ASSETS}/cursors")
    set(AT1_CURSOR_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated-cursor/at1_cursor_art.hpp")
    set(AT1_CURSOR_GENERATOR "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed-cursors.cmake")
    set(AT1_CURSOR_INPUTS)
    foreach(size IN ITEMS 32 48 64)
        list(APPEND AT1_CURSOR_INPUTS "${AT1_CURSOR_ASSETS}/at1-crystal-${size}.rgba")
    endforeach()
    add_custom_command(OUTPUT "${AT1_CURSOR_HEADER}"
        COMMAND "${CMAKE_COMMAND}" "-DAT1_CURSOR_ASSETS=${AT1_CURSOR_ASSETS}"
            "-DAT1_CURSOR_HEADER=${AT1_CURSOR_HEADER}" -P "${AT1_CURSOR_GENERATOR}"
        DEPENDS "${AT1_CURSOR_GENERATOR}" ${AT1_CURSOR_INPUTS}
        VERBATIM)
    add_custom_target(at1_cursor_art DEPENDS "${AT1_CURSOR_HEADER}")
    foreach(target IN ITEMS ps2run ps2padtest)
        add_dependencies(${target} at1_cursor_art)
        target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated-cursor")
    endforeach()
endif()
