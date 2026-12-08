#include "addon_exercise.h"

#include <stdio.h>

/*
 * Step 1: prove the toolchain works.
 *
 * - configure found libuv (uv.h compiles, -luv links)
 * - the strict warning flags accept this file
 * - the libuv event loop starts and stops
 */
int
main(void) {
  uv_loop_t *loop = uv_default_loop();

  printf("libuv %s\n", uv_version_string());

  /* Nothing is scheduled yet, so uv_run returns immediately. */
  uv_run(loop, UV_RUN_DEFAULT);

  return uv_loop_close(loop) == 0 ? 0 : 1;
}
