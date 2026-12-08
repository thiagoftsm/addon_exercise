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

The C core is built with autotools. It links against [libuv](https://libuv.org), and the build turns on strict compiler warnings with `-Werror`.

### Quick build

```sh
./addon-installer.sh
```

The script:

1. generates `./configure` with `autoreconf -fi` (only when it's missing or older than `configure.ac` / `Makefile.am`)
2. runs `./configure`
3. runs `make` in parallel
4. runs `./addon_exercise --version`

It accepts these options:

```sh
./addon-installer.sh --disable-werror    # extra arguments go to ./configure
./addon-installer.sh --enable-analyzer   # also run GCC's static analyzer (-fanalyzer)
CC=clang ./addon-installer.sh            # pick the compiler
./addon-installer.sh --clean             # remove every generated file
```

### Manual build

```sh
autoreconf -fi
./configure
make
./addon_exercise --help
```

### Usage

```sh
printf 'GET / HTTP/1.1\r\nHost: cloudflare.com\r\nConnection: close\r\n\r\n' \
  | ./addon_exercise --ip 1.1.1.1 --port 80 --no-half-close
```

Every option is optional. Without any, the program connects to `127.0.0.1:18888` with a 5 second idle timeout, and half-closes after sending:

```sh
./addon_exercise < request          # same as: --ip 127.0.0.1 --port 18888 --timeout 5000 --half-close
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

### configure options

| Option | Effect |
|---|---|
| `--disable-werror` | Report warnings without failing the build |
| `--enable-analyzer` | Compile with `-fanalyzer` (GCC only, slow) |
| `UV_CFLAGS=... UV_LIBS=...` | Use a libuv that pkg-config can't find |

If pkg-config isn't available, configure looks for the library directly (`-luv`) and adds the system libraries the host needs. That covers Linux, the BSDs, macOS and Windows.

### Development plan

See [STEP_BY_STEP.md](STEP_BY_STEP.md).
