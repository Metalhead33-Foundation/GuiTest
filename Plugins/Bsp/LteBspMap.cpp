/**
 * @file LteBspMap.cpp
 * @brief The IBSP parser: the directory, the lumps and the range checks that keep a bad file a
 *        message rather than a crash.
 */
#include <Bsp/LteBspMap.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace Lotte {
namespace Bsp {
namespace {

/// @brief The stream the format is read through: little endian, over one device.
using LevelStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

/// @brief The four magic bytes as the little-endian word the header stores.
constexpr std::uint32_t kMagic = 0x50534249u;
/// @brief Bytes of the archive header: the magic, the revision and 17 directory entries.
constexpr std::size_t kHeaderBytes = 8 + static_cast<std::size_t>(BspLump::Count) * 8;
/// @brief Bytes per plane.
constexpr std::uint32_t kPlaneBytes = 16;
/// @brief Bytes per tree node.
constexpr std::uint32_t kNodeBytes = 36;
/// @brief Bytes per tree leaf: cluster, area, two boxes and four range words.
constexpr std::uint32_t kLeafBytes = 48;
/// @brief Bytes per model.
constexpr std::uint32_t kModelBytes = 40;
/// @brief Bytes per draw vertex.
constexpr std::uint32_t kVertexBytes = 44;
/// @brief Bytes per surface.
constexpr std::uint32_t kSurfaceBytes = 104;
/// @brief Bytes per shader-table entry: the name and the two flag words.
constexpr std::uint32_t kTextureBytes = 72;
/// @brief Bytes of an entry's name field.
constexpr std::size_t kTextureNameBytes = 64;
/// @brief Lightmap edge in texels.
constexpr std::uint32_t kLightmapEdge = 128;
/// @brief Bytes of one lightmap: tightly packed RGB.
constexpr std::uint32_t kLightmapBytes = kLightmapEdge * kLightmapEdge * 3;

/// @brief Counts structures of @p stride bytes in a lump of @p length bytes.
std::size_t countOf(std::uint32_t length, std::uint32_t stride) noexcept
{
	return std::size_t(length / stride);
}

/// @brief Three read floats as a vector.
glm::vec3 toVec3(const std::array<float, 3>& value) noexcept
{
	return glm::vec3(value[0], value[1], value[2]);
}

/// @brief Two read floats as a vector.
glm::vec2 toVec2(const std::array<float, 2>& value) noexcept
{
	return glm::vec2(value[0], value[1]);
}

/// @brief Three read signed words as a bound's corner.
glm::vec3 toVec3(const std::array<std::int32_t, 3>& value) noexcept
{
	return glm::vec3(static_cast<float>(value[0]), static_cast<float>(value[1]),
					 static_cast<float>(value[2]));
}

/// @brief Splits the entity text into the bodies of its `{ ... }` blocks.
std::vector<std::string> entityBlocks(const std::string& text)
{
	std::vector<std::string> blocks;
	std::size_t at = 0;
	while ((at = text.find('{', at)) != std::string::npos) {
		const std::size_t end = text.find('}', at);
		if (end == std::string::npos)
			break;
		blocks.push_back(text.substr(at + 1, end - at - 1));
		at = end + 1;
	}
	return blocks;
}

/// @brief Parses one entity block into its quoted key/value pairs.
BspEntity parseEntity(const std::string& block)
{
	BspEntity entity;
	std::size_t at = 0;
	while (true) {
		const std::size_t keyStart = block.find('"', at);
		if (keyStart == std::string::npos)
			break;
		const std::size_t keyEnd = block.find('"', keyStart + 1);
		if (keyEnd == std::string::npos)
			break;
		const std::size_t valueStart = block.find('"', keyEnd + 1);
		if (valueStart == std::string::npos)
			break;
		const std::size_t valueEnd = block.find('"', valueStart + 1);
		if (valueEnd == std::string::npos)
			break;
		entity.keys.emplace_back(block.substr(keyStart + 1, keyEnd - keyStart - 1),
								 block.substr(valueStart + 1, valueEnd - valueStart - 1));
		at = valueEnd + 1;
	}
	return entity;
}

/// @brief Parses `"x y z"`; leaves @p out untouched when the text is not three numbers.
bool parseVector(std::string_view text, glm::vec3& out)
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	if (std::sscanf(std::string(text).c_str(), "%f %f %f", &x, &y, &z) != 3)
		return false;
	out = glm::vec3(x, y, z);
	return true;
}

} // namespace

bool BspVisibility::visible(std::uint32_t from, std::uint32_t to) const noexcept
{
	if (!hasData() || from >= clusterCount || to >= clusterCount)
		return true;
	const std::size_t byteIndex = std::size_t(from) * clusterBytes + (to >> 3);
	if (byteIndex >= bits.size())
		return true;
	const auto value = static_cast<unsigned char>(bits[byteIndex]);
	return (value & (1u << (to & 7u))) != 0;
}

std::string_view BspEntity::classname() const noexcept
{
	const std::string* name = value("classname");
	return name ? std::string_view(*name) : std::string_view{};
}

const std::string* BspEntity::value(std::string_view key) const noexcept
{
	for (const auto& [name, text] : keys) {
		if (name == key)
			return &text;
	}
	return nullptr;
}

std::size_t BspMap::lightmapCount() const noexcept
{
	return lightmapBytes.size() / kLightmapBytes;
}

std::span<const std::byte> BspMap::lightmap(std::size_t index) const noexcept
{
	if (index >= lightmapCount())
		return {};
	return std::span<const std::byte>(lightmapBytes).subspan(index * kLightmapBytes, kLightmapBytes);
}

BspMap BspMap::parse(std::span<const std::byte> bytes, std::string_view nameFallback)
{
	BspMap map;
	map.name = std::string(nameFallback);
	if (bytes.size() < kHeaderBytes) {
		map.error = "the file is shorter than its header";
		return map;
	}
	Euph::Io::ConstBufferDevice device(bytes);
	LevelStream stream(device);

	std::uint32_t magic = 0;
	stream >> magic;
	if (magic != kMagic) {
		map.error = "not an IBSP level (bad magic)";
		return map;
	}
	std::uint32_t revision = 0;
	stream >> revision;
	if (revision != 46u && revision != 47u) {
		map.error = "unsupported IBSP revision " + std::to_string(revision) +
					" (this reader reads 46 and 47)";
		return map;
	}
	map.version = revision == 47u ? BspVersion::Ibsp47 : BspVersion::Ibsp46;

	// The directory, validated once: every later read seeks to a range that is known to be inside
	// the file, which is what keeps the rest of this function free of bounds arithmetic.
	for (std::size_t index = 0; index < map.lumps.size(); ++index) {
		std::uint32_t offset = 0;
		std::uint32_t length = 0;
		stream >> offset >> length;
		if (std::uint64_t(offset) + std::uint64_t(length) > bytes.size()) {
			map.error = "lump " + std::to_string(index) + " runs past the end of the file";
			return map;
		}
		map.lumps[index] = BspLumpRange{offset, length};
	}
	const auto seekLump = [&device, &map](BspLump which) {
		const BspLumpRange& range = map.lumps[static_cast<std::size_t>(which)];
		device.seek(static_cast<long>(range.offset), Elv::Io::SeekOrigin::SET);
		return range;
	};

	// Planes: the format stores `normal . x == dist`; `Elv::Util::Plane` stores `normal . x + offset`.
	{
		const BspLumpRange range = seekLump(BspLump::Planes);
		const std::size_t count = countOf(range.length, kPlaneBytes);
		map.planes.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::array<float, 3> normal{0.0f, 0.0f, 0.0f};
			float distance = 0.0f;
			stream >> normal >> distance;
			map.planes.push_back(Elv::Util::Plane{toVec3(normal), -distance});
		}
	}

	// Nodes: a plane, two children (negative means the leaf at `-(child + 1)`) and a box.
	{
		const BspLumpRange range = seekLump(BspLump::Nodes);
		const std::size_t count = countOf(range.length, kNodeBytes);
		map.nodes.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::uint32_t plane = 0;
			std::int32_t front = 0;
			std::int32_t back = 0;
			std::array<std::int32_t, 3> mins{0, 0, 0};
			std::array<std::int32_t, 3> maxs{0, 0, 0};
			stream >> plane >> front >> back >> mins >> maxs;
			BspNode node;
			node.plane = plane;
			node.children[0] = front;
			node.children[1] = back;
			node.bounds = Elv::Util::Aabb{toVec3(mins), toVec3(maxs)};
			map.nodes.push_back(node);
		}
	}

	// Leaves: cluster, area, box, the surface range and the brush range.
	{
		const BspLumpRange range = seekLump(BspLump::Leafs);
		const std::size_t count = countOf(range.length, kLeafBytes);
		map.leafs.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::int32_t cluster = 0;
			std::int32_t area = 0;
			std::array<std::int32_t, 3> mins{0, 0, 0};
			std::array<std::int32_t, 3> maxs{0, 0, 0};
			std::uint32_t firstSurface = 0;
			std::uint32_t surfaceCount = 0;
			std::uint32_t firstBrush = 0;
			std::uint32_t brushCount = 0;
			stream >> cluster >> area >> mins >> maxs >> firstSurface >> surfaceCount >> firstBrush >> brushCount;
			BspLeaf leaf;
			leaf.cluster = cluster;
			leaf.area = area;
			leaf.bounds = Elv::Util::Aabb{toVec3(mins), toVec3(maxs)};
			leaf.firstSurface = firstSurface;
			leaf.surfaceCount = surfaceCount;
			leaf.firstBrush = firstBrush;
			leaf.brushCount = brushCount;
			map.leafs.push_back(leaf);
		}
	}

	// Models: the world model (0) covers every world surface; the others are submodels.
	{
		const BspLumpRange range = seekLump(BspLump::Models);
		const std::size_t count = countOf(range.length, kModelBytes);
		map.models.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::array<float, 3> mins{0.0f, 0.0f, 0.0f};
			std::array<float, 3> maxs{0.0f, 0.0f, 0.0f};
			std::uint32_t firstSurface = 0;
			std::uint32_t surfaceCount = 0;
			std::uint32_t firstBrush = 0;
			std::uint32_t brushCount = 0;
			stream >> mins >> maxs >> firstSurface >> surfaceCount >> firstBrush >> brushCount;
			BspModel model;
			model.bounds = Elv::Util::Aabb{toVec3(mins), toVec3(maxs)};
			model.firstSurface = firstSurface;
			model.surfaceCount = surfaceCount;
			model.firstBrush = firstBrush;
			model.brushCount = brushCount;
			map.models.push_back(model);
		}
	}

	// The shader table: a 64-byte name then the two flag words, which stay opaque.
	{
		const BspLumpRange range = seekLump(BspLump::Textures);
		const std::size_t count = countOf(range.length, kTextureBytes);
		map.textures.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::array<char, kTextureNameBytes> raw{};
			stream >> raw;
			std::size_t length = 0;
			while (length < raw.size() && raw[length] != '\0')
				++length;
			BspTexture texture;
			texture.name.assign(raw.data(), length);
			stream >> texture.surfaceFlags >> texture.contentsFlags;
			map.textures.push_back(std::move(texture));
		}
	}

	// Draw vertices: position, base UV, lightmap UV, normal and the four colour bytes.
	{
		const BspLumpRange range = seekLump(BspLump::Vertices);
		const std::size_t count = countOf(range.length, kVertexBytes);
		map.vertices.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::array<float, 3> position{0.0f, 0.0f, 0.0f};
			std::array<float, 2> uv{0.0f, 0.0f};
			std::array<float, 2> lightmapUv{0.0f, 0.0f};
			std::array<float, 3> normal{0.0f, 0.0f, 0.0f};
			std::array<std::uint8_t, 4> colour{255u, 255u, 255u, 255u};
			stream >> position >> uv >> lightmapUv >> normal >> colour;
			BspVertex vertex;
			vertex.position = toVec3(position);
			vertex.uv = toVec2(uv);
			vertex.lightmapUv = toVec2(lightmapUv);
			vertex.normal = toVec3(normal);
			vertex.colour = glm::u8vec4(colour[0], colour[1], colour[2], colour[3]);
			map.vertices.push_back(vertex);
		}
	}

	// The triangle index list, validated against the vertex array once.
	{
		const BspLumpRange range = seekLump(BspLump::Indices);
		const std::size_t count = range.length / sizeof(std::uint32_t);
		map.indices.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::int32_t value = 0;
			stream >> value;
			if (value < 0 || static_cast<std::size_t>(value) >= map.vertices.size()) {
				map.error = "index " + std::to_string(value) + " is outside the vertex array";
				return map;
			}
			map.indices.push_back(static_cast<std::uint32_t>(value));
		}
	}

	// Surfaces: the surface kind word, the two ranges and the lightmap projection.
	{
		const BspLumpRange range = seekLump(BspLump::Surfaces);
		const std::size_t count = countOf(range.length, kSurfaceBytes);
		map.surfaces.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::uint32_t texture = 0;
			std::int32_t fog = 0;
			std::uint32_t kind = 0;
			std::uint32_t firstVertex = 0;
			std::uint32_t vertexCount = 0;
			std::uint32_t firstIndex = 0;
			std::uint32_t indexCount = 0;
			std::int32_t lightmap = 0;
			std::uint32_t lightmapX = 0;
			std::uint32_t lightmapY = 0;
			std::uint32_t lightmapWidth = 0;
			std::uint32_t lightmapHeight = 0;
			std::array<float, 3> origin{0.0f, 0.0f, 0.0f};
			std::array<std::array<float, 3>, 3> axes{};
			std::uint32_t patchWidth = 0;
			std::uint32_t patchHeight = 0;
			stream >> texture >> fog >> kind >> firstVertex >> vertexCount >> firstIndex >> indexCount >> lightmap >> lightmapX >> lightmapY >> lightmapWidth >> lightmapHeight >> origin >> axes >> patchWidth >> patchHeight;
			BspSurface surface;
			surface.texture = texture;
			surface.fog = fog;
			surface.kind = static_cast<BspSurfaceKind>(kind);
			surface.firstVertex = firstVertex;
			surface.vertexCount = vertexCount;
			surface.firstIndex = firstIndex;
			surface.indexCount = indexCount;
			surface.lightmap = lightmap;
			surface.lightmapX = lightmapX;
			surface.lightmapY = lightmapY;
			surface.lightmapWidth = lightmapWidth;
			surface.lightmapHeight = lightmapHeight;
			surface.lightmapOrigin = toVec3(origin);
			for (std::size_t axis = 0; axis < axes.size(); ++axis)
				surface.lightmapAxes[axis] = toVec3(axes[axis]);
			surface.patchWidth = patchWidth;
			surface.patchHeight = patchHeight;
			if (std::size_t(surface.firstVertex) + surface.vertexCount > map.vertices.size()) {
				map.error = "surface " + std::to_string(index) +
							" names vertices the file does not have";
				return map;
			}
			if (std::size_t(surface.firstIndex) + surface.indexCount > map.indices.size()) {
				map.error = "surface " + std::to_string(index) +
							" indexes past the end of the index list";
				return map;
			}
			map.surfaces.push_back(surface);
		}
	}

	// The leaf surface lists, validated against the surface table.
	{
		const BspLumpRange range = seekLump(BspLump::LeafSurfaces);
		const std::size_t count = range.length / sizeof(std::uint32_t);
		map.leafSurfaces.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			std::int32_t value = 0;
			stream >> value;
			if (value < 0 || static_cast<std::size_t>(value) >= map.surfaces.size()) {
				map.error = "leaf surface " + std::to_string(value) +
							" is outside the surface table";
				return map;
			}
			map.leafSurfaces.push_back(static_cast<std::uint32_t>(value));
		}
	}

	// Lightmaps: the lump is a whole number of 128 x 128 RGB images.
	{
		const BspLumpRange range = seekLump(BspLump::Lightmaps);
		map.lightmapBytes.resize(range.length);
		if (range.length != 0)
			device.read(map.lightmapBytes.data(), 1, range.length);
	}

	// The visibility matrix: two words and the bit rows.
	{
		const BspLumpRange range = seekLump(BspLump::Visibility);
		if (range.length >= 8) {
			std::uint32_t clusters = 0;
			std::uint32_t bytesPerRow = 0;
			stream >> clusters >> bytesPerRow;
			const std::uint64_t needed = std::uint64_t(clusters) * bytesPerRow;
			if (range.length - 8 < needed) {
				map.error = "the visibility lump is shorter than its matrix";
				return map;
			}
			map.visibility.clusterCount = clusters;
			map.visibility.clusterBytes = bytesPerRow;
			map.visibility.bits.resize(std::size_t(needed));
			if (needed != 0)
				device.read(map.visibility.bits.data(), 1, std::size_t(needed));
		}
	}

	// Entities: the world's name and the player's starting pose.
	{
		const BspLumpRange range = seekLump(BspLump::Entities);
		std::string text(range.length, '\0');
		if (range.length != 0)
			device.read(text.data(), 1, range.length);
		for (const std::string& block : entityBlocks(text))
			map.entities.push_back(parseEntity(block));
		for (const BspEntity& entity : map.entities) {
			if (entity.classname() != "worldspawn")
				continue;
			const std::string* message = entity.value("message");
			if (message && !message->empty())
				map.name = *message;
			break;
		}
		const auto startFrom = [&map](const BspEntity& entity) {
			glm::vec3 origin{0.0f};
			const std::string* originText = entity.value("origin");
			if (!originText || !parseVector(*originText, origin))
				return false;
			map.startPosition = origin;
			map.startYawDegrees = 0.0f;
			if (const std::string* angle = entity.value("angle"))
				map.startYawDegrees = std::strtof(angle->c_str(), nullptr);
			map.hasStart = true;
			return true;
		};
		for (const BspEntity& entity : map.entities) {
			const std::string_view cls = entity.classname();
			if ((cls == "info_player_deathmatch" || cls == "info_player_start") && startFrom(entity))
				break;
		}
		if (!map.hasStart) {
			for (const BspEntity& entity : map.entities) {
				if (entity.classname() == "info_player_intermission" && startFrom(entity))
					break;
			}
		}
	}
	return map;
}

} // namespace Bsp
} // namespace Lotte
