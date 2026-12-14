# Author: Ioannis Brant-Ioannidis

# Compiler and linker flags shared by all fbma targets.

set(FBMA_SANITIZE "" CACHE STRING "Sanitizer build: '', 'address' or 'thread'")
set_property(CACHE FBMA_SANITIZE PROPERTY STRINGS "" address thread)

# Sanitizers must apply to every target (library, tests, GoogleTest).
if(FBMA_SANITIZE STREQUAL "address")
  if(MSVC)
    add_compile_options(/fsanitize=address)
  else()
    # The vptr check needs RTTI in every object, but the library is built
    # with -fno-rtti, so polymorphic types shared with the (RTTI) client,
    # such as std::function and shared_ptr control blocks, give false
    # reports. Every other UBSan check stays on.
    add_compile_options(-fsanitize=address,undefined -fno-sanitize=vptr
                        -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined -fno-sanitize=vptr)
  endif()
elseif(FBMA_SANITIZE STREQUAL "thread")
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
elseif(NOT FBMA_SANITIZE STREQUAL "")
  message(FATAL_ERROR "Unknown FBMA_SANITIZE value: ${FBMA_SANITIZE}")
endif()

# Fuzzing: coverage instrumentation for everything; the fuzz targets add
# the libFuzzer runtime when they link (FBMA_FUZZER_LINK).
if(FBMA_BUILD_FUZZERS)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    # Apple clang ships no libFuzzer runtime. Instrument with its coverage
    # flags and link the runtime of Homebrew LLVM (brew install llvm),
    # together with the libc++ that runtime was built against.
    file(GLOB FBMA_FUZZER_RUNTIME
      /opt/homebrew/opt/llvm/lib/clang/*/lib/darwin/libclang_rt.fuzzer_osx.a)
    if(NOT FBMA_FUZZER_RUNTIME)
      message(FATAL_ERROR "libFuzzer runtime not found: brew install llvm")
    endif()
    list(GET FBMA_FUZZER_RUNTIME 0 FBMA_FUZZER_RUNTIME)
    add_compile_options(
      -fsanitize-coverage=inline-8bit-counters,pc-table,trace-cmp)
    set(FBMA_FUZZER_LINK ${FBMA_FUZZER_RUNTIME}
      -L/opt/homebrew/opt/llvm/lib/c++
      -Wl,-rpath,/opt/homebrew/opt/llvm/lib/c++)
  else()
    add_compile_options(-fsanitize=fuzzer-no-link)
    set(FBMA_FUZZER_LINK -fsanitize=fuzzer)
  endif()
endif()

if(FBMA_LTO AND FBMA_SANITIZE STREQUAL "")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT FBMA_IPO_SUPPORTED OUTPUT FBMA_IPO_ERROR)
endif()

# Flags for code that is part of the library itself. The core follows the
# Google style rules that also help speed: no exceptions and no RTTI.
function(fbma_set_library_flags target)
  set_target_properties(${target} PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  if(MSVC)
    target_compile_options(${target} PRIVATE
      /W4 /permissive- /Zc:__cplusplus /utf-8 /EHs-c- /GR-
      $<$<CONFIG:Release,RelWithDebInfo>:/O2 /Oi /Ob3>)
    target_compile_definitions(${target} PRIVATE
      _HAS_EXCEPTIONS=0 NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
      -fno-exceptions -fno-rtti
      $<$<CONFIG:Release,RelWithDebInfo>:-O3>)
  endif()
  fbma_set_ipo(${target})
endfunction()

if(NOT MSVC AND NOT APPLE)
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-fno-semantic-interposition" FBMA_HAS_NO_SEMANTIC_INTERPOSITION)
endif()

set(FBMA_OBFUSCATE_FLAGS "")
if(MSVC)
  list(APPEND FBMA_OBFUSCATE_FLAGS /Oi /Ob1)
else()
  list(APPEND FBMA_OBFUSCATE_FLAGS -O3 -fomit-frame-pointer -ffunction-sections -fdata-sections)
  if(FBMA_HAS_NO_SEMANTIC_INTERPOSITION)
    list(APPEND FBMA_OBFUSCATE_FLAGS -fno-semantic-interposition)
  endif()
endif()

function(fbma_set_link_flags target)
  fbma_set_ipo(${target})
  if(MSVC)
    target_link_options(${target} PRIVATE
      $<$<CONFIG:Release>:/DEBUG:NONE /OPT:REF /OPT:ICF>)
  elseif(APPLE)
    target_link_options(${target} PRIVATE
      $<$<CONFIG:Release>:-Wl,-x -Wl,-S -Wl,-dead_strip>)
  else()
    target_link_options(${target} PRIVATE
      $<$<CONFIG:Release>:-Wl,-s -Wl,--gc-sections>)
  endif()
endfunction()

function(fbma_set_ipo target)
  if(FBMA_IPO_SUPPORTED)
    set_target_properties(${target} PROPERTIES
      INTERPROCEDURAL_OPTIMIZATION_RELEASE ON
      INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
  endif()
endfunction()
