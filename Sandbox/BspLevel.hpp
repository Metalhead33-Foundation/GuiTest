#ifndef SANDBOX_BSPLEVEL_HPP
#define SANDBOX_BSPLEVEL_HPP
/**
 * @file BspLevel.hpp
 * @brief **A demonstration-only reader** for one legacy BSP flavour, used to give the Sandbox
 *        something to look at.
 *
 * @warning **This is not the engine's map format and is not meant to become one.** BSP - and this
 *          particular revision of it - is proprietary to its game, tuned for a static, fully baked
 *          world, and has none of the properties a genre-agnostic engine wants (streaming, an
 *          editable authored form, a public specification). It is read here for exactly one reason:
 *          so "New Game" can show a real, recognisable level through the renderer without inventing
 *          content first. Nothing in Lotte, Elvavena or Euphemy knows this format exists; the reader
 *          lives in the Sandbox next to the other ad-hoc scenery.
 *
 * The format facts this file encodes were read from the files themselves: an `IBSP` header with
 * version `47`, a directory of 17 lumps (144 bytes of header), 44-byte draw vertices, 104-byte
 * surfaces and 128x128 RGB lightmaps. A surface is a planar polygon, a Bezier patch, a triangle
 * soup or a billboard/flare; the viewer draws the first and third - which is every surface that
 * contributes geometry in the maps at hand - and reports the rest instead of dropping them silently.
 *
 * @section sandbox_bsp_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | reading the file | `Elv::Io::Device` through PhysFS, so a `.pk3` archive is just a path | a zip reader |
 * | every vector | `glm` | a second math type |
 * | the byte cursor | `std::span<const std::byte>` and `std::memcpy` | a hand-rolled file layout |
 * | the vertex stream the GPU wants | `Gfx::MeshData` (`GFX/LteMeshData.hpp`), in the view | a second vertex container |
 *
 * The parser never touches a GPU or an image decoder: it hands back plain arrays, which is what lets
 * `UnitTests '[bsp]'` parse a synthetic archive without a device.
 */
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Sandbox {

/**
 * @brief One decoded level, as plain arrays.
 *
 * Addresses are stable for the level's lifetime; the view borrows them to build one vertex buffer
 * and one index buffer.
 */
struct BspLevel {
	/** @brief One surface: a texture, a lightmap and a range of indices. */
	struct Surface {
		/// @brief Index into @ref textures.
		std::uint32_t texture = 0;
		/// @brief Index into @ref lightmaps, or `-1` for a fullbright surface.
		std::int32_t lightmap = -1;
		/// @brief The surface's own kind: 1 planar, 2 patch, 3 triangle soup, 4 billboard/flare.
		std::uint32_t kind = 0;
		/// @brief First index of the surface in @ref surfaceIndices.
		std::uint32_t firstIndex = 0;
		/// @brief Number of indices the surface contributes.
		std::uint32_t indexCount = 0;
	};

	/** @brief One draw call: every surface that shares a texture and a lightmap. */
	struct Batch {
		/// @brief Index into @ref textures.
		std::uint32_t texture = 0;
		/// @brief Index into @ref lightmaps, or `-1`.
		std::int32_t lightmap = -1;
		/// @brief First index of the batch in @ref batchIndices.
		std::uint32_t firstIndex = 0;
		/// @brief Number of indices the batch draws.
		std::uint32_t indexCount = 0;
	};

	/** @brief One entry of the level's texture table, as the file spells it. */
	struct TextureName {
		/// @brief Shader path without an extension, for example `textures/example/wall01`.
		std::string name;
		/// @brief The format's surface flags word; opaque to this reader.
		std::uint32_t flags = 0;
		/// @brief The format's contents flags word; opaque to this reader.
		std::uint32_t contents = 0;
	};

	/// @brief Per-draw-vertex positions, in the file's order.
	std::vector<glm::fvec3> positions;
	/// @brief Per-draw-vertex base texture coordinates.
	std::vector<glm::fvec2> uvs;
	/// @brief Per-draw-vertex lightmap coordinates, in the 128x128 atlas coordinates of the file.
	std::vector<glm::fvec2> lightmapUvs;
	/// @brief Per-draw-vertex colours; the format bakes a light-grid sample here.
	std::vector<glm::fvec4> colours;
	/// @brief The level's index list, in the file's order.
	std::vector<std::uint32_t> indices;
	/// @brief The drawable triangles, rebuilt per surface (a fan is triangulated here).
	std::vector<std::uint32_t> surfaceIndices;
	/// @brief The index list reordered by batch, which is what the view uploads.
	std::vector<std::uint32_t> batchIndices;
	/// @brief Every surface the file describes.
	std::vector<Surface> surfaces;
	/// @brief The draw calls, one per (texture, lightmap) pair that occurs.
	std::vector<Batch> batches;
	/// @brief The texture table.
	std::vector<TextureName> textures;
	/// @brief The lightmaps, each `128 * 128 * 3` bytes of tightly packed RGB.
	std::vector<std::vector<std::byte>> lightmaps;
	/// @brief Where the level suggests the camera starts, from a player entity.
	glm::fvec3 startPosition { 0.0f, 0.0f, 0.0f };
	/// @brief The player entity's yaw, in degrees; the format's `angle` key.
	float startYawDegrees = 0.0f;
	/// @brief True when @ref startPosition came from an entity rather than staying at the
	///        origin, which is what lets the viewer prefer the author's own viewpoint.
	bool hasStart = false;
	/// @brief The world's own name (`worldspawn`'s `message`), or the file's stem.
	std::string name;
	/// @brief Why parsing failed; empty on success.
	std::string error;
	/// @brief Surfaces whose kind this viewer does not draw (patches, billboards, flares).
	std::uint32_t skippedSurfaces = 0;

	/// @brief True when the level parsed and has geometry to draw.
	[[nodiscard]] bool isValid() const noexcept { return error.empty() && !batches.empty(); }
	/// @brief Triangles the batch list draws.
	[[nodiscard]] std::uint32_t triangleCount() const noexcept
	{
		return static_cast<std::uint32_t>(batchIndices.size() / 3u);
	}

	/**
	 * @brief Parses one archive.
	 * @param bytes The whole file.
	 * @param nameFallback Name to use when the world has none (the file's stem).
	 * @return The level; @ref error says what is wrong when it is not valid.
	 *
	 * Every lump is bounds-checked against the file length before it is read, so a truncated or
	 * mislabelled file produces one message instead of undefined behaviour - which is the reason
	 * this is a parser and not a `reinterpret_cast`.
	 */
	[[nodiscard]] static BspLevel parse(std::span<const std::byte> bytes,
										const std::string& nameFallback = {});
};

} // namespace Sandbox

#endif // SANDBOX_BSPLEVEL_HPP

