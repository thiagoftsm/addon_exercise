/*
 * SPDX-License-Identifier: GPL-3.0-or-later AND Apache-2.0
 * Copyright (C) 2026 Thiago Marques
 * Based on binding.c from https://github.com/holepunchto/bare-addon,
 * Copyright 2024 Holepunch Inc, Apache-2.0 (see NOTICE and LICENSE-APACHE).
 */

/**
 * @file binding.c
 * @brief Bare glue: exposes the libuv TCP core to JavaScript through js.h.
 *
 * This file only translates between JS values and the C core
 * (adde_core.h): it reads arguments, keeps JS references alive while a
 * request runs, and calls back into JS. All TCP work happens in the core, on
 * the event loop that Bare gives us (js_get_env_loop()).
 *
 * JS side: binding.js loads this module with require.addon(), and index.js
 * builds the public tcpCat() API on top of it.
 *
 * Lifetime of one request:
 *
 *   start() -> state in a JS ArrayBuffer, a copy of the payload,
 *              references to: the ArrayBuffer itself, ctx and both
 *              callbacks; deferred teardown registered; adde_start()
 *   core on_read  -> onread(chunk)            (skipped while Bare exits)
 *   core on_close -> onclose(err | null), payload copy freed, every
 *                    reference released, deferred teardown finished. The
 *                    ArrayBuffer may then be collected.
 */

#include "adde_core.h"

#include <bare.h>
#include <js.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <utf.h>
#include <uv.h>

/**
 * @brief Room for the longest IP literal accepted: an IPv6 address, '%',
 * an interface name and the terminating NUL.
 */
typedef utf8_t adde_binding_ip_t[INET6_ADDRSTRLEN + 1 + UV_IF_NAMESIZE + 1];

/**
 * @brief Tag stored in every request ("adde"), so abort() can reject an
 * ArrayBuffer that start() did not return by mistake.
 *
 * A sanity check, not a security boundary: JS code that builds an
 * ArrayBuffer of the same size with this value at the same offset passes it.
 */
#define ADDE_BINDING_MAGIC 0x61646465u

/**
 * @brief State of one request, stored inside a JS ArrayBuffer (the handle
 * returned by start()).
 */
typedef struct {
  adde_cat_t cat; /**< Core request; @c cat.data points back to this struct. */
  uint32_t magic; /**< ::ADDE_BINDING_MAGIC once start() has set the request up. */
  int error;      /**< If non-zero, reported to onclose instead of the core's status. */
  char *payload;  /**< The request's own copy of the bytes to send (malloc()ed), or NULL if empty. */

  js_env_t *env;      /**< Environment the request was started in. */
  js_ref_t *self;     /**< The handle ArrayBuffer: keeps this memory alive until onclose. */
  js_ref_t *ctx;      /**< Receiver (@c this) for the callbacks. */
  js_ref_t *on_read;  /**< onread(chunk: ArrayBuffer). */
  js_ref_t *on_close; /**< onclose(err: Error | null). */

  js_deferred_teardown_t *teardown; /**< Delays Bare's exit until the request is closed. */
  bool exiting;                     /**< Bare is exiting: do not call into JS any more. */
} adde_binding_t;

/** @brief Signature shared by the js_is_*() type checks. */
typedef int (*adde_binding_is_fn)(js_env_t *env, js_value_t *value, bool *result);

/* Helpers ---------------------------------------------------------------- */

/**
 * @brief Throw a JS Error for a libuv error code, e.g. code "EINVAL".
 *
 * @param env JS environment.
 * @param err Negative libuv error code.
 */
static void
adde_binding__throw_uv(js_env_t *env, int err) {
  js_throw_error(env, uv_err_name(err), uv_strerror(err));
}

/**
 * @brief Check the type of an argument; throw a TypeError if it is wrong.
 *
 * @param env     JS environment.
 * @param is      Type check, e.g. js_is_string.
 * @param value   Argument to check.
 * @param message Message of the TypeError.
 *
 * @return true if @p value has the expected type, false after throwing.
 */
static bool
adde_binding__check(js_env_t *env, adde_binding_is_fn is, js_value_t *value, const char *message) {
  bool ok = false;

  if (is(env, value, &ok) == 0 && ok) return true;

  js_throw_type_error(env, "ERR_INVALID_ARG_TYPE", message);
  return false;
}

/**
 * @brief Whether a double holds an integer from 0 to 2^53 - 1.
 *
 * Every integer in that range is exact in a double and fits in int64_t, so
 * truncating and comparing is safe. The comparison uses < and > instead of
 * == / != because -Wfloat-equal rejects those (rightly, in general).
 * NaN fails the range check.
 *
 * @param value Number to check.
 *
 * @return true if @p value is such an integer.
 */
static bool
adde_binding__is_uint53(double value) {
  if (!(value >= 0 && value <= 9007199254740991.0)) return false;

  double truncated = (double) (int64_t) value;

  return !(value < truncated || value > truncated);
}

/**
 * @brief Delete one reference, if set, and clear it.
 *
 * @param ref Output: the reference to delete; set to @c NULL.
 * @param env JS environment.
 */
static void
adde_binding__unref(js_ref_t **ref, js_env_t *env) {
  if (*ref == NULL) return;

  js_delete_reference(env, *ref);
  *ref = NULL;
}

/**
 * @brief Free the payload copy and release every JS reference held by a
 * request.
 *
 * The reference to the handle ArrayBuffer goes last: once it is gone the
 * garbage collector may free @p req, so the caller must not touch @p req
 * afterwards.
 *
 * @param req The request.
 */
static void
adde_binding__release(adde_binding_t *req) {
  js_env_t *env = req->env;

  /* Only called once libuv no longer writes from it (or never started). */
  free(req->payload);
  req->payload = NULL;

  adde_binding__unref(&req->on_close, env);
  adde_binding__unref(&req->on_read, env);
  adde_binding__unref(&req->ctx, env);
  adde_binding__unref(&req->self, env);
}

/**
 * @brief End a request with an error of the binding's own, e.g. when a
 * received chunk could not be handed to JS.
 *
 * The first error wins. onclose reports it once libuv has closed the handles,
 * so the promise rejects instead of resolving with missing data. It also
 * replaces the core's final status (usually ECANCELED from the abort, or an
 * error that raced with it): data was already lost, so this is the cause
 * the caller needs to see.
 *
 * @param req The request.
 * @param err Negative libuv error code to report.
 */
static void
adde_binding__fail(adde_binding_t *req, int err) {
  if (req->error == 0) req->error = err;

  adde_abort(&req->cat);
}

/* Core callbacks --------------------------------------------------------- */

/**
 * @brief Core on_read: pass a copy of the chunk to JS as an ArrayBuffer.
 *
 * The core's buffer is freed after this returns, so the bytes are copied.
 *
 * @param cat  The core request.
 * @param data Bytes received.
 * @param len  Number of bytes, > 0.
 */
static void
adde_binding__on_read(adde_cat_t *cat, const char *data, size_t len) {
  adde_binding_t *req = (adde_binding_t *) cat->data;

  if (req->exiting) return;

  js_env_t *env = req->env;

  /*
   * If the chunk can't reach JS (the engine could not allocate), dropping it
   * would resolve the promise with missing bytes. Fail the request instead.
   */
  js_handle_scope_t *scope;
  if (js_open_handle_scope(env, &scope) < 0) {
    adde_binding__fail(req, UV_ENOMEM);
    return;
  }

  js_value_t *ctx, *on_read, *chunk;
  void *bytes;

  if (
    js_get_reference_value(env, req->ctx, &ctx) == 0 &&
    js_get_reference_value(env, req->on_read, &on_read) == 0 &&
    js_create_arraybuffer(env, len, &bytes, &chunk) == 0
  ) {
    memcpy(bytes, data, len);

    /* An exception thrown by onread is reported by Bare as uncaught. */
    js_call_function(env, ctx, on_read, 1, &chunk, NULL);
  } else {
    adde_binding__fail(req, UV_ENOMEM);
  }

  js_close_handle_scope(env, scope);
}

/**
 * @brief Core on_close: call onclose(err | null), then release everything.
 *
 * @param cat    The core request.
 * @param status 0 for a clean close, otherwise a negative libuv error code.
 */
static void
adde_binding__on_close(adde_cat_t *cat, int status) {
  adde_binding_t *req = (adde_binding_t *) cat->data;

  js_env_t *env = req->env;
  js_deferred_teardown_t *teardown = req->teardown;

  /* An error of the binding's own wins over the core's (see adde_binding__fail()). */
  if (req->error != 0) status = req->error;

  js_handle_scope_t *scope;
  bool have_scope = js_open_handle_scope(env, &scope) == 0;

  if (have_scope && !req->exiting) {
    js_value_t *ctx, *on_close, *arg = NULL;

    if (status < 0) {
      js_value_t *code, *message;

      bool ok =
        js_create_string_utf8(env, (const utf8_t *) uv_err_name(status), (size_t) -1, &code) == 0 &&
        js_create_string_utf8(env, (const utf8_t *) uv_strerror(status), (size_t) -1, &message) == 0 &&
        js_create_error(env, code, message, &arg) == 0;

      if (!ok) arg = NULL;
    } else if (js_get_null(env, &arg) != 0) {
      arg = NULL;
    }

    /*
     * onclose is called at most once; it is the only way the promise
     * settles. If the Error (or null) could not be created, call it with no
     * argument: index.js treats a missing argument as a failure of unknown
     * cause. If the engine cannot run the call at all (the callbacks cannot
     * be read, or js_call_function() itself fails), nothing more can be
     * delivered to JS and the promise stays pending.
     */
    if (
      js_get_reference_value(env, req->ctx, &ctx) == 0 &&
      js_get_reference_value(env, req->on_close, &on_close) == 0
    ) {
      js_call_function(env, ctx, on_close, arg != NULL ? 1 : 0, arg != NULL ? &arg : NULL, NULL);
    }
  }

  /* Last use of req: it may be collected once its own reference is gone. */
  adde_binding__release(req);

  if (have_scope) js_close_handle_scope(env, scope);

  js_finish_deferred_teardown_callback(teardown);
}

/**
 * @brief Bare is exiting while the request runs: cancel it without calling
 * into JS. adde_binding__on_close() finishes the teardown once libuv has
 * closed the handles.
 *
 * @param handle The deferred teardown handle (also in @c req->teardown).
 * @param data   The request.
 */
static void
adde_binding__on_teardown(js_deferred_teardown_t *handle, void *data) {
  adde_binding_t *req = (adde_binding_t *) data;

  req->exiting = true;

  adde_abort(&req->cat);
}

/* Exported functions ----------------------------------------------------- */

/**
 * @brief JS: @c start(ip, port, data, timeout, halfClose, ctx, onread, onclose)
 *
 * Starts one TCP request on Bare's event loop.
 *
 * Arguments, read from @p info:
 * - @c ip        string, IPv4 or IPv6 literal
 * - @c port      number, integer 1..65535
 * - @c data      Buffer (Uint8Array) with the bytes to send. It is copied,
 *                so the caller may change, reuse or detach it right away.
 * - @c timeout   number, idle timeout in milliseconds (integer >= 0, 0 = none)
 * - @c halfClose boolean, shut down the write side after sending
 * - @c ctx       any value, passed as @c this to the callbacks
 * - @c onread    function(chunk: ArrayBuffer), called once per received chunk
 * - @c onclose   function(err: Error | null), called exactly once at the end:
 *                @c null for a clean close (EOF), otherwise an Error whose
 *                @c code is the libuv error name, e.g. @c "ECONNREFUSED"
 *
 * The per-request state lives in the returned ArrayBuffer. The binding keeps
 * it alive until @c onclose, so JS may drop the handle at any time. JS must
 * not detach it (e.g. with @c transfer()) or change its bytes while the
 * request runs: libuv uses that memory directly. index.js keeps the handle
 * private, so only code that calls this binding directly can do so.
 *
 * @param env  JS environment.
 * @param info Call information (arguments and @c this).
 *
 * @return The request handle (an ArrayBuffer) to pass to @c abort(), or
 *         @c NULL with a pending JS exception: TypeError for a wrong
 *         argument type, RangeError for a bad port or timeout, Error with
 *         @c code @c "EINVAL" for an invalid IP address, @c "E2BIG" for a
 *         payload over @c UINT_MAX bytes, @c "ENOMEM" if the payload copy
 *         cannot be allocated.
 */
static js_value_t *
adde_binding_start(js_env_t *env, js_callback_info_t *info) {
  int err;

  size_t argc = 8;
  js_value_t *argv[8];

  err = js_get_callback_info(env, info, &argc, argv, NULL, NULL);
  if (err < 0) return NULL;

  if (argc < 8) {
    js_throw_type_error(env, "ERR_MISSING_ARGS", "start(ip, port, data, timeout, halfClose, ctx, onread, onclose) needs 8 arguments");
    return NULL;
  }

  if (
    !adde_binding__check(env, js_is_string, argv[0], "ip must be a string") ||
    !adde_binding__check(env, js_is_number, argv[1], "port must be a number") ||
    !adde_binding__check(env, js_is_typedarray, argv[2], "data must be a Buffer") ||
    !adde_binding__check(env, js_is_number, argv[3], "timeout must be a number") ||
    !adde_binding__check(env, js_is_boolean, argv[4], "halfClose must be a boolean") ||
    !adde_binding__check(env, js_is_function, argv[6], "onread must be a function") ||
    !adde_binding__check(env, js_is_function, argv[7], "onclose must be a function")
  ) {
    return NULL;
  }

  /* ip: measure first, so a too long string is an error, not a truncation. */
  adde_binding_ip_t ip;
  size_t ip_len = 0;

  err = js_get_value_string_utf8(env, argv[0], NULL, 0, &ip_len);
  if (err < 0) return NULL;

  if (ip_len >= sizeof(ip)) {
    adde_binding__throw_uv(env, UV_EINVAL);
    return NULL;
  }

  err = js_get_value_string_utf8(env, argv[0], ip, sizeof(ip), NULL);
  if (err < 0) return NULL;

  /* port: an integer 1..65535 (no wrap-around of -1 or 70000). */
  double port;
  err = js_get_value_double(env, argv[1], &port);
  if (err < 0) return NULL;

  if (!adde_binding__is_uint53(port) || port < 1 || port > 65535) {
    js_throw_range_error(env, "ERR_OUT_OF_RANGE", "port must be an integer from 1 to 65535");
    return NULL;
  }

  /* timeout: an integer >= 0 that a double represents exactly. */
  double timeout;
  err = js_get_value_double(env, argv[3], &timeout);
  if (err < 0) return NULL;

  if (!adde_binding__is_uint53(timeout)) {
    js_throw_range_error(env, "ERR_OUT_OF_RANGE", "timeout must be an integer >= 0 (milliseconds)");
    return NULL;
  }

  /* data: bytes only. Other typed arrays count elements, not bytes. */
  js_typedarray_type_t type;
  void *data;
  size_t data_len;

  err = js_get_typedarray_info(env, argv[2], &type, &data, &data_len, NULL, NULL);
  if (err < 0) return NULL;

  if (type != js_uint8array) {
    js_throw_type_error(env, "ERR_INVALID_ARG_TYPE", "data must be a Buffer or Uint8Array");
    return NULL;
  }

  /*
   * Same limit as adde_start() (uv_buf_t length on Windows), checked here
   * so an oversized payload fails at once instead of being copied first.
   */
  if (data_len > UINT_MAX) {
    adde_binding__throw_uv(env, UV_E2BIG);
    return NULL;
  }

  bool half_close;
  err = js_get_value_bool(env, argv[4], &half_close);
  if (err < 0) return NULL;

  uv_loop_t *loop;
  err = js_get_env_loop(env, &loop);
  if (err < 0) return NULL;

  /* State, inside the handle ArrayBuffer. */
  js_value_t *handle;
  adde_binding_t *req;

  err = js_create_arraybuffer(env, sizeof(adde_binding_t), (void **) &req, &handle);
  if (err < 0) return NULL;

  memset(req, 0, sizeof(*req));
  req->magic = ADDE_BINDING_MAGIC;
  req->env = env;
  req->cat.data = req;

  /*
   * Copy the payload. libuv writes from it after this call returns, and JS
   * can detach the caller's buffer in the meantime (for example with
   * ArrayBuffer.prototype.transfer()), which frees or moves its memory. A
   * reference keeps the Buffer object alive, not its bytes, so the request
   * owns a copy instead.
   */
  if (data_len > 0) {
    req->payload = (char *) malloc(data_len);
    if (req->payload == NULL) {
      adde_binding__throw_uv(env, UV_ENOMEM);
      return NULL;
    }

    memcpy(req->payload, data, data_len);
  }

  if (
    js_create_reference(env, handle, 1, &req->self) < 0 ||
    js_create_reference(env, argv[5], 1, &req->ctx) < 0 ||
    js_create_reference(env, argv[6], 1, &req->on_read) < 0 ||
    js_create_reference(env, argv[7], 1, &req->on_close) < 0
  ) {
    adde_binding__release(req);
    return NULL;
  }

  err = js_add_deferred_teardown_callback(env, adde_binding__on_teardown, (void *) req, &req->teardown);
  if (err < 0) {
    adde_binding__release(req);
    return NULL;
  }

  err = adde_start(
    &req->cat,
    loop,
    (const char *) ip,
    (int) port,
    req->payload,
    data_len,
    (uint64_t) timeout,
    half_close ? ADDE_HALF_CLOSE : 0,
    adde_binding__on_read,
    adde_binding__on_close
  );

  if (err < 0) {
    /* Nothing started: no callback will run, so undo everything here. */
    js_finish_deferred_teardown_callback(req->teardown);
    adde_binding__release(req);
    adde_binding__throw_uv(env, err);
    return NULL;
  }

  return handle;
}

/**
 * @brief JS: @c abort(handle)
 *
 * Cancels a running request. @c onclose then runs once with an Error whose
 * @c code is @c "ECANCELED". Safe to call more than once, or after the
 * request ended.
 *
 * The size and ::ADDE_BINDING_MAGIC checks catch a wrong argument passed by
 * mistake; they cannot tell a forged ArrayBuffer from a real handle.
 *
 * @param env  JS environment.
 * @param info Call information; argument 0 is the handle returned by
 *             @c start().
 *
 * @return @c undefined (@c NULL), or @c NULL with a pending TypeError if the
 *         argument is not a handle from @c start().
 */
static js_value_t *
adde_binding_abort(js_env_t *env, js_callback_info_t *info) {
  int err;

  size_t argc = 1;
  js_value_t *argv[1];

  err = js_get_callback_info(env, info, &argc, argv, NULL, NULL);
  if (err < 0) return NULL;

  if (argc < 1 || !adde_binding__check(env, js_is_arraybuffer, argv[0], "handle must be the value returned by start()")) {
    if (argc < 1) js_throw_type_error(env, "ERR_MISSING_ARGS", "abort(handle) needs 1 argument");
    return NULL;
  }

  adde_binding_t *req;
  size_t len;

  err = js_get_arraybuffer_info(env, argv[0], (void **) &req, &len);
  if (err < 0) return NULL;

  if (len != sizeof(adde_binding_t) || req->magic != ADDE_BINDING_MAGIC) {
    js_throw_type_error(env, "ERR_INVALID_ARG_TYPE", "handle must be the value returned by start()");
    return NULL;
  }

  adde_abort(&req->cat);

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
 * @return The exports object, or @c NULL if a function could not be added.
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
