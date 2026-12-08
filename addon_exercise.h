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

#include <stdint.h>
#include <stdio.h>
#include <uv.h>

/**
 * @brief Options collected from the command line, before any I/O happens.
 *
 * Filled by adde_parse(). String fields point into @c argv and stay valid for
 * as long as @c argv does.
 */
typedef struct adde_options_s {
  const char *ip;      /**< @c --ip: IPv4/IPv6 literal (checked later, step 1b.2). */
  int port;            /**< @c --port: TCP port, 1..65535. */
  uint64_t timeout_ms; /**< @c --timeout: idle timeout in milliseconds, 0 = none. */
  int half_close;      /**< @c --half-close: non-zero to shut down the write side after sending. */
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
 * Accepted options (long forms also work with a single dash, e.g. @c -ip):
 * - @c -i, @c --ip ADDRESS  (required)
 * - @c -p, @c --port PORT   (required, 1..65535)
 * - @c -t, @c --timeout MS  (default 0, no timeout)
 * - @c -s, @c --half-close
 * - @c -h, @c --help
 * - @c -v, @c --version
 *
 * Error messages and the help text are printed by this function, so the
 * caller only needs to map the result to an exit status. It resets
 * @c optind, so it can be called more than once (e.g. from tests).
 *
 * @param opts Output: always zeroed first, then filled. Only meaningful when
 *             the result is ::ADDE_PARSE_RUN.
 * @param argc Argument count, as received by main().
 * @param argv Argument vector, as received by main(). @c argv[0] is used as
 *             the program name in messages.
 *
 * @return ::ADDE_PARSE_RUN if the options are valid, ::ADDE_PARSE_EXIT after
 *         @c --help / @c --version, ::ADDE_PARSE_ERROR on invalid usage.
 */
adde_parse_result_t
adde_parse(adde_options_t *opts, int argc, char *argv[]);

#endif /* ADDON_EXERCISE_H */
