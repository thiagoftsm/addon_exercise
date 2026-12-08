AC_PREREQ([2.69])
AC_INIT([bare-addon-exercise], [0.1.0], [https://github.com/holepunchto/bare-addon-exercise/issues])
AC_CONFIG_SRCDIR([addon_exercise.c])
AC_CONFIG_AUX_DIR([build-aux])
AC_CONFIG_HEADERS([config.h])
AC_CANONICAL_HOST

AM_INIT_AUTOMAKE([1.14 foreign subdir-objects -Wall -Werror])
AM_SILENT_RULES([yes])

AC_PROG_CC

# Command line parsing --------------------------------------------------------
#
# getopt_long_only() is a GNU extension, also provided by the BSDs, macOS and
# MinGW/MSYS2 (but not MSVC).

AC_CHECK_HEADERS([getopt.h], [],
  [AC_MSG_ERROR([getopt.h not found: a libc with getopt_long_only() is required])])
AC_CHECK_FUNCS([getopt_long_only], [],
  [AC_MSG_ERROR([getopt_long_only() not found: use glibc, a BSD libc, macOS or MinGW])])

# Host detection ------------------------------------------------------------
#
# libuv needs extra system libraries that depend on the platform. They are
# only used when pkg-config cannot describe libuv for us (the fallback below).

host_windows=no
case "$host_os" in
  mingw* | cygwin* | msys* | windows*)
    host_windows=yes
    UV_SYS_LIBS="-lws2_32 -liphlpapi -luserenv -lole32 -ldbghelp -lshell32 -luser32 -ladvapi32"
    ;;
  linux*)
    UV_SYS_LIBS="-lpthread -ldl -lrt"
    ;;
  freebsd* | dragonfly*)
    UV_SYS_LIBS="-lpthread -lkvm"
    ;;
  openbsd* | netbsd*)
    UV_SYS_LIBS="-lpthread -lkvm"
    ;;
  darwin*)
    UV_SYS_LIBS="-lpthread"
    ;;
  *)
    UV_SYS_LIBS="-lpthread"
    ;;
esac
AM_CONDITIONAL([HOST_WINDOWS], [test "x$host_windows" = xyes])

# libuv ---------------------------------------------------------------------
#
# Prefer pkg-config (libuv.pc, or libuv-static.pc for static builds). Without
# it, look for the library by name and add the system libraries ourselves.
# Users can always override with UV_CFLAGS / UV_LIBS.

AC_ARG_VAR([UV_CFLAGS], [C compiler flags for libuv, overriding pkg-config])
AC_ARG_VAR([UV_LIBS], [linker flags for libuv, overriding pkg-config])

m4_ifdef([PKG_PROG_PKG_CONFIG], [PKG_PROG_PKG_CONFIG])

have_uv=no
if test -n "$UV_LIBS"; then
  have_uv=yes
elif test -n "$PKG_CONFIG"; then
  m4_ifdef([PKG_CHECK_MODULES], [
    PKG_CHECK_MODULES([UV], [libuv >= 1.0.0], [have_uv=yes], [
      PKG_CHECK_MODULES([UV], [libuv-static >= 1.0.0], [have_uv=yes], [have_uv=no])
    ])
  ])
fi

if test "x$have_uv" = xno; then
  save_LIBS="$LIBS"
  AC_SEARCH_LIBS([uv_loop_init], [uv uv_a libuv], [have_uv=yes], [], [$UV_SYS_LIBS])
  if test "x$have_uv" = xyes; then
    UV_LIBS="$LIBS $UV_SYS_LIBS"
  fi
  LIBS="$save_LIBS"
fi

if test "x$have_uv" = xno; then
  AC_MSG_ERROR([libuv not found. Install it (e.g. libuv1-dev, libuv, mingw-w64-x86_64-libuv) or set UV_CFLAGS/UV_LIBS.])
fi

save_CPPFLAGS="$CPPFLAGS"
CPPFLAGS="$CPPFLAGS $UV_CFLAGS"
AC_CHECK_HEADER([uv.h], [], [AC_MSG_ERROR([uv.h not found. Set UV_CFLAGS to its include directory.])])
CPPFLAGS="$save_CPPFLAGS"

AC_SUBST([UV_CFLAGS])
AC_SUBST([UV_LIBS])

# Warnings ------------------------------------------------------------------
#
# Turn on every warning that helps catch real bugs at compile time. Each flag
# is probed, so only those the compiler (gcc or clang, any version) accepts are
# used. -Werror is on by default; pass --disable-werror to keep warnings as
# warnings (e.g. on an untested compiler or libuv version).

AC_ARG_ENABLE([werror],
  [AS_HELP_STRING([--disable-werror], [do not treat compiler warnings as errors])],
  [], [enable_werror=yes])

AC_ARG_ENABLE([analyzer],
  [AS_HELP_STRING([--enable-analyzer], [run GCC's static analyzer (-fanalyzer) while compiling; slow])],
  [], [enable_analyzer=no])

WARN_CANDIDATES="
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
"

if test "x$enable_analyzer" = xyes; then
  WARN_CANDIDATES="$WARN_CANDIDATES -fanalyzer"
fi

WARN_CFLAGS=
for flag in $WARN_CANDIDATES; do
  AS_VAR_PUSHDEF([cache], [ax_cv_cflag_$flag])
  AC_CACHE_CHECK([whether $CC accepts $flag], [cache], [
    save_CFLAGS="$CFLAGS"
    # -Werror makes clang reject unknown -W flags instead of ignoring them.
    CFLAGS="$CFLAGS -Werror $flag"
    AC_COMPILE_IFELSE([AC_LANG_SOURCE([[
int probe(void);
int probe(void) { return 0; }
]])], [AS_VAR_SET([cache], [yes])], [AS_VAR_SET([cache], [no])])
    CFLAGS="$save_CFLAGS"
  ])
  AS_VAR_IF([cache], [yes], [WARN_CFLAGS="$WARN_CFLAGS $flag"])
  AS_VAR_POPDEF([cache])
done

if test "x$enable_werror" = xyes; then
  WARN_CFLAGS="$WARN_CFLAGS -Werror"
fi

AC_SUBST([WARN_CFLAGS])

AC_CONFIG_FILES([Makefile])
AC_OUTPUT

AC_MSG_NOTICE([
  host:       $host_os
  CC:         $CC
  UV_CFLAGS:  $UV_CFLAGS
  UV_LIBS:    $UV_LIBS
  warnings:  $WARN_CFLAGS
])
