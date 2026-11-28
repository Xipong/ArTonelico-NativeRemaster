cmake_minimum_required(VERSION 3.20)
project(ps2-native-recomp CXX)

# Only clang builds the project (Clang, AppleClang, llvm-mingw): the vector units use clang builtins such as
# __builtin_elementwise_min and __builtin_reduce_or (ps2/vu_ops.hpp) that GCC and MSVC lack. Stop here with a clear message
# instead of hundreds of compile errors later. scripts/cxx.sh finds a clang++.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "ps2-native-recomp needs clang++ (Clang, AppleClang, llvm-mingw), but the C++ compiler "
        "is ${CMAKE_CXX_COMPILER_ID} (${CMAKE_CXX_COMPILER}). The code uses clang builtins that other compilers lack. "
        "Install clang and configure again with -DCMAKE_CXX_COMPILER=clang++ in a new build folder (scripts/cxx.sh picks one).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PS2_GENERATED "" CACHE PATH "Folder with the C++ generated for a game")
set(PS2_GAME_LIB "" CACHE FILEPATH "Source-bound libps2game.a already compiled for PS2_GENERATED (validated by caller)")
set(PS2_RUNTIME_LIB "" CACHE FILEPATH "libps2runtime.a built earlier from this source tree; a game links it instead of compiling the runtime again")

include(cmake/optimization.cmake)

if(WIN32)
    add_link_options(-static-libgcc -static-libstdc++)
endif()

if(EMSCRIPTEN)
    message(FATAL_ERROR "Ar tonelico uses the native desktop player; the browser runtime is retired")
endif()

add_executable(eerecomp
    recomp/main.cpp
    recomp/r5900.cpp
    recomp/elf.cpp
    recomp/analysis.cpp
    recomp/codegen.cpp
    recomp/eerecomp_gen.cpp
    recomp/snr2.cpp)
target_include_directories(eerecomp PRIVATE runtime/include)
target_compile_options(eerecomp PRIVATE -Wall -Wextra)

add_executable(vurecomp recomp/vurecomp.cpp recomp/vurecomp_gen.cpp)
target_include_directories(vurecomp PRIVATE runtime/include)
target_compile_options(vurecomp PRIVATE -Wall -Wextra)

if(PS2_TRANSLATOR_ONLY)
    return()
endif()

set(AT1_NATIVE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../native" CACHE PATH "Native project source directory")
add_subdirectory(engine)

if(PS2_RUNTIME_LIB)
    set(PS2_PREBUILT ON)
    set(PS2_API INTERFACE)
    add_library(ps2runtime STATIC IMPORTED)
    set_target_properties(ps2runtime PROPERTIES IMPORTED_LOCATION "${PS2_RUNTIME_LIB}")
else()
    set(PS2_PREBUILT OFF)
    set(PS2_API PUBLIC)
    add_library(ps2runtime STATIC
        $<TARGET_OBJECTS:at1_engine_objects>
        runtime/src/memory.cpp
        runtime/src/os.cpp
        runtime/src/dispatch.cpp
        runtime/src/system.cpp
        runtime/src/kernel.cpp
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_overlay.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_overlay.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_flow.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_heap.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_source.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_font_raster.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_font_raster.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_text.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_text.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_help_layout.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_layout.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_save_phase_art.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_system_menu.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_player_settings.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_system_menu.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_ui.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_renderer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_coordinates.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_window_ui.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_ui_bridge.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_pc_settings_model.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_numbers_source.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_glyphs.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_materials.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_numbers.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_text.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_named_text.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_pc_settings_text.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_texture_labels.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_texture_labels.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_packets.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_caption_transport.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_names.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_commands.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_rodin_pc_font.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_input_prompts.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_input_prompts.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_input_events.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_input_lifecycle.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_utf8.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_name_text.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_name_text.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_story_controls.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_story_controls.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_bootstrap.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_text_bootstrap.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_selection.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_font_profiles.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_widescreen.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_widescreen.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_scene_lists.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_geometry.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_camera_projection.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hud_layout.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_layout_data.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hud_canvas.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hud_bridge.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_canvas.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hud_packets.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_fmv_subtitles.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_scene_capture.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_scene_provenance.hpp"
        runtime/src/at1_encounter_gauge.cpp
        "${AT1_NATIVE_SOURCE_DIR}/at1_fastboot.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_fastboot.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_resources.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_model_resource.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_model_sha256.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_sha256.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_model_resource_hooks.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_resources.hpp"
        runtime/src/at1_native_effect_assets.cpp
        "${AT1_NATIVE_SOURCE_DIR}/at1_event_script.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_event_script.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_event_vm.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_item_effects.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_scene_registry.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_package.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_identity.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_manifest.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_package.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_provider.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_file.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_resource_file.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_lzr.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_lzr.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_strings.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_strings.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_memory.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_memory.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_music.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_audio_codec.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_native_music.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_audio_contract.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_audio_trace.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_audio_loop_contract.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_owner_epoch.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_actor_session.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_owner_layout.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_source_signatures.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_hook_contexts.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_register_bridge.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_source_calls.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_owner_observation.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_provisional_ranges.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_owner_hooks.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_source_adapter.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_hse_dma_hooks.hpp"
        runtime/src/iop/native_lossless_music.cpp
        runtime/src/iop/native_lossless_game.cpp
        "${AT1_NATIVE_SOURCE_DIR}/at1_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_pointer_runtime.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_crafting_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_dialogue_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_desktop_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_recipe_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_categories.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_confirmation.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_target.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_shop_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_pointer_runtime.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_crafting_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_dialogue_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_desktop_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_presentation_exchange.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_presented_history.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_ui.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_ui_owner.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_menu_registry.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_bounded_jsonl_sink.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_art_trace.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_title_session.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_title_source.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_interaction_environment.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_draw_evidence_buffer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_ram_view.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_item_list.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_extra_source.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_source_media.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_field_pointer.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_field_grid.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_field_floor_picker.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_categories.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_target.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_shop_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_items_confirmation.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_items_pointer.cpp"
    "${AT1_NATIVE_SOURCE_DIR}/at1_recipe_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_battle_pointer.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_game_data_layout.cpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_game_data_layout.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_installed_stream.hpp"
        "${AT1_NATIVE_SOURCE_DIR}/at1_installed_rpk.hpp"
        runtime/src/hw.cpp
        runtime/src/cop.cpp
        runtime/src/disc.cpp
        runtime/src/dmac.cpp
        runtime/src/vif.cpp
        runtime/src/vu_micro.cpp
        runtime/src/ipu/idct.cpp
        runtime/src/ipu/ipu.cpp
        runtime/src/gs/gs.cpp
        runtime/src/gs/authored_effect_ingress.cpp
        runtime/src/gs/battle_particle_ingress.cpp
        runtime/src/gs/gif.cpp
        runtime/src/gs/queue.cpp
        runtime/src/iop/cpu.cpp
        runtime/src/iop/kernel.cpp
        runtime/src/iop/libs.cpp
        runtime/src/iop/hw.cpp
        runtime/src/iop/spu2.cpp
        runtime/src/iop/native_adx.cpp
        runtime/src/iop/sio2.cpp
        runtime/src/iop/io.cpp
        runtime/src/iop/cdvd.cpp
        runtime/src/iop/sif.cpp
        runtime/src/iop/cdvdfsv.cpp)
    target_compile_options(ps2runtime PRIVATE -Wall -Wextra)
    at1_apply_player_optimization(ps2runtime)
endif()
target_include_directories(ps2runtime ${PS2_API} "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include" "${AT1_NATIVE_SOURCE_DIR}")
if(PS2_GENERATED AND EXISTS "${PS2_GENERATED}/at1-authored-effect-instrumentation.json")
    if(PS2_PREBUILT)
        message(FATAL_ERROR "Authored effects require the source-bound runtime")
    endif()
    set(authored_effect_receipt "${PS2_GENERATED}/at1-authored-effect-instrumentation.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${authored_effect_receipt}")
    file(READ "${authored_effect_receipt}" authored_effect_record)
    string(JSON authored_effect_slice GET "${authored_effect_record}" slice)
    if(authored_effect_slice STREQUAL "qualification")
        target_compile_definitions(ps2runtime ${PS2_API} AT1_HSE_SHADOW=1)
        target_sources(ps2runtime PRIVATE runtime/src/gs/hse_pose_shadow.cpp)
    elseif(NOT authored_effect_slice STREQUAL "effect-families")
        message(FATAL_ERROR "Unknown authored effects slice: ${authored_effect_slice}")
    endif()
endif()
if(PS2_GENERATED AND EXISTS "${PS2_GENERATED}/at1-native_model_author-instrumentation.json")
    if(PS2_PREBUILT OR NOT authored_effect_slice STREQUAL "qualification")
        message(FATAL_ERROR "Native HiP qualification requires the source-bound private shadow runtime")
    endif()
    # Only the runtime owners branch on this marker. Generated units call the
    # bound ingress ABI directly; enabling it must not rebuild every AOT unit.
    set_property(SOURCE runtime/src/system.cpp runtime/src/gs/gs.cpp runtime/src/gs/native_model_shadow.cpp
                 runtime/src/gs/gpu/authored_painter.cpp
                 APPEND PROPERTY COMPILE_DEFINITIONS AT1_NATIVE_MODEL_SHADOW=1)
    target_sources(ps2runtime PRIVATE runtime/src/at1_native_model_ingress.cpp runtime/src/gs/native_model_shadow.cpp)
endif()
if(PS2_GENERATED AND EXISTS "${PS2_GENERATED}/at1-scene_geometry-instrumentation.json")
    if(PS2_PREBUILT OR NOT authored_effect_slice STREQUAL "qualification")
        message(FATAL_ERROR "Scene geometry qualification requires the source-bound private effect runtime")
    endif()
    set_property(SOURCE runtime/src/at1_scene_geometry.cpp runtime/src/gs/gif.cpp runtime/src/gs/gs.cpp
                 runtime/src/gs/gpu/hwdraw.cpp APPEND PROPERTY COMPILE_DEFINITIONS AT1_SCENE_GEOMETRY_DIAG=1)
    target_sources(ps2runtime PRIVATE runtime/src/at1_scene_geometry.cpp runtime/src/gs/scene_geometry_diag.cpp)
endif()
if(NOT PS2_RUNTIME_LIB)
    target_include_directories(ps2runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/host" "${CMAKE_CURRENT_SOURCE_DIR}/engine/include" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
endif()
if(WIN32)
    target_link_libraries(ps2runtime ${PS2_API} gdi32 bcrypt)
endif()

# the IOP thread manager tested through a synthetic module, no game needed: ninja ps2thbasetest
add_executable(ps2thbasetest EXCLUDE_FROM_ALL tests/iop_thbase.cpp)
target_include_directories(ps2thbasetest PRIVATE runtime/src)
target_link_libraries(ps2thbasetest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2thbasetest PRIVATE synchronization)  # the GS queue's WaitOnAddress, which the wgpu line above adds only with wgpu
endif()
# the emulation thread's big stack (host/big_stack_thread.hpp), no game and no runtime needed: ninja ps2bigstacktest
add_executable(ps2bigstacktest EXCLUDE_FROM_ALL tests/big_stack.cpp)
target_link_libraries(ps2bigstacktest PRIVATE pthread)
# the memory card file and save state writes, no game needed: ninja ps2savetest
# Test-local os.cpp satisfies these symbols before the production static library is searched.
add_executable(ps2savetest EXCLUDE_FROM_ALL tests/save_files.cpp runtime/src/os.cpp)
target_compile_definitions(ps2savetest PRIVATE PS2_SAVE_FILES_TEST=1)
target_include_directories(ps2savetest PRIVATE runtime/src)
target_link_libraries(ps2savetest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2savetest PRIVATE synchronization)
endif()
# which graphics chips get the draw program without wgpu's run-time checks by default (no game, no graphics): ninja ps2trustedtest
add_executable(ps2trustedtest EXCLUDE_FROM_ALL tests/trusted_shader.cpp)
target_include_directories(ps2trustedtest PRIVATE runtime/src)
# the lines of the picture each video mode shows (480p must not be cut like a TV picture): ninja ps2displaylinestest
add_executable(ps2displaylinestest EXCLUDE_FROM_ALL tests/display_lines.cpp)
target_include_directories(ps2displaylinestest PRIVATE runtime/src)
target_link_libraries(ps2displaylinestest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2displaylinestest PRIVATE synchronization)
endif()

set(PS2_WGPU_DIR "${CMAKE_SOURCE_DIR}/third_party/wgpu-native" CACHE PATH "wgpu-native release folder")
if(PS2_GENERATED AND NOT EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    message(FATAL_ERROR "The native player requires wgpu-native; software rendering is retired")
endif()
if(EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    set(PS2_SOURCE_MEMORY_WGSL "${CMAKE_BINARY_DIR}/source_memory_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_SOURCE_MEMORY_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/source_memory.wgsl -DOUT=${PS2_SOURCE_MEMORY_WGSL} -DNAME=kSourceMemoryShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/source_memory.wgsl cmake/embed.cmake)
    set(PS2_BLIT_WGSL "${CMAKE_BINARY_DIR}/blit_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_BLIT_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/blit.wgsl -DOUT=${PS2_BLIT_WGSL} -DNAME=kBlitShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/blit.wgsl cmake/embed.cmake)
    set(PS2_WINDOW_UI_WGSL "${CMAKE_BINARY_DIR}/window_ui_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_WINDOW_UI_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/window_ui.wgsl -DOUT=${PS2_WINDOW_UI_WGSL} -DNAME=kWindowUiShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/window_ui.wgsl cmake/embed.cmake)
    # Native hardware drawing and target caches used by the desktop renderer.
    set(PS2_HW_SOURCES runtime/src/gs/gpu/hwdraw.cpp runtime/src/gs/gpu/hwstat.cpp)
    set(PS2_HW_WGSL "${CMAKE_BINARY_DIR}/hw_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_HW_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/hwdraw.wgsl -DOUT=${PS2_HW_WGSL} -DNAME=kHwShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/hwdraw.wgsl cmake/embed.cmake)
    list(APPEND PS2_HW_SOURCES "${PS2_HW_WGSL}" engine/wgpu_scene_playback.cpp engine/motion_presenter.cpp)
    if(NOT PS2_PREBUILT)
        target_sources(ps2runtime PRIVATE engine/wgpu_scene.cpp engine/material_pipeline.cpp engine/texture_resource_manager.cpp engine/scene_renderer.cpp engine/wgpu_effect.cpp runtime/src/gs/gpu/authored_painter.cpp runtime/src/gs/gpu/at1_hd_textures.cpp runtime/src/gs/gpu/gpu.cpp "${PS2_SOURCE_MEMORY_WGSL}" "${PS2_BLIT_WGSL}" "${PS2_WINDOW_UI_WGSL}" ${PS2_HW_SOURCES})
    endif()
    target_compile_definitions(ps2runtime ${PS2_API} PS2_GPU)
    if(NOT PS2_PREBUILT)
        target_include_directories(ps2runtime PRIVATE "${PS2_WGPU_DIR}/include")
    endif()
    if(WIN32)
        target_link_libraries(ps2runtime ${PS2_API} "${PS2_WGPU_DIR}/lib/libwgpu_native.a" ws2_32 userenv ntdll synchronization pthread m)
    else()
        target_link_libraries(ps2runtime ${PS2_API} "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
    endif()
    if(APPLE)
        target_link_libraries(ps2runtime ${PS2_API} "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation" "-framework IOKit" "-framework IOSurface" objc)
    endif()

endif()

# Stand-alone measurements of what the card path asks of a graphics card: ninja ps2hwprobe. Uses wgpu only, not the runtime.
if(EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    add_executable(ps2hwprobe EXCLUDE_FROM_ALL tests/hwprobe.cpp)
    target_include_directories(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/include")
    if(WIN32)
        target_link_libraries(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/lib/libwgpu_native.a" ws2_32 userenv ntdll synchronization pthread m)
    else()
        target_link_libraries(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
    endif()
    if(APPLE)
        target_link_libraries(ps2hwprobe PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation" "-framework IOKit" "-framework IOSurface" objc)
    endif()
endif()

add_executable(ps2sifcmdtest EXCLUDE_FROM_ALL tests/sif_cmd_intr.cpp)
target_include_directories(ps2sifcmdtest PRIVATE runtime/src)
target_link_libraries(ps2sifcmdtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2sifcmdtest PRIVATE synchronization)  # the GS queue's WaitOnAddress, which the wgpu line above adds only with wgpu
endif()
# the four-lane VU0 macro helpers the recompiler calls against the one-lane ones, and the flag liveness that goes with
# them (headers and the decoder only, no game needed): ninja ps2vu0inlinetest && ./ps2vu0inlinetest [rounds]
add_executable(ps2vu0inlinetest EXCLUDE_FROM_ALL tests/vu0_inline.cpp recomp/r5900.cpp)
target_include_directories(ps2vu0inlinetest PRIVATE runtime/include recomp)
# VU control-flow, E-bit return, and ILW/branch-register timing regression fixture: ninja ps2vuregtest
add_executable(ps2vuregtest EXCLUDE_FROM_ALL tests/test_vu_regression.cpp)
target_include_directories(ps2vuregtest PRIVATE runtime/src)
target_link_libraries(ps2vuregtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2vuregtest PRIVATE synchronization)
endif()
# the GS message ring between two threads (wrap, full ring, held batches, sleeps and wake-ups), no game needed: ninja ps2queuestresstest
add_executable(ps2queuestresstest EXCLUDE_FROM_ALL tests/gs_queue_stress.cpp)
target_include_directories(ps2queuestresstest PRIVATE runtime/src)
target_link_libraries(ps2queuestresstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2queuestresstest PRIVATE synchronization)
endif()
# the late float clean-up of the compiled VU1 programs against the old one, on every bit pattern and with the processor's
# "denormals are zero" bit set (ps2/vu_ops.hpp), no game needed: ninja ps2vucleanuptest
add_executable(ps2vucleanuptest EXCLUDE_FROM_ALL tests/test_vu_cleanup.cpp)
target_include_directories(ps2vucleanuptest PRIVATE runtime/include)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    target_compile_options(ps2vucleanuptest PRIVATE -msse4.1)
endif()
# the decode cache's blocks (runtime/src/gs/gpu/gpu.cpp, for_cells) against the drawing program's address tables, no game needed: ninja ps2decodecachetest
add_executable(ps2decodecachetest EXCLUDE_FROM_ALL tests/decode_cache.cpp)
target_link_libraries(ps2decodecachetest PRIVATE ps2runtime)
# the triangle set-up of the drawing thread (vectors, runtime/src/gs/gpu/setup.hpp) against the scalar arithmetic, bit for bit,
# no game needed: ninja ps2drawsetuptest
add_executable(ps2drawsetuptest EXCLUDE_FROM_ALL tests/draw_setup.cpp)
target_include_directories(ps2drawsetuptest PRIVATE runtime/include runtime/src)

# invalid native data mounts, IOP modules and boot ELFs refused cleanly, no game needed: ninja ps2discinputtest
add_executable(ps2discinputtest EXCLUDE_FROM_ALL tests/disc_input.cpp recomp/elf.cpp)
target_include_directories(ps2discinputtest PRIVATE runtime/src recomp)
target_link_libraries(ps2discinputtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2discinputtest PRIVATE synchronization)
endif()
# bad guest pointers and sizes at the IOP's libraries and the SIF cut or refused, no game needed: ninja ps2iopboundstest
add_executable(ps2iopboundstest EXCLUDE_FROM_ALL tests/iop_bounds.cpp)
target_include_directories(ps2iopboundstest PRIVATE runtime/src)
target_link_libraries(ps2iopboundstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2iopboundstest PRIVATE synchronization)
endif()
# the IOP interpreter's decode table against the interpreter before it, and code that changes under it (no game needed): ninja ps2iopdecodetest
add_executable(ps2iopdecodetest EXCLUDE_FROM_ALL tests/iop_decode.cpp)
target_include_directories(ps2iopdecodetest PRIVATE runtime/src)
target_link_libraries(ps2iopdecodetest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2iopdecodetest PRIVATE synchronization)
endif()
# modload #9 and cdvdman #44 (Tales of Destiny 2 / Director's Cut, no game needed): ninja ps2talestest
add_executable(ps2talestest EXCLUDE_FROM_ALL tests/iop_tales.cpp)
target_include_directories(ps2talestest PRIVATE runtime/src)
target_link_libraries(ps2talestest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2talestest PRIVATE synchronization)
endif()
# an EE sceSifSetDma whose transfer list or packet is in the scratchpad (issues 96 and 101, no game needed): ninja ps2sifsprtest
add_executable(ps2sifsprtest EXCLUDE_FROM_ALL tests/sif_spr_dma.cpp)
target_include_directories(ps2sifsprtest PRIVATE runtime/src)
target_link_libraries(ps2sifsprtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2sifsprtest PRIVATE synchronization)
endif()
# an IOP reset with no image (SifIopReset("", 0), Need for Speed) and the waits after it, no game needed: ninja ps2iopresettest
add_executable(ps2iopresettest EXCLUDE_FROM_ALL tests/iop_reboot_empty.cpp)
target_include_directories(ps2iopresettest PRIVATE runtime/src)
target_link_libraries(ps2iopresettest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2iopresettest PRIVATE synchronization)
endif()
# SMFLAG's SIFINIT, CMDINIT and BOOTEND while the IOP boots after a reset (public issue 61, no game needed): ninja ps2iopbootflagstest
add_executable(ps2iopbootflagstest EXCLUDE_FROM_ALL tests/iop_boot_flags.cpp)
target_include_directories(ps2iopbootflagstest PRIVATE runtime/src)
target_link_libraries(ps2iopbootflagstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2iopbootflagstest PRIVATE synchronization)
endif()
# a SIF command from the EE that no IOP module handles (public issue 70, Madagascar's 0x80000004), no game needed: ninja ps2sifunhandledtest
add_executable(ps2sifunhandledtest EXCLUDE_FROM_ALL tests/sif_unhandled_cmd.cpp)
target_include_directories(ps2sifunhandledtest PRIVATE runtime/src)
target_link_libraries(ps2sifunhandledtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2sifunhandledtest PRIVATE synchronization)
endif()
# Rewritten EE instructions after FlushCache/iFlushCache (no game data).
add_executable(ps2icachetest EXCLUDE_FROM_ALL tests/ee_icache.cpp)
target_link_libraries(ps2icachetest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2icachetest PRIVATE synchronization)
endif()
# Pending interrupts are observed at EI/MTC0 Status and syscall return.
add_executable(ps2eipendingtest EXCLUDE_FROM_ALL tests/ei_pending.cpp)
target_include_directories(ps2eipendingtest PRIVATE runtime/src)
target_link_libraries(ps2eipendingtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2eipendingtest PRIVATE synchronization)
endif()
# Upstream 82b8f2f8: consumed ADMA progress and SPU2 noise (no game data).
add_executable(ps2admaprogresstest EXCLUDE_FROM_ALL tests/adma_progress.cpp)
target_include_directories(ps2admaprogresstest PRIVATE runtime/src)
target_link_libraries(ps2admaprogresstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2admaprogresstest PRIVATE synchronization)
endif()
# an IOP sceSifSetDma with SIF_DMA_INT_O raises the EE's SIF0 interrupt, channel 5 (public report 71, no game needed): ninja ps2sifdmatest
add_executable(ps2sifdmatest EXCLUDE_FROM_ALL tests/sif_dma_intr.cpp)
target_include_directories(ps2sifdmatest PRIVATE runtime/src)
target_link_libraries(ps2sifdmatest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2sifdmatest PRIVATE synchronization)
endif()
# the SIF log names the server of an EE call and the run's summary counts the calls per server (public report 71, no game needed): ninja ps2sifcalllogtest
add_executable(ps2sifcalllogtest EXCLUDE_FROM_ALL tests/sif_call_log.cpp)
target_include_directories(ps2sifcalllogtest PRIVATE runtime/src)
target_link_libraries(ps2sifcalllogtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2sifcalllogtest PRIVATE synchronization)
endif()
# cdvdman's sceCdSC (#50) and sceCdRC (#51) answer like a drive with a disc (issue 57, no game needed): ninja ps2cdvdsctest
add_executable(ps2cdvdsctest EXCLUDE_FROM_ALL tests/cdvd_sc_rc.cpp)
target_include_directories(ps2cdvdsctest PRIVATE runtime/src)
target_link_libraries(ps2cdvdsctest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2cdvdsctest PRIVATE synchronization)
endif()
# cdvdman sceCdRM (#64) and the i.LINK link chip with no cable (no game needed): ninja ps2disclayerstest
add_executable(ps2disclayerstest EXCLUDE_FROM_ALL tests/disc_layers_ilink.cpp)
target_include_directories(ps2disclayerstest PRIVATE runtime/src)
target_link_libraries(ps2disclayerstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2disclayerstest PRIVATE synchronization)
endif()
# the EE's FILEIO calls in the old and the newer packet layout, rom0:ROMVER (issue 78, no game needed): ninja ps2fileiolayoutstest
add_executable(ps2fileiolayoutstest EXCLUDE_FROM_ALL tests/fileio_layouts.cpp)
target_include_directories(ps2fileiolayoutstest PRIVATE runtime/src)
target_link_libraries(ps2fileiolayoutstest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2fileiolayoutstest PRIVATE synchronization)
endif()
# LOADFILE call 1 (sceSifLoadElf) copies an EE program from the disc into the EE's memory (issue 98, no game needed): ninja ps2loadfileelftest
add_executable(ps2loadfileelftest EXCLUDE_FROM_ALL tests/loadfile_elf.cpp)
target_include_directories(ps2loadfileelftest PRIVATE runtime/src)
target_link_libraries(ps2loadfileelftest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2loadfileelftest PRIVATE synchronization)
endif()
# the stream command sceCdStStat answers the sectors in the stream buffer (issue 44, no game needed): ninja ps2cdvdstreamstattest
add_executable(ps2cdvdstreamstattest EXCLUDE_FROM_ALL tests/cdvd_stream_stat.cpp)
target_include_directories(ps2cdvdstreamstattest PRIVATE runtime/src)
target_link_libraries(ps2cdvdstreamstattest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2cdvdstreamstattest PRIVATE synchronization)
endif()
# ioman AddDrv and DelDrv call the driver's init and deinit and keep a table of its devices (no game needed): ninja ps2iomandrvtest
add_executable(ps2iomandrvtest EXCLUDE_FROM_ALL tests/ioman_drivers.cpp)
target_include_directories(ps2iomandrvtest PRIVATE runtime/src)
target_link_libraries(ps2iomandrvtest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2iomandrvtest PRIVATE synchronization)
endif()
# an UNPACK with CL 0 (or before any STCYCL) takes its data and the stream stays in step, no game needed: ninja ps2viftest
add_executable(ps2viftest EXCLUDE_FROM_ALL tests/vif_cycle.cpp)
target_include_directories(ps2viftest PRIVATE runtime/src)
target_link_libraries(ps2viftest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2viftest PRIVATE synchronization)
endif()
# every UNPACK form under every STMOD, mask and write cycle equals the lane-by-lane rules, no game needed: ninja ps2vifunpacktest
add_executable(ps2vifunpacktest EXCLUDE_FROM_ALL tests/vif_unpack_modes.cpp)
target_include_directories(ps2vifunpacktest PRIVATE runtime/src)
target_link_libraries(ps2vifunpacktest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2vifunpacktest PRIVATE synchronization)
endif()
# an XGKICK packet without an end does not swallow the next kick's packet (public issue 69), no game needed: ninja ps2gifrunawaytest
add_executable(ps2gifrunawaytest EXCLUDE_FROM_ALL tests/gif_runaway.cpp)
target_include_directories(ps2gifrunawaytest PRIVATE runtime/src)
target_link_libraries(ps2gifrunawaytest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2gifrunawaytest PRIVATE synchronization)
endif()
# VIF1 holds a program started by MSCAL until the UNPACKs behind it are done, and PS2_VIF_DEFER=0 starts it at the MSCAL (public issue 69), no game
# needed: ninja ps2vifdefertest, run it twice (once with the argument off)
add_executable(ps2vifdefertest EXCLUDE_FROM_ALL tests/vif_defer.cpp)
target_include_directories(ps2vifdefertest PRIVATE runtime/src)
target_link_libraries(ps2vifdefertest PRIVATE ps2runtime)
if(WIN32)
    target_link_libraries(ps2vifdefertest PRIVATE synchronization)
endif()

if(PS2_GENERATED)
    if(PS2_GAME_LIB)
        add_library(ps2game STATIC IMPORTED)
        set_target_properties(ps2game PROPERTIES IMPORTED_LOCATION "${PS2_GAME_LIB}")
        target_link_libraries(ps2game INTERFACE ps2runtime)
    else()
        file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
        add_library(ps2game STATIC ${PS2_UNITS})
        # a unit that crashed the compiler is built with lower optimisation (scripts/build_units.sh); no list, no change
        include("${CMAKE_SOURCE_DIR}/cmake/lowopt.cmake")
        ps2_lowopt_apply(ps2game)
        target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
        target_link_libraries(ps2game PUBLIC ps2runtime)
        target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
        at1_apply_player_optimization(ps2game)
    endif()

    add_executable(ps2run host/main.cpp host/crash.cpp)  # crash.cpp: the lines a crash writes to the log
    at1_apply_player_optimization(ps2run)
    target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
    if(NOT WIN32)
        # Native crash/profiler symbol lookup uses dladdr.
        target_link_libraries(ps2run PRIVATE ${CMAKE_DL_LIBS})
    endif()
    if(WIN32)
        set(PS2_EMBEDDED_PLAYER_SOURCE ""
            CACHE FILEPATH "Source of the embedded Ar tonelico Windows entry")
        if(NOT PS2_EMBEDDED_PLAYER_SOURCE)
            set(PS2_EMBEDDED_PLAYER_SOURCE "${AT1_NATIVE_SOURCE_DIR}/port_launcher.cpp")
        endif()
        if(NOT EXISTS "${PS2_EMBEDDED_PLAYER_SOURCE}")
            message(FATAL_ERROR "The native Windows player requires its embedded entrypoint source")
        endif()
        target_sources(ps2run PRIVATE "${PS2_EMBEDDED_PLAYER_SOURCE}")
        target_compile_definitions(ps2run PRIVATE AT1_EMBEDDED_PLAYER)
        target_link_libraries(ps2run PRIVATE bcrypt shell32 user32)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
    elseif(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile_win.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
        target_link_libraries(ps2run PRIVATE winmm)
    endif()
    if(WIN32)
        # Keep the production stack reserve; the former overflow-reproduction
        # configuration is not a second player build.
        target_link_options(ps2run PRIVATE -Wl,--stack,16777216)
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/sdl2")
        set(SDL2_NO_MWINDOWS ON)
    endif()
    find_package(SDL2 REQUIRED)
    if(SDL2_FOUND)
        target_sources(ps2run PRIVATE host/window.cpp host/keymap.cpp host/quickmenu.cpp host/stretch.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_WINDOW)
        target_link_libraries(ps2run PRIVATE SDL2::SDL2)
        if(WIN32)
            add_custom_command(TARGET ps2run POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:ps2run>)
            # Microsoft's shader compiler for Direct3D 12 (scripts/fetch_dxc.sh): used when the two DLLs sit next to ps2run.exe,
            # FXC otherwise. Not shipped with the source: each PC downloads it.
            foreach(dxc_dll dxcompiler.dll dxil.dll)
                if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/dxc/${dxc_dll}")
                    add_custom_command(TARGET ps2run POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/dxc/${dxc_dll}" $<TARGET_FILE_DIR:ps2run>)
                endif()
            endforeach()
            # A window (GUI) program, so a double-click or a shortcut opens no console window (-mwindows; SDL2_NO_MWINDOWS above
            # keeps SDL's own package from adding it). The entry point still reaches main() in host/main.cpp, which gives stdout
            # and stderr back: a pipe or file of the parent as it is, else the console of the parent, else NUL.
            set_target_properties(ps2run PROPERTIES WIN32_EXECUTABLE ON)
        endif()
        # the game controller path tested with SDL's virtual controllers, no game needed: ninja -C build/native-<game> ps2padtest
        add_executable(ps2padtest EXCLUDE_FROM_ALL host/pad_test.cpp host/window.cpp host/keymap.cpp host/quickmenu.cpp host/stretch.cpp)
        target_include_directories(ps2padtest PRIVATE runtime/src)
        target_link_libraries(ps2padtest PRIVATE ps2runtime SDL2::SDL2)
    endif()
endif()

# Preserve the exact rounding/order contract of the imported IPU transform.
set_source_files_properties(runtime/src/ipu/idct.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
