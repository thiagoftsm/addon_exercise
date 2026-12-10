# SPDX-License-Identifier: GPL-3.0-or-later AND Apache-2.0
# Copyright (C) 2026 Thiago Marques
# Based on CMakeLists.txt from https://github.com/holepunchto/bare-addon,
# Copyright 2024 Holepunch Inc, Apache-2.0 (see NOTICE and LICENSE-APACHE).

# Build for bare-addon-exercise. One file, two targets:
#
#   addon  The Bare native addon (binding.c and the libuv core
#          adde_core.c). Built by bare-make, as in the
#          holepunchto/bare-addon template:
#            npm install && npm run build   (or: ./addon-installer.sh --addon)
#
#   cli    The host tester addon_exercise (addon_exercise.c and the libuv
#          core adde_core.c),
#          linked against the system libuv. No npm or Bare needed:
#            cmake -S . -B build-cli -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON
#            cmake --build build-cli
#          or simply: ./addon-installer.sh --cli
#
# Options:
#   ADDE_BUILD_ADDON  build the Bare addon (default ON, needs node_modules)
#   ADDE_BUILD_CLI    build the host CLI (default OFF)
#   ADDE_WERROR       treat compiler warnings as errors (default ON)
#   ADDE_ANALYZER     add GCC's static analyzer, -fanalyzer (default OFF, slow)
#   ADDE_SANITIZE     build the CLI with AddressSanitizer (with LeakSanitizer
#                     where available) and UndefinedBehaviorSanitizer
#                     (default OFF). The addon uses bare-make's --sanitize.

# 3.20 is enough for the CLI. The range makes CMake 4.x apply the same policies
# as the template's cmake_minimum_required(VERSION 4.0).
cmake_minimum_required(VERSION 3.20...4.0)

option(ADDE_BUILD_ADDON "Build the Bare addon (needs npm install)" ON)
option(ADDE_BUILD_CLI "Build the host CLI against the system libuv" OFF)
option(ADDE_WERROR "Treat compiler warnings as errors" ON)
option(ADDE_ANALYZER "Compile with GCC's -fanalyzer (slow)" OFF)
option(ADDE_SANITIZE "Build the CLI with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(NOT ADDE_BUILD_ADDON AND NOT ADDE_BUILD_CLI)
  message(FATAL_ERROR "Nothing to build: enable ADDE_BUILD_ADDON and/or ADDE_BUILD_CLI")
endif()

# cmake-bare must be loaded before project(), as in the template.
if(ADDE_BUILD_ADDON)
  if(CMAKE_VERSION VERSION_LESS 4.0)
    message(FATAL_ERROR "The Bare addon needs CMake >= 4.0 (found ${CMAKE_VERSION})")
  endif()

  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/cmake-bare")
    message(FATAL_ERROR "cmake-bare not found: run 'npm install' first, or configure with -D ADDE_BUILD_ADDON=OFF")
  endif()

  find_package(cmake-bare REQUIRED PATHS node_modules/cmake-bare)
endif()

project(addon_exercise VERSION 0.1.0 LANGUAGES C)

# Strict warnings ------------------------------------------------------------
#
# Each flag is probed, so GCC and Clang get only what they support.

include(CheckCCompilerFlag)

set(adde_gnu_warnings
  -Wall
  -Wextra
  -Wpedantic
  -Wbad-function-cast
  -Wcast-align
  -Wcast-qual
  -Wcomma
  -Wconversion
  -Wdouble-promotion
  -Wduplicated-branches
  -Wduplicated-cond
  -Wfloat-equal
  -Wformat=2
  -Wformat-overflow=2
  -Wformat-security
  -Wformat-signedness
  -Wformat-truncation=2
  -Wimplicit-fallthrough
  -Winit-self
  -Wjump-misses-init
  -Wlogical-op
  -Wmissing-declarations
  -Wmissing-include-dirs
  -Wmissing-prototypes
  -Wmissing-variable-declarations
  -Wnested-externs
  -Wnull-dereference
  -Wold-style-definition
  -Wpointer-arith
  -Wredundant-decls
  -Wshadow
  -Wshift-overflow=2
  -Wsign-conversion
  -Wstrict-prototypes
  -Wstringop-overflow=4
  -Wswitch-default
  -Wswitch-enum
  -Wundef
  -Wuninitialized
  -Wunreachable-code
  -Wunused
  -Wvla
  -Wwrite-strings
  -Walloca
  -Warray-bounds=2
  -Wtrampolines
  -Werror=implicit-function-declaration
  -Werror=incompatible-pointer-types
  -Werror=int-conversion
  -Werror=return-type
  # js.h and libuv callbacks have fixed signatures: unused parameters are normal.
  -Wno-unused-parameter
)

#[[
Add the strict warning flags to `target`.

clang-cl and MSVC take the /W4 branch: for them -Wall means "every warning".
#]]
function(adde_target_warnings target)
  if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(${target} PRIVATE /W4)

    # Unused parameters: C4100 for MSVC, -Wunused-parameter for clang-cl.
    if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
      target_compile_options(${target} PRIVATE -Wno-unused-parameter)
    else()
      target_compile_options(${target} PRIVATE /wd4100)
    endif()

    if(ADDE_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()

    return()
  endif()

  foreach(flag IN LISTS adde_gnu_warnings)
    string(MAKE_C_IDENTIFIER "ADDE_HAS${flag}" var)
    check_c_compiler_flag(${flag} ${var})

    if(${var})
      target_compile_options(${target} PRIVATE ${flag})
    endif()
  endforeach()

  if(ADDE_ANALYZER)
    check_c_compiler_flag(-fanalyzer ADDE_HAS_fanalyzer)

    if(ADDE_HAS_fanalyzer)
      target_compile_options(${target} PRIVATE -fanalyzer)
    endif()
  endif()

  if(ADDE_WERROR)
    target_compile_options(${target} PRIVATE -Werror)
  endif()
endfunction()

# Sanitizers -----------------------------------------------------------------

#[[
Add AddressSanitizer and UndefinedBehaviorSanitizer to `target`, for both
compiling and linking.

Each flag is probed with a real compile and link, so a compiler or system
without one of the runtimes gets the others, and a warning says what is
missing. -fno-sanitize-recover=all makes the first report stop the program
with a non-zero exit code, so a test run cannot pass with a report in it.
LeakSanitizer comes with AddressSanitizer on Linux; it checks for leaks when
the program exits.
#]]
function(adde_target_sanitizers target)
  if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(WARNING "ADDE_SANITIZE: not supported with MSVC or clang-cl; building without sanitizers")
    return()
  endif()

  set(adde_sanitize_flags
    -fsanitize=address
    -fsanitize=undefined
    -fno-sanitize-recover=all
    -fno-omit-frame-pointer
  )

  set(adde_enabled "")

  foreach(flag IN LISTS adde_sanitize_flags)
    string(MAKE_C_IDENTIFIER "ADDE_HAS${flag}" var)

    # The runtime must link too, not only compile.
    set(CMAKE_REQUIRED_LINK_OPTIONS ${flag})
    check_c_compiler_flag(${flag} ${var})
    unset(CMAKE_REQUIRED_LINK_OPTIONS)

    if(${var})
      target_compile_options(${target} PRIVATE ${flag})
      target_link_options(${target} PRIVATE ${flag})
      list(APPEND adde_enabled ${flag})
    else()
      message(WARNING "ADDE_SANITIZE: ${flag} is not supported by this compiler or system; skipped")
    endif()
  endforeach()

  message(STATUS "Sanitizers for ${target}: ${adde_enabled}")
endfunction()

# Bare addon -----------------------------------------------------------------

if(ADDE_BUILD_ADDON)
  add_bare_module(addon_exercise)

  # Mark the downloaded Bare headers (bare.h, js.h, uv.h, utf.h) as system
  # headers: our strict warnings then apply to our code, not to theirs.
  get_target_property(adde_bare_includes ${addon_exercise} INCLUDE_DIRECTORIES)

  if(adde_bare_includes)
    set_property(TARGET ${addon_exercise} PROPERTY INCLUDE_DIRECTORIES "")
    target_include_directories(${addon_exercise} SYSTEM PRIVATE ${adde_bare_includes})
  endif()

  # binding.c: the js.h glue. adde_core.c: the libuv core, shared with the
  # CLI tester. libuv itself comes from Bare (its headers and the bare binary).
  target_sources(
    ${addon_exercise}
    PRIVATE
      binding.c
      adde_core.c
      adde_core.h
  )

  adde_target_warnings(${addon_exercise})
endif()

# Host CLI -------------------------------------------------------------------

if(ADDE_BUILD_CLI)
  include(CheckIncludeFile)
  include(CheckSymbolExists)

  # getopt_long_only() is a GNU extension, also provided by the BSDs, macOS
  # and MinGW/MSYS2 (but not MSVC).
  check_include_file(getopt.h ADDE_HAVE_GETOPT_H)
  check_symbol_exists(getopt_long_only getopt.h ADDE_HAVE_GETOPT_LONG_ONLY)

  if(NOT ADDE_HAVE_GETOPT_H OR NOT ADDE_HAVE_GETOPT_LONG_ONLY)
    message(FATAL_ERROR "getopt_long_only() not found: use glibc, a BSD libc, macOS or MinGW")
  endif()

  # libuv: prefer pkg-config (libuv, then libuv-static). Without it, look for
  # the library by name and add the system libraries it needs ourselves.
  find_package(PkgConfig QUIET)

  if(PKG_CONFIG_FOUND)
    pkg_check_modules(UV QUIET IMPORTED_TARGET libuv>=1.32.0)

    if(NOT UV_FOUND)
      pkg_check_modules(UV QUIET IMPORTED_TARGET libuv-static>=1.32.0)
    endif()
  endif()

  if(UV_FOUND)
    set(adde_uv PkgConfig::UV)
    message(STATUS "libuv ${UV_VERSION} (pkg-config)")
  else()
    find_path(ADDE_UV_INCLUDE_DIR uv.h)
    find_library(ADDE_UV_LIBRARY NAMES uv uv_a libuv)

    if(NOT ADDE_UV_INCLUDE_DIR OR NOT ADDE_UV_LIBRARY)
      message(FATAL_ERROR
        "libuv not found. Install it (e.g. libuv1-dev, libuv, mingw-w64-ucrt-x86_64-libuv) "
        "or pass -D ADDE_UV_INCLUDE_DIR=... -D ADDE_UV_LIBRARY=...")
    endif()

    add_library(adde_uv INTERFACE)
    target_include_directories(adde_uv INTERFACE "${ADDE_UV_INCLUDE_DIR}")
    target_link_libraries(adde_uv INTERFACE "${ADDE_UV_LIBRARY}")

    # System libraries a static libuv needs on each host.
    if(WIN32)
      target_link_libraries(adde_uv INTERFACE ws2_32 iphlpapi userenv ole32 dbghelp shell32 user32 advapi32)
    else()
      set(THREADS_PREFER_PTHREAD_FLAG ON)
      find_package(Threads REQUIRED)
      target_link_libraries(adde_uv INTERFACE Threads::Threads)

      if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(adde_uv INTERFACE dl rt)
      elseif(CMAKE_SYSTEM_NAME MATCHES "BSD|DragonFly")
        target_link_libraries(adde_uv INTERFACE kvm)
      endif()
    endif()

    set(adde_uv adde_uv)
    message(STATUS "libuv: ${ADDE_UV_LIBRARY} (no pkg-config)")
  endif()

  # addon_exercise.c: the tester (main(), getopt). adde_core.c: the libuv core.
  add_executable(adde_cli addon_exercise.c addon_exercise.h adde_core.c adde_core.h)

  # The program keeps its name; the target is adde_cli so it can't clash with
  # the addon target.
  set_target_properties(adde_cli PROPERTIES OUTPUT_NAME addon_exercise C_STANDARD 11 C_EXTENSIONS ON)

  target_compile_definitions(adde_cli PRIVATE PACKAGE_VERSION="${PROJECT_VERSION}")

  if(WIN32)
    # libuv >= 1.45 targets Windows 10 APIs.
    target_compile_definitions(adde_cli PRIVATE _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN)
  endif()

  target_link_libraries(adde_cli PRIVATE ${adde_uv})

  adde_target_warnings(adde_cli)

  if(ADDE_SANITIZE)
    adde_target_sanitizers(adde_cli)
  endif()

  install(TARGETS adde_cli RUNTIME DESTINATION bin)
endif()
