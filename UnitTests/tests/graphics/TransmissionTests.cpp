/**
 * @file TransmissionTests.cpp
 * @brief The bounded screen-space transmission/refraction reference and pass contract.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteTransmission.hpp>
#include <Lotte/Material/LteMaterialSurface.hpp>
#include <Lotte/Material/LteTransmission.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace Lotte::Material;

namespace {

std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& commands)
{
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("Refraction bends toward the normal and dispersion splits the IORs",
		  "[transmission][screenspace]")
{
	const glm::vec3 incident = glm::normalize(glm::vec3(0.5f, 0.0f, -0.8660254f));
	const glm::vec3 normal(0.0f, 0.0f, 1.0f);
	const glm::vec3 straight = refractionDirection(incident, normal, 1.0f);
	CHECK(straight.x == Catch::Approx(incident.x));
	CHECK(straight.z == Catch::Approx(incident.z));
	const glm::vec3 bent = refractionDirection(incident, normal, 1.5f);
	CHECK(std::abs(bent.x) < std::abs(incident.x));
	CHECK(glm::length(bent) == Catch::Approx(1.0f).margin(1e-4f));

	const DispersionSample dispersed = dispersionIor(1.5f, 2.5f);
	CHECK(dispersed.red < dispersed.green);
	CHECK(dispersed.green < dispersed.blue);
}

TEST_CASE("The screen-space march hits geometry behind the entry surface", "[transmission][screenspace]")
{
	constexpr std::uint32_t width = 8;
	constexpr std::uint32_t height = 4;
	std::vector<float> depths(std::size_t(width) * height, 0.2f);
	std::vector<glm::vec3> colours(std::size_t(width) * height, glm::vec3(1.0f, 0.0f, 0.0f));
	for (std::size_t index = 0; index < depths.size(); ++index)
		colours[index] = glm::vec3(0.1f * float(index), 0.0f, 0.0f);
	const std::size_t targetIndex = std::size_t(2) * width + 3;
	depths[targetIndex] = 0.7f;
	colours[targetIndex] = glm::vec3(0.0f, 1.0f, 0.0f);
	const RefractionFrame frame { depths, colours, width, height };

	RefractionSettings stepSettings;
	stepSettings.stepLength = 0.1f;
	const RefractionResult hit = marchScreenSpaceRefraction(
		frame, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, stepSettings);
	REQUIRE(hit.hit);
	CHECK(hit.colour == glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(hit.travelled > 0.0f);
	CHECK(hit.travelled <= 1.0f);

	// No geometry behind the entry surface: fall back to the unrefracted entry colour.
	const std::vector<float> flatDepths(std::size_t(width) * height, 0.2f);
	const RefractionFrame flat { flatDepths, colours, width, height };
	const RefractionResult miss = marchScreenSpaceRefraction(
		flat, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, stepSettings);
	CHECK_FALSE(miss.hit);
	CHECK(miss.colour == flat.colourAt(glm::vec2(0.2f, 0.5f)));

	// One step cannot reach a target further than the first sample.
	RefractionSettings oneStep = stepSettings;
	oneStep.maxSteps = 1;
	const RefractionResult limited = marchScreenSpaceRefraction(
		frame, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, oneStep);
	CHECK_FALSE(limited.hit);

	const glm::vec3 composed = compositeTransmission(glm::vec3(0.25f), glm::vec3(1.0f, 0.5f, 0.0f),
		0.5f, glm::vec3(1.0f, 0.5f, 0.25f));
	CHECK(composed.x == Catch::Approx(0.75f));
	CHECK(composed.y == Catch::Approx(0.375f));
	CHECK(composed.z == Catch::Approx(0.25f));
}

TEST_CASE("The refraction Hi-Z traversal skips the tiles in front of the entry plane",
		  "[transmission][screenspace][hiz]")
{
	// A 16 x 16 frame: everything in front of the transmissive entry plane (depth 0.2 against
	// 0.3) except a background column at x >= 13 (depth 0.9). The ray travels along +x.
	constexpr std::uint32_t width = 16;
	constexpr std::uint32_t height = 16;
	std::vector<float> depths(std::size_t(width) * height, 0.2f);
	std::vector<glm::vec3> colours(std::size_t(width) * height, glm::vec3(0.0f));
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 13; x < width; ++x) {
			const std::size_t index = std::size_t(y) * width + x;
			depths[index] = 0.9f;
			colours[index] = glm::vec3(0.0f, 1.0f, 0.0f);
		}
	}
	Lotte::Gfx::HierarchicalDepthBuffer hierarchy(width, height,
		Lotte::Gfx::DepthPolarity::ZeroIsNear);
	REQUIRE(hierarchy.build(depths));
	// The farthest channel is what the traversal reads: the column is the frame's farthest depth.
	CHECK(hierarchy.nearestDepth(0u, 13u, 0u) == Catch::Approx(0.9f));
	CHECK(hierarchy.conservativeDepth(4u, 0u, 0u) == Catch::Approx(0.9f));

	RefractionFrame frame;
	frame.depths = depths;
	frame.colours = colours;
	frame.width = width;
	frame.height = height;

	const glm::vec2 entry(0.2f, 0.5f);
	RefractionSettings settings;
	settings.stepLength = 0.1f;
	settings.maxSteps = 8;
	// The entry plane is 0.3, the near field 0.2 and the background 0.9 at `uv.x >= 0.8125`.
	// Eight bounded steps reach `uv.x = 0.6`; the background is first sampled at `uv.x = 0.85`.
	const RefractionResult bounded = marchScreenSpaceRefraction(frame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, settings);
	CHECK_FALSE(bounded.hit);

	// The Hi-Z traversal skips the empty tiles and reaches the background in the same budget.
	frame.hierarchy = &hierarchy;
	const RefractionResult hiz = marchScreenSpaceRefraction(frame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, settings);
	REQUIRE(hiz.hit);
	CHECK(hiz.colour == glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(hiz.uv.x == Catch::Approx(0.85f).margin(1e-4f));
	CHECK(hiz.travelled == Catch::Approx(1.3f / 4.0f).margin(1e-4f));

	// A budget the bounded march can afford too: both find the same hit, uv and colour.
	RefractionSettings reach = settings;
	reach.maxSteps = 40;
	frame.hierarchy = nullptr;
	const RefractionResult boundedReach = marchScreenSpaceRefraction(frame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, reach);
	frame.hierarchy = &hierarchy;
	const RefractionResult hizReach = marchScreenSpaceRefraction(frame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, reach);
	REQUIRE(boundedReach.hit);
	REQUIRE(hizReach.hit);
	CHECK(hizReach.uv.x == Catch::Approx(boundedReach.uv.x).margin(1e-4f));
	CHECK(hizReach.uv.y == Catch::Approx(boundedReach.uv.y).margin(1e-4f));
	CHECK(hizReach.colour == boundedReach.colour);
	CHECK(hizReach.travelled == Catch::Approx(boundedReach.travelled).margin(1e-4f));

	// A tile that holds a background is never skipped: a frame whose background is behind the
	// entry plane everywhere hits at the very first sample on both traversals.
	std::vector<float> openDepths(std::size_t(width) * height, 0.9f);
	Lotte::Gfx::HierarchicalDepthBuffer openHierarchy(width, height,
		Lotte::Gfx::DepthPolarity::ZeroIsNear);
	REQUIRE(openHierarchy.build(openDepths));
	RefractionFrame openFrame;
	openFrame.depths = openDepths;
	openFrame.colours = colours;
	openFrame.width = width;
	openFrame.height = height;
	RefractionSettings oneStep;
	oneStep.stepLength = 0.1f;
	oneStep.maxSteps = 1;
	const RefractionResult openBounded = marchScreenSpaceRefraction(openFrame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, oneStep);
	openFrame.hierarchy = &openHierarchy;
	const RefractionResult openHiz = marchScreenSpaceRefraction(openFrame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, oneStep);
	REQUIRE(openBounded.hit);
	REQUIRE(openHiz.hit);
	CHECK(openHiz.uv.x == Catch::Approx(openBounded.uv.x).margin(1e-4f));
	CHECK(openHiz.travelled == Catch::Approx(openBounded.travelled).margin(1e-4f));

	// An unbuilt hierarchy falls back to the bounded march (no level to read).
	Lotte::Gfx::HierarchicalDepthBuffer unbuilt(width, height,
		Lotte::Gfx::DepthPolarity::ZeroIsNear);
	RefractionFrame unbuiltFrame = frame;
	unbuiltFrame.hierarchy = &unbuilt;
	const RefractionResult fallback = marchScreenSpaceRefraction(unbuiltFrame, entry, 0.3f,
		glm::vec2(0.5f, 0.0f), 4.0f, settings);
	CHECK_FALSE(fallback.hit);
	CHECK(fallback.colour == frame.colourAt(entry));

	// A miss keeps the entry colour and coordinate on the traversal too.
	frame.hierarchy = &hierarchy;
	const RefractionResult miss = marchScreenSpaceRefraction(frame, entry, 0.3f,
		glm::vec2(0.0f, 0.5f), 0.5f, settings);
	CHECK_FALSE(miss.hit);
	CHECK(miss.uv == entry);
	CHECK(miss.colour == frame.colourAt(entry));
}

TEST_CASE("The refraction march stops at the first background it reaches", "[transmission][screenspace]")
{
	// A wide frame with two accepted surfaces along the same ray: the nearer one is what the eye
	// sees through the glass. Keeping the furthest sample instead let a `thickness` that projects
	// to most of the frame (KHR_materials_volume is in scene units) carry the sample to the far
	// side of the screen - the glTF pawn orbs then showed an upside-down copy of the picture.
	constexpr std::uint32_t width = 16;
	constexpr std::uint32_t height = 4;
	std::vector<float> depths(std::size_t(width) * height, 0.2f);
	std::vector<glm::vec3> colours(std::size_t(width) * height, glm::vec3(0.0f));
	const auto set = [&](std::uint32_t x, std::uint32_t y, float depth, const glm::vec3& colour) {
		const std::size_t index = std::size_t(y) * width + x;
		depths[index] = depth;
		colours[index] = colour;
	};
	// The march from (0.2, 0.5) along +x samples x = 4, 4, 5, 6 at 0.1 / 0.2 / 0.3 / 0.4 units.
	set(5, 2, 0.7f, glm::vec3(0.0f, 1.0f, 0.0f));
	set(6, 2, 0.9f, glm::vec3(0.0f, 0.0f, 1.0f));
	const RefractionFrame frame { depths, colours, width, height };

	RefractionSettings settings;
	settings.stepLength = 0.1f;
	const RefractionResult result = marchScreenSpaceRefraction(
		frame, glm::vec2(0.2f, 0.5f), 0.2f, glm::vec2(0.5f, 0.0f), 0.4f, settings);
	REQUIRE(result.hit);
	CHECK(result.colour == glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(result.travelled == Catch::Approx(0.3f / 0.4f));
	CHECK(result.uv.x == Catch::Approx(0.2f + 0.5f * 0.3f));
}

TEST_CASE("The transmission pass records its inputs, the Hi-Z slot and one fullscreen draw",
		  "[transmission][lotte]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::TransmissionPass pass = Lotte::Gfx::TransmissionPass::create(factory);
	REQUIRE(pass.isValid());
	pass.record(1, 2, 3, 4, 5, 6, 7, glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 2.0f),
		Lotte::Gfx::TransmissionSettings {}, 64, 32, 8);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	std::size_t textures = 0;
	std::size_t samplers = 0;
	std::size_t uniforms = 0;
	std::size_t dispatches = 0;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindTexture)
			++textures;
		else if (op.opcode == Kld::Opcode::BindSampler)
			++samplers;
		else if (op.opcode == Kld::Opcode::BindUniformBuffer) {
			++uniforms;
			CHECK(op.opt.opBindUniformBuffer.size == 192u);
		} else if (op.opcode == Kld::Opcode::DispatchCompute)
			++dispatches;
	}
	CHECK(textures == 8u);
	CHECK(samplers == 1u);
	CHECK(uniforms == 1u);
	CHECK(dispatches == 1u);

	// A Hi-Z chain (`DepthHierarchyPass::farthestImageHandle`) binds at slot 7: with a chain the
	// recorded uniform carries the level count and the traversal flag, without one the slot holds
	// the pass's own 1x1 fallback.
	const auto slotSeven = [](const std::vector<Kld::GfxOp>& list) -> Kld::HandleId {
		for (const Kld::GfxOp& op : list) {
			if (op.opcode == Kld::Opcode::BindTexture && op.opt.opBindTexture.slot == 7u)
				return op.opt.opBindTexture.texture;
		}
		return 0u;
	};
	const Kld::HandleId fallback = slotSeven(ops);
	CHECK(fallback != 0u);
	const std::size_t hierarchyBefore = writeOps(commands).size();
	pass.record(1, 2, 3, 4, 5, 6, 7, glm::mat4(1.0f), glm::vec3(0.0f), Lotte::Gfx::TransmissionSettings {},
		64, 32, 8, 61, 5);
	const std::vector<Kld::GfxOp> hierarchyAll = writeOps(commands);
	const std::vector<Kld::GfxOp> hierarchyOps(
		hierarchyAll.begin() + static_cast<std::ptrdiff_t>(hierarchyBefore), hierarchyAll.end());
	CHECK(slotSeven(hierarchyOps) == 61u);
	// Levels without a handle keep the fallback (the flag is `hierarchy != 0 && levels > 0`).
	const std::size_t halfBefore = writeOps(commands).size();
	pass.record(1, 2, 3, 4, 5, 6, 7, glm::mat4(1.0f), glm::vec3(0.0f), Lotte::Gfx::TransmissionSettings {},
		64, 32, 8, 61, 0);
	const std::vector<Kld::GfxOp> halfAll = writeOps(commands);
	const std::vector<Kld::GfxOp> halfOps(
		halfAll.begin() + static_cast<std::ptrdiff_t>(halfBefore), halfAll.end());
	CHECK(slotSeven(halfOps) == fallback);
}

TEST_CASE("The refraction tiers say what thickness means and where the colour comes from",
		  "[transmission][materials]")
{
	// Defaults: the screen-space march of a solid volume - what the tree did before §5.6 named the
	// tiers. A material that says nothing about refraction stays on it and carries no tier bit.
	MaterialDescription material;
	CHECK(material.refractionMode == RefractionMode::ScreenSpace);
	CHECK(material.refractionType == RefractionType::Solid);
	CHECK(material.features() == 0u);

	material.transmissionFactor = 0.8f;
	material.thicknessFactor = 0.25f;
	const MaterialSurfaceSample solid = MaterialSurfaceSample::from(material);
	CHECK(solid.refractionMode == RefractionMode::ScreenSpace);
	CHECK(solid.refractionType == RefractionType::Solid);
	// A solid volume: `thickness` is both the offset length and the Beer-Lambert path.
	CHECK(refractionOffsetLength(solid) == Catch::Approx(0.25f));
	CHECK(refractionAbsorptionLength(solid) == Catch::Approx(0.25f));

	// A thin shell: no offset (the transmitted radiance is the background at the entry pixel) and
	// `thickness` is a micro thickness the absorption alone runs over.
	material.refractionType = RefractionType::Thin;
	CHECK((material.features() & static_cast<MaterialFeatures>(MaterialFeature::RefractionThin))
		== static_cast<MaterialFeatures>(MaterialFeature::RefractionThin));
	const MaterialSurfaceSample thin = MaterialSurfaceSample::from(material);
	CHECK(thin.refractionType == RefractionType::Thin);
	CHECK(refractionOffsetLength(thin) == Catch::Approx(0.0f));
	CHECK(refractionAbsorptionLength(thin) == Catch::Approx(0.25f));

	// The absorption is the same for both types: at `attenuationDistance` the transmittance is the
	// attenuation colour.
	material.attenuationColour = glm::vec3(0.5f);
	material.attenuationDistance = 0.25f;
	const MaterialSurfaceSample absorbed = MaterialSurfaceSample::from(material);
	CHECK(volumeTransmittance(absorbed, refractionAbsorptionLength(absorbed)).x
		== Catch::Approx(0.5f).margin(1e-4f));

	// A solid volume of zero thickness is glTF's thin-walled surface: no offset and no absorption,
	// whatever is authored as the attenuation.
	MaterialDescription thinWalled;
	thinWalled.transmissionFactor = 0.8f;
	thinWalled.attenuationColour = glm::vec3(0.5f);
	thinWalled.attenuationDistance = 0.25f;
	const MaterialSurfaceSample walled = MaterialSurfaceSample::from(thinWalled);
	CHECK(refractionOffsetLength(walled) == Catch::Approx(0.0f));
	CHECK(volumeTransmittance(walled) == glm::vec3(1.0f));

	// The screen-space march with a thin shell's offset length is the entry pixel - no refraction
	// across the screen - while the solid volume of the same material finds the background behind
	// it.
	constexpr std::uint32_t width = 4;
	constexpr std::uint32_t height = 2;
	std::vector<float> depths(std::size_t(width) * height, 0.2f);
	std::vector<glm::vec3> colours(std::size_t(width) * height, glm::vec3(1.0f, 0.0f, 0.0f));
	for (std::uint32_t x = 1; x < width; ++x) {
		depths[std::size_t(1) * width + x] = 0.7f;
		colours[std::size_t(1) * width + x] = glm::vec3(0.0f, 1.0f, 0.0f);
	}
	const RefractionFrame frame { depths, colours, width, height };
	const glm::vec2 entryUv(0.125f, 0.75f);
	const RefractionResult shell = marchScreenSpaceRefraction(
		frame, entryUv, 0.2f, glm::vec2(0.5f, 0.0f), refractionOffsetLength(thin));
	CHECK_FALSE(shell.hit);
	CHECK(shell.colour == frame.colourAt(entryUv));
	const RefractionResult volume = marchScreenSpaceRefraction(
		frame, entryUv, 0.2f, glm::vec2(0.5f, 0.0f), refractionOffsetLength(solid));
	REQUIRE(volume.hit);
	CHECK(volume.colour == glm::vec3(0.0f, 1.0f, 0.0f));

	// The cubemap tier is the cheap one: the forward shader samples the environment along the
	// refracted direction, so the material names its own feature bit and needs no pass at all.
	material.refractionMode = RefractionMode::Cubemap;
	material.refractionType = RefractionType::Solid;
	CHECK((material.features() & static_cast<MaterialFeatures>(MaterialFeature::RefractionCubemap))
		== static_cast<MaterialFeatures>(MaterialFeature::RefractionCubemap));
	CHECK(MaterialSurfaceSample::from(material).refractionMode == RefractionMode::Cubemap);

	// The names round-trip and an unknown one is refused.
	RefractionMode mode = RefractionMode::ScreenSpace;
	RefractionType type = RefractionType::Solid;
	REQUIRE(parseRefractionMode(refractionModeName(RefractionMode::Cubemap), mode));
	CHECK(mode == RefractionMode::Cubemap);
	REQUIRE(parseRefractionType(refractionTypeName(RefractionType::Thin), type));
	CHECK(type == RefractionType::Thin);
	CHECK_FALSE(parseRefractionMode("none", mode));
	CHECK_FALSE(parseRefractionType("volume", type));
}

