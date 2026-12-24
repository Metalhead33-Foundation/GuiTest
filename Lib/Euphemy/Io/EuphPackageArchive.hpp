#ifndef EUPHPACKAGEARCHIVE_HPP
#define EUPHPACKAGEARCHIVE_HPP
/**
 * @file EuphPackageArchive.hpp
 * @brief The `.epak` archive container: Zstd-chunked files behind a `VersionedArchive` manifest.
 *
 * The generic chunk layer of [`docs/ASSET_STREAMING.md`](../../../docs/ASSET_STREAMING.md) §4 (the
 * rules) and [`docs/BINARY_FORMATS.md`](../../../docs/BINARY_FORMATS.md) (the byte discipline): a
 * read-only container whose manifest *is* an `Elv::Io::VersionedArchive` stream - package name,
 * version, dependencies, tagged fields - and whose payload is files cut into `chunkSize` blocks.
 * Every container scalar is big-endian through `Elv::Io::DataStream<Elv::Util::Endian::Big>`.
 *
 * ```text
 * +-------------------------------------------+ 0
 * | Header: magic 'EPAK', major, minor, flags  | 16 bytes
 * |         (0), reserved (0), chunkSize       |
 * +-------------------------------------------+ 16 = dataStart
 * | Data: file chunks, Zstd or raw, in TOC     |
 * |       order, contiguous                    |
 * +-------------------------------------------+ chunkTableOffset
 * | Chunk table: u32 per chunk, bit 31 = stored|
 * |              raw, bits 0..30 = length      |
 * +-------------------------------------------+ manifestOffset
 * | Manifest: an ElvVersionedArchive stream    |
 * +-------------------------------------------+ tocOffset
 * | TOC: one Zstd frame -> u32 entryBytes,     |
 * |      u32 entryCount, entries, path pool    |
 * +-------------------------------------------+ fileSize - 52
 * | Footer: offsets, counts, CRC-32C, 'KAPE'    | 52 bytes
 * +-------------------------------------------+ fileSize
 * ```
 *
 * An entry is 48 bytes: `u64 pathHash`, `u64 uncompressedHash`, `u64 uncompressedSize`,
 * `i64 modTime`, `u32 pathOffset`, `u32 pathLength`, `u32 firstChunkIndex`, `u32 chunkCount`;
 * both hashes are `Elv::Util::fnv1a64`, the footer checksum `Elv::Util::crc32c`. Chunk offsets
 * are prefix sums from `dataStart`, never stored; `entryBytes` in the TOC is the stride that
 * lets a later minor append a field. `chunkSize` is 65536, a power of two in 4096..1048576.
 * Two files with identical bytes share their chunks, so `firstChunkIndex` is not a file id.
 *
 * **Major 2 - encryption.** With `PackageArchiveFlagEncrypted` set the header grows to 32 bytes
 * (a 16-byte salt after the 16-byte header) and every chunk *and* the TOC are
 * ChaCha20-Poly1305 AEAD frames: the 16-byte tag is appended and counted in the stored length,
 * the nonce is `salt[0..4]` followed by the chunk's u64 chunk-table index (big-endian; the TOC
 * uses `~0ull`), and the plaintext is the compressed chunk. The manifest stays clear so a mod
 * loader reads a package's name and dependencies without a key; the key itself is the host's
 * (a `PackageArchiveKeyProvider` under PhysicsFS, `--password` or `--key` in `AssetPacker`) -
 * no cipher id, IV or key id is stored, per `docs/BINARY_FORMATS.md` §5. No codec id either:
 * `ASSET_STREAMING.md` §4 owns that call.
 *
 * @section euph_package_archive_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | package identity, version, dependencies | `Elv::Io::VersionedArchiveWriter/Reader`, `ArchiveDependency` | a second manifest format |
 * | scalars, strings, endianness | `Elv::Io::DataStream<Elv::Util::Endian::Big>` | a byte cursor |
 * | hashes | `Elv::Util::fnv1a64`, `Elv::Util::fnv1a128`, `Elv::Util::crc32c` (`ElvChecksum.hpp`) | xxHash64, a new CRC |
 * | chunk compression | libzstd (`ZSTD_compress2` / `ZSTD_decompressDCtx`) | a second Zstd wrapper, a codec-id table |
 * | chunk and TOC encryption | OpenSSL EVP (`EVP_chacha20_poly1305`) | a cipher of our own |
 * | the salt | `Euph::Io::RandomDevice` (`EuphRandomDevice.hpp`) | a home-made RNG |
 * | a read-only device over one entry | `Elv::Io::Device` (`PackageArchiveEntryDevice`) | a second codec path |
 * | mounting as a VFS | PhysicsFS (`EuphPackageArchivePhysFs.hpp`) | a VFS |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Euph {
namespace Io {

/// @brief File magic: the bytes `EPAK` in big-endian order.
inline constexpr std::uint32_t PackageArchiveMagic = 0x4550414Bu;
/// @brief Footer magic: the bytes `KAPE`, so a file read backwards is still recognisable.
inline constexpr std::uint32_t PackageArchiveFooterMagic = 0x4B415045u;
/// @brief Format major version this build writes and the only one it reads.
inline constexpr std::uint16_t PackageArchiveMajor = 1;
/// @brief Format minor version this build writes.
inline constexpr std::uint16_t PackageArchiveMinor = 0;
/// @brief Uncompressed bytes per chunk when a writer does not choose.
inline constexpr std::uint32_t PackageArchiveChunkSize = 65536u;
/// @brief Smallest chunk size a reader accepts (a power of two).
inline constexpr std::uint32_t PackageArchiveMinChunkSize = 4096u;
/// @brief Largest chunk size a reader accepts (a power of two).
inline constexpr std::uint32_t PackageArchiveMaxChunkSize = 1u << 20;
/// @brief Bytes one TOC entry occupies in this build (`entryBytes` in the TOC says the stride).
inline constexpr std::uint32_t PackageArchiveEntryBytes = 48u;
/// @brief Bytes of the fixed header.
inline constexpr std::size_t PackageArchiveHeaderBytes = 16u;
/// @brief Bytes of the fixed footer.
inline constexpr std::size_t PackageArchiveFooterBytes = 52u;
/// @brief Largest decompressed TOC the reader accepts.
inline constexpr std::uint32_t PackageArchiveMaxTocBytes = 256u << 20;
/// @brief Largest entry count the reader accepts.
inline constexpr std::uint32_t PackageArchiveMaxEntries = 16000000u;
/// @brief Largest manifest the reader accepts (the archive reader's own payload cap).
inline constexpr std::uint64_t PackageArchiveMaxManifestBytes = 64ull << 20;
/// @brief Bit 31 of a chunk table word: the chunk is stored raw.
inline constexpr std::uint32_t PackageArchiveChunkRawBit = 0x80000000u;
/// @brief Bits 0..30 of a chunk table word: the chunk's on-disk length.
inline constexpr std::uint32_t PackageArchiveChunkLengthMask = 0x7FFFFFFFu;
/// @brief Second major: a 32-byte header (the salt added) and an optional per-chunk AEAD.
inline constexpr std::uint16_t PackageArchiveMajorExtended = 2;
/// @brief Header bytes of major 1.
inline constexpr std::size_t PackageArchiveHeaderBytesV1 = 16u;
/// @brief Header bytes of major 2: the 16-byte header plus the salt.
inline constexpr std::size_t PackageArchiveHeaderBytesV2 = 32u;
/// @brief `flags` bit 0 of a major-2 header: every chunk and the TOC are AEAD-encrypted.
inline constexpr std::uint16_t PackageArchiveFlagEncrypted = 0x0001u;
/// @brief Salt bytes in a major-2 header.
inline constexpr std::size_t PackageArchiveSaltBytes = 16u;
/// @brief Key bytes (ChaCha20-Poly1305).
inline constexpr std::size_t PackageArchiveKeyBytes = 32u;
/// @brief Poly1305 tag bytes, appended to every encrypted chunk and to the TOC.
inline constexpr std::size_t PackageArchiveTagBytes = 16u;
/// @brief Nonce bytes: `salt[0..4]` then the chunk's u64 table index, big-endian.
inline constexpr std::size_t PackageArchiveNonceBytes = 12u;
/// @brief Chunk index the encrypted TOC uses in its nonce (`~0ull`: no chunk has it).
inline constexpr std::uint64_t PackageArchiveTocNonceIndex = ~std::uint64_t(0);

/** @brief How a container operation ended. */
enum class PackageArchiveStatus : std::uint8_t {
	Ok,                 ///< Completed.
	DeviceError,        ///< The device refused a read or a write.
	BadMagic,           ///< Not an `EPAK`: the header magic or the footer magic did not match.
	UnsupportedVersion, ///< A major version this build does not read.
	BadLayout,          ///< The header, footer, tables and sizes disagree with each other.
	Truncated,          ///< The stream ended inside a region the footer promised.
	BadChunk,           ///< A chunk did not decode, or decoded to the wrong length.
	KeyRequired         ///< The archive is encrypted and no 256-bit key was supplied.
};

/// @brief Stable lower-case name of a container status.
[[nodiscard]] MH_EUPH_API std::string_view packageArchiveStatusName(PackageArchiveStatus status) noexcept;

/**
 * @brief Random-access byte source a container is read from.
 *
 * Offsets are 64-bit because an archive outgrows `Device`'s `long` seek on a host where `long`
 * is 32 bits; the PhysicsFS archiver (`EuphPackageArchivePhysFs.hpp`) supplies one over a
 * `PHYSFS_Io`, so two threads read two files without sharing a cursor.
 */
class MH_EUPH_API PackageArchiveSource {
public:
	virtual ~PackageArchiveSource() = default;
	/// @brief Total length of the archive in bytes.
	[[nodiscard]] virtual std::uint64_t length() const noexcept = 0;
	/**
	 * @brief Reads @p bytes at @p offset.
	 * @param offset Byte offset from the start of the archive.
	 * @param data Destination buffer.
	 * @param bytes Byte count.
	 * @return False when the read was short.
	 */
	virtual bool readAt(std::uint64_t offset, void* data, std::size_t bytes) = 0;
};

/**
 * @brief A @ref PackageArchiveSource over an `Elv::Io::Device`.
 *
 * `Device::seek` takes a `long`, so this source addresses 2 GiB at most - enough for a tool or a
 * test, which is what it is for.
 */
class MH_EUPH_API PackageArchiveDeviceSource : public PackageArchiveSource {
public:
	/// @brief Wraps @p device; it must outlive the source.
	explicit PackageArchiveDeviceSource(Elv::Io::Device& device) noexcept : device_(&device) {}
	/// @brief `Device::size()`.
	[[nodiscard]] std::uint64_t length() const noexcept override;
	/// @brief Seeks and reads; false on a short read or an offset `long` cannot hold.
	bool readAt(std::uint64_t offset, void* data, std::size_t bytes) override;

private:
	Elv::Io::Device* device_ = nullptr;
};

/// @brief One file in an archive's index.
struct PackageArchiveEntry {
	std::string path;                   ///< Normalised UTF-8 path (`a/b/c.png`).
	std::uint64_t uncompressedHash = 0; ///< `fnv1a64` of the file's bytes.
	std::uint64_t uncompressedSize = 0; ///< Logical size in bytes.
	std::int64_t modTime = 0;           ///< Unix seconds; 0 = unspecified.
	std::uint32_t firstChunkIndex = 0;  ///< Index into the archive's chunk table.
	std::uint32_t chunkCount = 0;       ///< `ceil(uncompressedSize / chunkSize)`; 0 for an empty file.
};

/**
 * @brief The decoded index of one archive: manifest, entries and the chunk table.
 *
 * Opened once per archive; every accessor is then a memory read. The source is borrowed and
 * must outlive the reader - the PhysicsFS archiver keeps one source per mounted archive and one
 * more per open file.
 */
class MH_EUPH_API PackageArchiveReader {
public:
	/// @brief An open outcome: status, one-sentence reason, and the reader on success.
	struct OpenResult {
		PackageArchiveStatus status = PackageArchiveStatus::Ok; ///< How the open ended.
		std::string message;                                  ///< Why it failed; empty on success.
		std::unique_ptr<PackageArchiveReader> archive;        ///< The reader, when successful.
		/// @brief True when the archive was opened.
		[[nodiscard]] bool ok() const noexcept
		{
			return status == PackageArchiveStatus::Ok && archive != nullptr;
		}
	};
	/**
	 * @brief Parses the header, footer, manifest, chunk table and TOC of @p source.
	 * @param source Archive bytes; borrowed, must outlive the reader.
	 * @param key 256-bit key for an encrypted archive (major 2 with `PackageArchiveFlagEncrypted`);
	 *        empty for an unencrypted one. A wrong length is `BadLayout`, a missing key is
	 *        `KeyRequired`.
	 * @return The outcome; `BadMagic` for a file that is not an `.epak`.
	 */
	[[nodiscard]] static OpenResult open(PackageArchiveSource& source,
			std::span<const std::byte> key = {});

	/// @brief Source the reader was opened on.
	[[nodiscard]] PackageArchiveSource& source() const noexcept { return *source_; }
	/// @brief Container major version from the header (`1` plain, `2` extended header).
	[[nodiscard]] std::uint16_t majorVersion() const noexcept { return majorVersion_; }
	/// @brief True when the chunks and the TOC are AEAD-encrypted.
	[[nodiscard]] bool encrypted() const noexcept { return encrypted_; }
	/// @brief The salt a major-2 header carries (zeroes for major 1).
	[[nodiscard]] const std::array<std::byte, PackageArchiveSaltBytes>& salt() const noexcept
	{
		return salt_;
	}
	/**
	 * @brief Decodes one chunk of the chunk table into @p out, from @p source.
	 *
	 * This is what `readEntry` and `PackageArchiveEntryDevice` both call: it reads the chunk,
	 * decrypts it with the reader's key when the archive is encrypted (nonce = `salt[0..4]` and
	 * the chunk's u64 table index), then decompresses or copies it.
	 * @param source Bytes to read from (the archive's, or an open handle's own).
	 * @param chunkIndex Index into the archive's chunk table.
	 * @param out Destination; its size is the expected uncompressed length.
	 * @param message Optional reason sink.
	 * @return `Ok`, `BadChunk` (an AEAD or Zstd failure, or a wrong length) or `DeviceError`.
	 */
	[[nodiscard]] PackageArchiveStatus decodeChunk(PackageArchiveSource& source,
			std::uint32_t chunkIndex, std::span<std::byte> out, std::string* message = nullptr) const;
	/// @brief Package name from the embedded manifest.
	[[nodiscard]] const std::string& packageName() const noexcept { return packageName_; }
	/// @brief The manifest's own (package) minor version, not the container's.
	[[nodiscard]] std::uint16_t packageMinorVersion() const noexcept { return packageMinorVersion_; }
	/// @brief Dependencies the manifest declares.
	[[nodiscard]] const std::vector<Elv::Io::ArchiveDependency>& dependencies() const noexcept
	{
		return dependencies_;
	}
	/// @brief Every tagged field the manifest carries.
	[[nodiscard]] const std::vector<Elv::Io::ArchiveField>& manifestFields() const noexcept
	{
		return manifestFields_;
	}
	/// @brief Container minor version from the header.
	[[nodiscard]] std::uint16_t minorVersion() const noexcept { return minorVersion_; }
	/// @brief Uncompressed bytes per chunk.
	[[nodiscard]] std::uint32_t chunkSize() const noexcept { return chunkSize_; }
	/// @brief Files in the archive.
	[[nodiscard]] std::size_t entryCount() const noexcept { return entries_.size(); }
	/// @brief The entry at @p index; out of range is a caller bug.
	[[nodiscard]] const PackageArchiveEntry& entry(std::size_t index) const { return entries_[index]; }
	/// @brief Every entry in TOC order.
	[[nodiscard]] const std::vector<PackageArchiveEntry>& entries() const noexcept { return entries_; }
	/// @brief The entry for @p path, or null.
	[[nodiscard]] const PackageArchiveEntry* find(std::string_view path) const noexcept;
	/// @brief Chunks across all files.
	[[nodiscard]] std::uint32_t totalChunks() const noexcept
	{
		return static_cast<std::uint32_t>(chunkLengths_.size());
	}
	/// @brief On-disk offset of chunk @p index (`chunkOffsets()` holds `totalChunks() + 1`).
	[[nodiscard]] std::uint64_t chunkOffset(std::uint32_t index) const { return chunkOffsets_[index]; }
	/// @brief On-disk length of chunk @p index (the raw bit is masked off).
	[[nodiscard]] std::uint32_t chunkLength(std::uint32_t index) const
	{
		return chunkLengths_[index] & PackageArchiveChunkLengthMask;
	}
	/// @brief Whether chunk @p index is stored raw.
	[[nodiscard]] bool chunkStoredRaw(std::uint32_t index) const { return storedRaw_[index] != 0; }
	/**
	 * @brief Reads one entry's bytes into @p out from the reader's own source.
	 * @param path Normalised path.
	 * @param out Receives the file's bytes.
	 * @param message Optional reason sink.
	 * @return `Ok`, `BadLayout` for an unknown path, or a decode status.
	 */
	[[nodiscard]] PackageArchiveStatus readEntry(std::string_view path, std::vector<std::byte>& out,
			std::string* message = nullptr) const;
	/**
	 * @brief Wraps one entry as a read-only `Elv::Io::Device` over this archive.
	 *
	 * This is the seam `Euph::Asset`'s scheduler and the PhysicsFS archiver both read through:
	 * a seek is arithmetic, a read decodes at most one chunk.
	 * @param path Normalised path.
	 * @param out Receives the device on success.
	 * @param message Optional reason sink.
	 * @return `Ok` or `BadLayout` for an unknown path.
	 */
	[[nodiscard]] PackageArchiveStatus openEntryDevice(std::string_view path,
			std::unique_ptr<Elv::Io::Device>& out, std::string* message = nullptr) const;

private:
	PackageArchiveSource* source_ = nullptr;
	std::uint16_t majorVersion_ = PackageArchiveMajor;
	std::uint16_t minorVersion_ = 0;
	std::uint32_t chunkSize_ = PackageArchiveChunkSize;
	bool encrypted_ = false;
	std::array<std::byte, PackageArchiveSaltBytes> salt_ {};
	std::array<std::byte, PackageArchiveKeyBytes> key_ {};
	std::string packageName_;
	std::uint16_t packageMinorVersion_ = 0;
	std::vector<Elv::Io::ArchiveDependency> dependencies_;
	std::vector<Elv::Io::ArchiveField> manifestFields_;
	std::vector<PackageArchiveEntry> entries_;
	std::unordered_map<std::string, std::size_t> index_;
	std::vector<std::uint64_t> chunkOffsets_;
	std::vector<std::uint32_t> chunkLengths_;
	std::vector<std::uint8_t> storedRaw_;
};

/**
 * @brief Decodes one chunk from an arbitrary source.
 * @param source Bytes to read from.
 * @param offset On-disk offset of the chunk.
 * @param length On-disk length of the chunk.
 * @param storedRaw True when the chunk is stored raw (the bytes are the chunk).
 * @param out Destination; its size is the expected uncompressed length.
 * @param message Optional reason sink.
 * @return `Ok`, `BadChunk` (a decode failure or a wrong length) or `DeviceError`.
 */
[[nodiscard]] MH_EUPH_API PackageArchiveStatus packageArchiveDecodeChunk(PackageArchiveSource& source,
		std::uint64_t offset, std::uint32_t length, bool storedRaw, std::span<std::byte> out,
		std::string* message = nullptr);

/**
 * @brief A read-only `Elv::Io::Device` over one entry's logical bytes.
 *
 * `seek` only moves a cursor; `read` decodes the chunk that holds the cursor, keeps it in one
 * `chunkSize` buffer and copies the wanted slice out. The chunk offsets and flags are the
 * reader's; the source is the caller's - one per open file handle under PhysicsFS, so two
 * threads never share a cursor.
 */
class MH_EUPH_API PackageArchiveEntryDevice : public Elv::Io::Device {
public:
	/// @brief Device over @p entry's bytes; @p source and @p archive must outlive it.
	PackageArchiveEntryDevice(PackageArchiveSource& source, const PackageArchiveReader& archive,
			const PackageArchiveEntry& entry);
	PackageArchiveEntryDevice(const PackageArchiveEntryDevice&) = delete;
	/// @brief Not copy-assignable: the device owns a decoder context.
	PackageArchiveEntryDevice& operator=(const PackageArchiveEntryDevice&) = delete;
	~PackageArchiveEntryDevice() override;

	/// @brief Copies out of the decoded chunk, decoding it when the cursor moved to another one.
	std::size_t read(void* buffer, std::size_t size, std::size_t count) override;
	/// @brief Read-only: always 0.
	std::size_t write(const void* buffer, std::size_t size, std::size_t count) override;
	/// @brief Moves the cursor inside `[0, size]`; -1 when out of range.
	int seek(long offset, Elv::Io::SeekOrigin whence) override;
	/// @brief Current cursor.
	long tell() override;
	/// @brief `uncompressedSize` of the entry.
	std::size_t size() override;
	/// @brief True when the cursor is at the end.
	bool eof() override;
	/// @brief Always `Mode::READ`.
	Elv::Io::Mode getMode() const override;
	/// @brief Nothing to flush; true.
	bool flush() override;
	/// @brief True once the entry is bound.
	bool isValid() const override;

private:
	PackageArchiveSource* source_ = nullptr;
	const PackageArchiveReader* archive_ = nullptr;
	const PackageArchiveEntry* entry_ = nullptr;
	void* context_ = nullptr;             ///< One `ZSTD_DCtx`, created on first read.
	std::vector<std::byte> chunk_;        ///< The decoded chunk.
	std::uint32_t cachedChunk_ = 0xFFFFFFFFu;
	std::uint64_t cursor_ = 0;
};

/**
 * @brief Writes an archive: header, chunks as files are added, then tables and footer.
 *
 * Files are written in the order they are added, so a packer sorts them by path and two packs
 * of one tree are byte-identical on one tool build. The manifest is the caller's bytes - an
 * `Elv::Io::VersionedArchiveWriter`'s output - so the container never learns what a package
 * means.
 */
class MH_EUPH_API PackageArchiveWriter {
public:
	/**
	 * @brief Starts an archive on @p device, writing the header immediately.
	 * @param device Destination device; it must outlive the writer.
	 * @param chunkSize Uncompressed bytes per chunk (a power of two in 4096..1048576).
	 * @param level Zstd level; 0 is the library's default, `ZSTD_maxCLevel()` the maximum.
	 */
	PackageArchiveWriter(Elv::Io::Device& device, std::uint32_t chunkSize = PackageArchiveChunkSize,
			int level = 0);
	PackageArchiveWriter(const PackageArchiveWriter&) = delete;
	/// @brief Not copy-assignable: the writer owns a compression context.
	PackageArchiveWriter& operator=(const PackageArchiveWriter&) = delete;
	~PackageArchiveWriter();

	/**
	 * @brief Encrypts every chunk and the TOC with a 256-bit ChaCha20-Poly1305 key.
	 *
	 * Turns the archive into major 2: the header gains a 16-byte salt, each chunk carries a
	 * 16-byte tag (inside its stored length) and the TOC is a tagged frame too. The manifest
	 * stays clear, so a mod loader reads a package's name and dependencies without the key.
	 * Call before the first `addFile`: the header is written when the first file arrives.
	 * @param key Exactly `PackageArchiveKeyBytes` bytes.
	 * @return False on a wrong length or after the archive has started.
	 */
	bool setEncryptionKey(std::span<const std::byte> key);
	/**
	 * @brief Sets the salt instead of drawing a random one.
	 * @param salt Exactly `PackageArchiveSaltBytes` bytes.
	 * @return False on a wrong length, when encryption is off, or after the archive has started.
	 * @note Only for a reproducible test: a reused salt with one key reuses nonces.
	 */
	bool setEncryptionSalt(std::span<const std::byte> salt);
	/// @brief True when @ref setEncryptionKey was called.
	[[nodiscard]] bool encrypted() const noexcept { return encrypted_; }
	/// @brief The salt the header carries (`setEncryptionSalt`, or random once encryption is on).
	[[nodiscard]] const std::array<std::byte, PackageArchiveSaltBytes>& salt() const noexcept
	{
		return salt_;
	}
	/// @brief Container major version this writer produces: 1 plain, 2 when encrypted.
	[[nodiscard]] std::uint16_t majorVersion() const noexcept { return encrypted_ ? 2 : 1; }

	/// @brief Sets the manifest bytes; they are written at @ref finish. Required before it.
	bool setManifest(std::span<const std::byte> manifest);
	/**
	 * @brief Compresses and appends one file's chunks, recording its entry.
	 * @param path Normalised archive path; a duplicate is refused.
	 * @param bytes The file's bytes.
	 * @param modTime Unix seconds; 0 (the default) keeps the pack deterministic.
	 * @return False on a bad path, a duplicate or a device failure. A bad path or a duplicate is
	 *         the caller's mistake and leaves @ref status `Ok`, so the writer stays usable; a
	 *         device or compression failure reports through it.
	 */
	bool addFile(std::string_view path, std::span<const std::byte> bytes, std::int64_t modTime = 0);
	/// @brief Writes the chunk table, the manifest, the TOC and the footer.
	bool finish(std::string* message = nullptr);
	/// @brief Status of the last operation.
	[[nodiscard]] PackageArchiveStatus status() const noexcept { return status_; }
	/// @brief Files added so far.
	[[nodiscard]] std::size_t fileCount() const noexcept { return entries_.size(); }
	/// @brief Files whose bytes repeated an earlier file's, so they share its chunks.
	[[nodiscard]] std::size_t deduplicatedFiles() const noexcept { return deduplicatedFiles_; }
	/// @brief Logical bytes added so far.
	[[nodiscard]] std::uint64_t uncompressedBytes() const noexcept { return uncompressedBytes_; }
	/// @brief Bytes the chunks took on disk (the tables not counted).
	[[nodiscard]] std::uint64_t compressedBytes() const noexcept { return compressedBytes_; }
	/// @brief Chunks written so far.
	[[nodiscard]] std::uint32_t chunkCount() const noexcept
	{
		return static_cast<std::uint32_t>(chunkLengths_.size());
	}

private:
	/// @brief Writes the header once: the first time a file or the finish arrives.
	bool start();
	Elv::Io::Device* device_ = nullptr;
	void* context_ = nullptr;            ///< One `ZSTD_CCtx`, hidden from this header.
	std::uint32_t chunkSize_ = PackageArchiveChunkSize;
	int level_ = 0;
	std::uint64_t position_ = 0;         ///< Bytes written so far: the writer's 64-bit cursor.
	std::vector<std::byte> manifest_;
	std::vector<PackageArchiveEntry> entries_;
	std::unordered_map<std::string, std::size_t> index_;
	std::vector<std::uint32_t> chunkLengths_;
	std::uint64_t uncompressedBytes_ = 0;
	std::uint64_t compressedBytes_ = 0;
	std::size_t deduplicatedFiles_ = 0;
	/// @brief Content identity of each added file: 128-bit FNV-1a plus the size (dedupe key).
	std::unordered_map<std::uint64_t, std::vector<std::size_t>> dedupeBuckets_;
	std::vector<std::uint64_t> contentHashHigh_;
	bool encrypted_ = false;
	bool started_ = false;
	std::array<std::byte, PackageArchiveSaltBytes> salt_ {};
	std::array<std::byte, PackageArchiveKeyBytes> key_ {};
	PackageArchiveStatus status_ = PackageArchiveStatus::Ok;
	bool finished_ = false;
};

} // namespace Io
} // namespace Euph
#endif // EUPHPACKAGEARCHIVE_HPP
