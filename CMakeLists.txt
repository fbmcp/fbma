# Author: Ioannis Brant-Ioannidis

cmake_minimum_required(VERSION 3.24)

project(fbma
  VERSION 4.0.0
  DESCRIPTION "Fast bare metal web API reader"
  LANGUAGES C CXX)

option(FBMA_BUILD_TESTS "Build the GoogleTest unit tests" ${PROJECT_IS_TOP_LEVEL})
option(FBMA_BUILD_BENCH "Build the benchmark harness" ${PROJECT_IS_TOP_LEVEL})
option(FBMA_BUILD_SHARED "Also build the shared library" ON)
option(FBMA_LTO "Enable link-time optimisation in release builds" ON)
set(FBMA_BUILD_FUZZERS OFF)
string(TIMESTAMP FBMA_BUILD_EPOCH_DEFAULT "%s" UTC)
set(FBMA_BUILD_EPOCH "${FBMA_BUILD_EPOCH_DEFAULT}" CACHE STRING
  "UTC build epoch seconds for license clock-skew floor")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(cmake/FbmaFlags.cmake)
include(cmake/FbmaHardening.cmake)
include(cmake/Pcre2.cmake)

# ---------------------------------------------------------------------------
# libcurl. 7.85 has CURLOPT_PROTOCOLS_STR, which fbma uses to allow only
# the URL's own scheme on every request.
# ---------------------------------------------------------------------------
find_package(CURL 7.85 REQUIRED)
message(STATUS "fbma: libcurl ${CURL_VERSION_STRING}")
include(cmake/Simdjson.cmake)

# ---------------------------------------------------------------------------
# Library sources.
# ---------------------------------------------------------------------------
set(FBMA_SOURCES
  src/capi/fbma_c.cc
  src/core/names.cc
  src/core/time.cc
  src/engine/filter.cc
  src/engine/filter_compile.cc
  src/engine/regex.cc
  src/engine/cursor.cc
  src/engine/json_records.cc
  src/engine/session.cc
  src/http/client.cc
  src/license/ed25519_verify.cc
  src/license/license.cc
)
# Compiled once, reused by the static and the shared library.
add_library(fbma_objects OBJECT ${FBMA_SOURCES})
target_include_directories(fbma_objects PRIVATE
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_SOURCE_DIR})
target_compile_definitions(fbma_objects PRIVATE
  FBMA_BUILDING_LIBRARY
  FBMA_BUILD_EPOCH=${FBMA_BUILD_EPOCH})
target_link_libraries(fbma_objects PRIVATE CURL::libcurl fbma_simdjson)
fbma_set_library_flags(fbma_objects)
set_source_files_properties(
  src/license/license.cc
  src/license/ed25519_verify.cc
  PROPERTIES COMPILE_OPTIONS "${FBMA_OBFUSCATE_FLAGS}")
fbma_use_pcre2(fbma_objects PRIVATE)

find_package(Threads REQUIRED)

# Tests and benchmarks also include internal headers from src/.
function(fbma_add_library name kind)
  add_library(${name} ${kind} $<TARGET_OBJECTS:fbma_objects>
              $<TARGET_OBJECTS:fbma_simdjson>)
  target_include_directories(${name} PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>)
  target_link_libraries(${name} PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
  target_link_libraries(${name} PUBLIC CURL::libcurl)
  if(FBMA_PCRE2_FOUND)
    target_link_libraries(${name} PUBLIC ${FBMA_PCRE2_LIBRARY})
  endif()
  fbma_set_link_flags(${name})
endfunction()

fbma_add_library(fbma STATIC)
add_library(fbma::fbma ALIAS fbma)
if(WIN32)
  set_target_properties(fbma PROPERTIES OUTPUT_NAME fbma_static)
endif()

if(FBMA_BUILD_SHARED)
  fbma_add_library(fbma_shared SHARED)
  fbma_hide_pcre2_symbols(fbma_shared)
  target_compile_definitions(fbma_shared INTERFACE FBMA_SHARED)
  set_target_properties(fbma_shared PROPERTIES
    OUTPUT_NAME fbma
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})
  add_library(fbma::fbma_shared ALIAS fbma_shared)
endif()

# ---------------------------------------------------------------------------
# Install layout: include/fbma/*.h, lib/, bin/.
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
install(DIRECTORY include/fbma DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS fbma ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(FBMA_BUILD_SHARED)
  install(TARGETS fbma_shared
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
install(FILES LICENSE DESTINATION .)

# ---------------------------------------------------------------------------
# Tests and benchmarks.
# ---------------------------------------------------------------------------
if(FBMA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
if(FBMA_BUILD_BENCH)
  add_subdirectory(bench)
endif()
