#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphRandomDevice.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <openssl/evp.h>
#include <zstd.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace Euph {
namespace Io {

namespace {

using PackageStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;

bool writeAll(Elv::Io::Device& device, std::span<const std::byte> bytes)
{
	if (bytes.empty())
		return true;
	return device.write(bytes.data(), 1, bytes.size()) == bytes.size();
}

std::uint64_t pathHashOf(std::string_view path)
{
	return Elv::Util::fnv1a64(std::span<const std::byte>(
			reinterpret_cast<const std::byte*>(path.data()), path.size()));
}

/// @brief The 12-byte AEAD nonce: `salt[0..4]` then the chunk's u64 table index, big-endian.
std::array<std::byte, PackageArchiveNonceBytes> nonceOf(
		const std::array<std::byte, PackageArchiveSaltBytes>& salt, std::uint64_t index)
{
	std::array<std::byte, PackageArchiveNonceBytes> nonce {};
	for (std::size_t at = 0; at < 4u; ++at)
		nonce[at] = salt[at];
	for (std::size_t at = 0; at < 8u; ++at)
		nonce[4u + at] = static_cast<std::byte>((index >> (56u - 8u * at)) & 0xFFu);
	return nonce;
}

/// @brief Rejects a path that is not already normalised (`a/b/c.png`); the writer never rewrites one.
bool isNormalisedPath(std::string_view path)
{
	if (path.empty() || path.front() == '/' || path.back() == '/')
		return false;
	std::size_t start = 0;
	while (start <= path.size()) {
		const std::size_t slash = path.find('/', start);
		const std::string_view part = path.substr(start,
				slash == std::string_view::npos ? std::string_view::npos : slash - start);
		if (part.empty() || part == "." || part == "..")
			return false;
		if (slash == std::string_view::npos)
			break;
		start = slash + 1;
	}
	return true;
}

std::string describe(std::string_view what, std::uint64_t value)
{
	return std::string(what) + " " + std::to_string(value);
}

/// @brief ChaCha20-Poly1305 over one block; the 16-byte tag is appended to @p sealed.
bool sealBlock(const std::array<std::byte, PackageArchiveKeyBytes>& key,
		const std::array<std::byte, PackageArchiveNonceBytes>& nonce,
		std::span<const std::byte> plain, std::span<std::byte> sealed)
{
	EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
	if (context == nullptr)
		return false;
	int written = 0;
	int finalBytes = 0;
	bool ok = EVP_EncryptInit_ex(context, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_AEAD_SET_IVLEN,
				   static_cast<int>(nonce.size()), nullptr) == 1
		&& EVP_EncryptInit_ex(context, nullptr, nullptr,
				   reinterpret_cast<const unsigned char*>(key.data()),
				   reinterpret_cast<const unsigned char*>(nonce.data())) == 1
		&& EVP_EncryptUpdate(context, reinterpret_cast<unsigned char*>(sealed.data()), &written,
				   reinterpret_cast<const unsigned char*>(plain.data()),
				   static_cast<int>(plain.size())) == 1
		&& EVP_EncryptFinal_ex(context, reinterpret_cast<unsigned char*>(sealed.data()) + written,
				   &finalBytes) == 1
		&& EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_AEAD_GET_TAG,
				   static_cast<int>(PackageArchiveTagBytes),
				   reinterpret_cast<unsigned char*>(sealed.data() + written + finalBytes)) == 1;
	EVP_CIPHER_CTX_free(context);
	return ok && std::size_t(written + finalBytes + PackageArchiveTagBytes) == sealed.size();
}

/// @brief Opens one sealed block; @p sealed carries the 16-byte tag at its end.
bool openBlock(const std::array<std::byte, PackageArchiveKeyBytes>& key,
		const std::array<std::byte, PackageArchiveNonceBytes>& nonce,
		std::span<const std::byte> sealed, std::span<std::byte> plain)
{
	if (sealed.size() < PackageArchiveTagBytes)
		return false;
	const std::size_t cipherBytes = sealed.size() - PackageArchiveTagBytes;
	if (plain.size() != cipherBytes)
		return false;
	EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
	if (context == nullptr)
		return false;
	int written = 0;
	int finalBytes = 0;
	bool ok = EVP_DecryptInit_ex(context, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_AEAD_SET_IVLEN,
				   static_cast<int>(nonce.size()), nullptr) == 1
		&& EVP_DecryptInit_ex(context, nullptr, nullptr,
				   reinterpret_cast<const unsigned char*>(key.data()),
				   reinterpret_cast<const unsigned char*>(nonce.data())) == 1
		&& EVP_DecryptUpdate(context, reinterpret_cast<unsigned char*>(plain.data()), &written,
				   reinterpret_cast<const unsigned char*>(sealed.data()),
				   static_cast<int>(cipherBytes)) == 1
		&& EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_AEAD_SET_TAG,
				   static_cast<int>(PackageArchiveTagBytes),
				   const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(
						   sealed.data() + cipherBytes))) == 1
		&& EVP_DecryptFinal_ex(context, reinterpret_cast<unsigned char*>(plain.data()) + written,
				   &finalBytes) == 1;
	EVP_CIPHER_CTX_free(context);
	return ok && std::size_t(written + finalBytes) == plain.size();
}

/// @brief Decompresses (or copies, when stored raw) one plain chunk block.
PackageArchiveStatus decodeBlock(std::span<const std::byte> stored, bool storedRaw,
		std::span<std::byte> out, std::string* message)
{
	if (stored.empty()) {
		if (message != nullptr)
			*message = "a chunk length of zero";
		return PackageArchiveStatus::BadChunk;
	}
	if (storedRaw) {
		if (stored.size() != out.size()) {
			if (message != nullptr)
				*message = "raw chunk holds " + std::to_string(stored.size()) + " of "
					+ std::to_string(out.size()) + " bytes";
			return PackageArchiveStatus::BadChunk;
		}
		std::memcpy(out.data(), stored.data(), out.size());
		return PackageArchiveStatus::Ok;
	}
	ZSTD_DCtx* context = ZSTD_createDCtx();
	if (context == nullptr) {
		if (message != nullptr)
			*message = "no Zstd decoder context";
		return PackageArchiveStatus::DeviceError;
	}
	const std::size_t got = ZSTD_decompressDCtx(context, out.data(), out.size(), stored.data(),
			stored.size());
	ZSTD_freeDCtx(context);
	if (ZSTD_isError(got)) {
		if (message != nullptr)
			*message = std::string("chunk does not decode: ") + ZSTD_getErrorName(got);
		return PackageArchiveStatus::BadChunk;
	}
	if (got != out.size()) {
		if (message != nullptr)
			*message = "chunk decodes to " + std::to_string(got) + " of " + std::to_string(out.size())
				+ " bytes";
		return PackageArchiveStatus::BadChunk;
	}
	return PackageArchiveStatus::Ok;
}

} // namespace

std::string_view packageArchiveStatusName(PackageArchiveStatus status) noexcept
{
	switch (status) {
	case PackageArchiveStatus::Ok:
		return "ok";
	case PackageArchiveStatus::DeviceError:
		return "device-error";
	case PackageArchiveStatus::BadMagic:
		return "bad-magic";
	case PackageArchiveStatus::UnsupportedVersion:
		return "unsupported-version";
	case PackageArchiveStatus::BadLayout:
		return "bad-layout";
	case PackageArchiveStatus::Truncated:
		return "truncated";
	case PackageArchiveStatus::BadChunk:
		return "bad-chunk";
	case PackageArchiveStatus::KeyRequired:
		return "key-required";
	}
	return "unknown";
}

std::uint64_t PackageArchiveDeviceSource::length() const noexcept
{
	if (device_ == nullptr || !device_->isValid())
		return 0;
	return static_cast<std::uint64_t>(device_->size());
}

bool PackageArchiveDeviceSource::readAt(std::uint64_t offset, void* data, std::size_t bytes)
{
	if (device_ == nullptr || !device_->isValid() || bytes == 0)
		return bytes == 0;
	if (offset > static_cast<std::uint64_t>(std::numeric_limits<long>::max()))
		return false;
	if (device_->seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET) != 0)
		return false;
	return device_->read(data, 1, bytes) == bytes;
}

PackageArchiveStatus packageArchiveDecodeChunk(PackageArchiveSource& source, std::uint64_t offset,
		std::uint32_t length, bool storedRaw, std::span<std::byte> out, std::string* message)
{
	if (length == 0) {
		if (message != nullptr)
			*message = "a chunk length of zero";
		return PackageArchiveStatus::BadChunk;
	}
	std::vector<std::byte> stored(length);
	if (!source.readAt(offset, stored.data(), stored.size())) {
		if (message != nullptr)
			*message = "chunk bytes at " + std::to_string(offset) + " cannot be read";
		return PackageArchiveStatus::DeviceError;
	}
	return decodeBlock(stored, storedRaw, out, message);
}

PackageArchiveStatus PackageArchiveReader::decodeChunk(PackageArchiveSource& source,
		std::uint32_t chunkIndex, std::span<std::byte> out, std::string* message) const
{
	if (chunkIndex >= totalChunks()) {
		if (message != nullptr)
			*message = describe("chunk", chunkIndex) + " is outside the table";
		return PackageArchiveStatus::BadLayout;
	}
	const std::uint32_t length = chunkLength(chunkIndex);
	const bool storedRaw = chunkStoredRaw(chunkIndex);
	if (!encrypted_)
		return packageArchiveDecodeChunk(source, chunkOffset(chunkIndex), length, storedRaw, out,
				message);
	if (length <= PackageArchiveTagBytes) {
		if (message != nullptr)
			*message = describe("chunk", chunkIndex) + " is too short to hold a tag";
		return PackageArchiveStatus::BadChunk;
	}
	std::vector<std::byte> sealed(length);
	if (!source.readAt(chunkOffset(chunkIndex), sealed.data(), sealed.size())) {
		if (message != nullptr)
			*message = "chunk bytes at " + std::to_string(chunkOffset(chunkIndex))
				+ " cannot be read";
		return PackageArchiveStatus::DeviceError;
	}
	std::vector<std::byte> plain(length - PackageArchiveTagBytes);
	if (!openBlock(key_, nonceOf(salt_, chunkIndex), sealed, plain)) {
		if (message != nullptr)
			*message = describe("chunk", chunkIndex) + " does not authenticate (wrong key or "
				+ "tampered bytes)";
		return PackageArchiveStatus::BadChunk;
	}
	return decodeBlock(plain, storedRaw, out, message);
}

namespace {

/// @brief The writer's private state: one `ZSTD_CCtx` and a scratch buffer for one chunk.
struct WriterState {
	ZSTD_CCtx* context = nullptr;
	std::vector<std::byte> scratch;
	std::vector<std::byte> sealed; ///< Encryption output of the block being written.
};

} // namespace

PackageArchiveWriter::PackageArchiveWriter(Elv::Io::Device& device, std::uint32_t chunkSize, int level)
	: device_(&device), chunkSize_(chunkSize), level_(level)
{
	auto* state = new WriterState();
	state->context = ZSTD_createCCtx();
	context_ = state;
	if (device_ == nullptr || !device_->isValid() || state->context == nullptr) {
		status_ = PackageArchiveStatus::DeviceError;
		return;
	}
	if (chunkSize_ < PackageArchiveMinChunkSize || chunkSize_ > PackageArchiveMaxChunkSize
			|| (chunkSize_ & (chunkSize_ - 1u)) != 0) {
		status_ = PackageArchiveStatus::BadLayout;
		return;
	}
	const int effective = level_ > 0 ? level_ : ZSTD_CLEVEL_DEFAULT;
	if (ZSTD_isError(ZSTD_CCtx_setParameter(state->context, ZSTD_c_compressionLevel, effective))
			|| ZSTD_isError(ZSTD_CCtx_setParameter(state->context, ZSTD_c_checksumFlag, 1))) {
		status_ = PackageArchiveStatus::DeviceError;
		return;
	}
	status_ = PackageArchiveStatus::Ok;
}

PackageArchiveWriter::~PackageArchiveWriter()
{
	if (context_ != nullptr) {
		auto* state = static_cast<WriterState*>(context_);
		if (state->context != nullptr)
			ZSTD_freeCCtx(state->context);
		delete state;
		context_ = nullptr;
	}
}

bool PackageArchiveWriter::setEncryptionKey(std::span<const std::byte> key)
{
	if (status_ != PackageArchiveStatus::Ok || started_ || finished_
			|| key.size() != PackageArchiveKeyBytes) {
		status_ = PackageArchiveStatus::BadLayout;
		return false;
	}
	std::copy(key.begin(), key.end(), key_.begin());
	encrypted_ = true;
	return true;
}

bool PackageArchiveWriter::setEncryptionSalt(std::span<const std::byte> salt)
{
	if (status_ != PackageArchiveStatus::Ok || started_ || finished_ || !encrypted_
			|| salt.size() != PackageArchiveSaltBytes) {
		status_ = PackageArchiveStatus::BadLayout;
		return false;
	}
	std::copy(salt.begin(), salt.end(), salt_.begin());
	return true;
}

bool PackageArchiveWriter::start()
{
	if (started_)
		return true;
	if (status_ != PackageArchiveStatus::Ok || context_ == nullptr || device_ == nullptr) {
		status_ = PackageArchiveStatus::DeviceError;
		return false;
	}
	if (encrypted_) {
		bool unset = true;
		for (const std::byte value : salt_) {
			if (value != std::byte { 0 }) {
				unset = false;
				break;
			}
		}
		if (unset) {
			RandomDevice random(RandomSource::URANDOM);
			if (!random.isValid()
					|| random.read(salt_.data(), 1, salt_.size()) != salt_.size()) {
				status_ = PackageArchiveStatus::DeviceError;
				return false;
			}
		}
	}
	MemoryDevice buffer(Elv::Io::Mode::WRITE);
	{
		PackageStream stream(buffer);
		stream << PackageArchiveMagic
			<< (encrypted_ ? PackageArchiveMajorExtended : PackageArchiveMajor)
			<< PackageArchiveMinor
			<< static_cast<std::uint16_t>(encrypted_ ? PackageArchiveFlagEncrypted : 0)
			<< std::uint16_t(0) << chunkSize_;
		if (encrypted_) {
			for (const std::byte value : salt_)
				stream << static_cast<std::uint8_t>(std::to_integer<std::uint8_t>(value));
		}
	}
	std::vector<std::byte> header;
	buffer.yield(header);
	if (!writeAll(*device_, header)) {
		status_ = PackageArchiveStatus::DeviceError;
		return false;
	}
	position_ = header.size();
	started_ = true;
	return true;
}

bool PackageArchiveWriter::setManifest(std::span<const std::byte> manifest)
{
	if (status_ != PackageArchiveStatus::Ok || finished_) {
		status_ = PackageArchiveStatus::BadLayout;
		return false;
	}
	if (manifest.empty() || manifest.size() > PackageArchiveMaxManifestBytes
			|| manifest.size() > std::numeric_limits<std::uint32_t>::max()) {
		status_ = PackageArchiveStatus::BadLayout;
		return false;
	}
	manifest_.assign(manifest.begin(), manifest.end());
	return true;
}

bool PackageArchiveWriter::addFile(std::string_view path, std::span<const std::byte> bytes,
		std::int64_t modTime)
{
	if (status_ != PackageArchiveStatus::Ok || finished_ || context_ == nullptr
			|| device_ == nullptr) {
		status_ = PackageArchiveStatus::BadLayout;
		return false;
	}
	if (!isNormalisedPath(path))
		return false; // the caller's mistake, not a broken archive: the writer stays usable
	auto* state = static_cast<WriterState*>(context_);
	std::string key(path);
	if (index_.find(key) != index_.end())
		return false; // a duplicate path is refused the same way
	if (!start())
		return false;
	PackageArchiveEntry entry;
	entry.path = key;
	entry.uncompressedSize = bytes.size();
	entry.uncompressedHash = Elv::Util::fnv1a64(bytes);
	entry.modTime = modTime;
	// Identical bytes share one run of chunks: the 128-bit hash plus the size is the identity.
	const Elv::Util::Hash128 content = Elv::Util::fnv1a128(bytes);
	const auto bucket = dedupeBuckets_.find(content.low);
	if (bucket != dedupeBuckets_.end()) {
		for (const std::size_t candidate : bucket->second) {
			if (contentHashHigh_[candidate] == content.high
					&& entries_[candidate].uncompressedSize == bytes.size()) {
				entry.firstChunkIndex = entries_[candidate].firstChunkIndex;
				entry.chunkCount = entries_[candidate].chunkCount;
				++deduplicatedFiles_;
				uncompressedBytes_ += bytes.size();
				index_.emplace(key, entries_.size());
				entries_.push_back(std::move(entry));
				return true;
			}
		}
	}
	entry.firstChunkIndex = static_cast<std::uint32_t>(chunkLengths_.size());
	for (std::size_t at = 0; at < bytes.size(); at += chunkSize_) {
		const std::size_t count = std::min<std::size_t>(chunkSize_, bytes.size() - at);
		state->scratch.resize(ZSTD_compressBound(count));
		const std::size_t got = ZSTD_compress2(state->context, state->scratch.data(),
				state->scratch.size(), bytes.data() + at, count);
		if (ZSTD_isError(got)) {
			status_ = PackageArchiveStatus::DeviceError;
			return false;
		}
		const bool raw = got >= count;
		std::span<const std::byte> block = raw
			? bytes.subspan(at, count)
			: std::span<const std::byte>(state->scratch.data(), got);
		std::uint32_t word = static_cast<std::uint32_t>(block.size())
			| (raw ? PackageArchiveChunkRawBit : 0u);
		if (encrypted_) {
			state->sealed.resize(block.size() + PackageArchiveTagBytes);
			if (!sealBlock(key_, nonceOf(salt_, chunkLengths_.size()), block, state->sealed)) {
				status_ = PackageArchiveStatus::DeviceError;
				return false;
			}
			block = state->sealed;
			word = static_cast<std::uint32_t>(block.size())
				| (raw ? PackageArchiveChunkRawBit : 0u);
		}
		if (!writeAll(*device_, block)) {
			status_ = PackageArchiveStatus::DeviceError;
			return false;
		}
		chunkLengths_.push_back(word);
		position_ += block.size();
		compressedBytes_ += block.size();
		++entry.chunkCount;
	}
	uncompressedBytes_ += bytes.size();
	dedupeBuckets_[content.low].push_back(entries_.size());
	contentHashHigh_.push_back(content.high);
	index_.emplace(key, entries_.size());
	entries_.push_back(std::move(entry));
	return true;
}

bool PackageArchiveWriter::finish(std::string* message)
{
	if (status_ != PackageArchiveStatus::Ok || finished_ || context_ == nullptr
			|| device_ == nullptr) {
		status_ = PackageArchiveStatus::BadLayout;
		if (message != nullptr)
			*message = "the writer is not in a state to finish";
		return false;
	}
	if (manifest_.empty()) {
		status_ = PackageArchiveStatus::BadLayout;
		if (message != nullptr)
			*message = "no manifest was set";
		return false;
	}
	if (!start())
		return false;
	auto* state = static_cast<WriterState*>(context_);
	const std::uint64_t chunkTableOffset = position_;
	{
		MemoryDevice buffer(Elv::Io::Mode::WRITE);
		{
			PackageStream stream(buffer);
			for (const std::uint32_t word : chunkLengths_)
				stream << word;
		}
		std::vector<std::byte> table;
		buffer.yield(table);
		if (!writeAll(*device_, table)) {
			status_ = PackageArchiveStatus::DeviceError;
			return false;
		}
		position_ += table.size();
	}
	const std::uint64_t manifestOffset = position_;
	if (!writeAll(*device_, manifest_)) {
		status_ = PackageArchiveStatus::DeviceError;
		return false;
	}
	position_ += manifest_.size();
	const std::uint64_t tocOffset = position_;
	std::vector<std::byte> toc;
	{
		MemoryDevice buffer(Elv::Io::Mode::WRITE);
		{
			PackageStream stream(buffer);
			stream << PackageArchiveEntryBytes << static_cast<std::uint32_t>(entries_.size());
			std::uint32_t poolOffset = 0;
			for (const PackageArchiveEntry& entry : entries_) {
				stream << pathHashOf(entry.path) << entry.uncompressedHash << entry.uncompressedSize
					<< entry.modTime << poolOffset
					<< static_cast<std::uint32_t>(entry.path.size()) << entry.firstChunkIndex
					<< entry.chunkCount;
				poolOffset += static_cast<std::uint32_t>(entry.path.size());
			}
			for (const PackageArchiveEntry& entry : entries_) {
				for (const char character : entry.path)
					stream << static_cast<std::uint8_t>(static_cast<unsigned char>(character));
			}
		}
		buffer.yield(toc);
	}
	if (toc.size() > PackageArchiveMaxTocBytes) {
		status_ = PackageArchiveStatus::BadLayout;
		if (message != nullptr)
			*message = "the TOC is larger than " + std::to_string(PackageArchiveMaxTocBytes)
				+ " bytes";
		return false;
	}
	state->scratch.resize(ZSTD_compressBound(toc.size()));
	const std::size_t tocCompressed = ZSTD_compress2(state->context, state->scratch.data(),
			state->scratch.size(), toc.data(), toc.size());
	if (ZSTD_isError(tocCompressed)) {
		status_ = PackageArchiveStatus::DeviceError;
		if (message != nullptr)
			*message = std::string("the TOC does not compress: ")
				+ ZSTD_getErrorName(tocCompressed);
		return false;
	}
	std::span<const std::byte> tocBlock(state->scratch.data(), tocCompressed);
	if (encrypted_) {
		state->sealed.resize(tocBlock.size() + PackageArchiveTagBytes);
		if (!sealBlock(key_, nonceOf(salt_, PackageArchiveTocNonceIndex), tocBlock, state->sealed)) {
			status_ = PackageArchiveStatus::DeviceError;
			if (message != nullptr)
				*message = "the TOC cannot be encrypted";
			return false;
		}
		tocBlock = state->sealed;
	}
	if (!writeAll(*device_, tocBlock)) {
		status_ = PackageArchiveStatus::DeviceError;
		return false;
	}
	position_ += tocBlock.size();
	std::vector<std::byte> footer;
	{
		MemoryDevice buffer(Elv::Io::Mode::WRITE);
		{
			PackageStream stream(buffer);
			stream << chunkTableOffset << static_cast<std::uint32_t>(chunkLengths_.size())
				<< static_cast<std::uint32_t>(entries_.size()) << manifestOffset
				<< static_cast<std::uint32_t>(manifest_.size()) << tocOffset
				<< static_cast<std::uint32_t>(tocBlock.size())
				<< static_cast<std::uint32_t>(toc.size());
		}
		buffer.yield(footer);
	}
	const std::uint32_t crc = Elv::Util::crc32c(footer);
	{
		MemoryDevice buffer(Elv::Io::Mode::WRITE);
		{
			PackageStream stream(buffer);
			stream << crc << PackageArchiveFooterMagic;
		}
		std::vector<std::byte> tail;
		buffer.yield(tail);
		footer.insert(footer.end(), tail.begin(), tail.end());
	}
	if (!writeAll(*device_, footer) || !device_->flush()) {
		status_ = PackageArchiveStatus::DeviceError;
		return false;
	}
	position_ += footer.size();
	finished_ = true;
	return true;
}

PackageArchiveReader::OpenResult PackageArchiveReader::open(PackageArchiveSource& source,
		std::span<const std::byte> key)
{
	OpenResult result;
	auto fail = [&result](PackageArchiveStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.archive.reset();
		return std::move(result);
	};
	const std::uint64_t length = source.length();
	if (length < PackageArchiveHeaderBytes + PackageArchiveFooterBytes)
		return fail(PackageArchiveStatus::Truncated, "the file is shorter than a header and a footer");
	std::array<std::byte, PackageArchiveHeaderBytes> header {};
	if (!source.readAt(0, header.data(), header.size()))
		return fail(PackageArchiveStatus::DeviceError, "the header cannot be read");
	std::uint32_t magic = 0;
	std::uint32_t chunkSize = 0;
	std::uint16_t major = 0;
	std::uint16_t minor = 0;
	std::uint16_t flags = 0;
	std::uint16_t reserved = 0;
	{
		ConstBufferDevice device(std::span<const std::byte>(header.data(), header.size()));
		PackageStream stream(device);
		stream >> magic >> major >> minor >> flags >> reserved >> chunkSize;
	}
	if (magic != PackageArchiveMagic)
		return fail(PackageArchiveStatus::BadMagic, "not an EPAK container");
	if (major != PackageArchiveMajor && major != PackageArchiveMajorExtended)
		return fail(PackageArchiveStatus::UnsupportedVersion, "container major version "
				+ std::to_string(major) + ", wanted "
				+ std::to_string(PackageArchiveMajor) + " or "
				+ std::to_string(PackageArchiveMajorExtended));
	const std::uint64_t dataStart = major == PackageArchiveMajorExtended
		? PackageArchiveHeaderBytesV2
		: PackageArchiveHeaderBytesV1;
	if (length < dataStart + PackageArchiveFooterBytes)
		return fail(PackageArchiveStatus::Truncated, "the file is shorter than a header and a footer");
	std::array<std::byte, PackageArchiveSaltBytes> salt {};
	bool encrypted = false;
	if (major == PackageArchiveMajorExtended) {
		if ((flags & ~PackageArchiveFlagEncrypted) != 0 || reserved != 0)
			return fail(PackageArchiveStatus::BadLayout,
					"the header has a flag this build does not define");
		encrypted = (flags & PackageArchiveFlagEncrypted) != 0;
		if (!source.readAt(PackageArchiveHeaderBytes, salt.data(), salt.size()))
			return fail(PackageArchiveStatus::DeviceError, "the salt cannot be read");
	} else if (flags != 0 || reserved != 0) {
		return fail(PackageArchiveStatus::BadLayout,
				"the header's flags and reserved words must be 0");
	}
	if (chunkSize < PackageArchiveMinChunkSize || chunkSize > PackageArchiveMaxChunkSize
			|| (chunkSize & (chunkSize - 1u)) != 0)
		return fail(PackageArchiveStatus::BadLayout,
				describe("chunk size", chunkSize) + " is not a power of two in 4096..1048576");
	std::array<std::byte, PackageArchiveKeyBytes> keyBytes {};
	if (encrypted) {
		if (key.empty())
			return fail(PackageArchiveStatus::KeyRequired,
					"the archive is encrypted and no key was supplied");
		if (key.size() != PackageArchiveKeyBytes)
			return fail(PackageArchiveStatus::BadLayout,
					describe("key size", key.size()) + " is not " +
					std::to_string(PackageArchiveKeyBytes) + " bytes");
		std::copy(key.begin(), key.end(), keyBytes.begin());
	}
	std::array<std::byte, PackageArchiveFooterBytes> footer {};
	if (!source.readAt(length - PackageArchiveFooterBytes, footer.data(), footer.size()))
		return fail(PackageArchiveStatus::DeviceError, "the footer cannot be read");
	std::uint64_t chunkTableOffset = 0;
	std::uint64_t manifestOffset = 0;
	std::uint64_t tocOffset = 0;
	std::uint32_t totalChunks = 0;
	std::uint32_t entryCount = 0;
	std::uint32_t manifestSize = 0;
	std::uint32_t tocCompressedSize = 0;
	std::uint32_t tocUncompressedSize = 0;
	std::uint32_t footerCrc = 0;
	std::uint32_t footerMagic = 0;
	{
		ConstBufferDevice device(std::span<const std::byte>(footer.data(), footer.size()));
		PackageStream stream(device);
		stream >> chunkTableOffset >> totalChunks >> entryCount >> manifestOffset >> manifestSize
			>> tocOffset >> tocCompressedSize >> tocUncompressedSize >> footerCrc >> footerMagic;
	}
	if (footerMagic != PackageArchiveFooterMagic)
		return fail(PackageArchiveStatus::BadMagic, "the footer magic is not KAPE");
	if (Elv::Util::crc32c(std::span<const std::byte>(footer.data(), 44u)) != footerCrc)
		return fail(PackageArchiveStatus::BadLayout, "the footer checksum does not match");
	if (tocOffset > length || tocCompressedSize > length
			|| tocOffset + tocCompressedSize + PackageArchiveFooterBytes != length)
		return fail(PackageArchiveStatus::BadLayout, "the file does not end at its TOC");
	if (tocUncompressedSize == 0 || tocUncompressedSize > PackageArchiveMaxTocBytes)
		return fail(PackageArchiveStatus::BadLayout,
				describe("TOC size", tocUncompressedSize) + " is out of range");
	if (entryCount > PackageArchiveMaxEntries)
		return fail(PackageArchiveStatus::BadLayout,
				describe("entry count", entryCount) + " is larger than the limit");
	if (manifestSize == 0 || manifestSize > PackageArchiveMaxManifestBytes
			|| manifestOffset > length || manifestOffset + manifestSize > tocOffset)
		return fail(PackageArchiveStatus::BadLayout, "the manifest region is out of range");
	if (chunkTableOffset < dataStart || manifestOffset < chunkTableOffset
			|| std::uint64_t(totalChunks) * 4u > manifestOffset - chunkTableOffset)
		return fail(PackageArchiveStatus::BadLayout, "the chunk table region is out of range");
	std::vector<std::byte> table(std::size_t(totalChunks) * 4u);
	if (!table.empty() && !source.readAt(chunkTableOffset, table.data(), table.size()))
		return fail(PackageArchiveStatus::Truncated, "the chunk table cannot be read");
	std::vector<std::uint32_t> chunkLengths(totalChunks, 0);
	{
		ConstBufferDevice device(std::span<const std::byte>(table.data(), table.size()));
		PackageStream stream(device);
		for (std::uint32_t index = 0; index < totalChunks; ++index) {
			stream >> chunkLengths[index];
			if ((chunkLengths[index] & PackageArchiveChunkLengthMask) == 0)
				return fail(PackageArchiveStatus::BadLayout,
						describe("chunk", index) + " has a length of zero");
		}
	}
	std::vector<std::uint64_t> chunkOffsets(std::size_t(totalChunks) + 1u, 0);
	std::uint64_t cursor = dataStart;
	for (std::uint32_t index = 0; index < totalChunks; ++index) {
		chunkOffsets[index] = cursor;
		cursor += chunkLengths[index] & PackageArchiveChunkLengthMask;
		if (cursor > chunkTableOffset)
			return fail(PackageArchiveStatus::BadLayout,
					describe("chunk", index) + " runs past the chunk table");
	}
	chunkOffsets[totalChunks] = cursor;
	std::vector<std::byte> compressedToc(tocCompressedSize);
	if (tocCompressedSize != 0
			&& !source.readAt(tocOffset, compressedToc.data(), compressedToc.size()))
		return fail(PackageArchiveStatus::Truncated, "the TOC cannot be read");
	std::span<const std::byte> tocFrame(compressedToc);
	std::vector<std::byte> openedToc;
	if (encrypted) {
		if (tocCompressedSize <= PackageArchiveTagBytes)
			return fail(PackageArchiveStatus::BadLayout, "the TOC is too short to hold a tag");
		openedToc.resize(tocCompressedSize - PackageArchiveTagBytes);
		if (!openBlock(keyBytes, nonceOf(salt, PackageArchiveTocNonceIndex), compressedToc,
					openedToc)) {
			return fail(PackageArchiveStatus::BadLayout,
					"the TOC does not authenticate: wrong key, or the bytes were changed");
		}
		tocFrame = openedToc;
	}
	std::vector<std::byte> toc(tocUncompressedSize);
	{
		const std::size_t got = ZSTD_decompress(toc.data(), toc.size(), tocFrame.data(),
				tocFrame.size());
		if (ZSTD_isError(got) || got != toc.size())
			return fail(PackageArchiveStatus::BadLayout, "the TOC does not decompress to its size");
	}
	std::vector<std::byte> manifest(manifestSize);
	if (!source.readAt(manifestOffset, manifest.data(), manifest.size()))
		return fail(PackageArchiveStatus::Truncated, "the manifest cannot be read");
	auto archive = std::make_unique<PackageArchiveReader>();
	archive->source_ = &source;
	archive->majorVersion_ = major;
	archive->minorVersion_ = minor;
	archive->chunkSize_ = chunkSize;
	archive->encrypted_ = encrypted;
	archive->salt_ = salt;
	archive->key_ = keyBytes;
	archive->chunkLengths_ = std::move(chunkLengths);
	archive->chunkOffsets_ = std::move(chunkOffsets);
	archive->storedRaw_.resize(archive->chunkLengths_.size(), 0);
	for (std::size_t index = 0; index < archive->chunkLengths_.size(); ++index) {
		archive->storedRaw_[index]
			= (archive->chunkLengths_[index] & PackageArchiveChunkRawBit) ? 1 : 0;
	}
	std::uint32_t entryBytes = 0;
	std::uint32_t tocEntries = 0;
	{
		ConstBufferDevice device(std::span<const std::byte>(toc.data(), 8u));
		PackageStream stream(device);
		stream >> entryBytes >> tocEntries;
	}
	if (entryBytes < PackageArchiveEntryBytes || entryBytes > 1024u)
		return fail(PackageArchiveStatus::BadLayout,
				describe("entry stride", entryBytes) + " is out of range");
	if (tocEntries != entryCount)
		return fail(PackageArchiveStatus::BadLayout,
				"the TOC and the footer disagree about the entry count");
	const std::uint64_t entriesEnd = 8u + std::uint64_t(entryCount) * entryBytes;
	if (entriesEnd > toc.size())
		return fail(PackageArchiveStatus::Truncated, "the TOC is shorter than its entries");
	const std::size_t poolSize = toc.size() - std::size_t(entriesEnd);
	archive->entries_.reserve(entryCount);
	for (std::uint32_t index = 0; index < entryCount; ++index) {
		std::uint64_t pathHash = 0;
		std::uint64_t contentHash = 0;
		std::uint64_t size = 0;
		std::int64_t modTime = 0;
		std::uint32_t pathOffset = 0;
		std::uint32_t pathLength = 0;
		std::uint32_t firstChunk = 0;
		std::uint32_t chunkCount = 0;
		{
			ConstBufferDevice device(std::span<const std::byte>(
					toc.data() + 8u + std::size_t(index) * entryBytes, entryBytes));
			PackageStream stream(device);
			stream >> pathHash >> contentHash >> size >> modTime >> pathOffset >> pathLength
				>> firstChunk >> chunkCount;
		}
		if (pathLength == 0 || std::uint64_t(pathOffset) + pathLength > poolSize)
			return fail(PackageArchiveStatus::BadLayout,
					describe("entry", index) + " has a path outside the pool");
		std::string path(reinterpret_cast<const char*>(toc.data() + entriesEnd + pathOffset),
				pathLength);
		if (pathHashOf(path) != pathHash)
			return fail(PackageArchiveStatus::BadLayout,
					describe("entry", index) + " path hash does not match its path");
		const std::uint64_t expectedChunks
			= size == 0 ? 0 : (size + chunkSize - 1u) / chunkSize;
		if (chunkCount != expectedChunks)
			return fail(PackageArchiveStatus::BadLayout,
					describe("entry", index) + " chunk count disagrees with its size");
		if (std::uint64_t(firstChunk) + chunkCount > archive->totalChunks())
			return fail(PackageArchiveStatus::BadLayout,
					describe("entry", index) + " chunks lie outside the table");
		if (!archive->index_.emplace(path, archive->entries_.size()).second)
			return fail(PackageArchiveStatus::BadLayout, "duplicate path '" + path + "'");
		PackageArchiveEntry entry;
		entry.path = std::move(path);
		entry.uncompressedHash = contentHash;
		entry.uncompressedSize = size;
		entry.modTime = modTime;
		entry.firstChunkIndex = firstChunk;
		entry.chunkCount = chunkCount;
		archive->entries_.push_back(std::move(entry));
	}
	{
		ConstBufferDevice device(std::span<const std::byte>(manifest.data(), manifest.size()));
		Elv::Io::VersionedArchiveReader reader(device);
		if (!reader.open()) {
			const std::string reason = "the manifest does not read: "
				+ std::string(Elv::Io::archiveStatusName(reader.status()));
			if (reader.status() == Elv::Io::ArchiveStatus::Truncated)
				return fail(PackageArchiveStatus::Truncated, reason);
			return fail(PackageArchiveStatus::BadLayout, reason);
		}
		archive->packageName_ = reader.packageName();
		archive->packageMinorVersion_ = reader.minorVersion();
		archive->dependencies_ = reader.dependencies();
		archive->manifestFields_ = reader.fields();
	}
	result.status = PackageArchiveStatus::Ok;
	result.message.clear();
	result.archive = std::move(archive);
	return result;
}

const PackageArchiveEntry* PackageArchiveReader::find(std::string_view path) const noexcept
{
	const auto found = index_.find(std::string(path));
	if (found == index_.end())
		return nullptr;
	return &entries_[found->second];
}

PackageArchiveStatus PackageArchiveReader::readEntry(std::string_view path,
		std::vector<std::byte>& out, std::string* message) const
{
	const PackageArchiveEntry* entry = find(path);
	if (entry == nullptr) {
		if (message != nullptr)
			*message = "no entry named '" + std::string(path) + "'";
		return PackageArchiveStatus::BadLayout;
	}
	out.assign(std::size_t(entry->uncompressedSize), std::byte { 0 });
	for (std::uint32_t chunk = 0; chunk < entry->chunkCount; ++chunk) {
		const std::uint64_t begin = std::uint64_t(chunk) * chunkSize_;
		const std::size_t count = begin >= out.size()
			? 0
			: static_cast<std::size_t>(std::min<std::uint64_t>(chunkSize_, out.size() - begin));
		if (count == 0)
			break;
		const std::uint32_t index = entry->firstChunkIndex + chunk;
		const PackageArchiveStatus status = decodeChunk(*source_, index,
				std::span<std::byte>(out.data() + begin, count), message);
		if (status != PackageArchiveStatus::Ok)
			return status;
	}
	return PackageArchiveStatus::Ok;
}

PackageArchiveStatus PackageArchiveReader::openEntryDevice(std::string_view path,
		std::unique_ptr<Elv::Io::Device>& out, std::string* message) const
{
	const PackageArchiveEntry* entry = find(path);
	if (entry == nullptr) {
		if (message != nullptr)
			*message = "no entry named '" + std::string(path) + "'";
		return PackageArchiveStatus::BadLayout;
	}
	out = std::make_unique<PackageArchiveEntryDevice>(*source_, *this, *entry);
	return PackageArchiveStatus::Ok;
}

PackageArchiveEntryDevice::PackageArchiveEntryDevice(PackageArchiveSource& source,
		const PackageArchiveReader& archive, const PackageArchiveEntry& entry)
	: source_(&source), archive_(&archive), entry_(&entry)
{
	context_ = ZSTD_createDCtx();
}

PackageArchiveEntryDevice::~PackageArchiveEntryDevice()
{
	if (context_ != nullptr) {
		ZSTD_freeDCtx(static_cast<ZSTD_DCtx*>(context_));
		context_ = nullptr;
	}
}

std::size_t PackageArchiveEntryDevice::read(void* buffer, std::size_t size, std::size_t count)
{
	if (!isValid() || buffer == nullptr || size == 0 || count == 0)
		return 0;
	const std::uint64_t total = entry_->uncompressedSize;
	if (cursor_ >= total)
		return 0;
	const std::uint64_t available = total - cursor_;
	const std::size_t maxElements = static_cast<std::size_t>(available / size);
	if (maxElements == 0)
		return 0;
	const std::size_t elements = std::min(count, maxElements);
	const std::size_t wanted = elements * size;
	std::byte* out = static_cast<std::byte*>(buffer);
	std::size_t done = 0;
	std::uint64_t position = cursor_;
	while (done < wanted) {
		const std::uint32_t chunkIndex
			= static_cast<std::uint32_t>(position / archive_->chunkSize());
		if (chunkIndex >= entry_->chunkCount)
			break;
		if (chunkIndex != cachedChunk_) {
			const std::uint32_t global = entry_->firstChunkIndex + chunkIndex;
			const std::uint64_t begin = std::uint64_t(chunkIndex) * archive_->chunkSize();
			const std::size_t expected = static_cast<std::size_t>(
					std::min<std::uint64_t>(archive_->chunkSize(), total - begin));
			chunk_.resize(expected);
			if (archive_->decodeChunk(*source_, global, chunk_, nullptr)
					!= PackageArchiveStatus::Ok) {
				break; // a corrupt chunk ends the read short; the caller sees fewer bytes
			}
			cachedChunk_ = chunkIndex;
		}
		const std::size_t inChunk = static_cast<std::size_t>(
				position - std::uint64_t(chunkIndex) * archive_->chunkSize());
		const std::size_t take = std::min<std::size_t>(chunk_.size() - inChunk, wanted - done);
		if (take == 0)
			break;
		std::memcpy(out + done, chunk_.data() + inChunk, take);
		done += take;
		position += take;
	}
	cursor_ = position;
	return done / size;
}

std::size_t PackageArchiveEntryDevice::write(const void* buffer, std::size_t size, std::size_t count)
{
	(void)buffer;
	(void)size;
	(void)count;
	return 0;
}

int PackageArchiveEntryDevice::seek(long offset, Elv::Io::SeekOrigin whence)
{
	if (!isValid())
		return -1;
	const std::int64_t total = static_cast<std::int64_t>(entry_->uncompressedSize);
	std::int64_t target = 0;
	switch (whence) {
	case Elv::Io::SeekOrigin::SET:
		target = offset;
		break;
	case Elv::Io::SeekOrigin::CUR:
		target = static_cast<std::int64_t>(cursor_) + offset;
		break;
	case Elv::Io::SeekOrigin::END:
		target = total + offset;
		break;
	}
	if (target < 0 || target > total)
		return -1;
	cursor_ = static_cast<std::uint64_t>(target);
	return 0;
}

long PackageArchiveEntryDevice::tell()
{
	return static_cast<long>(cursor_);
}

std::size_t PackageArchiveEntryDevice::size()
{
	return entry_ == nullptr ? 0 : static_cast<std::size_t>(entry_->uncompressedSize);
}

bool PackageArchiveEntryDevice::eof()
{
	return entry_ == nullptr || cursor_ >= entry_->uncompressedSize;
}

Elv::Io::Mode PackageArchiveEntryDevice::getMode() const
{
	return Elv::Io::Mode::READ;
}

bool PackageArchiveEntryDevice::flush()
{
	return true;
}

bool PackageArchiveEntryDevice::isValid() const
{
	return entry_ != nullptr && archive_ != nullptr && source_ != nullptr && context_ != nullptr;
}

} // namespace Io
} // namespace Euph
