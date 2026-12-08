cmake_minimum_required(VERSION 4.0)

find_package(cmake-bare REQUIRED PATHS node_modules/cmake-bare)

project(addon_exercise C)

add_bare_module(addon_exercise)

# Mark the downloaded Bare headers (bare.h, js.h, uv.h, utf.h) as system
# headers: our strict warnings then apply to our code, not to theirs.
get_target_property(adde_bare_includes ${addon_exercise} INCLUDE_DIRECTORIES)

if(adde_bare_includes)
  set_property(TARGET ${addon_exercise} PROPERTY INCLUDE_DIRECTORIES "")
  target_include_directories(${addon_exercise} SYSTEM PRIVATE ${adde_bare_includes})
endif()

# addon_exercise.c (the libuv core) joins here after it is split from the CLI
# (STEP_BY_STEP.md, step 1b.1d).
target_sources(
  ${addon_exercise}
  PRIVATE
    binding.c
)

# Strict warnings, in the same spirit as configure.ac. cmake-bare adds none.
# Turn -Werror off with: bare-make generate -D ADDE_WERROR=OFF
option(ADDE_WERROR "Treat compiler warnings as errors" ON)

if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  # clang-cl / MSVC: -Wall there means "every warning", so use /W4 instead.
  target_compile_options(${addon_exercise} PRIVATE /W4)

  if(ADDE_WERROR)
    target_compile_options(${addon_exercise} PRIVATE /WX)
  endif()
else()
  include(CheckCCompilerFlag)

  set(adde_warnings
    -Wall
    -Wextra
    -Wpedantic
    -Wcast-qual
    -Wconversion
    -Wdouble-promotion
    -Wformat=2
    -Wimplicit-fallthrough
    -Wmissing-prototypes
    -Wnull-dereference
    -Wshadow
    -Wsign-conversion
    -Wstrict-prototypes
    -Wswitch-enum
    -Wundef
    -Wvla
    # js.h and libuv callbacks have fixed signatures: unused parameters are normal.
    -Wno-unused-parameter
  )

  foreach(flag IN LISTS adde_warnings)
    string(MAKE_C_IDENTIFIER "ADDE_HAS${flag}" var)
    check_c_compiler_flag(${flag} ${var})

    if(${var})
      target_compile_options(${addon_exercise} PRIVATE ${flag})
    endif()
  endforeach()

  if(ADDE_WERROR)
    target_compile_options(${addon_exercise} PRIVATE -Werror)
  endif()
endif()
