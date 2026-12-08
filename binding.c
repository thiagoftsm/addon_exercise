/**
 * @file binding.c
 * @brief Bare glue: exposes the libuv TCP core to JavaScript through js.h.
 *
 * This file only translates between JS values and the C core
 * (addon_exercise.h): it reads arguments, keeps JS references alive while a
 * request runs, and calls back into JS. All TCP work happens in the core, on
 * the event loop that Bare gives us (js_get_env_loop()).
 *
 * JS side: binding.js loads this module with require.addon(), and index.js
 * builds the public tcpCat() API on top of it.
 *
 * Status: skeleton. The functions are declared and documented; their bodies
 * come in STEP_BY_STEP.md steps 2-4.
 */

#include <bare.h>
#include <js.h>
#include <uv.h>

/**
 * @brief JS: @c start(ip, port, data, timeout, halfClose, ctx, onread, onclose)
 *
 * Starts one TCP request on Bare's event loop.
 *
 * Arguments, read from @p info:
 * - @c ip        string, IPv4 or IPv6 literal
 * - @c port      number, 1..65535
 * - @c data      Buffer with the bytes to send. A reference keeps it alive
 *                until @c onclose, because libuv does not copy it.
 * - @c timeout   number, idle timeout in milliseconds, 0 = none
 * - @c halfClose boolean, shut down the write side after sending
 * - @c ctx       object passed as @c this to the callbacks
 * - @c onread    function(chunk: ArrayBuffer), called once per received chunk
 * - @c onclose   function(errCode: string | null), called exactly once at the
 *                end, with @c null for a clean close (EOF) or a libuv error
 *                name such as @c "ECONNREFUSED"
 *
 * The per-request state lives in an ArrayBuffer owned by JS, so it is freed
 * by the garbage collector once JS drops the handle, after @c onclose.
 *
 * @param env  JS environment.
 * @param info Call information (arguments and @c this).
 *
 * @return The request handle (an ArrayBuffer) to pass to @c abort(), or
 *         @c NULL with a pending JS exception if the arguments are invalid.
 */
static js_value_t *
adde_binding_start(js_env_t *env, js_callback_info_t *info) {
  return NULL;
}

/**
 * @brief JS: @c abort(handle)
 *
 * Cancels a running request. @c onclose then runs once with
 * @c "ECANCELED". Safe to call more than once, or after the request ended.
 *
 * @param env  JS environment.
 * @param info Call information; argument 0 is the handle returned by
 *             @c start().
 *
 * @return @c undefined (@c NULL), or @c NULL with a pending JS exception if
 *         the handle is invalid.
 */
static js_value_t *
adde_binding_abort(js_env_t *env, js_callback_info_t *info) {
  return NULL;
}

/**
 * @brief Module initializer: called by Bare when the addon is first loaded.
 *
 * Adds the native functions to @p exports:
 * - @c start: adde_binding_start()
 * - @c abort: adde_binding_abort()
 *
 * @param env     JS environment.
 * @param exports The module's exports object, created by Bare.
 *
 * @return The exports object.
 */
static js_value_t *
adde_binding_exports(js_env_t *env, js_value_t *exports) {
  int err;

#define V(name, fn) \
  { \
    js_value_t *val; \
    err = js_create_function(env, name, (size_t) -1, fn, NULL, &val); \
    if (err < 0) return NULL; \
    err = js_set_named_property(env, exports, name, val); \
    if (err < 0) return NULL; \
  }

  V("start", adde_binding_start)
  V("abort", adde_binding_abort)
#undef V

  return exports;
}

/*
 * The module name is forced by Bare, so it does not use the adde_ prefix.
 * BARE_MODULE defines exported entry points without prototypes, by design:
 * silence -Wmissing-prototypes for this line only.
 */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#endif

BARE_MODULE(addon_exercise, adde_binding_exports)

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
