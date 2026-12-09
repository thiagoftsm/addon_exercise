#!/bin/sh
#
# Build bare-addon-exercise with CMake in one command.
#
# Both targets come from CMakeLists.txt:
#   cli    host tool build-cli/addon_exercise, linked against the system libuv
#   addon  Bare addon prebuilds/<platform>-<arch>/bare-addon-exercise.bare,
#          built by bare-make (a CMake wrapper that brings its own clang and
#          the Bare headers, as in the holepunchto/bare-addon template)
#
# Usage:
#   ./addon-installer.sh [--cli | --addon] [--test] [CMAKE_ARGS...]
#   ./addon-installer.sh --clean
#
#   (no target)   build both, the CLI first
#   --cli         build only the host CLI (needs cmake >= 3.20, a C compiler,
#                 libuv >= 1.32)
#   --addon       build only the Bare addon (needs node/npm; cmake >= 4.0)
#   --test        also run the tests: CLI --test (self-test), addon npm test
#   --clean       remove every build output (build-cli/, build/, prebuilds/)
#   CMAKE_ARGS    passed to cmake when configuring, e.g. -D ADDE_WERROR=OFF,
#                 -D ADDE_ANALYZER=ON, -D ADDE_SANITIZE=ON or --fresh
#
# Pick the compiler for the CLI with CC, e.g.: CC=clang ./addon-installer.sh --cli --fresh
#
# Written for POSIX sh. Tested on Linux with bash, dash and ksh.

# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Thiago Marques

set -eu

cd "$(dirname "$0")"

build_cli=1
build_addon=1
run_tests=0

usage() {
  sed -n '2,/^$/s/^# \{0,1\}//p' "$0"
}

# Our own options come first; everything after them goes to cmake.
while [ $# -gt 0 ]; do
  case "$1" in
  --cli)
    build_cli=1
    build_addon=0
    ;;
  --addon)
    build_cli=0
    build_addon=1
    ;;
  --test)
    run_tests=1
    ;;
  --clean)
    rm -rf build-cli build prebuilds
    echo "Removed build-cli/, build/ and prebuilds/."
    exit 0
    ;;
  -h | --help)
    usage
    exit 0
    ;;
  *)
    break
    ;;
  esac
  shift
done

require() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "error: '$1' not found. $2" >&2
    exit 1
  fi
}

require cmake "Install CMake (3.20+ for the CLI, 4.0+ for the addon)."

# Parallel jobs: nproc if available, else sysctl hw.ncpu, else 1.
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 1)

if [ "$build_cli" = 1 ]; then
  echo "==> [cli] Configuring build-cli/ $*"
  cmake -S . -B build-cli -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON "$@"

  echo "==> [cli] Building with $jobs job(s)"
  cmake --build build-cli --parallel "$jobs"

  echo "==> [cli] build-cli/addon_exercise --version"
  ./build-cli/addon_exercise --version

  if [ "$run_tests" = 1 ]; then
    echo "==> [cli] build-cli/addon_exercise --test"
    ./build-cli/addon_exercise --test
  fi
fi

if [ "$build_addon" = 1 ]; then
  require npm "Install Node.js and npm to build the Bare addon."

  if [ ! -d node_modules/cmake-bare ] || [ ! -d node_modules/bare-make ]; then
    echo "==> [addon] Installing npm dependencies"
    npm install --no-audit --no-fund
  fi

  # bare-make accepts only some cmake arguments: keep -D definitions (as
  # "-D NAME=VALUE", the only form it reads), turn --fresh into --no-cache
  # and skip the rest. "for" reads the original list once; "set --" appends
  # the kept ones; the final shift drops the originals.
  count=$#
  expect_value=0
  for arg in "$@"; do
    if [ "$expect_value" = 1 ]; then
      set -- "$@" "$arg"
      expect_value=0
      continue
    fi

    case "$arg" in
    -D)
      set -- "$@" -D
      expect_value=1
      ;;
    -D*)
      # cmake takes -DNAME=VALUE, but bare-make ignores it: split it.
      set -- "$@" -D "${arg#-D}"
      ;;
    --fresh)
      set -- "$@" --no-cache
      ;;
    *)
      echo "==> [addon] ignoring cmake argument bare-make does not take: $arg" >&2
      ;;
    esac
  done
  shift "$count"

  echo "==> [addon] Configuring build/ $*"
  npx bare-make generate "$@"

  echo "==> [addon] Building"
  npx bare-make build
  npx bare-make install

  echo "==> [addon] Built: $(find prebuilds -name '*.bare' | head -1)"

  if [ "$run_tests" = 1 ]; then
    echo "==> [addon] npm test"
    npm test
  fi
fi
