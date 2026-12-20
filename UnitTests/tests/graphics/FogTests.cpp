/**
 * @file FogTests.cpp
 * @brief Homogeneous volumetric-fog arithmetic, the CPU froxel seam and the fog pass recorder.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteFroxelFog.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <vector>

using namespace Lotte::Gfx;

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("Fog phase, extinction and homogeneous integration are bounded", "[fog][gfx]")
{
	// Isotropic phase integrates to 1/(4*pi); forward scattering peaks in front.
	CHECK(henyeyGreenstein(0.0f, 0.0f) == Catch::Approx(1.0f / (4.0f * 3.14159265f)).margin(1e-5f));
	CHECK(henyeyGreenstein(1.0f, 0.6f) > henyeyGreenstein(-1.0f, 0.6f));
	CHECK(henyeyGreenstein(0.5f, 0.99f) > 0.0f);

	// Beer-Lambert: zero distance is transparent, longer paths and denser media transmit less.
	CHECK(fogTransmittance(0.1f, 0.0f) == Catch::Approx(1.0f));
	CHECK(fogTransmittance(0.1f, 10.0f) == Catch::Approx(std::exp(-1.0f)).margin(1e-5f));
	CHECK(fogTransmittance(0.2f, 5.0f) < fogTransmittance(0.1f, 5.0f));

	FogSettings settings;
	settings.density = 0.1f;
	settings.anisotropy = 0.0f;
	settings.scattering = glm::fvec3(1.0f);
	settings.lightDirection = glm::fvec3(0.0f, 0.0f, -1.0f);
	settings.lightColour = glm::fvec3(1.0f);
	const glm::fvec3 fogged = integrateFogSegment(glm::fvec3(0.25f), glm::fvec3(0.0f, 0.0f, -1.0f),
		10.0f, settings);
	CHECK(fogged.x == Catch::Approx(0.25f * std::exp(-1.0f)
		+ (1.0f - std::exp(-1.0f)) / (4.0f * 3.14159265f)).margin(1e-4f));
	// Zero distance leaves the scene exactly untouched.
	CHECK(integrateFogSegment(glm::fvec3(0.25f), glm::fvec3(0.0f, 0.0f, -1.0f), 0.0f, settings).x
		== Catch::Approx(0.25f));
}

TEST_CASE("The CPU froxel volume stores depth-varying transmittance", "[fog][gfx]")
{
	FogSettings settings;
	settings.density = 0.1f;
	settings.maxDistance = 10.0f;
	settings.scattering = glm::fvec3(1.0f);
	settings.lightColour = glm::fvec3(1.0f);
	const FroxelVolume volume = buildFroxelVolume(2, 2, 4, settings);
	REQUIRE(volume.width == 2);
	REQUIRE(volume.depth == 4);
	// Near slice transmits more than the far slice; edges clamp instead of wrapping.
	CHECK(volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 0.0f))
		> volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 1.0f)));
	CHECK(volume.sampleTransmittance(glm::fvec3(-1.0f, -1.0f, 0.0f))
		== Catch::Approx(volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 0.0f))));
	CHECK(volume.sampleInscatter(glm::fvec3(0.5f, 0.5f, 0.5f)).x > 0.0f);
	// An empty volume is the identity.
	FroxelVolume empty;
	CHECK(empty.sampleTransmittance(glm::fvec3(0.5f)) == Catch::Approx(1.0f));
	CHECK(empty.sampleInscatter(glm::fvec3(0.5f)) == glm::fvec3(0.0f));
}

TEST_CASE("The HDR chain orders fog before TAA and bloom", "[fog][postchain][lotte]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	HdrChainDescription description;
	description.width = 32;
	description.height = 16;
	description.bloom.mipCount = 3;
	description.antialias = AntialiasMode::None;
	description.fog.enabled = true;
	description.taa.enabled = true;
	HdrChain chain = HdrChain::create(factory, description);
	REQUIRE(chain.isValid());
	LinearFrameGraph graph;
	chain.buildPlan(graph);
	REQUIRE(graph.passes().size() == 5);
	CHECK(graph.passes()[0].name == "scene");
	CHECK(graph.passes()[1].name == "fog");
	CHECK(graph.passes()[2].name == "taa");
	CHECK(graph.passes()[3].name == "bloom");
	CHECK(graph.passes()[4].name == "tonemap");
}

TEST_CASE("The fog pass records one fullscreen composite", "[fog][gfx][lotte]")
{
	FroxelFogPass empty;
	CHECK_FALSE(empty.isValid());
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	FroxelFogPass pass = FroxelFogPass::create(factory);
	REQUIRE(pass.isValid());
	const std::size_t before = writeOps(commands).size();
	pass.record(1, 2, glm::inverse(glm::mat4(1.0f)), glm::vec3(0.0f), FogSettings {}, 32, 16, 3);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DispatchCompute;
	}) == 1);
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindStorageImage;
	}) == 1);
	CHECK(std::count_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BindTexture;
	}) == 2);
	CHECK_THROWS(empty.record(1, 2, glm::mat4(1.0f), glm::vec3(0.0f), FogSettings {}, 32, 16, 3));
}
