/**
 * @file NetTelemetryCongestionTests.cpp
 * @brief Unit tests for AdaptiveCongestion and Session per-peer telemetry.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Net/ElvLoopbackTransport.hpp>
#include <Elvavena/Net/ElvNetCongestion.hpp>
#include <Elvavena/Net/ElvNetSession.hpp>
#include <chrono>
#include <cstddef>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Elv::Net::AdaptiveCongestion;
using Elv::Net::AdaptiveCongestionConfig;
using Elv::Net::Endpoint;
using Elv::Net::LoopbackNetwork;
using Elv::Net::LoopbackTransport;
using Elv::Net::NetError;
using Elv::Net::PeerId;
using Elv::Net::SendOptions;
using Elv::Net::Session;
using Elv::Net::SessionConfig;
using Elv::Net::SessionState;
using Elv::Net::TimePoint;

std::vector<std::byte> makePayload(std::size_t bytes, std::byte fill)
{
	return std::vector<std::byte>(bytes, fill);
}

void pumpPair(LoopbackNetwork& net, Session& client, Session& server,
			  TimePoint& now, int steps, std::chrono::milliseconds dt)
{
	for (int i = 0; i < steps; ++i) {
		net.advanceTo(now);
		client.poll(now);
		server.poll(now);
		client.flush(now);
		server.flush(now);
		now += dt;
	}
}

} // namespace

TEST_CASE("net: AdaptiveCongestion AIMD rate, RFC 6298 RTO and token pacing", "[net][congestion][telemetry]")
{
	AdaptiveCongestionConfig cfg;
	cfg.minBytesPerSecond = 8 * 1024;
	cfg.maxBytesPerSecond = 64 * 1024;
	cfg.initialBytesPerSecond = 16 * 1024;
	cfg.additiveIncreaseBytesPerSecond = 8 * 1024;
	cfg.multiplicativeDecrease = 0.5;
	cfg.rttThreshold = 100ms;
	cfg.minRto = 50ms;
	cfg.maxRto = 500ms;
	cfg.initialRto = 200ms;

	AdaptiveCongestion cc(cfg);
	const PeerId peer = 42;
	TimePoint now = TimePoint {} + 1s;

	// Initial state for unseen peer.
	REQUIRE(cc.currentRate(peer) == cfg.initialBytesPerSecond);
	REQUIRE(cc.retransmissionTimeout(peer) == cfg.initialRto);
	REQUIRE(cc.smoothedRtt(peer) == 0ms);
	REQUIRE(cc.rttVariance(peer) == 0ms);

	// Low-RTT ack seeds RFC 6298 estimator (srtt = 40ms, rttvar = 20ms -> rto = 120ms)
	// and ramps rate additively up to maxBytesPerSecond.
	cc.onAcked(peer, 512, 40ms);
	REQUIRE(cc.smoothedRtt(peer) == 40ms);
	REQUIRE(cc.rttVariance(peer) == 20ms);
	REQUIRE(cc.retransmissionTimeout(peer) == 120ms);
	REQUIRE(cc.currentRate(peer) == 24 * 1024);

	for (int i = 0; i < 10; ++i) {
		cc.onAcked(peer, 512, 40ms);
	}
	REQUIRE(cc.currentRate(peer) == cfg.maxBytesPerSecond);

	// Packet loss halves rate (floored at min) and backs off RTO by 1.5x (clamped at max).
	const auto rtoBeforeLoss = cc.retransmissionTimeout(peer);
	cc.onLost(peer, 512);
	REQUIRE(cc.currentRate(peer) == 32 * 1024);
	REQUIRE(cc.retransmissionTimeout(peer) > rtoBeforeLoss);

	for (int i = 0; i < 10; ++i) {
		cc.onLost(peer, 512);
	}
	REQUIRE(cc.currentRate(peer) == cfg.minBytesPerSecond);
	REQUIRE(cc.retransmissionTimeout(peer) == cfg.maxRto);

	// Severe RTT inflation (> 2 * rttThreshold) gently backs off rate.
	cc.reset();
	REQUIRE(cc.currentRate(peer) == cfg.initialBytesPerSecond);
	cc.onAcked(peer, 512, 250ms);
	REQUIRE(cc.currentRate(peer) < cfg.initialBytesPerSecond);

	// Token bucket pacing + refill.
	cc.reset();
	const std::size_t burst = 16 * 1024 / 4; // 4096 bytes
	REQUIRE(cc.canSend(peer, 1200, now));
	cc.onSent(peer, burst, now);
	REQUIRE_FALSE(cc.canSend(peer, 1200, now));
	now += 100ms; // refills 1638 bytes at 16 KiB/s
	REQUIRE(cc.canSend(peer, 1200, now));
}

TEST_CASE("net: Session peerTelemetry tracks RTT, Ping/Pong, channels, retransmits and loss", "[net][congestion][telemetry]")
{
	LoopbackNetwork::Config netCfg;
	netCfg.latency = 25ms;
	netCfg.jitter = 5ms;
	netCfg.loss = 0.0;
	LoopbackNetwork network(netCfg, 12345);

	LoopbackTransport serverTransport(network);
	LoopbackTransport clientTransport(network);

	SessionConfig serverCfg;
	serverCfg.heartbeatInterval = 150ms;
	serverCfg.peerTimeout = 4s;
	serverCfg.retransmissionTimeout = 100ms;
	serverCfg.maxRetransmits = 3;
	serverCfg.handshakeSeed = 11111;
	Session server(serverTransport, serverCfg);

	SessionConfig clientCfg = serverCfg;
	clientCfg.handshakeSeed = 22222;
	Session client(clientTransport, clientCfg);

	TimePoint now = network.now();
	REQUIRE_FALSE(client.peerTelemetry(999).has_value());
	REQUIRE(client.connect(*serverTransport.localEndpoint(), now) == NetError::None);
	pumpPair(network, client, server, now, 12, 10ms);
	REQUIRE(client.state() == SessionState::Connected);
	REQUIRE(server.state() == SessionState::Connected);

	// Send reliable data on channel 0 and unreliable data on channel 1.
	const auto payload0 = makePayload(64, std::byte { 0x5A });
	const auto payload1 = makePayload(32, std::byte { 0xA5 });
	SendOptions ch0;
	ch0.channel = 0;
	ch0.userTag = 1;
	SendOptions ch1;
	ch1.channel = 1;
	for (int i = 0; i < 4; ++i) {
		REQUIRE(client.send(1, payload0, ch0, now) == NetError::None);
		REQUIRE(client.send(1, payload1, ch1, now) == NetError::None);
		pumpPair(network, client, server, now, 10, 10ms);
	}

	auto clientTel = client.peerTelemetry(1);
	REQUIRE(clientTel.has_value());
	REQUIRE(clientTel->packetsSent > 0);
	REQUIRE(clientTel->packetsReceived > 0);
	REQUIRE(clientTel->bytesSent > 0);
	REQUIRE(clientTel->bytesReceived > 0);
	REQUIRE(clientTel->packetsAcked >= 4);
	REQUIRE(clientTel->smoothedRtt > 0ms);
	REQUIRE(clientTel->channels[0].packetsSent >= 4);
	REQUIRE(clientTel->channels[1].packetsSent >= 4);
	REQUIRE(clientTel->channels[0].bytesSent > clientTel->channels[1].bytesSent);
	REQUIRE(clientTel->packetLossRate == 0.0);

	// Reset clears counters and lets idle Ping/Pong re-seed RTT.
	client.resetTelemetry();
	clientTel = client.peerTelemetry(1);
	REQUIRE(clientTel.has_value());
	REQUIRE(clientTel->packetsSent == 0);
	REQUIRE(clientTel->smoothedRtt == 0ms);

	pumpPair(network, client, server, now, 30, 15ms);
	clientTel = client.peerTelemetry(1);
	REQUIRE(clientTel.has_value());
	REQUIRE(clientTel->smoothedRtt > 0ms);

	// Stop pumping the server so reliable sends retransmit and exhaust maxRetransmits.
	REQUIRE(client.send(1, payload0, ch0, now) == NetError::None);
	for (int i = 0; i < 80; ++i) {
		network.advanceTo(now);
		client.poll(now);
		client.flush(now);
		now += 15ms;
	}

	clientTel = client.peerTelemetry(1);
	REQUIRE(clientTel.has_value());
	REQUIRE(clientTel->packetsRetransmitted > 0);
	REQUIRE(clientTel->packetsLost > 0);
	REQUIRE(clientTel->channels[0].packetsRetransmitted > 0);
	REQUIRE(clientTel->channels[0].packetsLost > 0);
	REQUIRE(clientTel->packetLossRate > 0.0);
}
