/**
 * @file EuphBatch6Tests.cpp
 * @brief Batch 6 tests for Euphemy OpenSSL AEAD security, STUN NAT traversal, TLS and HTTP codecs.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Net/ElvLoopbackTransport.hpp>
#include <Elvavena/Net/ElvNetSession.hpp>
#include <Euphemy/Net/EuphNetSecurity.hpp>
#include <Euphemy/Net/EuphStunNatTraversal.hpp>
#include <Euphemy/Net/EuphUdpTransport.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace Elv::Net;
using namespace Euph::Net;

std::vector<std::byte> toBytes(std::string_view text) {
	std::vector<std::byte> out(text.size());
	for (std::size_t i = 0; i < text.size(); ++i) {
		out[i] = static_cast<std::byte>(static_cast<unsigned char>(text[i]));
	}
	return out;
}

std::string toString(std::span<const std::byte> bytes) {
	return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

/** @brief Simple SessionEvents recorder for security integration tests. */
struct SecurityEventSink final : public SessionEvents {
	std::vector<PeerId> connected;
	std::vector<PeerId> disconnected;
	std::vector<std::string> payloads;

	void onPeerConnected(PeerId peer, const Endpoint&) override {
		connected.push_back(peer);
	}
	void onPeerDisconnected(PeerId peer, NetError) override {
		disconnected.push_back(peer);
	}
	void onPacketReceived(PeerId, ChannelId, std::span<const std::byte> payload) override {
		payloads.push_back(toString(payload));
	}
};

void pumpSessions(LoopbackNetwork& network, Session& a, Session& b,
	TimePoint& now, std::chrono::milliseconds step, int count) {
	for (int i = 0; i < count; ++i) {
		network.advanceTo(now);
		a.poll(now);
		b.poll(now);
		a.flush(now);
		b.flush(now);
		now += step;
	}
}

} // namespace

TEST_CASE("ReplayWindow tracks sliding 64-packet window and rejects replays", "[net][security][euphemy]") {
	ReplayWindow window;
	REQUIRE_FALSE(window.initialized());
	REQUIRE(window.check(1));
	REQUIRE(window.accept(10));
	REQUIRE(window.initialized());
	REQUIRE(window.highest() == 10);

	// Duplicate rejected.
	REQUIRE_FALSE(window.check(10));
	REQUIRE_FALSE(window.accept(10));

	// Out-of-order within window accepted once.
	REQUIRE(window.check(5));
	REQUIRE(window.accept(5));
	REQUIRE_FALSE(window.accept(5));
	REQUIRE(window.accept(1));
	REQUIRE_FALSE(window.accept(1));

	// Jump forward past the trailing edge.
	REQUIRE(window.accept(100));
	REQUIRE(window.highest() == 100);
	REQUIRE_FALSE(window.check(36)); // 100 - 36 == 64 (outside 64-wide window)
	REQUIRE_FALSE(window.accept(36));
	REQUIRE(window.check(37));       // 100 - 37 == 63 (oldest slot inside window)
	REQUIRE(window.accept(37));
	REQUIRE_FALSE(window.accept(37));

	// Huge jump clears older bits cleanly.
	REQUIRE(window.accept(1000));
	REQUIRE_FALSE(window.accept(900));
	REQUIRE_FALSE(window.accept(1000));
	REQUIRE(window.accept(999));

	window.reset();
	REQUIRE_FALSE(window.initialized());
	REQUIRE(window.accept(1));
}

TEST_CASE("X25519 key agreement and HKDF-SHA256 derive mirrored directional keys", "[net][security][euphemy]") {
	const auto alice = generateX25519KeyPair();
	const auto bob = generateX25519KeyPair();
	REQUIRE(alice.has_value());
	REQUIRE(bob.has_value());

	const auto aliceSecret = computeX25519SharedSecret(alice->privateKey, bob->publicKey);
	const auto bobSecret = computeX25519SharedSecret(bob->privateKey, alice->publicKey);
	REQUIRE(aliceSecret.has_value());
	REQUIRE(bobSecret.has_value());
	REQUIRE(*aliceSecret == *bobSecret);

	const auto salt = toBytes("mhlib-unit-test-salt");
	const auto aliceKeys = AeadDirectionalKeys::derivePair(*aliceSecret, salt, true,
		AeadCipher::ChaCha20Poly1305, 7);
	const auto bobKeys = AeadDirectionalKeys::derivePair(*bobSecret, salt, false,
		AeadCipher::ChaCha20Poly1305, 7);
	REQUIRE(aliceKeys.has_value());
	REQUIRE(bobKeys.has_value());

	REQUIRE(aliceKeys->sendKey.key == bobKeys->receiveKey.key);
	REQUIRE(aliceKeys->sendKey.nonceSalt == bobKeys->receiveKey.nonceSalt);
	REQUIRE(aliceKeys->receiveKey.key == bobKeys->sendKey.key);
	REQUIRE(aliceKeys->receiveKey.nonceSalt == bobKeys->sendKey.nonceSalt);
	REQUIRE(aliceKeys->sendKey.key != aliceKeys->receiveKey.key);
}

TEST_CASE("AEAD datagram sealing supports ChaCha20-Poly1305 and AES-256-GCM", "[net][security][euphemy]") {
	const auto secret = toBytes("0123456789abcdef0123456789abcdef");
	const auto salt = toBytes("test-salt");
	const auto aad = toBytes("channel-aad");

	for (const AeadCipher cipher : { AeadCipher::ChaCha20Poly1305, AeadCipher::Aes256Gcm }) {
		const auto keys = AeadDirectionalKeys::derivePair(secret, salt, true, cipher, 42);
		const auto peerKeys = AeadDirectionalKeys::derivePair(secret, salt, false, cipher, 42);
		REQUIRE(keys.has_value());
		REQUIRE(peerKeys.has_value());

		const auto plain = toBytes("hello encrypted world");
		std::vector<std::byte> sealed;
		REQUIRE(sealAeadDatagram(keys->sendKey, 123, plain, sealed, aad));
		REQUIRE(sealed.size() == plain.size() + AeadOverheadBytes);

		std::vector<std::byte> opened;
		std::uint64_t seq = 0;
		REQUIRE(openAeadDatagram(peerKeys->receiveKey, sealed, opened, seq, aad));
		REQUIRE(seq == 123);
		REQUIRE(toString(opened) == "hello encrypted world");

		// Empty payload round-trip.
		std::vector<std::byte> emptySealed;
		REQUIRE(sealAeadDatagram(keys->sendKey, 124, {}, emptySealed, aad));
		REQUIRE(emptySealed.size() == AeadOverheadBytes);
		REQUIRE(openAeadDatagram(peerKeys->receiveKey, emptySealed, opened, seq, aad));
		REQUIRE(seq == 124);
		REQUIRE(opened.empty());

		// Tampered header byte fails.
		std::vector<std::byte> tampered = sealed;
		tampered[5] = static_cast<std::byte>(std::to_integer<unsigned char>(tampered[5]) ^ 0x01u);
		REQUIRE_FALSE(openAeadDatagram(peerKeys->receiveKey, tampered, opened, seq, aad));

		// Tampered ciphertext byte fails.
		tampered = sealed;
		tampered[AeadHeaderBytes] = static_cast<std::byte>(
			std::to_integer<unsigned char>(tampered[AeadHeaderBytes]) ^ 0x80u);
		REQUIRE_FALSE(openAeadDatagram(peerKeys->receiveKey, tampered, opened, seq, aad));

		// Tampered tag byte fails.
		tampered = sealed;
		tampered.back() = static_cast<std::byte>(std::to_integer<unsigned char>(tampered.back()) ^ 0xFFu);
		REQUIRE_FALSE(openAeadDatagram(peerKeys->receiveKey, tampered, opened, seq, aad));

		// Wrong AAD fails.
		REQUIRE_FALSE(openAeadDatagram(peerKeys->receiveKey, sealed, opened, seq, toBytes("wrong-aad")));

		// Wrong keyId fails.
		AeadKeyMaterial wrongId = peerKeys->receiveKey;
		wrongId.keyId = 43;
		REQUIRE_FALSE(openAeadDatagram(wrongId, sealed, opened, seq, aad));
	}
}

TEST_CASE("AeadSessionSecurity protects Elv::Net::Session loopback traffic", "[net][security][euphemy]") {
	const auto secret = toBytes("session-shared-secret-32-bytes!!");
	const auto salt = toBytes("loopback-session");
	const auto clientKeys = AeadDirectionalKeys::derivePair(secret, salt, true,
		AeadCipher::ChaCha20Poly1305, 1);
	const auto serverKeys = AeadDirectionalKeys::derivePair(secret, salt, false,
		AeadCipher::ChaCha20Poly1305, 1);
	REQUIRE(clientKeys.has_value());
	REQUIRE(serverKeys.has_value());

	LoopbackNetwork network;
	LoopbackTransport clientTransport(network);
	LoopbackTransport serverTransport(network);
	const Endpoint serverEndpoint = *serverTransport.localEndpoint();
	const Endpoint clientEndpoint = *clientTransport.localEndpoint();

	AeadSessionSecurityConfig serverCfg;
	serverCfg.defaultKeys = *serverKeys;
	AeadSessionSecurity serverSecurity(serverCfg);

	AeadSessionSecurityConfig clientCfg;
	clientCfg.defaultKeys = *clientKeys;
	AeadSessionSecurity clientSecurity(clientCfg);

	SecurityEventSink serverEvents;
	SecurityEventSink clientEvents;

	SessionConfig sc;
	sc.mtu = 1200;
	sc.security = &serverSecurity;
	sc.events = &serverEvents;
	Session server(serverTransport, sc);

	SessionConfig cc;
	cc.mtu = 1200;
	cc.security = &clientSecurity;
	cc.events = &clientEvents;
	Session client(clientTransport, cc);

	TimePoint now {};
	REQUIRE(client.connect(serverEndpoint, now) == NetError::None);
	pumpSessions(network, server, client, now, std::chrono::milliseconds(5), 20);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(serverEvents.connected.size() == 1);

	const auto msg = toBytes("secret-reliable-payload");
	SendOptions opts;
	opts.channel = 0;
	opts.flushImmediately = true;
	REQUIRE(client.send(1, msg, opts, now) == NetError::None);
	pumpSessions(network, server, client, now, std::chrono::milliseconds(5), 10);
	REQUIRE(serverEvents.payloads.size() == 1);
	REQUIRE(serverEvents.payloads[0] == "secret-reliable-payload");

	// Forged packet injected directly into the wire must be rejected without poisoning replay window.
	std::vector<std::byte> forged = toBytes("forged-junk-packet-that-is-longer-than-header-and-tag");
	REQUIRE(clientTransport.sendTo(serverEndpoint, forged) == NetError::None);
	pumpSessions(network, server, client, now, std::chrono::milliseconds(5), 6);
	REQUIRE(serverEvents.payloads.size() == 1);

	// Subsequent genuine message still succeeds.
	const auto msg2 = toBytes("after-forgery");
	REQUIRE(client.send(1, msg2, opts, now) == NetError::None);
	pumpSessions(network, server, client, now, std::chrono::milliseconds(5), 10);
	REQUIRE(serverEvents.payloads.size() == 2);
	REQUIRE(serverEvents.payloads[1] == "after-forgery");

	// Replay check directly on AeadSessionSecurity.
	std::vector<std::byte> sealed;
	std::vector<std::byte> opened;
	REQUIRE(clientSecurity.seal(1, serverEndpoint, toBytes("replay-me"), sealed) == NetError::None);
	REQUIRE(serverSecurity.open(clientEndpoint, sealed, opened) == NetError::None);
	REQUIRE(serverSecurity.open(clientEndpoint, sealed, opened) == NetError::ProtocolError);

	// Authorizer hook rejects unauthorized peers.
	AeadSessionSecurityConfig authCfg;
	authCfg.authorizer = [](PeerId, const Endpoint&, TimePoint) { return false; };
	AeadSessionSecurity rejectingSecurity(authCfg);
	REQUIRE_FALSE(rejectingSecurity.authenticate(1, serverEndpoint, now));
}

TEST_CASE("makeAeadUdpSecurityPolicy secures UdpTransport over localhost", "[net][security][euphemy]") {
	const auto secret = toBytes("udp-transport-aead-key-material!");
	const auto salt = toBytes("udp-salt");
	const auto clientKeys = AeadDirectionalKeys::derivePair(secret, salt, true,
		AeadCipher::Aes256Gcm, 9);
	const auto serverKeys = AeadDirectionalKeys::derivePair(secret, salt, false,
		AeadCipher::Aes256Gcm, 9);
	REQUIRE(clientKeys.has_value());
	REQUIRE(serverKeys.has_value());

	UdpTransport server;
	UdpTransport client;
	UdpTransport attacker;
	REQUIRE(server.bind("127.0.0.1", "0") == NetError::None);
	REQUIRE(client.bind("127.0.0.1", "0") == NetError::None);
	REQUIRE(attacker.bind("127.0.0.1", "0") == NetError::None);

	server.setSecurityPolicy(makeAeadUdpSecurityPolicy(*serverKeys));
	client.setSecurityPolicy(makeAeadUdpSecurityPolicy(*clientKeys));

	const auto serverEp = server.localEndpoint();
	const auto clientEp = client.localEndpoint();
	REQUIRE(serverEp.has_value());
	REQUIRE(clientEp.has_value());

	// Unencrypted packet from attacker is silently dropped.
	const auto junk = toBytes("plaintext-injection-attempt-padding-bytes-0123456789");
	REQUIRE(attacker.sendTo(*serverEp, junk) == NetError::None);
	std::array<std::byte, 2048> buffer {};
	std::optional<DatagramTransport::ReceivedDatagram> received;
	NetError status = NetError::None;
	received = server.receiveFrom(buffer, &status);
	REQUIRE_FALSE(received.has_value());

	// Encrypted packet from client arrives intact.
	const auto payload = toBytes("authenticated-udp-ping");
	REQUIRE(client.sendTo(*serverEp, payload) == NetError::None);
	for (int i = 0; i < 20 && !received.has_value(); ++i) {
		received = server.receiveFrom(buffer, &status);
	}
	REQUIRE(received.has_value());
	REQUIRE(toString(std::span<const std::byte>(buffer.data(), received->size))
		== "authenticated-udp-ping");

	// Server encrypted reply arrives intact at client.
	const auto reply = toBytes("authenticated-udp-pong");
	REQUIRE(server.sendTo(*clientEp, reply) == NetError::None);
	received.reset();
	for (int i = 0; i < 20 && !received.has_value(); ++i) {
		received = client.receiveFrom(buffer, &status);
	}
	REQUIRE(received.has_value());
	REQUIRE(toString(std::span<const std::byte>(buffer.data(), received->size))
		== "authenticated-udp-pong");
}

// ---------------------------------------------------------------------------
// Feature 6.2 — RFC 5389 STUN NatTraversal tests
// ---------------------------------------------------------------------------

TEST_CASE("RFC 5389 STUN wire codec round-trips IPv4 and IPv6 mapped addresses", "[net][stun][euphemy]") {
	const StunTransactionId txId = generateStunTransactionId();
	const auto reqBytes = encodeStunBindingRequest(txId);
	REQUIRE(reqBytes.size() == StunHeaderBytes);
	const auto decodedReq = decodeStunMessage(reqBytes);
	REQUIRE(decodedReq.has_value());
	REQUIRE(decodedReq->type == static_cast<std::uint16_t>(StunMessageType::BindingRequest));
	REQUIRE(decodedReq->transactionId == txId);
	REQUIRE_FALSE(decodedReq->reflexiveEndpoint().has_value());

	const auto ipv4 = Euph::Io::Socket::resolveEndpoint(Euph::Io::AddressFamily::IPV4,
		Euph::Io::SocketType::UDP, "198.51.100.42", "54321", false);
	REQUIRE(ipv4.has_value());

	for (const bool xored : { true, false }) {
		const auto resp = encodeStunBindingResponse(txId, *ipv4, xored);
		REQUIRE(resp.has_value());
		const auto decoded = decodeStunMessage(*resp);
		REQUIRE(decoded.has_value());
		REQUIRE(decoded->transactionId == txId);
		REQUIRE(decoded->xorMappedAddress.has_value() == xored);
		REQUIRE(decoded->mappedAddress.has_value() == !xored);
		REQUIRE(decoded->reflexiveEndpoint().has_value());
		REQUIRE(*decoded->reflexiveEndpoint() == *ipv4);
	}

	// Verify IPv6 XOR-MAPPED-ADDRESS and MAPPED-ADDRESS round-trip.
	const auto ipv6 = Euph::Io::Socket::resolveEndpoint(Euph::Io::AddressFamily::IPV6,
		Euph::Io::SocketType::UDP, "2001:db8::1234", "40001", false);
	if (ipv6.has_value()) {
		for (const bool xored : { true, false }) {
			const auto resp = encodeStunBindingResponse(txId, *ipv6, xored);
			REQUIRE(resp.has_value());
			const auto decoded = decodeStunMessage(*resp);
			REQUIRE(decoded.has_value());
			REQUIRE(decoded->reflexiveEndpoint().has_value());
			REQUIRE(*decoded->reflexiveEndpoint() == *ipv6);
		}
	}

	// Unknown padded attribute before XOR-MAPPED-ADDRESS is skipped cleanly.
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::MemoryDevice> stream(dev);
	const std::uint16_t type = static_cast<std::uint16_t>(StunMessageType::BindingSuccessResponse);
	const std::uint16_t length = 12; // unknown attr: header(4) + 5 bytes + 3 padding
	const std::uint16_t unknownType = 0x8022u; // SOFTWARE
	const std::uint16_t unknownLen = 5;
	const std::array<std::byte, 8> paddedValue {
		std::byte { 'm' }, std::byte { 'h' }, std::byte { 'l' }, std::byte { 'i' },
		std::byte { 'b' }, std::byte { 0 }, std::byte { 0 }, std::byte { 0 }
	};
	stream << type << length << StunMagicCookie << txId << unknownType << unknownLen << paddedValue;
	const auto& custom = dev.getBuffer();
	REQUIRE(decodeStunMessage(custom).has_value());
}

TEST_CASE("RFC 5389 STUN decoder rejects malformed messages", "[net][stun][euphemy]") {
	const StunTransactionId txId {};
	const auto valid = encodeStunBindingRequest(txId);
	REQUIRE(decodeStunMessage(valid).has_value());

	// Too short.
	REQUIRE_FALSE(decodeStunMessage(std::span<const std::byte>(valid.data(), 19)).has_value());

	// Bad magic cookie.
	auto badCookie = valid;
	badCookie[4] = static_cast<std::byte>(std::to_integer<unsigned char>(badCookie[4]) ^ 0xFFu);
	REQUIRE_FALSE(decodeStunMessage(badCookie).has_value());

	// Top two bits of message type non-zero.
	auto badType = valid;
	badType[0] = std::byte { 0x40 };
	REQUIRE_FALSE(decodeStunMessage(badType).has_value());

	// Length not multiple of 4.
	auto unalignedLen = valid;
	unalignedLen[3] = std::byte { 2 };
	REQUIRE_FALSE(decodeStunMessage(unalignedLen).has_value());

	// Length exceeds datagram size.
	auto truncated = valid;
	truncated[3] = std::byte { 16 };
	REQUIRE_FALSE(decodeStunMessage(truncated).has_value());
}

TEST_CASE("StunNatTraversal discovers reflexive endpoint and probes peer candidates over loopback", "[net][stun][euphemy]") {
	UdpTransport mockServer;
	UdpTransport client;
	UdpTransport peer;
	REQUIRE(mockServer.bind("127.0.0.1", "0") == NetError::None);
	REQUIRE(client.bind("127.0.0.1", "0") == NetError::None);
	REQUIRE(peer.bind("127.0.0.1", "0") == NetError::None);

	const auto serverEp = *mockServer.localEndpoint();
	const auto clientEp = *client.localEndpoint();
	const auto peerEp = *peer.localEndpoint();

	std::atomic<bool> stopServer { false };
	std::thread serverThread([&]() {
		std::array<std::byte, 2048> buf {};
		while (!stopServer.load(std::memory_order_acquire)) {
			NetError status = NetError::None;
			const auto rx = mockServer.receiveFrom(buf, &status);
			if (!rx.has_value()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}
			const auto req = decodeStunMessage(std::span<const std::byte>(buf.data(), rx->size));
			if (req.has_value()
				&& req->type == static_cast<std::uint16_t>(StunMessageType::BindingRequest)) {
				const auto resp = encodeStunBindingResponse(req->transactionId, rx->source, true);
				if (resp.has_value()) (void)mockServer.sendTo(rx->source, *resp);
			}
		}
	});

	StunNatTraversalConfig cfg;
	cfg.retransmitInterval = std::chrono::milliseconds(25);
	cfg.pollSleep = std::chrono::milliseconds(1);
	cfg.maxRetransmits = 4;
	StunNatTraversal stun(cfg);

	const auto discovered = stun.discoverReflexive(client, serverEp, std::chrono::milliseconds(500));
	stopServer.store(true, std::memory_order_release);
	serverThread.join();

	REQUIRE(discovered.has_value());
	REQUIRE(*discovered == clientEp);
	REQUIRE_FALSE(stun.allocateRelay(client, serverEp, std::chrono::milliseconds(50)).has_value());

	// Hole-punching probe delivers a valid STUN Binding Request to the peer.
	REQUIRE(stun.probeCandidate(client, peerEp) == NetError::None);
	std::array<std::byte, 2048> peerBuf {};
	std::optional<DatagramTransport::ReceivedDatagram> peerRx;
	for (int i = 0; i < 40 && !peerRx.has_value(); ++i) {
		NetError status = NetError::None;
		peerRx = peer.receiveFrom(peerBuf, &status);
		if (!peerRx.has_value()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	REQUIRE(peerRx.has_value());
	const auto probeMsg = decodeStunMessage(std::span<const std::byte>(peerBuf.data(), peerRx->size));
	REQUIRE(probeMsg.has_value());
	REQUIRE(probeMsg->type == static_cast<std::uint16_t>(StunMessageType::BindingRequest));
}
