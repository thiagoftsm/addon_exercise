/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Thiago Marques
 */

/**
 * @file addon_exercise.c
 * @brief Command line tester for the libuv TCP core (adde_core.c).
 *
 * Parses the options, reads the request from stdin, runs it with
 * adde_start() and writes the response to stdout. It also carries the tests
 * of the core: @c --test runs them against a built-in test server, in this
 * process. Built only by the CMake CLI target (ADDE_BUILD_CLI=ON), never
 * into the Bare addon.
 *
 * Public functions are documented in addon_exercise.h.
 */

#include "addon_exercise.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

/* Defined by CMakeLists.txt from the project version. */
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "unknown"
#endif

/* Help ------------------------------------------------------------------- */

void
adde_help(FILE *out, const char *progname) {
  fprintf(out, "Usage: %s [OPTIONS] < request\n"
               "\n"
               "Connect to ADDRESS:PORT over TCP, send stdin and print everything\n"
               "received until the peer closes the connection.\n"
               "\n"
               "Options:\n"
               "  -i, --ip ADDRESS     IPv4 or IPv6 literal, no DNS (default: %s)\n"
               "  -p, --port PORT      TCP port, 1-65535 (default: %d)\n"
               "  -t, --timeout MS     idle timeout in milliseconds, 0 disables it\n"
               "                       (default: %d)\n"
               "  -s, --half-close     shut down the write side after sending, like\n"
               "                       ncat/socat/nc (default: on)\n"
               "  -S, --no-half-close  keep the write side open after sending, like\n"
               "                       ncat --no-shutdown (needed by some servers,\n"
               "                       e.g. Cloudflare on 1.1.1.1:80)\n"
               "  -h, --help           show this help and exit\n"
               "  -v, --version        show versions and exit\n"
               "\n"
               "Testing:\n"
               "      --test [NAME...] run the built-in tests of the core (all, or the\n"
               "                       ones named) against a built-in test server, in\n"
               "                       this process, then exit; ADDE_NETWORK=1 adds the\n"
               "                       test against the real 1.1.1.1:80\n"
               "      --serve MODE     run only the test server: listen on --ip at an\n"
               "                       ephemeral port (printed), serve one connection,\n"
               "                       then exit. MODE: fixed, echo, big, close, hang,\n"
               "                       drip, late, probe or reset\n"
               "\n"
               "Long options also work with a single dash (-ip, -port, ...).\n"
               "\n"
               "Example:\n"
               "  printf 'GET / HTTP/1.1\\r\\nHost: cloudflare.com\\r\\nConnection: close\\r\\n\\r\\n' \\\n"
               "    | %s --ip 1.1.1.1 --port 80 --no-half-close\n",
          progname,
          ADDE_DEFAULT_IP,
          ADDE_DEFAULT_PORT,
          ADDE_DEFAULT_TIMEOUT_MS,
          progname);
}

/* Parser ----------------------------------------------------------------- */

/**
 * @brief Parse a strict unsigned decimal number.
 *
 * Only digits are accepted: no sign, no leading spaces, no trailing
 * characters. This rejects inputs that strtoull() alone would accept, such as
 * "-5" (which wraps around), " 80" or "80abc".
 *
 * @param out Output: the parsed value. Only written on success.
 * @param s   String to parse; may be @c NULL (rejected).
 * @param max Largest accepted value (inclusive).
 *
 * @return 0 on success, -1 if @p s is not a valid number or is above @p max.
 */
static int
adde_parse_uint(unsigned long long *out, const char *s, unsigned long long max) {
  char *end = NULL;

  if (s == NULL || *s < '0' || *s > '9') return -1;

  errno = 0;
  unsigned long long v = strtoull(s, &end, 10);
  if (errno != 0 || *end != '\0' || v > max) return -1;

  *out = v;
  return 0;
}

/**
 * @brief Long-option values that have no short letter (beyond any char).
 */
enum {
  ADDE_OPT_SERVE = 256, /**< @c --serve MODE */
  ADDE_OPT_TEST         /**< @c --test */
};

/** @brief Name of each ::adde_serve_mode_t, as given to @c --serve. */
static const struct {
  const char *name;
  adde_serve_mode_t mode;
} adde_serve_modes[] = {
  {"fixed", ADDE_SERVE_FIXED},
  {"echo", ADDE_SERVE_ECHO},
  {"big", ADDE_SERVE_BIG},
  {"close", ADDE_SERVE_CLOSE},
  {"hang", ADDE_SERVE_HANG},
  {"drip", ADDE_SERVE_DRIP},
  {"late", ADDE_SERVE_LATE},
  {"probe", ADDE_SERVE_PROBE},
  {"reset", ADDE_SERVE_RESET},
};

/**
 * @brief Look up a test server mode by name.
 *
 * @param out  Output: the mode. Only written on success.
 * @param name Mode name given to @c --serve.
 *
 * @return 0 on success, -1 if @p name is not a known mode.
 */
static int
adde_parse_serve_mode(adde_serve_mode_t *out, const char *name) {
  for (size_t i = 0; i < sizeof(adde_serve_modes) / sizeof(adde_serve_modes[0]); i++) {
    if (strcmp(name, adde_serve_modes[i].name) == 0) {
      *out = adde_serve_modes[i].mode;
      return 0;
    }
  }

  return -1;
}

adde_parse_result_t
adde_parse(adde_options_t *opts, int argc, char *argv[]) {
  /*
   * Leading ':' makes getopt return ':' (not '?') for a missing argument,
   * and opterr = 0 stops it printing its own messages: we print ours.
   */
  static const char short_options[] = ":i:p:t:sShv";

  static const struct option long_options[] = {
    {"ip", required_argument, NULL, 'i'},
    {"port", required_argument, NULL, 'p'},
    {"timeout", required_argument, NULL, 't'},
    {"half-close", no_argument, NULL, 's'},
    {"no-half-close", no_argument, NULL, 'S'},
    {"help", no_argument, NULL, 'h'},
    {"version", no_argument, NULL, 'v'},
    {"serve", required_argument, NULL, ADDE_OPT_SERVE},
    {"test", no_argument, NULL, ADDE_OPT_TEST},
    {NULL, 0, NULL, 0},
  };

  const char *progname = argv[0];
  unsigned long long value;
  int c;

  memset(opts, 0, sizeof(*opts));
  opts->ip = ADDE_DEFAULT_IP;
  opts->port = ADDE_DEFAULT_PORT;
  opts->timeout_ms = ADDE_DEFAULT_TIMEOUT_MS;
  opts->half_close = ADDE_DEFAULT_HALF_CLOSE;

  opterr = 0;

  /*
   * optind = 0, not 1: it makes getopt reset all of its state. With 1, glibc
   * keeps a pointer into the previous call's argv and resumes from it, so a
   * second call sees garbage if that memory was reused, or if the previous
   * call stopped inside a group of short options. glibc, musl, the BSDs,
   * macOS and MinGW all treat optind = 0 as a full reset (the self-test's
   * parse_* cases call adde_parse() many times).
   */
  optind = 0;

  while ((c = getopt_long_only(argc, argv, short_options, long_options, NULL)) != -1) {
    switch (c) {
    case 'i':
      opts->ip = optarg;
      break;

    case 'p':
      if (adde_parse_uint(&value, optarg, 65535) < 0 || value == 0) {
        fprintf(stderr, "%s: invalid port '%s' (expected 1-65535)\n", progname, optarg);
        return ADDE_PARSE_ERROR;
      }
      opts->port = (int) value;
      break;

    case 't':
      if (adde_parse_uint(&value, optarg, UINT64_MAX) < 0) {
        fprintf(stderr, "%s: invalid timeout '%s' (expected milliseconds >= 0)\n", progname, optarg);
        return ADDE_PARSE_ERROR;
      }
      opts->timeout_ms = (uint64_t) value;
      break;

    case 's':
      opts->half_close = 1;
      break;

    case 'S':
      opts->half_close = 0;
      break;

    case 'h':
      adde_help(stdout, progname);
      return ADDE_PARSE_EXIT;

    case 'v':
      printf("addon_exercise %s (libuv %s)\n", PACKAGE_VERSION, uv_version_string());
      return ADDE_PARSE_EXIT;

    case ADDE_OPT_SERVE:
      if (adde_parse_serve_mode(&opts->serve, optarg) < 0) {
        fprintf(stderr, "%s: unknown server mode '%s' (see --help)\n", progname, optarg);
        return ADDE_PARSE_ERROR;
      }
      break;

    case ADDE_OPT_TEST:
      opts->test = 1;
      break;

    case ':':
      /* argv[optind - 1] is the option that is missing its value. */
      fprintf(stderr, "%s: option '%s' requires an argument\n", progname, argv[optind - 1]);
      adde_help(stderr, progname);
      return ADDE_PARSE_ERROR;

    case '?':
    default:
      fprintf(stderr, "%s: unknown option '%s'\n", progname, argv[optind - 1]);
      adde_help(stderr, progname);
      return ADDE_PARSE_ERROR;
    }
  }

  if (opts->test) {
    /* With --test, the remaining arguments name the tests to run. */
    opts->test_cases = argv + optind;
    opts->test_case_count = argc - optind;
  } else if (optind < argc) {
    fprintf(stderr, "%s: unexpected argument '%s'\n", progname, argv[optind]);
    adde_help(stderr, progname);
    return ADDE_PARSE_ERROR;
  }

  if (opts->test && opts->serve != ADDE_SERVE_NONE) {
    fprintf(stderr, "%s: --test and --serve cannot be combined\n", progname);
    return ADDE_PARSE_ERROR;
  }

  return ADDE_PARSE_RUN;
}

/* Request ---------------------------------------------------------------- */

/**
 * @brief Read a whole stream into a new buffer.
 *
 * @param out_len Output: number of bytes read. Only written on success.
 * @param f       Stream to read until EOF.
 *
 * @return A malloc()ed buffer (free() it), or @c NULL on read or memory
 *         error. An empty stream gives a valid buffer and 0.
 */
static char *
adde_read_all(size_t *out_len, FILE *f) {
  size_t cap = 4096, len = 0;
  char *buf = (char *) malloc(cap);
  if (buf == NULL) return NULL;

  for (;;) {
    if (len == cap) {
      char *next = (char *) realloc(buf, cap *= 2);
      if (next == NULL) {
        free(buf);
        return NULL;
      }
      buf = next;
    }

    size_t n = fread(buf + len, 1, cap - len, f);
    len += n;

    if (n == 0) {
      if (ferror(f)) {
        free(buf);
        return NULL;
      }
      break;
    }
  }

  *out_len = len;
  return buf;
}

/**
 * @brief Core callback: write each received chunk to stdout as it arrives.
 *
 * @param cat  The request.
 * @param data Bytes received.
 * @param len  Number of bytes.
 */
static void
adde_on_read(adde_cat_t *cat, const char *data, size_t len) {
  fwrite(data, 1, len, stdout);
}

/**
 * @brief Core callback: report a failure on stderr and set the exit status.
 *
 * @param cat    The request; @c cat->data points to the exit status.
 * @param status 0 for a clean close, otherwise a libuv error code.
 */
static void
adde_on_close(adde_cat_t *cat, int status) {
  int *exit_code = (int *) cat->data;

  if (status < 0) {
    fprintf(stderr, "addon_exercise: %s: %s\n", uv_err_name(status), uv_strerror(status));
    *exit_code = 1;
  }
}

/* Test server ------------------------------------------------------------ */

/*
 * The test server is the peer the self-test (--test) connects the core to.
 * It is written against libuv directly and shares no code with adde_core.c,
 * so a bug in the core can't hide itself by being on both ends of the
 * connection.
 *
 * Lifecycle: listen -> accept one connection (and stop listening) -> act as
 * the mode -> adde_server__end() sends FIN once everything is queued -> when
 * both FINs have been seen, adde_server__close() closes every handle.
 */

#if UV_VERSION_HEX < 0x012000
#error "libuv 1.32 or newer is required (uv_tcp_close_reset)"
#endif

#define ADDE_SERVE_ACCEPT_MS 20000             /**< Give up if no client connects in time. */
#define ADDE_SERVE_HANG_MS   20000             /**< How long "hang" stays silent before closing. */
#define ADDE_SERVE_BIG_LEN   (5 * 1024 * 1024) /**< Size of the "big" reply. */

/** @brief Reply of ::ADDE_SERVE_FIXED: text, NUL, 0xff and invalid UTF-8. */
static const char adde_serve_fixed[] = "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nhi\0\xff\xc3\x28\x80\n";

/** @brief A growable byte buffer. */
typedef struct adde_bytes_s {
  char *data; /**< malloc()ed storage, or @c NULL while empty. */
  size_t len; /**< Bytes in use. */
  size_t cap; /**< Bytes allocated. */
} adde_bytes_t;

/** @brief State of one test server run. */
typedef struct adde_server_s {
  adde_serve_mode_t mode;     /**< What to do with the connection. */
  uv_tcp_t listener;          /**< Listening socket; closed after the first accept. */
  uv_tcp_t conn;              /**< The accepted connection. */
  uv_timer_t timer;           /**< Accept timeout first, then the mode's timer. */
  uv_shutdown_t shutdown_req; /**< Our FIN, sent by adde_server__end(). */
  adde_bytes_t received;      /**< Every byte the client sent. */
  adde_bytes_t sent;          /**< Every byte we sent. */
  int accepted;               /**< @c conn is initialized. */
  int client_eof;             /**< The client sent FIN (half-close or close). */
  int ending;                 /**< adde_server__end() was called. */
  int ended;                  /**< Our FIN went out (or failed). */
  int probing;                /**< ::ADDE_SERVE_PROBE: the 200 ms window started. */
  int ticks;                  /**< ::ADDE_SERVE_DRIP: chunks sent so far. */
  int closing;                /**< adde_server__close() was called. */
  int status;                 /**< 0, or 1 after an error. */
} adde_server_t;

/* Started by adde_server__on_read() (probe), defined further down. */
static void
adde_server__on_timer(uv_timer_t *timer);

/** @brief A write request together with a copy of the bytes it sends. */
typedef struct adde_server_write_s {
  uv_write_t req; /**< Must stay first: the callback gets a pointer to it. */
  char data[];    /**< The bytes being written. */
} adde_server_write_t;

/**
 * @brief Byte @p i of the ::ADDE_SERVE_BIG reply.
 *
 * Every byte depends on its offset, so a lost, repeated or reordered chunk
 * changes the content.
 *
 * @param i Offset in the reply.
 *
 * @return (i * 31 + i / 65536) & 0xff.
 */
static unsigned char
adde_big_byte(size_t i) {
  return (unsigned char) ((i * 31 + i / 65536) & 0xff);
}

/**
 * @brief Append bytes to a buffer, growing it as needed.
 *
 * @param b    Output: the buffer to extend.
 * @param data Bytes to append.
 * @param len  Number of bytes.
 *
 * @return 0 on success, @c UV_ENOMEM if memory ran out (@p b is unchanged).
 */
static int
adde_bytes_append(adde_bytes_t *b, const char *data, size_t len) {
  if (len == 0) return 0;

  if (b->len + len > b->cap) {
    size_t cap = b->cap ? b->cap : 4096;
    while (cap < b->len + len)
      cap *= 2;

    char *next = (char *) realloc(b->data, cap);
    if (next == NULL) return UV_ENOMEM;

    b->data = next;
    b->cap = cap;
  }

  memcpy(b->data + b->len, data, len);
  b->len += len;
  return 0;
}

/**
 * @brief Free a buffer's storage and empty it.
 *
 * @param b The buffer.
 */
static void
adde_bytes_free(adde_bytes_t *b) {
  free(b->data);
  memset(b, 0, sizeof(*b));
}

/**
 * @brief Close every handle of the server (once).
 *
 * The loop that runs the server returns once the handles are closed.
 *
 * @param srv The server.
 */
static void
adde_server__close(adde_server_t *srv) {
  if (srv->closing) return;
  srv->closing = 1;

  uv_timer_stop(&srv->timer);
  uv_close((uv_handle_t *) &srv->timer, NULL);

  if (!uv_is_closing((uv_handle_t *) &srv->listener)) uv_close((uv_handle_t *) &srv->listener, NULL);

  if (srv->accepted && !uv_is_closing((uv_handle_t *) &srv->conn)) uv_close((uv_handle_t *) &srv->conn, NULL);
}

/**
 * @brief Write callback: frees the request and its copy of the data.
 *
 * @param req    The finished write (first member of adde_server_write_t).
 * @param status 0 or a libuv error; an error ends the run.
 */
static void
adde_server__on_write(uv_write_t *req, int status) {
  adde_server_t *srv = (adde_server_t *) req->data;

  free(req);

  if (status < 0 && status != UV_ECANCELED) adde_server__close(srv);
}

/**
 * @brief Queue bytes to the client and record them as sent.
 *
 * The bytes are copied, so @p data may be freed or reused right away.
 *
 * @param srv  The server.
 * @param data Bytes to send.
 * @param len  Number of bytes (at most @c UINT_MAX).
 */
static void
adde_server__send(adde_server_t *srv, const char *data, size_t len) {
  adde_server_write_t *w = (adde_server_write_t *) malloc(sizeof(*w) + len);

  if (w == NULL || adde_bytes_append(&srv->sent, data, len) != 0) {
    free(w);
    fprintf(stderr, "addon_exercise: out of memory\n");
    srv->status = 1;
    adde_server__close(srv);
    return;
  }

  if (len > 0) memcpy(w->data, data, len); /* data may be NULL when len is 0 */
  w->req.data = srv;

  uv_buf_t buf = uv_buf_init(w->data, (unsigned int) len);

  if (uv_write(&w->req, (uv_stream_t *) &srv->conn, &buf, 1, adde_server__on_write) < 0) {
    free(w);
    adde_server__close(srv);
  }
}

/**
 * @brief Shutdown callback: our FIN is out; close once the client's came too.
 *
 * @param req    The shutdown request.
 * @param status 0 or a libuv error.
 */
static void
adde_server__on_shutdown(uv_shutdown_t *req, int status) {
  adde_server_t *srv = (adde_server_t *) req->data;

  srv->ended = 1;

  if (srv->client_eof || status < 0) adde_server__close(srv);
}

/**
 * @brief Finish sending: queue our FIN after the pending writes (once).
 *
 * The connection stays open for reading, so whatever the client still sends
 * is read before the close and no RST is triggered.
 *
 * @param srv The server.
 */
static void
adde_server__end(adde_server_t *srv) {
  if (srv->ending || srv->closing) return;
  srv->ending = 1;

  srv->shutdown_req.data = srv;

  if (uv_shutdown(&srv->shutdown_req, (uv_stream_t *) &srv->conn, adde_server__on_shutdown) < 0) {
    adde_server__close(srv);
  }
}

/**
 * @brief Abort the connection with RST (::ADDE_SERVE_RESET).
 *
 * @param srv The server.
 */
static void
adde_server__reset(adde_server_t *srv) {
  /* uv_tcp_close_reset() sets SO_LINGER to 0 and closes the handle. */
  if (uv_tcp_close_reset(&srv->conn, NULL) < 0) srv->status = 1;

  adde_server__close(srv);
}

/**
 * @brief Allocation callback for reads: one malloc()ed buffer per read.
 *
 * @param handle         The connection.
 * @param suggested_size Size libuv suggests.
 * @param buf            Output: the buffer (zero length if malloc() failed,
 *                       which libuv reports as UV_ENOBUFS).
 */
static void
adde_server__on_alloc(uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf) {
  char *base = (char *) malloc(suggested_size);

  *buf = uv_buf_init(base, base ? (unsigned int) suggested_size : 0);
}

/**
 * @brief Read callback: record the bytes and react to the client's FIN.
 *
 * @param stream The connection.
 * @param nread  Bytes read, @c UV_EOF, or a libuv error.
 * @param buf    The buffer from adde_server__on_alloc().
 */
static void
adde_server__on_read(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf) {
  adde_server_t *srv = (adde_server_t *) stream->data;

  if (nread > 0) {
    if (adde_bytes_append(&srv->received, buf->base, (size_t) nread) != 0) {
      srv->status = 1;
      adde_server__close(srv);
    } else if (srv->mode == ADDE_SERVE_PROBE && !srv->probing) {
      /* The request arrived: give the client 200 ms to half-close. */
      srv->probing = 1;
      uv_timer_start(&srv->timer, adde_server__on_timer, 200, 0);
    }
  } else if (nread == UV_EOF) {
    srv->client_eof = 1;
    uv_read_stop(stream);

    if (srv->mode == ADDE_SERVE_ECHO) {
      adde_server__send(srv, srv->received.data, srv->received.len);
      adde_server__end(srv);
    } else if (srv->ended) {
      adde_server__close(srv);
    }
  } else if (nread < 0) {
    adde_server__close(srv);
  }

  free(buf->base);
}

/**
 * @brief Timer callback: the accept timeout, then each mode's delayed step.
 *
 * @param timer The server's timer.
 */
static void
adde_server__on_timer(uv_timer_t *timer) {
  adde_server_t *srv = (adde_server_t *) timer->data;
  char digit;

  if (!srv->accepted) {
    fprintf(stderr, "addon_exercise: no client connected within %d ms\n", ADDE_SERVE_ACCEPT_MS);
    srv->status = 1;
    adde_server__close(srv);
    return;
  }

  switch (srv->mode) {
  case ADDE_SERVE_DRIP:
    digit = (char) ('0' + srv->ticks);
    adde_server__send(srv, &digit, 1);

    if (++srv->ticks == 5) {
      uv_timer_stop(timer);
      adde_server__end(srv);
    }
    break;

  case ADDE_SERVE_LATE:
    adde_server__send(srv, "late", 4);
    adde_server__end(srv);
    break;

  case ADDE_SERVE_PROBE:
    if (srv->client_eof) {
      adde_server__send(srv, "eof", 3);
    } else {
      adde_server__send(srv, "open", 4);
    }
    adde_server__end(srv);
    break;

  case ADDE_SERVE_RESET:
    adde_server__reset(srv);
    break;

  case ADDE_SERVE_HANG:
    adde_server__close(srv);
    break;

  case ADDE_SERVE_NONE:
  case ADDE_SERVE_FIXED:
  case ADDE_SERVE_ECHO:
  case ADDE_SERVE_BIG:
  case ADDE_SERVE_CLOSE:
  default:
    break;
  }
}

/**
 * @brief Send the ::ADDE_SERVE_BIG reply (see adde_big_byte()).
 *
 * @param srv The server.
 */
static void
adde_server__send_big(adde_server_t *srv) {
  char *data = (char *) malloc(ADDE_SERVE_BIG_LEN);

  if (data == NULL) {
    fprintf(stderr, "addon_exercise: out of memory\n");
    srv->status = 1;
    adde_server__close(srv);
    return;
  }

  for (size_t i = 0; i < ADDE_SERVE_BIG_LEN; i++)
    data[i] = (char) adde_big_byte(i);

  adde_server__send(srv, data, ADDE_SERVE_BIG_LEN);
  free(data);
}

/**
 * @brief Connection callback: accept the one client and start the mode.
 *
 * @param listener The listening socket.
 * @param status   0, or a libuv error.
 */
static void
adde_server__on_connection(uv_stream_t *listener, int status) {
  adde_server_t *srv = (adde_server_t *) listener->data;

  if (srv->accepted || srv->closing) return;

  if (status < 0) {
    fprintf(stderr, "addon_exercise: accept: %s\n", uv_strerror(status));
    srv->status = 1;
    adde_server__close(srv);
    return;
  }

  uv_tcp_init(listener->loop, &srv->conn);
  srv->conn.data = srv;

  if (uv_accept(listener, (uv_stream_t *) &srv->conn) < 0) {
    uv_close((uv_handle_t *) &srv->conn, NULL);
    srv->status = 1;
    adde_server__close(srv);
    return;
  }

  srv->accepted = 1;
  uv_timer_stop(&srv->timer);

  /* One connection only: stop listening. */
  uv_close((uv_handle_t *) &srv->listener, NULL);

  uv_read_start((uv_stream_t *) &srv->conn, adde_server__on_alloc, adde_server__on_read);

  switch (srv->mode) {
  case ADDE_SERVE_FIXED:
    adde_server__send(srv, adde_serve_fixed, sizeof(adde_serve_fixed) - 1);
    adde_server__end(srv);
    break;

  case ADDE_SERVE_BIG:
    adde_server__send_big(srv);
    adde_server__end(srv);
    break;

  case ADDE_SERVE_CLOSE:
    adde_server__end(srv);
    break;

  case ADDE_SERVE_HANG:
    uv_timer_start(&srv->timer, adde_server__on_timer, ADDE_SERVE_HANG_MS, 0);
    break;

  case ADDE_SERVE_DRIP:
    uv_timer_start(&srv->timer, adde_server__on_timer, 100, 100);
    break;

  case ADDE_SERVE_LATE:
    uv_timer_start(&srv->timer, adde_server__on_timer, 300, 0);
    break;

  case ADDE_SERVE_RESET:
    adde_server__send(srv, "partial", 7);
    uv_timer_start(&srv->timer, adde_server__on_timer, 100, 0);
    break;

  case ADDE_SERVE_ECHO:  /* waits for the client's FIN in on_read */
  case ADDE_SERVE_PROBE: /* waits for the request in on_read */
  case ADDE_SERVE_NONE:
  default:
    break;
  }
}

/**
 * @brief Convert an IPv4 or IPv6 literal and a port to a socket address.
 *
 * @param out  Output: the address.
 * @param ip   IP literal.
 * @param port Port number.
 *
 * @return 0 on success, @c UV_EINVAL if @p ip is not an IP literal.
 */
static int
adde_server__addr(struct sockaddr_storage *out, const char *ip, int port) {
  if (uv_ip4_addr(ip, port, (struct sockaddr_in *) out) == 0) return 0;
  if (uv_ip6_addr(ip, port, (struct sockaddr_in6 *) out) == 0) return 0;
  return UV_EINVAL;
}

/**
 * @brief Read the port a bound TCP handle got.
 *
 * @param out_port Output: the port. Only written on success.
 * @param tcp      A bound handle.
 *
 * @return 0 on success, or a libuv error.
 */
static int
adde_server__port(int *out_port, const uv_tcp_t *tcp) {
  struct sockaddr_storage addr;
  int len = (int) sizeof(addr);

  int err = uv_tcp_getsockname(tcp, (struct sockaddr *) &addr, &len);
  if (err < 0) return err;

  if (addr.ss_family == AF_INET6) {
    *out_port = ntohs(((struct sockaddr_in6 *) &addr)->sin6_port);
  } else {
    *out_port = ntohs(((struct sockaddr_in *) &addr)->sin_port);
  }

  return 0;
}

/**
 * @brief Start a test server: listen on @p ip at an ephemeral port.
 *
 * On success the server runs on @p loop until it has served one connection
 * (or no client came within 20 seconds). On an error after the handles were
 * created, they are already closing: run @p loop to finish closing them.
 *
 * @param srv      Output: the server state, reset first.
 * @param out_port Output: the port it listens on. Only written on success.
 * @param loop     Loop to run on.
 * @param mode     Behaviour, not ::ADDE_SERVE_NONE.
 * @param ip       IPv4 or IPv6 literal to listen on.
 *
 * @return 0 on success, @c UV_EINVAL if @p ip is not an IP literal, or the
 *         libuv error from bind/listen (e.g. no IPv6 on this host).
 */
static int
adde_server__start(adde_server_t *srv, int *out_port, uv_loop_t *loop, adde_serve_mode_t mode, const char *ip) {
  struct sockaddr_storage addr;

  memset(srv, 0, sizeof(*srv));
  srv->mode = mode;

  int err = adde_server__addr(&addr, ip, 0);
  if (err < 0) return err;

  uv_tcp_init(loop, &srv->listener);
  uv_timer_init(loop, &srv->timer);
  srv->listener.data = srv;
  srv->timer.data = srv;

  err = uv_tcp_bind(&srv->listener, (const struct sockaddr *) &addr, 0);
  if (err == 0) err = uv_listen((uv_stream_t *) &srv->listener, 1, adde_server__on_connection);
  if (err == 0) err = adde_server__port(out_port, &srv->listener);

  if (err < 0) {
    adde_server__close(srv);
    return err;
  }

  uv_timer_start(&srv->timer, adde_server__on_timer, ADDE_SERVE_ACCEPT_MS, 0);
  return 0;
}

/**
 * @brief Find a TCP port that nothing listens on.
 *
 * Binds @p ip at port 0, reads the port the system picked and closes the
 * socket again, so connecting to it right after gives ECONNREFUSED.
 *
 * @param out_port Output: the port. Only written on success.
 * @param ip       IPv4 or IPv6 literal to bind.
 *
 * @return 0 on success, or a negative libuv error code.
 */
static int
adde_server__free_port(int *out_port, const char *ip) {
  struct sockaddr_storage addr;
  uv_loop_t loop;
  uv_tcp_t tcp;

  int err = adde_server__addr(&addr, ip, 0);
  if (err < 0) return err;

  err = uv_loop_init(&loop);
  if (err < 0) return err;

  uv_tcp_init(&loop, &tcp);

  err = uv_tcp_bind(&tcp, (const struct sockaddr *) &addr, 0);
  if (err == 0) err = adde_server__port(out_port, &tcp);

  uv_close((uv_handle_t *) &tcp, NULL);
  uv_run(&loop, UV_RUN_DEFAULT);
  uv_loop_close(&loop);

  return err;
}

int
adde_serve(const adde_options_t *opts) {
  adde_server_t srv;
  int port = 0;
  uv_loop_t *loop = uv_default_loop();

  int err = adde_server__start(&srv, &port, loop, opts->serve, opts->ip);

  if (err < 0) {
    fprintf(stderr, "addon_exercise: cannot listen on %s: %s\n", opts->ip, uv_strerror(err));
  } else {
    printf("%d\n", port);
    fflush(stdout);
  }

  uv_run(loop, UV_RUN_DEFAULT);

  int status = srv.status;
  if (uv_loop_close(loop) != 0) status = 1;

  adde_bytes_free(&srv.received);
  adde_bytes_free(&srv.sent);

  if (err == UV_EINVAL) return 2;
  if (err < 0) return 1;
  return status;
}

/* Self-test -------------------------------------------------------------- */

/*
 * --test runs each case below on a fresh libuv loop: the test server
 * (adde_server__start) and the code under test (adde_start, as the client)
 * both run on that loop, in this process, and the results are compared in
 * memory. Output is TAP: "ok N - name" or "not ok N - name", with "# ..."
 * lines explaining each failed check.
 */

#define ADDE_TEST_LIMIT_MS 15000 /**< A case still running after this is aborted and fails. */

/** @brief Progress of a self-test run. */
typedef struct adde_tests_s {
  int failed_checks; /**< Checks that failed in the current case. */
  const char *skip;  /**< Reason the current case was skipped, or @c NULL. */
} adde_tests_t;

/** @brief One client/server exchange run by adde_test__exchange(). */
typedef struct adde_exchange_s {
  uv_loop_t loop;          /**< The loop both ends run on. */
  adde_server_t server;    /**< The test server (unused when the mode is ::ADDE_SERVE_NONE). */
  int has_server;          /**< A server was started. */
  adde_cat_t cat;          /**< The client: the code under test. */
  uv_timer_t watchdog;     /**< Ends the exchange, or aborts it after ::ADDE_TEST_LIMIT_MS. */
  adde_bytes_t out;        /**< Every byte the client received. */
  int status;              /**< Status the client reported to on_close. */
  int closes;              /**< How many times on_close was called (must be 1). */
  int client_done;         /**< on_close was called, or adde_start() failed. */
  int timed_out;           /**< The watchdog had to abort the exchange. */
  uint64_t abort_after_ms; /**< If non-zero, call adde_abort() (twice) after this long. */
  int aborted;             /**< adde_abort() was called. */
  uint64_t start_ns;       /**< uv_hrtime() when the client started. */
  uint64_t elapsed_ms;     /**< From the start until on_close. */
} adde_exchange_t;

/**
 * @brief Record the result of one check; print it if it failed.
 *
 * @param t    Test run.
 * @param ok   Non-zero if the check held.
 * @param what Description of the check, printed on failure.
 *
 * @return @p ok, so callers can skip dependent checks.
 */
static int
adde_test__check(adde_tests_t *t, int ok, const char *what) {
  if (!ok) {
    printf("  # failed: %s\n", what);
    t->failed_checks++;
  }
  return ok;
}

/**
 * @brief Check a libuv status code, naming both codes on failure.
 *
 * @param t    Test run.
 * @param got  Status received.
 * @param want Status expected (0 or a libuv error code).
 * @param what Description of the check.
 */
static void
adde_test__check_status(adde_tests_t *t, int got, int want, const char *what) {
  if (got != want) {
    printf("  # failed: %s: got %s, expected %s\n", what, got ? uv_err_name(got) : "0", want ? uv_err_name(want) : "0");
    t->failed_checks++;
  }
}

/**
 * @brief Check that a buffer holds exactly the expected bytes.
 *
 * @param t    Test run.
 * @param got  Buffer to check.
 * @param want Expected bytes.
 * @param len  Number of expected bytes.
 * @param what Description of the check.
 */
static void
adde_test__check_bytes(adde_tests_t *t, const adde_bytes_t *got, const char *want, size_t len, const char *what) {
  if (got->len != len || (len > 0 && memcmp(got->data, want, len) != 0)) {
    printf("  # failed: %s: got %zu bytes, expected %zu\n", what, got->len, len);
    t->failed_checks++;
  }
}

/**
 * @brief Client callback: collect the bytes received.
 *
 * @param cat  The client; @c cat->data is the exchange.
 * @param data Bytes received.
 * @param len  Number of bytes.
 */
static void
adde_test__on_read(adde_cat_t *cat, const char *data, size_t len) {
  adde_exchange_t *x = (adde_exchange_t *) cat->data;

  if (adde_bytes_append(&x->out, data, len) != 0) x->status = UV_ENOMEM;
}

/**
 * @brief Client callback: record the result and how long it took.
 *
 * A "hang" server never closes by itself, so it is stopped here.
 *
 * @param cat    The client; @c cat->data is the exchange.
 * @param status 0 or a libuv error code.
 */
static void
adde_test__on_close(adde_cat_t *cat, int status) {
  adde_exchange_t *x = (adde_exchange_t *) cat->data;

  if (x->status == 0) x->status = status;
  x->closes++;
  x->client_done = 1;
  x->elapsed_ms = (uv_hrtime() - x->start_ns) / 1000000;

  if (x->has_server && x->server.mode == ADDE_SERVE_HANG) adde_server__close(&x->server);
}

/**
 * @brief Watchdog: ends the exchange once both ends are done, triggers the
 *        abort case, and aborts a run that takes too long.
 *
 * @param timer The exchange's watchdog timer.
 */
static void
adde_test__on_watchdog(uv_timer_t *timer) {
  adde_exchange_t *x = (adde_exchange_t *) timer->data;
  uint64_t elapsed_ms = (uv_hrtime() - x->start_ns) / 1000000;

  if (x->client_done && (!x->has_server || x->server.closing)) {
    uv_close((uv_handle_t *) timer, NULL);
    return;
  }

  if (x->abort_after_ms && !x->aborted && elapsed_ms >= x->abort_after_ms) {
    x->aborted = 1;
    adde_abort(&x->cat);
    adde_abort(&x->cat); /* a second abort must be a no-op */
  }

  if (elapsed_ms >= ADDE_TEST_LIMIT_MS && !x->timed_out) {
    x->timed_out = 1;
    adde_abort(&x->cat);
    if (x->has_server) adde_server__close(&x->server);
  }
}

/**
 * @brief Run one exchange: start a test server (unless @p mode is
 *        ::ADDE_SERVE_NONE), connect the core to it and run until both ends
 *        are done.
 *
 * Free the results with adde_test__exchange_free() afterwards.
 *
 * @param x          Output: the exchange and its results. Fields set before
 *                   the call are reset, except @c abort_after_ms.
 * @param mode       Server behaviour, or ::ADDE_SERVE_NONE for no server.
 * @param ip         Address for the server and the client.
 * @param port       Port to connect to when there is no server (ignored
 *                   otherwise).
 * @param request    Bytes the client sends.
 * @param len        Number of bytes.
 * @param timeout_ms Client idle timeout (0 = none).
 * @param flags      Client flags (::ADDE_HALF_CLOSE).
 *
 * @return 0 if the exchange ran (the client's outcome is in @c x->status),
 *         or the libuv error that kept the server or loop from starting.
 */
static int
adde_test__exchange(adde_exchange_t *x, adde_serve_mode_t mode, const char *ip, int port, const char *request, size_t len, uint64_t timeout_ms, unsigned int flags) {
  uint64_t abort_after_ms = x->abort_after_ms;

  memset(x, 0, sizeof(*x));
  x->abort_after_ms = abort_after_ms;

  int err = uv_loop_init(&x->loop);
  if (err < 0) return err;

  if (mode != ADDE_SERVE_NONE) {
    err = adde_server__start(&x->server, &port, &x->loop, mode, ip);
    x->has_server = err == 0;
  }

  if (err < 0) {
    uv_run(&x->loop, UV_RUN_DEFAULT);
    uv_loop_close(&x->loop);
    return err;
  }

  x->start_ns = uv_hrtime();

  uv_timer_init(&x->loop, &x->watchdog);
  x->watchdog.data = x;
  uv_timer_start(&x->watchdog, adde_test__on_watchdog, 10, 10);

  x->cat.data = x;
  err = adde_start(&x->cat, &x->loop, ip, port, request, len, timeout_ms, flags, adde_test__on_read, adde_test__on_close);

  if (err < 0) {
    /* No on_close follows a failed start. */
    x->status = err;
    x->client_done = 1;
    if (x->has_server) adde_server__close(&x->server);
  }

  uv_run(&x->loop, UV_RUN_DEFAULT);

  if (uv_loop_close(&x->loop) != 0) x->status = UV_EBUSY;

  return 0;
}

/**
 * @brief Free the buffers of an exchange.
 *
 * @param x The exchange.
 */
static void
adde_test__exchange_free(adde_exchange_t *x) {
  adde_bytes_free(&x->out);
  adde_bytes_free(&x->server.received);
  adde_bytes_free(&x->server.sent);
}

/**
 * @brief Run an exchange that must succeed and check the common results:
 *        it ran, on_close came exactly once with status 0, and the server
 *        received exactly the request.
 *
 * @param t          Test run.
 * @param x          Output: the exchange (see adde_test__exchange()).
 * @param mode       Server behaviour.
 * @param ip         Server and client address.
 * @param request    Bytes the client sends.
 * @param len        Number of bytes.
 * @param timeout_ms Client idle timeout (0 = none).
 * @param flags      Client flags.
 *
 * @return 0 if the exchange ran, -1 if it could not start (already reported).
 */
static int
adde_test__ok_exchange(adde_tests_t *t, adde_exchange_t *x, adde_serve_mode_t mode, const char *ip, const char *request, size_t len, uint64_t timeout_ms, unsigned int flags) {
  int err = adde_test__exchange(x, mode, ip, 0, request, len, timeout_ms, flags);
  if (err < 0) {
    printf("  # failed: test server: %s\n", uv_strerror(err));
    t->failed_checks++;
    return -1;
  }

  adde_test__check(t, !x->timed_out, "finished in time");
  adde_test__check(t, x->closes == 1, "on_close called exactly once");
  adde_test__check_status(t, x->status, 0, "status");
  adde_test__check_bytes(t, &x->server.received, request, len, "server received the request unchanged");
  return 0;
}

/* Cases: parsing ---------------------------------------------------------- */

/** @brief Saved stdout/stderr while they are muted. */
typedef struct adde_mute_s {
  int out; /**< Duplicate of the original stdout. */
  int err; /**< Duplicate of the original stderr. */
} adde_mute_t;

#ifdef _WIN32
#define adde_dup         _dup
#define adde_dup2        _dup2
#define adde_close       _close
#define ADDE_NULL_DEVICE "NUL"
#define adde_open_null() _open(ADDE_NULL_DEVICE, _O_WRONLY)
#else
#define adde_dup         dup
#define adde_dup2        dup2
#define adde_close       close
#define ADDE_NULL_DEVICE "/dev/null"
#define adde_open_null() open(ADDE_NULL_DEVICE, O_WRONLY)
#endif

/**
 * @brief Send stdout and stderr to the null device, so the parser's messages
 *        don't mix with the test report.
 *
 * @param saved Output: the original streams, for adde_test__unmute().
 */
static void
adde_test__mute(adde_mute_t *saved) {
  fflush(stdout);
  fflush(stderr);

  saved->out = adde_dup(fileno(stdout));
  saved->err = adde_dup(fileno(stderr));

  int null = adde_open_null();
  if (null >= 0) {
    adde_dup2(null, fileno(stdout));
    adde_dup2(null, fileno(stderr));
    adde_close(null);
  }
}

/**
 * @brief Restore the streams saved by adde_test__mute().
 *
 * @param saved The original streams.
 */
static void
adde_test__unmute(adde_mute_t *saved) {
  fflush(stdout);
  fflush(stderr);

  if (saved->out >= 0) {
    adde_dup2(saved->out, fileno(stdout));
    adde_close(saved->out);
  }

  if (saved->err >= 0) {
    adde_dup2(saved->err, fileno(stderr));
    adde_close(saved->err);
  }
}

/**
 * @brief Run adde_parse() on a command line, with its output muted.
 *
 * @param opts Output: the parsed options.
 * @param args The arguments after the program name, @c NULL-terminated
 *             (at most 15, each under 64 bytes).
 *
 * @return What adde_parse() returned.
 */
static adde_parse_result_t
adde_test__parse(adde_options_t *opts, const char *const *args) {
  /* getopt permutes argv, so it gets its own copy of the strings. */
  static char storage[16][64];
  char *argv[17];
  int argc = 0;

  snprintf(storage[0], sizeof(storage[0]), "%s", "addon_exercise");
  argv[argc++] = storage[0];

  for (; args[argc - 1] != NULL && argc < 16; argc++) {
    snprintf(storage[argc], sizeof(storage[argc]), "%s", args[argc - 1]);
    argv[argc] = storage[argc];
  }
  argv[argc] = NULL;

  adde_mute_t saved;
  adde_test__mute(&saved);
  adde_parse_result_t result = adde_parse(opts, argc, argv);
  adde_test__unmute(&saved);

  return result;
}

/**
 * @brief Case: no options give the documented defaults.
 *
 * @param t Test run.
 */
static void
adde_test_parse_defaults(adde_tests_t *t) {
  static const char *const args[] = {NULL};
  adde_options_t o;

  adde_test__check(t, adde_test__parse(&o, args) == ADDE_PARSE_RUN, "no options: run");
  adde_test__check(t, strcmp(o.ip, ADDE_DEFAULT_IP) == 0, "default ip");
  adde_test__check(t, o.port == ADDE_DEFAULT_PORT, "default port");
  adde_test__check(t, o.timeout_ms == ADDE_DEFAULT_TIMEOUT_MS, "default timeout");
  adde_test__check(t, o.half_close == ADDE_DEFAULT_HALF_CLOSE, "default half-close");
  adde_test__check(t, o.serve == ADDE_SERVE_NONE && !o.test, "client mode");
}

/**
 * @brief Case: every option is parsed into the right field, in short, long
 *        and single-dash long form.
 *
 * @param t Test run.
 */
static void
adde_test_parse_values(adde_tests_t *t) {
  static const char *const short_args[] = {"-i", "::1", "-p", "80", "-t", "0", "-S", NULL};
  static const char *const long_args[] = {"--ip", "10.0.0.1", "--port", "65535", "--timeout", "7", "--no-half-close", "--half-close", NULL};
  static const char *const single_dash[] = {"-ip", "1.2.3.4", "-port", "1", "-no-half-close", NULL};
  static const char *const serve_args[] = {"--serve", "echo", NULL};
  static const char *const test_args[] = {"--test", "fixed", "echo", NULL};
  adde_options_t o;

  if (adde_test__check(t, adde_test__parse(&o, short_args) == ADDE_PARSE_RUN, "short options: run")) {
    adde_test__check(t, strcmp(o.ip, "::1") == 0 && o.port == 80 && o.timeout_ms == 0 && !o.half_close, "short options: values");
  }

  if (adde_test__check(t, adde_test__parse(&o, long_args) == ADDE_PARSE_RUN, "long options: run")) {
    adde_test__check(t, strcmp(o.ip, "10.0.0.1") == 0 && o.port == 65535 && o.timeout_ms == 7, "long options: values");
    adde_test__check(t, o.half_close == 1, "the last of --no-half-close/--half-close wins");
  }

  if (adde_test__check(t, adde_test__parse(&o, single_dash) == ADDE_PARSE_RUN, "single-dash long options: run")) {
    adde_test__check(t, strcmp(o.ip, "1.2.3.4") == 0 && o.port == 1 && !o.half_close, "single-dash long options: values");
  }

  if (adde_test__check(t, adde_test__parse(&o, serve_args) == ADDE_PARSE_RUN, "--serve: run")) {
    adde_test__check(t, o.serve == ADDE_SERVE_ECHO, "--serve echo: mode");
  }

  if (adde_test__check(t, adde_test__parse(&o, test_args) == ADDE_PARSE_RUN, "--test with cases: run")) {
    adde_test__check(t, o.test && o.test_case_count == 2, "--test: two case names");
  }
}

/**
 * @brief Case: --help and --version end the program successfully.
 *
 * @param t Test run.
 */
static void
adde_test_parse_help(adde_tests_t *t) {
  static const char *const help[] = {"--help", NULL};
  static const char *const help_short[] = {"-h", NULL};
  static const char *const version[] = {"--version", NULL};
  static const char *const version_short[] = {"-v", NULL};
  adde_options_t o;

  adde_test__check(t, adde_test__parse(&o, help) == ADDE_PARSE_EXIT, "--help: exit 0");
  adde_test__check(t, adde_test__parse(&o, help_short) == ADDE_PARSE_EXIT, "-h: exit 0");
  adde_test__check(t, adde_test__parse(&o, version) == ADDE_PARSE_EXIT, "--version: exit 0");
  adde_test__check(t, adde_test__parse(&o, version_short) == ADDE_PARSE_EXIT, "-v: exit 0");
}

/**
 * @brief Case: invalid command lines are usage errors.
 *
 * @param t Test run.
 */
static void
adde_test_parse_errors(adde_tests_t *t) {
  static const struct {
    const char *what;
    const char *const args[4];
  } cases[] = {
    {"port 0", {"-p", "0", NULL}},
    {"port 70000", {"-p", "70000", NULL}},
    {"port 80x", {"-p", "80x", NULL}},
    {"empty port", {"-p", "", NULL}},
    {"negative timeout", {"-t", "-1", NULL}},
    {"fractional timeout", {"-t", "1.5", NULL}},
    {"missing value", {"-p", NULL}},
    {"unknown option", {"--bogus", NULL}},
    {"unexpected argument", {"extra", NULL}},
    {"unknown server mode", {"--serve", "bogus", NULL}},
    {"--serve with --test", {"--serve", "echo", "--test", NULL}},
  };

  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    adde_options_t o;
    adde_test__check(t, adde_test__parse(&o, cases[i].args) == ADDE_PARSE_ERROR, cases[i].what);
  }
}

/**
 * @brief Case: adde_start() rejects bad arguments synchronously, without
 *        calling on_close.
 *
 * @param t Test run.
 */
static void
adde_test_start_errors(adde_tests_t *t) {
  static const struct {
    const char *what;
    const char *ip;
    int port;
  } cases[] = {
    {"not an IP", "not-an-ip", 80},
    {"hostname instead of IP", "localhost", 80},
    {"port 0", "127.0.0.1", 0},
    {"port 70000", "127.0.0.1", 70000},
  };

  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    adde_exchange_t x = {0};
    adde_test__exchange(&x, ADDE_SERVE_NONE, cases[i].ip, cases[i].port, "x", 1, 1000, ADDE_HALF_CLOSE);
    adde_test__check_status(t, x.status, UV_EINVAL, cases[i].what);
    adde_test__check(t, x.closes == 0, "no on_close after a failed start");
    adde_test__exchange_free(&x);
  }
}

/* Cases: data ------------------------------------------------------------- */

/**
 * @brief Case: a fixed reply arrives byte for byte.
 *
 * @param t Test run.
 */
static void
adde_test_fixed(adde_tests_t *t) {
  static const char request[] = "GET / HTTP/1.1\r\n\r\n";
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_FIXED, "127.0.0.1", request, sizeof(request) - 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, adde_serve_fixed, sizeof(adde_serve_fixed) - 1, "reply");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: the request makes the round trip through an echo server.
 *
 * @param t Test run.
 */
static void
adde_test_echo(adde_tests_t *t) {
  static const char request[] = "hello, tcpCat";
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_ECHO, "127.0.0.1", request, sizeof(request) - 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, request, sizeof(request) - 1, "echo");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: requests are sent unchanged: the malformed request from the
 *        exercise, and bytes that break text handling.
 *
 * @param t Test run.
 */
static void
adde_test_request_bytes(adde_tests_t *t) {
  /* The blank line comes before Host: malformed, but it must go out as is. */
  static const char gist[] = "GET / HTTP/1.1\r\n\r\nHost: cloudflare.com\r\n";
  static const char binary[] = {0x00, 0x01, (char) 0xff, (char) 0xfe, (char) 0xc3, 0x28, 0x00, (char) 0x80, '\n', '\r'};
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_ECHO, "127.0.0.1", gist, sizeof(gist) - 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, gist, sizeof(gist) - 1, "gist request echoed");
  }
  adde_test__exchange_free(&x);

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_ECHO, "127.0.0.1", binary, sizeof(binary), 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, binary, sizeof(binary), "binary request echoed");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: an empty request is allowed.
 *
 * @param t Test run.
 */
static void
adde_test_empty_request(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_ECHO, "127.0.0.1", "", 0, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, "", 0, "empty reply");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: 5 MiB arrive complete and in order.
 *
 * @param t Test run.
 */
static void
adde_test_big(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_BIG, "127.0.0.1", "x", 1, 5000, ADDE_HALF_CLOSE) == 0 && adde_test__check(t, x.out.len == ADDE_SERVE_BIG_LEN, "5 MiB received")) {
    size_t bad = 0;
    for (size_t i = 0; i < x.out.len; i++) {
      if ((unsigned char) x.out.data[i] != adde_big_byte(i)) bad++;
    }
    adde_test__check(t, bad == 0, "content in order");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: a server that closes without replying gives an empty reply
 *        and success.
 *
 * @param t Test run.
 */
static void
adde_test_close(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_CLOSE, "127.0.0.1", "anything", 8, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, "", 0, "empty reply");
  }
  adde_test__exchange_free(&x);
}

/* Cases: half-close ------------------------------------------------------- */

/**
 * @brief Case: with ::ADDE_HALF_CLOSE the server sees EOF after the request.
 *
 * @param t Test run.
 */
static void
adde_test_half_close(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_PROBE, "127.0.0.1", "x", 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, "eof", 3, "server saw EOF");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: without ::ADDE_HALF_CLOSE the write side stays open.
 *
 * @param t Test run.
 */
static void
adde_test_no_half_close(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_PROBE, "127.0.0.1", "x", 1, 5000, 0) == 0) {
    adde_test__check_bytes(t, &x.out, "open", 4, "server saw no EOF");
  }
  adde_test__exchange_free(&x);
}

/* Cases: errors and timeouts ---------------------------------------------- */

/**
 * @brief Case: nothing listening gives ECONNREFUSED.
 *
 * @param t Test run.
 */
static void
adde_test_refused(adde_tests_t *t) {
  adde_exchange_t x = {0};
  int port;

  int err = adde_server__free_port(&port, "127.0.0.1");
  if (err < 0) {
    printf("  # failed: no free port: %s\n", uv_strerror(err));
    t->failed_checks++;
    return;
  }

  if (adde_test__exchange(&x, ADDE_SERVE_NONE, "127.0.0.1", port, "x", 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_status(t, x.status, UV_ECONNREFUSED, "status");
    adde_test__check(t, x.closes == 1, "on_close called exactly once");
    adde_test__check(t, x.out.len == 0, "nothing received");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: a silent server gives ETIMEDOUT after the idle timeout.
 *
 * @param t Test run.
 */
static void
adde_test_timeout(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__exchange(&x, ADDE_SERVE_HANG, "127.0.0.1", 0, "x", 1, 300, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_status(t, x.status, UV_ETIMEDOUT, "status");
    adde_test__check(t, x.closes == 1, "on_close called exactly once");
    adde_test__check(t, x.elapsed_ms >= 250 && x.elapsed_ms < 2000, "timed out after about 300 ms");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: the timeout counts idle time; each chunk restarts it.
 *
 * Five chunks 100 ms apart take 500 ms in all, more than the 300 ms
 * timeout, but the gap between chunks never reaches it.
 *
 * @param t Test run.
 */
static void
adde_test_idle_timeout(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_DRIP, "127.0.0.1", "x", 1, 300, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, "01234", 5, "all chunks");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: a timeout of 0 disables it.
 *
 * @param t Test run.
 */
static void
adde_test_no_timeout(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__ok_exchange(t, &x, ADDE_SERVE_LATE, "127.0.0.1", "x", 1, 0, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_bytes(t, &x.out, "late", 4, "late reply");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: a reset from the server is an error, even after part of a
 *        reply arrived.
 *
 * @param t Test run.
 */
static void
adde_test_reset(adde_tests_t *t) {
  adde_exchange_t x = {0};

  if (adde_test__exchange(&x, ADDE_SERVE_RESET, "127.0.0.1", 0, "x", 1, 5000, ADDE_HALF_CLOSE) == 0) {
    /* Linux reports the RST on the read (ECONNRESET); a system that hits it
       on a write reports EPIPE. */
    adde_test__check(t, x.status == UV_ECONNRESET || x.status == UV_EPIPE, "status is ECONNRESET or EPIPE");
    adde_test__check(t, x.closes == 1, "on_close called exactly once");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: adde_abort() ends a request with ECANCELED, once, and a
 *        second abort does nothing.
 *
 * @param t Test run.
 */
static void
adde_test_abort(adde_tests_t *t) {
  adde_exchange_t x = {0};
  x.abort_after_ms = 100;

  if (adde_test__exchange(&x, ADDE_SERVE_HANG, "127.0.0.1", 0, "x", 1, 5000, ADDE_HALF_CLOSE) == 0) {
    adde_test__check_status(t, x.status, UV_ECANCELED, "status");
    adde_test__check(t, x.closes == 1, "on_close called exactly once");
    adde_test__check(t, x.elapsed_ms < 1000, "aborted promptly");
  }
  adde_test__exchange_free(&x);
}

/* Cases: addresses and network -------------------------------------------- */

/**
 * @brief Case: IPv6 loopback; skipped if this host has none.
 *
 * @param t Test run.
 */
static void
adde_test_ipv6(adde_tests_t *t) {
  static const char request[] = "over v6";
  adde_exchange_t x = {0};

  int err = adde_test__exchange(&x, ADDE_SERVE_ECHO, "::1", 0, request, sizeof(request) - 1, 5000, ADDE_HALF_CLOSE);

  if (err < 0) {
    t->skip = "IPv6 loopback not available";
  } else {
    adde_test__check_status(t, x.status, 0, "status");
    adde_test__check_bytes(t, &x.out, request, sizeof(request) - 1, "echo");
  }
  adde_test__exchange_free(&x);
}

/**
 * @brief Case: the real Cloudflare server; only with ADDE_NETWORK=1.
 *
 * Cloudflare replies 301 when the client keeps its write side open, and
 * nothing when it half-closes.
 *
 * @param t Test run.
 */
static void
adde_test_network(adde_tests_t *t) {
  static const char request[] = "GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n";
  const char *network = getenv("ADDE_NETWORK");
  adde_exchange_t x = {0};

  if (network == NULL || strcmp(network, "1") != 0) {
    t->skip = "set ADDE_NETWORK=1 to run";
    return;
  }

  adde_test__exchange(&x, ADDE_SERVE_NONE, "1.1.1.1", 80, request, sizeof(request) - 1, 10000, 0);
  adde_test__check_status(t, x.status, 0, "no half-close: status");
  adde_test__check(t, x.out.len >= 12 && memcmp(x.out.data, "HTTP/1.1 301", 12) == 0, "no half-close: HTTP/1.1 301");
  adde_test__exchange_free(&x);

  adde_test__exchange(&x, ADDE_SERVE_NONE, "1.1.1.1", 80, request, sizeof(request) - 1, 10000, ADDE_HALF_CLOSE);
  adde_test__check_status(t, x.status, 0, "half-close: status");
  adde_test__check(t, x.out.len == 0, "half-close: empty reply");
  adde_test__exchange_free(&x);
}

/* Runner ------------------------------------------------------------------ */

/** @brief Every self-test case, in the order they run. */
static const struct {
  const char *name;
  void (*run)(adde_tests_t *t);
} adde_tests[] = {
  {"parse_defaults", adde_test_parse_defaults},
  {"parse_values", adde_test_parse_values},
  {"parse_help", adde_test_parse_help},
  {"parse_errors", adde_test_parse_errors},
  {"start_errors", adde_test_start_errors},
  {"fixed", adde_test_fixed},
  {"echo", adde_test_echo},
  {"request_bytes", adde_test_request_bytes},
  {"empty_request", adde_test_empty_request},
  {"big", adde_test_big},
  {"close", adde_test_close},
  {"half_close", adde_test_half_close},
  {"no_half_close", adde_test_no_half_close},
  {"refused", adde_test_refused},
  {"timeout", adde_test_timeout},
  {"idle_timeout", adde_test_idle_timeout},
  {"no_timeout", adde_test_no_timeout},
  {"reset", adde_test_reset},
  {"abort", adde_test_abort},
  {"ipv6", adde_test_ipv6},
  {"network", adde_test_network},
};

#define ADDE_TEST_COUNT (sizeof(adde_tests) / sizeof(adde_tests[0]))

/**
 * @brief Whether a case was selected on the command line.
 *
 * @param opts Parsed options.
 * @param name Case name.
 *
 * @return Non-zero if no cases were named, or @p name is one of them.
 */
static int
adde_test__selected(const adde_options_t *opts, const char *name) {
  if (opts->test_case_count == 0) return 1;

  for (int i = 0; i < opts->test_case_count; i++) {
    if (strcmp(opts->test_cases[i], name) == 0) return 1;
  }

  return 0;
}

int
adde_test(const adde_options_t *opts) {
  /* Reject unknown case names before running anything. */
  for (int i = 0; i < opts->test_case_count; i++) {
    size_t j = 0;
    while (j < ADDE_TEST_COUNT && strcmp(opts->test_cases[i], adde_tests[j].name) != 0)
      j++;

    if (j == ADDE_TEST_COUNT) {
      fprintf(stderr, "addon_exercise: unknown test '%s'. Tests:", opts->test_cases[i]);
      for (j = 0; j < ADDE_TEST_COUNT; j++)
        fprintf(stderr, " %s", adde_tests[j].name);
      fprintf(stderr, "\n");
      return 2;
    }
  }

  int n = 0, failed = 0;

  printf("TAP version 13\n");

  for (size_t i = 0; i < ADDE_TEST_COUNT; i++) {
    if (!adde_test__selected(opts, adde_tests[i].name)) continue;

    adde_tests_t t = {0};
    n++;

    adde_tests[i].run(&t);

    if (t.skip != NULL) {
      printf("ok %d - %s # SKIP %s\n", n, adde_tests[i].name, t.skip);
    } else if (t.failed_checks == 0) {
      printf("ok %d - %s\n", n, adde_tests[i].name);
    } else {
      printf("not ok %d - %s\n", n, adde_tests[i].name);
      failed++;
    }
    fflush(stdout);
  }

  printf("1..%d\n", n);

  if (failed > 0) {
    printf("# %d of %d failed\n", failed, n);
    return 1;
  }

  printf("# all passed\n");
  return 0;
}

/* Main ------------------------------------------------------------------- */

/**
 * @brief Program entry point.
 *
 * Parses the command line with adde_parse(), reads the request from stdin,
 * runs it on the default libuv loop with adde_start() (adde_core.h) and
 * writes the response to stdout. @c --test runs adde_test() instead, and
 * @c --serve adde_serve().
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 *
 * @return 0 on success (or after @c --help / @c --version), 1 on a network
 *         or I/O error, 2 on a usage error (including an invalid address).
 *         With @c --test or @c --serve, see adde_test() and adde_serve().
 */
int
main(int argc, char *argv[]) {
  adde_options_t opts;

  switch (adde_parse(&opts, argc, argv)) {
  case ADDE_PARSE_RUN:
    break;
  case ADDE_PARSE_EXIT:
    return 0;
  case ADDE_PARSE_ERROR:
  default:
    return 2;
  }

#ifdef SIGPIPE
  /*
   * A write to a connection the peer has closed raises SIGPIPE, which kills
   * the process by default. Ignore it, as ncat does, so the write fails with
   * EPIPE and is reported instead. It matters most for --test, where the
   * test server and the client share this process.
   */
  signal(SIGPIPE, SIG_IGN);
#endif

  if (opts.test) return adde_test(&opts);

  if (opts.serve != ADDE_SERVE_NONE) return adde_serve(&opts);

#ifdef _WIN32
  /* Keep \r\n and binary bytes intact. */
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif

  size_t payload_len = 0;
  char *payload = adde_read_all(&payload_len, stdin);
  if (payload == NULL) {
    fprintf(stderr, "%s: failed to read stdin\n", argv[0]);
    return 1;
  }

  int exit_code = 0;
  uv_loop_t *loop = uv_default_loop();

  adde_cat_t cat;
  cat.data = &exit_code;

  int err = adde_start(&cat, loop, opts.ip, opts.port, payload, payload_len, opts.timeout_ms, opts.half_close ? ADDE_HALF_CLOSE : 0, adde_on_read, adde_on_close);
  if (err < 0) {
    fprintf(stderr, "%s: cannot connect to %s port %d: %s\n", argv[0], opts.ip, opts.port, uv_strerror(err));
    free(payload);
    return 2;
  }

  uv_run(loop, UV_RUN_DEFAULT);

  if (uv_loop_close(loop) != 0) exit_code = 1;

  if (fflush(stdout) != 0) exit_code = 1;
  free(payload);

  return exit_code;
}
