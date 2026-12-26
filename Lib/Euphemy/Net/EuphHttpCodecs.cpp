#include "EuphHttpCodecs.hpp"
#include <Euphemy/Net/EuphHttpConnection.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <sstream>
#include <utility>

namespace Euph {
namespace Net {

namespace {

bool headerContainsToken(std::string_view headerValue, std::string_view token) noexcept {
	std::size_t pos = 0;
	while (pos <= headerValue.size()) {
		const std::size_t comma = headerValue.find(',', pos);
		const std::string_view part = comma == std::string_view::npos
			? headerValue.substr(pos) : headerValue.substr(pos, comma - pos);
		if (Elv::Util::equalsIgnoreCaseAscii(Elv::Util::trim(part, " \t"), token)) return true;
		if (comma == std::string_view::npos) break;
		pos = comma + 1;
	}
	return false;
}

bool parseDecimalSize(std::string_view value, std::size_t& out) noexcept {
	value = Elv::Util::trim(value, " \t");
	if (value.empty()) return false;
	std::uint64_t parsed = 0;
	const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
	if (result.ec != std::errc {} || result.ptr != value.data() + value.size()) return false;
	if (parsed > std::numeric_limits<std::size_t>::max()) return false;
	out = static_cast<std::size_t>(parsed);
	return true;
}

bool parseHexChunkSize(std::string_view line, std::size_t maxAllowed, std::size_t& chunkSize) noexcept {
	// RFC 9112 §7.1.1: chunk-size *( BWS ";" BWS chunk-ext )
	const std::size_t semi = line.find(';');
	const std::string_view sizePart = Elv::Util::trim(
		semi == std::string_view::npos ? line : line.substr(0, semi), " \t");
	if (sizePart.empty()) return false;

	chunkSize = 0;
	for (const char ch : sizePart) {
		std::size_t digit = 0;
		if (ch >= '0' && ch <= '9') digit = static_cast<std::size_t>(ch - '0');
		else if (ch >= 'a' && ch <= 'f') digit = static_cast<std::size_t>(ch - 'a' + 10);
		else if (ch >= 'A' && ch <= 'F') digit = static_cast<std::size_t>(ch - 'A' + 10);
		else return false;

		if (chunkSize > (std::numeric_limits<std::size_t>::max() - digit) / 16u) return false;
		chunkSize = chunkSize * 16u + digit;
		if (chunkSize > maxAllowed) return false;
	}
	return true;
}

Elv::Net::HttpParseStatus decodeContentLength(std::string_view data,
	const Elv::Net::HttpHeaders& headers, const Elv::Net::HttpLimits& limits,
	std::string& body, std::size_t& consumed, Elv::Net::HttpError& error) {
	std::size_t contentLength = 0;
	if (const Elv::Net::HttpHeader* header = Elv::Net::findHeader(headers, "Content-Length")) {
		if (!parseDecimalSize(header->value, contentLength)) {
			error = Elv::Net::HttpError::InvalidContentLength;
			return Elv::Net::HttpParseStatus::Error;
		}
	}
	if (contentLength > limits.maxBodyBytes) {
		error = Elv::Net::HttpError::BodyTooLarge;
		return Elv::Net::HttpParseStatus::Error;
	}
	if (data.size() < contentLength) return Elv::Net::HttpParseStatus::Incomplete;
	body.assign(data.data(), contentLength);
	consumed = contentLength;
	return Elv::Net::HttpParseStatus::Ok;
}

Elv::Net::HttpParseStatus decodeChunked(std::string_view data, const Elv::Net::HttpLimits& limits,
	std::size_t maxTrailerBytes, std::string& body, std::size_t& consumed,
	Elv::Net::HttpError& error) {
	std::size_t position = 0;
	std::string decoded;
	for (;;) {
		const std::size_t lineEnd = data.find("\r\n", position);
		if (lineEnd == std::string_view::npos) return Elv::Net::HttpParseStatus::Incomplete;
		const std::string_view line = data.substr(position, lineEnd - position);
		std::size_t chunkSize = 0;
		if (!parseHexChunkSize(line, limits.maxBodyBytes, chunkSize)) {
			// Distinguish overflow/limit breach from syntax error for accurate status codes.
			std::size_t unbounded = 0;
			error = parseHexChunkSize(line, std::numeric_limits<std::size_t>::max(), unbounded)
				? Elv::Net::HttpError::BodyTooLarge : Elv::Net::HttpError::InvalidHeader;
			return Elv::Net::HttpParseStatus::Error;
		}
		position = lineEnd + 2;
		if (chunkSize == 0) {
			// Parse optional trailer section up to the empty CRLF line.
			const std::size_t trailerStart = position;
			for (;;) {
				const std::size_t trailerEnd = data.find("\r\n", position);
				if (trailerEnd == std::string_view::npos) {
					if (data.size() - trailerStart > maxTrailerBytes) {
						error = Elv::Net::HttpError::HeaderTooLarge;
						return Elv::Net::HttpParseStatus::Error;
					}
					return Elv::Net::HttpParseStatus::Incomplete;
				}
				if (trailerEnd == position) {
					position += 2;
					body = std::move(decoded);
					consumed = position;
					return Elv::Net::HttpParseStatus::Ok;
				}
				position = trailerEnd + 2;
				if (position - trailerStart > maxTrailerBytes) {
					error = Elv::Net::HttpError::HeaderTooLarge;
					return Elv::Net::HttpParseStatus::Error;
				}
			}
		}
		if (decoded.size() > limits.maxBodyBytes || chunkSize > limits.maxBodyBytes - decoded.size()) {
			error = Elv::Net::HttpError::BodyTooLarge;
			return Elv::Net::HttpParseStatus::Error;
		}
		if (data.size() - position < chunkSize + 2) return Elv::Net::HttpParseStatus::Incomplete;
		decoded.append(data.data() + position, chunkSize);
		position += chunkSize;
		if (data.substr(position, 2) != "\r\n") {
			error = Elv::Net::HttpError::InvalidHeader;
			return Elv::Net::HttpParseStatus::Error;
		}
		position += 2;
	}
}

} // namespace

Elv::Net::HttpBodyCodec makeChunkedHttpBodyCodec(ChunkedCodecOptions options) {
	Elv::Net::HttpBodyCodec codec;
	codec.encode = [options](Elv::Net::HttpHeaders& headers, std::string& body) {
		const std::string_view existingTe = Elv::Net::headerValue(headers, "Transfer-Encoding");
		const bool explicitlyChunked = !existingTe.empty() && headerContainsToken(existingTe, "chunked");
		if (body.empty() && !options.encodeEmptyBody && !explicitlyChunked) return;

		Elv::Net::removeHeader(headers, "Content-Length");
		Elv::Net::setHeader(headers, "Transfer-Encoding", "chunked");

		std::string framed;
		framed.reserve(body.size() + 32);
		const std::size_t step = options.chunkSize == 0 ? body.size() : options.chunkSize;
		std::size_t offset = 0;
		while (offset < body.size()) {
			const std::size_t count = std::min(step, body.size() - offset);
			std::ostringstream hexSize;
			hexSize << std::hex << count;
			framed.append(hexSize.str()).append("\r\n");
			framed.append(body.data() + offset, count).append("\r\n");
			offset += count;
		}
		framed.append("0\r\n\r\n");
		body = std::move(framed);
	};

	codec.decode = [options](std::string_view data, const Elv::Net::HttpHeaders& headers,
		const Elv::Net::HttpLimits& limits, std::string& body, std::size_t& consumed,
		Elv::Net::HttpError& error) -> Elv::Net::HttpParseStatus {
		const std::string_view te = Elv::Net::headerValue(headers, "Transfer-Encoding");
		if (te.empty() || Elv::Util::equalsIgnoreCaseAscii(Elv::Util::trim(te, " \t"), "identity")) {
			return decodeContentLength(data, headers, limits, body, consumed, error);
		}
		if (!headerContainsToken(te, "chunked")) {
			error = Elv::Net::HttpError::UnsupportedTransfer;
			return Elv::Net::HttpParseStatus::Error;
		}
		return decodeChunked(data, limits, options.maxTrailerBytes, body, consumed, error);
	};
	return codec;
}

bool shouldKeepAlive(const Elv::Net::HttpRequest& request,
	const Elv::Net::HttpResponse& response) noexcept {
	const std::string_view reqConn = Elv::Net::headerValue(request.headers, "Connection");
	const std::string_view respConn = Elv::Net::headerValue(response.headers, "Connection");
	if (headerContainsToken(reqConn, "close") || headerContainsToken(respConn, "close")) {
		return false;
	}
	if (request.version == "HTTP/1.1") return true;
	if (request.version == "HTTP/1.0") return headerContainsToken(reqConn, "keep-alive");
	return false;
}

std::function<bool(const Elv::Net::HttpRequest&, const Elv::Net::HttpResponse&)> makeKeepAliveHook() {
	return [](const Elv::Net::HttpRequest& request, const Elv::Net::HttpResponse& response) {
		return shouldKeepAlive(request, response);
	};
}

std::function<std::optional<std::string>(std::string_view)> makeHttpsClientTransport(
	std::string host, std::string port, HttpsClientTransportOptions options) {
	if (options.tls.serverName.empty()) options.tls.serverName = host;
	options.tls.role = Io::TlsRole::Client;

	return [host = std::move(host), port = std::move(port), options = std::move(options)](
		std::string_view wire) -> std::optional<std::string> {
		try {
			Io::Socket socket(options.family, Io::SocketType::TCP, host.c_str(), port.c_str());
			socket.setBlocking(true);
			HttpConnection::setTimeouts(socket, options.timeout);
			if (!socket.connectTo()) return std::nullopt;

			Io::TlsDevice tls(socket, options.tls, true);
			if (!tls.isValid()) return std::nullopt;

			std::string message;
			if (HttpConnection::write(tls, wire, message) != Elv::Net::HttpError::None) {
				return std::nullopt;
			}

			const bool expectBody = wire.rfind("HEAD ", 0) != 0;
			const Elv::Net::HttpBodyCodec* codec = options.bodyCodec.decode
				? &options.bodyCodec : nullptr;
			std::string buffer;
			std::array<char, 4096> chunk {};
			for (;;) {
				Elv::Net::HttpResponse parsedResponse;
				Elv::Net::HttpParseResult result;
				Elv::Net::HttpParser::parseResponse(buffer, parsedResponse, result,
					options.limits, expectBody, codec);
				if (result.status == Elv::Net::HttpParseStatus::Ok) {
					return buffer;
				}
				if (result.status == Elv::Net::HttpParseStatus::Error) {
					return std::nullopt;
				}
				const std::size_t received = tls.read(chunk.data(), 1, chunk.size());
				if (received == 0) return std::nullopt;
				buffer.append(chunk.data(), received);
				if (buffer.size() > options.limits.maxHeaderBytes + options.limits.maxBodyBytes) {
					return std::nullopt;
				}
			}
		} catch (...) {
			return std::nullopt;
		}
	};
}

std::function<std::unique_ptr<Elv::Io::Device>(Io::Socket&)> makeHttpsServerUpgrade(
	Io::TlsConfig tlsConfig) {
	tlsConfig.role = Io::TlsRole::Server;
	return [tlsConfig = std::move(tlsConfig)](Io::Socket& socket) -> std::unique_ptr<Elv::Io::Device> {
		auto tls = std::make_unique<Io::TlsDevice>(socket, tlsConfig, true);
		if (!tls->isValid()) return nullptr;
		return tls;
	};
}

} // namespace Net
} // namespace Euph
