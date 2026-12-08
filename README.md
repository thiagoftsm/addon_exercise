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
4. runs `./addon_exercise`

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
./addon_exercise
```

### configure options

| Option | Effect |
|---|---|
| `--disable-werror` | Report warnings without failing the build |
| `--enable-analyzer` | Compile with `-fanalyzer` (GCC only, slow) |
| `UV_CFLAGS=... UV_LIBS=...` | Use a libuv that pkg-config can't find |

If pkg-config isn't available, configure looks for the library directly (`-luv`) and adds the system libraries the host needs. That covers Linux, the BSDs, macOS and Windows.

### Development plan

See [STEP_BY_STEP.md](STEP_BY_STEP.md).
