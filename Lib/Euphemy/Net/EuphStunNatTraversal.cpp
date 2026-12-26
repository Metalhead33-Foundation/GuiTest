#include "EuphStunNatTraversal.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <openssl/rand.h>
#include <algorithm>
#include <cstring>
#include <random>
#include <thread>

namespace Euph {
namespace Net {

namespace {

constexpr std::uint8_t StunFamilyIpv4 = 0x01u;
constexpr std::uint8_t StunFamilyIpv6 = 0x02u;
constexpr std::size_t StunIpv4AttrBytes = 8;  // reserved(1) + family(1) + port(2) + addr(4)
constexpr std::size_t StunIpv6AttrBytes = 20; // reserved(1) + family(1) + port(2) + addr(16)

std::array<std::byte, 4> magicCookieBytes() {
	std::array<std::byte, 4> bytes {};
	Euph::Io::StaticBufferWrapper device(bytes.data(), bytes.size());
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::StaticBufferWrapper> stream(device);
	stream << StunMagicCookie;
	return bytes;
}

std::uint16_t cookiePortMask() {
	const auto bytes = magicCookieBytes();
	Euph::Io::ConstBufferDevice device(std::span<const std::byte>(bytes.data(), 2));
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::ConstBufferDevice> stream(device);
	std::uint16_t mask = 0;
	stream >> mask;
	return mask;
}

void xorBytes(std::span<std::byte> target, std::span<const std::byte> mask) noexcept {
	const std::size_t count = std::min(target.size(), mask.size());
	for (std::size_t i = 0; i < count; ++i) {
		target[i] = static_cast<std::byte>(
			std::to_integer<unsigned char>(target[i]) ^ std::to_integer<unsigned char>(mask[i]));
	}
}

std::array<std::byte, 16> ipv6XorMask(const StunTransactionId& txId) {
	std::array<std::byte, 16> mask {};
	const auto cookie = magicCookieBytes();
	std::copy_n(cookie.data(), cookie.size(), mask.data());
	std::copy_n(txId.data(), txId.size(), mask.data() + cookie.size());
	return mask;
}

std::optional<Elv::Net::Endpoint> decodeAddressAttribute(std::span<const std::byte> value,
	const StunTransactionId& txId, bool xored) {
	if (value.size() < 4) return std::nullopt;
	Euph::Io::ConstBufferDevice device(value);
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::ConstBufferDevice> stream(device);
	std::uint8_t reserved = 0;
	std::uint8_t familyByte = 0;
	std::uint16_t port = 0;
	stream >> reserved >> familyByte >> port;
	if (xored) port = static_cast<std::uint16_t>(port ^ cookiePortMask());

	Elv::Net::Endpoint endpoint;
	if (familyByte == StunFamilyIpv4) {
		if (value.size() != StunIpv4AttrBytes) return std::nullopt;
		std::array<std::byte, 4> addr {};
		stream >> addr;
		if (xored) xorBytes(addr, magicCookieBytes());

		sockaddr_in sin {};
		sin.sin_family = AF_INET;
		sin.sin_port = htons(port);
		std::memcpy(&sin.sin_addr, addr.data(), addr.size());
		std::memcpy(endpoint.storage.data(), &sin, sizeof(sin));
		endpoint.size = static_cast<std::uint16_t>(sizeof(sin));
		endpoint.family = static_cast<std::uint16_t>(AF_INET);
		return endpoint;
	}
	if (familyByte == StunFamilyIpv6) {
		if (value.size() != StunIpv6AttrBytes) return std::nullopt;
		std::array<std::byte, 16> addr {};
		stream >> addr;
		if (xored) xorBytes(addr, ipv6XorMask(txId));

		sockaddr_in6 sin6 {};
		sin6.sin6_family = AF_INET6;
		sin6.sin6_port = htons(port);
		std::memcpy(&sin6.sin6_addr, addr.data(), addr.size());
		std::memcpy(endpoint.storage.data(), &sin6, sizeof(sin6));
		endpoint.size = static_cast<std::uint16_t>(sizeof(sin6));
		endpoint.family = static_cast<std::uint16_t>(AF_INET6);
		return endpoint;
	}
	return std::nullopt;
}

} // namespace

StunTransactionId generateStunTransactionId() {
	StunTransactionId txId {};
	if (RAND_bytes(reinterpret_cast<unsigned char*>(txId.data()),
			static_cast<int>(txId.size())) == 1) {
		return txId;
	}
	std::random_device rd;
	Elv::Util::Rng rng(rd());
	for (std::byte& byte : txId) {
		byte = static_cast<std::byte>(rng() & 0xFFu);
	}
	return txId;
}

std::vector<std::byte> encodeStunBindingRequest(const StunTransactionId& transactionId) {
	std::vector<std::byte> buffer(StunHeaderBytes);
	Euph::Io::StaticBufferWrapper device(buffer.data(), buffer.size());
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::StaticBufferWrapper> stream(device);
	const std::uint16_t type = static_cast<std::uint16_t>(StunMessageType::BindingRequest);
	const std::uint16_t length = 0;
	stream << type << length << StunMagicCookie << transactionId;
	return buffer;
}

std::optional<std::vector<std::byte>> encodeStunBindingResponse(
	const StunTransactionId& transactionId, const Elv::Net::Endpoint& mappedEndpoint,
	bool useXorMappedAddress) {
	if (!mappedEndpoint.isValid()) return std::nullopt;

	const std::uint16_t attrType = static_cast<std::uint16_t>(
		useXorMappedAddress ? StunAttributeType::XorMappedAddress : StunAttributeType::MappedAddress);
	const std::uint16_t msgType = static_cast<std::uint16_t>(StunMessageType::BindingSuccessResponse);
	const std::uint8_t zero = 0;

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::MemoryDevice> stream(device);

	if (mappedEndpoint.family == static_cast<std::uint16_t>(AF_INET)
		&& mappedEndpoint.size >= sizeof(sockaddr_in)) {
		sockaddr_in sin {};
		std::memcpy(&sin, mappedEndpoint.storage.data(), sizeof(sin));
		std::uint16_t port = ntohs(sin.sin_port);
		std::array<std::byte, 4> addr {};
		std::memcpy(addr.data(), &sin.sin_addr, addr.size());
		if (useXorMappedAddress) {
			port = static_cast<std::uint16_t>(port ^ cookiePortMask());
			xorBytes(addr, magicCookieBytes());
		}
		const std::uint16_t attrLen = static_cast<std::uint16_t>(StunIpv4AttrBytes);
		const std::uint16_t msgLen = static_cast<std::uint16_t>(4 + StunIpv4AttrBytes);
		stream << msgType << msgLen << StunMagicCookie << transactionId
			<< attrType << attrLen << zero << StunFamilyIpv4 << port << addr;
		const auto& bytes = device.getBuffer();
		return std::vector<std::byte>(bytes.begin(), bytes.end());
	}

	if (mappedEndpoint.family == static_cast<std::uint16_t>(AF_INET6)
		&& mappedEndpoint.size >= sizeof(sockaddr_in6)) {
		sockaddr_in6 sin6 {};
		std::memcpy(&sin6, mappedEndpoint.storage.data(), sizeof(sin6));
		std::uint16_t port = ntohs(sin6.sin6_port);
		std::array<std::byte, 16> addr {};
		std::memcpy(addr.data(), &sin6.sin6_addr, addr.size());
		if (useXorMappedAddress) {
			port = static_cast<std::uint16_t>(port ^ cookiePortMask());
			xorBytes(addr, ipv6XorMask(transactionId));
		}
		const std::uint16_t attrLen = static_cast<std::uint16_t>(StunIpv6AttrBytes);
		const std::uint16_t msgLen = static_cast<std::uint16_t>(4 + StunIpv6AttrBytes);
		stream << msgType << msgLen << StunMagicCookie << transactionId
			<< attrType << attrLen << zero << StunFamilyIpv6 << port << addr;
		const auto& bytes = device.getBuffer();
		return std::vector<std::byte>(bytes.begin(), bytes.end());
	}

	return std::nullopt;
}

std::optional<StunMessage> decodeStunMessage(std::span<const std::byte> datagram) {
	if (datagram.size() < StunHeaderBytes) return std::nullopt;
	Euph::Io::ConstBufferDevice headerDev(datagram.subspan(0, StunHeaderBytes));
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::ConstBufferDevice> headerStream(headerDev);

	StunMessage msg;
	std::uint16_t msgLen = 0;
	std::uint32_t cookie = 0;
	headerStream >> msg.type >> msgLen >> cookie >> msg.transactionId;

	// RFC 5389 §6: top two bits of message type must be zero, magic cookie must match,
	// and message length must be a multiple of 4 bytes fitting inside the datagram.
	if ((msg.type & 0xC000u) != 0) return std::nullopt;
	if (cookie != StunMagicCookie) return std::nullopt;
	if ((msgLen % 4u) != 0) return std::nullopt;
	if (StunHeaderBytes + msgLen > datagram.size()) return std::nullopt;

	const std::span<const std::byte> attrs = datagram.subspan(StunHeaderBytes, msgLen);
	std::size_t offset = 0;
	while (offset < attrs.size()) {
		if (attrs.size() - offset < 4) return std::nullopt;
		Euph::Io::ConstBufferDevice attrDev(attrs.subspan(offset, 4));
		Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::ConstBufferDevice> attrStream(attrDev);
		std::uint16_t attrType = 0;
		std::uint16_t attrLen = 0;
		attrStream >> attrType >> attrLen;
		offset += 4;

		const std::size_t paddedLen = (static_cast<std::size_t>(attrLen) + 3u) & ~std::size_t { 3 };
		if (attrs.size() - offset < paddedLen) return std::nullopt;
		const std::span<const std::byte> value = attrs.subspan(offset, attrLen);
		offset += paddedLen;

		if (attrType == static_cast<std::uint16_t>(StunAttributeType::XorMappedAddress)) {
			if (auto ep = decodeAddressAttribute(value, msg.transactionId, true)) {
				msg.xorMappedAddress = *ep;
			}
		} else if (attrType == static_cast<std::uint16_t>(StunAttributeType::MappedAddress)) {
			if (auto ep = decodeAddressAttribute(value, msg.transactionId, false)) {
				msg.mappedAddress = *ep;
			}
		}
	}

	return msg;
}

// ---------------------------------------------------------------------------
// StunNatTraversal
// ---------------------------------------------------------------------------

StunNatTraversal::StunNatTraversal(StunNatTraversalConfig config)
	: config_(config) {}

std::optional<Elv::Net::Endpoint> StunNatTraversal::discoverReflexive(
	Elv::Net::DatagramTransport& transport, const Elv::Net::Endpoint& server,
	Elv::Net::NetDuration timeout) {
	if (!transport.isOpen() || !server.isValid()) return std::nullopt;
	try {
		const StunTransactionId txId = generateStunTransactionId();
		const std::vector<std::byte> request = encodeStunBindingRequest(txId);
		const auto start = Elv::Net::NetClock::now();
		const auto deadline = start + (timeout.count() > 0 ? timeout : Elv::Net::NetDuration::zero());

		if (transport.sendTo(server, request) != Elv::Net::NetError::None) {
			return std::nullopt;
		}
		auto nextRetransmit = start + config_.retransmitInterval;
		std::size_t retransmits = 0;
		std::array<std::byte, 2048> buffer {};

		for (;;) {
			Elv::Net::NetError status = Elv::Net::NetError::None;
			const auto received = transport.receiveFrom(buffer, &status);
			if (received.has_value()) {
				const std::span<const std::byte> datagram(buffer.data(), received->size);
				const auto msg = decodeStunMessage(datagram);
				if (msg.has_value()
					&& msg->type == static_cast<std::uint16_t>(StunMessageType::BindingSuccessResponse)
					&& msg->transactionId == txId) {
					return msg->reflexiveEndpoint();
				}
				continue;
			}
			const auto now = Elv::Net::NetClock::now();
			if (now >= deadline) return std::nullopt;
			if (config_.retransmitInterval.count() > 0 && retransmits < config_.maxRetransmits
				&& now >= nextRetransmit) {
				(void)transport.sendTo(server, request);
				++retransmits;
				nextRetransmit = now + config_.retransmitInterval;
			}
			if (config_.pollSleep.count() > 0) {
				std::this_thread::sleep_for(std::min(config_.pollSleep, deadline - now));
			}
		}
	} catch (...) {
		return std::nullopt;
	}
}

std::optional<Elv::Net::Endpoint> StunNatTraversal::allocateRelay(
	Elv::Net::DatagramTransport&, const Elv::Net::Endpoint&, Elv::Net::NetDuration) {
	// STUN provides reflexive address discovery only; relay allocation belongs to TURN.
	return std::nullopt;
}

Elv::Net::NetError StunNatTraversal::probeCandidate(Elv::Net::DatagramTransport& transport,
	const Elv::Net::Endpoint& candidate) {
	if (!transport.isOpen()) return Elv::Net::NetError::Closed;
	if (!candidate.isValid()) return Elv::Net::NetError::InvalidEndpoint;
	try {
		const StunTransactionId txId = generateStunTransactionId();
		const std::vector<std::byte> request = encodeStunBindingRequest(txId);
		return transport.sendTo(candidate, request);
	} catch (...) {
		return Elv::Net::NetError::ProtocolError;
	}
}

} // namespace Net
} // namespace Euph
