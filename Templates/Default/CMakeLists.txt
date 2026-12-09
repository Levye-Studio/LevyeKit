cmake_minimum_required(VERSION 3.20)

project(
    {{PROJECT_TARGET}}
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Generate compiler commands for clangd and other language servers.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Single-configuration generators need a default; VS chooses at build time.
if(WIN32 AND NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# LevyeKit checkout used to create this project.
set(
    LEVYE_ROOT
    "{{LEVYE_ROOT}}"
)

if(NOT EXISTS "${LEVYE_ROOT}/CMakeLists.txt")
    message(
        FATAL_ERROR
        "LevyeKit could not be found at: ${LEVYE_ROOT}"
    )
endif()

# Generated projects only need the LevyeKit framework itself.
# Examples and development tools belong to the framework repository.
set(
    LEVYE_BUILD_EXAMPLES
    OFF
    CACHE BOOL ""
    FORCE
)

set(
    LEVYE_BUILD_TOOLS
    OFF
    CACHE BOOL ""
    FORCE
)

# ---------------------------------------------------------
# Optional LevyeKit modules
# ---------------------------------------------------------

# Read [modules] from levye.project into the effective CMake cache.
# LevyeKit also includes this helper for projects made from older templates.
include("${LEVYE_ROOT}/cmake/LevyeProjectModules.cmake")

message(STATUS "LevyeKit serialization: ${LEVYE_WITH_SERIALIZATION}")
message(STATUS "LevyeKit ImGui: ${LEVYE_WITH_IMGUI}")
message(STATUS "LevyeKit Animation: ${LEVYE_WITH_ANIMATION}")
message(STATUS "LevyeKit Physics: ${LEVYE_WITH_PHYSICS}")

add_subdirectory(
    "${LEVYE_ROOT}"
    "${CMAKE_BINARY_DIR}/LevyeKit"
)

# ---------------------------------------------------------
# Reloadable game module
# ---------------------------------------------------------

# Core game module source.
set(LEVYE_GAME_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/Game.cpp"
)

# Additional sources managed by levye generate.
include(
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/CMakeLists.txt"
    OPTIONAL
)

if(LEVYE_WITH_ANDROID)
    add_library(${PROJECT_NAME}Android SHARED
        "${LEVYE_ROOT}/Platforms/Android/AndroidMain.cpp"
        ${LEVYE_GAME_SOURCES})
    target_include_directories(${PROJECT_NAME}Android PRIVATE
        "${LEVYE_ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    target_link_libraries(${PROJECT_NAME}Android PRIVATE LevyeKit)
   
    target_link_options(${PROJECT_NAME}Android PRIVATE "LINKER:-z,max-page-size=16384")
    get_filename_component(LEVYE_BUILD_NAME "${CMAKE_BINARY_DIR}" NAME)
    set_target_properties(${PROJECT_NAME}Android PROPERTIES
        OUTPUT_NAME main
        LIBRARY_OUTPUT_DIRECTORY
            "${CMAKE_CURRENT_SOURCE_DIR}/Targets/${LEVYE_BUILD_NAME}/lib")
    target_link_options(raylib PRIVATE "LINKER:-z,max-page-size=16384")
    return()
endif()

add_library(
    Game
    SHARED
    ${LEVYE_GAME_SOURCES}
)

target_include_directories(
    Game
    PRIVATE
        "${LEVYE_ROOT}"
)

target_link_libraries(
    Game
    PRIVATE
        raylib
)

if(LEVYE_WITH_IMGUI)
    target_link_libraries(
        Game

        PRIVATE
            LevyeDearImGui
    )

    target_compile_definitions(
        Game

        PRIVATE
            LEVYE_WITH_IMGUI=1
    )
endif()

if(LEVYE_WITH_SERIALIZATION)
    target_compile_definitions(Game PRIVATE LEVYE_WITH_SERIALIZATION=1)
endif()

if(LEVYE_WITH_ANIMATION)
    target_compile_definitions(Game PRIVATE LEVYE_WITH_ANIMATION=1)
endif()

if(LEVYE_WITH_PHYSICS)
    target_compile_definitions(Game PRIVATE LEVYE_WITH_PHYSICS=1)
endif()

# ---------------------------------------------------------
# Game host executable
# ---------------------------------------------------------

add_executable(
    {{PROJECT_TARGET}}
    Source/Main.cpp
)

target_include_directories(
    {{PROJECT_TARGET}}
    PRIVATE
        "${LEVYE_ROOT}"
)

target_link_libraries(
    {{PROJECT_TARGET}}
    PRIVATE
        LevyeKit
)

# ---------------------------------------------------------
# Output directories
# ---------------------------------------------------------

get_filename_component(
    LEVYE_BUILD_NAME
    "${CMAKE_BINARY_DIR}"
    NAME
)

set(
    LEVYE_OUTPUT_DIR
    "${CMAKE_SOURCE_DIR}/Targets/${LEVYE_BUILD_NAME}"
)

set(LEVYE_TARGET_DIRECTORY "${LEVYE_OUTPUT_DIR}")

set_target_properties(
    Game
    PROPERTIES
        PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY
        "${LEVYE_TARGET_DIRECTORY}/lib"
)

if(WIN32)
    set_target_properties(Game PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${LEVYE_TARGET_DIRECTORY}/lib"
        ARCHIVE_OUTPUT_DIRECTORY "${LEVYE_TARGET_DIRECTORY}/lib")
endif()

set_target_properties(
    {{PROJECT_TARGET}}
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
        "${LEVYE_TARGET_DIRECTORY}/bin"
)

# LEVYE_WINDOWS_MULTI_CONFIG_OUTPUT_BEGIN
if(WIN32 AND CMAKE_CONFIGURATION_TYPES)
    include("${LEVYE_ROOT}/cmake/LevyeWindowsDesktopOutput.cmake")
    levye_windows_desktop_output(${PROJECT_NAME} Game)
endif()
# LEVYE_WINDOWS_MULTI_CONFIG_OUTPUT_END

# Deploy raylib's shared library beside the game executable.
# Windows requires runtime DLL dependencies to be discoverable
# when the executable starts.
if(WIN32)
    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:raylib>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMENT "Copying raylib runtime DLL"
        VERBATIM
    )
endif()

if(WIN32 AND LEVYE_WITH_IMGUI)
    # The host needs the Dear ImGui DLL when the application starts.
    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:LevyeDearImGui>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMENT "Copying Dear ImGui runtime DLL"
        VERBATIM
    )

    # Game.dll is loaded dynamically from Targets/<Config>/lib.
    # Keep the dependency there too so the game module can resolve it
    # independently of the host executable's location.
    add_custom_command(
        TARGET Game
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:LevyeDearImGui>
            $<TARGET_FILE_DIR:Game>
        COMMENT "Copying Dear ImGui runtime DLL for Game"
        VERBATIM
    )
endif()
