cmake_minimum_required(VERSION 3.10)

if(DEFINED CROSS_TOOLCHAIN_PREFIX AND NOT "${CROSS_TOOLCHAIN_PREFIX}" STREQUAL "")
  set(CMAKE_C_COMPILER "${CROSS_TOOLCHAIN_PREFIX}gcc")
  set(CMAKE_CXX_COMPILER "${CROSS_TOOLCHAIN_PREFIX}g++")
endif()

project(penmesh C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 11)
add_compile_definitions(_GNU_SOURCE)
add_compile_options(-Wall -Wextra -Werror=return-type)

add_library(penmesh_core STATIC
  src/core/frame.c
  src/core/identity.c
  src/core/route.c)
target_include_directories(penmesh_core PUBLIC src/core)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(penmeshd
    src/penmeshd/main.c
    src/penmeshd/radio.c
    src/penmeshd/tun.c
    src/penmeshd/mesh.c
    src/penmeshd/ipc.c)
  target_include_directories(penmeshd PRIVATE src/penmeshd)
  target_link_libraries(penmeshd PRIVATE penmesh_core pthread)
  add_executable(penmeshctl src/penmeshd/ctl.c)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/iot-miniapp-sdk/include")
  file(GLOB_RECURSE JQUTIL_SOURCES iot-miniapp-sdk/src/*.cpp)
  list(FILTER JQUTIL_SOURCES EXCLUDE REGEX "/\\._[^/]+$")
  add_library(jsapi_penmesh SHARED
    ${JQUTIL_SOURCES}
    src/jsapi_penmesh/JSPenMesh.cpp
    src/jsapi_penmesh/JSPenMeshModule.cpp)
  target_include_directories(jsapi_penmesh PRIVATE
    iot-miniapp-sdk/include src/jsapi_penmesh)
  target_link_libraries(jsapi_penmesh PRIVATE pthread)
  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_link_options(jsapi_penmesh PRIVATE -Wl,-undefined,dynamic_lookup)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(jsapi_penmesh PRIVATE -Wl,-unresolved-symbols=ignore-all)
  endif()
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(penmesh_tests tests/test_core.c)
  target_link_libraries(penmesh_tests PRIVATE penmesh_core)
  add_test(NAME penmesh_core COMMAND penmesh_tests)
endif()
