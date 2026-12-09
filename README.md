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
- On Windows it builds with `clang-cl`, which also needs Visual Studio Build Tools and the Windows SDK.

### Host CLI: manual build

```sh
cmake -S . -B build-cli -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON
cmake --build build-cli
./build-cli/addon_exercise --help
```

### Usage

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

| Tool                          | Half-closes by default?           |
| ----------------------------- | --------------------------------- |
| `ncat` (Nmap)                 | yes; `--no-shutdown` turns it off |
| `socat`                       | yes                               |
| traditional `nc` (`-q`)       | yes                               |
| Node `socket.end(data)`       | yes                               |
| `curl` and other HTTP clients | no                                |

Some servers treat the half-close as a hang-up and close the connection **without replying**. Cloudflare's `1.1.1.1:80` is one: with the default you get an empty response, and with `--no-half-close` you get `301 Moved Permanently`. `ncat`, `socat` and `nc` get nothing from it either. When a server returns nothing, try again with `--no-half-close`.

### CMake options

| Option                                   | Default | Effect                                     |
| ---------------------------------------- | ------- | ------------------------------------------ |
| `ADDE_BUILD_ADDON`                       | `ON`    | Build the Bare addon (needs `npm install`) |
| `ADDE_BUILD_CLI`                         | `OFF`   | Build the host CLI                         |
| `ADDE_WERROR`                            | `ON`    | Treat warnings as errors                   |
| `ADDE_ANALYZER`                          | `OFF`   | Compile with `-fanalyzer` (GCC only, slow) |
| `ADDE_UV_INCLUDE_DIR`, `ADDE_UV_LIBRARY` |         | Use a libuv that pkg-config can't find     |

The warning flags are probed one by one, so GCC and Clang each get only those they support. With `clang-cl` or MSVC the build uses `/W4` instead.

If pkg-config isn't available, CMake looks for the library directly (`uv`) and adds the system libraries the host needs. That covers Linux, the BSDs, macOS and Windows.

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

To catch memory errors, undefined behaviour and leaks in the core, the tester and the test server, build the CLI with ASan, UBSan and LeakSanitizer and run the same tests (GCC or Clang):

```sh
cmake -S . -B build-asan -D ADDE_BUILD_ADDON=OFF -D ADDE_BUILD_CLI=ON -D CMAKE_BUILD_TYPE=Debug \
  -D "CMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
cmake --build build-asan
./build-asan/addon_exercise --test
```

Any report from a sanitizer stops the run with a non-zero exit code.

## Development plan

See [STEP_BY_STEP.md](STEP_BY_STEP.md).

## License

Copyright (C) 2026 Thiago Marques.

This project is free software under the [GNU General Public License, version 3 or later](LICENSE) (`GPL-3.0-or-later`). You can redistribute and modify it under those terms. It comes with no warranty.

Some files come from Holepunch Inc and keep their [Apache License 2.0](LICENSE-APACHE) (`Apache-2.0`). They come from the [`bare-addon`](https://github.com/holepunchto/bare-addon) template and the [exercise gist](https://gist.github.com/mafintosh/6ab3fc85511ca2bacb12187f9b34cef3):

| License                           | Files                                                                                                                                                                        |
| --------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Apache-2.0` (Holepunch)          | `.clang-format`, `binding.js`, `.gitattributes`, `.prettierrc`                                                                                                               |
| `GPL-3.0-or-later AND Apache-2.0` | started from Holepunch material, then extended: `binding.c`, `CMakeLists.txt`, `package.json`, `.gitignore`, and this README (the exercise text at the top is from the gist) |
| `GPL-3.0-or-later`                | everything else: `adde_core.*`, `addon_exercise.*`, `index.js`, `test.js`, `mutation.js`, `addon-installer.sh`, `STEP_BY_STEP.md`                                            |

Each file that can hold a comment names its license in an `SPDX-License-Identifier` line. [NOTICE](NOTICE) has the full attribution.

Apache-2.0 code can be used in a GPLv3 project, so the project as a whole is distributed under GPL-3.0-or-later. The Holepunch notices must be kept. (Apache-2.0 is not compatible with GPLv2.)
