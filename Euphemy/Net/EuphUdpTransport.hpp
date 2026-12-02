#ifndef EUPHUDPTRANSPORT_HPP
#define EUPHUDPTRANSPORT_HPP
/**
 * @file EuphUdpTransport.hpp
 * @brief POSIX/WinSock UDP implementation of Elv::Net::DatagramTransport.
 *
 * This adapter is deliberately thin: `Euph::Io::Socket` already owns the
 * platform handle, WinSock initialization and endpoint conversion. The
 * transport only adds the non-blocking datagram contract used by Elvavena's
 * session layer.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphSocket.hpp>
#include <Elvavena/Net/ElvDatagramTransport.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <functional>
#include <vector>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace Euph {
namespace Net {

class UdpTransport;

/**
 * @struct UdpSecurityPolicy
 * @brief Opt-in datagram protection: authentication, encryption, or both.
 *
 * The transport is plaintext by default, and that is a property of the layer rather than a gap in
 * it: DTLS, a game-level handshake or a signed-packet scheme all need to agree with *their* peer
 * about keys, nonces and rekeying, none of which a datagram adapter can invent. The policy is how
 * an application supplies that agreement without forking the transport.
 *
 * @section euph_udp_policy Contract
 *
 * - `seal` returns the bytes that go on the wire; it may grow them (a tag, a nonce).
 * - `open` returns `std::nullopt` for a datagram that must be dropped - a bad tag, a replay, a
 *   wrong key. That is not an error, it is the normal outcome of an attacker's packet.
 * - `handshake` runs once from `beginSession()`. Returning false leaves the transport usable but
 *   unprotected, which is why the caller decides when to call it.
 * - Callbacks must not throw: an exception from `open` drops the datagram, and from `seal` the
 *   send reports `ProtocolError`.
 */
struct MH_EUPH_API UdpSecurityPolicy {
	/// Encrypts/authenticates an outgoing datagram. Unset means "send as is".
	std::function<std::vector<std::byte>(std::span<const std::byte>)> seal;
	/// Inverse of `seal`; `std::nullopt` drops the datagram.
	std::function<std::optional<std::vector<std::byte>>(std::span<const std::byte>)> open;
	/// Runs once, before the first protected datagram.
	std::function<bool(UdpTransport&)> handshake;

	/** @brief True when no protection is configured. */
	[[nodiscard]] bool isIdentity() const noexcept { return !seal && !open; }
};

/**
 * @class UdpTransport
 * @brief Non-blocking UDP transport over `Euph::Io::Socket`.
 *
 * Construction creates and configures a UDP socket but does not bind it. Call
 * @ref bind for a server socket, or use the socket as an unbound client and
 * pass the destination to @ref sendTo. The class is not thread-safe.
 */
class UdpTransport final : public Elv::Net::DatagramTransport {
public:
	/**
	 * @brief Creates an unbound UDP socket.
	 * @param family Address family.
	 * @throws std::runtime_error When the platform socket cannot be created.
	 */
	explicit UdpTransport(Io::AddressFamily family = Io::AddressFamily::IPV4)
		: family(family), socket(family, Io::SocketType::UDP, true) {
		socket.setBlocking(false);
	}

	/**
	 * @brief Binds the socket to a local address.
	 * @param host Local address; empty or null-equivalent means wildcard.
	 * @param service Port number or service name.
	 * @return @ref Elv::Net::NetError::None on success.
	 */
	Elv::Net::NetError bind(std::string_view host, std::string_view service) {
		const std::string hostCopy(host);
		const std::string serviceCopy(service);
		const auto endpoint = Io::Socket::resolveEndpoint(family, Io::SocketType::UDP,
			hostCopy.c_str(), serviceCopy.c_str(), true);
		if (!endpoint.has_value()) return Elv::Net::NetError::InvalidEndpoint;
		if (!socket.bindTo(*endpoint)) return Elv::Net::NetError::ProtocolError;
		return Elv::Net::NetError::None;
	}

	/**
	 * @brief Connects the socket to a remote address.
	 * @param host Remote hostname or textual address.
	 * @param service Port number or service name.
	 * @return @ref Elv::Net::NetError::None on success.
	 */
	Elv::Net::NetError connect(std::string_view host, std::string_view service) {
		const std::string hostCopy(host);
		const std::string serviceCopy(service);
		const auto endpoint = Io::Socket::resolveEndpoint(family, Io::SocketType::UDP,
			hostCopy.c_str(), serviceCopy.c_str(), false);
		if (!endpoint.has_value()) return Elv::Net::NetError::InvalidEndpoint;
		if (!socket.connectTo(*endpoint)) return Elv::Net::NetError::ProtocolError;
		return Elv::Net::NetError::None;
	}

	/** @brief Returns whether the underlying socket is valid. */
	[[nodiscard]] bool isOpen() const override { return socket.isValid(); }

	/** @brief Resolves a host/service pair into an endpoint. */
	[[nodiscard]] std::optional<Elv::Net::Endpoint> resolve(
		std::string_view host, std::string_view service) const override {
		const std::string hostCopy(host);
		const std::string serviceCopy(service);
		return Io::Socket::resolveEndpoint(family, Io::SocketType::UDP,
			hostCopy.c_str(), serviceCopy.c_str(), false);
	}

	/** @brief Returns the local endpoint, including the ephemeral port. */
	[[nodiscard]] std::optional<Elv::Net::Endpoint> localEndpoint() const override {
		return socket.localEndpoint();
	}

	/** @brief Sends one datagram, sealing it first when a policy is installed. */
	Elv::Net::NetError sendTo(const Elv::Net::Endpoint& destination,
		std::span<const std::byte> datagram) override {
		if (!policy.seal) return socket.sendDatagram(destination, datagram);
		std::vector<std::byte> sealed;
		try {
			sealed = policy.seal(datagram);
		} catch (...) {
			return Elv::Net::NetError::ProtocolError;
		}
		// Sealing may exceed the protocol maximum (a tag or a nonce); sending that truncated
		// would produce a datagram the peer can neither open nor detect.
		if (sealed.size() > maxDatagramSize()) return Elv::Net::NetError::ProtocolError;
		return socket.sendDatagram(destination, std::span<const std::byte>(sealed));
	}

	/** @brief Receives one datagram if the socket has one queued. */
	std::optional<ReceivedDatagram> receiveFrom(
		std::span<std::byte> buffer, Elv::Net::NetError* status = nullptr) override {
		if (!policy.open) {
			Elv::Net::Endpoint from;
			Elv::Net::NetError error = Elv::Net::NetError::None;
			const auto received = socket.receiveDatagram(buffer, from, &error);
			if (status != nullptr) *status = error;
			if (!received.has_value()) return std::nullopt;
			return ReceivedDatagram { from, *received };
		}

		// The wire datagram has to be opened before its plaintext size is known, so it is read
		// into a scratch buffer sized for the protocol maximum and copied out afterwards.
		if (scratch.size() < maxDatagramSize()) scratch.resize(maxDatagramSize());
		Elv::Net::Endpoint from;
		Elv::Net::NetError error = Elv::Net::NetError::None;
		const auto received = socket.receiveDatagram(
			std::span<std::byte>(scratch.data(), scratch.size()), from, &error);
		if (status != nullptr) *status = error;
		if (!received.has_value()) return std::nullopt;

		std::optional<std::vector<std::byte>> plain;
		try {
			plain = policy.open(std::span<const std::byte>(scratch.data(), *received));
		} catch (...) {
			plain = std::nullopt;
		}
		if (!plain.has_value()) {
			// A rejected datagram looks like an empty queue to the caller, which is exactly what
			// a forged packet should look like from the outside.
			if (status != nullptr) *status = Elv::Net::NetError::WouldBlock;
			return std::nullopt;
		}
		const std::size_t copy = std::min(buffer.size(), plain->size());
		if (copy > 0) std::memcpy(buffer.data(), plain->data(), copy);
		return ReceivedDatagram { from, copy };
	}

	/** @brief Returns the maximum UDP payload size. */
	[[nodiscard]] std::size_t maxDatagramSize() const override { return 65507; }

	/** @brief Returns the underlying socket for platform-specific options. */
	[[nodiscard]] Io::Socket& nativeSocket() { return socket; }

	/** @brief Returns the native handle for an `Elv::Io::EventPoller`. */
	[[nodiscard]] Elv::Io::NativeHandle nativeHandle() const noexcept {
		return socket.nativeHandle();
	}

	/**
	 * @brief Installs or replaces the datagram protection policy.
	 * @param newPolicy Callbacks to use; an identity policy restores plaintext.
	 */
	void setSecurityPolicy(UdpSecurityPolicy newPolicy) { policy = std::move(newPolicy); }

	/** @brief True when `seal`/`open` are installed. */
	[[nodiscard]] bool secured() const noexcept { return !policy.isIdentity(); }

	/**
	 * @brief Runs the policy's handshake once.
	 * @return True when there is nothing to do, or the handshake succeeded.
	 *
	 * Explicit rather than lazy: a handshake can block on the peer, and a `send` that secretly
	 * waits for one is a latency spike nobody budgeted for.
	 */
	bool beginSession() {
		if (sessionStarted) return true;
		sessionStarted = true;
		if (!policy.handshake) return true;
		try {
			return policy.handshake(*this);
		} catch (...) {
			return false;
		}
	}

private:
	Io::AddressFamily family;	 ///< Address family used for name resolution.
	Io::Socket socket;			 ///< Platform socket handle and options.
	UdpSecurityPolicy policy;	 ///< Optional protection; identity by default.
	bool sessionStarted = false; ///< Whether `beginSession` has run.
	std::vector<std::byte> scratch; ///< Receive buffer used when a policy has to decrypt.
};

} // namespace Net
} // namespace Euph

#endif // EUPHUDPTRANSPORT_HPP
