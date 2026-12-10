<!-- SPDX-License-Identifier: GPL-3.0-or-later AND Apache-2.0 -->

# Addon exercise

For this exercise we would like you to create a module that fetches data from an IP address using TCP and returns the result as a JavaScript `Buffer` object. The API of the module should look similar to this, using Cloudflare as an example:

```js
const response = await tcpCat(
  '1.1.1.1',
  80,
  'GET / HTTP/1.1\r\n\r\nHost: cloudflare.com\r\n'
)

console.log(response) // binary HTTP/1.1 301 Moved Permanently ...
```

The module should contain a native addon that uses `libuv` for performing the TCP request (<https://docs.libuv.org/en/v1.x/tcp.html>) and any additional I/O you find necessary. The interplay between native code and JavaScript is also important so use your own judgement to determine which code goes where. Include some simple unit tests for your module as well, for example using the <https://npmjs.com/brittle> test runner.

For more details on creating native addons for Bare, including a complete project template, refer to <https://github.com/holepunchto/bare-addon>.

## Using `tcpCat` from JavaScript

`tcpCat` runs on [Bare](https://github.com/holepunchto/bare). The package is private (it is not on npm), so build it in a checkout of this repository:

```sh
npm install
npm run build   # builds prebuilds/<platform>-<arch>/bare-addon-exercise.bare
```

Then save this as `example.mjs` in the repository and run it with `npx bare example.mjs`. The `.mjs` extension makes it an ES module, which allows top-level `await`; a plain `.js` file is CommonJS and needs an `async` function instead.

```js
import tcpCat from './index.js' // or 'bare-addon-exercise' when installed as a dependency

const response = await tcpCat(
  '1.1.1.1',
  80,
  'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n',
  { halfClose: false } // Cloudflare drops half-closed connections, see below
)

console.log(response.toString()) // HTTP/1.1 301 Moved Permanently ...
```

The example uses a corrected request, not the one from the exercise text above; see [Note on the example request](#note-on-the-example-request).

### `tcpCat(host, port, data[, opts])`

Connects to `host:port` over TCP, sends `data`, and resolves with every byte the peer sends back until it closes the connection.

| Argument         | Type                                               | Meaning                                                                                                                                                                                    |
| ---------------- | -------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `host`           | `string`                                           | IPv4 or IPv6 literal, e.g. `'1.1.1.1'` or `'::1'`. No DNS lookup, so `'localhost'` is rejected.                                                                                            |
| `port`           | `number`                                           | Integer from 1 to 65535                                                                                                                                                                    |
| `data`           | `string`, `Buffer` or any typed array / `DataView` | Bytes to send, exactly as given. Strings are encoded as UTF-8. May be empty.                                                                                                               |
| `opts.timeout`   | `number`                                           | Idle timeout in milliseconds, default `5000`. It covers connecting and every gap between received chunks, not the whole call, so a slow but steady reply never times out. `0` disables it. |
| `opts.halfClose` | `boolean`                                          | Default `true`: after sending, shut down the write side (send FIN) and keep reading. See [Half-close](#half-close).                                                                        |

**Returns** a `Promise<Buffer>` with everything received, in order. It is an empty `Buffer` if the peer closed without sending anything; that is a success, not an error.

The function is the module's default export, and also a named one: `import { tcpCat } from 'bare-addon-exercise'`, or `const { tcpCat } = require('bare-addon-exercise')` in CommonJS.

### Errors

`tcpCat` never throws: every problem rejects the promise.

| When                                                  | Rejects with | `err.code`                                                           |
| ----------------------------------------------------- | ------------ | -------------------------------------------------------------------- |
| An argument has the wrong type                        | `TypeError`  | `ERR_INVALID_ARG_TYPE`                                               |
| The port or timeout is out of range or not an integer | `RangeError` | `ERR_OUT_OF_RANGE`                                                   |
| `host` is not an IP literal                           | `Error`      | `EINVAL`                                                             |
| The connection fails                                  | `Error`      | the libuv error name, e.g. `ECONNREFUSED`, `ETIMEDOUT`, `ECONNRESET` |

The first three are checked before any I/O. Connection errors also carry `err.address` and `err.port`, set to the target:

```js
try {
  await tcpCat('127.0.0.1', 1, 'hello')
} catch (err) {
  console.log(err.code, err.address, err.port) // ECONNREFUSED 127.0.0.1 1
}
```

If the peer resets the connection after sending part of a reply, the promise rejects (`ECONNRESET`) and the partial data is dropped.

### Half-close

With `halfClose: true` (the default), `tcpCat` tells the server it has finished sending (TCP FIN, via `uv_shutdown`) right after writing `data`, then keeps reading until the server closes. This is what netcat-style tools do by default (`ncat`, `socat`, `nc -q`, Node's `socket.end(data)`), and servers that read until EOF before replying need it.

Some servers treat the FIN as a hang-up and close **without replying**. Cloudflare's `1.1.1.1:80` is one: with the default you get an empty `Buffer`, and with `{ halfClose: false }` you get `301 Moved Permanently`. If a server returns nothing, try `halfClose: false`. Without the half-close, the call ends when the server closes the connection, or with `ETIMEDOUT` if it never does, so add `Connection: close` to HTTP requests.

The command line tester has the same switch: `--no-half-close` (see [Host CLI: usage](#host-cli-usage)).

### Note on the example request

The exercise text uses this request:

```js
'GET / HTTP/1.1\r\n\r\nHost: cloudflare.com\r\n'
```

It is malformed. In HTTP, a blank line (`\r\n\r\n`) ends the headers. Here it comes straight after the request line, so the server sees a request with **no `Host` header**, which HTTP/1.1 does not allow. The `Host: cloudflare.com` line arrives afterwards as stray bytes. Sent as is, Cloudflare answers `HTTP/1.1 400 Bad Request` (checked 2026-12-08, with `halfClose: false`).

The corrected request puts `Host` before the blank line, and adds `Connection: close` so the server closes the connection after replying and the call ends straight away:

```js
'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n'
```

`tcpCat` does not fix requests for you. It is a raw TCP tool and sends exactly the bytes it is given; the tests check this byte for byte, including the malformed request above.

## Design

The exercise asks to use judgement about which code goes where. Each file has one job:

| File                                   | Language   | Job                                                                                                                         |
| -------------------------------------- | ---------- | --------------------------------------------------------------------------------------------------------------------------- |
| `index.js`                             | JS         | The public API: argument checks, defaults, the Promise, joining chunks into one `Buffer`, building `Error`s                 |
| `binding.c`                            | C (`js.h`) | The Bare glue: converts JS values for the core, calls back into JS for each chunk and at the end, cleans up when Bare exits |
| `adde_core.c`, `adde_core.h`           | C (libuv)  | All TCP work: connect, write, half-close, read, idle timeout, close. No JS at all.                                          |
| `addon_exercise.c`, `addon_exercise.h` | C          | A command line tester for the core, with a built-in test server and self-test (`--test`). Not part of the addon.            |

| Concern                               | Where                                                                                 | Why                                                                               |
| ------------------------------------- | ------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------- |
| Argument validation and defaults      | JS                                                                                    | Clearer code and error messages, at no runtime cost                               |
| Promise and resolve/reject            | JS                                                                                    | Keeps the native side free of promise logic                                       |
| Connect, write, read, shutdown, close | C, libuv                                                                              | The real I/O, as the exercise requires                                            |
| Idle timeout                          | C, `uv_timer_t`                                                                       | Runs on the same loop as the socket, so the two can't race                        |
| Collecting chunks                     | JS, `Buffer.concat`                                                                   | C passes each chunk up as it arrives, which leaves room for a streaming API later |
| Errors                                | C creates the `Error` with the libuv code as `err.code`; JS adds `address` and `port` | Errors look like Node's and Bare's (`err.code === 'ECONNREFUSED'`)                |

The libuv core lives in its own file instead of inside `binding.c`, so the same code also builds into a plain host program (`addon_exercise`). There it is tested with sanitizers and strict warnings, without JS or Bare in the way (see [Testing](#testing)).

Per-request native state (the libuv handles and the references to the JS callbacks) lives in one struct, allocated as an `ArrayBuffer` owned by JS. The references are released only once libuv has closed every handle. A teardown hook cancels requests still in flight when Bare exits, so the process exits cleanly.

The payload goes out in a single `uv_write`. libuv keeps writing until all of it is sent, so there are no partial writes to resume and no backpressure to manage. The binding copies the payload when the request starts and frees the copy when it ends, so the caller can change, reuse or even detach its `Buffer` straight away.

## Building

The project is built only with CMake, from one `CMakeLists.txt` with two targets. Both turn on strict compiler warnings with `-Werror`.

| Target     | What it is                                                             | Output                                                 |
| ---------- | ---------------------------------------------------------------------- | ------------------------------------------------------ |
| Bare addon | `binding.c`, loaded by `index.js`                                      | `prebuilds/<platform>-<arch>/bare-addon-exercise.bare` |
| Host CLI   | `addon_exercise`, linked against the system [libuv](https://libuv.org) | `build-cli/addon_exercise`                             |

### Quick build: `addon-installer.sh`

```sh
./addon-installer.sh          # build both: the CLI first, then the addon
./addon-installer.sh --test   # also run the tests (see Testing below)
```

| Option          | Effect                                                                                                 |
| --------------- | ------------------------------------------------------------------------------------------------------ |
| `--cli`         | Build only the host CLI (CMake 3.20+, a C compiler, libuv 1.32+)                                       |
| `--addon`       | Build only the Bare addon (Node.js/npm, CMake 4.0+). Runs `npm install` first if needed.               |
| `--test`        | After building, run the tests: `build-cli/addon_exercise --test` for the CLI, `npm test` for the addon |
| `--clean`       | Remove every build output: `build-cli/`, `build/`, `prebuilds/`                                        |
| `-h`, `--help`  | Show usage                                                                                             |
| other arguments | Passed to cmake, e.g. `-D ADDE_WERROR=OFF`, `-D ADDE_ANALYZER=ON`, `--fresh`                           |

For the addon, which is built by `bare-make`:

- the script passes on only the `-D NAME=VALUE` definitions
- `--fresh` becomes bare-make's `--no-cache`
- other cmake arguments are skipped, with a message

Pick the CLI compiler with `CC`: `CC=clang ./addon-installer.sh --cli --fresh`.

### Bare addon: manual build

```sh
npm install      # brittle, cmake-bare, bare-make and the bare runtime, all local
npm run build    # bare-make generate && bare-make build && bare-make install
npm test         # brittle-bare test.js
```

The result is `prebuilds/<platform>-<arch>/bare-addon-exercise.bare`. `bare-make` downloads its own clang and the Bare headers.

- It needs CMake 4.0 or newer.

### Host CLI: manual build

```sh
cmake -S . -B build-cli -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON
cmake --build build-cli
./build-cli/addon_exercise --help
```

### Host CLI: usage

```sh
printf 'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n' \
  | ./build-cli/addon_exercise --ip 1.1.1.1 --port 80 --no-half-close
```

Every option is optional. Without any, the program connects to `127.0.0.1:18888` with a 5 second idle timeout, and half-closes after sending:

```sh
./build-cli/addon_exercise < request   # same as: --ip 127.0.0.1 --port 18888 --timeout 5000 --half-close
```

| Option                             | Meaning                                                                            | Default      |
| ---------------------------------- | ---------------------------------------------------------------------------------- | ------------ |
| `-i`, `--ip ADDRESS`               | IPv4 or IPv6 literal. No DNS lookup, so use `127.0.0.1` or `::1`, not `localhost`. | `127.0.0.1`  |
| `-p`, `--port PORT`                | TCP port, 1–65535                                                                  | `18888`      |
| `-t`, `--timeout MS`               | Idle timeout in milliseconds; `0` disables it                                      | `5000` (5 s) |
| `-s`, `--half-close`               | Shut down the write side after sending (see below)                                 | on           |
| `-S`, `--no-half-close`            | Keep the write side open after sending (like `ncat --no-shutdown`)                 |              |
| `-h`, `--help` / `-v`, `--version` | Show help or versions                                                              |              |

The defaults are defined as `ADDE_DEFAULT_*` in `addon_exercise.h`, and `--help` shows the same values.

Options are parsed with `getopt_long_only()`, so long options also work with a single dash (`-ip`, `-port`). Exit codes: `0` success, `1` network or I/O error (the libuv error name is printed, e.g. `ECONNREFUSED`), `2` usage error or invalid address.

**Half-close is on by default, as in common netcat-style tools.** After writing the request, the program tells the server it has finished sending (`uv_shutdown`), then keeps reading until the server closes the connection. We tested how other tools behave by default on 2026-12-08:

| Tool                    | Half-closes by default?           |
| ----------------------- | --------------------------------- |
| `ncat` (Nmap)           | yes; `--no-shutdown` turns it off |
| `socat`                 | yes                               |
| traditional `nc` (`-q`) | yes                               |
| Node `socket.end(data)` | yes                               |

Some servers treat the half-close as a hang-up and close the connection **without replying**. Cloudflare's `1.1.1.1:80` is one: with the default you get an empty response, and with `--no-half-close` you get `301 Moved Permanently`. `ncat`, `socat` and `nc` get nothing from it either. When a server returns nothing, try again with `--no-half-close`.

### CMake options

| Option                                   | Default | Effect                                     |
| ---------------------------------------- | ------- | ------------------------------------------ |
| `ADDE_BUILD_ADDON`                       | `ON`    | Build the Bare addon (needs `npm install`) |
| `ADDE_BUILD_CLI`                         | `OFF`   | Build the host CLI                         |
| `ADDE_WERROR`                            | `ON`    | Treat warnings as errors                   |
| `ADDE_ANALYZER`                          | `OFF`   | Compile with `-fanalyzer` (GCC only, slow) |
| `ADDE_SANITIZE`                          | `OFF`   | Build the CLI with ASan, LSan and UBSan    |
| `ADDE_UV_INCLUDE_DIR`, `ADDE_UV_LIBRARY` |         | Use a libuv that pkg-config can't find     |

The warning flags are probed one by one, so GCC and Clang each get only those they support.

If pkg-config isn't available, CMake looks for the library directly (`uv`) and adds the system libraries the host needs.

## Testing

There are two test suites. Each needs its own build first.

| Suite | Tests                                                           | Run with                            |
| ----- | --------------------------------------------------------------- | ----------------------------------- |
| Addon | the JS API, through `index.js` → `binding.c` → `adde_core.c`    | `npm test`                          |
| Core  | `adde_core.c` and the CLI's option parser, through the C tester | `./build-cli/addon_exercise --test` |

Both run against local servers they start themselves, so they need no network. The live test against `1.1.1.1:80` is skipped unless you ask for it.

Build and run everything:

```sh
./addon-installer.sh --test
```

### Addon tests (brittle)

```sh
npm install
npm run build                    # the tests load prebuilds/
npm test                         # brittle-bare test.js
TCPCAT_NETWORK=1 npm test        # also test against 1.1.1.1:80
```

`test.js` starts local TCP servers with `bare-tcp` and checks:

- replies: fixed, echo, 5 MB, binary, empty
- data types: string, Buffer, typed arrays, DataView
- half-close on and off
- errors: `ECONNREFUSED`, `ETIMEDOUT`, `ECONNRESET`
- the idle timeout
- invalid arguments: always a rejected promise, never a synchronous throw
- 50 requests at once
- IPv6
- exiting Bare mid-request, in a child process

#### Mutation check

```sh
npm run test:mutation            # JS and C mutations, about 2 minutes
npx bare mutation.js --js        # JS mutations only, about 45 seconds
```

`mutation.js` plants known bugs, one at a time, in a temporary copy of the package. It rebuilds the addon for C bugs, runs `test.js`, and checks that the suite fails each time. It prints the tests that caught each bug. Run `npm run build` first; the repository itself is never modified.

#### With sanitizers

To catch memory errors, leaks and undefined behaviour in `binding.c` and `adde_core.c` while they run inside Bare, build the addon with a sanitizer and run `test.js` with the matching clang runtime preloaded. The Bare executable is not instrumented, so the runtime must be loaded first with `LD_PRELOAD`. `npm install` already provides both the runtime and the Bare executable. These commands were run on Linux x64; other platforms use different paths.

```sh
RT=node_modules/llvm-runtime-resources-linux/lib/x86_64-unknown-linux-gnu
BARE=node_modules/bare-runtime-linux-x64/bin/bare

# AddressSanitizer + LeakSanitizer
rm -rf build prebuilds
npx bare-make generate --debug --sanitize address
npx bare-make build && npx bare-make install
LD_PRELOAD=$RT/libclang_rt.asan.so ASAN_OPTIONS=detect_leaks=1 $BARE test.js

# UndefinedBehaviorSanitizer
rm -rf build prebuilds
npx bare-make generate --debug --sanitize undefined
npx bare-make build && npx bare-make install
LD_PRELOAD=$RT/libclang_rt.ubsan_standalone.so UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 $BARE test.js

# Back to the normal build
rm -rf build prebuilds
npm run build
```

Remove `build/` before each `generate`: `bare-make` keeps the settings of an existing build directory, so without `rm -rf` the addon is silently built without the sanitizer. To check that it is instrumented, `nm -D prebuilds/linux-x64/bare-addon-exercise.bare | grep -c __asan` (or `__ubsan`) must print a number above 0.

The runtime is preloaded into the Bare executable itself, which is why these commands run `$BARE test.js` instead of `npm test`. Any sanitizer report stops the run with a non-zero exit code.

### Core tests (C tester)

```sh
./addon-installer.sh --cli --test             # build the CLI and run every test
./build-cli/addon_exercise --test             # run every test
./build-cli/addon_exercise --test reset big   # run only the named tests
ADDE_NETWORK=1 ./build-cli/addon_exercise --test   # also test against 1.1.1.1:80
```

`--test` needs nothing besides the tester: no shell scripts, Python or other tools. Each test runs on a fresh libuv loop in one process:

- a built-in **test server** runs on the loop
- the core runs on the same loop as the client (`adde_start()`)
- the results are compared in memory

The test server uses libuv directly and shares no code with `adde_core.c`, so the code under test is never at both ends of a connection.

The report is in [TAP](https://testanything.org) format:

```
TAP version 13
ok 1 - parse_defaults
...
ok 21 - network # SKIP set ADDE_NETWORK=1 to run
1..21
# all passed
```

A failed check prints a `# failed: ...` line, for example `# failed: status: got ECONNRESET, expected 0`. Exit codes: `0` all passed (skips allowed), `1` a test failed, `2` unknown test name (the valid names are listed).

| Test                                                           | Checks                                                                                                     |
| -------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| `parse_defaults`, `parse_values`, `parse_help`, `parse_errors` | `adde_parse()`: defaults; short, long and single-dash options; `--help`/`--version`; invalid command lines |
| `start_errors`                                                 | `adde_start()` rejects a bad IP or port without calling `on_close`                                         |
| `fixed`, `echo`, `big`, `close`                                | the reply arrives byte for byte: fixed with binary bytes, echoed, 5 MiB in order, empty                    |
| `request_bytes`, `empty_request`                               | the request is sent unchanged: the malformed request from the exercise, binary bytes, nothing at all       |
| `half_close`, `no_half_close`                                  | whether the server sees EOF after the request                                                              |
| `refused`, `timeout`, `idle_timeout`, `no_timeout`             | `ECONNREFUSED`; `ETIMEDOUT` after about 300 ms; each chunk restarts the timeout; `0` turns it off          |
| `reset`, `abort`                                               | a reset by the server gives `ECONNRESET`; `adde_abort()` gives `ECANCELED` once                            |
| `ipv6`                                                         | IPv6 loopback `::1` (skipped if unavailable)                                                               |
| `network`                                                      | `1.1.1.1:80` replies `301` without half-close and nothing with it (only with `ADDE_NETWORK=1`)             |

Every exchange also checks that `on_close` ran exactly once, and that the server received the request byte for byte.

To try the test server by hand, run it alone with `--serve MODE`. It prints its port, serves one connection, then exits:

```sh
./build-cli/addon_exercise --serve echo        # prints e.g. 41237
printf 'hello' | ./build-cli/addon_exercise --port 41237
```

The modes are `fixed`, `echo`, `big`, `close`, `hang`, `drip`, `late`, `probe` and `reset`; `--help` describes them.

#### With sanitizers

To catch memory errors, leaks and undefined behaviour in the core (`adde_core.c`), the tester and the test server (`addon_exercise.c`), build the CLI with `-D ADDE_SANITIZE=ON` and run the same tests:

```sh
cmake -S . -B build-asan -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON \
  -D CMAKE_BUILD_TYPE=Debug -D ADDE_SANITIZE=ON
cmake --build build-asan
./build-asan/addon_exercise --test

# or, in build-cli/ through the installer (--fresh drops the old settings)
./addon-installer.sh --cli --test --fresh -D CMAKE_BUILD_TYPE=Debug -D ADDE_SANITIZE=ON
```

The option adds, to the CLI only, for compiling and linking:

| Flag                        | Catches                                                                                             |
| --------------------------- | --------------------------------------------------------------------------------------------------- |
| `-fsanitize=address`        | out-of-bounds access, use after free, double free (AddressSanitizer); leaks at exit (LeakSanitizer) |
| `-fsanitize=undefined`      | undefined behaviour, e.g. signed integer overflow, misaligned or NULL pointer use                   |
| `-fno-sanitize-recover=all` | stop at the first report, so a run with a report never passes                                       |
| `-fno-omit-frame-pointer`   | complete stack traces in the reports                                                                |

CMake checks that each flag compiles and links before using it, and the configure step prints the flags in use (`Sanitizers for adde_cli: ...`). The addon is built with sanitizers through `bare-make` instead, see [Addon tests](#with-sanitizers).

Any report from a sanitizer stops the run with a non-zero exit code. This was checked with GCC on Linux by planting, one at a time, a leak, a heap buffer overflow and a signed integer overflow in `addon_exercise.c`: each run failed with the matching report.

## License

Copyright (C) 2026 Thiago Marques.

This project is free software under the [GNU General Public License, version 3 or later](LICENSE) (`GPL-3.0-or-later`). You can redistribute and modify it under those terms. It comes with no warranty.

Some files come from Holepunch Inc and keep their [Apache License 2.0](LICENSE-APACHE) (`Apache-2.0`). They come from the [`bare-addon`](https://github.com/holepunchto/bare-addon) template and the [exercise gist](https://gist.github.com/mafintosh/6ab3fc85511ca2bacb12187f9b34cef3):

| License                           | Files                                                                                                                                                                        |
| --------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Apache-2.0` (Holepunch)          | `.clang-format`, `binding.js`, `.gitattributes`, `.prettierrc`                                                                                                               |
| `GPL-3.0-or-later AND Apache-2.0` | started from Holepunch material, then extended: `binding.c`, `CMakeLists.txt`, `package.json`, `.gitignore`, and this README (the exercise text at the top is from the gist) |
| `GPL-3.0-or-later`                | everything else: `adde_core.*`, `addon_exercise.*`, `index.js`, `test.js`, `mutation.js`, `addon-installer.sh`                                                               |

Each file that can hold a comment names its license in an `SPDX-License-Identifier` line. [NOTICE](NOTICE) has the full attribution.

Apache-2.0 code can be used in a GPLv3 project, so the project as a whole is distributed under GPL-3.0-or-later. The Holepunch notices must be kept. (Apache-2.0 is not compatible with GPLv2.)
