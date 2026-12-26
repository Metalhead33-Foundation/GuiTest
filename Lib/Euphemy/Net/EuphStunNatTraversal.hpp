#ifndef EUPHSTUNNATTRAVERSAL_HPP
#define EUPHSTUNNATTRAVERSAL_HPP
/**
 * @file EuphStunNatTraversal.hpp
 * @brief RFC 5389 STUN wire codec, reflexive-endpoint discovery, and UDP hole-punching prober.
 *
 * Implements @ref Elv::Net::NatTraversal using standard RFC 5389 Binding Request / Response
 * messages encoded through `Elv::Io::DataStream<Elv::Util::Endian::Big>`. STUN does not
 * allocate relays, so @ref Euph::Net::StunNatTraversal::allocateRelay returns `std::nullopt`.
 *
 * @section euph_stun_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | NAT traversal seam | `Elv::Net::NatTraversal` | A separate discovery interface |
 * | Datagram I/O | `Elv::Net::DatagramTransport` | A private socket wrapper |
 * | Endpoint representation | `Elv::Net::Endpoint` | A custom IP/port struct |
 * | Big-endian wire codec | `Elv::Io::DataStream<Elv::Util::Endian::Big>` | Hand-rolled byte shifts |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Net/ElvDatagramTransport.hpp>
#include <Elvavena/Net/ElvNetNatTraversal.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Euph {
namespace Net {

/// @brief RFC 5389 fixed magic cookie value.
inline constexpr std::uint32_t StunMagicCookie = 0x2112A442u;
/// @brief Fixed RFC 5389 STUN message header size in bytes.
inline constexpr std::size_t StunHeaderBytes = 20;
/// @brief Length of a STUN transaction ID in bytes.
inline constexpr std::size_t StunTransactionIdBytes = 12;

/// @brief 96-bit RFC 5389 transaction identifier.
using StunTransactionId = std::array<std::byte, StunTransactionIdBytes>;

/// @brief RFC 5389 STUN message types used by Binding discovery.
enum class StunMessageType : std::uint16_t {
	BindingRequest = 0x0001u,         ///< Binding Request.
	BindingSuccessResponse = 0x0101u, ///< Binding Success Response.
	BindingErrorResponse = 0x0111u,   ///< Binding Error Response.
};

/// @brief RFC 5389 STUN attribute types decoded by this codec.
enum class StunAttributeType : std::uint16_t {
	MappedAddress = 0x0001u,    ///< Unmasked `MAPPED-ADDRESS` attribute (§15.1).
	XorMappedAddress = 0x0020u, ///< Masked `XOR-MAPPED-ADDRESS` attribute (§15.2).
};

/**
 * @struct StunMessage
 * @brief Decoded RFC 5389 STUN message containing any discovered reflexive addresses.
 */
struct StunMessage {
	std::uint16_t type = 0;                       ///< Raw 16-bit STUN message type.
	StunTransactionId transactionId {};           ///< 12-byte transaction identifier.
	std::optional<Elv::Net::Endpoint> xorMappedAddress; ///< Decoded `XOR-MAPPED-ADDRESS`, if present.
	std::optional<Elv::Net::Endpoint> mappedAddress;    ///< Decoded `MAPPED-ADDRESS`, if present.

	/**
	 * @brief Returns the preferred reflexive endpoint (`XOR-MAPPED-ADDRESS` over `MAPPED-ADDRESS`).
	 * @return Discovered endpoint, or `std::nullopt` when neither attribute was present.
	 */
	[[nodiscard]] std::optional<Elv::Net::Endpoint> reflexiveEndpoint() const noexcept {
		return xorMappedAddress.has_value() ? xorMappedAddress : mappedAddress;
	}
};

/**
 * @brief Generates a random 12-byte RFC 5389 transaction ID.
 * @return Cryptographically random transaction ID (falls back to `Elv::Util::Rng` on OpenSSL error).
 */
[[nodiscard]] MH_EUPH_API StunTransactionId generateStunTransactionId();

/**
 * @brief Encodes a 20-byte RFC 5389 STUN Binding Request.
 * @param transactionId Transaction identifier echoed by the server.
 * @return Encoded wire datagram bytes.
 */
[[nodiscard]] MH_EUPH_API std::vector<std::byte> encodeStunBindingRequest(
	const StunTransactionId& transactionId);

/**
 * @brief Encodes an RFC 5389 STUN Binding Success Response containing an IPv4 or IPv6 address.
 * @param transactionId Transaction identifier copied from the request.
 * @param mappedEndpoint Client endpoint observed by the server.
 * @param useXorMappedAddress True to emit `XOR-MAPPED-ADDRESS` (`0x0020`), false for `MAPPED-ADDRESS` (`0x0001`).
 * @return Encoded wire datagram bytes, or `std::nullopt` if @p mappedEndpoint is not IPv4/IPv6.
 */
[[nodiscard]] MH_EUPH_API std::optional<std::vector<std::byte>> encodeStunBindingResponse(
	const StunTransactionId& transactionId, const Elv::Net::Endpoint& mappedEndpoint,
	bool useXorMappedAddress = true);

/**
 * @brief Decodes and validates an RFC 5389 STUN message and its mapped-address attributes.
 * @param datagram Raw UDP datagram bytes.
 * @return Decoded message, or `std::nullopt` if malformed, truncated, or magic cookie mismatches.
 */
[[nodiscard]] MH_EUPH_API std::optional<StunMessage> decodeStunMessage(
	std::span<const std::byte> datagram);

/**
 * @struct StunNatTraversalConfig
 * @brief Timing and retry configuration for @ref StunNatTraversal.
 */
struct StunNatTraversalConfig {
	/// Delay between Binding Request retransmissions during discovery.
	Elv::Net::NetDuration retransmitInterval = std::chrono::milliseconds(100);
	/// Sleep duration between empty non-blocking transport polls.
	Elv::Net::NetDuration pollSleep = std::chrono::milliseconds(2);
	/// Maximum number of retransmissions after the initial request.
	std::size_t maxRetransmits = 5;
};

/**
 * @class StunNatTraversal
 * @brief RFC 5389 STUN client implementing @ref Elv::Net::NatTraversal.
 */
class MH_EUPH_API StunNatTraversal final : public Elv::Net::NatTraversal {
public:
	/**
	 * @brief Constructs a STUN NAT traversal client.
	 * @param config Retransmit interval, poll sleep, and retry count.
	 */
	explicit StunNatTraversal(StunNatTraversalConfig config = {});

	/**
	 * @brief Sends a STUN Binding Request to @p server and waits for the matching response.
	 * @param transport Datagram transport used for the probe.
	 * @param server STUN server endpoint.
	 * @param timeout Maximum total wait duration.
	 * @return Reflexive endpoint reported by the server, or `std::nullopt` on timeout/failure.
	 */
	[[nodiscard]] std::optional<Elv::Net::Endpoint> discoverReflexive(
		Elv::Net::DatagramTransport& transport, const Elv::Net::Endpoint& server,
		Elv::Net::NetDuration timeout) override;

	/**
	 * @brief Reports that relay allocation is not supported by STUN (TURN is separate).
	 * @return Always `std::nullopt`.
	 */
	[[nodiscard]] std::optional<Elv::Net::Endpoint> allocateRelay(
		Elv::Net::DatagramTransport& transport, const Elv::Net::Endpoint& server,
		Elv::Net::NetDuration timeout) override;

	/**
	 * @brief Sends an RFC 5389 Binding Request probe to a peer candidate to open/refresh a NAT mapping.
	 * @param transport Datagram transport to send through.
	 * @param candidate Peer candidate endpoint.
	 * @return @ref Elv::Net::NetError::None when handed to the transport.
	 */
	Elv::Net::NetError probeCandidate(Elv::Net::DatagramTransport& transport,
		const Elv::Net::Endpoint& candidate) override;

private:
	StunNatTraversalConfig config_ {}; ///< Retry and polling settings.
};

} // namespace Net
} // namespace Euph

#endif // EUPHSTUNNATTRAVERSAL_HPP
