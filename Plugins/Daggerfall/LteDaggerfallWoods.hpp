#ifndef LTEDAGGERFALLWOODS_HPP
#define LTEDAGGERFALLWOODS_HPP
/**
 * @file LteDaggerfallWoods.hpp
 * @brief Clean-room streaming reader for Daggerfall's `WOODS.WLD` 1000x500 Iliac Bay heightmap
 *        world: indexes the header and macro map once, then streams individual 5x5 cell detail
 *        blocks on demand from `Elv::Io::Device`.
 *
 * @section ltedaggerfall_woods_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | file/memory I/O | `Elv::Io::Device`, `Euph::Io::ConstBufferDevice` | a custom file wrapper |
 * | little-endian reads | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | raw pointer casts |
 */
#include <Daggerfall/DaggerfallLib.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Daggerfall {

/** @brief One streamed 5x5 detail heightmap block for a single `WOODS.WLD` map pixel. */
struct WoodsCellData {
	/// @brief 5x5 row-major detail elevation samples (`0..255`).
	std::array<std::uint8_t, 25u> detail {};
	/// @brief Macro base elevation for this map pixel (`0..255`).
	std::uint8_t macroHeight = 0;
};

/**
 * @brief Disk-backed streaming reader for `WOODS.WLD`.
 *
 * Opening reads only the 144-byte header and the compact macro elevation map; the ~26 MB of
 * per-cell `5x5` detail blocks remain on disk and are fetched on demand by @ref readCell.
 */
class MH_DAGGERFALL_API WoodsReader {
public:
	/**
	 * @brief Parses the `WOODS.WLD` header and macro elevation map from @p device.
	 * @param device Seekable device positioned anywhere.
	 * @param totalSize Total byte size of `WOODS.WLD`.
	 * @return True when valid.
	 */
	bool open(Elv::Io::Device& device, std::uint64_t totalSize);

	/**
	 * @brief Convenience overload for an in-memory `WOODS.WLD` byte span (used by unit tests).
	 * @param bytes Whole file image.
	 * @return True when valid.
	 */
	bool parse(std::span<const std::byte> bytes);

	/** @brief True when @ref open succeeded. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return valid_ && error_.empty();
	}
	/** @brief Why @ref open failed; empty on success. */
	[[nodiscard]] const std::string& error() const noexcept
	{
		return error_;
	}
	/** @brief World width in map pixels (`1000` for Iliac Bay). */
	[[nodiscard]] std::uint32_t width() const noexcept
	{
		return width_;
	}
	/** @brief World height in map pixels (`500` for Iliac Bay). */
	[[nodiscard]] std::uint32_t height() const noexcept
	{
		return height_;
	}

	/**
	 * @brief Macro base elevation (`0..255`) at `(mapX, mapY)` (clamped to world bounds).
	 * @param mapX Horizontal map pixel coordinate.
	 * @param mapY Vertical map pixel coordinate.
	 * @return Macro elevation byte.
	 */
	[[nodiscard]] std::uint8_t macroHeightAt(std::int32_t mapX, std::int32_t mapY) const noexcept;

	/**
	 * @brief Streams one cell's 5x5 detail heightmap from @p device on demand.
	 * @param device The same `WOODS.WLD` device passed to @ref open.
	 * @param mapX Horizontal map pixel coordinate (clamped to `[0, width - 1]`).
	 * @param mapY Vertical map pixel coordinate (clamped to `[0, height - 1]`).
	 * @return The streamed cell's macro + 5x5 detail samples.
	 */
	[[nodiscard]] WoodsCellData readCell(Elv::Io::Device& device, std::int32_t mapX,
										 std::int32_t mapY) const;

private:
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	std::uint32_t offsetTableStart_ = 144u;
	std::uint32_t heightMapOffset_ = 0;
	std::uint64_t totalSize_ = 0;
	std::vector<std::uint8_t> macroMap_;
	bool valid_ = false;
	std::string error_;
};

} // namespace Daggerfall
} // namespace Lotte

#endif // LTEDAGGERFALLWOODS_HPP
