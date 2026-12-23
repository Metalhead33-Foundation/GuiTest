#ifndef ELVNETNATTRAVERSAL_HPP
#define ELVNETNATTRAVERSAL_HPP
/**
 * @file ElvNetNatTraversal.hpp
 * @brief Protocol-neutral NAT traversal service seam.
 *
 * NAT traversal is a companion service rather than a session primitive: a client asks a
 * discovery/relay server for its reflexive or relayed endpoint, exchanges that endpoint
 * through application signalling, then probes the peer candidate to open a mapping.
 * Concrete STUN/TURN/ICE implementations need sockets and network servers, so they belong
 * to Euphemy or the embedding application while this header owns the contract.
 *
 * @section elv_net_nat_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Opaque peer address | `Elv::Net::Endpoint` | A second address type |
 * | Datagram transport used for discovery | `Elv::Net::DatagramTransport` | A private socket wrapper |
 * | Candidate/relay discovery service | `NatTraversal` | A hard-coded STUN client inside `Session` |
 *
 * `Session` does not call this interface itself: the application already owns the
 * transport and drives the discovery exchange before calling `connect`.
 */
#include <Elvavena/Net/ElvDatagramTransport.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <cstdint>
#include <optional>

namespace Elv {
namespace Net {

/**
 * @class NatTraversal
 * @brief Extension point for reflexive-address discovery, relay allocation and hole punching.
 *
 * Implementations are called from one thread at a time, usually the session/application
 * thread. They must not throw; a refused or unavailable service is reported as an empty
 * optional or a `NetError` other than `None`.
 */
class NatTraversal {
public:
	/** @brief Kind of candidate address returned by a discovery service. */
	enum class CandidateKind : std::uint8_t {
		Host,            ///< Local interface address.
		ServerReflexive, ///< Public address observed by a discovery server.
		PeerReflexive,   ///< Address observed during a connectivity check.
		Relay            ///< Address allocated on a relay server.
	};

	/** @brief One discovered transport address. */
	struct Candidate {
		Endpoint endpoint;             ///< Transport-defined address.
		CandidateKind kind = CandidateKind::Host; ///< How the address was discovered.
	};

	/** @brief Virtual destructor. */
	virtual ~NatTraversal() = default;

	/**
	 * @brief Discovers the address a server observes for @p transport.
	 * @param transport Transport to probe through.
	 * @param server Discovery server endpoint.
	 * @param timeout Maximum time to wait for the server response.
	 * @return Reflexive endpoint, or an empty optional when unavailable or refused.
	 */
	virtual std::optional<Endpoint> discoverReflexive(DatagramTransport& transport,
		const Endpoint& server, NetDuration timeout) = 0;

	/**
	 * @brief Allocates a relayed endpoint on @p server.
	 * @param transport Transport to allocate through.
	 * @param server Relay server endpoint.
	 * @param timeout Maximum time to wait for the allocation response.
	 * @return Relay endpoint, or an empty optional when relay is unavailable or refused.
	 */
	virtual std::optional<Endpoint> allocateRelay(DatagramTransport& transport,
		const Endpoint& server, NetDuration timeout) = 0;

	/**
	 * @brief Sends a connectivity check towards a peer candidate.
	 * @param transport Transport to send through.
	 * @param candidate Candidate address to probe.
	 * @return @ref NetError::None when the probe was handed to the transport.
	 */
	virtual NetError probeCandidate(DatagramTransport& transport,
		const Endpoint& candidate) = 0;
};

/**
 * @class NullNatTraversal
 * @brief Default service that reports every NAT-traversal operation as unsupported.
 */
class NullNatTraversal final : public NatTraversal {
public:
	/** @brief Reports that reflexive discovery is not available. */
	[[nodiscard]] std::optional<Endpoint> discoverReflexive(DatagramTransport&,
		const Endpoint&, NetDuration) override {
		return std::nullopt;
	}

	/** @brief Reports that relay allocation is not available. */
	[[nodiscard]] std::optional<Endpoint> allocateRelay(DatagramTransport&,
		const Endpoint&, NetDuration) override {
		return std::nullopt;
	}

	/** @brief Reports that hole punching is unsupported. */
	NetError probeCandidate(DatagramTransport&, const Endpoint&) override {
		return NetError::Unsupported;
	}
};

} // namespace Net
} // namespace Elv

#endif // ELVNETNATTRAVERSAL_HPP