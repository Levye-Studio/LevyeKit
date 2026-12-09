cmake_minimum_required(VERSION 3.20)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/LevyeCache.cmake")
get_filename_component(web_cache "${LEVYE_TOOLS_CACHE}/web" ABSOLUTE)
# Reuse an existing Unix SDK only when no explicit cache selection was made.
if(NOT CMAKE_HOST_WIN32 AND "$ENV{LEVYE_DEPENDENCY_CACHE}" STREQUAL ""
   AND "$ENV{XDG_CACHE_HOME}" STREQUAL "" AND NOT "$ENV{HOME}" STREQUAL ""
   AND NOT EXISTS "${web_cache}/emsdk-4.0.20"
   AND EXISTS "$ENV{HOME}/.levye/tools/web/emsdk-4.0.20/.levye-system-python-ready")
    set(web_cache "$ENV{HOME}/.levye/tools/web")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${web_cache}")
