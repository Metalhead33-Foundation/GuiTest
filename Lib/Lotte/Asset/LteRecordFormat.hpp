#ifndef LTERECORDFORMAT_HPP
#define LTERECORDFORMAT_HPP
/**
 * @file LteRecordFormat.hpp
 * @brief The frame the skeleton, skin, morph and clip records share: header, status and limits.
 *
 * `.lskel`, `.lskin`, `.lmorph` and `.lanim`
 * ([`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.3.6) are positional records
 * that differ only in their field list. Everything that is true of all four lives here, so the
 * four headers next to this one carry no copy of it:
 *
 * | Part | Shape | Rule |
 * |---|---|---|
 * | Header | `u32 magic`, `u16 major`, `u16 minor`, `u16 flags` | [`docs/BINARY_FORMATS.md`](../../../docs/BINARY_FORMATS.md) §2 and §6: the magic must match, the major must be the reader's own, a newer minor is read as far as the reader's own fields reach, and `flags` must be 0 |
 * | Byte order | big endian, every scalar through `Elv::Io::DataStream` | §3.1; a `float` is a big-endian IEEE-754 word, never a struct dump |
 * | Strings | `u32` count (including the null) then the characters | the stream's `std::string` form, but the count is validated *before* the read - `DataStream` does not check a short read (§3.2) |
 * | Counts | `u32`, checked against `RecordPayloadLimit` | §4: nothing is resized on a count the payload cannot satisfy |
 * | Status | `RecordStatus`, a message, and an `std::optional` payload | §8 item 7 |
 *
 * Compression and encryption are device layers (`Elvavena::Io::ZstdCompressor`,
 * `CryptoProxyDevice`), exactly as `GFX/LteMeshFormat.hpp` documents; no record has a codec field.
 *
 * @section lte_record_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | byte order and scalar/string framing | `Elv::Io::DataStream<Elv::Util::Endian::Big>` (`ElvDataStream.hpp`) | a second endian helper |
 * | the status / message / optional result shape | `Gfx::MeshReadResult`, `Gfx::MeshFileStatus` (`GFX/LteMeshFormat.hpp`) | a second result vocabulary |
 * | the payload ceiling | `Gfx::MeshFilePayloadLimit` | a per-format allocation rule |
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Lotte {
namespace Asset {

/// @brief The stream type every record file is read and written through.
using RecordStream = Elv::Io::DataStream<Elv::Util::Endian::Big>;

/// @brief Largest payload any record accepts, in bytes (512 MiB, `MeshFilePayloadLimit`'s size).
///
/// A morph record is the reason it is this large: a 96k-vertex face with 52 ARKit targets
/// and position+normal deltas is over 100 MiB, and refusing it would refuse a real head.
inline constexpr std::size_t RecordPayloadLimit = 512u * 1024u * 1024u;

/// @brief Largest single string any record accepts (1 MiB).
///
/// Strings are names; the bulk is always counted arrays, so the string ceiling stays well
/// below the payload ceiling: a corrupt length word cannot make a reader reserve 512 MiB
/// before it has seen a byte of content.
inline constexpr std::size_t RecordStringLimit = 1u << 20;

/// @brief How a record read or write ended.
enum class RecordStatus : std::uint8_t {
	Ok,            ///< The operation completed.
	DeviceError,   ///< The device refused a read or a write, or is not open.
	BadMagic,      ///< The stream does not start with the record's magic.
	BadVersion,    ///< The major is not the one this build reads.
	BadFlags,      ///< The reserved flags word is not zero.
	BadLayout,     ///< A field contradicts another field or a rule of the record.
	Truncated      ///< The stream ended before the record did.
};

/// @brief A write's outcome: the status and, on failure, a one-sentence reason.
struct RecordWriteResult {
	RecordStatus status = RecordStatus::Ok; ///< How the write ended.
	std::string message;                    ///< Why it failed; empty on success.
	/// @brief True when the whole record was written.
	[[nodiscard]] bool ok() const noexcept { return status == RecordStatus::Ok; }
};

/// @brief The magic, version and flags word every record starts with.
struct RecordHeader {
	std::uint32_t magic = 0; ///< Four non-palindromic ASCII bytes.
	std::uint16_t major = 0; ///< Breaking version: the reader accepts its own only.
	std::uint16_t minor = 0; ///< Additive version: fields are appended, never moved.
	std::uint16_t flags = 0; ///< Reserved: written 0, and a non-zero word is refused.
};

/**
 * @brief Reads and validates a record header.
 * @param stream Stream positioned at the header.
 * @param magic The record's magic.
 * @param major The major this reader implements.
 * @param header Receives the fields as read.
 * @param message Receives a reason when a field is refused.
 * @return `Ok`, or `BadMagic`/`BadVersion`/`BadFlags`/`DeviceError`.
 *
 * A minor newer than the reader's is accepted: the record is positional and append-only, so
 * this reader stops after its own last field and ignores whatever a newer writer appended.
 */
[[nodiscard]] MH_LOTTE_API RecordStatus readRecordHeader(RecordStream& stream, std::uint32_t magic,
		std::uint16_t major, RecordHeader& header, std::string& message);

/// @brief Writes a record header: @p magic, @p major, @p minor and a zero flags word.
MH_LOTTE_API void writeRecordHeader(RecordStream& stream, std::uint32_t magic, std::uint16_t major,
		std::uint16_t minor);

/**
 * @brief Reads one length-prefixed string, validating its count before the read.
 * @param stream Stream positioned at the string.
 * @param text Receives the characters, without the terminator.
 * @param message Receives a reason when the string is refused.
 * @return `Ok`, or `BadLayout` (an impossible count), `Truncated` (the bytes ended early, or the terminator is not 0) or `DeviceError`.
 */
[[nodiscard]] MH_LOTTE_API RecordStatus readRecordString(RecordStream& stream, std::string& text,
		std::string& message);

/**
 * @brief Writes one length-prefixed string in the stream's counted-with-null form.
 * @param stream Stream to write to.
 * @param text Characters.
 * @return False when the string is longer than `RecordStringLimit`.
 */
[[nodiscard]] MH_LOTTE_API bool writeRecordString(RecordStream& stream, std::string_view text);

/**
 * @brief Reads a count and checks it against the caller limit and the payload ceiling.
 * @param stream Stream positioned at the count.
 * @param count Receives the count.
 * @param limit Largest value the caller accepts for this count.
 * @param minimumBytes Bytes each counted item needs at least (1 when unknown).
 * @param what Name of the count, for the message.
 * @param message Receives a reason when the count is refused.
 * @return `Ok`, or `BadLayout` when the count is past the limit or the payload ceiling.
 */
[[nodiscard]] MH_LOTTE_API RecordStatus readRecordCount(RecordStream& stream, std::uint32_t& count,
		std::uint32_t limit, std::size_t minimumBytes, const char* what, std::string& message);

} // namespace Asset
} // namespace Lotte

#endif // LTERECORDFORMAT_HPP
