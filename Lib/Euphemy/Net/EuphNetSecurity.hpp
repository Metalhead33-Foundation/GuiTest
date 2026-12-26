#ifndef EUPHNETSECURITY_HPP
#define EUPHNETSECURITY_HPP
/**
 * @file EuphNetSecurity.hpp
 * @brief OpenSSL-backed AEAD datagram sealing, X25519 key agreement, and replay protection.
 *
 * Implements concrete security providers for both @ref Elv::Net::SessionSecurity and
 * @ref Euph::Net::UdpSecurityPolicy on top of OpenSSL 3.x `EVP_*` APIs (`ChaCha20-Poly1305`
 * and `AES-256-GCM`), HKDF-SHA256 key derivation, X25519 key agreement, and a sliding 64-bit
 * anti-replay window.
 *
 * @section euph_net_security_wire Wire format
 *
 * Every sealed datagram consists of a 16-byte big-endian header serialized through
 * `Elv::Io::DataStream<Elv::Util::Endian::Big>`, followed by ciphertext of the same length as
 * the plaintext, followed by a 16-byte AEAD authentication tag:
 *
 * | Offset | Size | Field |
 * |---|---|---|
 * | 0 | 2 | Magic (`0x4D45`, ASCII `"ME"`) |
 * | 2 | 1 | Format version (`1`) |
 * | 3 | 1 | Cipher id (@ref Euph::Net::AeadCipher) |
 * | 4 | 2 | Key identifier (`keyId`) |
 * | 6 | 2 | Reserved (`0`) |
 * | 8 | 8 | Monotonic packet sequence counter |
 * | 16 | N | AEAD ciphertext |
 * | 16+N | 16 | AEAD authentication tag |
 *
 * The 12-byte AEAD nonce is formed as `nonceSalt (4 bytes) || big-endian sequence (8 bytes)`.
 * The entire 16-byte header (plus any caller-supplied associated data) is authenticated as AAD.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Net/EuphUdpTransport.hpp>
#include <Elvavena/Net/ElvNetSecurity.hpp>
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Euph {
namespace Net {

/// @brief AEAD cipher suite used to seal datagrams.
enum class AeadCipher : std::uint8_t {
	ChaCha20Poly1305 = 1, ///< IETF ChaCha20-Poly1305 (32-byte key, 12-byte nonce, 16-byte tag).
	Aes256Gcm = 2,        ///< AES-256-GCM (32-byte key, 12-byte nonce, 16-byte tag).
};

/// @brief Magic value stored in the first two bytes of every AEAD datagram header.
inline constexpr std::uint16_t AeadHeaderMagic = 0x4D45u;
/// @brief Current AEAD datagram framing version.
inline constexpr std::uint8_t AeadHeaderVersion = 1u;
/// @brief Secret key size in bytes for all supported AEAD suites.
inline constexpr std::size_t AeadKeyBytes = 32;
/// @brief Per-direction nonce salt prefix size in bytes.
inline constexpr std::size_t AeadSaltBytes = 4;
/// @brief Full AEAD nonce size in bytes (salt prefix + 64-bit sequence).
inline constexpr std::size_t AeadNonceBytes = 12;
/// @brief AEAD authentication tag size in bytes.
inline constexpr std::size_t AeadTagBytes = 16;
/// @brief Fixed AEAD datagram header size in bytes.
inline constexpr std::size_t AeadHeaderBytes = 16;
/// @brief Total per-datagram overhead in bytes (header + authentication tag).
inline constexpr std::size_t AeadOverheadBytes = AeadHeaderBytes + AeadTagBytes;
/// @brief X25519 raw key size in bytes.
inline constexpr std::size_t X25519KeyBytes = 32;

/**
 * @class ReplayWindow
 * @brief Sliding 64-bit anti-replay window for monotonically numbered packets.
 *
 * Tracks the highest authenticated sequence number received so far and a 64-bit
 * bitmask covering `[highest - 63, highest]`. Sequence numbers older than the
 * trailing edge of the window or already marked received are rejected.
 */
class MH_EUPH_API ReplayWindow {
public:
	/** @brief Constructs an empty replay window. */
	ReplayWindow() noexcept = default;

	/**
	 * @brief Tests whether @p sequence would be accepted without mutating the window.
	 * @param sequence Packet sequence number.
	 * @return True if @p sequence has not been seen and lies within or ahead of the window.
	 */
	[[nodiscard]] bool check(std::uint64_t sequence) const noexcept;

	/**
	 * @brief Records @p sequence if it has not been seen and lies within or ahead of the window.
	 * @param sequence Packet sequence number.
	 * @return True if accepted and recorded; false if duplicate or too old.
	 */
	bool accept(std::uint64_t sequence) noexcept;

	/** @brief Clears all tracked sequence state. */
	void reset() noexcept;

	/** @brief Returns the highest accepted sequence number (0 if empty). */
	[[nodiscard]] std::uint64_t highest() const noexcept { return highest_; }

	/** @brief Returns whether at least one sequence number has been accepted. */
	[[nodiscard]] bool initialized() const noexcept { return initialized_; }

private:
	std::uint64_t highest_ = 0;   ///< Highest authenticated sequence observed.
	std::uint64_t bitmap_ = 0;    ///< Bit i is 1 when (highest_ - i) has been accepted.
	bool initialized_ = false;    ///< True once the first sequence is accepted.
};

/**
 * @struct X25519KeyPair
 * @brief Raw 32-byte X25519 private and public key pair.
 */
struct X25519KeyPair {
	std::array<std::byte, X25519KeyBytes> privateKey {}; ///< Secret scalar bytes.
	std::array<std::byte, X25519KeyBytes> publicKey {};  ///< Public point bytes.

	/** @brief Zeroes secret key material on destruction. */
	~X25519KeyPair();
	X25519KeyPair() = default;
	X25519KeyPair(const X25519KeyPair&) = default;
	X25519KeyPair& operator=(const X25519KeyPair&) = default;
	X25519KeyPair(X25519KeyPair&&) noexcept = default;
	X25519KeyPair& operator=(X25519KeyPair&&) noexcept = default;
};

/**
 * @brief Generates a fresh ephemeral or static X25519 key pair using OpenSSL.
 * @return Generated key pair, or `std::nullopt` on OpenSSL failure.
 */
[[nodiscard]] MH_EUPH_API std::optional<X25519KeyPair> generateX25519KeyPair();

/**
 * @brief Computes a 32-byte X25519 shared secret from a local private key and remote public key.
 * @param localPrivateKey Local 32-byte private key.
 * @param remotePublicKey Remote 32-byte public key.
 * @return Shared secret bytes, or `std::nullopt` if the keys are invalid or derivation fails.
 */
[[nodiscard]] MH_EUPH_API std::optional<std::array<std::byte, X25519KeyBytes>>
computeX25519SharedSecret(std::span<const std::byte, X25519KeyBytes> localPrivateKey,
	std::span<const std::byte, X25519KeyBytes> remotePublicKey);

/**
 * @brief Derives key material using RFC 5869 HKDF-SHA256.
 * @param ikm Input keying material.
 * @param salt Optional salt (may be empty).
 * @param info Optional domain-separation context string (may be empty).
 * @param outputLength Number of output bytes to derive (must be non-zero).
 * @return Derived bytes, or `std::nullopt` on invalid input or OpenSSL failure.
 */
[[nodiscard]] MH_EUPH_API std::optional<std::vector<std::byte>> hkdfSha256(
	std::span<const std::byte> ikm, std::span<const std::byte> salt,
	std::span<const std::byte> info, std::size_t outputLength);

/**
 * @struct AeadKeyMaterial
 * @brief One directional AEAD key, nonce salt prefix, cipher suite, and key identifier.
 */
struct MH_EUPH_API AeadKeyMaterial {
	AeadCipher cipher = AeadCipher::ChaCha20Poly1305; ///< Selected AEAD cipher suite.
	std::uint16_t keyId = 0;                          ///< Key identifier carried in the packet header.
	std::array<std::byte, AeadKeyBytes> key {};       ///< 256-bit secret key.
	std::array<std::byte, AeadSaltBytes> nonceSalt {}; ///< 32-bit nonce prefix.

	/**
	 * @brief Derives one directional AEAD key and nonce salt via HKDF-SHA256.
	 * @param secret Shared secret or pre-shared key bytes.
	 * @param salt Optional HKDF salt.
	 * @param label Domain-separation label for this key direction.
	 * @param cipher Cipher suite to associate with the derived key.
	 * @param keyId Key identifier written into the wire header.
	 * @return Derived key material, or `std::nullopt` on failure.
	 */
	[[nodiscard]] static std::optional<AeadKeyMaterial> derive(
		std::span<const std::byte> secret, std::span<const std::byte> salt,
		std::string_view label, AeadCipher cipher = AeadCipher::ChaCha20Poly1305,
		std::uint16_t keyId = 0);
};

/**
 * @struct AeadDirectionalKeys
 * @brief Paired outbound and inbound AEAD keys for one bidirectional peer link.
 */
struct MH_EUPH_API AeadDirectionalKeys {
	AeadKeyMaterial sendKey {};    ///< Key used to seal outgoing datagrams.
	AeadKeyMaterial receiveKey {}; ///< Key used to open incoming datagrams.

	/**
	 * @brief Derives mirrored directional keys for initiator and responder peers.
	 *
	 * The initiator's @ref sendKey matches the responder's @ref receiveKey and vice versa.
	 *
	 * @param sharedSecret Shared secret from X25519 agreement or a pre-shared key.
	 * @param salt Optional HKDF salt.
	 * @param initiator True for the connection initiator, false for the responder.
	 * @param cipher AEAD cipher suite.
	 * @param keyId Key identifier placed in every datagram header.
	 * @return Paired directional keys, or `std::nullopt` on failure.
	 */
	[[nodiscard]] static std::optional<AeadDirectionalKeys> derivePair(
		std::span<const std::byte> sharedSecret, std::span<const std::byte> salt,
		bool initiator, AeadCipher cipher = AeadCipher::ChaCha20Poly1305,
		std::uint16_t keyId = 0);
};

/**
 * @brief Encrypts and authenticates a datagram with the given AEAD key and sequence number.
 * @param key Directional key material.
 * @param sequence Monotonically increasing sequence number unique for @p key.
 * @param plaintext Input plaintext payload (may be empty).
 * @param output Receives header + ciphertext + 16-byte AEAD tag.
 * @param associatedData Optional extra associated data authenticated alongside the header.
 * @return True on success; false on OpenSSL failure or invalid cipher.
 */
[[nodiscard]] MH_EUPH_API bool sealAeadDatagram(const AeadKeyMaterial& key,
	std::uint64_t sequence, std::span<const std::byte> plaintext,
	std::vector<std::byte>& output, std::span<const std::byte> associatedData = {});

/**
 * @brief Verifies and decrypts a datagram produced by @ref sealAeadDatagram.
 * @param key Expected directional key material.
 * @param ciphertext Received wire datagram (header + ciphertext + tag).
 * @param plaintext Receives decrypted bytes on success; cleared on failure.
 * @param sequenceOut Receives the authenticated sequence number on success.
 * @param associatedData Optional extra associated data matching the seal call.
 * @return True when header fields, associated data, and AEAD tag all verify.
 */
[[nodiscard]] MH_EUPH_API bool openAeadDatagram(const AeadKeyMaterial& key,
	std::span<const std::byte> ciphertext, std::vector<std::byte>& plaintext,
	std::uint64_t& sequenceOut, std::span<const std::byte> associatedData = {});

/**
 * @struct AeadSessionSecurityConfig
 * @brief Configuration for @ref AeadSessionSecurity.
 */
struct AeadSessionSecurityConfig {
	/// Optional default directional key pair used for endpoints without an explicit entry.
	std::optional<AeadDirectionalKeys> defaultKeys;
	/// Reject duplicate or out-of-window sequence numbers after tag verification.
	bool enableReplayProtection = true;
	/// Optional peer authorization predicate invoked from `authenticate`.
	std::function<bool(Elv::Net::PeerId, const Elv::Net::Endpoint&, Elv::Net::TimePoint)> authorizer;
};

/**
 * @class AeadSessionSecurity
 * @brief OpenSSL AEAD implementation of @ref Elv::Net::SessionSecurity.
 *
 * Maintains per-endpoint outbound sequence counters and sliding 64-bit replay windows.
 * Replay checks are performed **only after** AEAD tag verification succeeds so forged
 * packets cannot advance or poison the window.
 */
class MH_EUPH_API AeadSessionSecurity final : public Elv::Net::SessionSecurity {
public:
	/**
	 * @brief Constructs a session security provider.
	 * @param config Optional default keys, replay flag, and authorizer predicate.
	 */
	explicit AeadSessionSecurity(AeadSessionSecurityConfig config = {});

	/** @brief Destructor. */
	~AeadSessionSecurity() override;

	AeadSessionSecurity(const AeadSessionSecurity&) = delete;
	AeadSessionSecurity& operator=(const AeadSessionSecurity&) = delete;
	AeadSessionSecurity(AeadSessionSecurity&&) noexcept;
	AeadSessionSecurity& operator=(AeadSessionSecurity&&) noexcept;

	/**
	 * @brief Installs or replaces directional keys for a specific remote endpoint.
	 * @param endpoint Remote endpoint address.
	 * @param keys Directional key pair (resets send sequence and replay window).
	 */
	void setEndpointKeys(const Elv::Net::Endpoint& endpoint, const AeadDirectionalKeys& keys);

	/**
	 * @brief Removes any explicit key material and replay state for @p endpoint.
	 * @param endpoint Remote endpoint address.
	 */
	void removeEndpointKeys(const Elv::Net::Endpoint& endpoint);

	/** @brief Delegates to @ref AeadSessionSecurityConfig::authorizer when set. */
	bool authenticate(Elv::Net::PeerId peer, const Elv::Net::Endpoint& endpoint,
		Elv::Net::TimePoint now) override;

	/** @brief Seals an outgoing datagram for @p destination. */
	Elv::Net::NetError seal(Elv::Net::PeerId peer, const Elv::Net::Endpoint& destination,
		std::span<const std::byte> plaintext, std::vector<std::byte>& output) override;

	/** @brief Verifies, replay-checks, and decrypts an incoming datagram from @p source. */
	Elv::Net::NetError open(const Elv::Net::Endpoint& source,
		std::span<const std::byte> ciphertext, std::vector<std::byte>& plaintext) override;

	/** @brief Drops ephemeral replay/sequence state when a peer is removed from the session. */
	void onPeerRemoved(Elv::Net::PeerId peer, const Elv::Net::Endpoint& endpoint) override;

private:
	struct Impl;
	Impl* impl_ = nullptr; ///< PIMPL hiding mutex and endpoint map details.
};

/**
 * @brief Creates a thread-safe @ref UdpSecurityPolicy backed by OpenSSL AEAD and replay protection.
 * @param keys Directional key pair for this endpoint.
 * @param enableReplayProtection True to reject duplicate or out-of-window sequences.
 * @param handshake Optional handshake callback invoked by `UdpTransport::beginSession()`.
 * @return Copyable @ref UdpSecurityPolicy sharing internal sequence/replay state.
 */
[[nodiscard]] MH_EUPH_API UdpSecurityPolicy makeAeadUdpSecurityPolicy(
	AeadDirectionalKeys keys, bool enableReplayProtection = true,
	std::function<bool(UdpTransport&)> handshake = {});

} // namespace Net
} // namespace Euph

#endif // EUPHNETSECURITY_HPP
