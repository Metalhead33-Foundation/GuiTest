#include "EuphTlsDevice.hpp"
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/opensslv.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <algorithm>
#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <cstring>
#include <limits>
#include <mutex>

namespace Euph {
namespace Io {

namespace {

std::string collectOpenSslError(const char* fallback) {
	std::string message;
	unsigned long code = 0;
	while ((code = ERR_get_error()) != 0) {
		char buffer[256] {};
		ERR_error_string_n(code, buffer, sizeof(buffer));
		if (!message.empty()) message.append("; ");
		message.append(buffer);
	}
	if (message.empty() && fallback != nullptr) message.assign(fallback);
	return message;
}

bool isIpLiteral(const std::string& value) noexcept {
	if (value.empty()) return false;
	in_addr addr4 {};
	if (inet_pton(AF_INET, value.c_str(), &addr4) == 1) return true;
	in6_addr addr6 {};
	if (inet_pton(AF_INET6, value.c_str(), &addr6) == 1) return true;
	return false;
}

int deviceBioWrite(BIO* bio, const char* data, int length) {
	if (bio == nullptr || data == nullptr || length <= 0) return 0;
	auto* device = static_cast<Elv::Io::Device*>(BIO_get_data(bio));
	if (device == nullptr || !device->isValid()) return -1;
	const std::size_t written = device->write(data, 1, static_cast<std::size_t>(length));
	if (written == 0) return -1;
	return static_cast<int>(written);
}

int deviceBioRead(BIO* bio, char* data, int length) {
	if (bio == nullptr || data == nullptr || length <= 0) return 0;
	auto* device = static_cast<Elv::Io::Device*>(BIO_get_data(bio));
	if (device == nullptr || !device->isValid()) return -1;
	const std::size_t received = device->read(data, 1, static_cast<std::size_t>(length));
	return static_cast<int>(received);
}

long deviceBioCtrl(BIO* bio, int cmd, long, void*) {
	auto* device = bio != nullptr ? static_cast<Elv::Io::Device*>(BIO_get_data(bio)) : nullptr;
	switch (cmd) {
	case BIO_CTRL_FLUSH:
		return (device != nullptr && device->flush()) ? 1 : 0;
	case BIO_CTRL_EOF:
		return (device != nullptr && device->eof()) ? 1 : 0;
	case BIO_CTRL_DUP:
		return 1;
	default:
		// OpenSSL 3 probes unknown ctrl commands (e.g. KTLS); return 0 for unsupported.
		return 0;
	}
}

int deviceBioCreate(BIO* bio) {
	BIO_set_init(bio, 1);
	return 1;
}

int deviceBioDestroy(BIO* bio) {
	if (bio != nullptr) BIO_set_data(bio, nullptr);
	return 1;
}

BIO_METHOD* getDeviceBioMethod() {
	static BIO_METHOD* method = []() -> BIO_METHOD* {
		BIO_METHOD* m = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "ElvIoDevice");
		if (m == nullptr) return nullptr;
		BIO_meth_set_write(m, deviceBioWrite);
		BIO_meth_set_read(m, deviceBioRead);
		BIO_meth_set_ctrl(m, deviceBioCtrl);
		BIO_meth_set_create(m, deviceBioCreate);
		BIO_meth_set_destroy(m, deviceBioDestroy);
		return m;
	}();
	return method;
}

bool loadCaPem(SSL_CTX* ctx, const std::string& pem, std::string& error) {
	X509_STORE* store = SSL_CTX_get_cert_store(ctx);
	if (store == nullptr) {
		error = "OpenSSL certificate store unavailable";
		return false;
	}
	BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
	if (bio == nullptr) {
		error = collectOpenSslError("failed to create CA PEM BIO");
		return false;
	}
	int added = 0;
	for (;;) {
		X509* cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
		if (cert == nullptr) break;
		if (X509_STORE_add_cert(store, cert) == 1) {
			++added;
		} else {
			// Ignore duplicate cert errors when a bundle repeats a root.
			const unsigned long err = ERR_peek_last_error();
			if (ERR_GET_REASON(err) == X509_R_CERT_ALREADY_IN_HASH_TABLE) {
				ERR_clear_error();
				++added;
			}
		}
		X509_free(cert);
	}
	ERR_clear_error();
	BIO_free(bio);
	if (added == 0) {
		error = "no valid X.509 certificates found in caPem";
		return false;
	}
	return true;
}

bool loadCertificateChainPem(SSL_CTX* ctx, const std::string& pem, std::string& error) {
	BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
	if (bio == nullptr) {
		error = collectOpenSslError("failed to create certificate PEM BIO");
		return false;
	}
	X509* leaf = PEM_read_bio_X509_AUX(bio, nullptr, nullptr, nullptr);
	if (leaf == nullptr) {
		BIO_free(bio);
		error = collectOpenSslError("failed to parse leaf certificate PEM");
		return false;
	}
	const bool leafOk = SSL_CTX_use_certificate(ctx, leaf) == 1;
	X509_free(leaf);
	if (!leafOk) {
		BIO_free(bio);
		error = collectOpenSslError("SSL_CTX_use_certificate failed");
		return false;
	}
	for (;;) {
		X509* chainCert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
		if (chainCert == nullptr) break;
		if (SSL_CTX_add_extra_chain_cert(ctx, chainCert) != 1) {
			X509_free(chainCert);
			BIO_free(bio);
			error = collectOpenSslError("SSL_CTX_add_extra_chain_cert failed");
			return false;
		}
	}
	ERR_clear_error();
	BIO_free(bio);
	return true;
}

bool loadPrivateKeyPem(SSL_CTX* ctx, const std::string& pem, std::string& error) {
	BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
	if (bio == nullptr) {
		error = collectOpenSslError("failed to create private key PEM BIO");
		return false;
	}
	EVP_PKEY* key = PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
	BIO_free(bio);
	if (key == nullptr) {
		error = collectOpenSslError("failed to parse private key PEM");
		return false;
	}
	const bool ok = SSL_CTX_use_PrivateKey(ctx, key) == 1;
	EVP_PKEY_free(key);
	if (!ok) {
		error = collectOpenSslError("SSL_CTX_use_PrivateKey failed");
		return false;
	}
	return true;
}

std::vector<unsigned char> encodeAlpnWire(const std::vector<std::string>& protocols) {
	std::vector<unsigned char> wire;
	for (const std::string& proto : protocols) {
		if (proto.empty() || proto.size() > 255) continue;
		wire.push_back(static_cast<unsigned char>(proto.size()));
		wire.insert(wire.end(), proto.begin(), proto.end());
	}
	return wire;
}

} // namespace

struct TlsDevice::Impl {
	Elv::Io::Device& underlying;
	TlsRole role = TlsRole::Client;
	SSL_CTX* ctx = nullptr;
	SSL* ssl = nullptr;
	bool handshakeDone = false;
	bool eof = false;
	bool failed = false;
	std::string lastError;

	Impl(Elv::Io::Device& dev, const TlsConfig& config)
		: underlying(dev), role(config.role) {
		if (!underlying.isValid()) {
			failed = true;
			lastError = "underlying device is invalid";
			return;
		}
		const SSL_METHOD* method = role == TlsRole::Server
			? TLS_server_method() : TLS_client_method();
		ctx = SSL_CTX_new(method);
		if (ctx == nullptr) {
			failed = true;
			lastError = collectOpenSslError("SSL_CTX_new failed");
			return;
		}
		const int minProto = config.minVersion == TlsMinVersion::Tls13
			? TLS1_3_VERSION : TLS1_2_VERSION;
		if (SSL_CTX_set_min_proto_version(ctx, minProto) != 1) {
			failed = true;
			lastError = collectOpenSslError("SSL_CTX_set_min_proto_version failed");
			return;
		}

		// Trust store setup.
		const bool hasExplicitCa = !config.caFile.empty()
			|| !config.caDirectory.empty() || !config.caPem.empty();
		if (!config.caFile.empty() || !config.caDirectory.empty()) {
			if (SSL_CTX_load_verify_locations(ctx,
					config.caFile.empty() ? nullptr : config.caFile.c_str(),
					config.caDirectory.empty() ? nullptr : config.caDirectory.c_str()) != 1) {
				failed = true;
				lastError = collectOpenSslError("SSL_CTX_load_verify_locations failed");
				return;
			}
		}
		if (!config.caPem.empty() && !loadCaPem(ctx, config.caPem, lastError)) {
			failed = true;
			return;
		}
		if (!hasExplicitCa && config.useDefaultVerifyPaths && config.verifyPeer) {
			if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
				failed = true;
				lastError = collectOpenSslError("SSL_CTX_set_default_verify_paths failed");
				return;
			}
		}

		// Leaf certificate & private key setup.
		if (!config.certificatePem.empty()) {
			if (!loadCertificateChainPem(ctx, config.certificatePem, lastError)) {
				failed = true;
				return;
			}
		} else if (!config.certificateFile.empty()) {
			if (SSL_CTX_use_certificate_chain_file(ctx, config.certificateFile.c_str()) != 1) {
				failed = true;
				lastError = collectOpenSslError("SSL_CTX_use_certificate_chain_file failed");
				return;
			}
		}
		if (!config.privateKeyPem.empty()) {
			if (!loadPrivateKeyPem(ctx, config.privateKeyPem, lastError)) {
				failed = true;
				return;
			}
		} else if (!config.privateKeyFile.empty()) {
			if (SSL_CTX_use_PrivateKey_file(ctx, config.privateKeyFile.c_str(),
					SSL_FILETYPE_PEM) != 1) {
				failed = true;
				lastError = collectOpenSslError("SSL_CTX_use_PrivateKey_file failed");
				return;
			}
		}
		const bool hasCert = !config.certificatePem.empty() || !config.certificateFile.empty();
		const bool hasKey = !config.privateKeyPem.empty() || !config.privateKeyFile.empty();
		if (hasCert && hasKey && SSL_CTX_check_private_key(ctx) != 1) {
			failed = true;
			lastError = collectOpenSslError("certificate and private key do not match");
			return;
		}

		// Peer verification policy.
		if (config.verifyPeer) {
			const int mode = role == TlsRole::Server
				? (SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT)
				: SSL_VERIFY_PEER;
			SSL_CTX_set_verify(ctx, mode, nullptr);
		} else {
			SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
		}

		ssl = SSL_new(ctx);
		if (ssl == nullptr) {
			failed = true;
			lastError = collectOpenSslError("SSL_new failed");
			return;
		}

		// Client SNI and hostname / IP literal verification.
		if (role == TlsRole::Client && !config.serverName.empty()) {
			const bool ip = isIpLiteral(config.serverName);
			if (!ip) {
				(void)SSL_set_tlsext_host_name(ssl, config.serverName.c_str());
			}
			if (config.verifyPeer) {
				X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
				if (param != nullptr) {
					const int hostOk = ip
						? X509_VERIFY_PARAM_set1_ip_asc(param, config.serverName.c_str())
						: X509_VERIFY_PARAM_set1_host(param, config.serverName.c_str(),
							config.serverName.size());
					if (hostOk != 1) {
						failed = true;
						lastError = collectOpenSslError("failed to configure peer host verification");
						return;
					}
				}
			}
		}

		if (role == TlsRole::Client && !config.alpnProtocols.empty()) {
			const auto alpn = encodeAlpnWire(config.alpnProtocols);
			if (!alpn.empty()) {
				(void)SSL_set_alpn_protos(ssl, alpn.data(), static_cast<unsigned int>(alpn.size()));
			}
		}

		BIO_METHOD* bioMethod = getDeviceBioMethod();
		if (bioMethod == nullptr) {
			failed = true;
			lastError = "failed to create custom OpenSSL BIO_METHOD";
			return;
		}
		BIO* bio = BIO_new(bioMethod);
		if (bio == nullptr) {
			failed = true;
			lastError = collectOpenSslError("BIO_new failed");
			return;
		}
		BIO_set_data(bio, &underlying);
		SSL_set_bio(ssl, bio, bio); // SSL takes ownership of bio.
	}

	~Impl() {
		if (ssl != nullptr) {
			if (handshakeDone && !failed && underlying.isValid()) {
				(void)SSL_shutdown(ssl);
			}
			SSL_free(ssl);
			ssl = nullptr;
		}
		if (ctx != nullptr) {
			SSL_CTX_free(ctx);
			ctx = nullptr;
		}
	}
};

TlsDevice::TlsDevice(Elv::Io::Device& underlying, const TlsConfig& config, bool autoHandshake)
	: impl_(new Impl(underlying, config)) {
	if (autoHandshake && !impl_->failed) {
		(void)handshake();
	}
}

TlsDevice::~TlsDevice() {
	delete impl_;
}

TlsDevice::TlsDevice(TlsDevice&& other) noexcept
	: impl_(other.impl_) {
	other.impl_ = nullptr;
}

TlsDevice& TlsDevice::operator=(TlsDevice&& other) noexcept {
	if (this != &other) {
		delete impl_;
		impl_ = other.impl_;
		other.impl_ = nullptr;
	}
	return *this;
}

bool TlsDevice::handshake() {
	if (impl_ == nullptr || impl_->ssl == nullptr || impl_->failed) return false;
	if (impl_->handshakeDone) return true;
	ERR_clear_error();
	const int result = impl_->role == TlsRole::Server
		? SSL_accept(impl_->ssl)
		: SSL_connect(impl_->ssl);
	if (result == 1) {
		impl_->handshakeDone = true;
		impl_->lastError.clear();
		return true;
	}
	impl_->failed = true;
	const int sslErr = SSL_get_error(impl_->ssl, result);
	if (sslErr == SSL_ERROR_SSL || sslErr == SSL_ERROR_SYSCALL) {
		impl_->lastError = collectOpenSslError("TLS handshake failed");
	} else {
		impl_->lastError = "TLS handshake did not complete";
	}
	return false;
}

bool TlsDevice::handshakeComplete() const noexcept {
	return impl_ != nullptr && impl_->handshakeDone;
}

bool TlsDevice::peerVerified() const noexcept {
	if (impl_ == nullptr || impl_->ssl == nullptr || !impl_->handshakeDone) return false;
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
	X509* cert = SSL_get1_peer_certificate(impl_->ssl);
#else
	X509* cert = SSL_get_peer_certificate(impl_->ssl);
#endif
	const bool hasCert = cert != nullptr;
	if (cert != nullptr) X509_free(cert);
	return hasCert && SSL_get_verify_result(impl_->ssl) == X509_V_OK;
}

std::string TlsDevice::cipherName() const {
	if (impl_ == nullptr || impl_->ssl == nullptr || !impl_->handshakeDone) return {};
	const char* name = SSL_get_cipher_name(impl_->ssl);
	return name != nullptr ? std::string(name) : std::string {};
}

std::string TlsDevice::protocolVersion() const {
	if (impl_ == nullptr || impl_->ssl == nullptr || !impl_->handshakeDone) return {};
	const char* version = SSL_get_version(impl_->ssl);
	return version != nullptr ? std::string(version) : std::string {};
}

const std::string& TlsDevice::lastError() const noexcept {
	static const std::string empty;
	return impl_ != nullptr ? impl_->lastError : empty;
}

std::size_t TlsDevice::read(void* buffer, std::size_t size, std::size_t count) {
	if (!isValid() || buffer == nullptr || size == 0 || count == 0 || impl_->eof) return 0;
	if (count > static_cast<std::size_t>(std::numeric_limits<int>::max()) / size) return 0;
	const std::size_t totalBytes = size * count;
	auto* out = static_cast<char*>(buffer);
	std::size_t offset = 0;

	// For byte-oriented streaming (size == 1), return after one SSL_read call so callers
	// receive data as soon as it arrives instead of blocking to fill the whole scratch buffer.
	while (offset < totalBytes) {
		const int want = static_cast<int>(totalBytes - offset);
		const int got = SSL_read(impl_->ssl, out + offset, want);
		if (got > 0) {
			offset += static_cast<std::size_t>(got);
			if (size == 1 || offset % size == 0) break;
			continue;
		}
		const int sslErr = SSL_get_error(impl_->ssl, got);
		if (sslErr == SSL_ERROR_ZERO_RETURN) {
			impl_->eof = true;
			break;
		}
		if (sslErr == SSL_ERROR_SYSCALL && got == 0) {
			impl_->eof = true;
			break;
		}
		impl_->failed = true;
		impl_->lastError = collectOpenSslError("SSL_read failed");
		break;
	}
	return offset / size;
}

std::size_t TlsDevice::write(const void* buffer, std::size_t size, std::size_t count) {
	if (!isValid() || buffer == nullptr || size == 0 || count == 0) return 0;
	if (count > static_cast<std::size_t>(std::numeric_limits<int>::max()) / size) return 0;
	const std::size_t totalBytes = size * count;
	const auto* in = static_cast<const char*>(buffer);
	std::size_t offset = 0;

	while (offset < totalBytes) {
		const int chunk = static_cast<int>(std::min<std::size_t>(
			totalBytes - offset, static_cast<std::size_t>(std::numeric_limits<int>::max())));
		const int sent = SSL_write(impl_->ssl, in + offset, chunk);
		if (sent <= 0) {
			impl_->failed = true;
			impl_->lastError = collectOpenSslError("SSL_write failed");
			break;
		}
		offset += static_cast<std::size_t>(sent);
	}
	return offset / size;
}

int TlsDevice::seek(long, Elv::Io::SeekOrigin) { return -1; }
long TlsDevice::tell() { return -1; }
std::size_t TlsDevice::size() { return 0; }
bool TlsDevice::eof() { return impl_ == nullptr || impl_->eof; }
Elv::Io::Mode TlsDevice::getMode() const { return Elv::Io::Mode::READ_WRITE; }
bool TlsDevice::flush() { return impl_ != nullptr && impl_->underlying.flush(); }

bool TlsDevice::isValid() const {
	return impl_ != nullptr && impl_->ssl != nullptr && impl_->handshakeDone && !impl_->failed;
}

} // namespace Io
} // namespace Euph
