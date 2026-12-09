#include "BspLevel.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <string_view>
#include <utility>

namespace Sandbox {

namespace {

/// @brief Lumps this revision of the format defines, in directory order.
enum class Lump : std::uint32_t {
	Entities = 0, ///< Entity key/value text.
	Textures,     ///< 72-byte texture table.
	Planes,       ///< Splitting planes; unused here.
	Nodes,        ///< BSP nodes; unused here.
	Leafs,        ///< BSP leafs; unused here.
	LeafFaces,    ///< Leaf to surface indices; unused here.
	LeafBrushes,  ///< Leaf to brush indices; unused here.
	Models,       ///< World/sub models.
	Brushes,      ///< Collision brushes; unused here.
	BrushSides,   ///< Collision brush sides; unused here.
	DrawVertices, ///< 44-byte draw vertices.
	DrawIndices,  ///< 32-bit indices into the draw vertices.
	Fogs,         ///< Fog volumes; unused here.
	Surfaces,     ///< 104-byte surfaces.
	Lightmaps,    ///< 128x128 RGB lightmaps.
	LightGrid,    ///< Light-grid samples; unused here.
	Visibility,   ///< The PVS; unused here (the demo draws everything).
	Count
};

/// @brief Bytes per structure, as the format stores them.
constexpr std::uint32_t kDrawVertexBytes = 44;
/// @brief Bytes per surface.
constexpr std::uint32_t kSurfaceBytes = 104;
/// @brief Bytes per texture-table entry.
constexpr std::uint32_t kTextureBytes = 72;
/// @brief Lightmap edge in texels.
constexpr std::uint32_t kLightmapEdge = 128;
/// @brief Bytes of one lightmap: RGB, tightly packed.
constexpr std::uint32_t kLightmapBytes = kLightmapEdge * kLightmapEdge * 3;
/// @brief The only version this reader accepts.
constexpr std::int32_t kExpectedVersion = 47;
/// @brief Surfaces this viewer knows how to draw: planar polygons and triangle soups.
constexpr std::uint32_t kPlanarSurface = 1;
/// @brief Triangle soup.
constexpr std::uint32_t kTriangleSurface = 3;

/// @brief One lump's byte range, validated against the file.
struct LumpRange {
	/// @brief First byte of the lump.
	std::uint32_t offset = 0;
	/// @brief Length in bytes.
	std::uint32_t length = 0;
};

/// @brief Reads one trivially copyable value out of the file image.
template <typename T>
T readAt(const std::byte* base, std::size_t offset) noexcept
{
	T value {};
	std::memcpy(&value, base + offset, sizeof(T));
	return value;
}

/// @brief Splits the entity text into `{ ... }` blocks.
std::vector<std::string> entityBlocks(const std::string& entities)
{
	std::vector<std::string> blocks;
	std::size_t at = 0;
	while ((at = entities.find('{', at)) != std::string::npos) {
		const std::size_t end = entities.find('}', at);
		if (end == std::string::npos)
			break;
		blocks.push_back(entities.substr(at + 1, end - at - 1));
		at = end + 1;
	}
	return blocks;
}

/// @brief One quoted value of an entity block, or an empty string.
std::string entityValue(const std::string& block, std::string_view key)
{
	std::size_t at = 0;
	while ((at = block.find('"', at)) != std::string::npos) {
		const std::size_t keyEnd = block.find('"', at + 1);
		if (keyEnd == std::string::npos)
			break;
		const std::string name = block.substr(at + 1, keyEnd - at - 1);
		const std::size_t valueStart = block.find('"', keyEnd + 1);
		if (valueStart == std::string::npos)
			break;
		const std::size_t valueEnd = block.find('"', valueStart + 1);
		if (valueEnd == std::string::npos)
			break;
		if (name == key)
			return block.substr(valueStart + 1, valueEnd - valueStart - 1);
		at = valueEnd + 1;
	}
	return {};
}

/// @brief Parses `"x y z"`; leaves @p out untouched when the text is not three numbers.
bool parseVector(std::string_view text, glm::fvec3& out)
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	if (std::sscanf(std::string(text).c_str(), "%f %f %f", &x, &y, &z) != 3)
		return false;
	out = glm::fvec3(x, y, z);
	return true;
}

} // namespace

BspLevel BspLevel::parse(std::span<const std::byte> bytes, const std::string& nameFallback)
{
	BspLevel level;
	level.name = nameFallback;
	constexpr std::size_t headerBytes = 8 + static_cast<std::size_t>(Lump::Count) * 8;
	if (bytes.size() < headerBytes) {
		level.error = "the file is shorter than its header";
		return level;
	}
	if (std::memcmp(bytes.data(), "IBSP", 4) != 0) {
		level.error = "not an IBSP archive";
		return level;
	}
	const std::int32_t version = readAt<std::int32_t>(bytes.data(), 4);
	if (version != kExpectedVersion) {
		level.error = "unsupported format version " + std::to_string(version) +
					  " (this reader takes " + std::to_string(kExpectedVersion) + ")";
		return level;
	}

	// The directory, validated once: every later read indexes a range that is known to be inside the
	// file, which is what keeps the rest of this function free of bounds arithmetic.
	std::array<LumpRange, static_cast<std::size_t>(Lump::Count)> lumps {};
	for (std::size_t index = 0; index < lumps.size(); ++index) {
		const std::int32_t offset = readAt<std::int32_t>(bytes.data(), 8 + index * 8);
		const std::int32_t length = readAt<std::int32_t>(bytes.data(), 8 + index * 8 + 4);
		if (offset < 0 || length < 0 ||
			static_cast<std::size_t>(offset) + static_cast<std::size_t>(length) > bytes.size()) {
			level.error = "lump " + std::to_string(index) + " runs past the end of the file";
			return level;
		}
		lumps[index] =
			LumpRange { static_cast<std::uint32_t>(offset), static_cast<std::uint32_t>(length) };
	}
	const auto lumpBytes = [&bytes, &lumps](Lump lump) {
		const LumpRange& range = lumps[static_cast<std::size_t>(lump)];
		return bytes.subspan(range.offset, range.length);
	};

	// Entities: the world's name and the camera's first pose. The text is the format's own
	// key/value dialect, so a tiny reader is all this needs.
	{
		const std::span<const std::byte> entityBytes = lumpBytes(Lump::Entities);
		const std::string text(reinterpret_cast<const char*>(entityBytes.data()), entityBytes.size());
		const std::vector<std::string> blocks = entityBlocks(text);
		bool haveStart = false;
		for (const std::string& block : blocks) {
			const std::string className = entityValue(block, "classname");
			if (className == "worldspawn") {
				const std::string message = entityValue(block, "message");
				if (!message.empty())
					level.name = message;
				continue;
			}
			if (haveStart ||
				(className != "info_player_deathmatch" && className != "info_player_start")) {
				continue;
			}
			glm::fvec3 origin { 0.0f };
			if (!parseVector(entityValue(block, "origin"), origin))
				continue;
			level.startPosition = origin;
			const std::string angle = entityValue(block, "angle");
			level.startYawDegrees = angle.empty() ? 0.0f : std::strtof(angle.c_str(), nullptr);
			level.hasStart = true;
			haveStart = true;
		}
		if (!haveStart) {
			// A map without a player entity still has an intermission point, which is where its
			// author wanted the camera to look.
			for (const std::string& block : blocks) {
				if (entityValue(block, "classname") != "info_player_intermission")
					continue;
				level.hasStart = parseVector(entityValue(block, "origin"),
												   level.startPosition);
				break;
			}
		}
	}

	// The texture table: a fixed 64-byte name then two flag words.
	{
		const std::span<const std::byte> table = lumpBytes(Lump::Textures);
		const std::size_t count = table.size() / kTextureBytes;
		level.textures.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			const std::byte* entry = table.data() + index * kTextureBytes;
			TextureName texture;
			const char* name = reinterpret_cast<const char*>(entry);
			std::size_t nameLength = 0;
			while (nameLength < 64 && name[nameLength] != '\0')
				++nameLength;
			texture.name.assign(name, nameLength);
			texture.flags = readAt<std::uint32_t>(entry, 64);
			texture.contents = readAt<std::uint32_t>(entry, 68);
			level.textures.push_back(std::move(texture));
		}
	}

	// Draw vertices: position, base UV, lightmap UV, normal, colour. The normal is skipped - this
	// viewer shades with the baked lightmap and no dynamic light, so it would have nothing to do.
	{
		const std::span<const std::byte> stream = lumpBytes(Lump::DrawVertices);
		const std::size_t count = stream.size() / kDrawVertexBytes;
		level.positions.reserve(count);
		level.uvs.reserve(count);
		level.lightmapUvs.reserve(count);
		level.colours.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			const std::byte* vertex = stream.data() + index * kDrawVertexBytes;
			level.positions.push_back(readAt<glm::fvec3>(vertex, 0));
			level.uvs.push_back(readAt<glm::fvec2>(vertex, 12));
			level.lightmapUvs.push_back(readAt<glm::fvec2>(vertex, 20));
			const std::byte* colour = vertex + 40;
			const auto channel = [colour](int at) {
				return static_cast<float>(static_cast<unsigned char>(colour[at])) / 255.0f;
			};
			level.colours.push_back(glm::fvec4(channel(0), channel(1), channel(2), channel(3)));
		}
	}
	{
		const std::span<const std::byte> stream = lumpBytes(Lump::DrawIndices);
		const std::size_t count = stream.size() / sizeof(std::int32_t);
		level.indices.resize(count);
		for (std::size_t index = 0; index < count; ++index) {
			const std::int32_t value =
				readAt<std::int32_t>(stream.data(), index * sizeof(std::int32_t));
			if (value < 0 || static_cast<std::size_t>(value) >= level.positions.size()) {
				level.error = "index " + std::to_string(value) + " is outside the vertex array";
				return level;
			}
			level.indices[index] = static_cast<std::uint32_t>(value);
		}
	}
	{
		const std::span<const std::byte> stream = lumpBytes(Lump::Lightmaps);
		const std::size_t count = stream.size() / kLightmapBytes;
		level.lightmaps.resize(count);
		for (std::size_t index = 0; index < count; ++index) {
			const std::byte* source = stream.data() + index * kLightmapBytes;
			level.lightmaps[index].assign(source, source + kLightmapBytes);
		}
	}


	// Surfaces. A drawable one contributes its `meshverts` indices when the file stores them, and
	// falls back to a triangle fan over its own vertices when it does not - which some compilers emit
	// for a planar polygon. Everything else is counted and reported.
	{
		const std::span<const std::byte> stream = lumpBytes(Lump::Surfaces);
		const std::size_t count = stream.size() / kSurfaceBytes;
		level.surfaces.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			const std::byte* surface = stream.data() + index * kSurfaceBytes;
			const std::uint32_t texture = readAt<std::uint32_t>(surface, 0);
			const std::uint32_t kind = readAt<std::uint32_t>(surface, 8);
			const std::uint32_t firstVertex = readAt<std::uint32_t>(surface, 12);
			const std::uint32_t vertexCount = readAt<std::uint32_t>(surface, 16);
			const std::uint32_t firstMeshVertex = readAt<std::uint32_t>(surface, 20);
			const std::uint32_t meshVertexCount = readAt<std::uint32_t>(surface, 24);
			const std::int32_t lightmap = readAt<std::int32_t>(surface, 28);
			if (kind != kPlanarSurface && kind != kTriangleSurface) {
				++level.skippedSurfaces;
				continue;
			}
			if (std::size_t(firstVertex) + vertexCount > level.positions.size()) {
				level.error = "surface " + std::to_string(index) +
							  " names vertices the file does not have";
				return level;
			}
			const std::uint32_t firstIndex = static_cast<std::uint32_t>(level.surfaceIndices.size());
			if (meshVertexCount >= 3) {
				const std::size_t end = std::size_t(firstMeshVertex) + meshVertexCount;
				if (end > level.indices.size()) {
					level.error = "surface " + std::to_string(index) +
								  " indexes past the end of the index list";
					return level;
				}
				level.surfaceIndices.insert(level.surfaceIndices.end(), level.indices.begin() + firstMeshVertex,
									 level.indices.begin() + end);
			} else if (vertexCount >= 3) {
				for (std::uint32_t corner = 1; corner + 1 < vertexCount; ++corner) {
					level.surfaceIndices.push_back(firstVertex);
					level.surfaceIndices.push_back(firstVertex + corner);
					level.surfaceIndices.push_back(firstVertex + corner + 1);
				}
			} else {
				++level.skippedSurfaces;
				continue;
			}
			Surface drawn;
			drawn.texture = texture;
			drawn.lightmap = lightmap;
			drawn.kind = kind;
			drawn.firstIndex = firstIndex;
			drawn.indexCount = static_cast<std::uint32_t>(level.surfaceIndices.size()) - firstIndex;
			level.surfaces.push_back(drawn);
		}
	}
	if (level.surfaces.empty()) {
		level.error = "the archive has no drawable surfaces";
		return level;
	}

	// Batching: sort the surfaces by (texture, lightmap) and rebuild the index list in that order,
	// so the view makes one draw per material pair instead of one per surface. Eighteen thousand
	// surfaces collapse to a hundred-odd draws, which is the whole reason to do this here rather
	// than in the renderer.
	{
		std::vector<std::uint32_t> order(level.surfaces.size());
		for (std::uint32_t index = 0; index < order.size(); ++index)
			order[index] = index;
		std::stable_sort(order.begin(), order.end(),
						 [&level](std::uint32_t left, std::uint32_t right) {
							 const Surface& a = level.surfaces[left];
							 const Surface& b = level.surfaces[right];
							 if (a.texture != b.texture)
								 return a.texture < b.texture;
							 return a.lightmap < b.lightmap;
						 });
		level.batchIndices.reserve(level.surfaceIndices.size());
		for (const std::uint32_t surfaceIndex : order) {
			const Surface& surface = level.surfaces[surfaceIndex];
			const std::uint32_t firstIndex = static_cast<std::uint32_t>(level.batchIndices.size());
			level.batchIndices.insert(level.batchIndices.end(),
									level.surfaceIndices.begin() + surface.firstIndex,
									level.surfaceIndices.begin() + surface.firstIndex +
										surface.indexCount);
			if (!level.batches.empty() && level.batches.back().texture == surface.texture &&
				level.batches.back().lightmap == surface.lightmap) {
				level.batches.back().indexCount += surface.indexCount;
				continue;
			}
			Batch batch;
			batch.texture = surface.texture;
			batch.lightmap = surface.lightmap;
			batch.firstIndex = firstIndex;
			batch.indexCount = surface.indexCount;
			level.batches.push_back(batch);
		}
	}
	return level;
}

} // namespace Sandbox

