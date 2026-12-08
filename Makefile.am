# Host build of addon_exercise.c.
#
#   autoreconf -fi && ./configure && make && ./addon_exercise

bin_PROGRAMS = addon_exercise

addon_exercise_SOURCES = addon_exercise.c addon_exercise.h
addon_exercise_CPPFLAGS =
addon_exercise_CFLAGS = $(UV_CFLAGS) $(WARN_CFLAGS)
addon_exercise_LDADD = $(UV_LIBS)

if HOST_WINDOWS
# libuv >= 1.45 targets Windows 10 APIs.
addon_exercise_CPPFLAGS += -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN
endif

EXTRA_DIST = STEP_BY_STEP.md README.md
