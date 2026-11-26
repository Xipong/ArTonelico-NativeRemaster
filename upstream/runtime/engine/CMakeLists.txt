cmake_minimum_required(VERSION 3.20)
project(ArTonelicoEngine LANGUAGES CXX)

include("${CMAKE_CURRENT_LIST_DIR}/../cmake/optimization.cmake")

# The native player embeds these same objects in its runtime archive.
add_library(at1_engine_objects OBJECT event.cpp scene_motion.cpp effect_wave.cpp hse_geometry.cpp effect_projection.cpp)
target_compile_features(at1_engine_objects PUBLIC cxx_std_20)
target_include_directories(at1_engine_objects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
at1_apply_player_optimization(at1_engine_objects)
add_library(at1_engine STATIC)
target_link_libraries(at1_engine PUBLIC at1_engine_objects)
