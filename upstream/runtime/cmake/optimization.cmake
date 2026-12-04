# Player optimization only. Translators and external SDL/native Vulkan archives keep
# their own build configuration. Never change floating-point or CPU ISA policy.
include_guard(GLOBAL)

set(AT1_LTO "off" CACHE STRING "Player link-time optimization: off or thin")
set_property(CACHE AT1_LTO PROPERTY STRINGS off thin)
set(AT1_PGO_GENERATE "" CACHE PATH "Persistent output directory for LLVM training profiles")
set(AT1_PGO_USE "" CACHE FILEPATH "Merged LLVM instrumentation profile")
set(AT1_PGO_SHA256 "" CACHE STRING "Expected SHA256 of the merged profile, supplied by build driver")

if(NOT AT1_LTO MATCHES "^(off|thin)$")
    message(FATAL_ERROR "AT1_LTO must be off or thin")
endif()
if(AT1_PGO_GENERATE AND AT1_PGO_USE)
    message(FATAL_ERROR "PGO generation and use are mutually exclusive")
endif()
if(AT1_PGO_SHA256 AND NOT AT1_PGO_USE)
    message(FATAL_ERROR "AT1_PGO_SHA256 requires AT1_PGO_USE")
endif()
if(NOT AT1_LTO STREQUAL "off" OR AT1_PGO_GENERATE OR AT1_PGO_USE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "Player ThinLTO/PGO requires Clang and its matching LLVM tools")
    endif()
endif()

set(_at1_opt_compile)
set(_at1_opt_link)
if(AT1_LTO STREQUAL "thin")
    list(APPEND _at1_opt_compile -flto=thin)
    list(APPEND _at1_opt_link -flto=thin)
endif()
if(AT1_PGO_GENERATE)
    # LLVM's IR instrumentation enables compatible-run merging by default.
    # Atomic counters cover the render/audio workers as well as the game thread.
    set(_at1_profile_flag "-fprofile-generate=${AT1_PGO_GENERATE}")
    list(APPEND _at1_opt_compile "${_at1_profile_flag}" -fprofile-update=atomic)
    list(APPEND _at1_opt_link "${_at1_profile_flag}")
elseif(AT1_PGO_USE)
    if(NOT EXISTS "${AT1_PGO_USE}" OR IS_DIRECTORY "${AT1_PGO_USE}")
        message(FATAL_ERROR "AT1_PGO_USE must name a merged LLVM profile file")
    endif()
    file(SHA256 "${AT1_PGO_USE}" _at1_profile_hash)
    if(AT1_PGO_SHA256 AND NOT AT1_PGO_SHA256 STREQUAL _at1_profile_hash)
        message(FATAL_ERROR "PGO profile SHA256 differs from the build input binding")
    endif()
    # Direct CMake users also get a rebuild if a profile changes in place:
    # reconfigure observes it and this harmless definition changes object flags.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AT1_PGO_USE}")
    # IR PGO (our -fprofile-generate) reports CFG hash mismatches through
    # Clang's backend diagnostic group, not the frontend PGO warning groups.
    list(APPEND _at1_opt_compile "-fprofile-use=${AT1_PGO_USE}"
         -Werror=backend-plugin -Werror=profile-instr-out-of-date -Werror=profile-instr-unprofiled
         "-DAT1_PGO_PROFILE_SHA256=${_at1_profile_hash}")
    list(APPEND _at1_opt_link "-fprofile-use=${AT1_PGO_USE}")
endif()

if(_at1_opt_compile)
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    cmake_push_check_state(RESET)
    # Check a real compile and link, including the profiling runtime. Some
    # Clang-compatible drivers accept profiling flags but silently ignore them.
    set(_at1_probe_source "int main() { return 0; }")
    if(AT1_PGO_GENERATE)
        set(_at1_probe_source "extern \"C\" int __llvm_profile_write_file();\nint main() { return __llvm_profile_write_file(); }")
    endif()
    set(_at1_probe_flags ${_at1_opt_compile})
    list(REMOVE_ITEM _at1_probe_flags
         -Werror=backend-plugin -Werror=profile-instr-out-of-date -Werror=profile-instr-unprofiled)
    set(CMAKE_REQUIRED_FLAGS "")
    foreach(_at1_flag IN LISTS _at1_probe_flags)
        string(APPEND CMAKE_REQUIRED_FLAGS " \"${_at1_flag}\"")
    endforeach()
    set(CMAKE_REQUIRED_LINK_OPTIONS ${_at1_opt_link})
    string(SHA256 _at1_probe_id "${CMAKE_CXX_COMPILER};${CMAKE_CXX_COMPILER_VERSION};${CMAKE_REQUIRED_FLAGS};${CMAKE_REQUIRED_LINK_OPTIONS}")
    set(_at1_probe_name "AT1_OPTIMIZATION_LINK_${_at1_probe_id}")
    check_cxx_source_compiles("${_at1_probe_source}" ${_at1_probe_name})
    if(NOT ${_at1_probe_name})
        message(FATAL_ERROR "The selected compiler/linker cannot build the requested player ThinLTO/PGO configuration; see CMake's configure log")
    endif()
    if(AT1_PGO_USE)
        # A driver that ignores -fprofile-use must not label an ordinary
        # binary as PGO. A genuine implementation rejects this malformed input.
        set(_at1_bad_profile "${CMAKE_BINARY_DIR}/CMakeFiles/at1-invalid-profile.profdata")
        file(WRITE "${_at1_bad_profile}" "not an LLVM indexed profile\n")
        set(CMAKE_REQUIRED_FLAGS "-fprofile-use=\"${_at1_bad_profile}\"")
        set(CMAKE_REQUIRED_LINK_OPTIONS)
        set(_at1_ignore_name "AT1_IGNORES_PGO_${_at1_probe_id}")
        check_cxx_source_compiles("int main() { return 0; }" ${_at1_ignore_name})
        if(${_at1_ignore_name})
            message(FATAL_ERROR "The compiler ignores LLVM profile input; PGO is unavailable with this driver")
        endif()
    endif()
    cmake_pop_check_state()
endif()

function(at1_apply_player_optimization target)
    if(_at1_opt_compile)
        target_compile_options(${target} PRIVATE ${_at1_opt_compile})
        target_link_options(${target} PRIVATE ${_at1_opt_link})
    endif()
endfunction()
