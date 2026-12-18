/**
 * @file HttpTests.cpp
 * @brief Minimal HTTP parser, client and server tests.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Net/ElvHttp.hpp>
#include <Elvavena/Util/Concurrency/ElvEventLoop.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Euphemy/Net/EuphHttpClient.hpp>
#include <Euphemy/Net/EuphHttpServer.hpp>
#include <array>
#include <optional>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

namespace {

using namespace Elv;
using namespace Elv::Net;

class EchoHandler final : public Euph::Net::HttpRequestHandler {
public:
	bool handle(const HttpRequest& request, HttpResponse& response) override {
		response.statusCode = 200;
		response.reason = "OK";
		setHeader(response.headers, "Content-Type", "text/plain");
		response.body = request.method == HttpMethod::Head ? "head-body" : request.body;
		if (response.body.empty()) response.body = "ok";
		return true;
	}
};

std::string portString(std::uint16_t port) {
	return std::to_string(port);
}

/** @brief Small chunked-transfer codec used to prove the body-codec extension slot. */
Elv::Net::HttpBodyCodec makeChunkedCodec() {
	Elv::Net::HttpBodyCodec codec;
	codec.encode = [](HttpHeaders& headers, std::string& body) {
		removeHeader(headers, "Content-Length");
		setHeader(headers, "Transfer-Encoding", "chunked");
		std::string framed;
		if (!body.empty()) {
			std::ostringstream size;
			size << std::hex << body.size();
			framed.append(size.str()).append("\r\n").append(body).append("\r\n");
		}
		framed.append("0\r\n\r\n");
		body = std::move(framed);
	};
	codec.decode = [](std::string_view data, const HttpHeaders&, const HttpLimits& limits,
		std::string& body, std::size_t& consumed, HttpError& error) -> HttpParseStatus {
		std::size_t position = 0;
		std::string decoded;
		for (;;) {
			const std::size_t lineEnd = data.find("\r\n", position);
			if (lineEnd == std::string_view::npos) return HttpParseStatus::Incomplete;
			const std::string_view line = data.substr(position, lineEnd - position);
			if (line.empty()) {
				error = HttpError::InvalidHeader;
				return HttpParseStatus::Error;
			}
			std::size_t chunkSize = 0;
			for (const char digit : line) {
				std::size_t value = 0;
				if (digit >= '0' && digit <= '9') value = static_cast<std::size_t>(digit - '0');
				else if (digit >= 'a' && digit <= 'f') value = static_cast<std::size_t>(digit - 'a' + 10);
				else if (digit >= 'A' && digit <= 'F') value = static_cast<std::size_t>(digit - 'A' + 10);
				else {
					error = HttpError::InvalidHeader;
					return HttpParseStatus::Error;
				}
				chunkSize = chunkSize * 16 + value;
				if (chunkSize > limits.maxBodyBytes) {
					error = HttpError::BodyTooLarge;
					return HttpParseStatus::Error;
				}
			}
			position = lineEnd + 2;
			if (chunkSize == 0) {
				if (data.size() < position + 2) return HttpParseStatus::Incomplete;
				if (data.substr(position, 2) != "\r\n") {
					error = HttpError::InvalidHeader;
					return HttpParseStatus::Error;
				}
				position += 2;
				body = std::move(decoded);
				consumed = position;
				return HttpParseStatus::Ok;
			}
			if (data.size() < position + chunkSize + 2) return HttpParseStatus::Incomplete;
			decoded.append(data.substr(position, chunkSize));
			position += chunkSize;
			if (data.substr(position, 2) != "\r\n") {
				error = HttpError::InvalidHeader;
				return HttpParseStatus::Error;
			}
			position += 2;
			if (decoded.size() > limits.maxBodyBytes) {
				error = HttpError::BodyTooLarge;
				return HttpParseStatus::Error;
			}
		}
	};
	return codec;
}

/** @brief Pass-through device used to prove the server's connection upgrade seam. */
class SocketDeviceAdapter final : public Elv::Io::Device {
public:
	explicit SocketDeviceAdapter(Euph::Io::Socket& socket) : socket_(socket) {}

	std::size_t read(void* buffer, std::size_t size, std::size_t count) override {
		return socket_.read(buffer, size, count);
	}

	std::size_t write(const void* buffer, std::size_t size, std::size_t count) override {
		return socket_.write(buffer, size, count);
	}

	int seek(long, Elv::Io::SeekOrigin) override { return -1; }
	long tell() override { return 0; }
	std::size_t size() override { return 0; }
	bool eof() override { return false; }
	Elv::Io::Mode getMode() const override { return Elv::Io::Mode::READ_WRITE; }
	bool flush() override { return socket_.flush(); }
	bool isValid() const override { return socket_.isValid(); }

private:
	Euph::Io::Socket& socket_;
};

} // namespace

TEST_CASE("HTTP request and response parser round-trips", "[http]")
{
	HttpRequest request;
	request.method = HttpMethod::Post;
	request.target = "/items?limit=2";
	request.host = "example.test:8080";
	request.body = "hello";
	setHeader(request.headers, "Content-Type", "text/plain");
	const std::string wire = serializeRequest(request);
	CHECK(wire.find("POST /items?limit=2 HTTP/1.1\r\n") == 0);
	CHECK(wire.find("Host: example.test:8080\r\n") != std::string::npos);
	CHECK(wire.find("Content-Length: 5\r\n") != std::string::npos);

	HttpRequest parsed;
	HttpParseResult result;
	HttpParser::parseRequest(wire, parsed, result);
	REQUIRE(result.status == HttpParseStatus::Ok);
	CHECK(result.consumed == wire.size());
	CHECK(parsed.method == HttpMethod::Post);
	CHECK(parsed.target == "/items?limit=2");
	CHECK(parsed.host == "example.test:8080");
	CHECK(parsed.body == "hello");
	CHECK(headerValue(parsed.headers, "content-type") == "text/plain");

	HttpResponse response;
	response.statusCode = 201;
	response.reason = "Created";
	response.body = "made";
	const std::string responseWire = serializeResponse(response);
	HttpResponse parsedResponse;
	HttpParser::parseResponse(responseWire, parsedResponse, result);
	REQUIRE(result.status == HttpParseStatus::Ok);
	CHECK(parsedResponse.statusCode == 201);
	CHECK(parsedResponse.reason == "Created");
	CHECK(parsedResponse.body == "made");
}

TEST_CASE("HTTP parser reports incomplete, oversized and malformed messages", "[http]")
{
	const std::string partial = "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhe";
	HttpRequest request;
	HttpParseResult result;
	HttpParser::parseRequest(partial, request, result);
	CHECK(result.status == HttpParseStatus::Incomplete);
	CHECK(result.contentLength == 5);

	HttpParser::parseRequest("GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
		request, result);
	CHECK(result.status == HttpParseStatus::Error);
	CHECK(result.error == HttpError::UnsupportedTransfer);

	HttpParser::parseRequest("BOGUS / HTTP/1.1\r\n\r\n", request, result);
	CHECK(result.status == HttpParseStatus::Error);
	CHECK(result.error == HttpError::InvalidMethod);

	HttpLimits limits;
	limits.maxHeaderBytes = 8;
	HttpParser::parseRequest("GET / HTTP/1.1\r\nHost: example\r\n\r\n", request, result, limits);
	CHECK(result.status == HttpParseStatus::Error);
	CHECK(result.error == HttpError::HeaderTooLarge);
}

TEST_CASE("HTTP parser omits HEAD response bodies", "[http]")
{
	const std::string wire = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
	HttpResponse response;
	HttpParseResult result;
	HttpParser::parseResponse(wire, response, result, {}, false);
	REQUIRE(result.status == HttpParseStatus::Ok);
	CHECK(response.body.empty());
	CHECK(result.consumed == wire.size() - 5);
	CHECK(headerValue(response.headers, "Content-Length") == "5");
}

TEST_CASE("HTTP client and TCP server exchange a POST body", "[http][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());
	std::atomic<bool> served { false };
	std::thread serverThread([&] { served.store(server.serveOne()); });
	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	HttpRequest request;
	request.method = HttpMethod::Post;
	request.target = "/echo";
	request.body = "hello over tcp";
	setHeader(request.headers, "Content-Type", "text/plain");
	const Euph::Net::HttpResult result = client.request(request);
	serverThread.join();
	CHECK(served.load());
	REQUIRE(result.ok);
	CHECK(result.response.statusCode == 200);
	CHECK(result.response.body == "hello over tcp");
	CHECK(headerValue(result.response.headers, "Content-Type") == "text/plain");
	server.stop();
}

TEST_CASE("HTTP HEAD response has headers but no body", "[http][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());
	std::thread serverThread([&] { (void)server.serveOne(); });
	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	HttpRequest request;
	request.method = HttpMethod::Head;
	request.target = "/head";
	const Euph::Net::HttpResult result = client.request(request);
	serverThread.join();
	REQUIRE(result.ok);
	CHECK(result.response.statusCode == 200);
	CHECK(result.response.body.empty());
	CHECK(headerValue(result.response.headers, "Content-Length") == "9");
	server.stop();
}

TEST_CASE("HTTP client can run through an EventLoop", "[http][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());
	std::thread serverThread([&] { (void)server.serveOne(); });
	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	Elv::Util::EventLoop loop;
	HttpRequest request;
	request.method = HttpMethod::Get;
	request.target = "/async";
	auto future = client.requestAsync(loop, request);
	const Euph::Net::HttpResult result = future.get();
	serverThread.join();
	REQUIRE(result.ok);
	CHECK(result.response.body == "ok");
	server.stop();
}

TEST_CASE("HTTP client and UDP server exchange a datagram request", "[http][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServerOptions serverOptions;
	serverOptions.type = Euph::Io::SocketType::UDP;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler, serverOptions);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());
	std::thread serverThread([&] { (void)server.serveOne(); });
	Euph::Net::HttpClientOptions clientOptions;
	clientOptions.type = Euph::Io::SocketType::UDP;
	Euph::Net::HttpClient client("127.0.0.1", portString(*port), clientOptions);
	HttpRequest request;
	request.method = HttpMethod::Put;
	request.target = "/udp";
	request.body = "udp-body";
	const Euph::Net::HttpResult result = client.request(request);
	serverThread.join();
	REQUIRE(result.ok);
	CHECK(result.response.body == "udp-body");
	server.stop();
}

TEST_CASE("HTTP client failure signal is emitted for invalid methods", "[http]")
{
	Euph::Net::HttpClient client("127.0.0.1", "1");
	std::atomic<int> failures { 0 };
	auto connection = client.onFailure.connect([&](HttpFailure failure) {
		if (failure.error == HttpError::InvalidMethod) failures.fetch_add(1);
	});
	HttpRequest request;
	request.method = HttpMethod::Unknown;
	const Euph::Net::HttpResult result = client.request(request);
	CHECK_FALSE(result.ok);
	CHECK(result.error == HttpError::InvalidMethod);
	CHECK(failures.load() == 1);
	connection.disconnect();
}

TEST_CASE("A client transport override replaces the socket", "[http][hooks]")
{
	Euph::Net::HttpClientOptions options;
	std::string seen;
	options.transport = [&seen](std::string_view request) -> std::optional<std::string> {
		seen.assign(request);
		return std::string("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi");
	};
	Euph::Net::HttpClient client("example.test", "80", options);
	HttpRequest request;
	request.method = HttpMethod::Get;
	request.target = "/through-the-hook";
	const Euph::Net::HttpResult result = client.request(request);

	REQUIRE(result.ok);
	CHECK(result.response.statusCode == 200);
	CHECK(result.response.body == "hi");
	// The hook saw exactly the bytes the client would have written.
	CHECK(seen.find("GET /through-the-hook HTTP/1.1") == 0);
	CHECK(seen.find("Host: example.test") != std::string::npos);
}

TEST_CASE("A transport override that delivers nothing is a transport failure", "[http][hooks]")
{
	Euph::Net::HttpClientOptions options;
	options.transport = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
	Euph::Net::HttpClient client("example.test", "80", options);
	HttpRequest request;
	request.method = HttpMethod::Get;
	request.target = "/";
	const Euph::Net::HttpResult result = client.request(request);
	CHECK_FALSE(result.ok);
	CHECK(result.error == HttpError::SocketError);
}

TEST_CASE("Server hooks shape the request and the response", "[http][hooks]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());

	Euph::Net::HttpServerHooks hooks;
	std::string decodedTarget;
	std::string decoratedBody;
	bool authoriseCalled = false;
	hooks.decodeRequest = [&decodedTarget](HttpRequest& request) {
		// A URL-decoding hook: rewrite the target so the handler sees the decoded form.
		decodedTarget = request.target;
		request.target = "/decoded";
	};
	hooks.authorise = [&authoriseCalled](const HttpRequest&) -> std::optional<HttpResponse> {
		authoriseCalled = true;
		return std::nullopt; // fall through to the handler
	};
	hooks.decorateResponse = [&decoratedBody](const HttpRequest&, HttpResponse& response) {
		decoratedBody = response.body;
		setHeader(response.headers, "X-Decorated", "yes");
	};
	server.setHooks(std::move(hooks));
	CHECK(server.listening());

	std::thread serving([&server] { server.serveOne(); });

	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	HttpRequest request;
	request.method = HttpMethod::Post;
	request.target = "/original";
	request.body = "payload";
	const Euph::Net::HttpResult result = client.request(request);
	serving.join();
	server.stop();

	REQUIRE(result.ok);
	CHECK(authoriseCalled);
	CHECK(decodedTarget == "/original");
	// The handler echoed the (unchanged) body and the decorator marked the response.
	CHECK(decoratedBody == "payload");
	REQUIRE(findHeader(result.response.headers, "X-Decorated") != nullptr);
}

TEST_CASE("An authorise hook can answer without the handler", "[http][hooks]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());

	Euph::Net::HttpServerHooks hooks;
	hooks.authorise = [](const HttpRequest&) -> std::optional<HttpResponse> {
		HttpResponse denied;
		denied.statusCode = 401;
		denied.reason = "Unauthorized";
		denied.body = "no key";
		return denied;
	};
	server.setHooks(std::move(hooks));
	std::thread serving([&server] { server.serveOne(); });

	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	HttpRequest request;
	request.method = HttpMethod::Get;
	request.target = "/";
	const Euph::Net::HttpResult result = client.request(request);
	serving.join();
	server.stop();

	REQUIRE(result.ok);
	CHECK(result.response.statusCode == 401);
	CHECK(result.response.body == "no key");
}

TEST_CASE("HTTP body codec extension supports chunked transfer", "[http][codec]")
{
	const Elv::Net::HttpBodyCodec codec = makeChunkedCodec();
	HttpRequest request;
	request.method = HttpMethod::Post;
	request.target = "/chunked";
	request.body = "hello chunked";
	const std::string wire = serializeRequest(request, &codec);
	CHECK(wire.find("Transfer-Encoding: chunked\r\n") != std::string::npos);
	CHECK(wire.find("Content-Length") == std::string::npos);

	HttpRequest parsed;
	HttpParseResult result;
	HttpParser::parseRequest(wire, parsed, result, {}, &codec);
	REQUIRE(result.status == HttpParseStatus::Ok);
	CHECK(parsed.body == "hello chunked");
	CHECK(result.consumed == wire.size());

	// Without a codec the parser still refuses chunked transfer instead of guessing.
	HttpParser::parseRequest(wire, parsed, result);
	CHECK(result.status == HttpParseStatus::Error);
	CHECK(result.error == HttpError::UnsupportedTransfer);
}

TEST_CASE("HTTP client and server exchange chunked bodies through a body codec",
	"[http][codec][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServerOptions serverOptions;
	serverOptions.bodyCodec = makeChunkedCodec();
	Euph::Net::HttpServer server("127.0.0.1", "0", handler, serverOptions);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());
	std::thread serving([&server] { (void)server.serveOne(); });

	Euph::Net::HttpClientOptions clientOptions;
	clientOptions.bodyCodec = makeChunkedCodec();
	Euph::Net::HttpClient client("127.0.0.1", portString(*port), clientOptions);
	HttpRequest request;
	request.method = HttpMethod::Post;
	request.target = "/chunked";
	request.body = "chunked over tcp";
	const Euph::Net::HttpResult result = client.request(request);
	serving.join();
	server.stop();

	REQUIRE(result.ok);
	CHECK(headerValue(result.response.headers, "Transfer-Encoding") == "chunked");
	CHECK(result.response.body == "chunked over tcp");
}

TEST_CASE("Server upgrade hook replaces the socket with a device", "[http][hooks][socket]")
{
	EchoHandler handler;
	Euph::Net::HttpServer server("127.0.0.1", "0", handler);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());

	std::atomic<bool> upgraded { false };
	Euph::Net::HttpServerHooks hooks;
	hooks.upgradeConnection = [&upgraded](Euph::Io::Socket& socket)
		-> std::unique_ptr<Elv::Io::Device> {
		upgraded.store(true);
		return std::make_unique<SocketDeviceAdapter>(socket);
	};
	server.setHooks(std::move(hooks));
	std::thread serving([&server] { (void)server.serveOne(); });

	Euph::Net::HttpClient client("127.0.0.1", portString(*port));
	HttpRequest request;
	request.method = HttpMethod::Get;
	request.target = "/upgraded";
	const Euph::Net::HttpResult result = client.request(request);
	serving.join();
	server.stop();

	CHECK(upgraded.load());
	REQUIRE(result.ok);
	CHECK(result.response.body == "ok");
}

TEST_CASE("Keep-alive serves two pipelined requests on one connection", "[http][hooks]")
{
	EchoHandler handler;
	Euph::Net::HttpServerOptions options;
	options.requestTimeout = std::chrono::milliseconds(2000);
	Euph::Net::HttpServer server("127.0.0.1", "0", handler, options);
	REQUIRE(server.start());
	const auto port = server.localPort();
	REQUIRE(port.has_value());

	int exchanges = 0;
	Euph::Net::HttpServerHooks hooks;
	// Keep the connection only for the first exchange, so the server closes after the second and
	// the serving thread finishes on its own.
	hooks.keepAlive = [&exchanges](const HttpRequest&, const HttpResponse&) {
		return ++exchanges < 2;
	};
	server.setHooks(std::move(hooks));

	std::thread serving([&server] { server.serveOne(); });

	Euph::Io::Socket socket(Euph::Io::AddressFamily::IPV4, Euph::Io::SocketType::TCP,
		"127.0.0.1", portString(*port).c_str());
	socket.setBlocking(true);
	REQUIRE(socket.connectTo());
	// Both requests in one write: the second lands in the first read's buffer, which is exactly
	// what the carry parameter exists for.
	const std::string pipeline =
		"GET /one HTTP/1.1\r\nHost: test\r\n\r\n"
		"GET /two HTTP/1.1\r\nHost: test\r\n\r\n";
	REQUIRE(socket.write(pipeline.data(), 1, pipeline.size()) == pipeline.size());

	std::string received;
	std::array<char, 512> chunk {};
	std::size_t responses = 0;
	for (int attempt = 0; attempt < 64 && responses < 2; ++attempt) {
		const std::size_t got = socket.read(chunk.data(), 1, chunk.size());
		if (got == 0) break;
		received.append(chunk.data(), got);
		responses = 0;
		for (std::size_t at = received.find("HTTP/1.1"); at != std::string::npos;
			 at = received.find("HTTP/1.1", at + 1)) {
			++responses;
		}
	}
	serving.join();
	server.stop();

	REQUIRE(responses == 2);
	CHECK(received.find("Connection: keep-alive") != std::string::npos);
	CHECK(received.find("Connection: close") != std::string::npos);
	CHECK(exchanges == 2);
}
