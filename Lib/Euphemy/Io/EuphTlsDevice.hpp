#ifndef EUPHTLSDEVICE_HPP
#define EUPHTLSDEVICE_HPP
/**
 * @file EuphTlsDevice.hpp
 * @brief OpenSSL-backed TLS stream wrapper over any @ref Elv::Io::Device.
 *
 * Wraps an existing byte stream (for example @ref Euph::Io::Socket or an in-memory test pipe)
 * inside an OpenSSL 3.x TLS session using a custom `BIO_METHOD`, keeping `<openssl/ssl.h>` out
 * of consumer translation units.
 *
 * @section euph_tls_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Stream abstraction | `Elv::Io::Device` | A parallel TLS stream interface |
 * | HTTP server upgrade seam | `Euph::Net::HttpServerHooks::upgradeConnection` | A separate HTTPS server class |
 * | HTTP client transport seam | `Euph::Net::HttpClientOptions::transport` | A forked HTTP client |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Euph {
namespace Io {

/// @brief Endpoint role in the TLS handshake.
enum class TlsRole : std::uint8_t {
	Client, ///< Initiates the handshake (`SSL_connect`).
	Server, ///< Accepts the handshake (`SSL_accept`).
};

/// @brief Minimum negotiated TLS protocol version.
enum class TlsMinVersion : std::uint16_t {
	Tls12, ///< Require TLS 1.2 or newer.
	Tls13, ///< Require TLS 1.3 or newer.
};

/**
 * @struct TlsConfig
 * @brief Configuration for a @ref TlsDevice session.
 *
 * Client sessions default to `verifyPeer = true` and `useDefaultVerifyPaths = true`.
 * Server sessions typically set `verifyPeer = false` unless mutual TLS (mTLS) is required.
 */
struct TlsConfig {
	TlsRole role = TlsRole::Client;                 ///< Handshake role (client or server).
	TlsMinVersion minVersion = TlsMinVersion::Tls12; ///< Minimum accepted TLS version.
	bool verifyPeer = true;                         ///< Verify peer certificate chain (and host/IP for clients).
	std::string serverName;                         ///< SNI hostname and expected peer DNS name or IP literal (client).
	std::string caFile;                             ///< Optional path to a PEM CA certificate bundle.
	std::string caDirectory;                        ///< Optional path to a hashed CA directory.
	std::string caPem;                              ///< Optional in-memory PEM CA certificate(s) added to the trust store.
	bool useDefaultVerifyPaths = true;              ///< Load system CA store when no explicit CA option is set.
	std::string certificateFile;                    ///< Optional path to a PEM leaf/chain certificate file.
	std::string privateKeyFile;                     ///< Optional path to a PEM private key file.
	std::string certificatePem;                     ///< Optional in-memory PEM leaf/chain certificate.
	std::string privateKeyPem;                      ///< Optional in-memory PEM private key.
	std::vector<std::string> alpnProtocols;         ///< Optional ALPN protocol names (e.g. `{"http/1.1"}`).
};

/**
 * @class TlsDevice
 * @brief @ref Elv::Io::Device that encrypts and decrypts traffic over a borrowed underlying device.
 *
 * @note `TlsDevice` does **not** own the @p underlying device passed to its constructor; the
 *       caller must keep @p underlying alive until this `TlsDevice` is destroyed.
 */
class MH_EUPH_API TlsDevice final : public Elv::Io::Device {
public:
	/**
	 * @brief Creates a TLS stream over @p underlying.
	 * @param underlying Borrowed transport device that must outlive this wrapper.
	 * @param config Role, protocol version, certificate, and verification settings.
	 * @param autoHandshake When true, immediately runs @ref handshake().
	 */
	TlsDevice(Elv::Io::Device& underlying, const TlsConfig& config, bool autoHandshake = true);

	/** @brief Performs best-effort `SSL_shutdown` and releases OpenSSL state. */
	~TlsDevice() override;

	TlsDevice(const TlsDevice&) = delete;
	TlsDevice& operator=(const TlsDevice&) = delete;
	TlsDevice(TlsDevice&& other) noexcept;
	TlsDevice& operator=(TlsDevice&& other) noexcept;

	/**
	 * @brief Runs (or retries) the TLS handshake.
	 * @return True when the handshake succeeded and the stream is ready for I/O.
	 */
	bool handshake();

	/** @brief Returns whether the TLS handshake has completed successfully. */
	[[nodiscard]] bool handshakeComplete() const noexcept;

	/** @brief Returns whether OpenSSL verified the peer certificate chain (and host/IP when configured). */
	[[nodiscard]] bool peerVerified() const noexcept;

	/** @brief Returns the negotiated cipher suite name, or an empty string before handshake. */
	[[nodiscard]] std::string cipherName() const;

	/** @brief Returns the negotiated TLS protocol version string (e.g. `"TLSv1.3"`). */
	[[nodiscard]] std::string protocolVersion() const;

	/** @brief Returns the last OpenSSL or configuration error message, if any. */
	[[nodiscard]] const std::string& lastError() const noexcept;

	// Elv::Io::Device overrides

	/** @brief Reads decrypted elements from the TLS stream. */
	std::size_t read(void* buffer, std::size_t size, std::size_t count) override;

	/** @brief Writes plaintext elements to be encrypted and sent over the TLS stream. */
	std::size_t write(const void* buffer, std::size_t size, std::size_t count) override;

	/** @brief Not supported for TLS streams; always returns `-1`. */
	int seek(long offset, Elv::Io::SeekOrigin whence) override;

	/** @brief Not supported for TLS streams; always returns `-1`. */
	long tell() override;

	/** @brief Not supported for TLS streams; always returns `0`. */
	std::size_t size() override;

	/** @brief Returns true once a TLS close-notify or underlying EOF has been observed. */
	bool eof() override;

	/** @brief Returns `Elv::Io::Mode::READ_WRITE`. */
	Elv::Io::Mode getMode() const override;

	/** @brief Flushes the underlying device. */
	bool flush() override;

	/** @brief Returns true when the TLS context is active, handshake completed, and no fatal error occurred. */
	bool isValid() const override;

private:
	struct Impl;
	Impl* impl_ = nullptr; ///< PIMPL hiding OpenSSL types.
};

} // namespace Io
} // namespace Euph

#endif // EUPHTLSDEVICE_HPP
