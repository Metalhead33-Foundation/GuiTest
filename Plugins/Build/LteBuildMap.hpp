#ifndef LTEBUILDMAP_HPP
#define LTEBUILDMAP_HPP
/**
 * @file LteBuildMap.hpp
 * @brief Clean-room parser for Build Engine `.MAP` v7 2.5D sector/portal levels.
 *
 * A Build v7 `.MAP` file stores a 22-byte header (version 7, player start pose and sector count)
 * followed by three flat binary arrays: 40-byte sectors, 32-byte walls (forming closed 2D loops
 * with `nextsector` portal links), and 44-byte sprites.
 *
 * @section ltebuild_map_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | little-endian reads | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | raw pointer casts |
 * | memory device | `Euph::Io::ConstBufferDevice` | a custom byte reader |
 */
#include <Build/BuildLib.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Build {

/** @brief One 2.5D sector in a Build v7 `.MAP` file (40 bytes on disk). */
struct BuildSector {
	static constexpr std::uint16_t kStatParallax = 0x0001u;
	static constexpr std::uint16_t kStatSloped = 0x0002u;
	static constexpr std::uint16_t kStatSwapXY = 0x0004u;
	static constexpr std::uint16_t kStatDoubleSmoosh = 0x0008u;
	static constexpr std::uint16_t kStatFlipX = 0x0010u;
	static constexpr std::uint16_t kStatFlipY = 0x0020u;
	static constexpr std::uint16_t kStatRelative = 0x0040u;

	std::int16_t wallPtr = 0;
	std::int16_t wallNum = 0;
	std::int32_t ceilingZ = 0;
	std::int32_t floorZ = 0;
	std::uint16_t ceilingStat = 0;
	std::uint16_t floorStat = 0;
	std::int16_t ceilingPicnum = 0;
	std::int16_t ceilingHeinum = 0;
	std::int8_t ceilingShade = 0;
	std::uint8_t ceilingPal = 0;
	std::uint8_t ceilingXPanning = 0;
	std::uint8_t ceilingYPanning = 0;
	std::int16_t floorPicnum = 0;
	std::int16_t floorHeinum = 0;
	std::int8_t floorShade = 0;
	std::uint8_t floorPal = 0;
	std::uint8_t floorXPanning = 0;
	std::uint8_t floorYPanning = 0;
	std::uint8_t visibility = 0;
	std::int16_t loTag = 0;
	std::int16_t hiTag = 0;
	std::int16_t extra = -1;

	/** @brief Build `loTag` marking a sector whose floor is the surface of water (Duke3D). */
	static constexpr std::int16_t kLoTagAboveWater = 1;
	/** @brief Build `loTag` marking an underwater sector whose ceiling is the water surface. */
	static constexpr std::int16_t kLoTagUnderwater = 2;
	/** @brief True when the ceiling is a parallax sky surface. */
	[[nodiscard]] bool isCeilingParallax() const noexcept
	{
		return (ceilingStat & kStatParallax) != 0u;
	}
	/** @brief True when the floor is a parallax sky surface. */
	[[nodiscard]] bool isFloorParallax() const noexcept
	{
		return (floorStat & kStatParallax) != 0u;
	}
};

/** @brief One 2D wall segment in a Build v7 `.MAP` file (32 bytes on disk). */
struct BuildWall {
	std::int32_t x = 0;
	std::int32_t y = 0;
	std::int16_t point2 = 0;
	std::int16_t nextWall = -1;
	std::int16_t nextSector = -1;
	std::uint16_t cstat = 0;
	std::int16_t picnum = 0;
	std::int16_t overPicnum = 0;
	std::int8_t shade = 0;
	std::uint8_t pal = 0;
	std::uint8_t xRepeat = 8;
	std::uint8_t yRepeat = 8;
	std::uint8_t xPanning = 0;
	std::uint8_t yPanning = 0;
	std::int16_t loTag = 0;
	std::int16_t hiTag = 0;
	std::int16_t extra = -1;
};

/** @brief One parsed Build Engine v7 `.MAP` level. */
struct MH_BUILD_API BuildMap {
	/// @brief Display name (from caller fallback).
	std::string name;
	/// @brief Format version (7).
	std::uint32_t version = 0;
	/// @brief Player start position in Build coordinates (`X`, `Y`, `Z` where `+Z` is down).
	std::int32_t startX = 0;
	std::int32_t startY = 0;
	std::int32_t startZ = 0;
	/// @brief Player start angle (`0..2047` maps to `0..360` degrees).
	std::int16_t startAngle = 0;
	/// @brief Starting sector index.
	std::int16_t startSector = 0;
	/// @brief Sector table.
	std::vector<BuildSector> sectors;
	/// @brief Wall table.
	std::vector<BuildWall> walls;
	/// @brief Sprite count validated in the file.
	std::uint16_t spriteCount = 0;
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the map parsed cleanly. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty() && !sectors.empty() && !walls.empty();
	}

	/**
	 * @brief Evaluates the exact Build `Z` height of a sector's floor or ceiling at `(px, py)`.
	 * @param sectorIndex Index into @ref sectors.
	 * @param ceiling True for ceiling height, false for floor height.
	 * @param px Build X coordinate.
	 * @param py Build Y coordinate.
	 * @return Build Z coordinate (`+Z` is downward).
	 */
	[[nodiscard]] float heightAt(std::size_t sectorIndex, bool ceiling, float px, float py) const noexcept;

	/**
	 * @brief Parses one Build v7 `.MAP` image.
	 * @param bytes Whole `.MAP` file payload.
	 * @param nameFallback Display name for the level.
	 * @return Parsed level; @ref error is non-empty on failure.
	 */
	[[nodiscard]] static BuildMap parse(std::span<const std::byte> bytes,
										std::string_view nameFallback = {});
};

} // namespace Build
} // namespace Lotte

#endif // LTEBUILDMAP_HPP
