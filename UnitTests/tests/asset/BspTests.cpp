/**
 * @file BspTests.cpp
 * @brief The IBSP level reader and its tree culler: synthetic archives, decoded and refused.
 *
 * The archives are built in memory, field by field, so the test states the format it expects and
 * needs no map file at all. `Plugins/Bsp/README.md` owns the format description; nothing here
 * touches a GPU or an image decoder.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Bsp/LteBspCull.hpp>
#include <Bsp/LteBspMap.hpp>
#include <Bsp/LteBspShader.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Lotte::Bsp::BspCuller;
using Lotte::Bsp::BspDrawList;
using Lotte::Bsp::BspMap;
using Lotte::Bsp::BspSurfaceKind;
using Lotte::Bsp::BspVersion;

/// @brief Bytes of the archive header: the magic, the revision and 17 directory entries.
constexpr std::size_t kHeaderBytes = 8 + 17 * 8;
/// @brief Bytes per draw vertex.
constexpr std::size_t kVertexBytes = 44;
/// @brief Bytes per surface.
constexpr std::size_t kSurfaceBytes = 104;
/// @brief Bytes per texture-table entry.
constexpr std::size_t kTextureBytes = 72;
/// @brief Bytes per tree node.
constexpr std::size_t kNodeBytes = 36;
/// @brief Bytes per tree leaf.
constexpr std::size_t kLeafBytes = 48;
/// @brief Bytes per model.
constexpr std::size_t kModelBytes = 40;
/// @brief Bytes per plane.
constexpr std::size_t kPlaneBytes = 16;
/// @brief Bytes of one lightmap.
constexpr std::size_t kLightmapBytes = 128 * 128 * 3;

/// @brief One lump's index in the directory, named as the header does.
enum Lump : int {
	Entities = 0,
	Textures = 1,
	Planes = 2,
	Nodes = 3,
	Leafs = 4,
	LeafSurfaces = 5,
	Models = 7,
	Vertices = 10,
	Indices = 11,
	Surfaces = 13,
	Lightmaps = 14,
	Visibility = 16,
};

/// @brief One draw vertex's fields, in the order the format stores them.
struct Vertex {
	float position[3] { 0.0f, 0.0f, 0.0f };
	float uv[2] { 0.0f, 0.0f };
	float lightmapUv[2] { 0.0f, 0.0f };
	float normal[3] { 0.0f, 0.0f, 1.0f };
	unsigned char colour[4] { 255, 255, 255, 255 };
};

/// @brief One surface's fields; the rest of the 104 bytes stay zero.
struct Surface {
	std::uint32_t texture = 0;
	std::int32_t fog = -1;
	std::uint32_t kind = 1;
	std::uint32_t firstVertex = 0;
	std::uint32_t vertexCount = 0;
	std::uint32_t firstIndex = 0;
	std::uint32_t indexCount = 0;
	std::int32_t lightmap = -1;
};

/// @brief One leaf's fields.
struct Leaf {
	std::int32_t cluster = -1;
	std::int32_t area = 0;
	std::int32_t mins[3] { 0, 0, 0 };
	std::int32_t maxs[3] { 0, 0, 0 };
	std::uint32_t firstSurface = 0;
	std::uint32_t surfaceCount = 0;
};

/// @brief Builds an IBSP image lump by lump, the way the format lays it out.
struct Archive {
	std::vector<std::byte> bytes = std::vector<std::byte>(kHeaderBytes, std::byte { 0 });

	/// @brief Starts an archive that declares @p revision.
	explicit Archive(std::uint32_t revision = 46)
	{
		std::memcpy(bytes.data(), "IBSP", 4);
		pokeU32(4, revision);
	}

	/// @brief Writes a 32-bit word into the image.
	void pokeU32(std::size_t at, std::uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); }
	/// @brief Writes a signed 32-bit word into the image.
	void pokeI32(std::size_t at, std::int32_t value) { std::memcpy(bytes.data() + at, &value, 4); }
	/// @brief Writes a float into the image.
	void pokeF32(std::size_t at, float value) { std::memcpy(bytes.data() + at, &value, 4); }

	/// @brief Appends one lump and points its directory entry at it.
	void lump(int index, const std::vector<std::byte>& data)
	{
		pokeI32(8 + index * 8, static_cast<std::int32_t>(bytes.size()));
		pokeI32(8 + index * 8 + 4, static_cast<std::int32_t>(data.size()));
		bytes.insert(bytes.end(), data.begin(), data.end());
	}

	/// @brief Appends one lump of @p count all-zero structures of @p stride bytes.
	std::vector<std::byte> blank(int index, std::size_t count, std::size_t stride)
	{
		std::vector<std::byte> data(count * stride, std::byte { 0 });
		lump(index, data);
		return data;
	}
};

/// @brief Writes a little-endian scalar into a lump buffer via `Elv::Io::DataStream`.
template <typename T>
void writeAt(std::vector<std::byte>& data, std::size_t at, T value)
{
	Euph::Io::StaticBufferWrapper dev(data.data(), data.size());
	dev.seek(static_cast<long>(at), Elv::Io::SeekOrigin::SET);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
	stream << value;
}

/// @brief The knobs the synthetic chamber is built from.
struct Chamber {
	/// @brief The revision the header declares.
	std::uint32_t revision = 46;
	/// @brief Whether the visibility lump is written (row `i` sees cluster `i` only).
	bool visibility = true;
	/// @brief Whether the tree (planes, nodes, leafs, leaf surfaces) is written.
	bool tree = true;
	/// @brief Whether the two triangles reach far outside the leaf boxes that list them.
	///
	/// A real level is shaped this way: a leaf's box is the spatial partition's cell, while a
	/// surface the leaf lists can be a wall spanning many cells. With this on, the triangles sit
	/// at `z = +-400` and the leaf boxes end at `z = +-1`.
	bool wideSurfaces = false;
	/// @brief The surface flags the chamber's second texture carries (`SURF_LADDER` by default).
	std::uint32_t backFlags = 0x8u;
	/// @brief Whether the back leaf has no cluster (`cluster == -1`, solid), as a wall cell does.
	bool solidBack = false;
	/// @brief The visibility row of cluster 0 (`0x01` sees itself; `0x00` sees nothing).
	std::uint8_t firstVisRow = 0x01u;
};

/// @brief Builds a two-leaf chamber: one triangle in front of the splitting plane, one behind.
///
/// The plane is `z = 0`: leaf 0 (cluster 0) is the front half, leaf 1 (cluster 1) the back half,
/// and each leaf names its own surface. The visibility matrix lets each cluster see itself and
/// nothing else, so a frame can only ever see one of the two triangles.
Archive makeChamber(const Chamber& options = {})
{
	Archive archive(options.revision);
	{
		const std::string text = "{ \"classname\" \"worldspawn\" \"message\" \"Test Hall\" }\n"
								 "{ \"classname\" \"info_player_deathmatch\" \"origin\" \"16 0 24\" "
								 "\"angle\" \"90\" }\n";
		std::vector<std::byte> data(text.size());
		std::memcpy(data.data(), text.data(), text.size());
		archive.lump(Entities, data);
	}
	{
		std::vector<std::byte> data(2 * kTextureBytes, std::byte { 0 });
		std::memcpy(data.data(), "textures/test/front", 19);
		// Neutral flags: `0x4` is SURF_SKY, which the culler refuses to draw.
		writeAt(data, 64, 0x40u);
		std::memcpy(data.data() + kTextureBytes, "textures/test/back", 18);
		writeAt(data, kTextureBytes + 64, options.backFlags);
		archive.lump(Textures, data);
	}
	{
		std::vector<std::byte> data(kPlaneBytes, std::byte { 0 });
		writeAt(data, 0, 0.0f);
		writeAt(data, 4, 0.0f);
		writeAt(data, 8, 1.0f);
		writeAt(data, 12, 0.0f);
		archive.lump(Planes, data);
	}
	{
		std::vector<Vertex> vertices(6);
		// Front triangle at z = 16, back triangle at z = -16; the base UV and the normal follow
		// the position so a misread field is caught by a value, not only by a count.
		for (std::size_t index = 0; index < vertices.size(); ++index) {
			const bool front = index < 3;
			Vertex& vertex = vertices[index];
			vertex.position[0] = front ? float(index * 8) : float((index - 3) * 8);
			vertex.position[2] = options.wideSurfaces ? (front ? 400.0f : -400.0f) : (front ? 16.0f : -16.0f);
			vertex.uv[0] = float(index);
			vertex.uv[1] = 0.25f;
			vertex.lightmapUv[0] = 0.5f;
			vertex.lightmapUv[1] = 0.75f;
			vertex.normal[2] = front ? 1.0f : -1.0f;
			vertex.colour[0] = 200;
			vertex.colour[3] = 255;
		}
		std::vector<std::byte> data(vertices.size() * kVertexBytes, std::byte { 0 });
		for (std::size_t index = 0; index < vertices.size(); ++index) {
			const std::size_t at = index * kVertexBytes;
			std::memcpy(data.data() + at, vertices[index].position, 12);
			std::memcpy(data.data() + at + 12, vertices[index].uv, 8);
			std::memcpy(data.data() + at + 20, vertices[index].lightmapUv, 8);
			std::memcpy(data.data() + at + 28, vertices[index].normal, 12);
			std::memcpy(data.data() + at + 40, vertices[index].colour, 4);
		}
		archive.lump(Vertices, data);
	}
	{
		// The index list is *relative to the surface's own vertex range*: each triangle names
		// 0..2 of the vertices its surface owns, and the culler adds `firstVertex` back.
		std::vector<std::byte> data(6 * 4, std::byte { 0 });
		for (std::size_t index = 0; index < 6; ++index)
			writeAt(data, index * 4, static_cast<std::int32_t>(index % 3));
		archive.lump(Indices, data);
	}

	{
		std::vector<Surface> surfaces(2);
		surfaces[0].texture = 0;
		surfaces[0].firstVertex = 0;
		surfaces[0].vertexCount = 3;
		surfaces[0].firstIndex = 0;
		surfaces[0].indexCount = 3;
		surfaces[1].texture = 1;
		surfaces[1].firstVertex = 3;
		surfaces[1].vertexCount = 3;
		surfaces[1].firstIndex = 3;
		surfaces[1].indexCount = 3;
		std::vector<std::byte> data(surfaces.size() * kSurfaceBytes, std::byte { 0 });
		for (std::size_t index = 0; index < surfaces.size(); ++index) {
			const std::size_t at = index * kSurfaceBytes;
			writeAt(data, at + 0, surfaces[index].texture);
			writeAt(data, at + 4, surfaces[index].fog);
			writeAt(data, at + 8, surfaces[index].kind);
			writeAt(data, at + 12, surfaces[index].firstVertex);
			writeAt(data, at + 16, surfaces[index].vertexCount);
			writeAt(data, at + 20, surfaces[index].firstIndex);
			writeAt(data, at + 24, surfaces[index].indexCount);
			writeAt(data, at + 28, surfaces[index].lightmap);
		}
		archive.lump(Surfaces, data);
	}
	{
		std::vector<std::byte> data(kModelBytes, std::byte { 0 });
		writeAt(data, 24, 0);
		writeAt(data, 28, 2);
		archive.lump(Models, data);
	}
	if (options.tree) {
		{
			std::vector<std::byte> data(kNodeBytes, std::byte { 0 });
			writeAt(data, 0, 0);
			writeAt(data, 4, -1);
			writeAt(data, 8, -2);
			for (int axis = 0; axis < 3; ++axis) {
				writeAt(data, 12 + axis * 4, -128);
				writeAt(data, 24 + axis * 4, 128);
			}
			archive.lump(Nodes, data);
		}
		{
			std::vector<Leaf> leafs(2);
			leafs[0].cluster = 0;
			leafs[0].mins[0] = -64;
			leafs[0].mins[1] = -64;
			leafs[0].mins[2] = 0;
			leafs[0].maxs[0] = 64;
			leafs[0].maxs[1] = 64;
			leafs[0].maxs[2] = 64;
			leafs[0].firstSurface = 0;
			leafs[0].surfaceCount = 1;
			leafs[1].cluster = options.solidBack ? -1 : 1;
			leafs[1].mins[0] = -64;
			leafs[1].mins[1] = -64;
			leafs[1].mins[2] = -64;
			leafs[1].maxs[0] = 64;
			leafs[1].maxs[1] = 64;
			leafs[1].maxs[2] = 0;
			leafs[1].firstSurface = 1;
			leafs[1].surfaceCount = 1;
			if (options.wideSurfaces) {
				// The boxes no longer contain the triangles they list.
				leafs[0].mins[0] = -1;
				leafs[0].mins[1] = -1;
				leafs[0].mins[2] = 0;
				leafs[0].maxs[0] = 16;
				leafs[0].maxs[1] = 1;
				leafs[0].maxs[2] = 1;
				leafs[1].mins[0] = -1;
				leafs[1].mins[1] = -1;
				leafs[1].mins[2] = -1;
				leafs[1].maxs[0] = 16;
				leafs[1].maxs[1] = 1;
				leafs[1].maxs[2] = 0;
			}
			std::vector<std::byte> data(leafs.size() * kLeafBytes, std::byte { 0 });
			for (std::size_t index = 0; index < leafs.size(); ++index) {
				const std::size_t at = index * kLeafBytes;
				writeAt(data, at, leafs[index].cluster);
				writeAt(data, at + 4, leafs[index].area);
				for (int axis = 0; axis < 3; ++axis) {
					writeAt(data, at + 8 + axis * 4, leafs[index].mins[axis]);
					writeAt(data, at + 20 + axis * 4, leafs[index].maxs[axis]);
				}
				writeAt(data, at + 32, leafs[index].firstSurface);
				writeAt(data, at + 36, leafs[index].surfaceCount);
			}
			archive.lump(Leafs, data);
		}
		{
			std::vector<std::byte> data(2 * 4, std::byte { 0 });
			writeAt(data, 0, 0);
			writeAt(data, 4, 1);
			archive.lump(LeafSurfaces, data);
		}
	}
	if (options.visibility) {
		std::vector<std::byte> data(8 + 2, std::byte { 0 });
		writeAt(data, 0, 2);
		writeAt(data, 4, 1);
		data[8] = std::byte { options.firstVisRow }; // cluster 0 sees cluster 0 only
		data[9] = std::byte { 0x02 }; // cluster 1 sees cluster 1 only
		archive.lump(Visibility, data);
	}
	return archive;
}

} // namespace



namespace {

/// @brief First byte of one lump, read from the archive's directory.
std::size_t lumpStart(const Archive& archive, int index)
{
	std::uint32_t offset = 0;
	std::memcpy(&offset, archive.bytes.data() + 8 + index * 8, 4);
	return offset;
}

} // namespace

TEST_CASE("Both IBSP revisions parse into the same level", "[bsp]")
{
	for (const auto [revision, expected] :
			{ std::pair { 46u, BspVersion::Ibsp46 }, std::pair { 47u, BspVersion::Ibsp47 } }) {
		const Archive archive = makeChamber(Chamber { revision, true, true });
		const BspMap map = BspMap::parse(archive.bytes, "fallback");
		INFO("revision " << revision);
		REQUIRE(map.isValid());
		CHECK(map.version == expected);
		CHECK(map.name == "Test Hall");
		REQUIRE(map.entities.size() == 2);
		CHECK(map.entities[0].classname() == "worldspawn");
		CHECK(map.hasStart);
		CHECK(map.startPosition == glm::vec3(16.0f, 0.0f, 24.0f));
		CHECK(map.startYawDegrees == Catch::Approx(90.0f));
		// The file stores `normal . x == dist`; the plane type stores `normal . x + offset`.
		REQUIRE(map.planes.size() == 1);
		CHECK(map.planes[0].signedDistance(glm::vec3(0.0f, 0.0f, 10.0f)) > 0.0f);
		CHECK(map.planes[0].signedDistance(glm::vec3(0.0f, 0.0f, -10.0f)) < 0.0f);
		REQUIRE(map.nodes.size() == 1);
		CHECK(map.nodes[0].plane == 0u);
		CHECK(map.nodes[0].children[0] == -1);
		CHECK(map.nodes[0].children[1] == -2);
		CHECK(map.nodes[0].bounds.minimum == glm::vec3(-128.0f));
		CHECK(map.nodes[0].bounds.maximum == glm::vec3(128.0f));
		REQUIRE(map.leafs.size() == 2);
		CHECK(map.leafs[0].cluster == 0);
		CHECK(map.leafs[0].bounds.minimum == glm::vec3(-64.0f, -64.0f, 0.0f));
		CHECK(map.leafs[0].bounds.maximum == glm::vec3(64.0f, 64.0f, 64.0f));
		CHECK(map.leafs[0].firstSurface == 0u);
		CHECK(map.leafs[0].surfaceCount == 1u);
		CHECK(map.leafs[1].cluster == 1);
		CHECK(map.leafs[1].firstSurface == 1u);
		CHECK(map.leafSurfaces == std::vector<std::uint32_t> { 0u, 1u });
		REQUIRE(map.models.size() == 1);
		CHECK(map.models[0].surfaceCount == 2u);
		REQUIRE(map.textures.size() == 2);
		CHECK(map.textures[0].name == "textures/test/front");
		CHECK(map.textures[0].surfaceFlags == 0x40u);
		CHECK(map.textures[1].name == "textures/test/back");
		CHECK(map.textures[1].surfaceFlags == 0x8u);
		REQUIRE(map.surfaces.size() == 2);
		CHECK(map.surfaces[0].kind == BspSurfaceKind::Planar);
		CHECK(map.surfaces[0].texture == 0u);
		CHECK(map.surfaces[0].lightmap == -1);
		CHECK(map.surfaces[1].texture == 1u);
		CHECK(map.surfaces[1].firstVertex == 3u);
		CHECK(map.surfaces[1].indexCount == 3u);
		REQUIRE(map.vertices.size() == 6);
		CHECK(map.vertices[0].position == glm::vec3(0.0f, 0.0f, 16.0f));
		CHECK(map.vertices[0].uv == glm::vec2(0.0f, 0.25f));
		CHECK(map.vertices[0].lightmapUv == glm::vec2(0.5f, 0.75f));
		CHECK(map.vertices[0].normal == glm::vec3(0.0f, 0.0f, 1.0f));
		CHECK(map.vertices[0].colour == glm::u8vec4(200u, 255u, 255u, 255u));
		CHECK(map.vertices[3].position == glm::vec3(0.0f, 0.0f, -16.0f));
		// Stored as the file holds them: relative to each surface's own vertex range.
		CHECK(map.indices == std::vector<std::uint32_t> { 0u, 1u, 2u, 0u, 1u, 2u });
		CHECK(map.lightmapCount() == 0u);
		CHECK(map.visibility.hasData());
		CHECK(map.visibility.visible(0u, 0u));
		CHECK_FALSE(map.visibility.visible(0u, 1u));
		CHECK_FALSE(map.visibility.visible(1u, 0u));
		CHECK(map.visibility.visible(1u, 1u));
		// Out-of-range questions are answered conservatively.
		CHECK(map.visibility.visible(0u, 5u));
	}
}

TEST_CASE("A revision the reader does not know is refused by name", "[bsp]")
{
	for (const std::uint32_t revision : { 0u, 45u, 48u }) {
		const Archive archive(revision);
		const BspMap map = BspMap::parse(archive.bytes);
		INFO("revision " << revision);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find(std::to_string(revision)) != std::string::npos);
	}
}

TEST_CASE("A bad magic, a short header and a lump past the end are refused", "[bsp]")
{
	{
		Archive archive = makeChamber();
		archive.bytes[0] = std::byte { 'X' };
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("magic") != std::string::npos);
	}
	{
		const std::vector<std::byte> tiny(4, std::byte { 0 });
		const BspMap map = BspMap::parse(tiny);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("short") != std::string::npos);
	}
	{
		Archive archive = makeChamber();
		archive.pokeI32(8 + Entities * 8, 100000);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("past the end") != std::string::npos);
	}
	{
		// A file cut short in the middle of a lump fails the same directory check.
		Archive archive = makeChamber();
		archive.bytes.resize(archive.bytes.size() - 8);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("past the end") != std::string::npos);
	}
}

TEST_CASE("An index, a surface range and a leaf surface outside their tables are refused", "[bsp]")
{
	{
		Archive archive = makeChamber();
		writeAt(archive.bytes, lumpStart(archive, Indices) + 5 * 4, 42);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("outside the vertex array") != std::string::npos);
	}
	{
		Archive archive = makeChamber();
		writeAt(archive.bytes, lumpStart(archive, Surfaces) + kSurfaceBytes + 16, 99u);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("names vertices") != std::string::npos);
	}
	{
		Archive archive = makeChamber();
		writeAt(archive.bytes, lumpStart(archive, Surfaces) + kSurfaceBytes + 24, 99u);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("indexes past the end") != std::string::npos);
	}
	{
		Archive archive = makeChamber();
		writeAt(archive.bytes, lumpStart(archive, LeafSurfaces) + 4, 7);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("outside the surface table") != std::string::npos);
	}
	{
		Archive archive = makeChamber();
		archive.pokeI32(8 + Visibility * 8 + 4, 9);
		const BspMap map = BspMap::parse(archive.bytes);
		CHECK_FALSE(map.isValid());
		CHECK(map.error.find("visibility lump") != std::string::npos);
	}
}

TEST_CASE("The culler draws only the leaf the visibility matrix allows", "[bsp]")
{
	const Archive archive = makeChamber();
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.drawableSurfaceCount() == 2u);
	CHECK(culler.indexCount() == 6u);

	// An unset frustum culls nothing, so only the visibility matrix decides.
	const Elv::Util::Frustum frustum;
	BspDrawList list;

	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
	REQUIRE(list.batches.size() == 1);
	CHECK(list.batches[0].texture == 0u);
	CHECK(list.batches[0].lightmap == -1);
	CHECK(list.batches[0].firstIndex == 0u);
	CHECK(list.batches[0].indexCount == 3u);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.visitedNodes == 1u);

	culler.cull(frustum, glm::vec3(0.0f, 0.0f, -10.0f), list);
	CHECK(list.indices == std::vector<std::uint32_t> { 3u, 4u, 5u });
	REQUIRE(list.batches.size() == 1);
	CHECK(list.batches[0].texture == 1u);
	CHECK(list.batches[0].firstIndex == 0u);
	CHECK(list.batches[0].indexCount == 3u);
}

TEST_CASE("Without a visibility matrix every leaf is drawn in batch order", "[bsp]")
{
	const Archive archive = makeChamber(Chamber { 46, false, true });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	CHECK_FALSE(map.visibility.hasData());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u, 3u, 4u, 5u });
	REQUIRE(list.batches.size() == 2);
	CHECK(list.batches[0].texture == 0u);
	CHECK(list.batches[0].firstIndex == 0u);
	CHECK(list.batches[0].indexCount == 3u);
	CHECK(list.batches[1].texture == 1u);
	CHECK(list.batches[1].firstIndex == 3u);
	CHECK(list.batches[1].indexCount == 3u);
	CHECK(list.visibleSurfaces == 2u);
	CHECK(list.visibleLeafs == 2u);
	CHECK(list.visitedNodes == 1u);
}

TEST_CASE("The frustum prunes a leaf its bounds miss", "[bsp]")
{
	const Archive archive = makeChamber(Chamber { 46, false, true });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	// An orthographic view looking down +Z from the origin, showing z in [10, 90] only: the front
	// leaf (z 0..64) overlaps it, the back leaf (z -64..0) is entirely behind the near plane.
	const glm::mat4 projection = glm::ortho(-64.0f, 64.0f, -64.0f, 64.0f, 10.0f, 90.0f);
	const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
			glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum frustum = Elv::Util::Frustum::fromViewProjection(projection * view,
			Elv::Util::ClipDepthRange::MinusOneToOne);
	REQUIRE(frustum.isValid());
	BspDrawList list;
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
	CHECK(list.visibleSurfaces == 1u);
}


TEST_CASE("A surface reaching past its leaf's box is drawn, not culled with the box", "[bsp]")
{
	// Real levels are shaped like this: a leaf's box is the partition cell, while a surface the
	// leaf lists can be a wall that spans many cells. Culling on the leaf's own box dropped the
	// wall while it was still in view, which reads as geometry popping in and out as the camera
	// moves. The culler tests the leaf's box joined with the boxes of the surfaces it lists.
	const Archive archive = makeChamber(Chamber { 46, false, true, true });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	// An orthographic view looking down +Z showing z in [380, 420]: the front leaf's box (z 0..1)
	// is entirely outside it, the triangle at z = 400 is inside.
	const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
			glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum frustum = Elv::Util::Frustum::fromViewProjection(
			glm::ortho(-64.0f, 64.0f, -64.0f, 64.0f, 380.0f, 420.0f) * view,
			Elv::Util::ClipDepthRange::MinusOneToOne);
	REQUIRE(frustum.isValid());
	BspDrawList list;
	// The eye at z = 400 is in the front leaf: the plane at z = 0 decides, not the box.
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 400.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
	// The same view of the far half draws the back triangle instead.
	const glm::mat4 backView = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
			glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum backFrustum = Elv::Util::Frustum::fromViewProjection(
			glm::ortho(-64.0f, 64.0f, -64.0f, 64.0f, 380.0f, 420.0f) * backView,
			Elv::Util::ClipDepthRange::MinusOneToOne);
	culler.cull(backFrustum, glm::vec3(0.0f, 0.0f, -400.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 3u, 4u, 5u });
	// A view of the empty space between the box and the triangle still keeps the leaf: its grown
	// box reaches into the view, and a surface is emitted with its leaf rather than by its own box.
	const Elv::Util::Frustum between = Elv::Util::Frustum::fromViewProjection(
			glm::ortho(-64.0f, 64.0f, -64.0f, 64.0f, 100.0f, 200.0f) * view,
			Elv::Util::ClipDepthRange::MinusOneToOne);
	culler.cull(between, glm::vec3(0.0f, 0.0f, 150.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
}

TEST_CASE("A surface whose shader is nodraw or sky is not in the drawable table", "[bsp]")
{
	// `SURF_NODRAW` (0x80) is what the tool brushes carry; drawing one shows a level's invisible
	// geometry as opaque walls. The reference loader refuses such a shader, and so does the culler.
	const Archive archive = makeChamber(Chamber { 46, false, false, false, 0x88u });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.drawableSurfaceCount() == 1u);
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
}

TEST_CASE("A camera inside a solid leaf keeps the last cluster's visibility", "[bsp]")
{
	// Flying through a wall puts the eye in a leaf with no cluster. Turning the matrix off for
	// that frame would draw everything behind the wall and snap back on the next frame; the
	// culler keeps the cluster it had. Cluster 0's row is empty here so the difference shows:
	// the leaf with no cluster (`leaf 1`) is drawn either way, the front leaf is drawn only if
	// the matrix is off.
	const Archive archive = makeChamber(Chamber { 46, true, true, false, 0x8u, true, 0x00u });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	CHECK(map.leafs[1].cluster == -1);
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	// An unset frustum culls nothing, so only the visibility matrix can hide a leaf.
	const Elv::Util::Frustum frustum;
	BspDrawList list;
	// First frame: the eye is in the front leaf (cluster 0), whose row sees nothing.
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 16.0f), list);
	CHECK(list.indices == std::vector<std::uint32_t> { 3u, 4u, 5u });
	// Second frame: the eye is behind the plane, in the leaf with no cluster. The row of the
	// last cluster still applies, so the front leaf stays hidden.
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, -16.0f), list);
	CHECK(list.indices == std::vector<std::uint32_t> { 3u, 4u, 5u });
}

TEST_CASE("The near radius keeps a leaf the matrix would hide, and only that leaf", "[bsp]")
{
	// A camera inside a void cell sees its own cluster's row, which is not the room's. Anything
	// closer to the eye than the radius is kept whatever the row says; the rest is still culled.
	const Archive archive = makeChamber();
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.pvsNearRadius() == 0.0f);
	const Elv::Util::Frustum frustum;
	BspDrawList list;
	// The default: the matrix hides the back leaf (`cluster 0` sees `cluster 0` only).
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 16.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
	// A radius that reaches both leaves: both are kept, so the matrix filters nothing here.
	culler.setPvsNearRadius(1000.0f);
	CHECK(culler.pvsNearRadius() == 1000.0f);
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 16.0f), list);
	CHECK(list.visibleLeafs == 2u);
	CHECK(list.visibleSurfaces == 2u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u, 3u, 4u, 5u });
	// Back to the matrix as compiled.
	culler.setPvsNearRadius(0.0f);
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 16.0f), list);
	CHECK(list.visibleLeafs == 1u);
}

TEST_CASE("leafAt finds the leaf a point is in", "[bsp]")
{
	const Archive archive = makeChamber();
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.leafAt(glm::vec3(0.0f, 0.0f, 10.0f)) == 0);
	CHECK(culler.leafAt(glm::vec3(0.0f, 0.0f, -10.0f)) == 1);
	// A map with no tree has no leaf to answer with.
	const Archive flat = makeChamber(Chamber { 46, false, false });
	const BspMap flatMap = BspMap::parse(flat.bytes);
	REQUIRE(flatMap.isValid());
	const BspCuller flatCuller(flatMap);
	CHECK(flatCuller.leafAt(glm::vec3(0.0f)) == -1);
}

TEST_CASE("A surface named by two leaves is drawn once", "[bsp]")
{
	Archive archive = makeChamber(Chamber { 46, false, true });
	// Point both leaf lists at surface 0: the two leaves name the same triangle.
	writeAt(archive.bytes, lumpStart(archive, LeafSurfaces) + 4, 0);
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleLeafs == 2u);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
}

TEST_CASE("A surface kind the renderer cannot draw contributes no indices", "[bsp]")
{
	Archive archive = makeChamber(Chamber { 47, false, true });
	// Turn the back triangle into a foliage surface (revision 47's fifth kind).
	writeAt(archive.bytes, lumpStart(archive, Surfaces) + kSurfaceBytes + 8, 5u);
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	CHECK(map.surfaces[1].kind == BspSurfaceKind::Foliage);
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.drawableSurfaceCount() == 1u);
	CHECK(culler.indexCount() == 3u);
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
}

TEST_CASE("A map without a tree still draws every drawable surface", "[bsp]")
{
	const Archive archive = makeChamber(Chamber { 46, false, false });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	CHECK(map.nodes.empty());
	CHECK(map.leafs.empty());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visitedNodes == 0u);
	CHECK(list.visibleSurfaces == 2u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u, 3u, 4u, 5u });
	CHECK(list.batches.size() == 2u);
}

TEST_CASE("A tree that points back at its own node stops", "[bsp]")
{
	Archive archive = makeChamber();
	// Both children of the root are the root: a malformed tree, not a hanging traversal.
	writeAt(archive.bytes, lumpStart(archive, Nodes) + 4, 0);
	writeAt(archive.bytes, lumpStart(archive, Nodes) + 8, 0);
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visitedNodes <= 2u);
	CHECK(list.visibleSurfaces == 0u);
}

TEST_CASE("The draw list is reused across frames and clear resets it", "[bsp]")
{
	const Archive archive = makeChamber(Chamber { 46, false, true });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	const std::vector<std::uint32_t> first = list.indices;
	const std::vector<std::uint32_t> second = list.indices;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(first == second);
	CHECK(list.indices == first);
	list.clear();
	CHECK(list.indices.empty());
	CHECK(list.batches.empty());
	CHECK(list.visibleSurfaces == 0u);
	CHECK(list.visibleLeafs == 0u);
	CHECK(list.visitedNodes == 0u);
}

TEST_CASE("An empty or missing map builds no culler", "[bsp]")
{
	const BspMap map;
	const BspCuller culler(map);
	CHECK_FALSE(culler.isValid());
	CHECK_FALSE(culler.error().empty());
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f), list);
	CHECK(list.indices.empty());
	CHECK(list.batches.empty());
}

TEST_CASE("PVS probe radius unions nearby cluster rows and prevents cluster poisoning", "[bsp]")
{
	// Cluster 0 has an empty PVS row (`0x00`), simulating a thin void cell whose cluster cannot
	// see the adjacent room. Cluster 1 sees itself (`0x02`). With `eye` at z = 10 (10 units from
	// leaf 1's box z in [-64, 0]), single-leaf lookup sees nothing, while a 16-unit probe radius
	// unions cluster 1's row and rescues leaf 1 without needing `pvsNearRadius`.
	const Archive archive = makeChamber(Chamber { 46, true, true, false, 0x8u, false, 0x00u });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.pvsProbeRadius() == 0.0f);
	CHECK(culler.pvsEnabled());

	const Elv::Util::Frustum frustum;
	BspDrawList list;
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleLeafs == 0u);
	CHECK(list.indices.empty());

	culler.setPvsProbeRadius(16.0f);
	CHECK(culler.pvsProbeRadius() == 16.0f);
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleLeafs == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 3u, 4u, 5u });

	culler.setPvsProbeRadius(0.0f);
	culler.setPvsEnabled(false);
	CHECK_FALSE(culler.pvsEnabled());
	culler.cull(frustum, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleLeafs == 2u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u, 3u, 4u, 5u });
}

TEST_CASE("Quadratic Bezier patch surfaces are tessellated into extraVertices", "[bsp]")
{
	Archive archive(46);
	{
		std::vector<std::byte> data(kTextureBytes, std::byte { 0 });
		std::memcpy(data.data(), "textures/test/arch", 18);
		archive.lump(Textures, data);
	}
	{
		// 3x3 control grid: flat in x/y from 0..16, center row arches up to z = 32.
		std::vector<Vertex> vertices(9);
		for (int r = 0; r < 3; ++r) {
			for (int c = 0; c < 3; ++c) {
				Vertex& v = vertices[static_cast<std::size_t>(r * 3 + c)];
				v.position[0] = float(c * 8);
				v.position[1] = float(r * 8);
				v.position[2] = (r == 1 && c == 1) ? 32.0f : 0.0f;
				v.uv[0] = float(c) * 0.5f;
				v.uv[1] = float(r) * 0.5f;
				v.normal[2] = 1.0f;
			}
		}
		std::vector<std::byte> data(vertices.size() * kVertexBytes, std::byte { 0 });
		for (std::size_t i = 0; i < vertices.size(); ++i) {
			const std::size_t at = i * kVertexBytes;
			std::memcpy(data.data() + at, vertices[i].position, 12);
			std::memcpy(data.data() + at + 12, vertices[i].uv, 8);
			std::memcpy(data.data() + at + 20, vertices[i].lightmapUv, 8);
			std::memcpy(data.data() + at + 28, vertices[i].normal, 12);
			std::memcpy(data.data() + at + 40, vertices[i].colour, 4);
		}
		archive.lump(Vertices, data);
	}
	{
		std::vector<std::byte> data(kSurfaceBytes, std::byte { 0 });
		writeAt(data, 0, 0u);  // texture
		writeAt(data, 4, -1);  // fog
		writeAt(data, 8, 2u);  // BspSurfaceKind::Patch
		writeAt(data, 12, 0u); // firstVertex
		writeAt(data, 16, 9u); // vertexCount
		writeAt(data, 28, -1); // lightmap
		writeAt(data, 96, 3u); // patchWidth
		writeAt(data, 100, 3u); // patchHeight
		archive.lump(Surfaces, data);
	}
	{
		std::vector<std::byte> data(kModelBytes, std::byte { 0 });
		writeAt(data, 24, 0u);
		writeAt(data, 28, 1u);
		archive.lump(Models, data);
	}

	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	REQUIRE(map.surfaces.size() == 1u);
	CHECK(map.surfaces[0].kind == BspSurfaceKind::Patch);
	CHECK(map.surfaces[0].patchWidth == 3u);
	CHECK(map.surfaces[0].patchHeight == 3u);

	BspCuller culler;
	culler.setPatchSubdivision(2u);
	REQUIRE(culler.build(map));
	CHECK(culler.drawableSurfaceCount() == 1u);
	// 2x2 quads -> 3x3 = 9 tessellated vertices, 4 quads * 6 = 24 indices.
	REQUIRE(culler.extraVertices().size() == 9u);
	CHECK(culler.indexCount() == 24u);
	// Center vertex (u = 0.5, v = 0.5): weight on (1,1) is 0.5 * 0.5 = 0.25 -> z = 8.0.
	CHECK(culler.extraVertices()[4].position.x == Catch::Approx(8.0f));
	CHECK(culler.extraVertices()[4].position.y == Catch::Approx(8.0f));
	CHECK(culler.extraVertices()[4].position.z == Catch::Approx(8.0f));

	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f), list);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.indices.size() == 24u);
	for (const std::uint32_t idx : list.indices) {
		CHECK(idx >= map.vertices.size());
		CHECK(idx < map.vertices.size() + culler.extraVertices().size());
	}
}

TEST_CASE("Brush submodels are drawn with entity origins and trigger volumes are skipped", "[bsp]")
{
	Archive archive(46);
	{
		const std::string text =
			"{ \"classname\" \"worldspawn\" }\n"
			"{ \"classname\" \"func_static\" \"model\" \"*1\" \"origin\" \"100 0 0\" }\n"
			"{ \"classname\" \"trigger_multiple\" \"model\" \"*2\" }\n";
		std::vector<std::byte> data(text.size());
		std::memcpy(data.data(), text.data(), text.size());
		archive.lump(Entities, data);
	}
	{
		std::vector<std::byte> data(kTextureBytes, std::byte { 0 });
		std::memcpy(data.data(), "textures/test/wall", 18);
		archive.lump(Textures, data);
	}
	{
		std::vector<std::byte> data(kPlaneBytes, std::byte { 0 });
		writeAt(data, 8, 1.0f);
		archive.lump(Planes, data);
	}
	{
		// 3 surfaces x 3 vertices each: world (0..2), func_static (3..5), trigger (6..8).
		std::vector<Vertex> vertices(9);
		for (std::size_t i = 0; i < 9; ++i) {
			vertices[i].position[0] = float((i % 3) * 8);
			vertices[i].position[1] = (i % 3 == 2) ? 8.0f : 0.0f;
			vertices[i].position[2] = 16.0f;
		}
		std::vector<std::byte> data(vertices.size() * kVertexBytes, std::byte { 0 });
		for (std::size_t i = 0; i < vertices.size(); ++i) {
			const std::size_t at = i * kVertexBytes;
			std::memcpy(data.data() + at, vertices[i].position, 12);
			std::memcpy(data.data() + at + 28, vertices[i].normal, 12);
		}
		archive.lump(Vertices, data);
	}
	{
		std::vector<std::byte> data(9 * 4, std::byte { 0 });
		for (std::size_t i = 0; i < 9; ++i)
			writeAt(data, i * 4, static_cast<std::int32_t>(i % 3));
		archive.lump(Indices, data);
	}
	{
		std::vector<std::byte> data(3 * kSurfaceBytes, std::byte { 0 });
		for (std::uint32_t s = 0; s < 3u; ++s) {
			const std::size_t at = s * kSurfaceBytes;
			writeAt(data, at + 0, 0u);
			writeAt(data, at + 4, -1);
			writeAt(data, at + 8, 1u); // Planar
			writeAt(data, at + 12, s * 3u);
			writeAt(data, at + 16, 3u);
			writeAt(data, at + 20, s * 3u);
			writeAt(data, at + 24, 3u);
			writeAt(data, at + 28, -1);
		}
		archive.lump(Surfaces, data);
	}
	{
		// 3 models: world (surface 0), func_static (surface 1), trigger (surface 2).
		std::vector<std::byte> data(3 * kModelBytes, std::byte { 0 });
		for (std::uint32_t m = 0; m < 3u; ++m) {
			const std::size_t at = m * kModelBytes;
			writeAt(data, at + 12, 16.0f);
			writeAt(data, at + 16, 8.0f);
			writeAt(data, at + 20, 16.0f);
			writeAt(data, at + 24, m);
			writeAt(data, at + 28, 1u);
		}
		archive.lump(Models, data);
	}
	{
		std::vector<std::byte> data(kNodeBytes, std::byte { 0 });
		writeAt(data, 0, 0u);
		writeAt(data, 4, -1);
		writeAt(data, 8, -2);
		for (int axis = 0; axis < 3; ++axis) {
			writeAt(data, 12 + axis * 4, -64);
			writeAt(data, 24 + axis * 4, 64);
		}
		archive.lump(Nodes, data);
	}
	{
		// Only world surface 0 is in leafSurfaces.
		std::vector<Leaf> leafs(2);
		leafs[0].cluster = 0;
		leafs[0].maxs[0] = 64;
		leafs[0].maxs[1] = 64;
		leafs[0].maxs[2] = 64;
		leafs[0].firstSurface = 0;
		leafs[0].surfaceCount = 1;
		leafs[1].cluster = -1;
		std::vector<std::byte> data(leafs.size() * kLeafBytes, std::byte { 0 });
		for (std::size_t i = 0; i < leafs.size(); ++i) {
			const std::size_t at = i * kLeafBytes;
			writeAt(data, at, leafs[i].cluster);
			for (int axis = 0; axis < 3; ++axis) {
				writeAt(data, at + 8 + axis * 4, leafs[i].mins[axis]);
				writeAt(data, at + 20 + axis * 4, leafs[i].maxs[axis]);
			}
			writeAt(data, at + 32, leafs[i].firstSurface);
			writeAt(data, at + 36, leafs[i].surfaceCount);
		}
		archive.lump(Leafs, data);
	}
	{
		std::vector<std::byte> data(4, std::byte { 0 });
		writeAt(data, 0, 0);
		archive.lump(LeafSurfaces, data);
	}

	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map);
	REQUIRE(culler.isValid());
	CHECK(culler.submodelCount() == 1u);
	CHECK(culler.drawableSurfaceCount() == 2u); // world + func_static; trigger skipped
	REQUIRE(culler.extraVertices().size() == 3u);
	CHECK(culler.extraVertices()[0].position.x == Catch::Approx(100.0f));

	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 16.0f), list);
	CHECK(list.visibleSurfaces == 2u);
	CHECK(list.indices.size() == 6u);
}

TEST_CASE("BspShaderTable resolves diffuse maps, inheritance and skip directives", "[bsp]")
{
	Lotte::Bsp::BspShaderTable shaders;
	shaders.parse(R"(
		// Terrain shader referencing a base shader defined below
		textures/trenchtoast/terrain_0
		{
			q3map_baseshader textures/trenchtoast/terrain_base
			{
				map $lightmap
				rgbGen identity
			}
			{
				map textures/snow/Snow_01.tga
				blendFunc GL_DST_COLOR GL_ZERO
			}
		}

		textures/trenchtoast/terrain_base
		{
			qer_editorimage textures/snow/fallback.jpg
		}

		textures/test/back
		{
			surfaceparm sky
			skyparms - 512 -
		}

		textures/common/caulk
		{
			surfaceparm nodraw
		}

		textures/test/implicit_only
		{
			implicitMap -
		}
	)");

	const auto terrain = shaders.resolve("TEXTURES\\Trenchtoast\\terrain_0");
	REQUIRE(terrain.has_value());
	CHECK_FALSE(terrain->isSkipped());
	CHECK(terrain->diffuseMap == "textures/snow/Snow_01");

	const auto base = shaders.resolve("textures/trenchtoast/terrain_base");
	REQUIRE(base.has_value());
	CHECK(base->diffuseMap == "textures/snow/fallback");

	const auto sky = shaders.resolve("textures/test/back");
	REQUIRE(sky.has_value());
	CHECK(sky->sky);
	CHECK(sky->isSkipped());

	const auto caulk = shaders.resolve("textures/common/caulk");
	REQUIRE(caulk.has_value());
	CHECK(caulk->nodraw);
	CHECK(caulk->isSkipped());

	const auto implicit = shaders.resolve("textures/test/implicit_only");
	REQUIRE(implicit.has_value());
	CHECK(implicit->diffuseMap == "textures/test/implicit_only");

	// Culler skips surfaces whose shader script declares sky/nodraw even without BSP flag bits.
	const Archive archive = makeChamber(Chamber { 46, false, false, false, 0x8u });
	const BspMap map = BspMap::parse(archive.bytes);
	REQUIRE(map.isValid());
	const BspCuller culler(map, &shaders);
	REQUIRE(culler.isValid());
	CHECK(culler.drawableSurfaceCount() == 1u);
	BspDrawList list;
	culler.cull(Elv::Util::Frustum {}, glm::vec3(0.0f, 0.0f, 10.0f), list);
	CHECK(list.visibleSurfaces == 1u);
	CHECK(list.indices == std::vector<std::uint32_t> { 0u, 1u, 2u });
}

TEST_CASE("BspShaderTable parses polygonOffset, blendFunc, alphaFunc, implicit directives and cull", "[bsp]")
{
	using Lotte::Bsp::BspAlphaFunc;
	using Lotte::Bsp::BspBlendMode;
	using Lotte::Bsp::BspCullMode;
	Lotte::Bsp::BspShaderTable shaders;
	shaders.parse(R"(
		textures/decals/poster_alpha
		{
			polygonOffset
			{
				map textures/decals/poster.tga
				blendFunc blend
			}
		}

		textures/decals/poster_explicit
		{
			polygonOffset
			{
				map textures/decals/poster2.tga
				blendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
			}
		}

		textures/decals/scorch_filter
		{
			polygonOffset
			{
				map textures/decals/scorch.tga
				blendFunc filter
			}
		}

		textures/decals/stain_explicit_mul
		{
			polygonOffset
			{
				map textures/decals/stain.tga
				blendFunc GL_DST_COLOR GL_ZERO
			}
		}

		textures/decals/invmul
		{
			{
				map textures/decals/invmul.tga
				blendFunc GL_ZERO GL_ONE_MINUS_SRC_COLOR
			}
		}

		textures/fx/glow_add
		{
			{
				map textures/fx/glow.tga
				blendFunc add
			}
		}

		textures/fx/glow_add_explicit
		{
			{
				map textures/fx/glow2.tga
				blendFunc GL_ONE GL_ONE
			}
		}

		textures/fx/spark_add_alpha
		{
			{
				map textures/fx/spark.tga
				blendFunc GL_SRC_ALPHA GL_ONE
			}
		}

		textures/grates/fence_ge128
		{
			cull none
			{
				map textures/grates/fence.tga
				alphaFunc GE128
				depthWrite
			}
		}

		textures/grates/leaf_gt0
		{
			cull disable
			{
				map textures/grates/leaf.tga
				alphaFunc GT0
			}
		}

		textures/grates/lt128_test
		{
			cull back
			{
				map textures/grates/test.tga
				alphaFunc LT128
			}
		}

		textures/rtcw/implicit_mask_self
		{
			implicitMask -
		}

		textures/rtcw/implicit_mask_path
		{
			implicitMask textures/rtcw/grate_mask.tga
		}

		textures/rtcw/implicit_blend_self
		{
			implicitBlend -
		}

		textures/rtcw/implicit_blend_path
		{
			implicitBlend textures/rtcw/glass_panel.tga
		}

		textures/walls/lightmap_first_opaque
		{
			{
				map $lightmap
				rgbGen identity
			}
			{
				map textures/walls/brick.tga
				blendFunc GL_DST_COLOR GL_ZERO
			}
		}

		textures/walls/diffuse_first_opaque
		{
			{
				map textures/walls/stone.tga
			}
			{
				map $lightmap
				blendFunc filter
			}
		}

		textures/decals/decal_base
		{
			polygonOffset
			sort decal
			surfaceparm trans
			cull none
			{
				map textures/decals/base.tga
				blendFunc blend
			}
		}

		textures/decals/decal_child
		{
			q3map_baseshader textures/decals/decal_base
		}

		textures/decals/alpha_child
		{
			q3map_baseshader textures/grates/fence_ge128
		}
	)");

	const auto poster = shaders.resolve("textures/decals/poster_alpha");
	REQUIRE(poster.has_value());
	CHECK(poster->polygonOffset);
	CHECK(poster->usesPolygonOffset());
	CHECK(poster->blendMode == BspBlendMode::Alpha);
	CHECK(poster->isBlended());
	CHECK_FALSE(poster->depthWrite);

	const auto posterExplicit = shaders.resolve("textures/decals/poster_explicit");
	REQUIRE(posterExplicit.has_value());
	CHECK(posterExplicit->polygonOffset);
	CHECK(posterExplicit->blendMode == BspBlendMode::Alpha);
	CHECK_FALSE(posterExplicit->depthWrite);

	const auto scorch = shaders.resolve("textures/decals/scorch_filter");
	REQUIRE(scorch.has_value());
	CHECK(scorch->polygonOffset);
	CHECK(scorch->blendMode == BspBlendMode::Multiply);

	const auto stain = shaders.resolve("textures/decals/stain_explicit_mul");
	REQUIRE(stain.has_value());
	CHECK(stain->polygonOffset);
	CHECK(stain->blendMode == BspBlendMode::Multiply);

	const auto invmul = shaders.resolve("textures/decals/invmul");
	REQUIRE(invmul.has_value());
	CHECK(invmul->blendMode == BspBlendMode::InverseMultiply);

	const auto glowAdd = shaders.resolve("textures/fx/glow_add");
	REQUIRE(glowAdd.has_value());
	CHECK(glowAdd->blendMode == BspBlendMode::Additive);

	const auto glowAddExplicit = shaders.resolve("textures/fx/glow_add_explicit");
	REQUIRE(glowAddExplicit.has_value());
	CHECK(glowAddExplicit->blendMode == BspBlendMode::Additive);

	const auto spark = shaders.resolve("textures/fx/spark_add_alpha");
	REQUIRE(spark.has_value());
	CHECK(spark->blendMode == BspBlendMode::AdditiveAlpha);

	const auto fence = shaders.resolve("textures/grates/fence_ge128");
	REQUIRE(fence.has_value());
	CHECK(fence->cull == BspCullMode::None);
	CHECK(fence->blendMode == BspBlendMode::Opaque);
	CHECK(fence->alphaFunc == BspAlphaFunc::Ge128);
	CHECK(fence->depthWrite);
	CHECK(fence->hasExplicitDepthWrite);

	const auto leaf = shaders.resolve("textures/grates/leaf_gt0");
	REQUIRE(leaf.has_value());
	CHECK(leaf->cull == BspCullMode::None);
	CHECK(leaf->alphaFunc == BspAlphaFunc::Gt0);

	const auto lt128 = shaders.resolve("textures/grates/lt128_test");
	REQUIRE(lt128.has_value());
	CHECK(lt128->cull == BspCullMode::Back);
	CHECK(lt128->alphaFunc == BspAlphaFunc::Lt128);

	const auto maskSelf = shaders.resolve("textures/rtcw/implicit_mask_self");
	REQUIRE(maskSelf.has_value());
	CHECK(maskSelf->diffuseMap == "textures/rtcw/implicit_mask_self");
	CHECK(maskSelf->alphaFunc == BspAlphaFunc::Ge128);
	CHECK(maskSelf->blendMode == BspBlendMode::Opaque);

	const auto maskPath = shaders.resolve("textures/rtcw/implicit_mask_path");
	REQUIRE(maskPath.has_value());
	CHECK(maskPath->diffuseMap == "textures/rtcw/grate_mask");
	CHECK(maskPath->alphaFunc == BspAlphaFunc::Ge128);

	const auto blendSelf = shaders.resolve("textures/rtcw/implicit_blend_self");
	REQUIRE(blendSelf.has_value());
	CHECK(blendSelf->diffuseMap == "textures/rtcw/implicit_blend_self");
	CHECK(blendSelf->blendMode == BspBlendMode::Alpha);
	CHECK_FALSE(blendSelf->depthWrite);

	const auto blendPath = shaders.resolve("textures/rtcw/implicit_blend_path");
	REQUIRE(blendPath.has_value());
	CHECK(blendPath->diffuseMap == "textures/rtcw/glass_panel");
	CHECK(blendPath->blendMode == BspBlendMode::Alpha);

	// Multi-stage lightmapped opaque shaders must stay opaque (not Multiply).
	const auto lmFirst = shaders.resolve("textures/walls/lightmap_first_opaque");
	REQUIRE(lmFirst.has_value());
	CHECK(lmFirst->blendMode == BspBlendMode::Opaque);
	CHECK(lmFirst->depthWrite);
	CHECK(lmFirst->diffuseMap == "textures/walls/brick");

	const auto diffFirst = shaders.resolve("textures/walls/diffuse_first_opaque");
	REQUIRE(diffFirst.has_value());
	CHECK(diffFirst->blendMode == BspBlendMode::Opaque);
	CHECK(diffFirst->depthWrite);
	CHECK(diffFirst->diffuseMap == "textures/walls/stone");

	// Inheritance via q3map_baseshader.
	const auto child = shaders.resolve("textures/decals/decal_child");
	REQUIRE(child.has_value());
	CHECK(child->polygonOffset);
	CHECK(child->sortDecal);
	CHECK(child->usesPolygonOffset());
	CHECK(child->translucent);
	CHECK(child->cull == BspCullMode::None);
	CHECK(child->blendMode == BspBlendMode::Alpha);
	CHECK_FALSE(child->depthWrite);

	const auto alphaChild = shaders.resolve("textures/decals/alpha_child");
	REQUIRE(alphaChild.has_value());
	CHECK(alphaChild->cull == BspCullMode::None);
	CHECK(alphaChild->alphaFunc == BspAlphaFunc::Ge128);
	CHECK(alphaChild->depthWrite);
}

