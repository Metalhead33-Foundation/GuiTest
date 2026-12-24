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
#include <cmath>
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

TEST_CASE("The CPU froxel volume stores per-cell transmittance and integrates", "[fog][gfx]")
{
	FogSettings settings;
	settings.density = 0.1f;
	settings.maxDistance = 10.0f;
	settings.anisotropy = 0.0f;
	settings.scattering = glm::fvec3(1.0f);
	settings.lightDirection = glm::fvec3(0.0f, 0.0f, -1.0f);
	settings.lightColour = glm::fvec3(1.0f);
	const FroxelVolume volume = buildFroxelVolume(2, 2, 4, settings);
	REQUIRE(volume.width == 2);
	REQUIRE(volume.depth == 4);
	const float cellTransmittance = std::exp(-0.1f * 10.0f / 4.0f);
	// Every cell stores its own segment: homogeneous fog has the same transmittance everywhere.
	CHECK(volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 0.0f))
		== Catch::Approx(cellTransmittance).margin(1e-5f));
	CHECK(volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 1.0f))
		== Catch::Approx(cellTransmittance).margin(1e-5f));
	CHECK(volume.sampleTransmittance(glm::fvec3(-1.0f, -1.0f, 0.0f))
		== Catch::Approx(volume.sampleTransmittance(glm::fvec3(0.0f, 0.0f, 0.0f))));
	CHECK(volume.sampleInscatter(glm::fvec3(0.5f, 0.5f, 0.5f)).x
		== Catch::Approx(1.0f - cellTransmittance).margin(1e-4f));
	// The CPU integrator matches the homogeneous analytic segment reference.
	const glm::fvec3 scene(0.25f);
	const glm::fvec3 viewDirection(0.0f, 0.0f, -1.0f);
	const glm::fvec2 uv(0.5f, 0.5f);
	for (const float distance : { 0.0f, 4.0f, 10.0f }) {
		const glm::fvec3 froxel = integrateFroxelVolume(scene, viewDirection, distance, uv,
			volume, settings);
		const glm::fvec3 analytic = integrateFogSegment(scene, viewDirection, distance,
			settings);
		CHECK(glm::length(froxel - analytic) < 2e-4f);
	}
	// An empty volume is the identity.
	FroxelVolume empty;
	CHECK(empty.sampleTransmittance(glm::fvec3(0.5f)) == Catch::Approx(1.0f));
	CHECK(empty.sampleInscatter(glm::fvec3(0.5f)) == glm::fvec3(0.0f));
	CHECK(integrateFroxelVolume(scene, viewDirection, 10.0f, uv, empty, settings) == scene);
}

TEST_CASE("Logarithmic fog slices follow the cluster grid's boundaries", "[fog][gfx]")
{
	// Slices over [near 1, far 100] in four steps: the boundaries are 1, 100^(1/4), 10, 100^(3/4),
	// 100, so each slab is thicker than the one before it and the march still integrates the same
	// homogeneous fog - the thicknesses are the cluster grid's (`clusterSliceViewDepth`).
	FogSettings settings;
	settings.density = 0.05f;
	settings.maxDistance = 200.0f; // longer than far: the march clamps to the slice planes
	settings.anisotropy = 0.0f;
	settings.scattering = glm::fvec3(1.0f);
	settings.lightDirection = glm::fvec3(0.0f, 0.0f, -1.0f);
	settings.lightColour = glm::fvec3(1.0f);
	settings.slices = ClusterSliceDistribution::Logarithmic;
	settings.nearPlane = 1.0f;
	settings.farPlane = 100.0f;
	const FroxelVolume volume = buildFroxelVolume(2, 2, 4, settings);
	REQUIRE(volume.depth == 4);
	REQUIRE(volume.slices == ClusterSliceDistribution::Logarithmic);
	const auto boundary = [](float slice) { return std::pow(100.0f, slice / 4.0f); };
	for (std::uint32_t slice = 0; slice < 4; ++slice) {
		const float thickness = boundary(float(slice + 1)) - boundary(float(slice));
		const float expected = std::exp(-settings.density * thickness);
		CHECK(volume.transmittance[std::size_t(slice) * 4u] == Catch::Approx(expected).margin(1e-5f));
	}
	// Slab 0 is the thinnest, so its transmittance is the highest.
	CHECK(volume.transmittance[0] > volume.transmittance[4]);

	const glm::fvec3 scene(0.25f);
	const glm::fvec3 viewDirection(0.0f, 0.0f, -1.0f);
	const glm::fvec2 uv(0.5f, 0.5f);
	// The whole ladder integrated equals the homogeneous segment over [near, far].
	const glm::fvec3 atFar = integrateFroxelVolume(scene, viewDirection, 100.0f, uv, volume, settings);
	const glm::fvec3 analyticFar = integrateFogSegment(scene, viewDirection, 99.0f, settings);
	CHECK(glm::length(atFar - analyticFar) < 2e-3f);
	// Distance 10 is the ladder's midpoint (coordinate 2): the first two slabs integrate fully.
	const glm::fvec3 atMiddle = integrateFroxelVolume(scene, viewDirection, 10.0f, uv, volume, settings);
	const glm::fvec3 analyticMiddle = integrateFogSegment(scene, viewDirection, 9.0f, settings);
	CHECK(glm::length(atMiddle - analyticMiddle) < 2e-3f);
	// A ray shorter than the near plane integrates no slices at all.
	const glm::fvec3 inside = integrateFroxelVolume(scene, viewDirection, 0.5f, uv, volume, settings);
	CHECK(inside == scene);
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

TEST_CASE("The fog pass records the cluster-grid fill and the fullscreen composite",
	  "[fog][gfx][lotte]")
{
	FroxelFogPass empty;
	CHECK_FALSE(empty.isValid());
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	FroxelFogPass pass = FroxelFogPass::create(factory);
	REQUIRE(pass.isValid());
	CHECK(pass.grid().x == 16u);
	CHECK(pass.grid().y == 8u);
	CHECK(pass.grid().z == 24u);
	CHECK(pass.volumeCellCount() == 16u * 8u * 24u);
	CHECK(pass.volumeTexture() != 0u);
	CHECK(pass.fillPipeline() != 0u);
	CHECK(pass.compositePipeline() != 0u);
	const std::vector<Kld::GfxOp> creation = writeOps(commands);
	const auto volumeCreate = std::find_if(creation.begin(), creation.end(),
		[](const Kld::GfxOp& op) { return op.opcode == Kld::Opcode::CreateTexture3D; });
	REQUIRE(volumeCreate != creation.end());
	CHECK(volumeCreate->opt.opCreateTexture3D.width == 16u);
	CHECK(volumeCreate->opt.opCreateTexture3D.height == 8u);
	CHECK(volumeCreate->opt.opCreateTexture3D.depth == 24u);
	CHECK(volumeCreate->opt.opCreateTexture3D.format == Kld::TextureFormat::RGBA16F);
	CHECK((volumeCreate->opt.opCreateTexture3D.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
	CHECK((volumeCreate->opt.opCreateTexture3D.usage & Kld::IMAGE_USAGE_SAMPLED) != 0u);

	const std::size_t before = writeOps(commands).size();
	pass.record(1, 2, glm::inverse(glm::mat4(1.0f)), glm::vec3(0.0f), FogSettings {}, 32, 16, 3);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	const auto count = [&](Kld::Opcode opcode) {
		return std::count_if(ops.begin(), ops.end(),
			[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	};
	CHECK(count(Kld::Opcode::BindComputePipeline) == 2);
	CHECK(count(Kld::Opcode::DispatchCompute) == 2);
	CHECK(count(Kld::Opcode::BindStorageImage) == 2);
	CHECK(count(Kld::Opcode::BindTexture) == 3);
	CHECK(count(Kld::Opcode::BindUniformBuffer) == 2);
	CHECK(count(Kld::Opcode::ImageBarrier) == 2);
	CHECK(count(Kld::Opcode::BindSampler) == 1);

	std::vector<std::pair<std::uint32_t, std::uint32_t>> dispatches;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::DispatchCompute) {
			dispatches.emplace_back(op.opt.opDispatchCompute.groupCountX,
				op.opt.opDispatchCompute.groupCountY
					* op.opt.opDispatchCompute.groupCountZ);
		}
	}
	REQUIRE(dispatches.size() == 2u);
	CHECK(dispatches[0].first == 2u);   // 16 / 8
	CHECK(dispatches[0].second == 6u);  // (8 / 8) * (24 / 4)
	CHECK(dispatches[1].first == 4u);   // 32 / 8
	CHECK(dispatches[1].second == 2u);  // 16 / 8

	bool sawVolumeBind = false;
	bool sawVolumeSample = false;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageImage
		    && op.opt.opBindStorageImage.image == pass.volumeTexture()) {
			sawVolumeBind = true;
			CHECK(op.opt.opBindStorageImage.access == Kld::StorageAccess::WriteOnly);
		}
		if (op.opcode == Kld::Opcode::BindTexture
		    && op.opt.opBindTexture.type == Kld::TextureBindingType::Texture3D) {
			sawVolumeSample = true;
			CHECK(op.opt.opBindTexture.slot == 2u);
			CHECK(op.opt.opBindTexture.texture == pass.volumeTexture());
		}
	}
	CHECK(sawVolumeBind);
	CHECK(sawVolumeSample);
	CHECK_THROWS(empty.record(1, 2, glm::mat4(1.0f), glm::vec3(0.0f), FogSettings {}, 32, 16, 3));
	ClusterGrid badGrid;
	badGrid.z = 0;
	CHECK_THROWS(FroxelFogPass::create(factory, {}, badGrid));
}
