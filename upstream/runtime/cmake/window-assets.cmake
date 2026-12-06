# The SDL host resolves these files from its executable directory. This target
# also restores a deleted member when an otherwise up-to-date player is built.
set(font_catalog "${AT1_PLAYER_ASSETS}/fonts/profiles.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${font_catalog}")
file(READ "${font_catalog}" catalog)
string(JSON count LENGTH "${catalog}" profiles)
math(EXPR last "${count} - 1")

set(window_assets assets/fonts/profiles.json)
foreach(index RANGE ${last})
    foreach(field IN ITEMS file license_file copyright_file)
        string(JSON path ERROR_VARIABLE err GET "${catalog}" profiles ${index} ${field})
        if(err AND field STREQUAL "copyright_file")
            continue()
        elseif(err)
            message(FATAL_ERROR "${font_catalog}: ${err}")
        endif()
        if(NOT path MATCHES "^assets/fonts/([A-Za-z0-9_-]+/)*[A-Za-z0-9_-]+[.](ttf|txt)$")
            message(FATAL_ERROR "${font_catalog}: invalid resource path '${path}'")
        endif()
        list(APPEND window_assets "${path}")
    endforeach()
    string(JSON pin GET "${catalog}" profiles ${index} sha256)
    list(APPEND font_pins "${pin}")
endforeach()
if(NOT WIN32)
    list(JOIN font_pins "/" pins)
    target_compile_definitions(ps2runtime PRIVATE AT1_PC_FONT_SHA256="${pins}")
endif()

foreach(size IN ITEMS 32 48 64)
    list(APPEND window_assets "assets/cursors/at1-crystal-${size}.rgba")
endforeach()
list(REMOVE_DUPLICATES window_assets)
add_custom_target(at1_window_assets
    COMMAND ${CMAKE_COMMAND}
        "-Dasset_dir=${AT1_PLAYER_ASSETS}" "-Ddestination=$<TARGET_FILE_DIR:ps2run>"
        "-Dmembers=${window_assets}" -P "${CMAKE_CURRENT_LIST_DIR}/copy-window-assets.cmake"
    VERBATIM)
add_dependencies(ps2run at1_window_assets)
