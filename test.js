// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Thiago Marques

const test = require('brittle')
const tcp = require('bare-tcp')
const env = require('bare-env')
const { spawn } = require('bare-subprocess')
const tcpCat = require('.')

// Every test runs against a local bare-tcp server on an ephemeral port, so the
// suite needs no network. The only exception is the Cloudflare test at the
// end, which runs only when TCPCAT_NETWORK=1 is set.
//
// Rule for the servers below: they always read what the client sends. If a
// server closed a socket with unread data in its receive buffer, the kernel
// would answer with RST and the client would see ECONNRESET instead of the
// reply under test.

// The request from the exercise, byte for byte. It is malformed (the blank
// line comes before the Host header), which is why tcpCat must never touch it.
const GIST_REQUEST = 'GET / HTTP/1.1\r\n\r\nHost: cloudflare.com\r\n'

// A well-formed version, used against the real Cloudflare server.
const CLOUDFLARE_REQUEST =
  'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n'

// Bytes that break naive string handling: NUL, 0xff and invalid UTF-8.
const BINARY = Buffer.from([
  0x00, 0x01, 0xff, 0xfe, 0xc3, 0x28, 0x00, 0x80, 0x0a, 0x0d
])

test('module exports tcpCat as default and named export', (t) => {
  t.is(typeof tcpCat, 'function')
  t.is(tcpCat.tcpCat, tcpCat)
})

test('fixed reply: resolves with exactly what the server sent', async (t) => {
  const reply = Buffer.from('HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi')

  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    socket.end(reply)
  })

  const res = await tcpCat('127.0.0.1', port, 'GET / HTTP/1.1\r\n\r\n')

  t.ok(Buffer.isBuffer(res), 'result is a Buffer')
  t.alike(res, reply)
})

test('echo: payload makes the round trip intact (half-close default)', async (t) => {
  const port = await listen(t, echo)

  const res = await tcpCat('127.0.0.1', port, 'hello, tcpCat')

  t.is(res.toString(), 'hello, tcpCat')
})

test('byte-for-byte: the server receives exactly what was sent', async (t) => {
  const payloads = [
    Buffer.from(GIST_REQUEST),
    BINARY,
    Buffer.from('ascii only'),
    Buffer.alloc(256 * 1024, 0xab)
  ]

  for (const payload of payloads) {
    let received = null

    const port = await listen(t, (socket) => {
      const chunks = []
      socket.on('data', (chunk) => chunks.push(chunk))
      socket.on('end', () => {
        received = Buffer.concat(chunks)
        socket.end('ok')
      })
    })

    const res = await tcpCat('127.0.0.1', port, payload)

    t.is(res.toString(), 'ok')
    t.ok(
      received !== null && received.equals(payload),
      `${payload.byteLength} bytes unchanged`
    )
  }
})

test('data types: string, Buffer, Uint8Array, Uint16Array and DataView', async (t) => {
  const port = await listen(t, echo)

  const u16 = new Uint16Array([0x4241, 0x4443]) // "ABCD" in little endian
  const u8 = new Uint8Array([1, 2, 3, 4, 5, 6]).subarray(2, 5) // view with an offset

  t.alike(
    await tcpCat('127.0.0.1', port, 'é€😀'),
    Buffer.from('é€😀'),
    'string as UTF-8'
  )
  t.alike(await tcpCat('127.0.0.1', port, BINARY), BINARY, 'Buffer')
  t.alike(
    await tcpCat('127.0.0.1', port, u8),
    Buffer.from([3, 4, 5]),
    'Uint8Array subarray'
  )
  t.is((await tcpCat('127.0.0.1', port, u16)).toString(), 'ABCD', 'Uint16Array')
  t.alike(
    await tcpCat(
      '127.0.0.1',
      port,
      new DataView(BINARY.buffer, BINARY.byteOffset, 4)
    ),
    BINARY.subarray(0, 4),
    'DataView'
  )
})

test('payload is copied: changing or detaching it after the call is safe', async (t) => {
  // libuv writes the payload only once the connection is up, after tcpCat()
  // has returned. The binding must send its own copy: the caller may reuse the
  // buffer, or detach it with transfer(), which frees or moves its memory.
  const port = await listen(t, echo)

  const changed = Buffer.alloc(256 * 1024, 0x61)
  const expected = Buffer.from(changed)
  const pending = tcpCat('127.0.0.1', port, changed)
  changed.fill(0)
  t.ok(
    (await pending).equals(expected),
    'sent the bytes as they were at the call'
  )

  const detached = Buffer.alloc(1024 * 1024, 0x62)
  const expectedDetached = Buffer.from(detached)
  const pendingDetached = tcpCat('127.0.0.1', port, detached)
  detached.buffer.transfer(16)
  t.ok(detached.buffer.detached, 'the caller detached its buffer')
  t.ok(
    (await pendingDetached).equals(expectedDetached),
    'sent the bytes as they were at the call'
  )
})

test('halfClose: true sends EOF, halfClose: false does not', async (t) => {
  // The server waits briefly after the request arrives, then reports whether
  // it saw the client's EOF (a half-close) in that time.
  const port = await listen(t, (socket) => {
    let sawEnd = false
    socket.on('end', () => {
      sawEnd = true
    })
    socket.once('data', () => {
      setTimeout(() => socket.end(sawEnd ? 'eof' : 'open'), 200)
    })
  })

  t.is((await tcpCat('127.0.0.1', port, 'x')).toString(), 'eof', 'default')
  t.is(
    (await tcpCat('127.0.0.1', port, 'x', { halfClose: true })).toString(),
    'eof',
    'true'
  )
  t.is(
    (await tcpCat('127.0.0.1', port, 'x', { halfClose: false })).toString(),
    'open',
    'false'
  )
})

test('large response: 5 MB of binary arrives complete and in order', async (t) => {
  const big = Buffer.alloc(5 * 1024 * 1024)
  for (let i = 0; i < big.byteLength; i++) big[i] = (i * 31 + (i >>> 16)) & 0xff

  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    socket.end(big)
  })

  const res = await tcpCat('127.0.0.1', port, 'GET /big\r\n\r\n')

  t.is(res.byteLength, big.byteLength, 'length')
  t.ok(res.equals(big), 'content')
})

test('binary response is not altered', async (t) => {
  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    socket.end(BINARY)
  })

  t.alike(await tcpCat('127.0.0.1', port, 'x'), BINARY)
})

test('empty response: server closes without sending', async (t) => {
  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    socket.end()
  })

  const res = await tcpCat('127.0.0.1', port, 'anything')

  t.ok(Buffer.isBuffer(res), 'result is a Buffer')
  t.is(res.byteLength, 0)
})

test('empty payload is allowed', async (t) => {
  const port = await listen(t, echo)

  const res = await tcpCat('127.0.0.1', port, '')

  t.is(res.byteLength, 0)
})

test('connection refused rejects with ECONNREFUSED, address and port', async (t) => {
  const port = await freePort()

  const err = await rejection(tcpCat('127.0.0.1', port, 'x'))

  t.is(err.code, 'ECONNREFUSED')
  t.is(err.address, '127.0.0.1')
  t.is(err.port, port)
})

test('timeout: a silent server rejects with ETIMEDOUT', async (t) => {
  const port = await listen(t, (socket) => socket.on('data', noop))

  const start = Date.now()
  const err = await rejection(tcpCat('127.0.0.1', port, 'x', { timeout: 200 }))
  const elapsed = Date.now() - start

  t.is(err.code, 'ETIMEDOUT')
  t.is(err.port, port)
  t.ok(elapsed >= 150 && elapsed < 2000, `rejected after ${elapsed} ms`)
})

test('timeout is an idle timeout: each chunk restarts it', async (t) => {
  // Five chunks 100 ms apart take 500 ms in total, more than the 300 ms
  // timeout, but the gap between chunks never reaches it.
  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    let n = 0
    const timer = setInterval(() => {
      socket.write(String(n++))
      if (n === 5) {
        clearInterval(timer)
        socket.end()
      }
    }, 100)
    socket.on('close', () => clearInterval(timer))
  })

  const res = await tcpCat('127.0.0.1', port, 'x', { timeout: 300 })

  t.is(res.toString(), '01234')
})

test('timeout: 0 disables the timeout', async (t) => {
  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    const timer = setTimeout(() => socket.end('late'), 300)
    socket.on('close', () => clearTimeout(timer))
  })

  t.is(
    (await tcpCat('127.0.0.1', port, 'x', { timeout: 0 })).toString(),
    'late'
  )
})

test('connection reset by the server rejects with ECONNRESET', async (t) => {
  // A TCP stack answers with RST, not FIN, when a socket is closed while
  // received data is still unread. The server pauses its socket and the
  // client sends 4 MB, more than bare-tcp reads ahead on its own, so unread
  // bytes are left in the kernel buffer when the server destroys the socket.
  // The server also sends part of a reply first: a reset must still reject,
  // not resolve with the partial data.
  const port = await listen(t, (socket) => {
    socket.pause()
    socket.write('partial reply')
    const timer = setTimeout(() => socket.destroy(), 100)
    socket.on('close', () => clearTimeout(timer))
  })

  const err = await rejection(
    tcpCat('127.0.0.1', port, Buffer.alloc(4 * 1024 * 1024, 0x61))
  )

  // Linux reports the RST on the read side (ECONNRESET). Other systems may
  // hit it first on the pending write, which libuv reports as EPIPE.
  t.ok(
    err.code === 'ECONNRESET' || err.code === 'EPIPE',
    `rejected with ${err.code}`
  )
  t.is(err.address, '127.0.0.1')
  t.is(err.port, port)
})

test('invalid arguments reject before any I/O', async (t) => {
  let connections = 0
  const port = await listen(t, (socket) => {
    connections++
    echo(socket)
  })

  const cases = [
    [[123, port, 'x'], TypeError, 'ERR_INVALID_ARG_TYPE', 'host not a string'],
    [['not-an-ip', port, 'x'], Error, 'EINVAL', 'host not an IP'],
    [['localhost', port, 'x'], Error, 'EINVAL', 'hostname instead of IP'],
    [
      ['127.0.0.1', '80', 'x'],
      TypeError,
      'ERR_INVALID_ARG_TYPE',
      'port as string'
    ],
    [['127.0.0.1', 0, 'x'], RangeError, 'ERR_OUT_OF_RANGE', 'port 0'],
    [['127.0.0.1', 70000, 'x'], RangeError, 'ERR_OUT_OF_RANGE', 'port 70000'],
    [['127.0.0.1', 80.5, 'x'], RangeError, 'ERR_OUT_OF_RANGE', 'port 80.5'],
    [['127.0.0.1', NaN, 'x'], RangeError, 'ERR_OUT_OF_RANGE', 'port NaN'],
    [['127.0.0.1', port, 42], TypeError, 'ERR_INVALID_ARG_TYPE', 'data number'],
    [['127.0.0.1', port, null], TypeError, 'ERR_INVALID_ARG_TYPE', 'data null'],
    [['127.0.0.1', port, {}], TypeError, 'ERR_INVALID_ARG_TYPE', 'data object'],
    [
      ['127.0.0.1', port, 'x', 'opts'],
      TypeError,
      'ERR_INVALID_ARG_TYPE',
      'opts string'
    ],
    [
      ['127.0.0.1', port, 'x', { timeout: -1 }],
      RangeError,
      'ERR_OUT_OF_RANGE',
      'timeout -1'
    ],
    [
      ['127.0.0.1', port, 'x', { timeout: 1.5 }],
      RangeError,
      'ERR_OUT_OF_RANGE',
      'timeout 1.5'
    ],
    [
      ['127.0.0.1', port, 'x', { timeout: '1' }],
      TypeError,
      'ERR_INVALID_ARG_TYPE',
      'timeout string'
    ],
    [
      ['127.0.0.1', port, 'x', { halfClose: 1 }],
      TypeError,
      'ERR_INVALID_ARG_TYPE',
      'halfClose 1'
    ]
  ]

  for (const [args, Type, code, name] of cases) {
    let promise = null
    try {
      promise = tcpCat(...args)
    } catch (err) {
      t.fail(
        `${name}: threw synchronously instead of rejecting (${err.message})`
      )
      continue
    }

    const err = await rejection(promise)
    t.ok(err instanceof Type, `${name}: ${Type.name}`)
    t.is(err.code, code, `${name}: ${code}`)
  }

  t.is(connections, 0, 'no connection was opened')
})

test('opts null or undefined uses the defaults', async (t) => {
  const port = await listen(t, echo)

  t.is((await tcpCat('127.0.0.1', port, 'a', null)).toString(), 'a')
  t.is((await tcpCat('127.0.0.1', port, 'b', undefined)).toString(), 'b')
})

test('50 concurrent requests each get their own response', async (t) => {
  const port = await listen(t, echo)

  const requests = []
  for (let i = 0; i < 50; i++)
    requests.push(tcpCat('127.0.0.1', port, `request ${i}`))

  const results = await Promise.all(requests)

  let mismatches = 0
  for (let i = 0; i < 50; i++) {
    if (results[i].toString() !== `request ${i}`) mismatches++
  }

  t.is(mismatches, 0)
})

test('concurrent successes and failures do not interfere', async (t) => {
  const port = await listen(t, echo)
  const closed = await freePort()

  const [ok, refused, bad] = await Promise.allSettled([
    tcpCat('127.0.0.1', port, 'fine'),
    tcpCat('127.0.0.1', closed, 'x'),
    tcpCat('nope', port, 'x')
  ])

  t.is(ok.status, 'fulfilled')
  t.is(ok.value.toString(), 'fine')
  t.is(refused.reason.code, 'ECONNREFUSED')
  t.is(bad.reason.code, 'EINVAL')
})

test('IPv6 loopback (::1)', async (t) => {
  let port
  try {
    port = await listen(t, echo, '::1')
  } catch {
    t.comment('IPv6 loopback not available, skipping')
    t.pass()
    return
  }

  t.is((await tcpCat('::1', port, 'over v6')).toString(), 'over v6')
})

// Exiting Bare while requests are in flight must tear the addon down cleanly
// and promptly: no crash, no abort, no output, the requested exit code, and no
// waiting for a request's own timeout (5 s by default) to expire. Calling
// Bare.exit() here would end the test runner itself, so each case runs in a
// child Bare process.

test('child process: a request that completes normally (harness check)', async (t) => {
  const port = await listen(t, echo)

  const child = await runChild(`
    tcpCat('127.0.0.1', ${port}, 'from child').then((res) => {
      console.log(res.toString())
    })
  `)

  t.is(child.stdout, 'from child\n', 'child printed the reply')
  t.is(child.stderr, '')
  t.is(child.exitCode, 0)
  t.is(child.signalCode, null)
  t.ok(child.elapsed < 3000, `exited promptly (${child.elapsed} ms)`)
})

test('exit while waiting for a reply', async (t) => {
  let connected = false
  const port = await listen(t, (socket) => {
    connected = true
    socket.on('data', noop) // never replies
  })

  const child = await runChild(`
    tcpCat('127.0.0.1', ${port}, 'x').then(
      () => console.log('resolved'),
      (err) => console.log('rejected', err.code)
    )
    setTimeout(() => Bare.exit(0), 200)
  `)

  t.ok(connected, 'the request reached the server')
  t.is(child.stdout, '', 'the promise never settles after exit')
  t.is(child.stderr, '')
  t.is(child.exitCode, 0)
  t.is(child.signalCode, null)
  t.ok(child.elapsed < 3000, `exited promptly (${child.elapsed} ms)`)
})

test('exit in the middle of a stream of data', async (t) => {
  const chunk = Buffer.alloc(64 * 1024, 0x62)
  let written = 0

  const port = await listen(t, (socket) => {
    socket.on('data', noop)
    const timer = setInterval(() => {
      socket.write(chunk)
      written += chunk.byteLength
    }, 5)
    socket.on('close', () => clearInterval(timer))
  })

  const child = await runChild(`
    tcpCat('127.0.0.1', ${port}, 'x', { timeout: 0 }).then(
      () => console.log('resolved'),
      (err) => console.log('rejected', err.code)
    )
    setTimeout(() => Bare.exit(0), 300)
  `)

  t.ok(written > 0, `server had sent ${written} bytes`)
  t.is(child.stdout, '')
  t.is(child.stderr, '')
  t.is(child.exitCode, 0)
  t.is(child.signalCode, null)
  t.ok(child.elapsed < 3000, `exited promptly (${child.elapsed} ms)`)
})

test('exit with many requests in flight, some still connecting', async (t) => {
  const port = await listen(t, (socket) => socket.on('data', noop))
  const closed = await freePort()

  // Bare.exit() runs in the same tick as the calls, so some requests are still
  // connecting, one has already failed to start, and one is being refused.
  const child = await runChild(`
    const noop = () => {}
    for (let i = 0; i < 20; i++) tcpCat('127.0.0.1', ${port}, 'x').catch(noop)
    tcpCat('127.0.0.1', ${closed}, 'x').catch(noop)
    tcpCat('not-an-ip', ${port}, 'x').catch(noop)
    Bare.exit(0)
  `)

  t.is(child.stdout, '')
  t.is(child.stderr, '')
  t.is(child.exitCode, 0)
  t.is(child.signalCode, null)
  t.ok(child.elapsed < 3000, `exited promptly (${child.elapsed} ms)`)
})

test('exit with a non-zero code is passed through', async (t) => {
  const port = await listen(t, (socket) => socket.on('data', noop))

  const child = await runChild(`
    tcpCat('127.0.0.1', ${port}, 'x')
    setTimeout(() => Bare.exit(3), 100)
  `)

  t.is(child.stderr, '')
  t.is(child.exitCode, 3)
  t.is(child.signalCode, null)
  t.ok(child.elapsed < 3000, `exited promptly (${child.elapsed} ms)`)
})

test(
  'network: 1.1.1.1:80 (set TCPCAT_NETWORK=1 to run)',
  { skip: env.TCPCAT_NETWORK !== '1', timeout: 30000 },
  async (t) => {
    const res = await tcpCat('1.1.1.1', 80, CLOUDFLARE_REQUEST, {
      halfClose: false
    })
    t.ok(
      res.toString().startsWith('HTTP/1.1 301'),
      'halfClose: false gets a 301'
    )

    // Cloudflare drops a connection as soon as the client half-closes, so the
    // default gets an empty reply. This documents the trade-off.
    const def = await tcpCat('1.1.1.1', 80, CLOUDFLARE_REQUEST)
    t.is(def.byteLength, 0, 'default half-close gets an empty reply')
  }
)

/**
 * Runs a snippet in a separate Bare process, with `tcpCat` already loaded from
 * this package, and collects its output and exit status.
 *
 * @param {string} body JavaScript source to run after `tcpCat` is loaded
 * @param {number} [timeout] milliseconds before the child is killed
 * @returns {Promise<{stdout: string, stderr: string, exitCode: number | null, signalCode: string | null, elapsed: number}>}
 */
function runChild(body, timeout = 10000) {
  const source = `const tcpCat = require(${JSON.stringify(__dirname)})\n${body}`

  return new Promise((resolve, reject) => {
    const start = Date.now()
    const child = spawn(Bare.argv[0], ['-e', source], {
      stdio: ['ignore', 'pipe', 'pipe']
    })

    const stdout = []
    const stderr = []
    child.stdout.on('data', (data) => stdout.push(data))
    child.stderr.on('data', (data) => stderr.push(data))

    const timer = setTimeout(() => {
      child.kill()
      reject(new Error(`child did not exit within ${timeout} ms`))
    }, timeout)

    child.on('close', (exitCode, signalCode) => {
      clearTimeout(timer)
      resolve({
        stdout: Buffer.concat(stdout).toString(),
        stderr: Buffer.concat(stderr).toString(),
        exitCode,
        signalCode,
        elapsed: Date.now() - start
      })
    })
  })
}

/**
 * Starts a TCP server on an ephemeral port and closes it, with any open
 * sockets, when the test ends.
 *
 * @param {object} t brittle test object
 * @param {(socket: object) => void} onconnection connection handler
 * @param {string} [host] address to listen on
 * @returns {Promise<number>} the port the server listens on
 */
async function listen(t, onconnection, host = '127.0.0.1') {
  const server = tcp.createServer(onconnection)
  const sockets = new Set()

  server.on('connection', (socket) => {
    sockets.add(socket)
    socket.on('error', noop)
    socket.on('close', () => sockets.delete(socket))
  })

  await new Promise((resolve, reject) => {
    server.once('error', reject)
    server.listen(0, host, () => {
      server.off('error', reject)
      resolve()
    })
  })

  t.teardown(
    () =>
      new Promise((resolve) => {
        for (const socket of sockets) socket.destroy()
        server.close(resolve)
      })
  )

  return server.address().port
}

/**
 * Finds a port with nothing listening on it, by binding an ephemeral port and
 * closing it again.
 *
 * @returns {Promise<number>} a currently free port
 */
function freePort() {
  return new Promise((resolve, reject) => {
    const server = tcp.createServer()
    server.once('error', reject)
    server.listen(0, '127.0.0.1', () => {
      const { port } = server.address()
      server.close(() => resolve(port))
    })
  })
}

/**
 * Echo handler: collects everything the client sends and writes it back once
 * the client half-closes.
 *
 * @param {object} socket accepted socket
 */
function echo(socket) {
  const chunks = []
  socket.on('data', (chunk) => chunks.push(chunk))
  socket.on('end', () => socket.end(Buffer.concat(chunks)))
}

/**
 * Waits for a promise that must reject and returns its reason.
 *
 * @param {Promise<unknown>} promise promise expected to reject
 * @returns {Promise<Error>} the rejection reason
 */
async function rejection(promise) {
  try {
    await promise
  } catch (err) {
    return err
  }
  throw new Error('expected the promise to reject, but it resolved')
}

function noop() {}
