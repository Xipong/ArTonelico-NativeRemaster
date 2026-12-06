foreach(member IN LISTS members)
    string(REGEX REPLACE "^assets/" "" relative "${member}")
    configure_file("${asset_dir}/${relative}" "${destination}/${member}" COPYONLY)
endforeach()
