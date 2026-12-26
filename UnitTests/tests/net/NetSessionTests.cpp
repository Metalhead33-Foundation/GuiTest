/**
 * @file NetSessionTests.cpp
 * @brief End-to-end tests for the poll-driven reliable session.
 *
 * Every case runs two sessions over the deterministic loopback wire. The tests
 * cover handshake recovery, reliable ordered delivery under packet loss,
 * fragmentation, acknowledgement tags, heartbeats/timeouts and graceful
 * disconnect without touching an OS socket.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Net/ElvLoopbackTransport.hpp>
#include <Elvavena/Net/ElvNetSecurity.hpp>
#include <Elvavena/Net/ElvNetSession.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include "support/TestSupport.hpp"

namespace {

using namespace std::chrono_literals;
using Elv::Net::ChannelId;
using Elv::Net::Endpoint;
using Elv::Net::InvalidPeer;
using Elv::Net::LoopbackNetwork;
using Elv::Net::LoopbackTransport;
using Elv::Net::NetError;
using Elv::Net::PeerId;
using Elv::Net::SendOptions;
using Elv::Net::Session;
using Elv::Net::SessionConfig;
using Elv::Net::SessionEvents;
using Elv::Net::SessionState;
using Elv::Net::TimePoint;

/** @brief Event sink that records everything the tests need to inspect. */
struct RecordingEvents final : SessionEvents {
	std::vector<std::vector<std::byte>> received; ///< Complete payloads.
	std::vector<ChannelId> channels;             ///< Channel of each payload.
	std::vector<std::uint64_t> acked;            ///< Acknowledgement tags.
	std::vector<std::uint64_t> lost;             ///< Lost tags.
	std::vector<PeerId> connected;               ///< Connected peer ids.
	std::vector<std::pair<PeerId, NetError>> disconnected; ///< Disconnect events.

	void onPeerConnected(PeerId peer, const Endpoint&) override {
		connected.push_back(peer);
	}

	void onPeerDisconnected(PeerId peer, NetError reason) override {
		disconnected.emplace_back(peer, reason);
	}

	void onPacketReceived(PeerId, ChannelId channel,
		std::span<const std::byte> payload) override {
		received.emplace_back(payload.begin(), payload.end());
		channels.push_back(channel);
	}

	void onPacketAcknowledged(PeerId, std::uint64_t userTag) override {
		acked.push_back(userTag);
	}

	void onPacketLost(PeerId, std::uint64_t userTag) override {
		lost.push_back(userTag);
	}
};

/** @brief Builds a session configuration with short test timers. */
SessionConfig makeSessionConfig() {
	SessionConfig config;
	config.retransmissionTimeout = 20ms;
	config.heartbeatInterval = 50ms;
	config.peerTimeout = 2s;
	config.fragmentTimeout = 300ms;
	config.handshakeSeed = 123456789;
	return config;
}

/** @brief Advances the wire and pumps both sessions for a number of steps. */
void pump(LoopbackNetwork& network, Session& first, Session& second,
	TimePoint& now, std::chrono::milliseconds step, int iterations) {
	for (int index = 0; index < iterations; ++index) {
		network.advanceTo(now);
		first.poll(now);
		second.poll(now);
		first.flush(now);
		second.flush(now);
		now += step;
	}
}

/** @brief Creates a loopback configuration with a short one-way delay. */
LoopbackNetwork::Config makeWireConfig(std::chrono::milliseconds latency,
	double loss = 0.0) {
	LoopbackNetwork::Config config;
	config.latency = latency;
	config.loss = loss;
	return config;
}

} // namespace

TEST_CASE("Session handshake connects both sides", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	Session server(serverTransport, makeSessionConfig());
	Session client(clientTransport, makeSessionConfig());
	RecordingEvents serverEvents;
	RecordingEvents clientEvents;
	server.setEvents(&serverEvents);
	client.setEvents(&clientEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	CHECK(client.state() == SessionState::Connecting);
	pump(network, server, client, now, 5ms, 40);

	CHECK(client.state() == SessionState::Connected);
	CHECK(server.state() == SessionState::Connected);
	CHECK(client.localPeer() != InvalidPeer);
	CHECK(server.localPeer() == 1);
	CHECK(server.peerCount() == 1);
	CHECK(client.peerCount() == 1);
	REQUIRE(client.peer(1).has_value());
	CHECK(client.peer(1)->state == SessionState::Connected);
	CHECK(serverEvents.connected.size() == 1);
	CHECK(clientEvents.connected.size() == 1);
}

TEST_CASE("Reliable ordered payloads arrive and are acknowledged", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	Session server(serverTransport, makeSessionConfig());
	Session client(clientTransport, makeSessionConfig());
	RecordingEvents serverEvents;
	RecordingEvents clientEvents;
	server.setEvents(&serverEvents);
	client.setEvents(&clientEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(client.state() == SessionState::Connected);

	const std::vector<std::byte> payload {
		std::byte { 0x10 }, std::byte { 0x20 }, std::byte { 0x30 }, std::byte { 0x40 }
	};
	SendOptions options;
	options.channel = 0;
	options.userTag = 42;
	REQUIRE(client.send(1, payload, options, now) == NetError::None);
	pump(network, server, client, now, 5ms, 20);

	REQUIRE(serverEvents.received.size() == 1);
	CHECK(serverEvents.received[0] == payload);
	CHECK(serverEvents.channels[0] == 0);
	CHECK(std::find(clientEvents.acked.begin(), clientEvents.acked.end(), 42)
		!= clientEvents.acked.end());
}

TEST_CASE("Reliable delivery survives a lossy link", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms, 0.35), 987654321ull);
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	Session server(serverTransport, makeSessionConfig());
	Session client(clientTransport, makeSessionConfig());
	RecordingEvents serverEvents;
	RecordingEvents clientEvents;
	server.setEvents(&serverEvents);
	client.setEvents(&clientEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 400);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(server.state() == SessionState::Connected);

	const std::vector<std::byte> payload {
		std::byte { 0xAA }, std::byte { 0xBB }, std::byte { 0xCC }, std::byte { 0xDD }
	};
	SendOptions options;
	options.userTag = 7;
	REQUIRE(client.send(1, payload, options, now) == NetError::None);
	pump(network, server, client, now, 5ms, 500);

	REQUIRE(serverEvents.received.size() == 1);
	CHECK(serverEvents.received[0] == payload);
	CHECK(std::find(clientEvents.acked.begin(), clientEvents.acked.end(), 7)
		!= clientEvents.acked.end());
}

TEST_CASE("Payloads larger than the MTU are fragmented and reassembled", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.mtu = 512;
	config.maxPayload = 16 * 1024;
	Session server(serverTransport, config);
	Session client(clientTransport, config);
	RecordingEvents serverEvents;
	RecordingEvents clientEvents;
	server.setEvents(&serverEvents);
	client.setEvents(&clientEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(client.state() == SessionState::Connected);

	const std::vector<std::byte> payload = UnitTests::makePattern(3000, 0x12345678u);
	SendOptions options;
	options.userTag = 99;
	REQUIRE(client.send(1, payload, options, now) == NetError::None);
	pump(network, server, client, now, 5ms, 100);

	REQUIRE(serverEvents.received.size() == 1);
	CHECK(serverEvents.received[0] == payload);
	CHECK(std::count(clientEvents.acked.begin(), clientEvents.acked.end(), 99) >= 1);
}

TEST_CASE("Session times out a silent peer", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.heartbeatInterval = 100ms;
	config.peerTimeout = 500ms;
	Session server(serverTransport, config);
	Session client(clientTransport, config);
	RecordingEvents serverEvents;
	server.setEvents(&serverEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(server.state() == SessionState::Connected);

	for (int index = 0; index < 200; ++index) {
		network.advanceTo(now);
		server.poll(now);
		server.flush(now);
		now += 10ms;
	}

	CHECK(server.peerCount() == 0);
	REQUIRE(serverEvents.disconnected.size() == 1);
	CHECK(serverEvents.disconnected[0].second == NetError::Timeout);
}


TEST_CASE("Disconnect removes the peer on both sides", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	Session server(serverTransport, makeSessionConfig());
	Session client(clientTransport, makeSessionConfig());
	RecordingEvents serverEvents;
	server.setEvents(&serverEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(server.state() == SessionState::Connected);

	REQUIRE(client.disconnect(1, now) == NetError::None);
	CHECK(client.peerCount() == 0);
	pump(network, server, client, now, 5ms, 20);

	CHECK(server.peerCount() == 0);
	REQUIRE(serverEvents.disconnected.size() == 1);
	CHECK(serverEvents.disconnected[0].second == NetError::None);
}

TEST_CASE("Unreliable channels deliver without acknowledgement", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	Session server(serverTransport, makeSessionConfig());
	Session client(clientTransport, makeSessionConfig());
	RecordingEvents serverEvents;
	RecordingEvents clientEvents;
	server.setEvents(&serverEvents);
	client.setEvents(&clientEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(client.state() == SessionState::Connected);

	const std::vector<std::byte> payload { std::byte { 0x55 }, std::byte { 0x66 } };
	SendOptions options;
	options.channel = 1;
	options.userTag = 123;
	REQUIRE(client.send(1, payload, options, now) == NetError::None);
	pump(network, server, client, now, 5ms, 20);

	REQUIRE(serverEvents.received.size() == 1);
	CHECK(serverEvents.received[0] == payload);
	CHECK(serverEvents.channels[0] == 1);
	CHECK(clientEvents.acked.empty());
}

TEST_CASE("Send validates channel, payload size and connection state", "[net][session]")
{
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.maxPayload = 16;
	Session server(serverTransport, config);
	Session client(clientTransport, config);

	TimePoint now {};
	SendOptions options;
	const std::vector<std::byte> payload(17, std::byte { 0x01 });
	CHECK(client.send(1, payload, options, now) == NetError::NotConnected);

	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(client.state() == SessionState::Connected);

	CHECK(client.send(1, payload, options, now) == NetError::MessageTooLarge);
	CHECK(client.send(999, payload, options, now) == NetError::NotConnected);
	options.channel = 31;
	CHECK(client.send(1, std::span<const std::byte>(payload).first(1), options, now)
		== NetError::Unsupported);
}

namespace {

/** @brief Test security seam that marks and XOR-obfuscates every datagram. */
struct XorSessionSecurity final : Elv::Net::SessionSecurity {
	bool allow = true;          ///< Result of `authenticate`.
	int authenticated = 0;      ///< Number of handshake authorization calls.
	int sealed = 0;             ///< Number of outgoing datagrams.
	int opened = 0;             ///< Number of incoming datagrams.
	int removed = 0;            ///< Number of peer-removal callbacks.

	bool authenticate(PeerId, const Endpoint&, TimePoint) override {
		++authenticated;
		return allow;
	}

	NetError seal(PeerId, const Endpoint&, std::span<const std::byte> plaintext,
		std::vector<std::byte>& output) override {
		++sealed;
		output.resize(plaintext.size() + 1);
		output[0] = std::byte { 0xA5 };
		for (std::size_t index = 0; index < plaintext.size(); ++index) {
			output[index + 1] = std::byte { static_cast<unsigned char>(
				std::to_integer<unsigned char>(plaintext[index]) ^ 0x5Au) };
		}
		return NetError::None;
	}

	NetError open(const Endpoint&, std::span<const std::byte> ciphertext,
		std::vector<std::byte>& plaintext) override {
		++opened;
		if (ciphertext.empty() || ciphertext[0] != std::byte { 0xA5 }) {
			return NetError::Unauthorized;
		}
		plaintext.resize(ciphertext.size() - 1);
		for (std::size_t index = 1; index < ciphertext.size(); ++index) {
			plaintext[index - 1] = std::byte { static_cast<unsigned char>(
				std::to_integer<unsigned char>(ciphertext[index]) ^ 0x5Au) };
		}
		return NetError::None;
	}

	void onPeerRemoved(PeerId, const Endpoint&) override { ++removed; }
};

} // namespace

TEST_CASE("Session security seam seals, opens and authenticates every datagram",
	"[net][session][security]")
{
	XorSessionSecurity security;
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.security = &security;
	Session server(serverTransport, config);
	Session client(clientTransport, config);
	RecordingEvents serverEvents;
	server.setEvents(&serverEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(server.state() == SessionState::Connected);
	CHECK(security.authenticated >= 2);
	CHECK(security.sealed > 0);
	CHECK(security.opened > 0);

	// A forged datagram that fails the seam's open step looks like silence.
	LoopbackTransport outsider(network);
	const std::array<std::byte, 4> garbage {
		std::byte { 0x11 }, std::byte { 0x22 }, std::byte { 0x33 }, std::byte { 0x44 }
	};
	REQUIRE(outsider.sendTo(*serverTransport.localEndpoint(), garbage) == NetError::None);
	pump(network, server, client, now, 5ms, 10);
	CHECK(server.state() == SessionState::Connected);

	const std::vector<std::byte> payload {
		std::byte { 0x10 }, std::byte { 0x20 }, std::byte { 0x30 }, std::byte { 0x40 }
	};
	SendOptions options;
	options.channel = 0;
	options.userTag = 77;
	REQUIRE(client.send(1, payload, options, now) == NetError::None);
	pump(network, server, client, now, 5ms, 20);
	REQUIRE(serverEvents.received.size() == 1);
	CHECK(serverEvents.received[0] == payload);
	CHECK(serverEvents.channels[0] == 0);

	client.disconnect(1, now);
	pump(network, server, client, now, 5ms, 10);
	CHECK(security.removed >= 1);
}

TEST_CASE("Session security can reject a handshake and release peer state",
	"[net][session][security]")
{
	XorSessionSecurity serverSecurity;
	serverSecurity.allow = false;
	XorSessionSecurity clientSecurity;
	LoopbackNetwork network(makeWireConfig(5ms));
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig serverConfig = makeSessionConfig();
	serverConfig.security = &serverSecurity;
	SessionConfig clientConfig = makeSessionConfig();
	clientConfig.security = &clientSecurity;
	Session server(serverTransport, serverConfig);
	Session client(clientTransport, clientConfig);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 40);
	CHECK(serverSecurity.authenticated == 1);
	CHECK(server.peerCount() == 0);
	CHECK(client.state() == SessionState::Disconnected);
}

TEST_CASE("ReliableOrdered preserves FIFO order across interleaved fragmented and unfragmented messages",
	"[net][session][fragment]")
{
	LoopbackNetwork::Config wire = makeWireConfig(5ms, 0.30);
	wire.jitter = 15ms;
	LoopbackNetwork network(wire, 0xCAFEBABEull);
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.mtu = 512;
	config.maxPayload = 16 * 1024;
	config.fragmentTimeout = 2000ms;
	Session server(serverTransport, config);
	Session client(clientTransport, config);
	RecordingEvents serverEvents;
	server.setEvents(&serverEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 200);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(server.state() == SessionState::Connected);

	const std::vector<std::byte> msgA = UnitTests::makePattern(3000, 0x11111111u);
	const std::vector<std::byte> msgB = UnitTests::makePattern(32, 0x22222222u);
	const std::vector<std::byte> msgC = UnitTests::makePattern(2500, 0x33333333u);

	SendOptions options;
	options.channel = 0; // ReliableOrdered
	options.userTag = 1;
	REQUIRE(client.send(1, msgA, options, now) == NetError::None);
	options.userTag = 2;
	REQUIRE(client.send(1, msgB, options, now) == NetError::None);
	options.userTag = 3;
	REQUIRE(client.send(1, msgC, options, now) == NetError::None);

	pump(network, server, client, now, 5ms, 600);

	REQUIRE(serverEvents.received.size() == 3);
	CHECK(serverEvents.received[0] == msgA);
	CHECK(serverEvents.received[1] == msgB);
	CHECK(serverEvents.received[2] == msgC);
}

TEST_CASE("ReliableOrdered preserves FIFO order across back-to-back fragmented messages under loss and jitter",
	"[net][session][fragment]")
{
	LoopbackNetwork::Config wire = makeWireConfig(5ms, 0.30);
	wire.jitter = 15ms;
	LoopbackNetwork network(wire, 0x51A7BEEFull);
	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);
	SessionConfig config = makeSessionConfig();
	config.mtu = 512;
	config.maxPayload = 16 * 1024;
	config.fragmentTimeout = 2000ms;
	Session server(serverTransport, config);
	Session client(clientTransport, config);
	RecordingEvents serverEvents;
	server.setEvents(&serverEvents);

	TimePoint now {};
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pump(network, server, client, now, 5ms, 200);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(server.state() == SessionState::Connected);

	const std::array<std::vector<std::byte>, 4> messages {
		UnitTests::makePattern(1800, 0xA0000001u),
		UnitTests::makePattern(2200, 0xA0000002u),
		UnitTests::makePattern(1500, 0xA0000003u),
		UnitTests::makePattern(2600, 0xA0000004u),
	};

	SendOptions options;
	options.channel = 0; // ReliableOrdered
	for (std::size_t i = 0; i < messages.size(); ++i) {
		options.userTag = i + 10;
		REQUIRE(client.send(1, messages[i], options, now) == NetError::None);
	}

	pump(network, server, client, now, 5ms, 800);

	REQUIRE(serverEvents.received.size() == messages.size());
	for (std::size_t i = 0; i < messages.size(); ++i) {
		CHECK(serverEvents.received[i] == messages[i]);
	}
}

