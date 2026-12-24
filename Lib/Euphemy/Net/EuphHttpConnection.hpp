#ifndef EUPHHTTPCONNECTION_HPP
#define EUPHHTTPCONNECTION_HPP
/**
 * @file EuphHttpConnection.hpp
 * @brief Small blocking HTTP read/write helpers over a byte device.
 *
 * These helpers deliberately assume a blocking stream with SO_RCVTIMEO/
 * SO_SNDTIMEO configured. The stream is any `Elv::Io::Device` so a TLS wrapper or
 * another `Device` decorator can be passed instead of the raw socket. They stop
 * at the first complete HTTP message; connection reuse, chunking and TLS are
 * supplied by the server/client hooks or an installed `HttpBodyCodec`.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Net/ElvHttp.hpp>
#include <chrono>
#include <string>
#include <string_view>

namespace Euph {
namespace Net {

/** @brief Shared blocking HTTP connection helpers. */
class MH_EUPH_API HttpConnection {
public:
	/**
	 * @brief Applies receive/send timeouts to a socket.
	 * @param socket Socket to configure.
	 * @param timeout Timeout in milliseconds.
	 */
	static void setTimeouts(Io::Socket& socket, std::chrono::milliseconds timeout);

	/**
	 * @brief Reads one request from a blocking stream.
	 * @param stream Blocking connected stream (socket or upgraded device).
	 * @param limits Parser limits.
	 * @param request Receives the request.
	 * @param message Receives a diagnostic on failure.
	 * @param carry Bytes already read past the previous request, on entry; the bytes read past
	 *        *this* request, on return.
	 * @param codec Optional body codec passed to the parser.
	 * @return Error code.
	 */
	static Elv::Net::HttpError readRequest(Elv::Io::Device& stream,
		const Elv::Net::HttpLimits& limits, Elv::Net::HttpRequest& request,
		std::string& message, std::string* carry = nullptr,
		const Elv::Net::HttpBodyCodec* codec = nullptr);

	/**
	 * @brief Reads one response from a blocking stream.
	 * @param stream Blocking connected stream (socket or upgraded device).
	 * @param limits Parser limits.
	 * @param expectBody False for HEAD.
	 * @param response Receives the response.
	 * @param message Receives a diagnostic on failure.
	 * @param codec Optional body codec passed to the parser.
	 * @return Error code.
	 */
	static Elv::Net::HttpError readResponse(Elv::Io::Device& stream,
		const Elv::Net::HttpLimits& limits, bool expectBody, Elv::Net::HttpResponse& response,
		std::string& message, const Elv::Net::HttpBodyCodec* codec = nullptr);

	/**
	 * @brief Writes every byte in a message.
	 * @param stream Connected stream (socket or upgraded device).
	 * @param data Serialized message.
	 * @param message Receives a diagnostic on failure.
	 * @return Error code.
	 */
	static Elv::Net::HttpError write(Elv::Io::Device& stream, std::string_view data,
		std::string& message);
};

} // namespace Net
} // namespace Euph
#endif // EUPHHTTPCONNECTION_HPP
