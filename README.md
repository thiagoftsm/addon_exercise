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

| Target | What it is | Output |
|---|---|---|
| Bare addon | `binding.c`, loaded by `index.js` | `prebuilds/<platform>-<arch>/bare-addon-exercise.bare` |
| Host CLI | `addon_exercise`, linked against the system [libuv](https://libuv.org) | `build-cli/addon_exercise` |

### Quick build: `addon-installer.sh`

```sh
./addon-installer.sh          # build both: the CLI first, then the addon
./addon-installer.sh --test   # also run the addon tests (npm test)
```

| Option | Effect |
|---|---|
| `--cli` | Build only the host CLI (CMake 3.20+, a C compiler, libuv) |
| `--addon` | Build only the Bare addon (Node.js/npm, CMake 4.0+). Runs `npm install` first if needed. |
| `--test` | After building, run `build-cli/addon_exercise --version` and `npm test` |
| `--clean` | Remove every build output: `build-cli/`, `build/`, `prebuilds/` |
| `-h`, `--help` | Show usage |
| other arguments | Passed to cmake, e.g. `-D ADDE_WERROR=OFF`, `-D ADDE_ANALYZER=ON`, `--fresh` |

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

| Option | Meaning | Default |
|---|---|---|
| `-i`, `--ip ADDRESS` | IPv4 or IPv6 literal. No DNS lookup, so use `127.0.0.1` or `::1`, not `localhost`. | `127.0.0.1` |
| `-p`, `--port PORT` | TCP port, 1–65535 | `18888` |
| `-t`, `--timeout MS` | Idle timeout in milliseconds; `0` disables it | `5000` (5 s) |
| `-s`, `--half-close` | Shut down the write side after sending (see below) | on |
| `-S`, `--no-half-close` | Keep the write side open after sending (like `ncat --no-shutdown`) | |
| `-h`, `--help` / `-v`, `--version` | Show help or versions | |

The defaults are defined as `ADDE_DEFAULT_*` in `addon_exercise.h`, and `--help` shows the same values.

Options are parsed with `getopt_long_only()`, so long options also work with a single dash (`-ip`, `-port`). Exit codes: `0` success, `2` usage error.

**Half-close is on by default, as in common netcat-style tools.** After writing the request, the program tells the server it has finished sending (`uv_shutdown`), then keeps reading until the server closes the connection. We tested how other tools behave by default on 2026-12-08:

| Tool | Half-closes by default? |
|---|---|
| `ncat` (Nmap) | yes; `--no-shutdown` turns it off |
| `socat` | yes |
| traditional `nc` (`-q`) | yes |
| Node `socket.end(data)` | yes |
| `curl` and other HTTP clients | no |

Some servers treat the half-close as a hang-up and close the connection **without replying**. Cloudflare's `1.1.1.1:80` is one: with the default you get an empty response, and with `--no-half-close` you get `301 Moved Permanently`. `ncat`, `socat` and `nc` get nothing from it either. When a server returns nothing, try again with `--no-half-close`.

> Work in progress: the program currently only parses and prints its options.

### CMake options

| Option | Default | Effect |
|---|---|---|
| `ADDE_BUILD_ADDON` | `ON` | Build the Bare addon (needs `npm install`) |
| `ADDE_BUILD_CLI` | `OFF` | Build the host CLI |
| `ADDE_WERROR` | `ON` | Treat warnings as errors |
| `ADDE_ANALYZER` | `OFF` | Compile with `-fanalyzer` (GCC only, slow) |
| `ADDE_UV_INCLUDE_DIR`, `ADDE_UV_LIBRARY` | | Use a libuv that pkg-config can't find |

The warning flags are probed one by one, so GCC and Clang each get only those they support. With `clang-cl` or MSVC the build uses `/W4` instead.

If pkg-config isn't available, CMake looks for the library directly (`uv`) and adds the system libraries the host needs. That covers Linux, the BSDs, macOS and Windows.

### Development plan

See [STEP_BY_STEP.md](STEP_BY_STEP.md).
