#ifndef ELVHTTP_HPP
#define ELVHTTP_HPP
/**
 * @file ElvHttp.hpp
 * @brief Minimal HTTP/1.1 request/response types, parser and serializer.
 *
 * This is intentionally a wire-format helper, not a web framework. It supports
 * the methods requested by the netcode/HTTP layer, case-insensitive header
 * lookup, `Content-Length` framing and fixed header/body limits. Chunked
 * transfer, compression, cookies, URL parsing, TLS and automatic body
 * serialization are not implemented here; the optional `HttpBodyCodec` hook
 * is the extension slot a caller installs for custom body framing/serialization,
 * and connection-level concerns stay above this layer.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Net {

/** @brief Supported HTTP methods. */
enum class HttpMethod : std::uint8_t {
	Get,     ///< GET
	Post,    ///< POST
	Put,     ///< PUT
	Patch,   ///< PATCH
	Delete,  ///< DELETE
	Head,    ///< HEAD
	Options, ///< OPTIONS
	Unknown  ///< Unsupported method.
};

/** @brief Returns the canonical method name. */
[[nodiscard]] MH_UTIL_API std::string_view httpMethodName(HttpMethod method) noexcept;

/** @brief Parses a method token; unknown tokens become `HttpMethod::Unknown`. */
[[nodiscard]] MH_UTIL_API HttpMethod httpMethodFromString(std::string_view name) noexcept;

/** @brief Returns a default reason phrase for a status code. */
[[nodiscard]] MH_UTIL_API std::string_view httpReasonPhrase(int status) noexcept;

/** @brief One HTTP header. */
struct HttpHeader {
	std::string name;
	std::string value;
};

/** @brief Header list preserving wire order. */
using HttpHeaders = std::vector<HttpHeader>;

/** @brief Case-insensitive header lookup; returns null when absent. */
[[nodiscard]] MH_UTIL_API const HttpHeader* findHeader(const HttpHeaders& headers,
	std::string_view name) noexcept;

/** @brief Case-insensitive header value lookup; returns an empty view when absent. */
[[nodiscard]] MH_UTIL_API std::string_view headerValue(const HttpHeaders& headers,
	std::string_view name) noexcept;

/** @brief Adds or replaces a header by case-insensitive name. */
MH_UTIL_API void setHeader(HttpHeaders& headers, std::string_view name, std::string value);

/** @brief Removes a header by case-insensitive name. */
MH_UTIL_API void removeHeader(HttpHeaders& headers, std::string_view name);

/** @brief Parsed request. */
struct HttpRequest {
	HttpMethod method = HttpMethod::Get; ///< Request method.
	std::string target = "/";             ///< Origin-form target.
	std::string version = "HTTP/1.1";     ///< HTTP version.
	std::string host;                     ///< Optional Host header value.
	HttpHeaders headers;                  ///< Headers.
	std::string body;                     ///< Body bytes.
};

/** @brief Parsed response. */
struct HttpResponse {
	std::string version = "HTTP/1.1"; ///< HTTP version.
	int statusCode = 200;             ///< Status code.
	std::string reason;               ///< Reason phrase; serializer fills a default.
	HttpHeaders headers;              ///< Headers.
	std::string body;                 ///< Body bytes.
};

/** @brief Parser size limits. */
struct HttpLimits {
	std::size_t maxHeaderBytes = 64 * 1024; ///< Maximum header block size.
	std::size_t maxBodyBytes = 16 * 1024 * 1024; ///< Maximum Content-Length.
	std::size_t maxHeaderCount = 128; ///< Maximum header lines.
};

/** @brief Error categories. */
enum class HttpError : std::uint8_t {
	None,                    ///< Success.
	InvalidMethod,           ///< Unsupported method token.
	InvalidRequestLine,      ///< Malformed request line.
	InvalidResponseLine,     ///< Malformed status line.
	InvalidHeader,           ///< Malformed header line.
	UnsupportedVersion,      ///< Not HTTP/1.0 or HTTP/1.1.
	UnsupportedTransfer,     ///< Transfer-Encoding other than identity.
	HeaderTooLarge,          ///< Header block exceeds the limit.
	BodyTooLarge,            ///< Content-Length exceeds the limit.
	InvalidContentLength,    ///< Bad/duplicate/malformed Content-Length.
	ConnectionClosed,        ///< Peer closed before a complete message.
	Timeout,                 ///< Read/write timeout.
	SocketError,             ///< Transport failure.
	Cancelled,               ///< Caller cancelled the task.
	InvalidArgument          ///< Null/invalid input.
};

/** @brief Returns a stable error name. */
[[nodiscard]] MH_UTIL_API std::string_view httpErrorName(HttpError error) noexcept;

/** @brief Parser progress. */
enum class HttpParseStatus : std::uint8_t {
	Ok,         ///< A complete message is available.
	Incomplete, ///< More bytes are needed.
	Error       ///< The message is malformed/too large.
};

/** @brief Parse result with consumed byte count. */
struct HttpParseResult {
	HttpParseStatus status = HttpParseStatus::Incomplete;
	HttpError error = HttpError::None;
	std::size_t consumed = 0;
	std::size_t contentLength = 0;
};

/** @brief Failure payload emitted by client/server signals. */
struct HttpFailure {
	HttpError error = HttpError::None;
	std::string message;
};

/**
 * @struct HttpBodyCodec
 * @brief Extension seam for body framing and content serialization.
 *
 * The default (both callbacks empty) keeps the built-in
 * `Content-Length`/identity behaviour. Install `decode` to parse another
 * transfer coding (for example chunked) or a content coding (compression); the
 * parser calls it with the bytes after the header terminator and lets it decide
 * how many bytes belong to the message and when more are needed. When installed
 * it is invoked for every parsed body, so implementations should handle ordinary
 * `Content-Length` messages as well as their custom coding. Install `encode` to
 * rewrite the headers and body before serialization (chunked framing,
 * compression, or a JSON body codec). Both callbacks run synchronously and
 * should not throw.
 *
 * @section elv_http_codec_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Request/response headers | `HttpHeaders` | A second header container |
 * | Body bytes | `std::string` | A vector-of-bytes duplicate for bodies |
 * | Parse status/error | `HttpParseStatus`, `HttpError` | A codec-specific error enum |
 */
struct HttpBodyCodec {
	/**
	 * @brief Decodes a complete or partial body from the bytes after the header block.
	 * @param data Bytes available after the header terminator.
	 * @param headers Parsed headers.
	 * @param limits Parser size limits.
	 * @param body Receives the decoded body on `Ok`.
	 * @param consumed Receives the body bytes consumed from @p data.
	 * @param error Receives an error category on `Error`.
	 * @return `Ok` when complete, `Incomplete` when more bytes are needed, or `Error`.
	 */
	std::function<HttpParseStatus(std::string_view data, const HttpHeaders& headers,
		const HttpLimits& limits, std::string& body, std::size_t& consumed,
		HttpError& error)> decode;

	/**
	 * @brief Prepares the body and headers before serialization.
	 * @param headers Headers to inspect or update (for example `Transfer-Encoding`).
	 * @param body Body bytes to replace or encode in place.
	 */
	std::function<void(HttpHeaders& headers, std::string& body)> encode;
};

/**
 * @brief Serializes a request; adds Host/Content-Length when missing.
 * @param request Request to serialize.
 * @param codec Optional body codec; its `encode` callback may rewrite headers/body.
 * @return Serialized bytes, or an empty string for an unknown method.
 */
[[nodiscard]] MH_UTIL_API std::string serializeRequest(const HttpRequest& request,
	const HttpBodyCodec* codec = nullptr);

/**
 * @brief Serializes a response; adds Content-Length/Connection when missing.
 * @param response Response to serialize.
 * @param codec Optional body codec; its `encode` callback may rewrite headers/body.
 * @return Serialized bytes.
 */
[[nodiscard]] MH_UTIL_API std::string serializeResponse(const HttpResponse& response,
	const HttpBodyCodec* codec = nullptr);

/** @brief Stateless HTTP/1.1 parser. */
class MH_UTIL_API HttpParser {
public:
	/**
	 * @brief Parses a request from a byte buffer.
	 * @param data Current receive buffer.
	 * @param request Receives the parsed request on `Ok`.
	 * @param result Parse status and consumed byte count.
	 * @param limits Size limits.
	 * @param codec Optional body codec; its `decode` callback owns body framing.
	 */
	static void parseRequest(std::string_view data, HttpRequest& request,
		HttpParseResult& result, const HttpLimits& limits = {},
		const HttpBodyCodec* codec = nullptr);

	/**
	 * @brief Parses a response from a byte buffer.
	 * @param data Current receive buffer.
	 * @param response Receives the parsed response on `Ok`.
	 * @param result Parse status and consumed byte count.
	 * @param limits Size limits.
	 * @param expectBody False for HEAD responses; leaves the body empty.
	 * @param codec Optional body codec; its `decode` callback owns body framing.
	 */
	static void parseResponse(std::string_view data, HttpResponse& response,
		HttpParseResult& result, const HttpLimits& limits = {},
		bool expectBody = true, const HttpBodyCodec* codec = nullptr);
};

} // namespace Net
} // namespace Elv
#endif // ELVHTTP_HPP

