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
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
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

	// Regression check: DeferredPass must use the engine's canonical VertexLayoutBuilder layout
	// (UN8x4 Colour0, 60-byte stride), not a hand-rolled F32x4 colour struct (72-byte stride).
	const VertexLayout expectedLayout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	bool sawDeferredPipeline = false;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::CreatePipeline
			&& op.opt.opCreatePipeline.name != nullptr
			&& std::string_view(op.opt.opCreatePipeline.name) == "LotteDeferredGBuffer") {
			sawDeferredPipeline = true;
			REQUIRE(op.opt.opCreatePipeline.vertexInput != nullptr);
			CHECK(op.opt.opCreatePipeline.vertexInput->stride == expectedLayout.stride());
			bool foundColor = false;
			for (const Kld::AttributeDescriptor& attr : op.opt.opCreatePipeline.vertexInput->descriptors) {
				if (attr.SemanticName == "COLOR" && attr.SemanticIndex == 0) {
					foundColor = true;
					CHECK(attr.type == Kld::PrimitiveType::UN8x4);
				}
			}
			CHECK(foundColor);
		}
	}
	CHECK(sawDeferredPipeline);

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

TEST_CASE("DeferredPass feeds HdrChain::resolveWithInputs and retains per-draw UBOs until next frame",
		  "[deferred][post][batch8c]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 128, 64);
	REQUIRE(deferred.isValid());

	HdrChainDescription hdrDesc;
	hdrDesc.width = 128;
	hdrDesc.height = 64;
	hdrDesc.outputFormat = Kld::TextureFormat::RGBA8U;
	hdrDesc.aoEnabled = true;
	hdrDesc.screenSpaceDisplacement.enabled = true;
	hdrDesc.antialias = AntialiasMode::Fxaa;
	HdrChain hdr = HdrChain::create(factory, hdrDesc);
	REQUIRE(hdr.isValid());

	RenderTargetDescription outDesc;
	outDesc.width = 128;
	outDesc.height = 64;
	outDesc.colorFormat = Kld::TextureFormat::RGBA8U;
	outDesc.depth = false;
	outDesc.sampleable = true;
	RenderTarget output = RenderTarget::create(factory, outDesc);
	REQUIRE(output.isValid());

	// Dummy mesh with 1 triangle so recordGeometry allocates per-draw UBOs.
	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	MeshData mesh(layout);
	mesh.openSubmesh();
	for (int i = 0; i < 3; ++i) {
		const std::uint32_t v = mesh.pushVertex();
		const float p[3] { float(i), 0.0f, 0.0f };
		const float n[3] { 0.0f, 1.0f, 0.0f };
		const float t[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		const float c[4] { 1.0f, 1.0f, 1.0f, 1.0f };
		const float uv[2] { 0.0f, 0.0f };
		mesh.setVertexChannel(v, VertexChannel::Position, p);
		mesh.setVertexChannel(v, VertexChannel::Normal, n);
		mesh.setVertexChannel(v, VertexChannel::Tangent, t);
		mesh.setVertexChannel(v, VertexChannel::Colour0, c);
		mesh.setVertexChannel(v, VertexChannel::TexCoord0, uv);
		mesh.setVertexChannel(v, VertexChannel::TexCoord1, uv);
		mesh.pushIndex(v);
	}
	mesh.closeSubmesh();
	UploadedMesh uploaded = uploadMesh(commands, mesh);

	DeferredDraw draw;
	draw.mesh = uploaded.view(mesh);
	draw.range.indexCount = 3u;

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(1.0f, 2.0f, 0.1f, 100.0f);

	clearOps(commands);
	deferred.recordGeometry(std::span<const DeferredDraw>(&draw, 1u), camera, true);
	const std::vector<Kld::GfxOp> geomOps = recordedOps(commands);
	std::size_t destroyedDuringGeom = 0u;
	for (const Kld::GfxOp& op : geomOps) {
		if (op.opcode == Kld::Opcode::DestroyBufferObject)
			++destroyedDuringGeom;
	}
	// First recordGeometry must not destroy the per-draw buffers before submission.
	CHECK(destroyedDuringGeom == 0u);

	DeferredLightingSettings lighting;
	lighting.camera = camera;
	lighting.sun.directional.direction = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
	lighting.sun.directional.colour = glm::vec3(1.5f);
	lighting.sun.ambient = glm::vec3(0.15f);
	lighting.clearColor = glm::vec3(0.1f, 0.12f, 0.16f);
	deferred.recordLighting(lighting);

	HdrSceneInputs inputs;
	inputs.colour = deferred.litImageHandle();
	inputs.depth = deferred.depthImageHandle();
	inputs.normal = deferred.gbuffer().colorImage(1).id();
	inputs.ambient = 0u;
	inputs.surface = 0u;
	clearOps(commands);
	GradeSettings grade;
	hdr.resolveWithInputs(inputs, grade, output, 0u, glm::inverse(camera.canonicalViewProjection()),
						  camera.position());
	const std::vector<Kld::GfxOp> postOps = recordedOps(commands);
	std::size_t postDispatches = 0u;
	for (const Kld::GfxOp& op : postOps) {
		if (op.opcode == Kld::Opcode::DispatchCompute)
			++postDispatches;
	}
	// Bloom + grade + FXAA run; SSAO and SSD are skipped cleanly because ambient/surface are 0.
	CHECK(postDispatches >= 2u);

	HdrSceneInputs invalid;
	CHECK_THROWS_AS(hdr.resolveWithInputs(invalid, grade, output), std::logic_error);
}

TEST_CASE("DeferredShadowInputs copies frame shadow data and DeferredPass binds shadow slots",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;

	FrameUniforms frame {};
	frame.ambient = glm::fvec4(0.04f, 0.05f, 0.07f, 0.85f);
	frame.shadowParameters = glm::fvec4(1.0f, 1.0f / 1024.0f, 0.002f, 0.005f);
	frame.shadowCascadeSplits = glm::fvec4(10.0f, 30.0f, 3.0f, 0.1f);
	frame.shadowAtlas = glm::fvec4(3.0f, 1.0f, 2.0f, 6.0f);
	frame.shadowQuality = glm::fvec4(3.0f, 2.0f, 4.0f, 0.0f);
	frame.spotShadowArrayParameters[0] = glm::fvec4(1.0f, 1.0f / 512.0f, 0.001f, 2.0f);
	frame.pointShadowArrayParameters[0] = glm::fvec4(1.0f, 1.0f / 256.0f, 0.002f, 1.0f);

	const DeferredShadowInputs disabled = DeferredShadowInputs::fromFrame(frame, 0u, 0u, 0u);
	CHECK(disabled.ambientShadowStrength == Catch::Approx(0.85f));
	CHECK(disabled.uniforms.shadowParameters.x == 0.0f);
	CHECK(disabled.uniforms.spotShadowArrayParameters[0].x == 0.0f);
	CHECK(disabled.uniforms.pointShadowArrayParameters[0].x == 0.0f);

	const DeferredShadowInputs enabled = DeferredShadowInputs::fromFrame(frame, 100u, 200u, 300u);
	CHECK(enabled.directionalMap0 == 100u);
	CHECK(enabled.spotAtlas == 200u);
	CHECK(enabled.pointAtlas == 300u);
	CHECK(enabled.uniforms.shadowParameters.x == 1.0f);
	CHECK(enabled.uniforms.shadowCascadeSplits.z == 3.0f);
	CHECK(enabled.uniforms.spotShadowArrayParameters[0].x == 1.0f);
	CHECK(enabled.uniforms.pointShadowArrayParameters[0].x == 1.0f);

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 64, 64);
	REQUIRE(deferred.isValid());

	RenderTargetDescription shadowDesc;
	shadowDesc.width = 16;
	shadowDesc.height = 16;
	shadowDesc.depth = true;
	shadowDesc.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	shadowDesc.sampleable = true;
	RenderTarget cascadeAtlas = RenderTarget::create(factory, shadowDesc);
	RenderTarget spotAtlas = RenderTarget::create(factory, shadowDesc);
	RenderTarget pointAtlas = RenderTarget::create(factory, shadowDesc);
	REQUIRE(cascadeAtlas.isValid());
	REQUIRE(spotAtlas.isValid());
	REQUIRE(pointAtlas.isValid());

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);

	DeferredLightingSettings lighting;
	lighting.camera = camera;
	lighting.sun.directional.direction = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
	lighting.sun.directional.colour = glm::vec3(2.0f);
	lighting.sun.ambient = glm::vec3(0.05f);
	// Intentionally pass cascadeAtlas for both map0 and map1 to verify barrier deduplication.
	lighting.shadows = DeferredShadowInputs::fromFrame(
		frame,
		cascadeAtlas.depthImage().id(),
		spotAtlas.depthImage().id(),
		pointAtlas.depthImage().id(),
		cascadeAtlas.depthImage().id());

	deferred.recordGeometry({}, camera, true);
	clearOps(commands);
	deferred.recordLighting(lighting);

	const std::vector<Kld::GfxOp> ops = recordedOps(commands);
	std::size_t cascadeBarriers = 0u;
	std::size_t spotBarriers = 0u;
	std::size_t pointBarriers = 0u;
	bool boundShadowSampler = false;
	bool boundShadowUbo = false;
	std::array<Kld::HandleId, 5> boundShadowTex {};
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::ImageBarrier) {
			const Kld::HandleId img = op.opt.opImageBarrier.image;
			if (img == cascadeAtlas.depthImage().id()) ++cascadeBarriers;
			if (img == spotAtlas.depthImage().id()) ++spotBarriers;
			if (img == pointAtlas.depthImage().id()) ++pointBarriers;
		} else if (op.opcode == Kld::Opcode::BindSampler && op.opt.opBindSampler.slot == 1u) {
			boundShadowSampler = (op.opt.opBindSampler.sampler != 0u);
		} else if (op.opcode == Kld::Opcode::BindUniformBuffer
				   && op.opt.opBindUniformBuffer.slot == 1u) {
			boundShadowUbo = (op.opt.opBindUniformBuffer.size == sizeof(DeferredShadowUniforms));
		} else if (op.opcode == Kld::Opcode::BindTexture) {
			const std::uint32_t slot = op.opt.opBindTexture.slot;
			if (slot >= 5u && slot <= 9u) {
				boundShadowTex[slot - 5u] = op.opt.opBindTexture.texture;
			}
		}
	}
	CHECK(cascadeBarriers == 1u);
	CHECK(spotBarriers == 1u);
	CHECK(pointBarriers == 1u);
	CHECK(boundShadowSampler);
	CHECK(boundShadowUbo);
	CHECK(boundShadowTex[0] == cascadeAtlas.depthImage().id());
	CHECK(boundShadowTex[1] == cascadeAtlas.depthImage().id());
	CHECK(boundShadowTex[2] != 0u); // fallback R32F
	CHECK(boundShadowTex[3] == spotAtlas.depthImage().id());
	CHECK(boundShadowTex[4] == pointAtlas.depthImage().id());
}

TEST_CASE("DeferredEnvironmentInputs gates IBL/skybox/fog and DeferredPass binds environment slots and ambient UAV",
		  "[deferred][post][batch8c]")
{
	using namespace Lotte::Gfx;

	FrameUniforms frame {};
	frame.environmentParameters = glm::fvec4(2.0f, 0.75f, 0.0f, 4.0f);
	frame.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.0035f);

	// Full prefiltered IBL mode.
	const DeferredEnvironmentInputs mode2 =
		DeferredEnvironmentInputs::fromFrame(frame, 10u, 20u, 30u, 40u, true, 1.25f);
	CHECK(mode2.environmentParameters.x == 2.0f);
	CHECK(mode2.environmentParameters.y == Catch::Approx(0.75f));
	CHECK(mode2.environmentParameters.w == Catch::Approx(4.0f));
	CHECK(mode2.fogParameters.w == Catch::Approx(0.0035f));
	CHECK(mode2.renderSkybox);
	CHECK(mode2.skyboxIntensity == Catch::Approx(1.25f));

	// Missing prefiltered textures fall back to raw cubemap mode (1).
	const DeferredEnvironmentInputs fallbackRaw =
		DeferredEnvironmentInputs::fromFrame(frame, 10u, 20u, 0u, 40u, true);
	CHECK(fallbackRaw.environmentParameters.x == 1.0f);
	CHECK(fallbackRaw.renderSkybox);

	// Missing environment cubemap falls back to constant ambient mode (0) and disables skybox.
	const DeferredEnvironmentInputs fallbackNone =
		DeferredEnvironmentInputs::fromFrame(frame, 0u, 20u, 30u, 40u, true);
	CHECK(fallbackNone.environmentParameters.x == 0.0f);
	CHECK_FALSE(fallbackNone.renderSkybox);

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 64, 64);
	REQUIRE(deferred.isValid());
	CHECK(deferred.ambientImageHandle() != 0u);

	const std::array<std::uint8_t, 4> px { 128u, 128u, 128u, 255u };
	Lotte::Texture envCube = Lotte::KldOopDetail::createTextureCube(
		commands, Kld::TextureFormat::RGBA8U, 1, false, 1);
	const std::array<std::uint8_t, 6u * 4u> arrPx {};
	Lotte::Texture irrArr = factory.createTexture2DArray(Kld::TextureFormat::RGBA8U, 1, 1, 6, arrPx.data());
	Lotte::Texture prefArr = factory.createTexture2DArray(Kld::TextureFormat::RGBA8U, 1, 1, 6, arrPx.data());
	Lotte::Texture brdfTex = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, px.data());

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);

	DeferredLightingSettings lighting;
	lighting.camera = camera;
	lighting.sun.directional.direction = glm::normalize(glm::vec3(0.5f, 1.0f, 0.3f));
	lighting.sun.directional.colour = glm::vec3(2.0f);
	lighting.sun.ambient = glm::vec3(0.05f);
	lighting.environment = DeferredEnvironmentInputs::fromFrame(
		frame, envCube.id(), irrArr.id(), prefArr.id(), brdfTex.id(), true, 1.0f);

	deferred.recordGeometry({}, camera, true);
	clearOps(commands);
	deferred.recordLighting(lighting);

	const std::vector<Kld::GfxOp> ops = recordedOps(commands);
	bool boundEnvSampler = false;
	bool boundAmbientUav = false;
	bool ambientBarrier = false;
	std::array<std::pair<Kld::HandleId, Kld::TextureBindingType>, 4> boundEnv {};
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindSampler && op.opt.opBindSampler.slot == 2u) {
			boundEnvSampler = (op.opt.opBindSampler.sampler != 0u);
		} else if (op.opcode == Kld::Opcode::BindStorageImage
				   && op.opt.opBindStorageImage.slot == 1u) {
			boundAmbientUav = (op.opt.opBindStorageImage.image == deferred.ambientImageHandle());
		} else if (op.opcode == Kld::Opcode::ImageBarrier
				   && op.opt.opImageBarrier.image == deferred.ambientImageHandle()) {
			ambientBarrier = true;
		} else if (op.opcode == Kld::Opcode::BindTexture) {
			const std::uint32_t slot = op.opt.opBindTexture.slot;
			if (slot >= 10u && slot <= 13u) {
				boundEnv[slot - 10u] = { op.opt.opBindTexture.texture, op.opt.opBindTexture.type };
			}
		}
	}
	CHECK(boundEnvSampler);
	CHECK(boundAmbientUav);
	CHECK(ambientBarrier);
	CHECK(boundEnv[0].first == envCube.id());
	CHECK(boundEnv[0].second == Kld::TextureBindingType::TextureCube);
	CHECK(boundEnv[1].first == irrArr.id());
	CHECK(boundEnv[1].second == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(boundEnv[2].first == prefArr.id());
	CHECK(boundEnv[2].second == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(boundEnv[3].first == brdfTex.id());
	CHECK(boundEnv[3].second == Kld::TextureBindingType::Texture2D);

	// Verify HdrChain runs SSAO when DeferredPass provides ambientImageHandle().
	HdrChainDescription hdrDesc;
	hdrDesc.width = 64;
	hdrDesc.height = 64;
	hdrDesc.outputFormat = Kld::TextureFormat::RGBA8U;
	hdrDesc.aoEnabled = true;
	HdrChain hdr = HdrChain::create(factory, hdrDesc);
	REQUIRE(hdr.isValid());
	RenderTargetDescription outDesc;
	outDesc.width = 64;
	outDesc.height = 64;
	outDesc.colorFormat = Kld::TextureFormat::RGBA8U;
	outDesc.depth = false;
	outDesc.sampleable = true;
	RenderTarget output = RenderTarget::create(factory, outDesc);
	REQUIRE(output.isValid());

	HdrSceneInputs inputs;
	inputs.colour = deferred.litImageHandle();
	inputs.depth = deferred.depthImageHandle();
	inputs.normal = deferred.gbuffer().colorImage(1).id();
	inputs.ambient = deferred.ambientImageHandle();
	clearOps(commands);
	GradeSettings grade;
	hdr.resolveWithInputs(inputs, grade, output, 0u, glm::inverse(camera.canonicalViewProjection()),
						  camera.position());
	std::size_t dispatches = 0u;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::DispatchCompute) {
			++dispatches;
		}
	}
	// SSAO + bloom/grade dispatches all execute when ambient is supplied.
	CHECK(dispatches >= 3u);
}

TEST_CASE("DeferredAreaLightUniforms copies area lights and DeferredPass binds LTC slots",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;

	PunctualLightBlock block {};
	block.areaCount.x = 99u; // deliberately over MaxAreaLights
	block.areaPositionWidth[0] = glm::fvec4(0.0f, 5.5f, 0.0f, 3.0f);
	block.areaRightHeight[0] = glm::fvec4(1.0f, 0.0f, 0.0f, 3.0f);
	block.areaUp[0] = glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f);
	block.areaColour[0] = glm::fvec4(0.70f, 0.42f, 0.20f, 0.0f);

	const DeferredAreaLightUniforms area = DeferredAreaLightUniforms::fromLights(block);
	CHECK(area.areaCount.x == MaxAreaLights);
	CHECK(area.areaPositionWidth[0] == block.areaPositionWidth[0]);
	CHECK(area.areaRightHeight[0] == block.areaRightHeight[0]);
	CHECK(area.areaUp[0] == block.areaUp[0]);
	CHECK(area.areaColour[0] == block.areaColour[0]);

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 64, 64);
	REQUIRE(deferred.isValid());

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);

	DeferredLightingSettings lighting;
	lighting.camera = camera;
	lighting.areaLights = area;
	deferred.recordGeometry({}, camera, true);
	clearOps(commands);
	deferred.recordLighting(lighting);

	bool boundAreaUbo = false;
	bool boundLtcSsbo = false;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer
			&& op.opt.opBindUniformBuffer.slot == 2u) {
			boundAreaUbo = (op.opt.opBindUniformBuffer.size == sizeof(DeferredAreaLightUniforms));
		} else if (op.opcode == Kld::Opcode::BindStorageBuffer
				   && op.opt.opBindStorageBuffer.slot == 3u) {
			boundLtcSsbo = (op.opt.opBindStorageBuffer.buffer != 0u
							&& op.opt.opBindStorageBuffer.size > 0u);
		}
	}
	CHECK(boundAreaUbo);
	CHECK(boundLtcSsbo);
}

TEST_CASE("RenderTarget supports externalColors sharing and rejects multisampled externalColors",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);

	RenderTargetDescription baseDesc;
	baseDesc.width = 32;
	baseDesc.height = 16;
	baseDesc.colorFormat = Kld::TextureFormat::RGBA16F;
	baseDesc.depth = true;
	baseDesc.sampleable = true;
	baseDesc.storage = true;
	RenderTarget base = RenderTarget::create(factory, baseDesc);
	REQUIRE(base.isValid());

	RenderTargetDescription sharedDesc;
	sharedDesc.width = 32;
	sharedDesc.height = 16;
	sharedDesc.colorFormat = Kld::TextureFormat::RGBA16F;
	sharedDesc.extraColorFormats = { Kld::TextureFormat::RGBA16F };
	sharedDesc.externalColors = { 0u, base.colorImage(0).id() };
	sharedDesc.externalDepth = base.depthImage().id();
	sharedDesc.sampleable = true;
	sharedDesc.storage = true;
	RenderTarget shared = RenderTarget::create(factory, sharedDesc);
	REQUIRE(shared.isValid());
	CHECK(shared.colorImageHandle(0) != 0u);
	CHECK(shared.colorImageHandle(0) != base.colorImage(0).id());
	CHECK(shared.colorImageHandle(1) == base.colorImage(0).id());

	clearOps(commands);
	{
		RenderPassScope scope = shared.beginPass(commands, RenderPassOptions { false, false });
		CHECK(scope.isOpen());
	}
	shared.bindStorage(commands, 0u, Kld::StorageAccess::WriteOnly, 1u);
	bool sawExternalStorage = false;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::BindStorageImage
			&& op.opt.opBindStorageImage.image == base.colorImage(0).id()) {
			sawExternalStorage = true;
		}
	}
	CHECK(sawExternalStorage);

	sharedDesc.samples = 4u;
	sharedDesc.externalDepth = 0u;
	CHECK_THROWS_AS(RenderTarget::create(factory, sharedDesc), std::invalid_argument);
}

TEST_CASE("DeferredPass shares 5-MRT litTarget, supports morph/instanced draws and overlay barriers",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	DeferredPass deferred = DeferredPass::create(factory, 64, 32);
	REQUIRE(deferred.isValid());
	CHECK(deferred.litTarget().isValid());
	CHECK(deferred.litTarget().colorAttachmentCount() == 5u);
	CHECK(deferred.litTarget().colorImageHandle(0) == deferred.litImageHandle());
	CHECK(deferred.litTarget().colorImageHandle(1) == deferred.normalImageHandle());
	CHECK(deferred.litTarget().colorImageHandle(1) == deferred.gbuffer().colorImage(1).id());
	CHECK(deferred.litTarget().colorImageHandle(2) == deferred.ambientImageHandle());
	CHECK(deferred.litTarget().description().externalDepth == deferred.depthImageHandle());

	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	MeshData mesh(layout);
	mesh.openSubmesh();
	for (int i = 0; i < 3; ++i) {
		const std::uint32_t v = mesh.pushVertex();
		const float p[3] { float(i), 0.0f, 0.0f };
		const float n[3] { 0.0f, 1.0f, 0.0f };
		const float t[4] { 1.0f, 0.0f, 0.0f, 1.0f };
		const float c[4] { 1.0f, 1.0f, 1.0f, 1.0f };
		const float uv[2] { 0.0f, 0.0f };
		mesh.setVertexChannel(v, VertexChannel::Position, p);
		mesh.setVertexChannel(v, VertexChannel::Normal, n);
		mesh.setVertexChannel(v, VertexChannel::Tangent, t);
		mesh.setVertexChannel(v, VertexChannel::Colour0, c);
		mesh.setVertexChannel(v, VertexChannel::TexCoord0, uv);
		mesh.setVertexChannel(v, VertexChannel::TexCoord1, uv);
		mesh.pushIndex(v);
	}
	mesh.closeSubmesh();
	UploadedMesh uploaded = uploadMesh(commands, mesh);

	MorphTargetSet morphSet;
	morphSet.setVertexCount(3u);
	MorphTarget target;
	target.name = "smile";
	target.positions.resize(3u, glm::fvec3(0.0f, 0.25f, 0.0f));
	morphSet.addTarget(std::move(target), 0.75f);
	UploadedMorphTargets uploadedMorph = UploadedMorphTargets::create(factory, morphSet);
	REQUIRE(uploadedMorph.isValid());

	const std::array<InstanceRecord, 2> instances {
		InstanceRecord {},
		InstanceRecord {},
	};
	InstanceBuffer instanceBuf = InstanceBuffer::create(factory, instances);
	REQUIRE(instanceBuf.isValid());

	DeferredDraw morphDraw;
	morphDraw.mesh = uploaded.view(mesh);
	morphDraw.range.indexCount = 3u;
	morphDraw.range.instanceCount = 1u;
	morphDraw.morph = &uploadedMorph;
	morphDraw.morphSet = &morphSet;
	morphDraw.morphVertexBase = 0u;

	DeferredDraw instDraw;
	instDraw.mesh = uploaded.view(mesh);
	instDraw.range.indexCount = 3u;
	instDraw.range.instanceCount = 2u;
	instDraw.instanceBuffer = instanceBuf.handle();
	instDraw.instanceCount = instanceBuf.count();

	Camera camera(factory.conventions());
	camera.lookAt(glm::vec3(0.0f, 1.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	camera.setPerspective(1.0f, 2.0f, 0.1f, 100.0f);

	const std::array<DeferredDraw, 2> draws { morphDraw, instDraw };
	clearOps(commands);
	deferred.recordGeometry(draws, camera, true);
	deferred.recordPrepareForwardOverlay();
	deferred.recordPreparePostResolve();

	bool inPass = false;
	std::size_t buffersInPass = 0u;
	bool sawMorphUbo = false;
	bool sawMorphSsbo = false;
	bool sawInstSsbo = false;
	bool sawInstancedDraw = false;
	std::size_t overlayBarriers = 0u;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::BeginRenderPass) inPass = true;
		else if (op.opcode == Kld::Opcode::EndRenderPass) inPass = false;
		else if (op.opcode == Kld::Opcode::CreateBufferObject && inPass) ++buffersInPass;
		else if (op.opcode == Kld::Opcode::BindUniformBuffer
				 && op.opt.opBindUniformBuffer.slot == 5u
				 && op.opt.opBindUniformBuffer.size == sizeof(MorphUniforms)) {
			sawMorphUbo = true;
		} else if (op.opcode == Kld::Opcode::BindStorageBuffer
				   && op.opt.opBindStorageBuffer.slot == 6u
				   && op.opt.opBindStorageBuffer.buffer == uploadedMorph.handle()) {
			sawMorphSsbo = true;
		} else if (op.opcode == Kld::Opcode::BindStorageBuffer
				   && op.opt.opBindStorageBuffer.slot == 1u
				   && op.opt.opBindStorageBuffer.buffer == instanceBuf.handle()) {
			sawInstSsbo = true;
		} else if (op.opcode == Kld::Opcode::DrawIndexedTrianglesInstanced
				   && op.opt.opDrawIndexedTrianglesInstanced.instanceCount == 2u) {
			sawInstancedDraw = true;
		} else if (op.opcode == Kld::Opcode::ImageBarrier && !inPass) {
			const Kld::HandleId img = op.opt.opImageBarrier.image;
			if (img == deferred.litImageHandle() || img == deferred.normalImageHandle()
				|| img == deferred.ambientImageHandle() || img == deferred.depthImageHandle()) {
				++overlayBarriers;
			}
		}
	}
	CHECK(buffersInPass == 0u);
	CHECK(sawMorphUbo);
	CHECK(sawMorphSsbo);
	CHECK(sawInstSsbo);
	CHECK(sawInstancedDraw);
	CHECK(overlayBarriers == 8u);
}

TEST_CASE("isDeferredGBufferEligible accepts Core-PBR and rejects extended forward-only features",
		  "[deferred][batch8c]")
{
	using namespace Lotte::Gfx;
	using namespace Lotte::Material;

	const auto defaultMatSurface = []() {
		MaterialDescription desc;
		return materialSurfaceUniforms(desc);
	};

	FrameUniforms frame {};
	SurfaceConstants surface {};
	MaterialTextureHandles textures {};
	textures.baseColour = 1u;
	textures.metallicRoughness = 2u;
	textures.normal = 3u;
	textures.occlusion = 4u;
	textures.emissive = 5u;

	CHECK(isDeferredGBufferEligible(frame, surface, defaultMatSurface(), textures, false));
	CHECK_FALSE(isDeferredGBufferEligible(frame, surface, defaultMatSurface(), textures, true));

	{
		FrameUniforms f = frame;
		f.alphaTestParameters.x = 1.0f;
		CHECK_FALSE(isDeferredGBufferEligible(f, surface, defaultMatSurface(), textures, false));
	}
	{
		FrameUniforms f = frame;
		f.probeBoundsMin.w = 1.0f;
		f.probeCounts.x = 4.0f;
		CHECK_FALSE(isDeferredGBufferEligible(f, surface, defaultMatSurface(), textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.surface.x = 1.33f; // custom IOR
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.surface.y = 0.5f; // dispersion
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.specular.x = 0.5f; // specular factor
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.specular.y = 0.8f; // specular colour
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialTextureHandles t = textures;
		t.specular = 10u;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, defaultMatSurface(), t, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.clearcoat.x = 1.0f;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.sheen.x = 0.5f;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.anisotropy.x = 0.5f;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.transmission.x = 0.5f;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.transmission.y = 0.2f; // thickness / volume
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.transmission.w = 1.0f; // iridescence
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.scatter.w = 0.5f; // scatter
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialTextureHandles t = textures;
		t.multiscatterColour = 11u;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, defaultMatSurface(), t, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.surface.w = 0.05f; // parallax height scale
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
	{
		MaterialTextureHandles t = textures;
		t.heightMap = 12u;
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, defaultMatSurface(), t, false));
	}
	{
		MaterialSurfaceUniforms m = defaultMatSurface();
		m.uvRow0[0] = glm::fvec4(2.0f, 0.0f, 0.0f, 0.0f);
		CHECK_FALSE(isDeferredGBufferEligible(frame, surface, m, textures, false));
	}
}

TEST_CASE("WboitPass recordEmit binds ObjectUniforms at vertex slot b4",
		  "[wboit][deferred][batch8c]")
{
	using namespace Lotte::Gfx;

	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	WboitPass wboit = WboitPass::create(factory, 64, 32, factory.conventions(), 1u, 0u);
	REQUIRE(wboit.isValid());

	const VertexLayout layout = VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	const EmbeddedShader& vert = embeddedShader("lambert.vert");
	const EmbeddedShader& frag = embeddedShader("wboit_accumulate.frag");
	const std::span<const Kld::AttributeDescriptor> attrs = layout.attributes();
	wboit.setEmitPipeline(Pipeline(
		{ ShaderBinary(vert.stage, vert.wordSpan()), ShaderBinary(frag.stage, frag.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()), layout.stride()));

	clearOps(commands);
	wboit.recordEmit(FrameUniforms {}, {});
	bool sawObjectUbo = false;
	for (const Kld::GfxOp& op : recordedOps(commands)) {
		if (op.opcode == Kld::Opcode::BindUniformBuffer
			&& op.opt.opBindUniformBuffer.slot == 4u
			&& op.opt.opBindUniformBuffer.size == sizeof(ObjectUniforms)) {
			sawObjectUbo = true;
		}
	}
	CHECK(sawObjectUbo);
}
