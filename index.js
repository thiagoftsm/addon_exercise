// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Thiago Marques

/**
 * @file index.js
 * @brief Public JS API of bare-addon-exercise.
 *
 * Validation, the Promise and joining the received chunks into one Buffer
 * happen here; the TCP work happens in the native addon (binding.c), which
 * runs the libuv core (adde_core.c) on Bare's event loop.
 */

const binding = require('./binding')

/** Default idle timeout in milliseconds, as ADDE_DEFAULT_TIMEOUT_MS in C. */
const DEFAULT_TIMEOUT = 5000

/** Half-close after sending by default, as ADDE_DEFAULT_HALF_CLOSE in C. */
const DEFAULT_HALF_CLOSE = true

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
 * @param {number} port TCP port, an integer from 1 to 65535.
 * @param {string | Buffer | ArrayBufferView} data Bytes to send, as is.
 *   Strings are encoded as UTF-8.
 * @param {object} [opts]
 * @param {number} [opts.timeout=5000] Idle timeout in milliseconds: it covers
 *   connecting and each gap between received chunks. 0 disables it.
 * @param {boolean} [opts.halfClose=true] Shut down the write side after
 *   sending, like ncat/socat. Set to false for servers that close without
 *   replying when the client half-closes (e.g. Cloudflare on 1.1.1.1:80).
 * @returns {Promise<Buffer>} Everything received, in order. Empty if the peer
 *   closed without sending anything.
 *
 * The promise rejects, before any I/O, with:
 * - `TypeError` (`code` `ERR_INVALID_ARG_TYPE`) for an argument of the wrong type
 * - `RangeError` (`code` `ERR_OUT_OF_RANGE`) for a bad port or timeout
 * - `Error` (`code` `EINVAL`) for a host that is not an IP literal
 *
 * and, once connected, with an `Error` whose `code` is the libuv error name
 * (`ECONNREFUSED`, `ETIMEDOUT`, `ECONNRESET`, ...) and with `address` and
 * `port` set to the target.
 */
function tcpCat(host, port, data, opts = {}) {
  return new Promise((resolve, reject) => {
    // Anything thrown here (validation, binding.start) rejects the promise.
    if (opts === null || opts === undefined) opts = {}

    if (typeof opts !== 'object') {
      throw typeError('opts must be an object')
    }

    if (typeof host !== 'string') {
      throw typeError('host must be a string')
    }

    if (typeof port !== 'number') {
      throw typeError('port must be a number')
    }

    if (!Number.isInteger(port) || port < 1 || port > 65535) {
      throw rangeError('port must be an integer from 1 to 65535')
    }

    const payload = toBuffer(data)

    const { timeout = DEFAULT_TIMEOUT, halfClose = DEFAULT_HALF_CLOSE } = opts

    if (typeof timeout !== 'number') {
      throw typeError('opts.timeout must be a number')
    }

    if (!Number.isSafeInteger(timeout) || timeout < 0) {
      throw rangeError('opts.timeout must be an integer >= 0 (milliseconds)')
    }

    if (typeof halfClose !== 'boolean') {
      throw typeError('opts.halfClose must be a boolean')
    }

    const request = new TcpCatRequest(host, port, resolve, reject)

    // The binding keeps the request alive until onclose, so the returned
    // handle is only needed to abort, which this API does not offer yet.
    binding.start(
      host,
      port,
      payload,
      timeout,
      halfClose,
      request,
      onread,
      onclose
    )
  })
}

/**
 * State of one call: where the chunks go and how to settle the promise.
 * Passed to the binding as `this` for onread/onclose, so one pair of
 * functions serves every request.
 */
class TcpCatRequest {
  /**
   * @param {string} host Target address, copied to errors.
   * @param {number} port Target port, copied to errors.
   * @param {(value: Buffer) => void} resolve Settles the promise with the data.
   * @param {(reason: Error) => void} reject Settles the promise with an error.
   */
  constructor(host, port, resolve, reject) {
    this.host = host
    this.port = port
    this.resolve = resolve
    this.reject = reject
    this.chunks = []
  }
}

/**
 * Binding callback for every received chunk. `this` is the TcpCatRequest.
 *
 * @param {ArrayBuffer} chunk A copy of the received bytes, owned by JS.
 */
function onread(chunk) {
  this.chunks.push(Buffer.from(chunk))
}

/**
 * Binding callback, called exactly once at the end. `this` is the TcpCatRequest.
 *
 * @param {Error | null | undefined} err `null` when the peer closed cleanly,
 *   otherwise an Error whose `code` is the libuv error name. `undefined` (no
 *   argument) means the binding could not create the Error, e.g. because the
 *   engine was out of memory: the request still failed.
 */
function onclose(err) {
  if (err !== null) {
    if (!(err instanceof Error)) {
      err = new Error('tcpCat: the request failed for an unknown reason')
      err.code = 'EUNKNOWN'
    }

    err.address = this.host
    err.port = this.port
    this.reject(err)
  } else {
    this.resolve(Buffer.concat(this.chunks))
  }

  this.chunks = []
}

/**
 * Turn the data argument into bytes for the binding, without copying
 * when it already is bytes. The binding copies them once when the request
 * starts, so the caller may reuse or detach its buffer right away.
 *
 * @param {string | Buffer | ArrayBufferView} data
 * @returns {Buffer}
 */
function toBuffer(data) {
  if (typeof data === 'string') return Buffer.from(data, 'utf8')

  if (Buffer.isBuffer(data)) return data

  // Any other view (Uint8Array, DataView, Uint16Array, ...): its raw bytes.
  if (ArrayBuffer.isView(data)) {
    return Buffer.from(data.buffer, data.byteOffset, data.byteLength)
  }

  throw typeError('data must be a string, a Buffer or an ArrayBufferView')
}

/**
 * @param {string} message
 * @returns {TypeError} With `code` `ERR_INVALID_ARG_TYPE`.
 */
function typeError(message) {
  const err = new TypeError(message)
  err.code = 'ERR_INVALID_ARG_TYPE'
  return err
}

/**
 * @param {string} message
 * @returns {RangeError} With `code` `ERR_OUT_OF_RANGE`.
 */
function rangeError(message) {
  const err = new RangeError(message)
  err.code = 'ERR_OUT_OF_RANGE'
  return err
}

module.exports = tcpCat
module.exports.tcpCat = tcpCat
