#ifndef EUPHSAVESTORAGE_HPP
#define EUPHSAVESTORAGE_HPP

/**
 * @file EuphSaveStorage.hpp
 * @brief Platform user-data directory resolution and atomic save-slot persistence.
 *
 * Provides OS-standard writable directory resolution (XDG on Linux/Unix,
 * Application Support/Preferences/Caches on macOS, AppData on Windows,
 * internal storage on Android) and atomic temp-file + fsync + rename save
 * slots wrapped in a CRC-32C-checked envelope. Save-game schemas remain owned
 * by the application; callers may store raw bytes or `Elv::Io::VersionedArchive`
 * payloads.
 *
 * @section euph_savestorage_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Payload integrity check | `Elv::Util::crc32c` | a custom checksum or hash loop |
 * | In-memory archive staging | `Euph::Io::MemoryDevice`, `Euph::Io::ConstBufferDevice` | a raw byte-stream adapter |
 * | Versioned structured payloads | `Elv::Io::VersionedArchiveWriter`, `Elv::Io::VersionedArchiveReader` | a bespoke save-game schema |
 * | Writable file handle | `Euph::Io::File` / platform `fsync` + atomic rename | a game-specific save format |
 *
 * `SaveStorage` adds only directory resolution, quota checks, the 12-byte
 * `ESAV` CRC-32C envelope, and atomic temp-file replacement so callers never
 * expose half-written save slots across crashes.
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Euphemy/Config/EuphLib.hpp>

namespace Euph {
namespace Io {

/**
 * @enum UserDataDirectoryKind
 * @brief Category of platform-standard writable user directory.
 */
enum class UserDataDirectoryKind : std::uint8_t {
	/** Persistent save games and player progress. */
	SaveData = 0,
	/** User settings and configuration files. */
	Config,
	/** Regenerable caches and temporary artefacts. */
	Cache,
};

/**
 * @brief Resolves a platform-standard writable directory for @p appName.
 *
 * Rejects empty names, path separators (`/` or `\`), `..`, or a leading `.` by
 * returning an empty string. Does not create the directory on disk.
 *
 * @param appName Application identifier appended to the platform base directory.
 * @param kind Category of user data directory requested.
 * @return Resolved directory path, or an empty string if @p appName is invalid.
 */
[[nodiscard]] MH_EUPH_API std::string resolveUserDataDirectory(
	std::string_view appName,
	UserDataDirectoryKind kind = UserDataDirectoryKind::SaveData);

/**
 * @enum SaveStorageStatus
 * @brief Outcome reported by SaveStorage operations.
 */
enum class SaveStorageStatus : std::uint8_t {
	/** Operation succeeded. */
	Ok = 0,
	/** Slot name violated naming rules. */
	InvalidSlotName,
	/** Root directory could not be created or accessed. */
	DirectoryError,
	/** Write would exceed configured per-slot or total quota. */
	QuotaExceeded,
	/** Underlying filesystem read, write, sync, or rename failed. */
	IoError,
	/** Requested slot file does not exist. */
	NotFound,
	/** Slot envelope magic, version, checksum, or archive payload was invalid. */
	Corrupted,
};

/**
 * @brief Returns a stable lower-case name for @p status.
 * @param status Status code to stringify.
 * @return Static string view naming the status.
 */
[[nodiscard]] MH_EUPH_API std::string_view saveStorageStatusName(SaveStorageStatus status) noexcept;

/**
 * @struct SaveSlotInfo
 * @brief Metadata summary for one discovered save slot file.
 */
struct SaveSlotInfo {
	/** Logical slot name (without the `.esav` extension). */
	std::string name;
	/** Payload size in bytes (envelope header excluded when present). */
	std::uint64_t byteSize = 0;
	/** Last-modified timestamp in seconds since the Unix epoch (0 if unavailable). */
	std::uint64_t modifiedUnixSeconds = 0;
};

/**
 * @struct SaveStorageConfig
 * @brief Configuration controlling root path, quotas, and durability.
 */
struct SaveStorageConfig {
	/** Directory storing `<slot>.esav` files. */
	std::string rootDirectory;
	/** Maximum payload size in bytes per slot (0 means unlimited). */
	std::uint64_t maxSlotBytes = 0;
	/** Maximum combined payload size in bytes across all slots (0 means unlimited). */
	std::uint64_t maxTotalBytes = 0;
	/** When true, fsyncs both the temp file and parent directory on commit. */
	bool fsyncOnCommit = true;
};

/**
 * @class SaveStorage
 * @brief Atomic, CRC-32C-verified save-slot store rooted in one directory.
 *
 * Each slot is stored as `<rootDirectory>/<slot>.esav` with a 12-byte
 * little-endian header: magic `ESAV`, format version `1`, and the payload's
 * CRC-32C checksum. Writes go to a sibling hidden temporary file, optionally
 * `fsync()`, and atomically replace the target path via rename.
 */
class MH_EUPH_API SaveStorage {
public:
	/** Size in bytes of the `ESAV` envelope header preceding each slot payload. */
	static constexpr std::size_t kEnvelopeHeaderBytes = 12;

	/**
	 * @brief Constructs a save store with the supplied configuration.
	 * @param config Directory, quota, and durability settings.
	 */
	explicit SaveStorage(SaveStorageConfig config);

	/**
	 * @brief Returns the store configuration.
	 * @return Const reference to the active SaveStorageConfig.
	 */
	[[nodiscard]] const SaveStorageConfig& config() const noexcept { return config_; }

	/**
	 * @brief Validates a logical save-slot name.
	 *
	 * Accepts 1..128 characters from `[A-Za-z0-9._-]`, rejecting a leading `.`
	 * and any `..` substring so slot names cannot traverse directories or collide
	 * with hidden temporary files.
	 *
	 * @param slotName Candidate slot identifier.
	 * @return True if @p slotName is valid.
	 */
	[[nodiscard]] static bool isValidSlotName(std::string_view slotName) noexcept;

	/**
	 * @brief Returns the full filesystem path for @p slotName.
	 * @param slotName Logical slot identifier.
	 * @return `<rootDirectory>/<slotName>.esav`, or empty if @p slotName is invalid.
	 */
	[[nodiscard]] std::string slotPath(std::string_view slotName) const;

	/**
	 * @brief Atomically writes raw payload bytes into @p slotName.
	 * @param slotName Logical slot identifier.
	 * @param data Payload bytes to wrap and commit.
	 * @return SaveStorageStatus describing the outcome.
	 */
	[[nodiscard]] SaveStorageStatus writeRaw(
		std::string_view slotName,
		std::span<const std::byte> data) const;

	/**
	 * @brief Reads and CRC-32C-verifies payload bytes from @p slotName.
	 * @param slotName Logical slot identifier.
	 * @param out Vector populated with verified payload bytes on success.
	 * @return SaveStorageStatus describing the outcome.
	 */
	[[nodiscard]] SaveStorageStatus readRaw(
		std::string_view slotName,
		std::vector<std::byte>& out) const;

	/**
	 * @brief Stages an `Elv::Io::VersionedArchiveWriter` into memory and commits it atomically.
	 * @param slotName Logical slot identifier (also recorded as the archive package name).
	 * @param build Callback that writes fields into the provided archive writer.
	 * @param minorVersion Optional archive minor version stored in the header.
	 * @return SaveStorageStatus describing the outcome.
	 */
	[[nodiscard]] SaveStorageStatus writeArchive(
		std::string_view slotName,
		const std::function<bool(Elv::Io::VersionedArchiveWriter&)>& build,
		std::uint16_t minorVersion = 0) const;

	/**
	 * @brief Reads a verified save slot and parses it into @p reader.
	 *
	 * On success, @p reader is already opened with all fields loaded into memory;
	 * do not invoke `reader.open()` again after this function returns.
	 *
	 * @param slotName Logical slot identifier.
	 * @param reader Destination archive reader populated from the slot payload.
	 * @param backingStorage Vector populated with the raw verified slot bytes.
	 * @return SaveStorageStatus describing the outcome.
	 */
	[[nodiscard]] SaveStorageStatus readArchive(
		std::string_view slotName,
		Elv::Io::VersionedArchiveReader& reader,
		std::vector<std::byte>& backingStorage) const;

	/**
	 * @brief Deletes the file backing @p slotName if it exists.
	 * @param slotName Logical slot identifier.
	 * @return `Ok` on removal, `NotFound` if absent, or an error status.
	 */
	[[nodiscard]] SaveStorageStatus removeSlot(std::string_view slotName) const;

	/**
	 * @brief Checks whether a valid slot file currently exists for @p slotName.
	 * @param slotName Logical slot identifier.
	 * @return True if the slot file exists.
	 */
	[[nodiscard]] bool exists(std::string_view slotName) const;

	/**
	 * @brief Enumerates all committed `.esav` slots in @p rootDirectory, sorted by name.
	 * @return Vector of SaveSlotInfo records (hidden `.tmp.` files are skipped).
	 */
	[[nodiscard]] std::vector<SaveSlotInfo> listSlots() const;

	/**
	 * @brief Sums payload byte sizes across all committed slots in @p rootDirectory.
	 * @return Combined payload bytes across discovered slots.
	 */
	[[nodiscard]] std::uint64_t totalBytes() const;

private:
	SaveStorageConfig config_;
};

} // namespace Io
} // namespace Euph

#endif // EUPHSAVESTORAGE_HPP
