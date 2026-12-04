/**
 * @file ShadowMapTests.cpp
 * @brief The directional shadow map's CPU projection/PCF and its depth-only command stream.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <algorithm>
#include <vector>

namespace {

using namespace Lotte::Gfx;
using Lotte::CommandBuffer;

std::vector<Kld::GfxOp> writeOps(CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::size_t findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	const auto found = std::find_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	return static_cast<std::size_t>(std::distance(ops.begin(), found));
}

MeshData triangle()
{
	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	const float points[3][3] { { -1.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, -1.0f },
							   { 0.0f, 0.0f, 1.0f } };
	for (const auto& point : points) {
		const std::uint32_t vertex = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(vertex, VertexChannel::Position, point));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

Pipeline shadowPipeline(const VertexLayout& layout)
{
	const auto& vertex = Lotte::Gfx::embeddedShader("shadow.vert");
	const auto& fragment = Lotte::Gfx::embeddedShader("shadow.frag");
	return Pipeline({ ShaderBinary(vertex.stage, vertex.wordSpan()),
					  ShaderBinary(fragment.stage, fragment.wordSpan()) },
					layout.attributes(), layout.stride());
}

} // namespace

TEST_CASE("A directional shadow map projects and filters a depth image", "[shadow][lotte]")
{
	DirectionalShadowMapDescription description;
	description.resolution = 4;
	description.centre = glm::fvec3(0.0f);
	description.radius = 10.0f;
	description.distance = 20.0f;
	description.nearPlane = 0.1f;
	description.farPlane = 40.0f;
	description.normalBias = 0.0f;
	description.slopeBias = 0.0f;
	DirectionalShadowMap map(description);
	REQUIRE(map.resolution() == 4u);
	CHECK(map.depths().size() == 16u);

	const glm::fvec4 centre = map.shadowCoordinate(glm::fvec3(0.0f));
	CHECK(centre.x == Catch::Approx(0.5f));
	CHECK(centre.y == Catch::Approx(0.5f));
	CHECK(centre.z == Catch::Approx(0.5f).margin(0.01f));
	CHECK(map.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(1.0f));

	for (std::uint32_t y = 0; y < 4; ++y) {
		for (std::uint32_t x = 0; x < 4; ++x) {
			map.setDepth(x, y, 0.2f);
		}
	}
	CHECK(map.visibility(glm::fvec3(0.0f), 1.0f) == Catch::Approx(0.0f));
	CHECK(map.visibility(glm::fvec3(1000.0f), 1.0f) == Catch::Approx(1.0f));
}

TEST_CASE("The shadow pass records a depth-only draw", "[shadow][lotte]")
{
	CommandBuffer commands;
	ResourceFactory factory(commands);
	const MeshData mesh = triangle();
	const UploadedMesh uploaded = uploadMesh(commands, mesh);
	const MeshView view = uploaded.view(mesh);
	const MeshDrawRange range = drawRangesOf(mesh).front();

	ShadowPass pass = ShadowPass::create(factory, shadowPipeline(mesh.vertexLayout()));
	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 32;
	targetDescription.depth = true;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	REQUIRE(target.isValid());

	pass.record(target, glm::mat4(1.0f), view, range);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const std::size_t begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	const std::size_t pipeline = findOp(ops, Kld::Opcode::BindPipeline);
	const std::size_t uniform = findOp(ops, Kld::Opcode::BindUniformBuffer);
	const std::size_t draw = findOp(ops, Kld::Opcode::DrawIndexedTriangles);
	REQUIRE(begin < ops.size());
	REQUIRE(pipeline < ops.size());
	REQUIRE(uniform < ops.size());
	REQUIRE(draw < ops.size());
	CHECK(begin < pipeline);
	CHECK(pipeline < uniform);
	CHECK(uniform < draw);
}
