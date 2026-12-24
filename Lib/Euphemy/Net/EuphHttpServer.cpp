#include "EuphHttpServer.hpp"
#include <array>
#include <exception>
#include <utility>

namespace Euph {
namespace Net {

namespace {

/** @brief Maps a parser/transport error to a reasonable status code. */
int errorStatus(Elv::Net::HttpError error) {
	switch (error) {
	case Elv::Net::HttpError::HeaderTooLarge: return 431;
	case Elv::Net::HttpError::BodyTooLarge: return 413;
	case Elv::Net::HttpError::InvalidMethod: return 501;
	case Elv::Net::HttpError::UnsupportedTransfer: return 501;
	case Elv::Net::HttpError::Timeout: return 408;
	case Elv::Net::HttpError::SocketError: return 500;
	default: return 400;
	}
}

} // namespace

HttpServer::HttpServer(std::string host, std::string port, HttpRequestHandler& handler,
	HttpServerOptions options)
	: host_(std::move(host)), port_(std::move(port)), handler_(handler), options_(options) {}

HttpServer::~HttpServer() {
	stop();
}

bool HttpServer::start() {
	stop();
	try {
		const char* host = host_.empty() ? nullptr : host_.c_str();
		const auto endpoint = Io::Socket::resolveEndpoint(options_.family, options_.type,
			host, port_.c_str(), true);
		if (!endpoint.has_value()) {
			report(Elv::Net::HttpError::SocketError, "server endpoint resolution failed");
			return false;
		}
		Io::Socket listener(options_.family, options_.type, true);
		listener.setReuseAddr(true);
		HttpConnection::setTimeouts(listener, options_.requestTimeout);
		if (!listener.bindTo(*endpoint)) {
			report(Elv::Net::HttpError::SocketError, "server bind failed");
			return false;
		}
		if (options_.type == Io::SocketType::TCP
			&& listener.listenForConnections(options_.backlog) != 0) {
			report(Elv::Net::HttpError::SocketError, "server listen failed");
			return false;
		}
		socket_.emplace(std::move(listener));
		running_.store(true, std::memory_order_release);
		return true;
	} catch (const std::exception& exception) {
		report(Elv::Net::HttpError::SocketError, exception.what());
		return false;
	} catch (...) {
		report(Elv::Net::HttpError::SocketError, "server start failed");
		return false;
	}
}

void HttpServer::stop() {
	running_.store(false, std::memory_order_release);
	socket_.reset();
}

bool HttpServer::listening() const noexcept {
	return socket_.has_value();
}

std::optional<std::uint16_t> HttpServer::localPort() const {
	return socket_.has_value() ? socket_->localPort() : std::nullopt;
}

Elv::Net::HttpResponse HttpServer::makeErrorResponse(Elv::Net::HttpError error,
	std::string message) {
	Elv::Net::HttpResponse response;
	response.statusCode = errorStatus(error);
	response.reason = std::string(Elv::Net::httpReasonPhrase(response.statusCode));
	Elv::Net::setHeader(response.headers, "Content-Type", "text/plain; charset=utf-8");
	response.body = std::move(message);
	return response;
}

bool HttpServer::sendError(Elv::Io::Device& stream, Elv::Net::HttpError error, std::string message) {
	const std::string wire = Elv::Net::serializeResponse(makeErrorResponse(error, std::move(message)),
		options_.bodyCodec.encode ? &options_.bodyCodec : nullptr);
	std::string ignored;
	const Elv::Net::HttpError writeError = HttpConnection::write(stream, wire, ignored);
	if (writeError != Elv::Net::HttpError::None) {
		report(writeError, ignored);
		return false;
	}
	return true;
}

void HttpServer::report(Elv::Net::HttpError error, std::string message) {
	onFailure.emit(Elv::Net::HttpFailure { error, std::move(message) });
}

bool HttpServerHooks::empty() const noexcept {
	return !onConnection && !upgradeConnection && !decodeRequest && !authorise
		&& !decorateResponse && !keepAlive;
}

void HttpServer::setHooks(HttpServerHooks hooks) { hooks_ = std::move(hooks); }

bool HttpServer::serveTcp() {
	if (!socket_.has_value()) return false;
	const intptr_t raw = socket_->acceptConnection();
	if (raw == static_cast<intptr_t>(Io::InvalidSocketHandle)) {
		report(Elv::Net::HttpError::SocketError, "accept failed");
		return false;
	}
	Io::Socket connection(raw, Io::SocketState::CONNECTED);
	HttpConnection::setTimeouts(connection, options_.requestTimeout);

	if (hooks_.onConnection) {
		bool accepted = false;
		try {
			accepted = hooks_.onConnection(connection);
		} catch (...) {
			accepted = false;
		}
		if (!accepted) {
			report(Elv::Net::HttpError::InvalidArgument, "connection declined by onConnection hook");
			return true; // the server itself is fine; one connection was refused
		}
	}

	// An upgrade hook returns an owning `Device` (for example a TLS stream) that replaces the
	// socket for the whole connection. A null or invalid result is a refused connection, not a
	// silent fallback to plaintext.
	std::unique_ptr<Elv::Io::Device> upgraded;
	Elv::Io::Device* stream = &connection;
	if (hooks_.upgradeConnection) {
		try {
			upgraded = hooks_.upgradeConnection(connection);
		} catch (...) {
			upgraded.reset();
		}
		if (!upgraded || !upgraded->isValid()) {
			report(Elv::Net::HttpError::SocketError, "connection upgrade failed");
			return true;
		}
		stream = upgraded.get();
	}
	const Elv::Net::HttpBodyCodec* decodeCodec = options_.bodyCodec.decode
		? &options_.bodyCodec : nullptr;
	const Elv::Net::HttpBodyCodec* encodeCodec = options_.bodyCodec.encode
		? &options_.bodyCodec : nullptr;

	// Bytes read past the previous request on this connection. Keep-alive is sequential: a
	// pipelined request is carried over instead of being lost with the read buffer.
	std::string carry;
	for (int exchange = 0;; ++exchange) {
		Elv::Net::HttpRequest request;
		std::string message;
		const Elv::Net::HttpError readError = HttpConnection::readRequest(
			*stream, options_.limits, request, message, &carry, decodeCodec);
		if (readError != Elv::Net::HttpError::None) {
			// A reused connection whose peer went away is a normal end, not a server failure.
			if (exchange > 0 &&
				(readError == Elv::Net::HttpError::Timeout || readError == Elv::Net::HttpError::ConnectionClosed)) {
				return true;
			}
			report(readError, message);
			return sendError(*stream, readError, std::move(message));
		}

		if (hooks_.decodeRequest) {
			try {
				hooks_.decodeRequest(request);
			} catch (...) {
				// A decoder hook that throws has no opinion; the request is handled as parsed.
			}
		}

		Elv::Net::HttpResponse response;
		bool haveResponse = false;
		if (hooks_.authorise) {
			try {
				std::optional<Elv::Net::HttpResponse> early = hooks_.authorise(request);
				if (early.has_value()) {
					response = std::move(*early);
					haveResponse = true;
				}
			} catch (...) {
				haveResponse = false;
			}
		}

		if (!haveResponse) {
			bool handled = false;
			try {
				handled = handler_.handle(request, response);
			} catch (const std::exception& exception) {
				report(Elv::Net::HttpError::SocketError, exception.what());
				return sendError(*stream, Elv::Net::HttpError::SocketError, exception.what());
			} catch (...) {
				report(Elv::Net::HttpError::SocketError, "handler failure");
				return sendError(*stream, Elv::Net::HttpError::SocketError, "handler failure");
			}
			if (!handled) {
				return sendError(*stream, Elv::Net::HttpError::InvalidArgument,
					"handler rejected request");
			}
		}

		if (hooks_.decorateResponse) {
			try {
				hooks_.decorateResponse(request, response);
			} catch (...) {
				// Same rule: a broken decorator must not cost the client its response.
			}
		}

		bool keepAlive = false;
		if (hooks_.keepAlive) {
			try {
				keepAlive = hooks_.keepAlive(request, response);
			} catch (...) {
				keepAlive = false;
			}
		}
		// The framing header has to agree with what the server actually does, or the next client
		// on this socket waits for a close that never comes.
		Elv::Net::setHeader(response.headers, "Connection", keepAlive ? "keep-alive" : "close");

		if (request.method == Elv::Net::HttpMethod::Head) {
			if (Elv::Net::findHeader(response.headers, "Content-Length") == nullptr) {
				Elv::Net::setHeader(response.headers, "Content-Length",
					std::to_string(response.body.size()));
			}
			response.body.clear();
		}

		const std::string wire = Elv::Net::serializeResponse(response, encodeCodec);
		const Elv::Net::HttpError writeError = HttpConnection::write(*stream, wire, message);
		if (writeError != Elv::Net::HttpError::None) {
			report(writeError, message);
			return false;
		}
		if (!keepAlive) return true;
	}
}

bool HttpServer::serveUdp() {
	if (!socket_.has_value()) return false;
	std::array<std::byte, 65535> buffer {};
	Elv::Net::Endpoint from;
	Elv::Net::NetError status = Elv::Net::NetError::None;
	const auto received = socket_->receiveDatagram(buffer, from, &status);
	if (!received.has_value()) {
		if (status == Elv::Net::NetError::WouldBlock) return true;
		report(Elv::Net::HttpError::Timeout, "UDP receive failed");
		return false;
	}
	Elv::Net::HttpRequest request;
	Elv::Net::HttpParseResult parsed;
	Elv::Net::HttpParser::parseRequest(
		std::string_view(reinterpret_cast<const char*>(buffer.data()), *received),
		request, parsed, options_.limits,
		options_.bodyCodec.decode ? &options_.bodyCodec : nullptr);
	Elv::Net::HttpResponse response;
	if (parsed.status != Elv::Net::HttpParseStatus::Ok) {
		const Elv::Net::HttpError error = parsed.status == Elv::Net::HttpParseStatus::Incomplete
			? Elv::Net::HttpError::BodyTooLarge : parsed.error;
		report(error, "UDP request parse failed");
		response = makeErrorResponse(error, std::string(Elv::Net::httpErrorName(error)));
	} else {
		bool handled = false;
		try {
			handled = handler_.handle(request, response);
		} catch (const std::exception& exception) {
			report(Elv::Net::HttpError::SocketError, exception.what());
			response = makeErrorResponse(Elv::Net::HttpError::SocketError, exception.what());
		} catch (...) {
			report(Elv::Net::HttpError::SocketError, "handler failure");
			response = makeErrorResponse(Elv::Net::HttpError::SocketError, "handler failure");
		}
		if (!handled) {
			response = makeErrorResponse(Elv::Net::HttpError::InvalidArgument,
				"handler rejected request");
		}
	}
	if (request.method == Elv::Net::HttpMethod::Head) {
		if (Elv::Net::findHeader(response.headers, "Content-Length") == nullptr) {
			Elv::Net::setHeader(response.headers, "Content-Length",
				std::to_string(response.body.size()));
		}
		response.body.clear();
	}
	const std::string wire = Elv::Net::serializeResponse(response,
		options_.bodyCodec.encode ? &options_.bodyCodec : nullptr);
	const auto payload = std::span<const std::byte>(
		reinterpret_cast<const std::byte*>(wire.data()), wire.size());
	const Elv::Net::NetError sendStatus = socket_->sendDatagram(from, payload);
	if (sendStatus != Elv::Net::NetError::None) {
		report(Elv::Net::HttpError::SocketError, "UDP response send failed");
		return false;
	}
	return true;
}

bool HttpServer::serveOne() {
	if (!running_.load(std::memory_order_acquire) || !socket_.has_value()) return false;
	return options_.type == Io::SocketType::UDP ? serveUdp() : serveTcp();
}

void HttpServer::run() {
	while (running_.load(std::memory_order_acquire)) {
		if (!serveOne()) break;
	}
}

} // namespace Net
} // namespace Euph

