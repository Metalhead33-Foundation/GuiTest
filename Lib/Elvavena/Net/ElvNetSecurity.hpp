#ifndef ELVNETSECURITY_HPP
#define ELVNETSECURITY_HPP
/**
 * @file ElvNetSecurity.hpp
 * @brief Session-level encryption and authentication extension seam.
 *
 * `Elv::Net::Session` carries only an anti-spoofing connection token. This header
 * defines the abstract `SessionSecurity` seam an embedder supplies when it needs
 * confidentiality or peer authentication. Concrete cipher suites, key agreement
 * and per-peer key state live outside Elvavena - in Euphemy's OpenSSL-backed
 * devices or in the application - following the same split as `Elv::Io::Device`.
 *
 * @section elv_net_security_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Per-datagram transform at the session boundary | `SessionSecurity` | A private crypto hook inside `Session` |
 * | Per-datagram policy on `Euph::Net::UdpTransport` | `Euph::Net::UdpSecurityPolicy` | A second transport-level policy struct |
 * | Cipher implementation and key agreement | Euphemy or the embedder | A cipher in Elvavena |
 *
 * `SessionSecurity` exists in Elvavena because `UdpSecurityPolicy` is a concrete
 * transport adapter detail in Euphemy and is not available to a caller supplying a
 * different `DatagramTransport`.
 */
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <cstddef>
#include <span>
#include <vector>

namespace Elv {
namespace Net {

/**
 * @class SessionSecurity
 * @brief Extension point for handshake authorization and datagram sealing.
 *
 * Callbacks run on the session thread. `seal`/`open` wrap every datagram, including
 * handshake traffic, so an implementation without established keys must still encode
 * or decode the handshake (or leave it unchanged). Sealing may grow a datagram (a tag,
 * nonce or header), so choose `SessionConfig::mtu` with that overhead in mind. A
 * non-`None` result from `open` drops the datagram silently, which is the normal outcome
 * for a forged packet. Implementations must not throw; an exception escaping a callback
 * is treated as a failed operation by the caller.
 */
class SessionSecurity {
public:
	/** @brief Virtual destructor. */
	virtual ~SessionSecurity() = default;

	/**
	 * @brief Authorizes a peer once the protocol handshake has been validated.
	 * @param peer This session's handle for the remote peer.
	 * @param endpoint Remote transport address.
	 * @param now Current session time.
	 * @return True to keep the peer; false rejects the handshake.
	 */
	virtual bool authenticate(PeerId peer, const Endpoint& endpoint, TimePoint now) {
		(void)peer;
		(void)endpoint;
		(void)now;
		return true;
	}

	/**
	 * @brief Seals an outgoing datagram.
	 * @param peer This session's handle for the destination peer, or @ref InvalidPeer for a handshake rejection.
	 * @param destination Destination transport address.
	 * @param plaintext Complete encoded datagram.
	 * @param output Sealed bytes to put on the wire.
	 * @return @ref NetError::None on success; any other value refuses the send.
	 */
	virtual NetError seal(PeerId peer, const Endpoint& destination,
		std::span<const std::byte> plaintext, std::vector<std::byte>& output) = 0;

	/**
	 * @brief Opens an incoming datagram.
	 * @param source Sender transport address.
	 * @param ciphertext Received datagram.
	 * @param plaintext Decoded datagram on success.
	 * @return @ref NetError::None on success; any other value drops the datagram.
	 */
	virtual NetError open(const Endpoint& source,
		std::span<const std::byte> ciphertext, std::vector<std::byte>& plaintext) = 0;

	/**
	 * @brief Releases per-peer state when a peer is forgotten.
	 * @param peer This session's handle for the peer.
	 * @param endpoint Remote transport address.
	 */
	virtual void onPeerRemoved(PeerId peer, const Endpoint& endpoint) {
		(void)peer;
		(void)endpoint;
	}
};

} // namespace Net
} // namespace Elv

#endif // ELVNETSECURITY_HPP