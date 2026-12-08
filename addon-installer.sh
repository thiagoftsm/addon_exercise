#!/bin/sh
#
# Build addon_exercise with autotools in one command.
#
#   ./addon-installer.sh                    # generate (if needed), configure, build, run
#   ./addon-installer.sh --disable-werror   # extra arguments go to ./configure
#   CC=clang ./addon-installer.sh           # pick the compiler
#   ./addon-installer.sh --clean            # remove every generated file and exit
#
# Works with any POSIX sh: Linux, the BSDs, macOS and Windows (MSYS2).

set -eu

cd "$(dirname "$0")"

if [ "${1:-}" = "--clean" ]; then
  if [ -f Makefile ]; then
    make distclean >/dev/null 2>&1 || true
  fi
  rm -rf autom4te.cache build-aux .deps
  rm -f aclocal.m4 configure configure~ config.h.in config.h.in~ Makefile.in
  echo "Cleaned generated files."
  exit 0
fi

for tool in autoreconf make; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "error: '$tool' not found. Install autoconf, automake and make." >&2
    exit 1
  fi
done

# Parallel jobs: Linux/MSYS2 (nproc), BSD/macOS (sysctl), else 1.
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 1)

echo "==> Generating configure script"
if [ ! -x configure ] || [ configure.ac -nt configure ] || [ Makefile.am -nt Makefile.in ]; then
  autoreconf -fi
else
  echo "    up to date"
fi

echo "==> Configuring $*"
./configure "$@"

echo "==> Building with $jobs job(s)"
make -j"$jobs"

echo "==> Running ./addon_exercise --version"
./addon_exercise --version
