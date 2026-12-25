/**
 * @file RendererWorldTests.cpp
 * @brief Renderer world tests: GPU culling, large worlds, atmosphere, FFT ocean, probe updates,
 *        decals, detail texturing and Bézier tessellation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteBezier.hpp>
#include <Lotte/GFX/LteDecals.hpp>
#include <Lotte/GFX/LteGpuCulling.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LteProbeUpdate.hpp>
#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/Material/LteAtmosphere.hpp>
#include <Lotte/Material/LteDetail.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <Lotte/Material/LteTransparency.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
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

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

Elv::Util::Frustum cameraFrustum()
{
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	return Elv::Util::Frustum::fromViewProjection(projection * view,
		Elv::Util::ClipDepthRange::ZeroToOne);
}

CullInstance boxInstance(glm::vec3 centre, float halfExtent = 0.5f)
{
	CullInstance instance;
	instance.minimum = glm::fvec4(centre - glm::vec3(halfExtent), 0.0f);
	instance.maximum = glm::fvec4(centre + glm::vec3(halfExtent), 0.0f);
	instance.draw = glm::uvec4(36u, 1u, 0u, 0u);
	return instance;
}

} // namespace

TEST_CASE("GPU culling produces compact visible instances and indirect commands",
		  "[culling][gpu]")
{
	const Elv::Util::Frustum frustum = cameraFrustum();
	const std::vector<CullInstance> instances {
		boxInstance(glm::vec3(0.0f)), boxInstance(glm::vec3(0.0f, 0.0f, 40.0f)),
		boxInstance(glm::vec3(2.0f, 0.0f, -2.0f)), boxInstance(glm::vec3(200.0f))
	};
	const GpuCullResult result = cullInstances(frustum, instances);
	REQUIRE(result.visible.size() == 2u);
	CHECK(result.visible[0] == 0u);
	CHECK(result.visible[1] == 2u);
	REQUIRE(result.commands.size() == 2u);
	CHECK(result.commands[0].indexCount == 36u);
	CHECK(result.commands[0].instanceCount == 1u);

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(GpuCullPass::create(factory, 0));
	GpuCullPass pass = GpuCullPass::create(factory, 8);
	REQUIRE(pass.isValid());
	pass.record(commands, glm::mat4(1.0f), instances);
	const std::vector<Kld::GfxOp> computeOps = writeOps(commands);
	CHECK(countOps(computeOps, Kld::Opcode::DispatchCompute) == 1u);
	pass.recordDraw(commands);
	const std::vector<Kld::GfxOp> drawOps = writeOps(commands);
	CHECK(countOps(drawOps, Kld::Opcode::DrawIndexedIndirect) == 1u);
}

TEST_CASE("GPU cull options add the padded vote and the distance limit", "[culling][gpu]")
{
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f),
										 glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 projection =
		glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 viewProjection = projection * view;
	const glm::vec3 camera(0.0f, 0.0f, 5.0f);
	const float halfWidth = 5.0f * std::tan(glm::radians(30.0f));
	const std::vector<CullInstance> instances {
		boxInstance(glm::vec3(0.0f)),                                      // inside
		boxInstance(glm::vec3(halfWidth + 0.1f, 0.0f, 0.0f), 0.05f),      // just outside NDC
		boxInstance(glm::vec3(0.0f, 0.0f, -30.0f), 1.0f)                  // far but in front
	};

	// Exact clip volume: the near and far boxes survive, the edge box does not.
	GpuCullResult exact = cullInstances(viewProjection, camera, instances, CullOptions {});
	REQUIRE(exact.visible.size() == 2u);
	CHECK(exact.visible[0] == 0u);
	CHECK(exact.visible[1] == 2u);

	// The 0.2 NDC margin keeps the box just outside the right edge.
	CullOptions padded;
	padded.ndcMargin = 0.2f;
	padded.cameraPosition = glm::fvec3(camera);
	const GpuCullResult withMargin = cullInstances(viewProjection, camera, instances, padded);
	REQUIRE(withMargin.visible.size() == 3u);
	CHECK(withMargin.visible[1] == 1u);
	CHECK(withMargin.commands.size() == 3u);

	// A distance limit measured from the camera: 20 units drops the box at z = -30 (35 away) and
	// keeps the two near the camera; 40 units keeps it.
	CullOptions near;
	near.cameraPosition = glm::fvec3(camera);
	near.cullDistance = 20.0f;
	const GpuCullResult bounded = cullInstances(viewProjection, camera, instances, near);
	REQUIRE(bounded.visible.size() == 1u);
	CHECK(bounded.visible[0] == 0u);
	near.cullDistance = 40.0f;
	CHECK(cullInstances(viewProjection, camera, instances, near).visible.size() == 2u);

	// The padded vote and the world-space plane reference agree for in-front boxes.
	const Elv::Util::Frustum frustum = cameraFrustum();
	const std::vector<std::uint32_t> planeVisible = cullInstances(frustum, instances).visible;
	REQUIRE(planeVisible.size() == 2u);
	CHECK(planeVisible == exact.visible);

	// The GPU pass takes the same options and still records one dispatch and one indirect draw.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	GpuCullPass pass = GpuCullPass::create(factory, 4);
	pass.record(commands, viewProjection, instances, padded);
	CHECK(countOps(writeOps(commands), Kld::Opcode::DispatchCompute) == 1u);
	pass.recordDraw(commands);
	CHECK(countOps(writeOps(commands), Kld::Opcode::DrawIndexedIndirect) == 1u);
}

TEST_CASE("Floating origin round-trips and FrameUniforms carries the origin", "[world][large]")
{
	const FloatingOrigin origin = floatingOrigin(glm::vec3(5000.0f, 100.0f, -3.0f), 4096.0f);
	const glm::vec3 world(5001.0f, 102.0f, -1.0f);
	CHECK(origin.toWorld(origin.toLocal(world)) == world);
	CHECK(origin.toLocal(world).x < 4096.0f);
	FrameUniforms frame;
	frame.worldOrigin = glm::fvec4(origin.origin, 0.0f);
	CHECK(glm::vec3(frame.worldOrigin) == origin.origin);
}

TEST_CASE("Atmosphere LUT is deterministic and responds to sun/view angles", "[atmosphere]")
{
	Lotte::Material::AtmosphereSettings settings;
	const Lotte::Material::AtmosphereLut lut =
		Lotte::Material::generateAtmosphereLut(settings, 8, 4, 0.0f);
	REQUIRE(lut.width == 8u);
	REQUIRE(lut.height == 4u);
	REQUIRE(lut.texels.size() == 32u);
	const Lotte::Material::AtmosphereLut again =
		Lotte::Material::generateAtmosphereLut(settings, 8, 4, 0.0f);
	CHECK(lut.texels[0] == again.texels[0]);
	const glm::vec3 day = Lotte::Material::atmosphereScattering(settings,
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f);
	const glm::vec3 night = Lotte::Material::atmosphereScattering(settings,
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 0.0f);
	CHECK(day.x > 0.0f);
	CHECK(night.x < day.x);
	CHECK(lut.sample(0.0f, 0.0f).x > 0.0f);
	// Multiple scattering adds a positive, finite contribution and responds to the ground
	// albedo boundary term; the single-scattering-only setting stays below it.
	Lotte::Material::AtmosphereSettings single = settings;
	single.multiScatteringOrder = 0;
	Lotte::Material::AtmosphereSettings multi = settings;
	multi.multiScatteringOrder = 3;
	const glm::vec3 singleDay = Lotte::Material::atmosphereScattering(single,
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f);
	const glm::vec3 multiDay = Lotte::Material::atmosphereScattering(multi,
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f);
	CHECK(std::isfinite(multiDay.x));
	CHECK(multiDay.x > singleDay.x);
	Lotte::Material::AtmosphereSettings highAlbedo = multi;
	highAlbedo.groundAlbedo = 0.8f;
	const glm::vec3 horizonView(0.8f, 0.6f, 0.0f);
	const glm::vec3 lowGround = Lotte::Material::atmosphereScattering(multi, horizonView,
		glm::vec3(0.0f, 1.0f, 0.0f), 0.0f);
	const glm::vec3 highGround = Lotte::Material::atmosphereScattering(highAlbedo, horizonView,
		glm::vec3(0.0f, 1.0f, 0.0f), 0.0f);
	CHECK(highGround.x >= lowGround.x);
	// The LUT is sampled through the skybox path with two textures bound.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	SkyboxPass skybox = SkyboxPass::create(factory);
	skybox.prepare(glm::mat4(1.0f), 1.0f);
	skybox.prepareAtmosphere(glm::vec3(0.0f, 1.0f, 0.0f), true);
	skybox.prepareSkyView(true);
	CHECK(skybox.isValid());

	const Lotte::Material::AtmosphereSkyViewLut skyView =
		Lotte::Material::generateAtmosphereSkyViewLut(settings, 8, 4, 8, 0.0f);
	REQUIRE(skyView.width == 8u);
	REQUIRE(skyView.height == 4u);
	REQUIRE(skyView.depth == 8u);
	CHECK(skyView.texels.size() == 8u * 4u * 8u);
	const Lotte::Material::AtmosphereSkyViewLut skyViewAgain =
		Lotte::Material::generateAtmosphereSkyViewLut(settings, 8, 4, 8, 0.0f);
	CHECK(skyView.texels == skyViewAgain.texels);
	CHECK(skyView.sample(0.0f, 0.0f, 0.0f).x > 0.0f);
	CHECK(skyView.sample(0.5f, 0.5f, 0.5f) != skyView.sample(0.5f, 0.5f, 0.0f));
}

TEST_CASE("FFT ocean spectrum, inverse DFT and forward DFT agree on a conjugate pair",
		  "[ocean]")
{
	OceanSettings settings;
	settings.size = 8;
	settings.time = 1.25f;
	const OceanSpectrum spectrum = buildOceanSpectrum(settings);
	REQUIRE(spectrum.size == 8u);
	REQUIRE(spectrum.coefficients.size() == 64u);
	const std::vector<float> heights = inverseDftHeights(spectrum);
	REQUIRE(heights.size() == 64u);
	CHECK(std::any_of(heights.begin(), heights.end(), [](float value) {
		return std::abs(value) > 1e-6f;
	}));

	// A constant height has only the zero-frequency DFT coefficient.
	const std::vector<float> constant(16, 0.75f);
	CHECK(forwardDft(constant, 4, 0, 0).x == Catch::Approx(0.75f));
	CHECK(forwardDft(constant, 4, 1, 0).x == Catch::Approx(0.0f).margin(1e-5f));
	// A symmetric pair reconstitutes its real coefficient.
	OceanSpectrum pair;
	pair.size = 4;
	pair.coefficients.assign(16, glm::fvec2(0.0f));
	pair.coefficients[1] = glm::fvec2(0.5f, 0.25f);
	pair.coefficients[3] = glm::fvec2(0.5f, -0.25f);
	const std::vector<float> pairHeights = inverseDftHeights(pair);
	CHECK(forwardDft(pairHeights, 4, 1, 0).x == Catch::Approx(0.5f).margin(1e-4f));
	CHECK(forwardDft(pairHeights, 4, 1, 0).y == Catch::Approx(0.25f).margin(1e-4f));

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(OceanComputePass::create(factory, 0));
	OceanComputePass pass = OceanComputePass::create(factory, 8);
	REQUIRE(pass.isValid());
	pass.record(commands, spectrum);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK_THROWS(pass.record(commands, OceanSpectrum {}));
}

TEST_CASE("Probe updates fill every probe and record a compute dispatch", "[gi][probes]")
{
	Lotte::Material::IrradianceProbeGrid grid(glm::vec3(0.0f), glm::vec3(2.0f),
		glm::uvec3(2u), glm::vec3(0.0f));
	ProbeUpdateSettings settings;
	settings.ambient = glm::vec3(0.1f);
	settings.lightPosition = glm::vec3(0.0f);
	settings.lightColour = glm::vec3(1.0f);
	settings.lightRange = 2.0f;
	CHECK(updateProbeGrid(grid, settings) == 8u);
	const float nearValue = grid.probe(glm::uvec3(0u)).x;
	const float farValue = grid.probe(glm::uvec3(1u)).x;
	CHECK(nearValue > farValue);
	CHECK(farValue >= 0.1f);

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	ProbeUpdatePass pass = ProbeUpdatePass::create(factory, grid);
	REQUIRE(pass.isValid());
	pass.record(commands, settings);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	Lotte::Material::IrradianceProbeGrid empty;
	CHECK_THROWS(ProbeUpdatePass::create(factory, empty));
}

TEST_CASE("Probe updates support multiple lights, diffuse bounces and a GPU budget",
		"[gi][probes]")
{
	Lotte::Material::IrradianceProbeGrid grid(glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f),
		glm::uvec3(5u, 1u, 1u), glm::vec3(0.0f));
	ProbeUpdateSettings settings;
	settings.ambient = glm::vec3(0.0f);
	Lotte::Material::PunctualLight red;
	red.position = glm::vec3(0.0f, 0.5f, 0.0f);
	red.colour = glm::vec3(1.0f, 0.0f, 0.0f);
	red.range = 10.0f;
	Lotte::Material::PunctualLight blue;
	blue.position = glm::vec3(4.0f, 0.5f, 0.0f);
	blue.colour = glm::vec3(0.0f, 0.0f, 1.0f);
	blue.range = 10.0f;
	settings.lights = { red, blue };
	CHECK(updateProbeGrid(grid, settings) == 5u);
	CHECK(grid.probe(glm::uvec3(0u, 0u, 0u)).r
		> grid.probe(glm::uvec3(0u, 0u, 0u)).b);
	CHECK(grid.probe(glm::uvec3(4u, 0u, 0u)).b
		> grid.probe(glm::uvec3(4u, 0u, 0u)).r);

	// L2 spherical-harmonic probes (§5.5): the fill projects each light into the band, so the
	// probe under the red light is redder facing it than facing away - a single vector per probe
	// could not say that.
	const glm::vec3 redProbe(0.0f, 0.0f, 0.0f);
	const glm::vec3 towardsRed = glm::normalize(glm::vec3(0.0f, 0.5f, 0.0f) - redProbe);
	CHECK(grid.irradiance(redProbe, towardsRed).r
		> grid.irradiance(redProbe, -towardsRed).r);
	CHECK(grid.irradiance(redProbe, towardsRed).r > grid.irradiance(redProbe, towardsRed).b);

	settings.lights.clear();
	settings.lightPosition = glm::vec3(0.0f);
	settings.lightColour = glm::vec3(1.0f);
	settings.lightRange = 4.0f;
	settings.bounces = 1u;
	settings.bounceAlbedo = glm::vec3(0.5f);
	CHECK(updateProbeGrid(grid, settings) == 5u);
	const glm::vec3 indirectEnd = grid.probe(glm::uvec3(4u, 0u, 0u));
	CHECK(indirectEnd.x > 0.0f);
	// The bounce term propagates a direct value outwards to a probe that is beyond the range.
	settings.bounces = 0u;
	updateProbeGrid(grid, settings);
	CHECK(grid.probe(glm::uvec3(4u, 0u, 0u)).x == Catch::Approx(0.0f));

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	ProbeUpdatePass pass = ProbeUpdatePass::create(factory, grid);
	REQUIRE(pass.isValid());
	ProbeBudget budget;
	budget.maxProbes = 4u;
	CHECK_THROWS(ProbeUpdatePass::create(factory, grid, budget));
	budget.maxProbes = 8u;
	budget.maxBounces = 2u;
	ProbeUpdatePass limited = ProbeUpdatePass::create(factory, grid, budget);
	REQUIRE(limited.isValid());
	settings.bounces = 5u;
	Lotte::CommandBuffer recordCommands;
	limited.record(recordCommands, settings);
	CHECK(limited.lastBounces() == 2u);
	const std::vector<Kld::GfxOp> ops = writeOps(recordCommands);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 12u);
}

TEST_CASE("Decals project into a bounded box and record their resolve", "[decals]")
{
	const DecalProjection projection = projectDecal(glm::vec3(0.0f, 0.0f, -2.0f),
		glm::vec3(0.0f, 0.0f, 1.0f), glm::vec2(1.0f), 0.5f);
	REQUIRE(projection.valid);
	const glm::vec3 centre = decalLocal(projection, glm::vec3(0.0f, 0.0f, -2.0f));
	CHECK(glm::length(centre) < 1e-5f);
	const glm::vec3 offset = decalLocal(projection, glm::vec3(0.5f, 0.0f, -2.0f));
	CHECK(std::abs(offset.x) == Catch::Approx(0.5f).margin(1e-4f));
	const glm::vec3 outside = decalLocal(projection, glm::vec3(4.0f, 0.0f, -2.0f));
	CHECK(std::abs(outside.x) > 1.0f);
	CHECK_FALSE(projectDecal(glm::vec3(0.0f), glm::vec3(0.0f), glm::vec2(1.0f)).valid);

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(DecalPass::create(factory, 0, 16));
	DecalPass pass = DecalPass::create(factory, 16, 16);
	REQUIRE(pass.isValid());
	pass.record(10, 11, 12, glm::mat4(1.0f), projection);
	std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 3u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 1u);

	DecalMaterialBinding material;
	material.material = "stone";
	material.texture = 13u;
	material.sampler.filtering = Kld::SamplerFiltering::NEAREST;
	pass.record(10, 11, material, glm::mat4(1.0f), projection, 0.5f, 0.2f);
	ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 6u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 4u);
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 2u);
}

TEST_CASE("Detail blending preserves white and the Bézier seam records patches",
		  "[detail][tessellation]")
{
	const glm::vec3 base(0.5f, 0.25f, 0.125f);
	Lotte::Material::DetailSettings detail;
	detail.strength = 0.5f;
	CHECK(Lotte::Material::blendDetail(base, glm::vec3(1.0f), detail) == base);
	CHECK(Lotte::Material::blendDetail(base, glm::vec3(0.0f), detail).x
		== Catch::Approx(0.25f));
	detail.strength = 0.0f;
	CHECK(Lotte::Material::blendDetail(base, glm::vec3(0.0f), detail) == base);

	BezierPatch patch;
	for (std::uint32_t row = 0; row < 4; ++row)
		for (std::uint32_t column = 0; column < 4; ++column)
			patch.controlPoints[row * 4 + column] =
				glm::vec3(float(column) / 3.0f, 0.0f, float(row) / 3.0f);
	const glm::vec3 centre = evaluateBezierPatch(patch, 0.5f, 0.5f);
	CHECK(centre.x == Catch::Approx(0.5f).margin(1e-4f));
	CHECK(centre.z == Catch::Approx(0.5f).margin(1e-4f));
	const glm::vec3 normal = bezierNormal(patch, 0.5f, 0.5f);
	CHECK(std::abs(normal.y) > 0.9f);

	Lotte::CommandBuffer commands;
	recordBezierDraw(commands, 77, 88, 2, 0, 0, 4, 16);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawPatches) == 1u);
	const auto found = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DrawPatches;
	});
	REQUIRE(found != ops.end());
	CHECK(found->opt.opDrawPatches.patchCount == 4u);
	CHECK(found->opt.opDrawPatches.controlPoints == 16u);
}

