# Optional qualification host. No game-derived source is part of this target.
add_library(at1_native_irx_host STATIC
    runtime/native/compiled_libraries.cpp
    runtime/native/host_services.cpp
    runtime/audio/libsd.cpp
    runtime/audio/mixer.cpp
    runtime/audio/port_stream.cpp)
target_include_directories(at1_native_irx_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(at1_native_irx_host PUBLIC cxx_std_20)
# Preserve upstream mixer arithmetic policy before any later PCM qualification.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(at1_native_irx_host PRIVATE -ffp-contract=off)
endif()
