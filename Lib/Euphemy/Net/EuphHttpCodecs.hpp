#ifndef EUPHHTTPCODECS_HPP
#define EUPHHTTPCODECS_HPP
/**
 * @file EuphHttpCodecs.hpp
 * @brief Reusable HTTP/1.1 chunked transfer codec, keep-alive policy, and HTTPS transport factories.
 *
 * Plugs directly into the existing @ref Elv::Net::HttpBodyCodec,
 * @ref Euph::Net::HttpClientOptions::transport, and
 * @ref Euph::Net::HttpServerHooks::upgradeConnection / `keepAlive` seams without altering the
 * core HTTP client or server classes.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Euphemy/Io/EuphTlsDevice.hpp>
#include <Elvavena/Net/ElvHttp.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Euph {
namespace Net {

/**
 * @struct ChunkedCodecOptions
 * @brief Framing options for @ref makeChunkedHttpBodyCodec.
 */
struct ChunkedCodecOptions {
	/// Maximum payload bytes per emitted chunk (`0` emits the entire body in one chunk).
	std::size_t chunkSize = 16384;
	/// When false, empty bodies without an explicit `Transfer-Encoding: chunked` header stay unchunked.
	bool encodeEmptyBody = false;
	/// Maximum total bytes accepted in trailing headers after the terminating `0\r\n` chunk.
	std::size_t maxTrailerBytes = 8192;
};

/**
 * @brief Creates an RFC 9112 §7.1 chunked `Transfer-Encoding` @ref Elv::Net::HttpBodyCodec.
 *
 * The decoder handles both `Transfer-Encoding: chunked` (hex sizes, chunk extensions,
 * optional trailing headers, `HttpLimits::maxBodyBytes` enforcement, and incremental
 * `Incomplete` status) and falls back cleanly to standard `Content-Length` framing when
 * `Transfer-Encoding` is absent or `identity`.
 *
 * @param options Chunk sizing and trailer limits.
 * @return Installed encode/decode codec suitable for `HttpClientOptions` and `HttpServerOptions`.
 */
[[nodiscard]] MH_EUPH_API Elv::Net::HttpBodyCodec makeChunkedHttpBodyCodec(
	ChunkedCodecOptions options = {});

/**
 * @brief Evaluates HTTP/1.1 / HTTP/1.0 connection persistence rules for one request/response pair.
 *
 * HTTP/1.1 connections persist unless `Connection: close` appears on the request or response.
 * HTTP/1.0 connections persist only when the request sends `Connection: keep-alive` and the
 * response does not send `Connection: close`.
 *
 * @param request Parsed incoming request.
 * @param response Outgoing response before final `Connection` header normalization.
 * @return True if the connection should remain open for a subsequent request.
 */
[[nodiscard]] MH_EUPH_API bool shouldKeepAlive(const Elv::Net::HttpRequest& request,
	const Elv::Net::HttpResponse& response) noexcept;

/**
 * @brief Returns a stateless `HttpServerHooks::keepAlive` callback backed by @ref shouldKeepAlive.
 * @return Keep-alive predicate suitable for `HttpServerHooks::keepAlive`.
 */
[[nodiscard]] MH_EUPH_API
std::function<bool(const Elv::Net::HttpRequest&, const Elv::Net::HttpResponse&)> makeKeepAliveHook();

/**
 * @struct HttpsClientTransportOptions
 * @brief Options for @ref makeHttpsClientTransport.
 */
struct HttpsClientTransportOptions {
	Io::TlsConfig tls {};                                         ///< Client TLS settings (`role` forced to `Client`).
	Io::AddressFamily family = Io::AddressFamily::IPV4;           ///< Socket address family.
	std::chrono::milliseconds timeout = std::chrono::seconds(5);  ///< Socket connect/send/receive timeout.
	Elv::Net::HttpLimits limits {};                               ///< Response head/body framing limits.
	Elv::Net::HttpBodyCodec bodyCodec {};                         ///< Optional body codec used to detect end-of-response.
};

/**
 * @brief Creates an @ref HttpClientOptions::transport callback that sends requests over TLS.
 *
 * Opens a TCP socket, wraps it in @ref Euph::Io::TlsDevice (defaulting `tls.serverName` to
 * @p host when empty), writes the serialized request, and reads until a complete HTTP response
 * has been received.
 *
 * @param host Remote hostname or IP literal.
 * @param port Service name or port string (e.g. `"443"`).
 * @param options TLS, address family, timeout, limits, and optional body codec settings.
 * @return Request-bytes to response-bytes transport functor for `HttpClientOptions::transport`.
 */
[[nodiscard]] MH_EUPH_API std::function<std::optional<std::string>(std::string_view)>
makeHttpsClientTransport(std::string host, std::string port,
	HttpsClientTransportOptions options = {});

/**
 * @brief Creates an `HttpServerHooks::upgradeConnection` callback that upgrades sockets with TLS.
 *
 * Forces `tlsConfig.role` to `TlsRole::Server`. If the TLS handshake fails, the returned callback
 * yields `nullptr` so `HttpServer::serveTcp()` declines the connection rather than falling back to
 * plaintext.
 *
 * @param tlsConfig Server certificate, private key, protocol version, and mTLS settings.
 * @return Upgrade hook suitable for `HttpServerHooks::upgradeConnection`.
 */
[[nodiscard]] MH_EUPH_API std::function<std::unique_ptr<Elv::Io::Device>(Io::Socket&)>
makeHttpsServerUpgrade(Io::TlsConfig tlsConfig);

} // namespace Net
} // namespace Euph

#endif // EUPHHTTPCODECS_HPP
