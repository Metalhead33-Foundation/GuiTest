#ifndef ELVVERSIONEDARCHIVE_HPP
#define ELVVERSIONEDARCHIVE_HPP
/**
 * @file ElvVersionedArchive.hpp
 * @brief Versioned property/package metadata archive over an `Elv::Io::Device`.
 *
 * A file stores a magic, format major/minor, the package name, an interned name table, package
 * dependencies (name + version) and framed fields `(name, 4-byte tag, type, payload)`. Readers
 * accept any minor version of the current major, skip unknown field types, and report bad
 * magic, unsupported major or truncated input through `ArchiveStatus`. Values are the four
 * scalar kinds (`bool`, `int64_t`, `double`, `string`) plus raw bytes.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Elv {
namespace Io {

/// @brief File magic: the bytes `ELVA` in big-endian order.
inline constexpr std::uint32_t ArchiveMagic = 0x454C5641u;
/// @brief Format major version this build writes and the only one it reads.
inline constexpr std::uint16_t ArchiveFormatMajor = 1;

/** @brief How an archive operation ended. */
enum class ArchiveStatus : std::uint8_t {
	Ok,                 ///< Completed.
	DeviceError,        ///< The device refused a read or write.
	BadMagic,           ///< Not an archive stream.
	UnsupportedVersion, ///< Major version mismatch.
	BadTag,             ///< A name index is out of range or a field is malformed.
	TypeMismatch,       ///< A payload does not decode as its declared type.
	Truncated           ///< The stream ended before the archive did.
};

/// @brief Stable lower-case name of an archive status.
[[nodiscard]] MH_UTIL_API std::string_view archiveStatusName(ArchiveStatus status) noexcept;

/// @brief One archived property value.
using ArchiveValue = std::variant<bool, std::int64_t, double, std::string, std::vector<std::byte>>;

/** @brief One archived field: interned name, four-byte tag and value. */
struct ArchiveField {
	std::string name;  ///< Field name.
	std::uint32_t tag = 0; ///< Caller-defined tag (`'MANI'`, `'PROP'`, ...).
	ArchiveValue value;    ///< Typed value.
};

/** @brief One package dependency recorded in the archive header. */
struct ArchiveDependency {
	std::string name;         ///< Package name.
	std::uint16_t version = 1; ///< Required package version.
};

/** @brief Buffering writer; `finish()` emits the complete archive and flushes the device. */
class MH_UTIL_API VersionedArchiveWriter {
public:
	/// @brief Prepares a writer; @p minorVersion is the package's own version in the header.
VersionedArchiveWriter(Elv::Io::Device& device, std::string packageName,
std::uint16_t minorVersion = 0);
/// @brief Replaces the dependency list written by @ref finish.
void setDependencies(std::vector<ArchiveDependency> dependencies);
/// @brief Appends one field; false for an empty name or a duplicate `(name, tag)`.
bool write(std::string name, std::uint32_t tag, ArchiveValue value);
/// @brief Writes header, tables and fields, then flushes; false on device failure.
bool finish();
/// @brief Status of the last write or finish.
[[nodiscard]] ArchiveStatus status() const noexcept { return status_; }
/// @brief Fields buffered so far.
[[nodiscard]] std::size_t fieldCount() const noexcept { return fields_.size(); }

private:
Elv::Io::Device* device_ = nullptr;
std::string packageName_;
std::uint16_t minorVersion_ = 0;
std::vector<ArchiveField> fields_;
std::vector<ArchiveDependency> dependencies_;
ArchiveStatus status_ = ArchiveStatus::Ok;
};

/** @brief Parser; `open()` loads the whole archive into memory. */
class MH_UTIL_API VersionedArchiveReader {
public:
/// @brief Prepares a reader over @p device.
explicit VersionedArchiveReader(Elv::Io::Device& device) noexcept : device_(&device) {}
/// @brief Reads and validates the archive; false when @ref status is not `Ok`.
bool open();
/// @brief Status of the last open. 
[[nodiscard]] ArchiveStatus status() const noexcept { return status_; }
[[nodiscard]] const std::string& packageName() const noexcept { return packageName_; }
[[nodiscard]] std::uint16_t majorVersion() const noexcept { return majorVersion_; }
[[nodiscard]] std::uint16_t minorVersion() const noexcept { return minorVersion_; }
[[nodiscard]] const std::vector<ArchiveDependency>& dependencies() const noexcept
{
return dependencies_;
}
[[nodiscard]] const std::vector<ArchiveField>& fields() const noexcept { return fields_; }
/// @brief First field with @p name and @p tag, or null.
[[nodiscard]] const ArchiveField* find(std::string_view name, std::uint32_t tag) const noexcept;
/// @brief Value of a field, or null when absent.
[[nodiscard]] std::optional<ArchiveValue> get(std::string_view name, std::uint32_t tag) const;
/// @brief Typed reads with a fallback when absent or of another type.
[[nodiscard]] bool readBool(std::string_view name, std::uint32_t tag, bool fallback = false) const noexcept;
/// @brief Typed read with fallback when absent or of another type.
[[nodiscard]] std::int64_t readInt(std::string_view name, std::uint32_t tag,
std::int64_t fallback = 0) const noexcept;
/// @brief Typed read with fallback when absent or of another type.
[[nodiscard]] double readFloat(std::string_view name, std::uint32_t tag,
double fallback = 0.0) const noexcept;
/// @brief Typed read with fallback when absent or of another type.
[[nodiscard]] std::string readString(std::string_view name, std::uint32_t tag,
std::string fallback = {}) const;
/// @brief Raw bytes of a field, or empty when absent or not bytes.
[[nodiscard]] std::vector<std::byte> readBytes(std::string_view name,
std::uint32_t tag) const;

private:
Elv::Io::Device* device_ = nullptr;
ArchiveStatus status_ = ArchiveStatus::Ok;
std::string packageName_;
std::uint16_t majorVersion_ = 0;
std::uint16_t minorVersion_ = 0;
std::vector<ArchiveDependency> dependencies_;
std::vector<ArchiveField> fields_;
};

} // namespace Io
} // namespace Elv
#endif // ELVVERSIONEDARCHIVE_HPP
