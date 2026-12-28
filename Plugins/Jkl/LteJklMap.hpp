#ifndef LTEJKLMAP_HPP
#define LTEJKLMAP_HPP
/**
 * @file LteJklMap.hpp
 * @brief Clean-room parser for Sith-engine `.jkl` ASCII 3D sector/portal levels.
 *
 * A `.jkl` file is a sectioned ASCII text document describing a true 3D portal-sector world:
 * `SECTION: MATERIALS`, `SECTION: GEORESOURCE` (colourmaps, world vertices, texel UVs, adjoin
 * portals, and polygon surfaces), `SECTION: SECTORS` (3D convex polyhedral cells with bounds,
 * ambient/tint and surface ranges), and `SECTION: THINGS` (entity placements including the player
 * spawn `walkplayer`).
 *
 * @section ltejkl_map_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | sector bounding box | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second AABB type |
 * | vectors | `glm::vec3`, `glm::vec2` | custom vector types |
 */
#include <Jkl/JklLib.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Jkl {

/** @brief One entry in `SECTION: MATERIALS`. */
struct JklMaterialRef {
	/// @brief Material filename (e.g. `01wall01.mat`).
	std::string name;
	/// @brief Horizontal tile factor.
	float xTile = 1.0f;
	/// @brief Vertical tile factor.
	float yTile = 1.0f;
};

/** @brief One portal link in `WORLD ADJOINS`. */
struct JklAdjoin {
	/// @brief Adjoin flags word (`0x1` visible, `0x2` passable, etc.).
	std::uint32_t flags = 0;
	/// @brief Index of the mirrored adjoin on the opposite sector's portal surface, or `-1`.
	std::int32_t mirror = -1;
	/// @brief Portal distance value recorded by the level editor.
	float dist = 0.0f;
	/// @brief Back-link populated after parsing: the surface index referencing this adjoin, or `-1`.
	std::int32_t surface = -1;
	/// @brief Back-link populated after parsing: the sector index owning that surface, or `-1`.
	std::int32_t sector = -1;
};

/** @brief One corner of a polygon surface in `WORLD SURFACES`. */
struct JklSurfaceVertex {
	/// @brief Index into @ref JklMap::vertices.
	std::uint32_t vertex = 0;
	/// @brief Index into @ref JklMap::texCoords, or `-1` when untextured (e.g. an open portal).
	std::int32_t texCoord = -1;
	/// @brief Baked per-vertex light intensity.
	float intensity = 1.0f;
};

/** @brief One polygon face belonging to a sector. */
struct JklSurface {
	/// @brief Surface flag bits: `0x200` marks a horizon sky, `0x400` a ceiling sky.
	static constexpr std::uint32_t kFlagHorizonSky = 0x200u;
	static constexpr std::uint32_t kFlagCeilingSky = 0x400u;
	/// @brief Face flag bit marking a double-sided surface.
	static constexpr std::uint32_t kFaceFlagDoubleSided = 0x1u;
	/// @brief Face flag bit marking a translucent surface (water, glass, energy fields).
	static constexpr std::uint32_t kFaceFlagTranslucent = 0x2u;

	/// @brief Index into @ref JklMap::materials, or `-1` for an open/material-less face.
	std::int32_t material = -1;
	/// @brief Surface flags word.
	std::uint32_t surfaceFlags = 0;
	/// @brief Face flags word.
	std::uint32_t faceFlags = 0;
	/// @brief Geometry mode (`0` = not drawn / open portal, `4` = textured polygon).
	std::uint32_t geoMode = 0;
	/// @brief Lighting mode.
	std::uint32_t lightMode = 0;
	/// @brief Texture mode.
	std::uint32_t texMode = 0;
	/// @brief Index into @ref JklMap::adjoins when this face is a portal, or `-1`.
	std::int32_t adjoin = -1;
	/// @brief Extra surface light intensity.
	float extraLight = 0.0f;
	/// @brief Polygon corners in winding order.
	std::vector<JklSurfaceVertex> vertices;
	/// @brief Inward unit normal (computed from the polygon vertices).
	glm::vec3 normal { 0.0f, 0.0f, 1.0f };
	/// @brief Owning sector index (populated from `SECTION: SECTORS`), or `-1`.
	std::int32_t sector = -1;

	/** @brief True when this surface is flagged as a horizon or ceiling sky. */
	[[nodiscard]] bool isSky() const noexcept
	{
		return (surfaceFlags & (kFlagHorizonSky | kFlagCeilingSky)) != 0u;
	}
	/** @brief True when this surface is flagged double-sided (`faceFlags & 0x1`). */
	[[nodiscard]] bool isDoubleSided() const noexcept
	{
		return (faceFlags & kFaceFlagDoubleSided) != 0u;
	}
	/** @brief True when this surface is flagged translucent (`faceFlags & 0x2`). */
	[[nodiscard]] bool isTranslucent() const noexcept
	{
		return (faceFlags & kFaceFlagTranslucent) != 0u;
	}
};

/** @brief One 3D convex sector in `SECTION: SECTORS`. */
struct JklSector {
	/// @brief Sector flag bit marking an underwater sector (`0x2`).
	static constexpr std::uint32_t kFlagUnderwater = 0x2u;
	/// @brief Sector flags word.
	std::uint32_t flags = 0;
	/** @brief True when this sector is flagged underwater (`flags & 0x2`). */
	[[nodiscard]] bool isUnderwater() const noexcept
	{
		return (flags & kFlagUnderwater) != 0u;
	}
	/// @brief Sector ambient light in `[0, 1]`.
	float ambientLight = 0.0f;
	/// @brief Sector extra light.
	float extraLight = 0.0f;
	/// @brief Index into @ref JklMap::colormaps.
	std::int32_t colormap = 0;
	/// @brief Sector tint colour.
	glm::vec3 tint { 0.0f };
	/// @brief World-space bounding box of the sector.
	Elv::Util::Aabb bounds {};
	/// @brief Sector center point.
	glm::vec3 center { 0.0f };
	/// @brief Bounding radius around @ref center.
	float radius = 0.0f;
	/// @brief First surface index in @ref JklMap::surfaces.
	std::uint32_t firstSurface = 0;
	/// @brief Number of surfaces owned by this sector.
	std::uint32_t surfaceCount = 0;
};

/**
 * @brief One parsed `.jkl` 3D sector/portal level.
 */
struct MH_JKL_API JklMap {
	/// @brief Level display name (from caller fallback).
	std::string name;
	/// @brief Material table from `SECTION: MATERIALS`.
	std::vector<JklMaterialRef> materials;
	/// @brief Colourmap filenames from `WORLD COLORMAPS`.
	std::vector<std::string> colormaps;
	/// @brief World-space vertices (Z-up, Sith units).
	std::vector<glm::vec3> vertices;
	/// @brief Texel-space texture coordinates from `WORLD TEXTURE VERTICES`.
	std::vector<glm::vec2> texCoords;
	/// @brief Portal adjoin table from `WORLD ADJOINS` (with `surface` and `sector` linked).
	std::vector<JklAdjoin> adjoins;
	/// @brief All world surfaces from `WORLD SURFACES`.
	std::vector<JklSurface> surfaces;
	/// @brief All 3D sectors from `SECTION: SECTORS`.
	std::vector<JklSector> sectors;
	/// @brief Player spawn position (`walkplayer` from `SECTION: THINGS`).
	glm::vec3 startPosition { 0.0f };
	/// @brief Player spawn yaw in degrees.
	float startYawDegrees = 0.0f;
	/// @brief Player spawn sector index, or `-1`.
	std::int32_t startSector = -1;
	/// @brief True when a `walkplayer` spawn was found.
	bool hasStart = false;
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the level parsed with at least one sector and surface. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty() && !sectors.empty() && !surfaces.empty();
	}

	/**
	 * @brief Parses one `.jkl` ASCII document.
	 * @param text Raw `.jkl` text.
	 * @param nameFallback Display name for the level.
	 * @return The parsed level; @ref error describes any failure.
	 */
	[[nodiscard]] static JklMap parse(std::string_view text, std::string_view nameFallback = {});
};

} // namespace Jkl
} // namespace Lotte

#endif // LTEJKLMAP_HPP
