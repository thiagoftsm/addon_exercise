/**
 * @file index.js
 * @brief Public JS API of bare-addon-exercise.
 *
 * Validation, the Promise and joining the received chunks into one Buffer
 * happen here; the TCP work happens in the native addon (binding.c).
 *
 * Status: skeleton. The body comes in STEP_BY_STEP.md step 5.
 */

const binding = require('./binding') // eslint-disable-line no-unused-vars

/**
 * Connect to an IP address over TCP, send `data` and resolve with every byte
 * the peer sends back until it closes the connection.
 *
 * @example
 * const response = await tcpCat(
 *   '1.1.1.1',
 *   80,
 *   'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n',
 *   { halfClose: false } // Cloudflare drops half-closed connections
 * )
 *
 * @param {string} host IPv4 or IPv6 literal (no DNS lookup).
 * @param {number} port TCP port, 1-65535.
 * @param {string | Buffer} data Bytes to send, as is. Strings are encoded as UTF-8.
 * @param {object} [opts]
 * @param {number} [opts.timeout=5000] Idle timeout in milliseconds; 0 disables it.
 * @param {boolean} [opts.halfClose=true] Shut down the write side after sending,
 *   like ncat/socat. Set to false for servers that close without replying.
 * @returns {Promise<Buffer>} Everything received, in order.
 * @throws {TypeError} If an argument is invalid (before any I/O).
 * @throws {Error} With `code` set to the libuv error name, e.g.
 *   `ECONNREFUSED` or `ETIMEDOUT`.
 */
async function tcpCat(host, port, data, opts = {}) {}

module.exports = tcpCat
