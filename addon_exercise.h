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

#include "adde_core.h" /* the libuv TCP core this tester runs */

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
 * @brief Options collected from the command line, before any I/O happens.
 *
 * Filled by adde_parse(), starting from the @c ADDE_DEFAULT_* values. String
 * fields point into @c argv (or to a string literal for the default) and stay
 * valid for as long as @c argv does.
 */
typedef struct adde_options_s {
  const char *ip;      /**< @c --ip: IPv4/IPv6 literal (checked later, step 1b.2). Default ::ADDE_DEFAULT_IP. */
  int port;            /**< @c --port: TCP port, 1..65535. Default ::ADDE_DEFAULT_PORT. */
  uint64_t timeout_ms; /**< @c --timeout: idle timeout in milliseconds, 0 = none. Default ::ADDE_DEFAULT_TIMEOUT_MS. */
  int half_close;      /**< Non-zero to shut down the write side after sending. Default ::ADDE_DEFAULT_HALF_CLOSE (on); @c --no-half-close clears it. */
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
 *
 * Error messages and the help text are printed by this function, so the
 * caller only needs to map the result to an exit status. It resets
 * @c optind, so it can be called more than once (e.g. from tests).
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

#endif /* ADDON_EXERCISE_H */
