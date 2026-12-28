#ifndef LTEBSPMAP_HPP
#define LTEBSPMAP_HPP
/**
 * @file LteBspMap.hpp
 * @brief One IBSP level as plain arrays: the header, the seventeen lumps and a bounds-checked
 *        parser for revisions 46 and 47.
 *
 * The file is a directory of jumps into one flat image: a magic, a version, seventeen
 * `(offset, length)` entries and then the data. Everything a level is - the BSP tree, the
 * surfaces, the vertices, the lightmaps, the visibility bit matrix and the entity text - is one
 * of those lumps, and this header names each of them as its own array.
 *
 * @section ltebsp_versions Revisions 46 and 47
 *
 * Two revisions are read, and they share the lump order and every structure's layout:
 *
 * | Fact | 46 | 47 |
 * |---|---|---|
 * | header | 144 bytes: magic, version, 17 lump entries | the same |
 * | lumps | entities .. visibility, 17 of them | the same |
 * | draw vertex / surface / texture entry | 44 / 104 / 72 bytes | the same |
 * | lightmap | 128 x 128 tightly packed RGB | the same |
 * | surface kinds | planar, patch, triangle soup, flare | the same plus foliage |
 * | surface/contents flag words | 32 bits each | 32 bits each, game-specific bits - kept opaque |
 *
 * A file that declares any other version is refused by name, never guessed at. The flag words
 * are carried as opaque integers because a level's materials are not this plugin's business: a
 * consumer that wants them maps its own meanings onto `BspTexture::surfaceFlags`.
 *
 * @section ltebsp_cleanroom Provenance
 *
 * The layout above was written from the published description of the format and from the files
 * themselves; it is an original description in this tree's terms (glm, `Elv::Util::Plane`,
 * `Elv::Util::Aabb`, `std::span`, `std::vector`) and no code from any engine that reads the
 * format was copied. That is deliberate: the common implementations of this format are
 * copyleft, and a plugin carrying one would have to carry its licence.
 *
 * @section ltebsp_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | a plane | `Elv::Util::Plane` (`ElvBounds.hpp`) | a second plane equation convention |
 * | a node or leaf bound | `Elv::Util::Aabb` | a second bounding box |
 * | the byte cursor | `std::span<const std::byte>` and little-endian reads | a hand-rolled file layout |
 * | the vertex | `glm::vec3` / `glm::vec2` / `glm::u8vec4` | a second vertex struct in the parser |
 * | the frustum (in the culler) | `Elv::Util::Frustum` | a second plane extraction |
 *
 * The parser touches no GPU and no image decoder: it hands back arrays, which is what lets the
 * suite parse a synthetic archive without a device.
 */
#include <Bsp/BspLib.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lotte {
namespace Bsp {

/** @brief The two format revisions this plugin reads. */
enum class BspVersion : std::uint32_t {
	Ibsp46 = 46, ///< Revision 46.
	Ibsp47 = 47, ///< Revision 47: revision 46 plus the foliage surface kind.
};

/** @brief The seventeen lumps, in the order the directory lists them. */
enum class BspLump : std::uint32_t {
	Entities = 0, ///< Entity key/value text, `{ "key" "value" }` blocks.
	Textures = 1, ///< The shader table: a 64-byte name and two flag words.
	Planes = 2, ///< The splitting planes the nodes and brush sides address.
	Nodes = 3, ///< The BSP tree's interior nodes.
	Leafs = 4, ///< The BSP tree's leaves, with their surface ranges.
	LeafSurfaces = 5, ///< Surface indices, grouped per leaf.
	LeafBrushes = 6, ///< Brush indices, grouped per leaf (collision only).
	Models = 7, ///< The world model and its submodels.
	Brushes = 8, ///< Collision brushes.
	BrushSides = 9, ///< Collision brush sides.
	Vertices = 10, ///< 44-byte draw vertices.
	Indices = 11, ///< 32-bit triangle indices, grouped per surface.
	Fogs = 12, ///< Fog volumes.
	Surfaces = 13, ///< 104-byte surfaces.
	Lightmaps = 14, ///< 128 x 128 RGB lightmaps.
	LightGrid = 15, ///< Baked grid samples (not read here).
	Visibility = 16, ///< The cluster visibility bit matrix.
	Count ///< Number of lumps the directory holds.
};

/** @brief What a surface is, as the file's surface-kind word spells it. */
enum class BspSurfaceKind : std::uint32_t {
	Bad = 0, ///< Invalid or unset.
	Planar = 1, ///< A convex polygon of `firstVertex`..`vertexCount` vertices.
	Patch = 2, ///< A quadratic Bezier patch (`patchWidth` x `patchHeight` control points).
	TriangleSoup = 3, ///< A raw triangle list of `indexCount` indices.
	Flare = 4, ///< A billboard / light flare.
	Foliage = 5, ///< Foliage (revision 47 only).
};

/** @brief One lump's byte range inside the file, as the header spells it. */
struct BspLumpRange {
	/// @brief First byte of the lump.
	std::uint32_t offset = 0;
	/// @brief Length of the lump in bytes.
	std::uint32_t length = 0;
};

/**
 * @brief One interior node of the BSP tree.
 *
 * The plane divides the node's space: a point in front of it (`signedDistance >= 0` on
 * `planes[plane]`) belongs to `children[0]`, a point behind it to `children[1]`. A child is a
 * node index when it is non-negative and the leaf at `-(child + 1)` when it is negative - which
 * is the format's own encoding.
 */
struct BspNode {
	/// @brief Index into @ref BspMap::planes.
	std::uint32_t plane = 0;
	/// @brief Child in front of the plane (`children[0]`) and behind it (`children[1]`); negative
	///        means a leaf, `-(index + 1)`.
	std::int32_t children[2]{0, 0};
	/// @brief The node's world-space bounds (a conservative box, not a tight fit).
	Elv::Util::Aabb bounds{};
};

/** @brief One leaf of the BSP tree: a convex region, its surface range and its visibility cluster. */
struct BspLeaf {
	/// @brief Cluster index into @ref BspVisibility, or `-1` when the leaf has none.
	std::int32_t cluster = -1;
	/// @brief The leaf's area id, which the format records for the game layer.
	std::int32_t area = 0;
	/// @brief The leaf's world-space bounds.
	Elv::Util::Aabb bounds{};
	/// @brief First entry in @ref BspMap::leafSurfaces.
	std::uint32_t firstSurface = 0;
	/// @brief Number of entries this leaf owns in @ref BspMap::leafSurfaces.
	std::uint32_t surfaceCount = 0;
	/// @brief First entry in the leaf-brush lump (collision only).
	std::uint32_t firstBrush = 0;
	/// @brief Number of leaf-brush entries (collision only).
	std::uint32_t brushCount = 0;
};

/** @brief One surface: a texture, a lightmap rectangle and a range of vertices and indices. */
struct BspSurface {
	/// @brief Index into @ref BspMap::textures, or @ref BspMap::NoTexture.
	std::uint32_t texture = 0;
	/// @brief Index into the fog lump, or `-1`.
	std::int32_t fog = -1;
	/// @brief What the surface is; only planar and triangle soup carry drawable triangles.
	BspSurfaceKind kind = BspSurfaceKind::Bad;
	/// @brief First draw vertex of the surface in @ref BspMap::vertices.
	std::uint32_t firstVertex = 0;
	/// @brief Number of vertices the surface owns; a planar polygon's corner count.
	std::uint32_t vertexCount = 0;
	/// @brief First index of the surface in @ref BspMap::indices.
	std::uint32_t firstIndex = 0;
	/// @brief Number of indices the surface owns.
	std::uint32_t indexCount = 0;
	/// @brief Index into the lightmap array, or `-1` for an unlit (fullbright) surface.
	std::int32_t lightmap = -1;
	/// @brief The lightmap rectangle inside the lightmap's 128 x 128 image: left texel.
	std::uint32_t lightmapX = 0;
	/// @brief Top edge of the lightmap rectangle, in texels.
	std::uint32_t lightmapY = 0;
	/// @brief Width of the lightmap rectangle, in texels.
	std::uint32_t lightmapWidth = 0;
	/// @brief Height of the lightmap rectangle, in texels.
	std::uint32_t lightmapHeight = 0;
	/// @brief Origin of the lightmap projection, in world units.
	glm::vec3 lightmapOrigin{0.0f};
	/// @brief Projection axes: `[0]` the normal, `[1]` and `[2]` the s and t tangents.
	std::array<glm::vec3, 3> lightmapAxes{glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
	/// @brief Patch control-point columns (0 for a non-patch surface).
	std::uint32_t patchWidth = 0;
	/// @brief Patch control-point rows (0 for a non-patch surface).
	std::uint32_t patchHeight = 0;
};

/** @brief One draw vertex, as the file stores it. */
struct BspVertex {
	/// @brief Position, in the level's world space.
	glm::vec3 position{0.0f};
	/// @brief Base texture coordinates.
	glm::vec2 uv{0.0f};
	/// @brief Lightmap coordinates, in the 128 x 128 lightmap image's texel space.
	glm::vec2 lightmapUv{0.0f};
	/// @brief Surface normal.
	glm::vec3 normal{0.0f};
	/// @brief Baked per-vertex colour (the format stores four bytes).
	glm::u8vec4 colour{255u, 255u, 255u, 255u};
};

/** @brief The world model or one of its submodels (a door, a platform). */
struct BspModel {
	/// @brief The model's world-space bounds.
	Elv::Util::Aabb bounds{};
	/// @brief First surface of the model in @ref BspMap::surfaces.
	std::uint32_t firstSurface = 0;
	/// @brief Number of surfaces the model owns.
	std::uint32_t surfaceCount = 0;
	/// @brief First collision brush of the model.
	std::uint32_t firstBrush = 0;
	/// @brief Number of collision brushes the model owns.
	std::uint32_t brushCount = 0;
};

/** @brief One entry of the shader table: a name and the two flag words. */
struct BspTexture {
	/// @brief IBSP/Quake 3 `CONTENTS_WATER` flag bit (`0x20`).
	static constexpr std::uint32_t kContentsWater = 0x20u;
	/// @brief The shader path the surface names, without an extension, for example
	///        `textures/example/wall01`; empty for a nameless entry.
	std::string name;
	/// @brief The surface-flags word; opaque to this plugin.
	std::uint32_t surfaceFlags = 0;
	/// @brief The contents-flags word; opaque to this plugin.
	std::uint32_t contentsFlags = 0;
};

/**
 * @brief The cluster visibility matrix (the PVS).
 *
 * A bit matrix: row `from` has one bit per cluster, set when a point in cluster `from` can see
 * any point of the target cluster. @ref visible answers out-of-range questions with `true`,
 * which is the conservative direction - a frame that draws one leaf too many is better than one
 * that drops a room.
 */
struct BspVisibility {
	/// @brief Number of rows.
	std::uint32_t clusterCount = 0;
	/// @brief Bytes per row (at least `(clusterCount + 7) / 8`).
	std::uint32_t clusterBytes = 0;
	/// @brief The rows, `clusterCount * clusterBytes` bytes.
	std::vector<std::byte> bits;

	/** @brief True when there is a matrix to consult. */
	[[nodiscard]] bool hasData() const noexcept
	{
		return clusterCount > 0 && clusterBytes > 0 && !bits.empty();
	}
	/**
	 * @brief Whether cluster @p to is visible from cluster @p from.
	 * @param from Source cluster.
	 * @param to Target cluster.
	 * @return True when visible, or when either index is out of range (no data to refuse it).
	 */
	[[nodiscard]] bool visible(std::uint32_t from, std::uint32_t to) const noexcept;
};

/** @brief One entity: its key/value pairs in file order. */
struct BspEntity {
	/// @brief Every `"key" "value"` pair of the block, in file order.
	std::vector<std::pair<std::string, std::string>> keys;

	/** @brief The class name (`classname`), or an empty view. */
	[[nodiscard]] std::string_view classname() const noexcept;
	/**
	 * @brief Looks one key up.
	 * @param key Key to find, exact match.
	 * @return The value, or null when the block has no such key.
	 */
	[[nodiscard]] const std::string* value(std::string_view key) const noexcept;
};

/**
 * @brief One parsed level.
 *
 * Every array is the corresponding lump decoded; the ranges the parser validated are the ones
 * the culler and a renderer rely on afterwards.
 */
struct MH_BSP_API BspMap {
	/// @brief Sentinel for "no texture" in @ref BspSurface::texture.
	static constexpr std::uint32_t NoTexture = 0xFFFFFFFFu;

	/// @brief The revision the file declared; one of @ref BspVersion.
	BspVersion version = BspVersion::Ibsp46;
	/// @brief The world's name: `worldspawn`'s `message`, or the fallback the caller passed.
	std::string name;
	/// @brief The seventeen lump ranges as the header spells them.
	std::array<BspLumpRange, static_cast<std::size_t>(BspLump::Count)> lumps{};
	/// @brief Splitting planes; @ref Lotte::Bsp::BspNode::plane indexes this.
	std::vector<Elv::Util::Plane> planes;
	/// @brief The BSP tree's interior nodes; node 0 is the world's root.
	std::vector<BspNode> nodes;
	/// @brief The BSP tree's leaves.
	std::vector<BspLeaf> leafs;
	/// @brief Surface indices grouped per leaf; @ref BspLeaf::firstSurface indexes this.
	std::vector<std::uint32_t> leafSurfaces;
	/// @brief The world model and its submodels.
	std::vector<BspModel> models;
	/// @brief The shader table.
	std::vector<BspTexture> textures;
	/// @brief Every surface the file describes.
	std::vector<BspSurface> surfaces;
	/// @brief Every draw vertex the file describes.
	std::vector<BspVertex> vertices;
	/// @brief Every triangle index the file describes.
	std::vector<std::uint32_t> indices;
	/// @brief The lightmap images, tightly packed: @ref lightmapCount times 128 * 128 * 3 bytes.
	std::vector<std::byte> lightmapBytes;
	/// @brief The entity blocks, in file order.
	std::vector<BspEntity> entities;
	/// @brief The cluster visibility matrix.
	BspVisibility visibility;
	/// @brief Where a player starts, from the first player entity the file names.
	glm::vec3 startPosition{0.0f};
	/// @brief The player entity's `angle` key, in degrees.
	float startYawDegrees = 0.0f;
	/// @brief True when @ref startPosition came from an entity rather than staying at the origin.
	bool hasStart = false;
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the file parsed. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty();
	}
	/** @brief Number of lightmap images in @ref lightmapBytes. */
	[[nodiscard]] std::size_t lightmapCount() const noexcept;
	/**
	 * @brief One lightmap image.
	 * @param index Image index; out of range returns an empty span.
	 * @return 128 * 128 * 3 tightly packed RGB bytes.
	 */
	[[nodiscard]] std::span<const std::byte> lightmap(std::size_t index) const noexcept;

	/**
	 * @brief Parses one file image.
	 * @param bytes The whole `.bsp` file.
	 * @param nameFallback Name to use when the world names itself nothing.
	 * @return The map; @ref error says what is wrong when it is not valid.
	 *
	 * Every lump is bounds-checked against the file length before it is read, every surface
	 * range against the vertex and index arrays, and every index against the vertex array, so a
	 * truncated or mislabelled file produces one message instead of undefined behaviour.
	 */
	[[nodiscard]] static BspMap parse(std::span<const std::byte> bytes,
									  std::string_view nameFallback = {});
};

} // namespace Bsp
} // namespace Lotte

#endif // LTEBSPMAP_HPP
