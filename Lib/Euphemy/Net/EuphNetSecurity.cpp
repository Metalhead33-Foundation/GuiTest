#include "EuphNetSecurity.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/opensslv.h>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace Euph {
namespace Net {

namespace {

constexpr std::uint64_t ReplayWindowWidth = 64;

const EVP_CIPHER* resolveCipher(AeadCipher cipher) noexcept {
	switch (cipher) {
	case AeadCipher::ChaCha20Poly1305: return EVP_chacha20_poly1305();
	case AeadCipher::Aes256Gcm: return EVP_aes_256_gcm();
	default: return nullptr;
	}
}

bool validCipherId(std::uint8_t value) noexcept {
	return value == static_cast<std::uint8_t>(AeadCipher::ChaCha20Poly1305)
		|| value == static_cast<std::uint8_t>(AeadCipher::Aes256Gcm);
}

void buildNonce(const std::array<std::byte, AeadSaltBytes>& salt, std::uint64_t sequence,
	std::array<std::byte, AeadNonceBytes>& nonce) {
	Euph::Io::StaticBufferWrapper device(nonce.data(), nonce.size());
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::StaticBufferWrapper> stream(device);
	stream << salt << sequence;
}

void encodeHeader(AeadCipher cipher, std::uint16_t keyId, std::uint64_t sequence,
	std::array<std::byte, AeadHeaderBytes>& header) {
	const std::uint8_t version = AeadHeaderVersion;
	const std::uint8_t cipherByte = static_cast<std::uint8_t>(cipher);
	const std::uint16_t reserved = 0;
	Euph::Io::StaticBufferWrapper device(header.data(), header.size());
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::StaticBufferWrapper> stream(device);
	stream << AeadHeaderMagic << version << cipherByte << keyId << reserved << sequence;
}

struct DecodedHeader {
	std::uint16_t magic = 0;
	std::uint8_t version = 0;
	std::uint8_t cipher = 0;
	std::uint16_t keyId = 0;
	std::uint16_t reserved = 0;
	std::uint64_t sequence = 0;
};

bool decodeHeader(std::span<const std::byte> bytes, DecodedHeader& header) {
	if (bytes.size() < AeadHeaderBytes) return false;
	Euph::Io::ConstBufferDevice device(bytes.subspan(0, AeadHeaderBytes));
	Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::ConstBufferDevice> stream(device);
	stream >> header.magic >> header.version >> header.cipher
		>> header.keyId >> header.reserved >> header.sequence;
	return true;
}

bool feedAad(EVP_CIPHER_CTX* ctx, bool encrypt, std::span<const std::byte> aad) {
	if (aad.empty()) return true;
	int outLen = 0;
	const int len = static_cast<int>(aad.size());
	if (encrypt) {
		return EVP_EncryptUpdate(ctx, nullptr, &outLen,
			reinterpret_cast<const unsigned char*>(aad.data()), len) == 1;
	}
	return EVP_DecryptUpdate(ctx, nullptr, &outLen,
		reinterpret_cast<const unsigned char*>(aad.data()), len) == 1;
}

struct EndpointState {
	AeadDirectionalKeys keys {};
	bool hasExplicitKeys = false;
	std::uint64_t nextSendSequence = 1;
	ReplayWindow replayWindow;
};

struct UdpPolicyState {
	std::mutex mutex;
	AeadDirectionalKeys keys {};
	bool enableReplayProtection = true;
	std::uint64_t nextSendSequence = 1;
	ReplayWindow replayWindow;
};

} // namespace

// ---------------------------------------------------------------------------
// ReplayWindow
// ---------------------------------------------------------------------------

bool ReplayWindow::check(std::uint64_t sequence) const noexcept {
	if (!initialized_) return true;
	if (sequence > highest_) return true;
	const std::uint64_t delta = highest_ - sequence;
	if (delta >= ReplayWindowWidth) return false;
	return (bitmap_ & (std::uint64_t { 1 } << delta)) == 0;
}

bool ReplayWindow::accept(std::uint64_t sequence) noexcept {
	if (!initialized_) {
		highest_ = sequence;
		bitmap_ = 1;
		initialized_ = true;
		return true;
	}
	if (sequence > highest_) {
		const std::uint64_t shift = sequence - highest_;
		if (shift >= ReplayWindowWidth) {
			bitmap_ = 1;
		} else {
			bitmap_ = (bitmap_ << shift) | std::uint64_t { 1 };
		}
		highest_ = sequence;
		return true;
	}
	const std::uint64_t delta = highest_ - sequence;
	if (delta >= ReplayWindowWidth) return false;
	const std::uint64_t mask = std::uint64_t { 1 } << delta;
	if ((bitmap_ & mask) != 0) return false;
	bitmap_ |= mask;
	return true;
}

void ReplayWindow::reset() noexcept {
	highest_ = 0;
	bitmap_ = 0;
	initialized_ = false;
}

// ---------------------------------------------------------------------------
// X25519 + HKDF-SHA256
// ---------------------------------------------------------------------------

X25519KeyPair::~X25519KeyPair() {
	OPENSSL_cleanse(privateKey.data(), privateKey.size());
}

std::optional<X25519KeyPair> generateX25519KeyPair() {
	EVP_PKEY_CTX* kctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr);
	if (kctx == nullptr) return std::nullopt;
	EVP_PKEY* pkey = nullptr;
	const bool generated = EVP_PKEY_keygen_init(kctx) == 1
		&& EVP_PKEY_keygen(kctx, &pkey) == 1;
	EVP_PKEY_CTX_free(kctx);
	if (!generated || pkey == nullptr) return std::nullopt;

	X25519KeyPair pair;
	std::size_t privLen = pair.privateKey.size();
	std::size_t pubLen = pair.publicKey.size();
	const bool ok = EVP_PKEY_get_raw_private_key(pkey,
			reinterpret_cast<unsigned char*>(pair.privateKey.data()), &privLen) == 1
		&& EVP_PKEY_get_raw_public_key(pkey,
			reinterpret_cast<unsigned char*>(pair.publicKey.data()), &pubLen) == 1
		&& privLen == X25519KeyBytes && pubLen == X25519KeyBytes;
	EVP_PKEY_free(pkey);
	if (!ok) return std::nullopt;
	return pair;
}

std::optional<std::array<std::byte, X25519KeyBytes>> computeX25519SharedSecret(
	std::span<const std::byte, X25519KeyBytes> localPrivateKey,
	std::span<const std::byte, X25519KeyBytes> remotePublicKey) {
	EVP_PKEY* local = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr,
		reinterpret_cast<const unsigned char*>(localPrivateKey.data()), localPrivateKey.size());
	EVP_PKEY* remote = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr,
		reinterpret_cast<const unsigned char*>(remotePublicKey.data()), remotePublicKey.size());
	if (local == nullptr || remote == nullptr) {
		if (local != nullptr) EVP_PKEY_free(local);
		if (remote != nullptr) EVP_PKEY_free(remote);
		return std::nullopt;
	}

	std::array<std::byte, X25519KeyBytes> secret {};
	EVP_PKEY_CTX* dctx = EVP_PKEY_CTX_new(local, nullptr);
	std::size_t secretLen = secret.size();
	const bool ok = dctx != nullptr
		&& EVP_PKEY_derive_init(dctx) == 1
		&& EVP_PKEY_derive_set_peer(dctx, remote) == 1
		&& EVP_PKEY_derive(dctx, reinterpret_cast<unsigned char*>(secret.data()), &secretLen) == 1
		&& secretLen == X25519KeyBytes;

	if (dctx != nullptr) EVP_PKEY_CTX_free(dctx);
	EVP_PKEY_free(local);
	EVP_PKEY_free(remote);
	if (!ok) {
		OPENSSL_cleanse(secret.data(), secret.size());
		return std::nullopt;
	}
	return secret;
}

std::optional<std::vector<std::byte>> hkdfSha256(
	std::span<const std::byte> ikm, std::span<const std::byte> salt,
	std::span<const std::byte> info, std::size_t outputLength) {
	if (ikm.empty() || outputLength == 0) return std::nullopt;
	std::vector<std::byte> output(outputLength);

#if OPENSSL_VERSION_NUMBER >= 0x30000000L
	EVP_KDF* kdf = EVP_KDF_fetch(nullptr, "HKDF", nullptr);
	if (kdf == nullptr) return std::nullopt;
	EVP_KDF_CTX* kctx = EVP_KDF_CTX_new(kdf);
	EVP_KDF_free(kdf);
	if (kctx == nullptr) return std::nullopt;

	char digestName[] = "SHA256";
	OSSL_PARAM params[5];
	std::size_t idx = 0;
	params[idx++] = OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digestName, 0);
	params[idx++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY,
		const_cast<std::byte*>(ikm.data()), ikm.size());
	if (!salt.empty()) {
		params[idx++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT,
			const_cast<std::byte*>(salt.data()), salt.size());
	}
	if (!info.empty()) {
		params[idx++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO,
			const_cast<std::byte*>(info.data()), info.size());
	}
	params[idx] = OSSL_PARAM_construct_end();

	const bool ok = EVP_KDF_derive(kctx,
		reinterpret_cast<unsigned char*>(output.data()), output.size(), params) == 1;
	EVP_KDF_CTX_free(kctx);
#else
	EVP_PKEY_CTX* pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
	if (pctx == nullptr) return std::nullopt;
	std::size_t outLen = output.size();
	bool ok = EVP_PKEY_derive_init(pctx) == 1
		&& EVP_PKEY_CTX_set_hkdf_md(pctx, EVP_sha256()) == 1
		&& EVP_PKEY_CTX_set1_hkdf_key(pctx,
			reinterpret_cast<const unsigned char*>(ikm.data()), static_cast<int>(ikm.size())) == 1;
	if (ok && !salt.empty()) {
		ok = EVP_PKEY_CTX_set1_hkdf_salt(pctx,
			reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size())) == 1;
	}
	if (ok && !info.empty()) {
		ok = EVP_PKEY_CTX_add1_hkdf_info(pctx,
			reinterpret_cast<const unsigned char*>(info.data()), static_cast<int>(info.size())) == 1;
	}
	ok = ok && EVP_PKEY_derive(pctx,
		reinterpret_cast<unsigned char*>(output.data()), &outLen) == 1 && outLen == output.size();
	EVP_PKEY_CTX_free(pctx);
#endif
	if (!ok) {
		OPENSSL_cleanse(output.data(), output.size());
		return std::nullopt;
	}
	return output;
}

// ---------------------------------------------------------------------------
// Key derivation
// ---------------------------------------------------------------------------

std::optional<AeadKeyMaterial> AeadKeyMaterial::derive(
	std::span<const std::byte> secret, std::span<const std::byte> salt,
	std::string_view label, AeadCipher cipher, std::uint16_t keyId) {
	if (resolveCipher(cipher) == nullptr) return std::nullopt;
	const std::span<const std::byte> info(
		reinterpret_cast<const std::byte*>(label.data()), label.size());
	const auto derived = hkdfSha256(secret, salt, info, AeadKeyBytes + AeadSaltBytes);
	if (!derived.has_value()) return std::nullopt;

	AeadKeyMaterial material;
	material.cipher = cipher;
	material.keyId = keyId;
	std::copy_n(derived->data(), AeadKeyBytes, material.key.data());
	std::copy_n(derived->data() + AeadKeyBytes, AeadSaltBytes, material.nonceSalt.data());
	return material;
}

std::optional<AeadDirectionalKeys> AeadDirectionalKeys::derivePair(
	std::span<const std::byte> sharedSecret, std::span<const std::byte> salt,
	bool initiator, AeadCipher cipher, std::uint16_t keyId) {
	const auto c2s = AeadKeyMaterial::derive(sharedSecret, salt, "mhlib-net-c2s-v1", cipher, keyId);
	const auto s2c = AeadKeyMaterial::derive(sharedSecret, salt, "mhlib-net-s2c-v1", cipher, keyId);
	if (!c2s.has_value() || !s2c.has_value()) return std::nullopt;
	if (initiator) return AeadDirectionalKeys { *c2s, *s2c };
	return AeadDirectionalKeys { *s2c, *c2s };
}

// ---------------------------------------------------------------------------
// Stateless AEAD framing
// ---------------------------------------------------------------------------

bool sealAeadDatagram(const AeadKeyMaterial& key, std::uint64_t sequence,
	std::span<const std::byte> plaintext, std::vector<std::byte>& output,
	std::span<const std::byte> associatedData) {
	output.clear();
	const EVP_CIPHER* cipher = resolveCipher(key.cipher);
	if (cipher == nullptr) return false;
	if (plaintext.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;
	if (associatedData.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;

	std::array<std::byte, AeadHeaderBytes> header {};
	encodeHeader(key.cipher, key.keyId, sequence, header);
	std::array<std::byte, AeadNonceBytes> nonce {};
	buildNonce(key.nonceSalt, sequence, nonce);

	output.resize(AeadHeaderBytes + plaintext.size() + AeadTagBytes);
	std::copy_n(header.data(), AeadHeaderBytes, output.data());

	EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
	if (ctx == nullptr) {
		output.clear();
		return false;
	}

	int written = 0;
	int finalBytes = 0;
	std::byte* cipherOut = output.data() + AeadHeaderBytes;
	std::byte* tagOut = cipherOut + plaintext.size();

	bool ok = EVP_EncryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN,
			static_cast<int>(nonce.size()), nullptr) == 1
		&& EVP_EncryptInit_ex(ctx, nullptr, nullptr,
			reinterpret_cast<const unsigned char*>(key.key.data()),
			reinterpret_cast<const unsigned char*>(nonce.data())) == 1
		&& feedAad(ctx, true, header)
		&& feedAad(ctx, true, associatedData);

	if (ok && !plaintext.empty()) {
		ok = EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char*>(cipherOut), &written,
			reinterpret_cast<const unsigned char*>(plaintext.data()),
			static_cast<int>(plaintext.size())) == 1;
	}
	ok = ok
		&& EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(cipherOut) + written,
			&finalBytes) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG,
			static_cast<int>(AeadTagBytes), reinterpret_cast<unsigned char*>(tagOut)) == 1
		&& static_cast<std::size_t>(written + finalBytes) == plaintext.size();

	EVP_CIPHER_CTX_free(ctx);
	if (!ok) {
		output.clear();
		return false;
	}
	return true;
}

bool openAeadDatagram(const AeadKeyMaterial& key, std::span<const std::byte> ciphertext,
	std::vector<std::byte>& plaintext, std::uint64_t& sequenceOut,
	std::span<const std::byte> associatedData) {
	plaintext.clear();
	const EVP_CIPHER* cipher = resolveCipher(key.cipher);
	if (cipher == nullptr) return false;
	if (ciphertext.size() < AeadOverheadBytes) return false;
	if (associatedData.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;

	DecodedHeader header {};
	if (!decodeHeader(ciphertext, header)) return false;
	if (header.magic != AeadHeaderMagic || header.version != AeadHeaderVersion) return false;
	if (!validCipherId(header.cipher) || header.cipher != static_cast<std::uint8_t>(key.cipher)) return false;
	if (header.keyId != key.keyId || header.reserved != 0) return false;

	const std::size_t payloadSize = ciphertext.size() - AeadOverheadBytes;
	if (payloadSize > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;

	std::array<std::byte, AeadNonceBytes> nonce {};
	buildNonce(key.nonceSalt, header.sequence, nonce);

	const std::span<const std::byte> headerBytes = ciphertext.subspan(0, AeadHeaderBytes);
	const std::span<const std::byte> payloadBytes = ciphertext.subspan(AeadHeaderBytes, payloadSize);
	const std::span<const std::byte> tagBytes = ciphertext.subspan(AeadHeaderBytes + payloadSize, AeadTagBytes);

	std::vector<std::byte> candidate(payloadSize);
	EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
	if (ctx == nullptr) return false;

	int written = 0;
	int finalBytes = 0;
	bool ok = EVP_DecryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN,
			static_cast<int>(nonce.size()), nullptr) == 1
		&& EVP_DecryptInit_ex(ctx, nullptr, nullptr,
			reinterpret_cast<const unsigned char*>(key.key.data()),
			reinterpret_cast<const unsigned char*>(nonce.data())) == 1
		&& feedAad(ctx, false, headerBytes)
		&& feedAad(ctx, false, associatedData);

	if (ok && payloadSize != 0) {
		ok = EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char*>(candidate.data()), &written,
			reinterpret_cast<const unsigned char*>(payloadBytes.data()),
			static_cast<int>(payloadSize)) == 1;
	}
	ok = ok
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG,
			static_cast<int>(AeadTagBytes), const_cast<std::byte*>(tagBytes.data())) == 1
		&& EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(candidate.data()) + written,
			&finalBytes) == 1
		&& static_cast<std::size_t>(written + finalBytes) == payloadSize;

	EVP_CIPHER_CTX_free(ctx);
	if (!ok) {
		OPENSSL_cleanse(candidate.data(), candidate.size());
		return false;
	}
	plaintext = std::move(candidate);
	sequenceOut = header.sequence;
	return true;
}

// ---------------------------------------------------------------------------
// AeadSessionSecurity
// ---------------------------------------------------------------------------

struct AeadSessionSecurity::Impl {
	std::mutex mutex;
	AeadSessionSecurityConfig config {};
	std::unordered_map<Elv::Net::Endpoint, EndpointState, Elv::Net::EndpointHash> endpoints;

	explicit Impl(AeadSessionSecurityConfig cfg) : config(std::move(cfg)) {}

	EndpointState* findOrCreate(const Elv::Net::Endpoint& endpoint) {
		auto it = endpoints.find(endpoint);
		if (it != endpoints.end()) return &it->second;
		if (!config.defaultKeys.has_value()) return nullptr;
		EndpointState state;
		state.keys = *config.defaultKeys;
		state.hasExplicitKeys = false;
		auto [inserted, ok] = endpoints.emplace(endpoint, std::move(state));
		(void)ok;
		return &inserted->second;
	}
};

AeadSessionSecurity::AeadSessionSecurity(AeadSessionSecurityConfig config)
	: impl_(new Impl(std::move(config))) {}

AeadSessionSecurity::~AeadSessionSecurity() {
	delete impl_;
}

AeadSessionSecurity::AeadSessionSecurity(AeadSessionSecurity&& other) noexcept
	: impl_(other.impl_) {
	other.impl_ = nullptr;
}

AeadSessionSecurity& AeadSessionSecurity::operator=(AeadSessionSecurity&& other) noexcept {
	if (this != &other) {
		delete impl_;
		impl_ = other.impl_;
		other.impl_ = nullptr;
	}
	return *this;
}

void AeadSessionSecurity::setEndpointKeys(const Elv::Net::Endpoint& endpoint,
	const AeadDirectionalKeys& keys) {
	if (impl_ == nullptr) return;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	EndpointState state;
	state.keys = keys;
	state.hasExplicitKeys = true;
	state.nextSendSequence = 1;
	impl_->endpoints[endpoint] = std::move(state);
}

void AeadSessionSecurity::removeEndpointKeys(const Elv::Net::Endpoint& endpoint) {
	if (impl_ == nullptr) return;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	impl_->endpoints.erase(endpoint);
}

bool AeadSessionSecurity::authenticate(Elv::Net::PeerId peer, const Elv::Net::Endpoint& endpoint,
	Elv::Net::TimePoint now) {
	if (impl_ == nullptr) return false;
	try {
		std::function<bool(Elv::Net::PeerId, const Elv::Net::Endpoint&, Elv::Net::TimePoint)> auth;
		{
			std::lock_guard<std::mutex> lock(impl_->mutex);
			auth = impl_->config.authorizer;
		}
		if (auth) return auth(peer, endpoint, now);
		return true;
	} catch (...) {
		return false;
	}
}

Elv::Net::NetError AeadSessionSecurity::seal(Elv::Net::PeerId peer,
	const Elv::Net::Endpoint& destination, std::span<const std::byte> plaintext,
	std::vector<std::byte>& output) {
	(void)peer;
	if (impl_ == nullptr) return Elv::Net::NetError::ProtocolError;
	try {
		std::lock_guard<std::mutex> lock(impl_->mutex);
		EndpointState* state = impl_->findOrCreate(destination);
		if (state == nullptr) return Elv::Net::NetError::Unauthorized;
		if (state->nextSendSequence == std::numeric_limits<std::uint64_t>::max()) {
			return Elv::Net::NetError::ResourceExhausted;
		}
		const std::uint64_t sequence = state->nextSendSequence++;
		if (!sealAeadDatagram(state->keys.sendKey, sequence, plaintext, output)) {
			return Elv::Net::NetError::ProtocolError;
		}
		return Elv::Net::NetError::None;
	} catch (...) {
		return Elv::Net::NetError::ProtocolError;
	}
}

Elv::Net::NetError AeadSessionSecurity::open(const Elv::Net::Endpoint& source,
	std::span<const std::byte> ciphertext, std::vector<std::byte>& plaintext) {
	if (impl_ == nullptr) return Elv::Net::NetError::ProtocolError;
	try {
		std::lock_guard<std::mutex> lock(impl_->mutex);
		EndpointState* state = impl_->findOrCreate(source);
		if (state == nullptr) return Elv::Net::NetError::Unauthorized;
		std::uint64_t sequence = 0;
		// Verify the AEAD tag BEFORE consulting or updating the replay window so forged
		// packets with arbitrary high sequence numbers cannot poison replay tracking.
		if (!openAeadDatagram(state->keys.receiveKey, ciphertext, plaintext, sequence)) {
			return Elv::Net::NetError::Unauthorized;
		}
		if (impl_->config.enableReplayProtection && !state->replayWindow.accept(sequence)) {
			plaintext.clear();
			return Elv::Net::NetError::ProtocolError;
		}
		return Elv::Net::NetError::None;
	} catch (...) {
		plaintext.clear();
		return Elv::Net::NetError::ProtocolError;
	}
}

void AeadSessionSecurity::onPeerRemoved(Elv::Net::PeerId peer, const Elv::Net::Endpoint& endpoint) {
	(void)peer;
	if (impl_ == nullptr) return;
	try {
		std::lock_guard<std::mutex> lock(impl_->mutex);
		auto it = impl_->endpoints.find(endpoint);
		if (it == impl_->endpoints.end()) return;
		if (!it->second.hasExplicitKeys) {
			impl_->endpoints.erase(it);
		} else {
			it->second.replayWindow.reset();
			it->second.nextSendSequence = 1;
		}
	} catch (...) {
		// Cleanup is best-effort.
	}
}

// ---------------------------------------------------------------------------
// UdpSecurityPolicy factory
// ---------------------------------------------------------------------------

UdpSecurityPolicy makeAeadUdpSecurityPolicy(AeadDirectionalKeys keys,
	bool enableReplayProtection, std::function<bool(UdpTransport&)> handshake) {
	auto state = std::make_shared<UdpPolicyState>();
	state->keys = std::move(keys);
	state->enableReplayProtection = enableReplayProtection;

	UdpSecurityPolicy policy;
	policy.handshake = std::move(handshake);
	policy.seal = [state](std::span<const std::byte> plaintext) -> std::vector<std::byte> {
		std::vector<std::byte> output;
		std::lock_guard<std::mutex> lock(state->mutex);
		if (state->nextSendSequence == std::numeric_limits<std::uint64_t>::max()) return {};
		const std::uint64_t sequence = state->nextSendSequence++;
		if (!sealAeadDatagram(state->keys.sendKey, sequence, plaintext, output)) return {};
		return output;
	};
	policy.open = [state](std::span<const std::byte> ciphertext) -> std::optional<std::vector<std::byte>> {
		std::vector<std::byte> plaintext;
		std::uint64_t sequence = 0;
		std::lock_guard<std::mutex> lock(state->mutex);
		if (!openAeadDatagram(state->keys.receiveKey, ciphertext, plaintext, sequence)) {
			return std::nullopt;
		}
		if (state->enableReplayProtection && !state->replayWindow.accept(sequence)) {
			return std::nullopt;
		}
		return plaintext;
	};
	return policy;
}

} // namespace Net
} // namespace Euph
