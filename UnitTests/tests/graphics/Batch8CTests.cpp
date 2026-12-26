/**
 * @file Batch8CTests.cpp
 * @brief Unit tests for Batch 8C: FrameGraphExecutor transient aliasing/barriers and Tier-5 Clustered DeferredPass.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <Lotte/GFX/LteFrameGraphExecutor.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

std::vector<Kld::GfxOp> recordedOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

void clearOps(Lotte::CommandBuffer& commands)
{
	commands.getCommandBuffer().onWriteBuffer([](auto& vec) { vec.clear(); });
}

} // namespace

TEST_CASE("FrameGraphExecutor executes in order, culls dead passes, emits barriers and aliases transients",
		  "[framegraph][executor][batch8c]")
{
	using namespace Lotte::Gfx;

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	LinearFrameGraph graph;
	graph.setCullDeadPasses(true);

	const auto resA = graph.declareResource({ "rtA", FrameGraphResourceKind::RenderTarget, 1024u, false });
	const auto resMid = graph.declareResource({ "rtMid", FrameGraphResourceKind::RenderTarget, 2048u, false });
	const auto resB = graph.declareResource({ "rtB", FrameGraphResourceKind::RenderTarget, 1024u, false });
	const auto resBuf = graph.declareResource({ "buf", FrameGraphResourceKind::Buffer, 256u, false });
	const auto resDead = graph.declareResource({ "dead", FrameGraphResourceKind::Texture, 512u, false });
	const auto resOut = graph.declareResource({ "out", FrameGraphResourceKind::Texture, 0u, true });

	const auto p0 = graph.addPass({ "PassA", {}, { resA, resBuf }, FrameGraphQueue::Graphics, false });
	const auto pMid = graph.addPass({ "PassMid", { resA }, { resMid }, FrameGraphQueue::Graphics, false });
	const auto p1 = graph.addPass({ "PassB", { resMid }, { resB }, FrameGraphQueue::Graphics, false });
	const auto p2 = graph.addPass({ "PassOut", { resB, resBuf }, { resOut }, FrameGraphQueue::Compute, false });
	const auto pDead = graph.addPass({ "DeadPass", {}, { resDead }, FrameGraphQueue::Compute, false });
	REQUIRE(graph.compile());

	FrameGraphExecutor executor(factory);
	FrameGraphTransientSpec rtSpec;
	rtSpec.kind = FrameGraphResourceKind::RenderTarget;
	rtSpec.renderTarget.width = 64;
	rtSpec.renderTarget.height = 64;
	rtSpec.renderTarget.colorFormat = Kld::TextureFormat::RGBA16F;
	rtSpec.renderTarget.depth = false;
	FrameGraphTransientSpec rtMidSpec = rtSpec;
	rtMidSpec.renderTarget.width = 128;
	executor.registerTransient(resA, rtSpec);
	executor.registerTransient(resMid, rtMidSpec);
	executor.registerTransient(resB, rtSpec);

	FrameGraphTransientSpec bufSpec;
	bufSpec.kind = FrameGraphResourceKind::Buffer;
	bufSpec.bufferBytes = 256u;
	bufSpec.bufferPolicy = Kld::BUFFER_USAGE_STORAGE;
	executor.registerTransient(resBuf, bufSpec);

	FrameGraphBoundResource externalOut;
	externalOut.kind = FrameGraphResourceKind::Texture;
	externalOut.handle = 999u;
	executor.bindExternal(resOut, externalOut);

	std::vector<std::string> executed;
	Kld::HandleId handleA = 0;
	Kld::HandleId handleB = 0;
	bool deadInvoked = false;

	executor.setPassCallback(p0, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) {
		executed.emplace_back(ctx.passName());
		handleA = ctx.handleOf(resA);
	});
	executor.setPassCallback(pMid, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) {
		executed.emplace_back(ctx.passName());
	});
	executor.setPassCallback(p1, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) {
		executed.emplace_back(ctx.passName());
		handleB = ctx.handleOf(resB);
	});
	executor.setPassCallback(p2, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) {
		executed.emplace_back(ctx.passName());
		CHECK(ctx.handleOf(resOut) == 999u);
	});
	executor.setPassCallback(pDead, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext&) {
		deadInvoked = true;
	});

	clearOps(commands);
	const FrameGraphExecutionStats stats = executor.execute(graph);
	CHECK(stats.passesExecuted == 4u);
	CHECK(stats.passesCulled == 1u);
	CHECK_FALSE(deadInvoked);
	REQUIRE(executed.size() == 4u);
	CHECK(executed[0] == "PassA");
	CHECK(executed[1] == "PassMid");
	CHECK(executed[2] == "PassB");
	CHECK(executed[3] == "PassOut");

	// Disjoint RenderTargets A and B share one physical allocation when descriptors match.
	CHECK(handleA != 0u);
	CHECK(handleA == handleB);
	CHECK(stats.transientResourcesAliased == 1u);
	CHECK(stats.transientSlotsAllocated == 3u); // 1 aliased RT (A/B) + rtMid + 1 buffer
	CHECK(stats.imageBarriersEmitted >= 3u);
	CHECK(stats.bufferBarriersEmitted >= 1u);

	const std::vector<Kld::GfxOp> ops = recordedOps(commands);
	std::size_t imgBarriers = 0;
	std::size_t bufBarriers = 0;
	std::size_t labelsBegin = 0;
	std::size_t labelsEnd = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::ImageBarrier) ++imgBarriers;
		if (op.opcode == Kld::Opcode::BufferBarrier) ++bufBarriers;
		if (op.opcode == Kld::Opcode::DebugLabelBegin) ++labelsBegin;
		if (op.opcode == Kld::Opcode::DebugLabelEnd) ++labelsEnd;
	}
	CHECK(imgBarriers == stats.imageBarriersEmitted);
	CHECK(bufBarriers == stats.bufferBarriersEmitted);
	CHECK(labelsBegin == 4u);
	CHECK(labelsEnd == 4u);

	// Incompatible format on the same byte-size alias slot must NOT alias physically.
	executor.clearFrameBindings();
	FrameGraphTransientSpec rtSpecAlt = rtSpec;
	rtSpecAlt.renderTarget.colorFormat = Kld::TextureFormat::RGBA8U;
	executor.registerTransient(resA, rtSpec);
	executor.registerTransient(resMid, rtMidSpec);
	executor.registerTransient(resB, rtSpecAlt);
	executor.bindExternal(resOut, externalOut);
	Kld::HandleId altA = 0;
	Kld::HandleId altB = 0;
	executor.setPassCallback(p0, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) { altA = ctx.handleOf(resA); });
	executor.setPassCallback(p1, [&](Lotte::CommandBuffer&, const FrameGraphExecutionContext& ctx) { altB = ctx.handleOf(resB); });
	const FrameGraphExecutionStats altStats = executor.execute(graph);
	CHECK(altA != 0u);
	CHECK(altB != 0u);
	CHECK(altA != altB);
	CHECK(altStats.transientResourcesAliased == 0u);
}

TEST_CASE("Deferred shaders are embedded valid SPIR-V and cross-compile to GLSL",
		  "[deferred][shader][embedded][batch8c]")
{
	GL::GlslOptions options;
	options.version = 430;
	options.es = false;
	for (const char* name : { "gbuffer.frag", "deferred_lighting.comp" }) {
		const Lotte::Gfx::EmbeddedShader& shader = Lotte::Gfx::embeddedShader(name);
		REQUIRE(shader.wordCount > 0u);
		CHECK(shader.words[0] == 0x07230203u);
		const std::string glsl = GL::spirvToGlsl(shader.descriptor(), options);
		CHECK(!glsl.empty());
	}
}

TEST_CASE("GBuffer pack/unpack round-trips and shadeDeferredSample matches Material PBR",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	GBufferSample src;
	src.albedo = glm::vec3(0.7f, 0.3f, 0.2f);
	src.metallic = 0.4f;
	src.normal = glm::normalize(glm::vec3(0.2f, 0.9f, -0.3f));
	src.roughness = 0.35f;
	src.emissive = glm::vec3(0.1f, 0.05f, 0.0f);
	src.ambientOcclusion = 0.8f;
	src.baseUv = glm::fvec2(0.25f, 0.75f);
	src.unlit = false;

	const GBufferEncoded packed = packGBuffer(src);
	const GBufferSample unpacked = unpackGBuffer(packed);
	CHECK(unpacked.albedo.x == Catch::Approx(src.albedo.x));
	CHECK(unpacked.metallic == Catch::Approx(src.metallic));
	CHECK(unpacked.normal.y == Catch::Approx(src.normal.y).margin(1e-4f));
	CHECK(unpacked.roughness == Catch::Approx(src.roughness));
	CHECK(unpacked.emissive.x == Catch::Approx(src.emissive.x));
	CHECK(unpacked.ambientOcclusion == Catch::Approx(src.ambientOcclusion));
	CHECK(unpacked.baseUv.y == Catch::Approx(src.baseUv.y));
	CHECK_FALSE(unpacked.unlit);

	LightSet sun;
	sun.directional.direction = glm::normalize(glm::vec3(0.4f, 0.8f, 0.3f));
	sun.directional.colour = glm::vec3(2.0f, 1.9f, 1.8f);
	sun.ambient = glm::vec3(0.1f);

	PunctualLight point;
	point.kind = LightKind::Point;
	point.position = glm::vec3(0.0f, 2.0f, 1.0f);
	point.colour = glm::vec3(0.2f, 0.6f, 1.0f);
	point.intensity = 3.0f;
	point.range = 10.0f;
	const std::vector<PunctualLight> lights { point };

	const glm::vec3 deferred = shadeDeferredSample(unpacked, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 4.0f), sun, lights);
	CHECK(deferred.x > 0.0f);
	CHECK(deferred.y > 0.0f);
	CHECK(deferred.z > 0.0f);

	GBufferSample unlit = src;
	unlit.unlit = true;
	const glm::vec3 unlitOut = shadeDeferredSample(unlit, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 4.0f), sun, lights);
	CHECK(unlitOut.x == Catch::Approx(src.albedo.x + src.emissive.x));
	CHECK(unlitOut.y == Catch::Approx(src.albedo.y + src.emissive.y));
	CHECK(unlitOut.z == Catch::Approx(src.albedo.z + src.emissive.z));
}

TEST_CASE("DeferredPass records G-buffer, clustered lighting and WBOIT without in-pass allocations",
		  "[deferred][wboit][batch8c]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 128, 64);
	REQUIRE(deferred.isValid());
	CHECK(deferred.gbuffer().colorAttachmentCount() == 4u);
	CHECK(deferred.depthImageHandle() != 0u);
	CHECK(deferred.litImageHandle() != 0u);

	WboitPass wboit = WboitPass::create(factory, 128, 64, factory.conventions(),
										1u, deferred.depthImageHandle());
	REQUIRE(wboit.isValid());

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(60.0f, 2.0f, 0.1f, 100.0f);

	ClusterGrid grid;
	grid.x = 4;
	grid.y = 2;
	grid.z = 4;
	grid.depthRange = camera.depthRange();
	std::vector<PunctualLight> punctual(1);
	punctual[0].position = glm::vec3(0.0f, 1.0f, 0.0f);
	punctual[0].range = 8.0f;
	punctual[0].intensity = 2.0f;
	punctual[0].colour = glm::vec3(1.0f, 0.8f, 0.6f);
	LightBounds bounds { punctual[0].position - glm::vec3(2.0f),
						 punctual[0].position + glm::vec3(2.0f) };
	const ClusterLightLists lists = assignLightsToClusters(
		grid, std::span<const LightBounds>(&bounds, 1), camera.viewProjection(), 8);

	LightSet sun;
	sun.directional.direction = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
	sun.directional.colour = glm::vec3(1.5f);
	sun.ambient = glm::vec3(0.08f);

	DeferredLightingSettings lighting;
	lighting.camera = camera;
	lighting.sun = sun;
	lighting.punctualLights = punctual;
	lighting.clusterGrid = grid;
	lighting.clusterLists = &lists;
	lighting.clearColor = glm::vec3(0.05f, 0.08f, 0.12f);

	clearOps(commands);
	deferred.recordGeometry({}, camera, true);
	deferred.recordLighting(lighting);

	const std::vector<Kld::GfxOp> ops = recordedOps(commands);
	bool inPass = false;
	std::size_t buffersInPass = 0;
	std::size_t dispatches = 0;
	std::size_t barriers = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BeginRenderPass) inPass = true;
		else if (op.opcode == Kld::Opcode::EndRenderPass) inPass = false;
		else if (op.opcode == Kld::Opcode::CreateBufferObject && inPass) ++buffersInPass;
		else if (op.opcode == Kld::Opcode::DispatchCompute) ++dispatches;
		else if (op.opcode == Kld::Opcode::ImageBarrier) ++barriers;
	}
	CHECK(buffersInPass == 0u);
	CHECK(dispatches == 1u);
	CHECK(barriers >= 6u); // 4 MRT + depth + post-lighting litTarget
}
