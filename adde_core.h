/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Thiago Marques
 */

/**
 * @file adde_core.h
 * @brief libuv TCP core: connect, send, read until the peer closes.
 *
 * Plain C on top of libuv. It has no main(), no stdio, no getopt and no js.h,
 * so the same code is used by the Bare addon (binding.c) and by the host
 * tester CLI (addon_exercise.c).
 *
 * Naming rule: every symbol uses the @c adde_ / @c ADDE_ prefix, unless Bare
 * forces a specific name.
 *
 * Argument order: output parameters come first, as in memcpy(dst, src, n).
 */

#ifndef ADDE_CORE_H
#define ADDE_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <uv.h>

/**
 * @brief Flags for adde_start().
 */
enum {
  /**
   * After the payload is written, shut down our write side (uv_shutdown()),
   * so the peer sees EOF. Some servers (e.g. Cloudflare on 1.1.1.1:80) then
   * close the connection without replying.
   */
  ADDE_HALF_CLOSE = 1 << 0,
};

/** @brief One TCP request. See struct adde_cat_s. */
typedef struct adde_cat_s adde_cat_t;

/**
 * @brief Called once for every chunk received.
 *
 * @param cat  The request.
 * @param data The bytes received; only valid during the call.
 * @param len  Number of bytes in @p data, always > 0.
 */
typedef void (*adde_read_cb)(adde_cat_t *cat, const char *data, size_t len);

/**
 * @brief Called exactly once, after every libuv handle of the request is
 * closed. After it returns, the request memory may be freed or reused.
 *
 * @param cat    The request.
 * @param status 0 when the peer closed the connection cleanly (EOF),
 *               otherwise a negative libuv error code, e.g. UV_ECONNREFUSED,
 *               UV_ETIMEDOUT or UV_ECANCELED (after adde_abort()).
 */
typedef void (*adde_close_cb)(adde_cat_t *cat, int status);

/**
 * @brief State of one TCP request.
 *
 * The caller owns the memory and must keep it valid until @c on_close runs.
 * Only @c data is meant for the caller; every other field is private.
 */
struct adde_cat_s {
  void *data; /**< Free for the caller; kept by adde_start(). */

  uv_tcp_t tcp;               /**< The TCP connection. */
  uv_timer_t timer;           /**< Idle timeout. */
  uv_connect_t connect_req;   /**< Pending uv_tcp_connect(). */
  uv_write_t write_req;       /**< Pending uv_write() of the payload. */
  uv_shutdown_t shutdown_req; /**< Pending uv_shutdown() (half-close). */

  const char *payload; /**< Bytes to send; not copied. */
  size_t payload_len;  /**< Number of bytes in @c payload. */
  uint64_t timeout_ms; /**< Idle timeout in milliseconds, 0 = none. */
  unsigned int flags;  /**< ::ADDE_HALF_CLOSE or 0. */

  adde_read_cb on_read;   /**< Chunk callback. */
  adde_close_cb on_close; /**< Final callback. */

  int status;         /**< Result passed to @c on_close. */
  int started;        /**< Non-zero once the libuv handles exist. */
  int closing;        /**< Non-zero once the handles are being closed. */
  int pending_closes; /**< Handles still waiting for their close callback. */
};

/**
 * @brief Start a request on @p loop.
 *
 * Connects to @p ip : @p port, writes the payload, optionally half-closes,
 * then reads until the peer closes the connection. Everything runs
 * asynchronously on @p loop.
 *
 * @param cat         Output: request state. Zeroed by this call, except
 *                    @c cat->data. Must stay valid until @p on_close runs.
 * @param loop        Event loop to run on (Bare's loop, or uv_default_loop()).
 * @param ip          IPv4 or IPv6 literal (no DNS lookup).
 * @param port        TCP port, 1..65535.
 * @param payload     Bytes to send, as is; may be @c NULL if @p payload_len is
 *                    0. Not copied: must stay valid until @p on_close runs.
 * @param payload_len Number of bytes in @p payload; at most @c UINT_MAX.
 * @param timeout_ms  Idle timeout in milliseconds: it covers connecting and
 *                    each gap between received chunks. 0 disables it.
 * @param flags       ::ADDE_HALF_CLOSE or 0.
 * @param on_read     Called for every chunk received; may be @c NULL.
 * @param on_close    Called once at the end; may be @c NULL.
 *
 * @return 0 on success, after which @p on_close is guaranteed to run.
 *         A negative libuv error code (e.g. UV_EINVAL for a bad address or
 *         port, UV_E2BIG for a payload over @c UINT_MAX bytes) if the
 *         request could not start; then no callback runs.
 */
int
adde_start(adde_cat_t *cat, uv_loop_t *loop, const char *ip, int port, const char *payload, size_t payload_len, uint64_t timeout_ms, unsigned int flags, adde_read_cb on_read, adde_close_cb on_close);

/**
 * @brief Cancel a request.
 *
 * Closes the connection; @c on_close then runs with UV_ECANCELED. Does
 * nothing if the request never started or is already closing, so it is safe
 * to call more than once.
 *
 * @param cat The request.
 */
void
adde_abort(adde_cat_t *cat);

#endif /* ADDE_CORE_H */
