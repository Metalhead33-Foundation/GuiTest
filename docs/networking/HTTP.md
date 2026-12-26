# HTTP {#doc_http}

*The deliberately minimal HTTP/1.1 layer over the GuiTest sockets*

This page documents the deliberately small HTTP layer added on top of
`Euph::Io::Socket`. It is a wire-format and connection scaffold, not a web
framework.

## Split

| Layer | Module | Contents |
|---|---|---|
| HTTP types/parser | `Lib/Elvavena/Net/ElvHttp.hpp/.cpp` | Methods, headers, request/response, `Content-Length` framing, limits, serializer, incomplete/error results, `HttpBodyCodec` extension slot |
| Shared stream I/O | `Lib/Euphemy/Net/EuphHttpConnection.hpp/.cpp` | Blocking read/write loops over any `Elv::Io::Device` (socket or upgraded TLS stream), timeout setup, parser-progress handling |
| Codecs and TLS adapters | `Lib/Euphemy/Net/EuphHttpCodecs.hpp/.cpp`, `Lib/Euphemy/Io/EuphTlsDevice.hpp/.cpp` | `makeChunkedHttpBodyCodec`, `shouldKeepAlive`/`makeKeepAliveHook`, `makeHttpsClientTransport`/`makeHttpsServerUpgrade` over `TlsDevice` |
| Client | `Lib/Euphemy/Net/EuphHttpClient.hpp/.cpp` | One socket per request, TCP or connected UDP, sync result, executor-friendly async, failure signal, `transport` and `bodyCodec` seams |
| Server | `Lib/Euphemy/Net/EuphHttpServer.hpp/.cpp` | Bind/listen, one request per connection/datagram, pure-virtual handler, serialize/close, `HttpServerHooks`, `upgradeConnection` and `bodyCodec` seams |

`Client` and `Server` stay in Euphemy because they own sockets. Parsing and
signals stay in Elvavena so a game can use the wire types without linking the OS
layer.

## Client

```cpp
Euph::Net::HttpClient client("example.test", "8080");
Elv::Net::HttpRequest request;
request.method = Elv::Net::HttpMethod::Post;
request.target = "/items";
request.body = R"({"name":"sword"})";

Elv::Util::ScopedConnection<Elv::Net::HttpFailure> failure(
    client.onFailure.connect([](Elv::Net::HttpFailure f) {
        std::cerr << Elv::Net::httpErrorName(f.error) << ": " << f.message << '\n';
    }));

Euph::Net::HttpResult result = client.request(request);
if (result.ok) {
    // result.response.statusCode / headers / body
}
```

`request()` is blocking. `requestAsync(executor, request)` returns the executor's
future (`EventLoop`, `PollingEventLoop`, `ThreadPool`); the client must outlive the
task and the failure signal is emitted on the executor thread. `timeout` applies to
socket send/receive; TCP connect itself uses the OS connect timeout. A read timeout
produces `HttpError::Timeout` rather than an indefinitely pending task.

Supported methods: `GET`, `POST`, `PUT`, `PATCH`, `DELETE`, `HEAD`, `OPTIONS`.
The client sends `Host` and `Content-Length` when missing.

## Server

```cpp
class Echo final : public Euph::Net::HttpRequestHandler {
public:
    bool handle(const Elv::Net::HttpRequest& request,
                Elv::Net::HttpResponse& response) override {
        response.statusCode = 200;
        response.body = request.body.empty() ? "ok" : request.body;
        Elv::Net::setHeader(response.headers, "Content-Type", "text/plain");
        return true;
    }
};

Echo echo;
Euph::Net::HttpServer server("127.0.0.1", "8080", echo);
if (!server.start()) return 1;
server.run(); // or call serveOne() from your own loop
```

The server owns only bind/listen, request parsing, response serialization and
close. `HttpRequestHandler::handle()` receives the complete headers/body and
decides status, headers and payload. Returning `false` sends a generic error.

`serveOne()` handles one TCP connection or one UDP datagram. `localPort()` is
useful when starting on port `0`. Both client and server expose
`Signal<HttpFailure>`; connect on the owning thread.

## Extension points

The default implementation stays minimal. Each omitted feature has a seam an application
can install without editing `ElvHttp` or the connection classes:

- **TLS, authentication, cookies, redirects and proxies.** The client accepts
  `HttpClientOptions::transport` (`makeHttpsClientTransport()` in `EuphHttpCodecs.hpp` wires
  it over `Euph::Io::TlsDevice`). The server exposes `onConnection` for per-socket preflight
  and `upgradeConnection` (`makeHttpsServerUpgrade()` wraps accepted sockets in `TlsDevice`);
  a null or invalid upgrade drops the connection instead of falling back to plaintext.
  `authorise` rejects a request early with a complete response.
- **Chunked transfer encoding and compression.** `HttpBodyCodec` has `decode` and `encode`
  callbacks. `makeChunkedHttpBodyCodec()` in `EuphHttpCodecs.hpp` provides the built-in
  chunked codec. `decode` receives the bytes after the header terminator and owns body
  framing and completion (`Ok`/`Incomplete`/`Error`) for every parsed message, so it should
  handle ordinary `Content-Length` messages as well; `encode` rewrites headers and body
  before serialization. Pass the codec to `HttpParser`, `serializeRequest`/`serializeResponse`,
  or set `HttpClientOptions::bodyCodec` / `HttpServerOptions::bodyCodec` to cover the whole
  client/server path. Without a codec the parser still rejects non-identity
  `Transfer-Encoding` instead of pretending to support it.
- **Keep-alive, pipelining and connection pooling.** `HttpServerHooks::keepAlive`
  (`shouldKeepAlive()` / `makeKeepAliveHook()` in `EuphHttpCodecs.hpp`) decides whether the
  server serves another exchange on the same socket; `HttpConnection::readRequest` carries
  bytes past the parsed request so a pipelined next request is not lost. The client keeps
  one request per connection by default; a pool or persistent connection is application or
  transport-override policy.
- **Routing, middleware and URL decoding.** `HttpRequestHandler` is the pure-virtual request
  policy; `decodeRequest` rewrites/normalises the parsed request (URL decoding, header
  canonicalisation, path rewriting) and `decorateResponse` adjusts the response (CORS,
  compression, extra headers).
- **Automatic JSON/body serialization.** Use `HttpBodyCodec::encode`/`decode` for a shared
  body codec and let the handler or application fill `HttpRequest::body`/`HttpResponse::body`.
  The header/body model does not force a serialization library into Elvavena.
- **HTTP/2 and HTTP/3.** Not provided. UDP mode remains one datagram per
  request/response, not QUIC.

## Limits and errors

`HttpLimits` caps header bytes, body bytes and header count. Parser status is
explicit:

- `Ok`: complete message; `consumed` says how many bytes belong to it;
- `Incomplete`: read more;
- `Error`: malformed/too large, with an `HttpError`.

`HEAD` responses parse headers but leave the body empty. Missing or duplicate
conflicting `Content-Length` values are rejected.

## Tests

```sh
cd build/Desktop-Debug
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[http]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[http][socket]"
```

`[http]` covers serialization, incomplete/malformed/oversize parsing and HEAD
suppression; `[http][codec]` covers a chunked `HttpBodyCodec`. `[http][socket]` covers TCP
POST, TCP HEAD, `EventLoop` async, UDP request/response and failure-signal emission;
`[http][codec][socket]` covers chunked bodies end to end and `[http][hooks][socket]` covers
the server connection-upgrade seam.

## References

- [`index.md`](index.md) — the networking folder this note belongs to.
- [`Lib/Elvavena/Net/ElvHttp.hpp`](../../Lib/Elvavena/Net/ElvHttp.hpp) — the wire types,
  parser and serializer.
- [`Lib/Euphemy/Net/EuphHttpClient.hpp`](../../Lib/Euphemy/Net/EuphHttpClient.hpp),
  [`Lib/Euphemy/Net/EuphHttpServer.hpp`](../../Lib/Euphemy/Net/EuphHttpServer.hpp),
  [`Lib/Euphemy/Net/EuphHttpCodecs.hpp`](../../Lib/Euphemy/Net/EuphHttpCodecs.hpp) and
  [`Lib/Euphemy/Io/EuphTlsDevice.hpp`](../../Lib/Euphemy/Io/EuphTlsDevice.hpp) — the
  connection halves, codecs and TLS adapter.
- [`UnitTests/tests/net/HttpTests.cpp`](../../UnitTests/tests/net/HttpTests.cpp) — the
  parser and socket paths as executable spec.
- \ref doc_netcode — the session layer this HTTP scaffold deliberately does not use.

