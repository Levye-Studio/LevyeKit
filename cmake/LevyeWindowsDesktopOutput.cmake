# Windows multi-configuration output policy. Single-configuration and other
# platforms retain their existing Build/<name> -> Targets/<name> mapping.
include_guard(GLOBAL)

function(levye_windows_output_root result directory)
    if(WIN32 AND CMAKE_CONFIGURATION_TYPES)
        get_filename_component(build_name "${CMAKE_BINARY_DIR}" NAME)
        if(build_name IN_LIST CMAKE_CONFIGURATION_TYPES)
            # CLI build trees are named Debug/Release. Keep alternate configs
            # in their matching Targets directory, including dependency DLLs.
            get_filename_component(parent "${directory}" DIRECTORY)
            set(directory "${parent}/$<CONFIG>")
        endif()
    endif()
    set(${result} "${directory}" PARENT_SCOPE)
endfunction()

function(levye_windows_desktop_output host game)
    if(NOT WIN32 OR NOT CMAKE_CONFIGURATION_TYPES)
        return()
    endif()
    levye_windows_output_root(output "${LEVYE_TARGET_DIRECTORY}")
    foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
        string(TOUPPER "${config}" upper)
        set_target_properties(${host} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${upper} "${output}/bin"
            LIBRARY_OUTPUT_DIRECTORY_${upper} "${output}/lib"
            ARCHIVE_OUTPUT_DIRECTORY_${upper} "${output}/lib"
            PDB_OUTPUT_DIRECTORY_${upper} "${output}/bin")
        set_target_properties(${game} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${upper} "${output}/lib"
            LIBRARY_OUTPUT_DIRECTORY_${upper} "${output}/lib"
            ARCHIVE_OUTPUT_DIRECTORY_${upper} "${output}/lib"
            PDB_OUTPUT_DIRECTORY_${upper} "${output}/lib")
    endforeach()
endfunction()
