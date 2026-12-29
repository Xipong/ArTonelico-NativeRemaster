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
    runtime/src/memory.cpp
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
    runtime/src/dmac.cpp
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

# Runtime fixtures share the player's static-library dependencies, including
# synchronization through at1_vulkan on Windows.
function(at1_runtime_test target)
    add_executable(${target} EXCLUDE_FROM_ALL ${ARGN})
    target_include_directories(${target} PRIVATE runtime/src)
    target_link_libraries(${target} PRIVATE ps2runtime)
endfunction()

# the IOP thread manager tested through a synthetic module, no game needed: ninja ps2thbasetest
at1_runtime_test(ps2thbasetest tests/iop_thbase.cpp)
# the emulation thread's big stack (host/big_stack_thread.hpp), no game and no runtime needed: ninja ps2bigstacktest
add_executable(ps2bigstacktest EXCLUDE_FROM_ALL "${PS2_RUNTIME_ROOT}/tests/big_stack.cpp")
target_link_libraries(ps2bigstacktest PRIVATE pthread)
# the memory card file and save state writes, no game needed: ninja ps2savetest
# Test-local os.cpp satisfies these symbols before the production static library is searched.
at1_runtime_test(ps2savetest tests/save_files.cpp "${PS2_RUNTIME_ROOT}/runtime/src/os.cpp")
target_compile_definitions(ps2savetest PRIVATE PS2_SAVE_FILES_TEST=1)
target_include_directories(ps2savetest PRIVATE "${PS2_RUNTIME_ROOT}/tests")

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

# the four-lane VU0 macro helpers the recompiler calls against the one-lane ones, and the flag liveness that goes with
# them (headers and the decoder only, no game needed): ninja ps2vu0inlinetest && ./ps2vu0inlinetest [rounds]
add_executable(ps2vu0inlinetest EXCLUDE_FROM_ALL "${PS2_RUNTIME_ROOT}/tests/vu0_inline.cpp" "${PS2_RUNTIME_ROOT}/recomp/r5900.cpp")
target_include_directories(ps2vu0inlinetest PRIVATE runtime/include "${PS2_RUNTIME_ROOT}/recomp")
# VU control-flow, E-bit return, and ILW/branch-register timing regression fixture: ninja ps2vuregtest
at1_runtime_test(ps2vuregtest tests/test_vu_regression.cpp)
target_include_directories(ps2vuregtest PRIVATE "${PS2_RUNTIME_ROOT}/tests")
# the native message ring between two threads (wrap, full ring, held batches, sleeps and wake-ups), no game needed: ninja ps2queuestresstest
at1_runtime_test(ps2queuestresstest tests/render_queue_stress.cpp)
# Windows crash reporting can re-enter while the original exception is being described: ninja ps2windowscrashreporttest
if(WIN32)
    add_executable(ps2windowscrashreporttest EXCLUDE_FROM_ALL tests/windows_crash_report.cpp "${PS2_RUNTIME_ROOT}/host/crash.cpp")
    target_include_directories(ps2windowscrashreporttest PRIVATE host runtime/include)
endif()
# the triangle set-up of the drawing thread (vectors, runtime/src/render/gpu/setup.hpp) against the scalar arithmetic, bit for bit,
# no game needed: ninja ps2drawsetuptest
add_executable(ps2drawsetuptest EXCLUDE_FROM_ALL tests/draw_setup.cpp)
target_include_directories(ps2drawsetuptest PRIVATE runtime/include runtime/src "${AT1_NATIVE_SOURCE_DIR}")

# invalid native data mounts, IOP modules and boot ELFs refused cleanly, no game needed: ninja ps2discinputtest
at1_runtime_test(ps2discinputtest tests/disc_input.cpp)
# bad guest pointers and sizes at the IOP's libraries and the SIF cut or refused, no game needed: ninja ps2iopboundstest
at1_runtime_test(ps2iopboundstest tests/iop_bounds.cpp)
# the IOP interpreter's decode table against the interpreter before it, and code that changes under it (no game needed): ninja ps2iopdecodetest
at1_runtime_test(ps2iopdecodetest "${PS2_RUNTIME_ROOT}/tests/iop_decode.cpp")
# an EE sceSifSetDma whose transfer list or packet is in the scratchpad (issues 96 and 101, no game needed): ninja ps2sifsprtest
at1_runtime_test(ps2sifsprtest tests/sif_spr_dma.cpp)
# Installed module restart and EE handshake.
at1_runtime_test(ps2iopresettest tests/iop_reboot.cpp)
at1_runtime_test(ps2iopbootflagstest tests/iop_boot_flags.cpp)
# a SIF command from the EE that no IOP module handles (command 0x80000004), no game needed: ninja ps2sifunhandledtest
at1_runtime_test(ps2sifunhandledtest tests/sif_unhandled_cmd.cpp)
# Rewritten EE instructions after FlushCache/iFlushCache (no game data).
add_executable(ps2icachetest EXCLUDE_FROM_ALL "${PS2_RUNTIME_ROOT}/tests/ee_icache.cpp")
target_link_libraries(ps2icachetest PRIVATE ps2runtime)
# Pending interrupts are observed at EI/MTC0 Status and syscall return.
at1_runtime_test(ps2eipendingtest tests/ei_pending.cpp)
target_include_directories(ps2eipendingtest PRIVATE "${PS2_RUNTIME_ROOT}/tests")
# Upstream 82b8f2f8: consumed ADMA progress and SPU2 noise (no game data).
at1_runtime_test(ps2admaprogresstest tests/adma_progress.cpp)
# an IOP sceSifSetDma with SIF_DMA_INT_O raises the EE's SIF0 interrupt, channel 5 (public report 71, no game needed): ninja ps2sifdmatest
at1_runtime_test(ps2sifdmatest tests/sif_dma_intr.cpp)
# Retail cdvdman clock and status imports, no game needed: ninja ps2cdvdsctest
at1_runtime_test(ps2cdvdsctest tests/cdvd_sc_rc.cpp)
# Retail FILEIO RPC payload and reply delivery, no game needed: ninja ps2fileiolayoutstest
at1_runtime_test(ps2fileiolayoutstest tests/fileio_layouts.cpp)
# the stream command sceCdStStat answers the sectors in the stream buffer (issue 44, no game needed): ninja ps2cdvdstreamstattest
at1_runtime_test(ps2cdvdstreamstattest tests/cdvd_stream_stat.cpp)
# ioman AddDrv and DelDrv call the driver's init and deinit and keep a table of its devices (no game needed): ninja ps2iomandrvtest
at1_runtime_test(ps2iomandrvtest "${PS2_RUNTIME_ROOT}/tests/ioman_drivers.cpp")
# an UNPACK with CL 0 (or before any STCYCL) takes its data and the stream stays in step, no game needed: ninja ps2viftest
at1_runtime_test(ps2viftest tests/vif_cycle.cpp)
# every UNPACK form under every STMOD, mask and write cycle equals the lane-by-lane rules, no game needed: ninja ps2vifunpacktest
at1_runtime_test(ps2vifunpacktest "${PS2_RUNTIME_ROOT}/tests/vif_unpack_modes.cpp")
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

    add_executable(ps2run host/main.cpp "${PS2_RUNTIME_ROOT}/host/crash.cpp")  # crash.cpp: the lines a crash writes to the log
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(ps2run PRIVATE -Wl,--build-id)
    endif()
    target_precompile_headers(ps2run PRIVATE ${AT1_STANDARD_HEADERS})
    at1_apply_player_optimization(ps2run)
    target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
    target_include_directories(ps2run PRIVATE host)
    if(NOT WIN32)
        # Native crash/profiler symbol lookup uses dladdr.
        target_link_libraries(ps2run PRIVATE ${CMAKE_DL_LIBS})
    endif()
    if(WIN32)
        target_sources(ps2run PRIVATE "${AT1_NATIVE_SOURCE_DIR}/port_launcher.cpp")
        target_compile_definitions(ps2run PRIVATE AT1_EMBEDDED_PLAYER)
        target_link_libraries(ps2run PRIVATE shell32 user32)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE "${PS2_RUNTIME_ROOT}/host/profile.cpp")
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
    elseif(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE "${PS2_RUNTIME_ROOT}/host/profile_win.cpp" host/at1_profile_win.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
        target_link_libraries(ps2run PRIVATE winmm)
    endif()
    if(WIN32)
        target_link_options(ps2run PRIVATE -Wl,--stack,16777216)
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/sdl2")
        set(SDL2_NO_MWINDOWS ON)
    endif()
    find_package(SDL2 REQUIRED)
    set(AT1_WINDOW_SOURCES
        host/window.cpp
        "${PS2_RUNTIME_ROOT}/host/window/audio.cpp"
        host/window/audio_menu.cpp
        host/window/bindings.cpp
        "${PS2_RUNTIME_ROOT}/host/window/diagnostics.cpp"
        host/window/input.cpp
        "${PS2_RUNTIME_ROOT}/host/window/pacing.cpp"
        host/window/presentation.cpp
        host/window/quick_menu.cpp
        host/window/settings.cpp)
    target_sources(ps2run PRIVATE ${AT1_WINDOW_SOURCES} host/keymap.cpp host/quickmenu.cpp "${PS2_RUNTIME_ROOT}/host/stretch.cpp")
    target_link_libraries(ps2run PRIVATE SDL2::SDL2)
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
    add_dependencies(ps2run at1_cursor_art)
    target_include_directories(ps2run PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated-cursor")
    if(WIN32)
        add_custom_command(TARGET ps2run POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:ps2run>)
        # A window (GUI) program, so a double-click or a shortcut opens no console window (-mwindows; SDL2_NO_MWINDOWS above
        # keeps SDL's own package from adding it). The entry point still reaches main() in host/main.cpp, which gives stdout
        # and stderr back: a pipe or file of the parent as it is, else the console of the parent, else NUL.
        set_target_properties(ps2run PROPERTIES WIN32_EXECUTABLE ON)
    endif()
    # the game controller path tested with SDL's virtual controllers, no game needed: ninja -C build/native-<game> ps2padtest
    add_executable(ps2padtest EXCLUDE_FROM_ALL host/pad_test.cpp ${AT1_WINDOW_SOURCES} host/keymap.cpp host/quickmenu.cpp "${PS2_RUNTIME_ROOT}/host/stretch.cpp")
    add_dependencies(ps2padtest at1_cursor_art)
    target_include_directories(ps2padtest PRIVATE runtime/src host "${CMAKE_CURRENT_BINARY_DIR}/generated-cursor")
    target_link_libraries(ps2padtest PRIVATE ps2runtime SDL2::SDL2)
    if(WIN32)
        target_link_libraries(ps2run PRIVATE psapi)
        target_link_libraries(ps2padtest PRIVATE psapi)
    endif()
endif()
