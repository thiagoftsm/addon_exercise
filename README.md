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