/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Thiago Marques
 */

/**
 * @file adde_core.c
 * @brief libuv TCP core. Public functions are documented in adde_core.h.
 *
 * Lifecycle of one request:
 *
 *   adde_start: uv_tcp_init + uv_timer_init + uv_tcp_connect
 *     -> adde__on_connect: uv_read_start + uv_write(payload)
 *       -> adde__on_write: uv_shutdown, only with ADDE_HALF_CLOSE
 *     -> adde__on_read: on_read(chunk) ... until EOF or an error
 *   any end (EOF, error, timeout, abort) -> adde__finish
 *     -> uv_close on both handles -> adde__on_handle_close -> on_close(status)
 */

#include "adde_core.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Teardown --------------------------------------------------------------- */

/**
 * @brief Close callback of both handles; reports the result after the last.
 *
 * on_close is the last thing that touches the request, so the caller may free
 * it from inside on_close.
 *
 * @param handle The TCP or timer handle that finished closing.
 */
static void
adde__on_handle_close(uv_handle_t *handle) {
  adde_cat_t *cat = (adde_cat_t *) handle->data;

  if (--cat->pending_closes == 0 && cat->on_close) {
    cat->on_close(cat, cat->status);
  }
}

/**
 * @brief The single exit path: close both handles and remember @p status.
 *
 * Only the first call has an effect, so EOF, errors, the timeout and
 * adde_abort() can all call it without coordinating. Pending requests
 * (connect, write, shutdown) then complete with UV_ECANCELED, before the
 * close callbacks run.
 *
 * @param cat    The request.
 * @param status 0 for a clean EOF, otherwise a negative libuv error code.
 */
static void
adde__finish(adde_cat_t *cat, int status) {
  if (cat->closing) return;

  cat->closing = 1;
  cat->status = status;
  cat->pending_closes = 2;

  uv_timer_stop(&cat->timer);
  uv_close((uv_handle_t *) &cat->timer, adde__on_handle_close);
  uv_close((uv_handle_t *) &cat->tcp, adde__on_handle_close);
}

void
adde_abort(adde_cat_t *cat) {
  if (!cat->started) return;

  adde__finish(cat, UV_ECANCELED);
}

/* Timeout ---------------------------------------------------------------- */

/**
 * @brief The idle timer fired: give up with UV_ETIMEDOUT.
 *
 * @param timer The request's timer.
 */
static void
adde__on_timeout(uv_timer_t *timer) {
  adde__finish((adde_cat_t *) timer->data, UV_ETIMEDOUT);
}

/**
 * @brief (Re)start the idle timer, unless timeouts are off or we are closing.
 *
 * uv_timer_start() on a running timer restarts it, so each call pushes the
 * deadline @c timeout_ms into the future.
 *
 * @param cat The request.
 */
static void
adde__arm_timer(adde_cat_t *cat) {
  if (cat->timeout_ms == 0 || cat->closing) return;

  uv_timer_start(&cat->timer, adde__on_timeout, cat->timeout_ms, 0);
}

/* Reading ---------------------------------------------------------------- */

/**
 * @brief Give libuv a buffer for the next read.
 *
 * A new buffer per read, freed in adde__on_read(). On allocation failure a
 * zero-length buffer makes libuv report UV_ENOBUFS to adde__on_read().
 *
 * @param handle         The TCP handle.
 * @param suggested_size Size libuv asks for (64 KiB).
 * @param buf            Output: the buffer.
 */
static void
adde__on_alloc(uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf) {
  char *base = (char *) malloc(suggested_size);

  *buf = uv_buf_init(base, base ? (unsigned int) suggested_size : 0);
}

/**
 * @brief Data, EOF or an error arrived.
 *
 * @param stream The TCP handle.
 * @param nread  > 0: bytes read; UV_EOF: the peer closed its side;
 *               other < 0: error; 0: nothing (EAGAIN).
 * @param buf    The buffer from adde__on_alloc(); always freed here.
 */
static void
adde__on_read(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf) {
  adde_cat_t *cat = (adde_cat_t *) stream->data;

  if (nread > 0) {
    adde__arm_timer(cat);

    if (cat->on_read && !cat->closing) cat->on_read(cat, buf->base, (size_t) nread);
  } else if (nread == UV_EOF) {
    adde__finish(cat, 0);
  } else if (nread < 0) {
    adde__finish(cat, (int) nread);
  }

  free(buf->base);
}

/* Writing ---------------------------------------------------------------- */

/**
 * @brief The half-close finished.
 *
 * Errors other than "not connected" or "cancelled" end the request. If the
 * peer is already gone, the read side reports the outcome instead.
 *
 * @param req    The shutdown request.
 * @param status 0 or a negative libuv error code.
 */
static void
adde__on_shutdown(uv_shutdown_t *req, int status) {
  adde_cat_t *cat = (adde_cat_t *) req->data;

  if (status < 0 && status != UV_ENOTCONN && status != UV_ECANCELED) {
    adde__finish(cat, status);
  }
}

/**
 * @brief Half-close: shut down our write side so the peer sees EOF.
 *
 * @param cat The request.
 */
static void
adde__shutdown(adde_cat_t *cat) {
  int err = uv_shutdown(&cat->shutdown_req, (uv_stream_t *) &cat->tcp, adde__on_shutdown);

  if (err < 0 && err != UV_ENOTCONN) adde__finish(cat, err);
}

/**
 * @brief The payload was written (or failed).
 *
 * @param req    The write request.
 * @param status 0 or a negative libuv error code.
 */
static void
adde__on_write(uv_write_t *req, int status) {
  adde_cat_t *cat = (adde_cat_t *) req->data;

  if (cat->closing) return;

  if (status < 0) {
    adde__finish(cat, status);
    return;
  }

  if (cat->flags & ADDE_HALF_CLOSE) adde__shutdown(cat);
}

/* Connecting ------------------------------------------------------------- */

/**
 * @brief The connection is up (or failed): start reading, then write.
 *
 * Reading starts before writing so no reply byte can be missed.
 *
 * @param req    The connect request.
 * @param status 0 or a negative libuv error code (e.g. UV_ECONNREFUSED).
 */
static void
adde__on_connect(uv_connect_t *req, int status) {
  adde_cat_t *cat = (adde_cat_t *) req->data;

  if (cat->closing) return;

  if (status < 0) {
    adde__finish(cat, status);
    return;
  }

  adde__arm_timer(cat);

  int err = uv_read_start((uv_stream_t *) &cat->tcp, adde__on_alloc, adde__on_read);
  if (err < 0) {
    adde__finish(cat, err);
    return;
  }

  if (cat->payload_len == 0) {
    if (cat->flags & ADDE_HALF_CLOSE) adde__shutdown(cat);
    return;
  }

  /*
   * One uv_write for the whole payload. libuv keeps writing until all of it
   * is sent or an error occurs, and only then calls adde__on_write, so there
   * are no partial writes to resume. There is no backpressure to handle
   * either: the payload is already in memory and nothing else is written.
   *
   * libuv does not copy the data: payload must outlive the request.
   * uv_buf_t.base is `char *` but uv_write never modifies it, so dropping
   * const is safe; going through uintptr_t states that intent (-Wcast-qual).
   */
  uv_buf_t buf = uv_buf_init((char *) (uintptr_t) cat->payload, (unsigned int) cat->payload_len);

  err = uv_write(&cat->write_req, (uv_stream_t *) &cat->tcp, &buf, 1, adde__on_write);
  if (err < 0) adde__finish(cat, err);
}

/* Public entry point ----------------------------------------------------- */

int
adde_start(adde_cat_t *cat, uv_loop_t *loop, const char *ip, int port, const char *payload, size_t payload_len, uint64_t timeout_ms, unsigned int flags, adde_read_cb on_read, adde_close_cb on_close) {
  int err;
  struct sockaddr_storage addr;

  if (cat == NULL || loop == NULL || ip == NULL) return UV_EINVAL;
  if (port < 1 || port > 65535) return UV_EINVAL;
  if (payload == NULL && payload_len > 0) return UV_EINVAL;
  if (payload_len > UINT_MAX) return UV_E2BIG; /* uv_buf_t length limit on Windows */

  /* Accept an IPv4 literal first, then IPv6. No DNS. */
  err = uv_ip4_addr(ip, port, (struct sockaddr_in *) &addr);
  if (err < 0) {
    err = uv_ip6_addr(ip, port, (struct sockaddr_in6 *) &addr);
    if (err < 0) return UV_EINVAL;
  }

  void *data = cat->data;
  memset(cat, 0, sizeof(*cat));
  cat->data = data;

  cat->payload = payload;
  cat->payload_len = payload_len;
  cat->timeout_ms = timeout_ms;
  cat->flags = flags;
  cat->on_read = on_read;
  cat->on_close = on_close;

  err = uv_tcp_init(loop, &cat->tcp);
  if (err < 0) return err;

  err = uv_timer_init(loop, &cat->timer);
  if (err < 0) {
    /* No callback is promised on error: close quietly. */
    uv_close((uv_handle_t *) &cat->tcp, NULL);
    return err;
  }

  cat->tcp.data = cat;
  cat->timer.data = cat;
  cat->connect_req.data = cat;
  cat->write_req.data = cat;
  cat->shutdown_req.data = cat;
  cat->started = 1;

  /* From here on every outcome is reported through on_close. */
  adde__arm_timer(cat);

  err = uv_tcp_connect(&cat->connect_req, &cat->tcp, (const struct sockaddr *) &addr, adde__on_connect);
  if (err < 0) adde__finish(cat, err);

  return 0;
}
