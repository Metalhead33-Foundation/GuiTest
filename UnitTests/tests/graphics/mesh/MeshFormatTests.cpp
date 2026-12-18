/**
 * @file MeshFormatTests.cpp
 * @brief Checks the `.lmesh` binary: round trip, rejection, and composition with zstd.
 *
 * The format is a container, so the tests are about the container: a mesh written and read
 * back must be the same mesh (layout, bytes, indices, submeshes, name), a foreign stream must
 * be refused by name rather than by crashing, and the compression story must be the device
 * composition the header promises - not a flag in the file.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphZstd.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <cstddef>
#include <utility>
#include <vector>

namespace {

using Lotte::Gfx::MeshData;
using Lotte::Gfx::MeshFileStatus;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayoutBuilder;

/// @brief A small mesh with two channels, three vertices, one submesh.
MeshData sampleMesh()
{
	MeshData mesh { VertexLayoutBuilder {}
						.with(VertexChannel::Position)
						.with(VertexChannel::TexCoord0, Kld::F2x16)
						.build() };
	mesh.setName("sample");
	const float positions[3][3] { { 0.0f, 0.0f, 0.0f },
								  { 1.0f, 0.0f, 0.0f },
								  { 0.0f, 1.0f, 0.0f } };
	const float uvs[3][2] { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f } };
	for (int vertex = 0; vertex < 3; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[vertex]));
	}
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.openSubmesh(3);
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

/// @brief Writes one mesh into fresh bytes.
/// @param mesh Mesh to write.
/// @return The bytes.
std::vector<std::byte> writeToBytes(const MeshData& mesh)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	REQUIRE(Lotte::Gfx::writeMesh(device, mesh).ok());
	std::vector<std::byte> bytes;
	device.yield(bytes);
	return bytes;
}

} // namespace

TEST_CASE("A mesh survives the binary round trip", "[mesh][file]")
{
	const MeshData original = sampleMesh();
	std::vector<std::byte> bytes = writeToBytes(original);
	REQUIRE(bytes.size() > 32);

	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Gfx::MeshReadResult result = Lotte::Gfx::readMesh(reader);
	REQUIRE(result.ok());
	REQUIRE(result.mesh.has_value());

	const MeshData& mesh = *result.mesh;
	CHECK(mesh.name() == "sample");
	CHECK(mesh.vertexCount() == 3);
	CHECK(mesh.indexCount() == 6);
	CHECK(mesh.vertexLayout().stride() == original.vertexLayout().stride());
	REQUIRE(mesh.submeshes().size() == 1);
	CHECK(mesh.submeshes()[0].material == 3);
	CHECK(mesh.submeshes()[0].indexCount == 3);

	float out[4] {};
	REQUIRE(mesh.vertexChannel(1, VertexChannel::Position, out) == 3);
	CHECK(out[0] == Catch::Approx(1.0f));
	REQUIRE(mesh.vertexChannel(2, VertexChannel::TexCoord0, out) == 2);
	CHECK(out[1] == Catch::Approx(1.0f));
	CHECK(mesh.indices()[1] == 1);
	CHECK(mesh.indices()[5] == 2);
}

TEST_CASE("A foreign stream is refused by name", "[mesh][file]")
{
	std::vector<std::byte> junk(64, std::byte { 0x5A });
	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(junk));
	const Lotte::Gfx::MeshReadResult result = Lotte::Gfx::readMesh(reader);
	CHECK_FALSE(result.ok());
	CHECK(result.status == MeshFileStatus::BadMagic);
	CHECK_FALSE(result.mesh.has_value());
}

TEST_CASE("A mesh that was never given a layout is refused on write", "[mesh][file]")
{
	MeshData empty { Lotte::Gfx::VertexLayout {} };
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Gfx::MeshWriteResult result = Lotte::Gfx::writeMesh(device, empty);
	CHECK_FALSE(result.ok());
	CHECK(result.status == MeshFileStatus::BadLayout);
}

TEST_CASE("The format composes with the zstd device proxies", "[mesh][file]")
{
	const MeshData original = sampleMesh();
	const std::vector<std::byte> plain = writeToBytes(original);

	std::vector<std::byte> packed;
	{
		Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
		{
			Euph::Io::ZstdCompressor compressor(&device);
			REQUIRE(Lotte::Gfx::writeMesh(compressor, original).ok());
		}
		device.yield(packed);
	}
	CHECK(packed.size() < plain.size());
	CHECK(packed[0] != std::byte { 'L' }); // it is a zstd frame, not the raw magic

	Euph::Io::MemoryDevice reader(Elv::Io::Mode::READ, std::move(packed));
	Euph::Io::ZstdDecompressor decompressor(&reader);
	const Lotte::Gfx::MeshReadResult result = Lotte::Gfx::readMesh(decompressor);
	REQUIRE(result.ok());
	REQUIRE(result.mesh.has_value());
	CHECK(result.mesh->vertexCount() == original.vertexCount());
	CHECK(result.mesh->name() == "sample");
}
