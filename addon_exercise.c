/**
 * @file addon_exercise.c
 * @brief Command line tester for the libuv TCP core (adde_core.c).
 *
 * Parses the options, reads the request from stdin, runs it with
 * adde_start() and writes the response to stdout. Built only by the CMake CLI
 * target (ADDE_BUILD_CLI=ON), never into the Bare addon.
 *
 * Public functions are documented in addon_exercise.h.
 */

#include "addon_exercise.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

/* Defined by CMakeLists.txt from the project version. */
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "unknown"
#endif

/* Help ------------------------------------------------------------------- */

void
adde_help(FILE *out, const char *progname) {
  fprintf(out,
          "Usage: %s [OPTIONS] < request\n"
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
          "Long options also work with a single dash (-ip, -port, ...).\n"
          "\n"
          "Example:\n"
          "  printf 'GET / HTTP/1.1\\r\\nHost: cloudflare.com\\r\\nConnection: close\\r\\n\\r\\n' \\\n"
          "    | %s --ip 1.1.1.1 --port 80 --no-half-close\n",
          progname, ADDE_DEFAULT_IP, ADDE_DEFAULT_PORT, ADDE_DEFAULT_TIMEOUT_MS, progname);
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
  optind = 1;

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

  if (optind < argc) {
    fprintf(stderr, "%s: unexpected argument '%s'\n", progname, argv[optind]);
    adde_help(stderr, progname);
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

/* Main ------------------------------------------------------------------- */

/**
 * @brief Program entry point.
 *
 * Parses the command line with adde_parse(), reads the request from stdin,
 * runs it on the default libuv loop with adde_start() (adde_core.h) and
 * writes the response to stdout.
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 *
 * @return 0 on success (or after @c --help / @c --version), 1 on a network
 *         or I/O error, 2 on a usage error (including an invalid address).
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
