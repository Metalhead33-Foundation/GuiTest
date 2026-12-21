/**
 * @file GrassTests.cpp
 * @brief The chunked grass field: CPU reference (`LteGrass.hpp`) and the recorded scatter/draw.
 *
 * The suite has no device, so the scatter, the chunk table, the padded clip cull, the LOD chain and
 * the wind field are asserted through their CPU references (which the shaders transcribe), and the
 * GPU path through the recorded `GfxOp` stream - the way the shell, grading and post-chain tests
 * do it.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteGrass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>

namespace {

using namespace Lotte::Gfx;

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

std::vector<Kld::GfxOp> opsSince(Lotte::CommandBuffer& commands, std::size_t start)
{
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	return std::vector<Kld::GfxOp>(all.begin() + static_cast<std::ptrdiff_t>(start), all.end());
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

Kld::GfxOp const* findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == opcode) {
			return &op;
		}
	}
	return nullptr;
}

/// @brief A camera at `z = +5` looking down `-z`, 60 degree vertical field of view, `[0, 1]` depth.
Camera testCamera()
{
	Camera camera;
	camera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	camera.lookAt(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f));
	return camera;
}

/// @brief The `y` of a vertex; Position is the first attribute at offset 0 in the grass layout.
float vertexY(const MeshData& mesh, std::uint32_t vertex)
{
	const auto bytes = mesh.vertexBytes();
	const std::size_t stride = mesh.vertexLayout().stride();
	float y = 0.0f;
	std::memcpy(&y, bytes.data() + std::size_t(vertex) * stride + sizeof(float), sizeof(float));
	return y;
}

} // namespace

TEST_CASE("Grass procedural strand mask tapers the blade silhouette", "[grass][mask]")
{
	CHECK(grassStrandCoverage(glm::fvec2(0.5f, 0.0f)) == Catch::Approx(1.0f));
	CHECK(grassStrandCoverage(glm::fvec2(0.5f, 1.0f)) == Catch::Approx(1.0f));
	CHECK(grassStrandCoverage(glm::fvec2(0.0f, 0.5f)) == Catch::Approx(0.0f));
	CHECK(grassStrandCoverage(glm::fvec2(1.0f, 0.5f)) == Catch::Approx(0.0f));
	CHECK(grassStrandCoverage(glm::fvec2(0.25f, 1.0f)) == Catch::Approx(0.0f));
	CHECK(grassStrandCoverage(glm::fvec2(0.5f, 0.5f))
		> grassStrandCoverage(glm::fvec2(0.25f, 0.5f)));
}

TEST_CASE("Grass scatter is a deterministic jittered grid", "[grass][scatter]")
{
	GrassFieldSettings settings;
	settings.dimension = 8;
	settings.cellSize = 0.5f;
	settings.scale = 1.0f;
	settings.jitter = 0.1f;
	settings.seed = 7u;
	const auto heightAt = [](float x, float z) { return 0.25f * std::sin(x) + 0.1f * z; };
	const std::vector<GrassInstance> first = initialiseGrassField(settings, heightAt);
	const std::vector<GrassInstance> second = initialiseGrassField(settings, heightAt);
	REQUIRE(first.size() == 8u * 8u);
	REQUIRE(second.size() == first.size());

	const float extent = grassFieldExtent(settings);
	CHECK(extent == Catch::Approx(4.0f));
	const float cell = settings.cellSize * settings.scale;
	const float jitterLimit = settings.jitter * cell;
	bool jittered = false;
	for (std::size_t index = 0; index < first.size(); ++index) {
		const GrassInstance& a = first[index];
		const GrassInstance& b = second[index];
		CHECK(a.position == b.position);
		CHECK(a.scale == b.scale);
		CHECK(a.uv == b.uv);
		const std::uint32_t gx = static_cast<std::uint32_t>(index % 8u);
		const std::uint32_t gz = static_cast<std::uint32_t>(index / 8u);
		const float baseX = (float(gx) - 4.0f) * cell;
		const float baseZ = (float(gz) - 4.0f) * cell;
		CHECK(std::abs(a.position.x - baseX) <= jitterLimit + 1e-5f);
		CHECK(std::abs(a.position.z - baseZ) <= jitterLimit + 1e-5f);
		CHECK(a.scale >= settings.minScale - 1e-5f);
		CHECK(a.scale <= settings.maxScale + 1e-5f);
		CHECK(a.position.y
			== Catch::Approx(heightAt(a.position.x, a.position.z) + settings.heightBias));
		CHECK(a.displacement == Catch::Approx(heightAt(a.position.x, a.position.z)));
		CHECK(a.position.w >= 0.0f);
		CHECK(a.position.w <= 1.0f);
		CHECK(a.uv.x >= 0.0f);
		CHECK(a.uv.x <= 1.0f);
		CHECK(a.uv.y >= 0.0f);
		CHECK(a.uv.y <= 1.0f);
		CHECK(a.uv.x
			== Catch::Approx(std::clamp((a.position.x + 0.5f * extent) / extent, 0.0f, 1.0f))
				   .margin(1e-4f));
		if (std::abs(a.position.x - baseX) > 1e-6f) {
			jittered = true;
		}
	}
	CHECK(jittered);

	// The height-map overload is the callable overload with bilinearSample at the texel-centre
	// coordinate (`u * width - 0.5`), the convention hardware sampling uses with clamp-to-edge.
	const std::array<float, 4> heights { 0.0f, 1.0f, 2.0f, 3.0f };
	const std::span<const float> map(heights);
	const std::vector<GrassInstance> mapped = initialiseGrassField(settings, map, 2, 2);
	const std::vector<GrassInstance> sampled =
		initialiseGrassField(settings, [&](float x, float z) {
			const float u = Elv::Util::clamp01((x + 0.5f * extent) / extent);
			const float v = Elv::Util::clamp01((z + 0.5f * extent) / extent);
			return Elv::Util::bilinearSample(map, 2, 2, std::clamp(u * 2.0f - 0.5f, 0.0f, 1.0f),
				std::clamp(v * 2.0f - 0.5f, 0.0f, 1.0f));
		});
	REQUIRE(mapped.size() == sampled.size());
	for (std::size_t index = 0; index < mapped.size(); ++index) {
		CHECK(mapped[index].position.y == Catch::Approx(sampled[index].position.y));
	}

	// A different seed moves the blades and the hashes.
	GrassFieldSettings reseeded = settings;
	reseeded.seed = 8u;
	const std::vector<GrassInstance> other = initialiseGrassField(reseeded, heightAt);
	// Blade 0 sits on a lattice point, so its jitter is zero for any seed; blade 1 moves.
	CHECK(other[1].position.x != first[1].position.x);
	CHECK(other[0].position.w != first[0].position.w);
}

TEST_CASE("Grass chunks cover every instance once inside their bounds", "[grass][scatter]")
{
	GrassFieldSettings settings;
	settings.dimension = 8;
	settings.cellSize = 0.5f;
	settings.chunkSize = 2.0f; // extent 4 -> two chunks per side
	const auto heightAt = [](float x, float z) { return 0.1f * (x + z); };
	std::vector<GrassInstance> instances = initialiseGrassField(settings, heightAt);
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	REQUIRE(grassChunkCount(settings) == 2u);
	REQUIRE(chunks.size() == 4u);
	std::uint32_t total = 0u;
	for (const GrassChunk& chunk : chunks) {
		CHECK_FALSE(chunk.bounds.isEmpty());
		CHECK(chunk.first + chunk.count <= instances.size());
		CHECK(chunk.extent.x > 0u);
		CHECK(chunk.extent.y > 0u);
		for (std::uint32_t i = 0; i < chunk.count; ++i) {
			const GrassInstance& instance = instances[chunk.first + i];
			CHECK(chunk.bounds.contains(glm::vec3(instance.position)));
			CHECK(chunk.bounds.maximum.y >= instance.position.y + instance.scale - 1e-5f);
			CHECK(grassChunkIndex(glm::vec3(instance.position), settings) == chunk.origin);
		}
		total += chunk.count;
	}
	CHECK(total == instances.size());
	// Grid order: chunk index == origin.y * chunkCount + origin.x.
	for (std::uint32_t index = 0; index < chunks.size(); ++index) {
		CHECK(chunks[index].origin.x == index % 2u);
		CHECK(chunks[index].origin.y == index / 2u);
	}

	// An empty chunk keeps its slot in the table with a flat (zero-height) box at its xz rect.
	GrassFieldSettings crafted;
	crafted.dimension = 4;
	crafted.cellSize = 0.5f;  // extent 2
	crafted.chunkSize = 1.0f; // two chunks per side
	std::vector<GrassInstance> hand(2);
	hand[0].position = glm::fvec4(-0.6f, 0.0f, -0.6f, 0.5f);
	hand[0].scale = 0.4f;
	hand[1].position = glm::fvec4(-0.7f, 0.2f, -0.4f, 0.25f);
	hand[1].scale = 0.3f;
	const std::vector<GrassChunk> handChunks = buildGrassChunks(hand, crafted);
	REQUIRE(handChunks.size() == 4u);
	CHECK(handChunks[0].count == 2u);
	CHECK(handChunks[0].bounds.maximum.y == Catch::Approx(0.5f));
	CHECK(handChunks[1].count == 0u);
	CHECK(handChunks[2].count == 0u);
	CHECK(handChunks[3].count == 0u);
	CHECK_FALSE(handChunks[1].bounds.isEmpty());
	CHECK(handChunks[1].bounds.minimum.y == 0.0f);
	CHECK(handChunks[1].bounds.maximum.y == 0.0f);
}

TEST_CASE("Grass chunk culling uses the padded clip vote and the distance limit", "[grass][cull]")
{
	GrassFieldSettings settings;
	settings.dimension = 8;
	settings.cellSize = 0.5f;  // extent 4
	settings.chunkSize = 4.0f; // one chunk: the whole field
	settings.cullMargin = 0.2f;
	settings.cullDistance = 0.0f; // disabled
	std::vector<GrassInstance> instances =
		initialiseGrassField(settings, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	REQUIRE(chunks.size() == 1u);

	const Camera camera = testCamera();
	const glm::mat4 viewProjection = camera.viewProjection();
	const glm::vec3 cameraPosition = camera.position();
	// Camera looking at the field: the chunk survives.
	CHECK(cullGrassInstances(viewProjection, cameraPosition, chunks, settings).size() == 1u);
	// A camera far to the side: the chunk is outside the clip volume.
	Camera sideCamera;
	sideCamera.setPerspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	sideCamera.lookAt(glm::vec3(100.0f, 0.0f, 5.0f), glm::vec3(100.0f, 0.0f, 0.0f));
	CHECK(cullGrassInstances(sideCamera.viewProjection(), sideCamera.position(), chunks, settings)
			  .empty());

	// The padded window (`-0.2..1.2`): a chunk just outside the right NDC edge survives with the
	// 0.2 margin and is dropped with margin 0.
	const float halfWidth = 5.0f * std::tan(glm::radians(30.0f));
	GrassChunk edge;
	edge.bounds.minimum = glm::vec3(halfWidth + 0.05f, -0.5f, -0.05f);
	edge.bounds.maximum = glm::vec3(halfWidth + 0.15f, 0.5f, 0.05f);
	const std::array<GrassChunk, 1> edgeTable { edge };
	CHECK(cullGrassInstances(viewProjection, cameraPosition, edgeTable, settings).size() == 1u);
	GrassFieldSettings noMargin = settings;
	noMargin.cullMargin = 0.0f;
	CHECK(cullGrassInstances(viewProjection, cameraPosition, edgeTable, noMargin).empty());

	// Distance limit: the box-to-camera distance is about 3.04 (3 along z, 0.5 in y); 2 culls it
	// and a large limit keeps it, zero disables the test.
	GrassFieldSettings limited = settings;
	limited.cullDistance = 2.0f;
	CHECK(cullGrassInstances(viewProjection, cameraPosition, chunks, limited).empty());
	limited.cullDistance = 80.0f;
	CHECK(cullGrassInstances(viewProjection, cameraPosition, chunks, limited).size() == 1u);

	// The reference is the generic CPU cull over the chunk CullInstances: same options, same
	// survivors, which is what makes the GPU vote and the CPU list comparable.
	CullOptions options;
	options.ndcMargin = settings.cullMargin;
	options.cameraPosition = glm::fvec3(cameraPosition);
	options.cullDistance = settings.cullDistance;
	const std::vector<CullInstance> chunkInstances = grassChunkCullInstances(chunks, 36u);
	const GpuCullResult generic =
		cullInstances(viewProjection, cameraPosition, chunkInstances, options);
	CHECK(generic.visible == cullGrassInstances(viewProjection, cameraPosition, chunks, settings));
	REQUIRE(generic.commands.size() == 1u);
	CHECK(generic.commands[0].indexCount == 36u);
	CHECK(generic.commands[0].instanceCount == chunks[0].count);

	// GpuCullPass records one dispatch for the chunks (and one indirect draw over them).
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	GpuCullPass pass = GpuCullPass::create(factory, 1u);
	pass.record(commands, viewProjection, chunkInstances, options);
	CHECK(countOps(writeOps(commands), Kld::Opcode::DispatchCompute) == 1u);
	pass.recordDraw(commands);
	CHECK(countOps(writeOps(commands), Kld::Opcode::DrawIndexedIndirect) == 1u);
}

TEST_CASE("Grass LOD switches at lodDistance and keeps LodSelector hysteresis", "[grass][lod]")
{
	GrassFieldSettings settings;
	settings.lodDistance = 40.0f;
	CHECK(grassLodForDistance(0.0f, settings) == 0u);
	CHECK(grassLodForDistance(39.9f, settings) == 0u);
	CHECK(grassLodForDistance(40.0f, settings) == 0u);
	CHECK(grassLodForDistance(40.1f, settings) == 1u);
	CHECK(grassLodForDistance(500.0f, settings) == 1u);
	GrassFieldSettings noLod = settings;
	noLod.lodDistance = 0.0f;
	CHECK(grassLodForDistance(1000.0f, noLod) == 0u);

	// The selector-facing chain: the threshold is the blade's projected size at lodDistance.
	const float fov = glm::radians(60.0f);
	const std::uint32_t height = 1080u;
	const LodChain chain = grassLodChain(settings, fov, height, 0.25f);
	REQUIRE(chain.levelCount() == 2u);
	const float threshold = chain.thresholds[0];
	const auto bladeError = [&](float distance) {
		return screenSpaceError(0.25f, distance, fov, height);
	};
	CHECK(bladeError(20.0f) > threshold);
	CHECK(bladeError(80.0f) < threshold);
	CHECK(chain.select(bladeError(20.0f)) == 0u);
	CHECK(chain.select(bladeError(80.0f)) == 1u);

	// Hysteresis: inside the 10% band the selector holds its current level, and only a clear
	// crossing switches - the LodSelector contract, reused rather than reimplemented.
	LodSelector selector(0.1f);
	CHECK(selector.select(chain, bladeError(20.0f)) == 0u);
	CHECK(selector.select(chain, threshold * 0.95f) == 0u);
	CHECK(selector.select(chain, threshold * 0.85f) == 1u);
	CHECK(selector.select(chain, threshold * 1.05f) == 1u);
	CHECK(selector.select(chain, threshold * 1.20f) == 0u);
}

TEST_CASE("Grass wind is root-pinned, bounded and smooth in time", "[grass][wind]")
{
	GrassFieldSettings settings;
	settings.windStrength = 0.6f;
	settings.windFrequency = 1.5f;
	const glm::fvec2 fieldUv(0.31f, 0.62f);
	// The root never moves: heightFraction 0 gives a zero offset at any time.
	for (int sample = 0; sample < 8; ++sample) {
		CHECK(grassWindOffset(fieldUv, 0.0f, 0.25f * float(sample), settings)
			  == glm::fvec2(0.0f));
	}
	// Amplitude and the bend weight: the offset is direction * strength * h^2, so the half-height
	// offset is a quarter of the tip offset and the tip never exceeds strength * sqrt(2).
	for (float time = 0.0f; time < 10.0f; time += 0.37f) {
		const glm::fvec2 tip = grassWindOffset(fieldUv, 1.0f, time, settings);
		CHECK(glm::length(tip) <= settings.windStrength * std::sqrt(2.0f) + 1e-5f);
		const glm::fvec2 half = grassWindOffset(fieldUv, 0.5f, time, settings);
		CHECK(glm::length(half) == Catch::Approx(glm::length(tip) * 0.25f).margin(1e-5f));
	}
	// Monotone in the height fraction at a fixed sample.
	const float time = 1.25f;
	float previous = 0.0f;
	for (float height = 0.1f; height <= 1.001f; height += 0.1f) {
		const float length = glm::length(grassWindOffset(fieldUv, height, time, settings));
		CHECK(length >= previous);
		previous = length;
	}
	// Smooth in time: deterministic, and a 1/240 s step moves the tip only a little.
	const glm::fvec2 tip = grassWindOffset(fieldUv, 1.0f, time, settings);
	CHECK(grassWindOffset(fieldUv, 1.0f, time, settings) == tip);
	const glm::fvec2 stepped = grassWindOffset(fieldUv, 1.0f, time + 1.0f / 240.0f, settings);
	CHECK(glm::length(stepped - tip) < 0.5f * settings.windStrength);
	// No strength, no motion.
	GrassFieldSettings still = settings;
	still.windStrength = 0.0f;
	CHECK(grassWindOffset(fieldUv, 1.0f, time, still) == glm::fvec2(0.0f));
}

TEST_CASE("Grass blade and quad meshes share the unit-height contract", "[grass][mesh]")
{
	const MeshData blade = grassBladeMesh(3u);
	const MeshData quad = grassQuadMesh();
	// 3 segments: 8 vertices, 18 indices; the quad: 4 vertices, 6 indices - the far LOD has fewer
	// triangles, which is the monotone LOD contract.
	CHECK(blade.vertexCount() == 8u);
	CHECK(blade.indexCount() == 18u);
	CHECK(quad.vertexCount() == 4u);
	CHECK(quad.indexCount() == 6u);
	CHECK(blade.indexCount() > quad.indexCount());
	CHECK(blade.submeshes().size() == 1u);
	CHECK(quad.submeshes().size() == 1u);
	for (const MeshData* mesh : { &blade, &quad }) {
		const std::uint32_t count = mesh->vertexCount();
		CHECK(vertexY(*mesh, 0u) == 0.0f);
		CHECK(vertexY(*mesh, 1u) == 0.0f);
		CHECK(vertexY(*mesh, count - 2u) == 1.0f);
		CHECK(vertexY(*mesh, count - 1u) == 1.0f);
		for (const std::uint32_t index : mesh->indices()) {
			CHECK(index < count);
		}
	}
}

TEST_CASE("GrassDraw records the chunk cull and one instanced draw per LOD", "[grass][pass]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(GrassScatterPass::create(factory, 0u));
	CHECK_THROWS(GrassDraw::create(factory, 0u, 1u));
	CHECK_THROWS(GrassDraw::create(factory, 1u, 0u));

	GrassFieldSettings settings;
	settings.dimension = 4;    // 16 instances
	settings.cellSize = 0.5f;  // extent 2
	settings.chunkSize = 2.0f; // one chunk
	GrassScatterPass scatter = GrassScatterPass::create(factory, 16u);
	REQUIRE(scatter.isValid());
	scatter.record(settings);
	CHECK(scatter.count() == 16u);
	CHECK(scatter.settings().dimension == 4u);
	const std::vector<Kld::GfxOp> scatterOps = writeOps(commands);
	CHECK(countOps(scatterOps, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(scatterOps, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(scatterOps, Kld::Opcode::BindStorageBuffer) == 1u);
	CHECK(countOps(scatterOps, Kld::Opcode::BindUniformBuffer) == 1u);
	CHECK(countOps(scatterOps, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(scatterOps, Kld::Opcode::BindSampler) == 1u);

	// A larger field grows the storage buffer; the draw binds the actual byte range afterwards.
	GrassFieldSettings larger = settings;
	larger.dimension = 8;
	scatter.record(larger);
	CHECK(scatter.count() == 64u);
	CHECK(scatter.capacity() == 64u);
	scatter.record(settings);
	CHECK(scatter.count() == 16u);

	std::vector<GrassInstance> instances =
		initialiseGrassField(settings, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	REQUIRE(chunks.size() == 1u);

	const MeshData bladeMesh = grassBladeMesh(3u);
	const MeshData quadMesh = grassQuadMesh();
	const UploadedMesh blade = uploadMesh(commands, bladeMesh);
	const UploadedMesh quad = uploadMesh(commands, quadMesh);
	const std::vector<MeshDrawRange> bladeRanges = drawRangesOf(bladeMesh);
	const std::vector<MeshDrawRange> quadRanges = drawRangesOf(quadMesh);
	REQUIRE(bladeRanges.size() == 1u);
	REQUIRE(quadRanges.size() == 1u);

	RenderTargetDescription targetDescription;
	targetDescription.width = 64;
	targetDescription.height = 32;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);

	GrassDraw draw = GrassDraw::create(factory, 64u, 4u);
	REQUIRE(draw.isValid());
	const FrameUniforms frame;
	const Camera camera = testCamera();

	const std::size_t before = writeOps(commands).size();
	draw.record(target, frame, Lotte::Material::SurfaceConstants {}, camera, scatter, chunks,
		blade.view(bladeMesh), bladeRanges.front(), quad.view(quadMesh), quadRanges.front(),
		GrassDrawOptions {});
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);

	// The chunk cull, the vote and the compaction scan, then one pass per LOD, each with one
	// indexed-indirect draw over its compact instance list and Cull Off.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 2u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 6u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 20u); // 4 cull + 4 vote + 6 compact + 3 per draw
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 2u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 0u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == 0u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedIndirect) == 2u);
	std::vector<Kld::HandleId> indirectBuffers;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::SetRasterizerState) {
			CHECK(op.opt.opSetRasterizerState.cullMode == Kld::CullMode::NoCulling);
		}
		if (op.opcode == Kld::Opcode::DrawIndexedIndirect) {
			CHECK(op.opt.opDrawIndexedIndirect.drawCount == 1u);
			CHECK(op.opt.opDrawIndexedIndirect.stride == 20u);
			CHECK(op.opt.opDrawIndexedIndirect.offset == 0u);
			indirectBuffers.push_back(op.opt.opDrawIndexedIndirect.buffer);
		}
	}
	REQUIRE(indirectBuffers.size() == 2u);
	CHECK(indirectBuffers[0] != indirectBuffers[1]);
	// The two 20-byte argument uploads carry the mesh's range with a zero instance count; the
	// compaction shader's InterlockedAdd fills the count on the GPU.
	std::vector<std::array<std::uint32_t, 5>> args;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::UpdateBufferObject
				&& op.opt.opUpdateBufferObject.size == 20u) {
			const auto* words = static_cast<const std::uint32_t*>(op.opt.opUpdateBufferObject.data);
			REQUIRE(words != nullptr);
			args.push_back(std::array<std::uint32_t, 5> { words[0], words[1], words[2], words[3],
				words[4] });
		}
	}
	REQUIRE(args.size() == 2u);
	CHECK(args[0][0] == bladeRanges.front().indexCount);
	CHECK(args[0][1] == 0u);
	CHECK(args[1][0] == quadRanges.front().indexCount);
	CHECK(args[1][1] == 0u);

	// A near-only mesh records one pass and one draw.
	const std::size_t nearBefore = writeOps(commands).size();
	draw.record(target, frame, Lotte::Material::SurfaceConstants {}, camera, scatter, chunks,
		blade.view(bladeMesh), bladeRanges.front(), MeshView {}, MeshDrawRange {},
		GrassDrawOptions {});
	const std::vector<Kld::GfxOp> nearOps = opsSince(commands, nearBefore);
	CHECK(countOps(nearOps, Kld::Opcode::DrawIndexedIndirect) == 1u);
	CHECK(countOps(nearOps, Kld::Opcode::BeginRenderPass) == 1u);
}

TEST_CASE("Grass draw rejects invalid inputs and skips empty ranges", "[grass][pass]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	GrassFieldSettings settings;
	settings.dimension = 4;
	settings.cellSize = 0.5f;
	settings.chunkSize = 2.0f;
	GrassScatterPass scatter = GrassScatterPass::create(factory, 16u);
	scatter.record(settings);
	std::vector<GrassInstance> instances =
		initialiseGrassField(settings, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	const MeshData bladeMesh = grassBladeMesh(3u);
	const UploadedMesh blade = uploadMesh(commands, bladeMesh);
	const std::vector<MeshDrawRange> bladeRanges = drawRangesOf(bladeMesh);
	RenderTargetDescription targetDescription;
	targetDescription.width = 32;
	targetDescription.height = 16;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	const FrameUniforms frame;
	const Camera camera = testCamera();
	GrassDraw draw = GrassDraw::create(factory, 64u, 1u);

	GrassDraw invalid;
	CHECK_FALSE(invalid.isValid());
	CHECK_THROWS(invalid.record(target, frame, Lotte::Material::SurfaceConstants {}, camera, scatter,
		chunks, blade.view(bladeMesh), bladeRanges.front(), MeshView {}, MeshDrawRange {},
		GrassDrawOptions {}));
	GrassScatterPass emptyScatter;
	CHECK_THROWS(draw.record(target, frame, Lotte::Material::SurfaceConstants {}, camera,
		emptyScatter, chunks, blade.view(bladeMesh), bladeRanges.front(), MeshView {},
		MeshDrawRange {}, GrassDrawOptions {}));
	RenderTarget invalidTarget;
	CHECK_THROWS(draw.record(invalidTarget, frame, Lotte::Material::SurfaceConstants {}, camera,
		scatter, chunks, blade.view(bladeMesh), bladeRanges.front(), MeshView {}, MeshDrawRange {},
		GrassDrawOptions {}));

	// A two-by-two chunk field does not fit a cull pass sized for one chunk.
	GrassFieldSettings dense = settings;
	dense.chunkSize = 1.0f; // extent 2 -> two chunks per side
	scatter.record(dense);
	std::vector<GrassInstance> denseInstances =
		initialiseGrassField(dense, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> denseChunks = buildGrassChunks(denseInstances, dense);
	REQUIRE(denseChunks.size() == 4u);
	CHECK_THROWS(draw.record(target, frame, Lotte::Material::SurfaceConstants {}, camera, scatter,
		denseChunks, blade.view(bladeMesh), bladeRanges.front(), MeshView {}, MeshDrawRange {},
		GrassDrawOptions {}));

	// No mesh at all: nothing is recorded, not even the cull dispatch.
	scatter.record(settings);
	const std::size_t before = writeOps(commands).size();
	draw.record(target, frame, Lotte::Material::SurfaceConstants {}, camera, scatter, chunks,
		MeshView {}, MeshDrawRange {}, MeshView {}, MeshDrawRange {}, GrassDrawOptions {});
	CHECK(opsSince(commands, before).empty());
}

TEST_CASE("Grass compaction splits visible chunks into near and far index lists", "[grass][compact]")
{
	GrassFieldSettings settings;
	settings.dimension = 8;     // 64 instances
	settings.cellSize = 0.5f;   // extent 4
	settings.chunkSize = 2.0f;  // 2 x 2 chunks
	settings.lodDistance = 0.6f;
	settings.cullMargin = 0.0f;
	settings.cullDistance = 0.0f;
	std::vector<GrassInstance> instances =
		initialiseGrassField(settings, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	REQUIRE(chunks.size() == 4u);
	CHECK(instances.size() == 64u);

	// All chunks visible: every instance lands in exactly one list, split at the LOD distance.
	std::vector<std::uint32_t> visible(4u);
	for (std::uint32_t id = 0; id < 4u; ++id) {
		visible[id] = id;
	}
	const glm::vec3 camera(0.0f, 0.0f, 0.0f);
	const GrassInstanceLists all = compactGrassInstances(instances, visible, settings, camera);
	CHECK(all.near.size() + all.far.size() == instances.size());
	for (std::uint32_t index = 0; index < instances.size(); ++index) {
		const float distance = glm::length(glm::vec3(instances[index].position) - camera);
		const bool far = grassLodForDistance(distance, settings) == 1u;
		const auto& list = far ? all.far : all.near;
		CHECK(std::find(list.begin(), list.end(), index) != list.end());
	}

	// Hiding a chunk drops its instances from both lists.
	std::vector<std::uint32_t> hidden = visible;
	hidden[0] = 0xFFFFFFFFu;
	const GrassInstanceLists masked = compactGrassInstances(instances, hidden, settings, camera);
	const std::size_t chunk0Count = chunks[0].count;
	CHECK(chunk0Count > 0u);
	CHECK(masked.near.size() + masked.far.size() == instances.size() - chunk0Count);

	// A missing LOD mesh drops its half.
	const GrassInstanceLists nearOnly =
		compactGrassInstances(instances, visible, settings, camera, true, false);
	CHECK(nearOnly.far.empty());
	CHECK(nearOnly.near.size() == all.near.size());
	const GrassInstanceLists farOnly =
		compactGrassInstances(instances, visible, settings, camera, false, true);
	CHECK(farOnly.near.empty());
	CHECK(farOnly.far.size() == all.far.size());

	// A non-positive lod distance keeps everything in the near list.
	GrassFieldSettings noFar = settings;
	noFar.lodDistance = 0.0f;
	const GrassInstanceLists single = compactGrassInstances(instances, visible, noFar, camera);
	CHECK(single.near.size() == instances.size());
	CHECK(single.far.empty());

	// A short visibility span hides the chunks it does not cover.
	const GrassInstanceLists truncated =
		compactGrassInstances(instances, std::span<const std::uint32_t>(visible).first(1), settings,
			camera);
	CHECK(truncated.near.size() + truncated.far.size() == chunks[0].count);
}

TEST_CASE("GrassDraw records a depth-only shadow draw over the visible chunks", "[grass][shadow]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	GrassFieldSettings settings;
	settings.dimension = 4;
	settings.cellSize = 0.5f;
	settings.chunkSize = 2.0f;
	GrassScatterPass scatter = GrassScatterPass::create(factory, 16u);
	scatter.record(settings);
	std::vector<GrassInstance> instances =
		initialiseGrassField(settings, [](float, float) { return 0.0f; });
	const std::vector<GrassChunk> chunks = buildGrassChunks(instances, settings);
	const MeshData bladeMesh = grassBladeMesh(3u);
	const UploadedMesh blade = uploadMesh(commands, bladeMesh);
	const std::vector<MeshDrawRange> bladeRanges = drawRangesOf(bladeMesh);
	RenderTargetDescription targetDescription;
	targetDescription.width = 64;
	targetDescription.height = 64;
	const RenderTarget shadowTarget = RenderTarget::create(factory, targetDescription);
	GrassDraw draw = GrassDraw::create(factory, 64u, 4u);
	const FrameUniforms frame;

	GrassDraw invalid;
	CHECK_THROWS(invalid.recordShadow(shadowTarget, glm::mat4(1.0f), glm::vec3(0.0f), frame,
		Lotte::Material::SurfaceConstants {}, scatter, chunks, blade.view(bladeMesh),
		bladeRanges.front()));
	RenderTarget invalidTarget;
	CHECK_THROWS(draw.recordShadow(invalidTarget, glm::mat4(1.0f), glm::vec3(0.0f), frame,
		Lotte::Material::SurfaceConstants {}, scatter, chunks, blade.view(bladeMesh),
		bladeRanges.front()));
	// An empty mesh range records nothing.
	const std::size_t emptyBefore = writeOps(commands).size();
	draw.recordShadow(shadowTarget, glm::mat4(1.0f), glm::vec3(0.0f), frame,
		Lotte::Material::SurfaceConstants {}, scatter, chunks, MeshView {}, MeshDrawRange {});
	CHECK(writeOps(commands).size() == emptyBefore);

	const std::size_t before = writeOps(commands).size();
	draw.recordShadow(shadowTarget, glm::mat4(1.0f), glm::vec3(2.0f, 8.0f, 2.0f), frame,
		Lotte::Material::SurfaceConstants {}, scatter, chunks, blade.view(bladeMesh),
		bladeRanges.front(), GrassDrawOptions {});
	const std::vector<Kld::GfxOp> ops = opsSince(commands, before);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 4u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 16u); // 4 cull + 4 vote + 6 compact + 2 draw
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedIndirect) == 1u);
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::SetRasterizerState)
			CHECK(op.opt.opSetRasterizerState.cullMode == Kld::CullMode::NoCulling);
	}
}
