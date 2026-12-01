
# Apply Android-specific raylib compatibility corrections without
# modifying the shared upstream dependency cache.

function(levye_patch_raylib_file path original replacement)
    file(READ "${path}" content)

    string(FIND "${content}" "${replacement}" patched_position)

    # Already patched: nothing to do.
    if(NOT patched_position EQUAL -1)
        return()
    endif()

    string(FIND "${content}" "${original}" original_position)

    if(original_position EQUAL -1)
        message(FATAL_ERROR
            "Unsupported raylib implementation: ${path}")
    endif()

    string(REPLACE
        "${original}"
        "${replacement}"
        content "${content}")

    file(WRITE "${path}" "${content}")
endfunction()

function(levye_prepare_android_raylib source_dir output_var)
    set(patched_dir
        "${CMAKE_BINARY_DIR}/_deps/levye-raylib-android")

    # FetchContent may retain the prepared source directory
    # during subsequent CMake configurations.
    get_filename_component(source_path
        "${source_dir}" REALPATH)

    get_filename_component(patched_path
        "${patched_dir}" REALPATH)

    # Never copy the prepared source directory onto itself.
    if(NOT "${source_path}" STREQUAL "${patched_path}")
        file(MAKE_DIRECTORY "${patched_dir}")

        file(COPY "${source_dir}/"
            DESTINATION "${patched_dir}"
            PATTERN ".git" EXCLUDE)
    endif()

    # Request the EGL context matching the compiled backend.
    levye_patch_raylib_file(
        "${patched_dir}/src/platforms/rcore_android.c"
        "EGL_CONTEXT_CLIENT_VERSION, 2,"
        "EGL_CONTEXT_CLIENT_VERSION, (rlGetVersion() == RL_OPENGL_ES_30) ? 3 : 2,"
    )

    # Link against the Android OpenGL ES 3 library.
    levye_patch_raylib_file(
        "${patched_dir}/cmake/LibraryConfigurations.cmake"
        "set(LIBS_PRIVATE log android EGL GLESv2 OpenSLES atomic c)"
        "set(LIBS_PRIVATE log android EGL GLESv3 OpenSLES atomic c)"
    )

    set(${output_var} "${patched_dir}" PARENT_SCOPE)

    message(STATUS
        "LevyeKit: Android OpenGL ES 3 compatibility enabled")
endfunction()
