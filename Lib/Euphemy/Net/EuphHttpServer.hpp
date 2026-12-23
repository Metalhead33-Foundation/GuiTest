#ifndef EUPHHTTPSERVER_HPP
#define EUPHHTTPSERVER_HPP
/**
 * @file EuphHttpServer.hpp
 * @brief Minimal HTTP server scaffold over `Euph::Io::Socket`.
 *
 * The server owns only the boring part: bind/listen (or bind for UDP), read one
 * request, call a pure-virtual handler, serialize the handler's response, write
 * it and close. Routing, authentication, body interpretation, generated JSON and
 * keep-alive are deliberately left to subclasses/application code.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Euphemy/Net/EuphHttpConnection.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Net/ElvHttp.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <atomic>
#include <functional>
#include <chrono>
#include <memory>
#include <optional>
#include <string>

namespace Euph {
namespace Net {

/** @brief Server configuration. */
struct HttpServerOptions {
	Io::AddressFamily family = Io::AddressFamily::UNSPECIFIED; ///< Address family.
	Io::SocketType type = Io::SocketType::TCP;                 ///< TCP or UDP.
	int backlog = 16;                                          ///< TCP listen backlog.
	std::chrono::milliseconds requestTimeout { 5000 };          ///< I/O timeout.
	Elv::Net::HttpLimits limits {};                             ///< Parser limits.
	/**
	 * @brief Optional body codec for request parsing and response serialization.
	 *
	 * Install `encode`/`decode` callbacks to support chunked transfer encoding,
	 * compression or an application JSON body without subclassing the server.
	 */
	Elv::Net::HttpBodyCodec bodyCodec {};
};

/**
 * @class HttpRequestHandler
 * @brief Pure-virtual request policy supplied by the application.
 */
class MH_EUPH_API HttpRequestHandler {
public:
	virtual ~HttpRequestHandler() = default;

	/**
	 * @brief Handles a complete request.
	 * @param request Parsed request, including headers/body.
	 * @param response Response to serialize; the handler fills status/headers/body.
	 * @return False to let the server send a generic 500 response.
	 */
	virtual bool handle(const Elv::Net::HttpRequest& request,
		Elv::Net::HttpResponse& response) = 0;
};

/**
 * @struct HttpServerHooks
 * @brief Opt-in extension points around the request/response cycle.
 *
 * The server owns the socket, the parser and the serializer. Everything an application might want
 * to change about *policy* is a callback here, so a subclass is not the only way to extend it and
 * a test can install one hook at a time:
 *
 * | Hook | When | What it is for |
 * |---|---|---|
 * | `onConnection` | after accept, before parsing | TLS preflight, access control, logging |
 * | `upgradeConnection` | after `onConnection`, before parsing | replacing the socket with a `Device` such as a TLS stream |
 * | `decodeRequest` | after parse | URL decoding, header normalisation, path rewriting |
 * | `authorise` | before the handler | rejecting early with a complete response (401, redirect) |
 * | `decorateResponse` | after the handler | CORS, compression, extra headers |
 * | `keepAlive` | after the response is final | whether to serve another exchange on this socket |
 *
 * An empty hook is simply not called, so the default behaviour is unchanged. None of them may
 * throw: an exception from `authorise` or `decorateResponse` is treated as "no opinion", which
 * keeps a buggy hook from taking the connection down with it.
 */
struct MH_EUPH_API HttpServerHooks {
	/// Called with the accepted socket. Return false to drop the connection unread.
	std::function<bool(Io::Socket&)> onConnection;
	/**
	 * @brief Returns an owning stream that replaces the accepted socket.
	 *
	 * Install this to wrap the socket in TLS or another `Elv::Io::Device`. Returning null or an
	 * invalid device drops the connection instead of silently falling back to plaintext.
	 */
	std::function<std::unique_ptr<Elv::Io::Device>(Io::Socket&)> upgradeConnection;
	/// Called with the parsed request, may rewrite it in place.
	std::function<void(Elv::Net::HttpRequest&)> decodeRequest;
	/// Called before the handler; a returned response short-circuits handling.
	std::function<std::optional<Elv::Net::HttpResponse>(const Elv::Net::HttpRequest&)> authorise;
	/// Called after the response is decided, may modify it in place.
	std::function<void(const Elv::Net::HttpRequest&, Elv::Net::HttpResponse&)> decorateResponse;
	/// Decides whether the connection is reused. Unset means "one exchange per connection".
	std::function<bool(const Elv::Net::HttpRequest&, const Elv::Net::HttpResponse&)> keepAlive;

	/** @brief True when no hook is installed, i.e. the server behaves as it always has. */
	[[nodiscard]] bool empty() const noexcept;
};

/**
 * @class HttpServer
 * @brief Single-request-per-connection HTTP server scaffold, extensible through hooks.
 */
class MH_EUPH_API HttpServer {
public:
	/**
	 * @brief Creates a server.
	 * @param host Bind host, or empty for wildcard.
	 * @param port Bind port/service.
	 * @param handler Request policy; must outlive the server.
	 * @param options Transport/parser settings.
	 */
	HttpServer(std::string host, std::string port, HttpRequestHandler& handler,
		HttpServerOptions options = {});

	/** @brief Stops the server and releases the listening socket. */
	~HttpServer();

	HttpServer(const HttpServer&) = delete;
	HttpServer& operator=(const HttpServer&) = delete;

	/** @brief Binds/listens. @return True on success. */
	bool start();

	/** @brief Closes the listening socket. */
	void stop();

	/** @brief Returns whether the server owns a bound socket. */
	[[nodiscard]] bool listening() const noexcept;

	/** @brief Returns the bound port, useful when starting with port `0`. */
	[[nodiscard]] std::optional<std::uint16_t> localPort() const;

	/**
	 * @brief Serves one TCP connection or one UDP datagram.
	 * @return False when the transport failed or run should stop.
	 */
	bool serveOne();

	/** @brief Calls `serveOne()` until it fails or `stop()` is called. */
	void run();

	/**
	 * @brief Installs the extension hooks.
	 * @param hooks Callbacks to use; an empty hook is not called.
	 *
	 * Safe to call before `start()`. Replacing the hooks while a connection is being served is the
	 * caller's problem, exactly as it is for the handler itself.
	 */
	void setHooks(HttpServerHooks hooks);

	/** @brief Transport/parser failures; emitted on the calling thread. */
	Elv::Util::Signal<Elv::Net::HttpFailure> onFailure;

private:
	[[nodiscard]] bool serveTcp();
	[[nodiscard]] bool serveUdp();
	[[nodiscard]] bool sendError(Elv::Io::Device& stream, Elv::Net::HttpError error,
		std::string message);
	[[nodiscard]] static Elv::Net::HttpResponse makeErrorResponse(Elv::Net::HttpError error,
		std::string message);
	void report(Elv::Net::HttpError error, std::string message);

	std::string host_;
	std::string port_;
	HttpRequestHandler& handler_;
	HttpServerOptions options_;
	HttpServerHooks hooks_;
	std::optional<Io::Socket> socket_;
	std::atomic<bool> running_ { false };
};

} // namespace Net
} // namespace Euph
#endif // EUPHHTTPSERVER_HPP
