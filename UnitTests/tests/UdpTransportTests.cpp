/**
 * @file UdpTransportTests.cpp
 * @brief Localhost smoke tests for the Euphemy UDP transport.
 *
 * The deterministic session tests use the loopback wire. This case exercises
 * the real platform path instead: create two non-blocking UDP sockets, bind one
 * to an ephemeral port, exchange datagrams and verify payload/source handling.
 */
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Net/EuphUdpTransport.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <optional>
#include <vector>
#include <cstdint>
#include <string>
#include <thread>

namespace {

using namespace std::chrono_literals;
using Euph::Net::UdpTransport;

/**
 * @brief Polls a transport until a datagram arrives or the deadline expires.
 * @param transport Transport to poll.
 * @param buffer Destination buffer.
 * @param from Receives the source endpoint.
 * @return Received size, or zero on timeout.
 */
std::size_t receiveEventually(UdpTransport& transport, std::span<std::byte> buffer,
	Elv::Net::Endpoint& from) {
	for (int attempt = 0; attempt < 500; ++attempt) {
		Elv::Net::NetError status = Elv::Net::NetError::None;
		const auto received = transport.receiveFrom(buffer, &status);
		if (received.has_value()) {
			from = received->source;
			return received->size;
		}
		if (status != Elv::Net::NetError::WouldBlock) return 0;
		std::this_thread::sleep_for(1ms);
	}
	return 0;
}

} // namespace

TEST_CASE("UDP transport exchanges datagrams on localhost", "[net][socket]")
{
	UdpTransport server;
	REQUIRE(server.bind("127.0.0.1", "0") == Elv::Net::NetError::None);
	CHECK(server.nativeHandle() != Elv::Io::InvalidNativeHandle);
	const auto local = server.localEndpoint();
	REQUIRE(local.has_value());
	REQUIRE(local->family == AF_INET);

	const auto* address = reinterpret_cast<const sockaddr_in*>(local->storage.data());
	REQUIRE(address->sin_family == AF_INET);
	const std::uint16_t port = ntohs(address->sin_port);
	REQUIRE(port != 0);

	UdpTransport client;
	const auto resolved = client.resolve("127.0.0.1", std::to_string(port));
	REQUIRE(resolved.has_value());

	const std::array<std::byte, 4> request {
		std::byte { 0x01 }, std::byte { 0x02 }, std::byte { 0x03 }, std::byte { 0x04 }
	};
	REQUIRE(client.sendTo(*resolved, request) == Elv::Net::NetError::None);

	std::array<std::byte, 64> serverBuffer {};
	Elv::Net::Endpoint clientEndpoint;
	REQUIRE(receiveEventually(server, serverBuffer, clientEndpoint) == request.size());
	CHECK(serverBuffer[0] == request[0]);
	CHECK(serverBuffer[3] == request[3]);

	const std::array<std::byte, 3> reply {
		std::byte { 0xAA }, std::byte { 0xBB }, std::byte { 0xCC }
	};
	REQUIRE(server.sendTo(clientEndpoint, reply) == Elv::Net::NetError::None);

	std::array<std::byte, 64> clientBuffer {};
	Elv::Net::Endpoint serverEndpoint;
	REQUIRE(receiveEventually(client, clientBuffer, serverEndpoint) == reply.size());
	CHECK(clientBuffer[0] == reply[0]);
	CHECK(clientBuffer[2] == reply[2]);
}

namespace {

/** @brief A reversible "cipher" for the seam test: XOR plus a marker byte. */
struct XorPolicy {
	std::uint8_t key = 0x5A;

	Euph::Net::UdpSecurityPolicy make() {
		Euph::Net::UdpSecurityPolicy policy;
		policy.seal = [key = key](std::span<const std::byte> plain) {
			std::vector<std::byte> wire(plain.size() + 1);
			wire[0] = std::byte { 0xA5 }; // a header byte, so sealing visibly changes the size
			for (std::size_t index = 0; index < plain.size(); ++index) {
				wire[index + 1] = std::byte {
					static_cast<std::uint8_t>(std::to_integer<std::uint8_t>(plain[index]) ^ key) };
			}
			return wire;
		};
		policy.open = [key = key](std::span<const std::byte> wire)
			-> std::optional<std::vector<std::byte>> {
			if (wire.empty() || std::to_integer<std::uint8_t>(wire[0]) != 0xA5) {
				return std::nullopt; // a forged or truncated datagram: drop it
			}
			std::vector<std::byte> plain(wire.size() - 1);
			for (std::size_t index = 1; index < wire.size(); ++index) {
				plain[index - 1] = std::byte {
					static_cast<std::uint8_t>(std::to_integer<std::uint8_t>(wire[index]) ^ key) };
			}
			return plain;
		};
		return policy;
	}
};

} // namespace

TEST_CASE("The UDP security policy seals and opens datagrams", "[net][udp][policy]")
{
	UdpTransport server;
	REQUIRE(server.bind("127.0.0.1", "0") == Elv::Net::NetError::None);
	const auto local = server.localEndpoint();
	REQUIRE(local.has_value());
	const auto* address = reinterpret_cast<const sockaddr_in*>(local->storage.data());
	REQUIRE(address->sin_family == AF_INET);
	const std::uint16_t port = ntohs(address->sin_port);

	XorPolicy xorPolicy;
	Euph::Net::UdpSecurityPolicy serverPolicy = xorPolicy.make();
	int handshakes = 0;
	serverPolicy.handshake = [&handshakes](UdpTransport&) {
		++handshakes;
		return true;
	};
	server.setSecurityPolicy(std::move(serverPolicy));
	CHECK(server.secured());
	REQUIRE(server.beginSession());
	CHECK(handshakes == 1);
	REQUIRE(server.beginSession()); // idempotent: the handshake does not run twice
	CHECK(handshakes == 1);

	UdpTransport client;
	client.setSecurityPolicy(xorPolicy.make());
	REQUIRE(client.beginSession());

	const auto destination = client.resolve("127.0.0.1", std::to_string(port).c_str());
	REQUIRE(destination.has_value());

	const std::string message = "sealed payload";
	std::vector<std::byte> plain(message.size());
	std::memcpy(plain.data(), message.data(), message.size());
	REQUIRE(client.sendTo(*destination, plain) == Elv::Net::NetError::None);

	std::array<std::byte, 64> buffer {};
	Elv::Net::Endpoint from;
	const std::size_t received = receiveEventually(server, buffer, from);
	REQUIRE(received == message.size());
	CHECK(std::memcmp(buffer.data(), message.data(), message.size()) == 0);
}

TEST_CASE("A datagram the policy refuses is dropped without an error", "[net][udp][policy]")
{
	UdpTransport server;
	REQUIRE(server.bind("127.0.0.1", "0") == Elv::Net::NetError::None);
	const auto local = server.localEndpoint();
	REQUIRE(local.has_value());
	const auto* address = reinterpret_cast<const sockaddr_in*>(local->storage.data());
	const std::uint16_t port = ntohs(address->sin_port);

	XorPolicy xorPolicy;
	// No handshake hook: beginSession() must succeed on a policy that has nothing to negotiate.
	server.setSecurityPolicy(xorPolicy.make());
	CHECK(server.beginSession());

	// Send plaintext at a transport that expects sealed bytes; the missing marker drops it.
	UdpTransport attacker;
	const auto destination = attacker.resolve("127.0.0.1", std::to_string(port).c_str());
	REQUIRE(destination.has_value());
	const std::string plaintext = "not sealed";
	std::vector<std::byte> bytes(plaintext.size());
	std::memcpy(bytes.data(), plaintext.data(), plaintext.size());
	REQUIRE(attacker.sendTo(*destination, bytes) == Elv::Net::NetError::None);

	std::array<std::byte, 64> buffer {};
	Elv::Net::Endpoint from;
	CHECK(receiveEventually(server, buffer, from) == 0);
}

TEST_CASE("An identity policy leaves the transport plaintext", "[net][udp][policy]")
{
	UdpTransport transport;
	CHECK_FALSE(transport.secured());
	// No policy: beginSession has nothing to do and says so by succeeding.
	CHECK(transport.beginSession());
	transport.setSecurityPolicy({});
	CHECK_FALSE(transport.secured());
}
