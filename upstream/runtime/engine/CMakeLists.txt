cmake_minimum_required(VERSION 3.20)
project(ArTonelicoEngine LANGUAGES CXX)

if(NOT TARGET PS2::Headers)
    set(PS2_RUNTIME_ROOT "${CMAKE_CURRENT_LIST_DIR}/../core" CACHE PATH "PS2NativeRuntime checkout")
    include("${PS2_RUNTIME_ROOT}/cmake/PS2NativeRuntime.cmake")
endif()

# The native player embeds these same objects in its runtime archive.
add_library(at1_engine_objects OBJECT event.cpp effect_projection.cpp)
ps2_attach_sprite_geometry(at1_engine_objects)
target_link_libraries(at1_engine_objects PUBLIC PS2::Headers)
target_include_directories(at1_engine_objects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
at1_apply_player_optimization(at1_engine_objects)
add_library(at1_engine STATIC)
target_link_libraries(at1_engine PUBLIC at1_engine_objects)
