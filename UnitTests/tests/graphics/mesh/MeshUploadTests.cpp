/**
 * @file MeshUploadTests.cpp
 * @brief Checks the CPU-to-GPU hop: the two buffer creations, the view and the draw ranges.
 *
 * The upload is pure bookkeeping - payload pointers, sizes and usages recorded into a command
 * buffer - so the tests read the recorded operations instead of needing a device. That is also
 * how the *lifetime* contract is checked: the recorded pointer must be the mesh's own bytes,
 * not a copy that died.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

/// @brief A one-submesh triangle: three vertices, three indices, material 2.
MeshData triangle()
{
	MeshData mesh { VertexLayoutBuilder {}
						.with(VertexChannel::Position)
						.with(VertexChannel::TexCoord0)
						.build() };
	mesh.setName("triangle");
	const float positions[3][3] { { 0.0f, 0.0f, 0.0f },
								  { 1.0f, 0.0f, 0.0f },
								  { 0.0f, 1.0f, 0.0f } };
	const float uvs[3][2] { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f } };
	for (int vertex = 0; vertex < 3; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[vertex]));
	}
	mesh.openSubmesh(2);
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

/// @brief Swaps the command buffers and copies what the backend would have received.
/// @param commands Dispatcher to read.
/// @return The recorded operations.
std::vector<Kld::GfxOp> readOps(CommandBuffer& commands)
{
	commands.getCommandBuffer().swapBuffers();
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onReadBuffer(
		[&ops](const auto& buffer) { ops.assign(buffer.begin(), buffer.end()); });
	return ops;
}

} // namespace

TEST_CASE("uploadMesh records one vertex and one index buffer", "[mesh][upload]")
{
	CommandBuffer commands;
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);

	REQUIRE(uploaded.isValid());
	CHECK(uploaded.vertexCount() == 3);
	CHECK(uploaded.indexCount() == 3);

	const std::vector<Kld::GfxOp> ops = readOps(commands);
	REQUIRE(ops.size() == 2);
	CHECK(ops[0].opcode == Kld::Opcode::CreateBufferObject);
	CHECK(ops[0].opt.opCreateBufferObject.size == mesh.vertexBytes().size());
	CHECK(ops[0].opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_VERTEX);
	// The payload points at the mesh's own bytes: the backend reads them at submit time.
	CHECK(ops[0].opt.opCreateBufferObject.data == mesh.vertexBytes().data());

	CHECK(ops[1].opcode == Kld::Opcode::CreateBufferObject);
	CHECK(ops[1].opt.opCreateBufferObject.size == mesh.indices().size() * sizeof(std::uint32_t));
	CHECK(ops[1].opt.opCreateBufferObject.policy == Kld::BUFFER_USAGE_INDEX);
}

TEST_CASE("The view borrows the layout from the mesh", "[mesh][upload]")
{
	CommandBuffer commands;
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);

	const MeshView view = uploaded.view(mesh);
	CHECK(view.isValid());
	CHECK(view.vertexCount == 3);
	CHECK(view.indexCount == 3);
	CHECK(view.indexType == Kld::IndexType::Uint32);
	CHECK(view.layout == &mesh.vertexLayout().descriptor());
}

TEST_CASE("A submesh becomes a draw range", "[mesh][upload]")
{
	const MeshData mesh = triangle();
	const std::vector<MeshDrawRange> ranges = drawRangesOf(mesh);
	REQUIRE(ranges.size() == 1);
	CHECK(ranges[0].indexOffset == 0);
	CHECK(ranges[0].indexCount == 3);
	CHECK(ranges[0].vertexOffset == 0);
	CHECK(ranges[0].instanceCount == 1);
}

TEST_CASE("An empty mesh records nothing", "[mesh][upload]")
{
	CommandBuffer commands;
	const MeshData empty { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	const UploadedMesh uploaded = uploadMesh(commands, empty);
	CHECK_FALSE(uploaded.isValid());
	CHECK(readOps(commands).empty());
}

TEST_CASE("recordVertexUpdate records a full vertex-buffer update", "[mesh][upload]")
{
	CommandBuffer commands;
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const std::vector<Kld::GfxOp> creates = readOps(commands);
	REQUIRE(creates.size() == 2);

	uploaded.recordVertexUpdate(commands, mesh);
	const std::vector<Kld::GfxOp> ops = readOps(commands);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::UpdateBufferObject);
	CHECK(ops[0].opt.opUpdateBufferObject.id == creates[0].opt.opCreateBufferObject.id);
	CHECK(ops[0].opt.opUpdateBufferObject.offset == 0);
	CHECK(ops[0].opt.opUpdateBufferObject.size == mesh.vertexBytes().size());
	CHECK(ops[0].opt.opUpdateBufferObject.data == mesh.vertexBytes().data());
}

TEST_CASE("recordBind records the vertex and index bindings", "[mesh][upload]")
{
	CommandBuffer commands;
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	(void)readOps(commands);

	uploaded.recordBind(commands, mesh);
	const std::vector<Kld::GfxOp> ops = readOps(commands);
	REQUIRE(ops.size() == 2);
	CHECK(ops[0].opcode == Kld::Opcode::BindVertexBuffer);
	CHECK(ops[0].opt.opBindVertexBuffer.buffer == uploaded.view(mesh).vertexBuffer);
	CHECK(ops[0].opt.opBindVertexBuffer.stride == mesh.vertexLayout().stride());
	CHECK(ops[1].opcode == Kld::Opcode::BindIndexBuffer);
	CHECK(ops[1].opt.opBindIndexBuffer.buffer == uploaded.view(mesh).indexBuffer);
}

TEST_CASE("recordBindVertexStream builds one vertex stream binding", "[mesh][upload]")
{
	CommandBuffer commands;
	recordBindVertexStream(commands, 91, 4, 1, 1);
	const std::vector<Kld::GfxOp> ops = readOps(commands);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::BindVertexBuffer);
	CHECK(ops[0].opt.opBindVertexBuffer.binding == 1);
	CHECK(ops[0].opt.opBindVertexBuffer.buffer == Kld::HandleId(91));
	CHECK(ops[0].opt.opBindVertexBuffer.stride == 4);
	CHECK(ops[0].opt.opBindVertexBuffer.instanceDivisor == 1);
}
