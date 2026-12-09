/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Thiago Marques
 */

/**
 * @file addon_exercise.h
 * @brief Public interface of addon_exercise: a TCP "cat" built on libuv.
 *
 * Connects to an IP address over TCP, sends a request and returns everything
 * the peer sends back until it closes the connection.
 *
 * Naming rule: every symbol uses the @c adde_ / @c ADDE_ prefix, unless Bare
 * forces a specific name.
 *
 * Argument order: output parameters come first, as in memcpy(dst, src, n).
 */

#ifndef ADDON_EXERCISE_H
#define ADDON_EXERCISE_H

#include "adde_core.h" /* the libuv TCP core this tester runs */

#include <stdint.h>
#include <stdio.h>
#include <uv.h>

/**
 * @name Command line defaults
 * Values used when an option is not given.
 * @{
 */
#define ADDE_DEFAULT_IP         "127.0.0.1" /**< localhost (an IP literal: no DNS lookup is done). */
#define ADDE_DEFAULT_PORT       18888       /**< Default TCP port. */
#define ADDE_DEFAULT_TIMEOUT_MS 5000        /**< Default idle timeout: 5 seconds. */
#define ADDE_DEFAULT_HALF_CLOSE 1           /**< Shut down the write side after sending, like ncat/socat/nc. */
/** @} */

/**
 * @brief Test server behaviours, selected with @c --serve MODE.
 *
 * The test server accepts a single connection and plays the peer each
 * self-test case (adde_test()) needs. Except in ::ADDE_SERVE_RESET, it always
 * reads everything the client sends before closing: closing with unread data
 * makes the kernel send RST, and the client would see ECONNRESET instead of
 * the reply under test.
 */
typedef enum {
  ADDE_SERVE_NONE = 0, /**< No @c --serve: run as the client (the default). */
  ADDE_SERVE_FIXED,    /**< Send a fixed reply with NUL, 0xff and invalid UTF-8, then close. */
  ADDE_SERVE_ECHO,     /**< Read until the client half-closes, send it all back, then close. */
  ADDE_SERVE_BIG,      /**< Send 5 MiB of binary data, then close. */
  ADDE_SERVE_CLOSE,    /**< Close without sending anything. */
  ADDE_SERVE_HANG,     /**< Read, but never reply (the client must time out). */
  ADDE_SERVE_DRIP,     /**< Send "0".."4" 100 ms apart (each chunk restarts an idle timeout), then close. */
  ADDE_SERVE_LATE,     /**< Wait 300 ms, send "late", then close (for @c --timeout 0). */
  ADDE_SERVE_PROBE,    /**< Reply "eof" if the client half-closed within 200 ms of its request, else "open". */
  ADDE_SERVE_RESET     /**< Send "partial", then abort the connection with RST. */
} adde_serve_mode_t;

/**
 * @brief Options collected from the command line, before any I/O happens.
 *
 * Filled by adde_parse(), starting from the @c ADDE_DEFAULT_* values. String
 * fields point into @c argv (or to a string literal for the default) and stay
 * valid for as long as @c argv does.
 */
typedef struct adde_options_s {
  const char *ip;          /**< @c --ip: IPv4/IPv6 literal (checked by adde_start(), not here). Default ::ADDE_DEFAULT_IP. With @c --serve, the address to listen on. */
  int port;                /**< @c --port: TCP port, 1..65535. Default ::ADDE_DEFAULT_PORT. Not used by @c --serve, which takes an ephemeral port. */
  uint64_t timeout_ms;     /**< @c --timeout: idle timeout in milliseconds, 0 = none. Default ::ADDE_DEFAULT_TIMEOUT_MS. */
  int half_close;          /**< Non-zero to shut down the write side after sending. Default ::ADDE_DEFAULT_HALF_CLOSE (on); @c --no-half-close clears it. */
  adde_serve_mode_t serve; /**< @c --serve MODE: run only the test server. Default ::ADDE_SERVE_NONE (client). */
  int test;                /**< Non-zero for @c --test: run the self-test (adde_test()). */
  char **test_cases;       /**< With @c --test: the test names given after the options (points into @c argv). */
  int test_case_count;     /**< Number of @c test_cases; 0 runs every test. */
} adde_options_t;

/**
 * @brief What the caller should do after adde_parse() returns.
 */
typedef enum {
  ADDE_PARSE_RUN = 0,  /**< Options are valid: continue with the request. */
  ADDE_PARSE_EXIT = 1, /**< @c --help or @c --version was printed: exit with status 0. */
  ADDE_PARSE_ERROR = 2 /**< Invalid usage, message already printed: exit with status 2. */
} adde_parse_result_t;

/**
 * @brief Print the usage text.
 *
 * @param out      Stream to write to: @c stdout for @c --help, @c stderr after
 *                 a usage error.
 * @param progname Program name shown in the text, usually @c argv[0].
 */
void
adde_help(FILE *out, const char *progname);

/**
 * @brief Parse the command line with getopt_long_only().
 *
 * Accepted options (long forms also work with a single dash, e.g. @c -ip).
 * Every option is optional:
 * - @c -i, @c --ip ADDRESS  (default ::ADDE_DEFAULT_IP)
 * - @c -p, @c --port PORT   (1..65535, default ::ADDE_DEFAULT_PORT)
 * - @c -t, @c --timeout MS  (default ::ADDE_DEFAULT_TIMEOUT_MS; 0 disables it)
 * - @c -s, @c --half-close     (default on, see ::ADDE_DEFAULT_HALF_CLOSE)
 * - @c -S, @c --no-half-close  (keep the write side open, like
 *   @c ncat @c --no-shutdown; needed by servers such as Cloudflare)
 * - @c -h, @c --help
 * - @c -v, @c --version
 * - @c --test [NAME...] (run the self-test; the names select tests)
 * - @c --serve MODE     (run only the test server, see ::adde_serve_mode_t;
 *   not with @c --test)
 *
 * Error messages and the help text are printed by this function, so the
 * caller only needs to map the result to an exit status. It fully resets
 * getopt (@c optind = 0), so it can be called more than once (e.g. from
 * tests).
 *
 * @param opts Output: always reset to the defaults first, then filled. Only
 *             meaningful when the result is ::ADDE_PARSE_RUN.
 * @param argc Argument count, as received by main().
 * @param argv Argument vector, as received by main(). @c argv[0] is used as
 *             the program name in messages.
 *
 * @return ::ADDE_PARSE_RUN if the options are valid, ::ADDE_PARSE_EXIT after
 *         @c --help / @c --version, ::ADDE_PARSE_ERROR on invalid usage.
 */
adde_parse_result_t
adde_parse(adde_options_t *opts, int argc, char *argv[]);

/**
 * @brief Run the self-test (@c --test [NAME...]).
 *
 * Each test runs on a fresh libuv loop: a built-in test server and the core
 * (adde_start(), as the client) both run on it, in this process, and the
 * results are compared in memory. The server uses libuv directly and shares
 * no code with adde_core.c, so the core is never both ends of a connection.
 *
 * Tests: parse_defaults, parse_values, parse_help, parse_errors,
 * start_errors, fixed, echo, request_bytes, empty_request, big, close,
 * half_close, no_half_close, refused, timeout, idle_timeout, no_timeout,
 * reset, abort, ipv6 (skipped without IPv6) and network (skipped unless the
 * environment has ADDE_NETWORK=1). The report is TAP on stdout.
 *
 * @param opts Parsed options; @c opts->test_cases selects tests (none = all).
 *
 * @return 0 if every test passed or was skipped, 1 if any failed, 2 if a
 *         test name is unknown.
 */
int
adde_test(const adde_options_t *opts);

/**
 * @brief Run only the test server (@c --serve MODE), for trying it by hand.
 *
 * Listens on @c opts->ip at an ephemeral port, prints the port on stdout,
 * serves one connection as @c opts->serve, then exits. No client within 20
 * seconds is an error.
 *
 * @param opts Parsed options; @c opts->serve must not be ::ADDE_SERVE_NONE.
 *
 * @return 0 after serving one connection, 1 on an error, 2 if @c opts->ip
 *         is not an IP address.
 */
int
adde_serve(const adde_options_t *opts);

#endif /* ADDON_EXERCISE_H */
