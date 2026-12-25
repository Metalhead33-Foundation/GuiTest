#ifndef LTEJKLARCHIVE_HPP
#define LTEJKLARCHIVE_HPP
/**
 * @file LteJklArchive.hpp
 * @brief Clean-room reader for GOB 2.0 (`GOB `) container archives used by Sith-engine levels.
 *
 * A GOB 2.0 archive is a flat directory: a 12-byte header (`"GOB "`, version `0x14`, directory
 * offset), a 32-bit entry count at that offset, and `count` 136-byte entries (`offset`, `length`,
 * 128-byte null-terminated relative path). Every read goes through `Elv::Io::Device`, so the same
 * reader serves both in-memory buffers (`Euph::Io::ConstBufferDevice`, used by unit tests) and
 * on-disk archives without loading the entire container into RAM.
 *
 * @section ltejkl_archive_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | binary stream & endianness | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | a second binary cursor |
 * | file/memory I/O abstraction | `Elv::Io::Device`, `Euph::Io::ConstBufferDevice` | a custom file wrapper |
 */
#include <Jkl/JklLib.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Jkl {

/** @brief One file entry recorded in a GOB 2.0 archive directory. */
struct GobEntry {
	/// @brief Relative path inside the archive (normalized `/` separators).
	std::string path;
	/// @brief Byte offset of the entry's payload from the start of the archive.
	std::uint32_t offset = 0;
	/// @brief Payload length in bytes.
	std::uint32_t length = 0;
};

/**
 * @brief Parsed directory of one GOB 2.0 archive, with case-insensitive path lookup.
 *
 * Call @ref parseDirectory to index an archive from any seekable `Elv::Io::Device`, then
 * @ref readEntry to fetch a single file's bytes on demand.
 */
class MH_JKL_API GobArchive {
public:
	/**
	 * @brief Parses the header and directory of a GOB 2.0 archive from @p device.
	 * @param device Seekable device positioned anywhere; read from offset 0.
	 * @param totalSize Total byte size of the archive, used to bounds-check every entry.
	 * @return True when the header and every entry range are valid.
	 */
	bool parseDirectory(Elv::Io::Device& device, std::uint64_t totalSize);

	/**
	 * @brief Convenience overload that parses a GOB 2.0 archive from an in-memory byte span.
	 * @param bytes Whole archive image.
	 * @return True when valid.
	 */
	bool parse(std::span<const std::byte> bytes);

	/** @brief True when a valid directory has been parsed. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error_.empty() && valid_;
	}

	/** @brief Why parsing failed; empty on success. */
	[[nodiscard]] const std::string& error() const noexcept
	{
		return error_;
	}

	/** @brief All entries in archive order. */
	[[nodiscard]] const std::vector<GobEntry>& entries() const noexcept
	{
		return entries_;
	}

	/**
	 * @brief Looks up an entry by path (case- and slash-insensitive) or by basename.
	 * @param path Relative path (e.g. `mat/wall.mat` or `wall.mat`).
	 * @return Pointer to the matching entry, or null when absent.
	 */
	[[nodiscard]] const GobEntry* find(std::string_view path) const noexcept;

	/**
	 * @brief Reads one entry's payload bytes from @p device.
	 * @param device The same archive device passed to @ref parseDirectory.
	 * @param entry Entry obtained from @ref entries or @ref find.
	 * @return Payload bytes; empty when @p entry has zero length or the read fails.
	 */
	[[nodiscard]] static std::vector<std::byte> readEntry(Elv::Io::Device& device,
														  const GobEntry& entry);

	/**
	 * @brief Normalizes an archive path to lowercase with `/` separators and no leading `/`.
	 * @param path Raw path string.
	 * @return Normalized lookup key.
	 */
	[[nodiscard]] static std::string normalizePath(std::string_view path);

private:
	std::vector<GobEntry> entries_;
	std::unordered_map<std::string, std::size_t> byPath_;
	std::unordered_map<std::string, std::size_t> byBasename_;
	bool valid_ = false;
	std::string error_;
};

} // namespace Jkl
} // namespace Lotte

#endif // LTEJKLARCHIVE_HPP
