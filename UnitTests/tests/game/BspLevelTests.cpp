/**
 * @file BspLevelTests.cpp
 * @brief The demonstration level reader: a synthetic archive, decoded and refused.
 *
 * The reader lives in the Sandbox because the format is a demonstration, not the engine's map
 * format (`Sandbox/BspLevel.hpp` says so in its warning). It is compiled into this suite for the
 * same reason the theme and localization loaders are: a parser only the application runs is a
 * parser nobody checks. No game data is used here - the archive is built in memory, field by field,
 * so the test states the format it expects.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Sandbox/BspLevel.hpp>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Sandbox::BspLevel;

/// @brief Bytes of the archive header: the magic, the version and 17 directory entries.
constexpr std::size_t kHeaderBytes = 8 + 17 * 8;
/// @brief Bytes of one draw vertex, as the format stores it.
constexpr std::size_t kVertexBytes = 44;
/// @brief Bytes of one surface.
constexpr std::size_t kSurfaceBytes = 104;
/// @brief Bytes of one texture-table entry.
constexpr std::size_t kTextureBytes = 72;
/// @brief Bytes of one 128x128 RGB lightmap.
constexpr std::size_t kLightmapBytes = 128 * 128 * 3;

/// @brief Writes a little-endian value into a byte vector at an offset.
template <typename T>
void poke(std::vector<std::byte>& bytes, std::size_t offset, const T& value)
{
	std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

/// @brief One vertex's worth of fields, in the order the format stores them.
struct Vertex {
	float position[3];
	float uv[2];
	float lightmapUv[2];
	float normal[3];
	unsigned char colour[4];
};

/// @brief One surface's fields; the rest of the 104 bytes stay zero.
struct Surface {
	std::uint32_t texture = 0;
	std::uint32_t kind = 1;
	std::uint32_t firstVertex = 0;
	std::uint32_t vertexCount = 0;
	std::uint32_t firstMeshVertex = 0;
	std::uint32_t meshVertexCount = 0;
	std::int32_t lightmap = 0;
};

/// @brief Builds an archive for the tests, lump by lump.
struct Archive {
	std::vector<std::byte> bytes = std::vector<std::byte>(kHeaderBytes, std::byte { 0 });

	Archive()
	{
		std::memcpy(bytes.data(), "IBSP", 4);
		poke<std::int32_t>(bytes, 4, 47);
	}

	/// @brief Appends one lump and points its directory entry at it.
	void lump(int index, const std::vector<std::byte>& data)
	{
		poke<std::int32_t>(bytes, 8 + index * 8, static_cast<std::int32_t>(bytes.size()));
		poke<std::int32_t>(bytes, 8 + index * 8 + 4, static_cast<std::int32_t>(data.size()));
		bytes.insert(bytes.end(), data.begin(), data.end());
	}

	/// @brief Appends the entity text.
	void entities(const std::string& text)
	{
		std::vector<std::byte> data(text.size());
		std::memcpy(data.data(), text.data(), text.size());
		lump(0, data);
	}

	/// @brief Appends one texture-table entry.
	void texture(const std::string& name, std::uint32_t flags = 0)
	{
		std::vector<std::byte> entry(kTextureBytes, std::byte { 0 });
		std::memcpy(entry.data(), name.data(), name.size() < 63 ? name.size() : 63);
		poke<std::uint32_t>(entry, 64, flags);
		lump(1, entry);
	}

	/// @brief Appends draw vertices.
	void vertices(const std::vector<Vertex>& list)
	{
		std::vector<std::byte> data(list.size() * kVertexBytes, std::byte { 0 });
		for (std::size_t index = 0; index < list.size(); ++index) {
			const std::size_t at = index * kVertexBytes;
			std::memcpy(data.data() + at, list[index].position, 12);
			std::memcpy(data.data() + at + 12, list[index].uv, 8);
			std::memcpy(data.data() + at + 20, list[index].lightmapUv, 8);
			std::memcpy(data.data() + at + 28, list[index].normal, 12);
			std::memcpy(data.data() + at + 40, list[index].colour, 4);
		}
		lump(10, data);
	}

	/// @brief Appends the index list.
	void indices(const std::vector<std::int32_t>& list)
	{
		std::vector<std::byte> data(list.size() * 4);
		for (std::size_t index = 0; index < list.size(); ++index)
			poke<std::int32_t>(data, index * 4, list[index]);
		lump(11, data);
	}

	/// @brief Appends surfaces.
	void surfaces(const std::vector<Surface>& list)
	{
		std::vector<std::byte> data(list.size() * kSurfaceBytes, std::byte { 0 });
		for (std::size_t index = 0; index < list.size(); ++index) {
			const std::size_t at = index * kSurfaceBytes;
			poke<std::uint32_t>(data, at + 0, list[index].texture);
			poke<std::uint32_t>(data, at + 8, list[index].kind);
			poke<std::uint32_t>(data, at + 12, list[index].firstVertex);
			poke<std::uint32_t>(data, at + 16, list[index].vertexCount);
			poke<std::uint32_t>(data, at + 20, list[index].firstMeshVertex);
			poke<std::uint32_t>(data, at + 24, list[index].meshVertexCount);
			poke<std::int32_t>(data, at + 28, list[index].lightmap);
		}
		lump(13, data);
	}

	/// @brief Appends @p count lightmaps, each a flat grey.
	void lightmaps(std::size_t count, unsigned char value = 128)
	{
		std::vector<std::byte> data(count * kLightmapBytes, std::byte { value });
		lump(14, data);
	}
};

/// @brief A quad in the z=0 plane, two triangles, one texture and one lightmap.
Archive smallArchive()
{
	Archive archive;
	archive.entities("{ \"classname\" \"worldspawn\" \"message\" \"Test Castle\" }\n"
					 "{ \"classname\" \"info_player_deathmatch\" \"origin\" \"10 20 30\" "
					 "\"angle\" \"90\" }\n");
	archive.texture("textures/test/wall", 1u);
	Vertex centre {};
	centre.normal[2] = 1.0f;
	centre.colour[0] = centre.colour[1] = centre.colour[2] = centre.colour[3] = 255;
	std::vector<Vertex> vertices(4, centre);
	vertices[0].position[0] = -64.0f;
	vertices[0].position[1] = -64.0f;
	vertices[1].position[0] = 64.0f;
	vertices[1].position[1] = -64.0f;
	vertices[2].position[0] = 64.0f;
	vertices[2].position[1] = 64.0f;
	vertices[3].position[0] = -64.0f;
	vertices[3].position[1] = 64.0f;
	for (std::size_t index = 0; index < vertices.size(); ++index) {
		vertices[index].uv[0] = float(index % 2);
		vertices[index].uv[1] = float(index / 2);
		vertices[index].lightmapUv[0] = 0.25f;
		vertices[index].lightmapUv[1] = 0.75f;
	}
	archive.vertices(vertices);
	archive.indices({ 0, 1, 2, 0, 2, 3 });
	Surface first;
	first.vertexCount = 4;
	first.meshVertexCount = 6; // the whole quad
	Surface second;
	second.firstMeshVertex = 0;
	second.vertexCount = 3;
	second.meshVertexCount = 3; // the first triangle again, to prove the batching merges
	archive.surfaces({ first, second });
	archive.lightmaps(1);
	return archive;
}

} // namespace


TEST_CASE("The demonstration reader decodes an archive's geometry", "[bsp]")
{
	const Archive archive = smallArchive();
	const BspLevel level = BspLevel::parse(archive.bytes, "fallback");
	REQUIRE(level.isValid());
	CHECK(level.error.empty());

	// The world names itself; the player entity gives the camera somewhere to stand.
	CHECK(level.name == "Test Castle");
	CHECK(level.startPosition.x == Catch::Approx(10.0f));
	CHECK(level.startPosition.y == Catch::Approx(20.0f));
	CHECK(level.startPosition.z == Catch::Approx(30.0f));
	CHECK(level.startYawDegrees == Catch::Approx(90.0f));
	CHECK(level.hasStart);

	REQUIRE(level.positions.size() == 4);
	CHECK(level.positions[2].x == Catch::Approx(64.0f));
	CHECK(level.uvs.size() == 4);
	CHECK(level.uvs[3].y == Catch::Approx(1.0f));
	CHECK(level.lightmapUvs[0].x == Catch::Approx(0.25f));
	CHECK(level.colours[0].w == Catch::Approx(1.0f));

	REQUIRE(level.textures.size() == 1);
	CHECK(level.textures[0].name == "textures/test/wall");
	CHECK(level.textures[0].flags == 1u);
	REQUIRE(level.lightmaps.size() == 1);
	CHECK(level.lightmaps[0].size() == kLightmapBytes);

	// Both surfaces share a texture and a lightmap, so the batch list has one entry holding both
	// ranges - which is the whole reason the parser rebuilds the index list.
	REQUIRE(level.surfaces.size() == 2);
	REQUIRE(level.batches.size() == 1);
	CHECK(level.batches[0].indexCount == 9u);
	CHECK(level.batchIndices.size() == 9u);
	CHECK(level.triangleCount() == 3u);
	CHECK(level.skippedSurfaces == 0u);

	// The same archive without a name falls back to the caller's.
	const BspLevel unnamed = BspLevel::parse(archive.bytes, "archive-stem");
	CHECK(unnamed.name == "Test Castle"); // the world still names itself
}

TEST_CASE("Surface kinds the viewer does not draw are reported, not dropped", "[bsp]")
{
	Archive archive;
	archive.entities("{ \"classname\" \"worldspawn\" \"message\" \"Kinds\" }\n");
	archive.texture("textures/test/wall");
	Vertex corner {};
	corner.colour[3] = 255;
	archive.vertices(std::vector<Vertex>(4, corner));
	archive.indices({ 0, 1, 2, 0, 2, 3 });
	Surface quad;
	quad.vertexCount = 4;
	quad.meshVertexCount = 6;
	Surface patch;
	patch.kind = 2; // a Bezier patch: no indices of its own in this stub
	Surface flare;
	flare.kind = 4; // a billboard/flare
	archive.surfaces({ quad, patch, flare });
	archive.lightmaps(1);

	const BspLevel level = BspLevel::parse(archive.bytes);
	REQUIRE(level.isValid());
	CHECK(level.surfaces.size() == 1u);
	CHECK(level.skippedSurfaces == 2u);
	CHECK(level.triangleCount() == 2u);
}

TEST_CASE("A malformed archive is refused with a message", "[bsp]")
{
	Archive badMagic = smallArchive();
	std::memcpy(badMagic.bytes.data(), "XXXX", 4);
	const BspLevel magic = BspLevel::parse(badMagic.bytes);
	CHECK_FALSE(magic.isValid());
	CHECK_FALSE(magic.error.empty());

	// A different revision of the format is named, not guessed at.
	Archive wrongVersion = smallArchive();
	poke<std::int32_t>(wrongVersion.bytes, 4, 46);
	const BspLevel version = BspLevel::parse(wrongVersion.bytes);
	CHECK_FALSE(version.isValid());
	CHECK(version.error.find("46") != std::string::npos);

	// A directory entry that points past the end of the file.
	Archive truncated = smallArchive();
	poke<std::int32_t>(truncated.bytes, 8 + 13 * 8 + 4, 1 << 30);
	CHECK_FALSE(BspLevel::parse(truncated.bytes).isValid());

	// An index outside the vertex array.
	Archive badIndex = smallArchive();
	std::int32_t indexOffset = 0;
	std::memcpy(&indexOffset, badIndex.bytes.data() + 8 + 11 * 8, 4);
	poke<std::int32_t>(badIndex.bytes, std::size_t(indexOffset), 99);
	const BspLevel index = BspLevel::parse(badIndex.bytes);
	CHECK_FALSE(index.isValid());
	CHECK(index.error.find("outside") != std::string::npos);

	// A file shorter than its header.
	const std::vector<std::byte> empty(16, std::byte { 0 });
	CHECK_FALSE(BspLevel::parse(empty).isValid());
}

