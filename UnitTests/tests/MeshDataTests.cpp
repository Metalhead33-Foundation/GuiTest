/**
 * @file MeshDataTests.cpp
 * @brief Checks the CPU mesh: channel packing, submesh bookkeeping and half floats.
 *
 * The layer's contract is narrow and worth pinning exactly: a channel written as floats comes
 * back as floats within the precision its *format* allows, a channel the layout does not have
 * refuses the write instead of corrupting a neighbour, and the vertex blob is always a whole
 * number of strides - because that invariant is what the GPU upload and the binary format
 * both assume.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <cmath>
#include <vector>

namespace {

using Lotte::Gfx::MeshData;
using Lotte::Gfx::MeshSubmesh;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayout;
using Lotte::Gfx::VertexLayoutBuilder;

/// @brief The layout most tests use: two float3s, one packed UV set, one byte colour.
VertexLayout sampleLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::TexCoord0, Kld::F2x16)
		.with(VertexChannel::Colour0)
		.build();
}

} // namespace

TEST_CASE("MeshData packs channels into the layout's formats", "[mesh]")
{
	const VertexLayout layout = sampleLayout();
	CHECK(layout.stride() == 32); // 12 + 12 + 4 + 4

	MeshData mesh(layout);
	const std::uint32_t vertex = mesh.pushVertex();
	CHECK(mesh.vertexCount() == 1);
	CHECK(mesh.vertexBytes().size() == 32);

	const float position[3] { 1.0f, 2.0f, 3.0f };
	const float normal[3] { 0.0f, 0.0f, 1.0f };
	const float uv[2] { 0.25f, 0.5f };
	const float colour[4] { 1.0f, 0.0f, 0.5f, 1.0f };
	REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Position, position));
	REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Normal, normal));
	REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::TexCoord0, uv));
	REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Colour0, colour));

	float out[4] {};
	REQUIRE(mesh.vertexChannel(vertex, VertexChannel::Position, out) == 3);
	CHECK(out[1] == Catch::Approx(2.0f));
	REQUIRE(mesh.vertexChannel(vertex, VertexChannel::TexCoord0, out) == 2);
	CHECK(out[0] == Catch::Approx(0.25f)); // exact in binary16
	CHECK(out[1] == Catch::Approx(0.5f));
	REQUIRE(mesh.vertexChannel(vertex, VertexChannel::Colour0, out) == 4);
	CHECK(out[2] == Catch::Approx(0.5f).margin(1.0f / 255.0f));
	CHECK(out[3] == Catch::Approx(1.0f));

	// A channel the layout does not carry must refuse, not write over its neighbour.
	CHECK_FALSE(mesh.setVertexChannel(vertex, VertexChannel::Tangent, position));
	CHECK_FALSE(mesh.setVertexChannel(9, VertexChannel::Position, position));
	REQUIRE(mesh.vertexChannel(vertex, VertexChannel::Position, out) == 3);
	CHECK(out[0] == Catch::Approx(1.0f));
}

TEST_CASE("MeshData records submeshes as index and vertex ranges", "[mesh]")
{
	MeshData mesh(sampleLayout());
	for (int vertex = 0; vertex < 4; ++vertex)
		mesh.pushVertex();

	mesh.openSubmesh(5);
	const std::uint32_t first[3] { 0, 1, 2 };
	mesh.appendIndices(first);
	MeshSubmesh opened = mesh.closeSubmesh();
	CHECK(opened.material == 5);
	CHECK(opened.indexOffset == 0);
	CHECK(opened.indexCount == 3);
	// Absolute indices: the base is zero unless a producer says otherwise.
	CHECK(opened.vertexOffset == 0);

	mesh.openSubmesh(9, 12);
	const std::uint32_t second[3] { 0, 1, 2 };
	mesh.appendIndices(second);
	MeshSubmesh closed = mesh.closeSubmesh();
	CHECK(closed.indexOffset == 3);
	// Relative indices: the producer states the vertex base explicitly.
	CHECK(closed.vertexOffset == 12);
	REQUIRE(mesh.submeshes().size() == 2);

	// A submesh that collected no indices is dropped rather than recorded as a zero draw.
	mesh.openSubmesh(1);
	CHECK(mesh.hasOpenSubmesh());
	mesh.closeSubmesh();
	CHECK_FALSE(mesh.hasOpenSubmesh());
	CHECK(mesh.submeshes().size() == 2);

	mesh.clear();
	CHECK(mesh.vertexCount() == 0);
	CHECK(mesh.indexCount() == 0);
	CHECK(mesh.submeshes().empty());
}

TEST_CASE("MeshData refuses a vertex blob that is not whole strides", "[mesh]")
{
	MeshData mesh(sampleLayout());
	const std::vector<std::byte> odd(33, std::byte { 0 });
	CHECK_FALSE(mesh.appendVertexBytes(odd));
	const std::vector<std::byte> whole(64, std::byte { 0 });
	CHECK(mesh.appendVertexBytes(whole));
	CHECK(mesh.vertexCount() == 2);
}

TEST_CASE("Half floats round-trip the values a vertex carries", "[mesh]")
{
	for (const float value : { 0.0f, 1.0f, 0.5f, -2.5f, 1024.0f, 65504.0f }) {
		CHECK(Lotte::Gfx::fromHalfFloat(Lotte::Gfx::toHalfFloat(value))
			  == Catch::Approx(value).epsilon(0.001));
	}
	// Beyond binary16's range the conversion saturates to infinity, not to a silent zero.
	const float huge = Lotte::Gfx::fromHalfFloat(Lotte::Gfx::toHalfFloat(100000.0f));
	CHECK(std::isinf(huge));
}
