/**
 * @file EnvironmentTests.cpp
 * @brief CPU IBL preprocessing, the split-sum BRDF LUT and irradiance probe-grid interpolation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteIblPrefilter.hpp>
#include <Lotte/GFX/LteRadianceCascades.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/gtc/matrix_transform.hpp>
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

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

} // namespace

TEST_CASE("Cubemap sampling maps the six cardinal directions to their faces", "[ibl][prefilter]")
{
	CubemapImage cube = CubemapImage::constant(2, glm::vec3(0.0f));
	for (std::uint32_t face = 0; face < 6; ++face)
		for (glm::vec3& texel : cube.faces[face])
			texel = glm::vec3(float(face + 1u));
	CHECK(sampleCubemap(cube, glm::vec3(1.0f, 0.0f, 0.0f)).x == Catch::Approx(1.0f));
	CHECK(sampleCubemap(cube, glm::vec3(-1.0f, 0.0f, 0.0f)).x == Catch::Approx(2.0f));
	CHECK(sampleCubemap(cube, glm::vec3(0.0f, 1.0f, 0.0f)).x == Catch::Approx(3.0f));
	CHECK(sampleCubemap(cube, glm::vec3(0.0f, -1.0f, 0.0f)).x == Catch::Approx(4.0f));
	CHECK(sampleCubemap(cube, glm::vec3(0.0f, 0.0f, 1.0f)).x == Catch::Approx(5.0f));
	CHECK(sampleCubemap(cube, glm::vec3(0.0f, 0.0f, -1.0f)).x == Catch::Approx(6.0f));
	CHECK_FALSE(CubemapImage().valid());
	CHECK(sampleCubemap(CubemapImage(), glm::vec3(1.0f, 0.0f, 0.0f)) == glm::vec3(0.0f));
}

TEST_CASE("Irradiance and prefilter convolution preserve a white furnace", "[ibl][prefilter]")
{
	const glm::vec3 white(0.5f);
	const CubemapImage source = CubemapImage::constant(4, white);
	const CubemapImage irradiance = convolveIrradiance(source, 4, 64);
	REQUIRE(irradiance.valid());
	for (const std::vector<glm::vec3>& face : irradiance.faces) {
		for (const glm::vec3& texel : face)
			CHECK(texel.x == Catch::Approx(0.5f).margin(0.02f));
	}
	const std::vector<CubemapImage> prefilters = prefilterRadiance(source, 4, 4, 32);
	REQUIRE(prefilters.size() == 4);
	for (const CubemapImage& level : prefilters) {
		REQUIRE(level.valid());
		for (const std::vector<glm::vec3>& face : level.faces)
			for (const glm::vec3& texel : face)
				CHECK(texel.x == Catch::Approx(0.5f).margin(0.05f));
	}

	// A directional source produces a brighter irradiance on the side it faces.
	CubemapImage directional = CubemapImage::constant(4, glm::vec3(0.0f));
	for (glm::vec3& texel : directional.faces[0])
		texel = glm::vec3(1.0f);
	const CubemapImage directionalIrradiance = convolveIrradiance(directional, 2, 64);
	CHECK(sampleCubemap(directionalIrradiance, glm::vec3(1.0f, 0.0f, 0.0f)).x
		> sampleCubemap(directionalIrradiance, glm::vec3(-1.0f, 0.0f, 0.0f)).x);
}

TEST_CASE("The generated BRDF LUT matches the split-sum white furnace", "[ibl][prefilter]")
{
	const BrdfLut lut = generateBrdfLut(16, 64);
	REQUIRE(lut.size == 16);
	REQUIRE(lut.texels.size() == 16u * 16u);
	const glm::fvec2 mirror = lut.sample(1.0f, 0.0f);
	CHECK(mirror.x + mirror.y == Catch::Approx(1.0f).margin(0.05f));
	const glm::fvec2 rough = lut.sample(1.0f, 1.0f);
	CHECK(rough.x + rough.y < 1.0f);
	// The table is the *single-scatter* lobe; the multiscatter compensation of §5.2 (the same
	// formula the shader applies to the LUT's `x + y`) is what makes its F0 = 1 end return 1.
	CHECK((rough.x + rough.y)
		  * Lotte::Material::specularMultiscatterScale(glm::fvec3(1.0f), rough.x + rough.y).x
		  == Catch::Approx(1.0f).margin(1e-4f));
	CHECK(lut.sample(1.0f, 0.0f).x > lut.sample(1.0f, 1.0f).x);
	// The normal-incidence split-sum fit and the generated table agree in the endpoints.
	const glm::fvec2 fit = integrateBrdf(1.0f, 0.0f);
	CHECK(mirror.x > fit.x - 0.1f);
	// Empty LUTs fall back to the analytic fit instead of dividing by zero.
	const BrdfLut empty;
	CHECK(empty.sample(0.5f, 0.5f) == integrateBrdf(0.5f, 0.5f));
}

TEST_CASE("CubemapEnvironment implements the white-furnace EnvironmentLight", "[ibl][prefilter]")
{
	const CubemapEnvironment environment = CubemapEnvironment::fromCubemap(
		CubemapImage::constant(4, glm::vec3(0.5f)), 4, 4, 3, 32, 16, 64);
	SurfaceInputs surface;
	surface.geometricNormal = glm::fvec3(0.0f, 1.0f, 0.0f);
	surface.viewDirection = glm::fvec3(0.0f, 1.0f, 0.0f);
	surface.albedo = glm::fvec3(1.0f);
	MaterialSample diffuse;
	diffuse.metallic = 0.0f;
	CHECK(shadeEnvironment(surface, diffuse, environment).x == Catch::Approx(0.5f).margin(0.02f));
	MaterialSample metal;
	metal.metallic = 1.0f;
	metal.roughness = 0.0f;
	CHECK(shadeEnvironment(surface, metal, environment).x == Catch::Approx(0.5f).margin(0.08f));
	// An unconfigured environment is dark, not a crash.
	const CubemapEnvironment empty;
	CHECK(empty.prefiltered(glm::vec3(1.0f), 0.5f) == glm::vec3(0.0f));
	CHECK(empty.irradiance(glm::vec3(0.0f, 1.0f, 0.0f)).x == Catch::Approx(0.0f));
}

TEST_CASE("IblPrefilterPass records the GPU prefilter targets and dispatches",
	  "[ibl][prefilter]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::IblPrefilterSettings settings;
	Lotte::Gfx::IblPrefilterPass pass = Lotte::Gfx::IblPrefilterPass::create(factory, settings);
	REQUIRE(pass.isValid());
	CHECK(pass.irradiancePipeline() != 0u);
	CHECK(pass.prefilterPipeline() != 0u);
	CHECK(pass.brdfPipeline() != 0u);
	CHECK(pass.prefilteredMipCount() == settings.prefilterLevelCount);
	CHECK(pass.irradianceTexture() != 0u);
	CHECK(pass.prefilteredTexture() != 0u);
	CHECK(pass.brdfLutTexture() != 0u);
	CHECK(pass.irradianceTexture() != pass.prefilteredTexture());

	const std::vector<Kld::GfxOp> creation = writeOps(commands);
	bool sawIrradiance = false;
	bool sawPrefiltered = false;
	bool sawBrdf = false;
	for (const Kld::GfxOp& op : creation) {
		if (op.opcode == Kld::Opcode::CreateTexture2DArray) {
			const Kld::OpCreateTexture2DArray& texture = op.opt.opCreateTexture2DArray;
			if (texture.id == pass.irradianceTexture()) {
				sawIrradiance = true;
				CHECK(texture.format == Kld::TextureFormat::RGBA16F);
				CHECK(texture.width == settings.irradianceSize);
				CHECK(texture.height == settings.irradianceSize);
				CHECK(texture.layers == 6u);
				CHECK(texture.mipLevels == 1u);
				CHECK((texture.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
			}
			if (texture.id == pass.prefilteredTexture()) {
				sawPrefiltered = true;
				CHECK(texture.format == Kld::TextureFormat::RGBA16F);
				CHECK(texture.width == settings.prefilterBaseSize);
				CHECK(texture.height == settings.prefilterBaseSize);
				CHECK(texture.layers == 6u);
				CHECK(texture.mipLevels == settings.prefilterLevelCount);
				CHECK((texture.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
			}
		}
		if (op.opcode == Kld::Opcode::CreateImage2D) {
			const Kld::OpCreateImage2D& image = op.opt.opCreateImage2D;
			if (image.id == pass.brdfLutTexture()) {
				sawBrdf = true;
				CHECK(image.format == Kld::TextureFormat::RGBA16F);
				CHECK(image.width == settings.brdfSize);
				CHECK(image.height == settings.brdfSize);
				CHECK(image.mipLevels == 1u);
				CHECK((image.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
			}
		}
	}
	CHECK(sawIrradiance);
	CHECK(sawPrefiltered);
	CHECK(sawBrdf);

	const std::size_t before = writeOps(commands).size();
	pass.record(4242u);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> recorded(
		all.begin() + static_cast<std::ptrdiff_t>(before), all.end());
	const std::size_t expectedDispatches = 1u + settings.prefilterLevelCount + 1u;
	CHECK(countOps(recorded, Kld::Opcode::BindComputePipeline) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::DispatchCompute) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::BindStorageImage) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::BindTexture) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::BindSampler) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::BindUniformBuffer) == expectedDispatches);
	CHECK(countOps(recorded, Kld::Opcode::ImageBarrier) == 3u);

	std::vector<std::uint8_t> prefilterMips;
	bool sawLayeredIrradiance = false;
	for (const Kld::GfxOp& op : recorded) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			CHECK(op.opt.opBindTexture.type == Kld::TextureBindingType::TextureCube);
			CHECK(op.opt.opBindTexture.texture == 4242u);
		}
		if (op.opcode == Kld::Opcode::BindUniformBuffer) {
			CHECK(op.opt.opBindUniformBuffer.size == 16u);
		}
		if (op.opcode == Kld::Opcode::BindStorageImage) {
			const Kld::OpBindStorageImage& bind = op.opt.opBindStorageImage;
			if (bind.image == pass.irradianceTexture()) {
				sawLayeredIrradiance |= bind.layered && bind.mipLevel == 0u;
			}
			if (bind.image == pass.prefilteredTexture()) {
				CHECK(bind.layered);
				prefilterMips.push_back(bind.mipLevel);
			}
		}
	}
	CHECK(sawLayeredIrradiance);
	REQUIRE(prefilterMips.size() == settings.prefilterLevelCount);
	for (std::uint8_t level = 0; level < settings.prefilterLevelCount; ++level) {
		CHECK(prefilterMips[level] == level);
	}

	Lotte::Gfx::IblPrefilterPass empty;
	CHECK_FALSE(empty.isValid());
	Lotte::Gfx::IblPrefilterSettings bad;
	bad.prefilterLevelCount = 0;
	CHECK_THROWS(Lotte::Gfx::IblPrefilterPass::create(factory, bad));
}

TEST_CASE("IrradianceProbeGrid interpolates, clamps and falls back", "[gi][probes]")
{
	const glm::vec3 fallback(0.25f, 0.5f, 0.75f);
	IrradianceProbeGrid grid(glm::vec3(0.0f), glm::vec3(2.0f), glm::uvec3(2u), fallback);
	REQUIRE(grid.isValid());
	REQUIRE(grid.probeCount() == 8u);
	CHECK(grid.setProbe(glm::uvec3(0u), glm::vec3(0.0f)));
	CHECK(grid.setProbe(glm::uvec3(1u, 1u, 1u), glm::vec3(1.0f)));
	CHECK_FALSE(grid.setProbe(glm::uvec3(2u), glm::vec3(1.0f)));
	CHECK(grid.irradiance(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)) == glm::vec3(0.0f));
	CHECK(grid.irradiance(glm::vec3(2.0f), glm::vec3(0.0f)) == glm::vec3(1.0f));
	// Outside the bounds clamps to the nearest probe instead of reading out of range.
	CHECK(grid.irradiance(glm::vec3(100.0f), glm::vec3(0.0f)) == glm::vec3(1.0f));
	CHECK(grid.irradiance(glm::vec3(-100.0f), glm::vec3(0.0f)) == glm::vec3(0.0f));
	// An empty/default grid returns the configured fallback.
	const IrradianceProbeGrid empty;
	CHECK_FALSE(empty.isValid());
	CHECK(empty.irradiance(glm::vec3(0.0f), glm::vec3(0.0f)) == glm::vec3(0.0f));
	CHECK(grid.probe(glm::uvec3(9u)) == fallback);
}

TEST_CASE("A probe grid holds L2 spherical harmonics and answers a bent normal", "[gi][probes]")
{
	IrradianceProbeGrid grid(glm::vec3(0.0f), glm::vec3(1.0f), glm::uvec3(2u));
	// A constant probe (the L0 band alone) is direction-independent and exact.
	REQUIRE(grid.setProbe(glm::uvec3(0u), glm::vec3(0.5f)));
	CHECK(grid.irradiance(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)) == glm::vec3(0.5f));
	CHECK(grid.irradiance(glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f)) == glm::vec3(0.5f));

	// One light along +y: the irradiance is highest facing it and vanishes behind it. A grid that
	// stored one vector per probe returned the same number for both normals.
	ShIrradiance light;
	light.addDirectionalLight(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f));
	REQUIRE(grid.setProbeSh(glm::uvec3(0u), light));
	const glm::vec3 towards = grid.irradiance(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::vec3 away = grid.irradiance(glm::vec3(0.0f), glm::vec3(0.0f, -1.0f, 0.0f));
	const glm::vec3 sideways = grid.irradiance(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
	// The three bands along the light: 0.25 + 0.5 + 0.078125 + 0.234375 (the L0, y, 3z^2-1 and
	// x^2-y^2 terms). Behind it a 6 % leak is left - what three bands cannot remove.
	CHECK(towards.x == Catch::Approx(1.0625f).margin(1e-4f));
	CHECK(away.x == Catch::Approx(0.0625f).margin(1e-4f));
	CHECK(sideways.x > 0.0f);
	CHECK(sideways.x < towards.x);

	// The mean irradiance is the L0 band: a delta light of unit radiance contributes 0.25.
	CHECK(grid.probe(glm::uvec3(0u)).x == Catch::Approx(0.25f).margin(1e-5f));
	// The bands are blended trilinearly: halfway to the dark probe at (1, 0, 0) is half the value.
	CHECK(grid.irradiance(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)).x
		== Catch::Approx(0.5f * 1.0625f).margin(1e-4f));
	// The probe's coefficients round-trip, and an out-of-range index is the fallback as a constant.
	CHECK(grid.probeSh(glm::uvec3(0u)).coefficients[1].x
		== Catch::Approx(light.coefficients[1].x));
	CHECK(grid.probeSh(glm::uvec3(5u)).evaluate(glm::vec3(0.0f, 1.0f, 0.0f)) == glm::vec3(0.0f));
}

TEST_CASE("The radiance interval merge is the paper's algebra", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	const RadianceInterval nearInterval { glm::fvec3(1.0f, 0.5f, 0.0f), 0.5f };
	const RadianceInterval farInterval { glm::fvec3(2.0f, 0.0f, 4.0f), 0.25f };
	const RadianceInterval merged = mergeRadianceIntervals(nearInterval, farInterval);
	// L[a,c] = L[a,b] + T[a,b] * L[b,c]; T[a,c] = T[a,b] * T[b,c].
	CHECK(merged.radiance.x == Catch::Approx(1.0f + 0.5f * 2.0f));
	CHECK(merged.radiance.y == Catch::Approx(0.5f));
	CHECK(merged.radiance.z == Catch::Approx(0.5f * 4.0f));
	CHECK(merged.transmittance == Catch::Approx(0.125f));
	// Merging vacuum (`radiance 0, transmittance 1`) on either side is the identity.
	const RadianceInterval vacuum;
	CHECK(mergeRadianceIntervals(nearInterval, vacuum).radiance.x == Catch::Approx(1.0f));
	CHECK(mergeRadianceIntervals(nearInterval, vacuum).transmittance == Catch::Approx(0.5f));
	CHECK(mergeRadianceIntervals(vacuum, nearInterval).radiance.x == Catch::Approx(1.0f));
	CHECK(mergeRadianceIntervals(vacuum, nearInterval).transmittance == Catch::Approx(0.5f));

	// Merging is associative: three intervals merge left or right to the same pair.
	const RadianceInterval third { glm::fvec3(0.25f, 0.0f, 0.0f), 0.5f };
	const RadianceInterval left = mergeRadianceIntervals(merged, third);
	const RadianceInterval right = mergeRadianceIntervals(nearInterval,
		mergeRadianceIntervals(farInterval, third));
	CHECK(left.radiance.x == Catch::Approx(right.radiance.x));
	CHECK(left.transmittance == Catch::Approx(right.transmittance));

	// Extend is merge with the interval shifted by its own length.
	const RadianceInterval shifted { glm::fvec3(3.0f, 0.0f, 0.0f), 0.5f };
	const RadianceInterval extended = extendRadianceInterval(nearInterval, shifted);
	CHECK(extended.radiance.x == Catch::Approx(1.0f + 0.5f * 3.0f));
	CHECK(extended.transmittance == Catch::Approx(0.25f));
}

TEST_CASE("The cascade ladder doubles the span and quarters the probes", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	RadianceCascadeSettings settings;
	settings.cascadeCount = 4;
	settings.angularCount = 4;
	settings.probeSpacing = 16.0f;
	settings.baseRange = 4.0f;
	settings.angularGrowth = 2.0f;
	const std::vector<RadianceCascadeLevel> ladder = radianceCascadeLadder(settings, 1024u, 1024u);
	REQUIRE(ladder.size() == 4u);
	CHECK(ladder[0].probeSpacing == Catch::Approx(16.0f));
	CHECK(ladder[1].probeSpacing == Catch::Approx(32.0f));
	CHECK(ladder[2].probeSpacing == Catch::Approx(64.0f));
	CHECK(ladder[3].probeSpacing == Catch::Approx(128.0f));
	CHECK(ladder[0].angularCount == 4u);
	CHECK(ladder[1].angularCount == 8u);
	CHECK(ladder[2].angularCount == 16u);
	CHECK(ladder[3].angularCount == 32u);
	// Ranges tile `[0, +inf)` with doubling spans: 4, 8, 16, 32.
	CHECK(ladder[0].rangeStart == Catch::Approx(0.0f));
	CHECK(ladder[0].rangeEnd == Catch::Approx(4.0f));
	CHECK(ladder[1].rangeStart == Catch::Approx(4.0f));
	CHECK(ladder[1].rangeEnd == Catch::Approx(12.0f));
	CHECK(ladder[2].rangeStart == Catch::Approx(12.0f));
	CHECK(ladder[2].rangeEnd == Catch::Approx(28.0f));
	CHECK(ladder[3].rangeStart == Catch::Approx(28.0f));
	CHECK(ladder[3].rangeEnd == Catch::Approx(60.0f));
	// Probes quarter per level in 2D (1024/16 = 64, then 32, 16, 8).
	CHECK(ladder[0].probesX == 64u);
	CHECK(ladder[1].probesX == 32u);
	CHECK(ladder[2].probesX == 16u);
	CHECK(ladder[3].probesX == 8u);
	CHECK(ladder[0].texels() == 64u * 64u * 4u);

	// The paper's memory bound: every level after the first is half the previous, so the chain
	// stays under twice cascade 0.
	const RadianceCascadeBudget budget = radianceCascadeBudget(ladder);
	CHECK(budget.texels0 == 64u * 64u * 4u);
	CHECK(budget.totalTexels == 16384u + 8192u + 4096u + 2048u);
	CHECK(budget.withinMemoryBound);
	CHECK(budget.ratio == Catch::Approx(1.875f));

	// Radiant 2D's 4x angular growth makes every level the same size, which breaks the bound -
	// which is what the flag reports (the chain still runs).
	settings.angularGrowth = 4.0f;
	const RadianceCascadeBudget quadruple = radianceCascadeBudget(
		radianceCascadeLadder(settings, 1024u, 1024u));
	CHECK(quadruple.totalTexels == 4u * 16384u);
	CHECK_FALSE(quadruple.withinMemoryBound);
	settings.angularGrowth = 2.0f;
	// An empty ladder has no cascade 0 and reports not-within-bound rather than dividing by zero.
	const RadianceCascadeBudget empty = radianceCascadeBudget({});
	CHECK(empty.texels0 == 0u);
	CHECK(empty.ratio == Catch::Approx(0.0f));
	CHECK_FALSE(empty.withinMemoryBound);
	// A field smaller than the probe spacing still gets one probe per axis.
	settings.cascadeCount = 2;
	const std::vector<RadianceCascadeLevel> small = radianceCascadeLadder(settings, 8u, 8u);
	REQUIRE(small.size() == 2u);
	CHECK(small[0].probesX == 1u);
	CHECK(small[1].probesX == 1u);
}

TEST_CASE("A flatland trace accumulates emission in front of the cell's opacity", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	FlatlandRadianceField field = FlatlandRadianceField::create(8u, 1u, 1.0f);
	// Cell 2 emits, cell 3 is opaque, cell 4 emits behind the barrier.
	field.setCell(2u, 0u, glm::fvec3(1.0f, 0.0f, 0.0f), 0.0f);
	field.setCell(3u, 0u, glm::fvec3(0.0f), 1.0f);
	field.setCell(4u, 0u, glm::fvec3(0.0f, 1.0f, 0.0f), 0.0f);
	// A ray from the left sees cell 2 (red) but nothing behind the opaque cell 3.
	const RadianceInterval seen = traceRadianceInterval(field, glm::vec2(0.5f, 0.5f),
		glm::vec2(1.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(seen.radiance.x == Catch::Approx(1.0f));
	CHECK(seen.radiance.y == Catch::Approx(0.0f));
	CHECK(seen.transmittance == Catch::Approx(0.0f));
	// From the right the same barrier hides the red cell and the green one shows.
	const RadianceInterval fromRight = traceRadianceInterval(field, glm::vec2(7.5f, 0.5f),
		glm::vec2(-1.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(fromRight.radiance.y == Catch::Approx(1.0f));
	CHECK(fromRight.radiance.x == Catch::Approx(0.0f));
	CHECK(fromRight.transmittance == Catch::Approx(0.0f));
	// A ray that misses the field entirely is vacuum; a zero direction is too.
	const RadianceInterval vacuum = traceRadianceInterval(field, glm::vec2(0.5f, 100.0f),
		glm::vec2(1.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(vacuum.radiance == glm::fvec3(0.0f));
	CHECK(vacuum.transmittance == Catch::Approx(1.0f));
	CHECK(traceRadianceInterval(field, glm::vec2(0.5f), glm::vec2(0.0f), 0.0f, 8.0f, 8u).radiance
		== glm::fvec3(0.0f));
	// A half-opaque cell: its emission is seen in front of its own attenuation.
	FlatlandRadianceField translucent = FlatlandRadianceField::create(4u, 1u, 1.0f);
	translucent.setCell(1u, 0u, glm::fvec3(0.5f), 0.5f);
	const RadianceInterval through = traceRadianceInterval(translucent, glm::vec2(0.5f, 0.5f),
		glm::vec2(1.0f, 0.0f), 0.0f, 4.0f, 4u);
	CHECK(through.radiance.x == Catch::Approx(0.5f));
	CHECK(through.transmittance == Catch::Approx(0.5f));
	// Sampling outside the field is vacuum; setCell clamps opacity and ignores bad cells.
	CHECK(field.emissionAt(glm::vec2(2.5f, 0.5f)).x == Catch::Approx(1.0f));
	CHECK(field.emissionAt(glm::vec2(-1.0f, 0.5f)) == glm::fvec3(0.0f));
	CHECK(field.opacityAt(glm::vec2(3.5f, 0.5f)) == Catch::Approx(1.0f));
	CHECK(field.opacityAt(glm::vec2(0.5f, 99.0f)) == Catch::Approx(0.0f));
	field.setCell(2u, 0u, glm::fvec3(1.0f), 5.0f);
	CHECK(field.opacityAt(glm::vec2(2.5f, 0.5f)) == Catch::Approx(1.0f));
	field.setCell(99u, 99u, glm::fvec3(1.0f), 1.0f);
	CHECK(field.extent() == glm::vec2(8.0f, 1.0f));
}

TEST_CASE("A radiance cascade chain traces level 0 and derives the rest by shifting", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	FlatlandRadianceField field = FlatlandRadianceField::create(32u, 32u, 1.0f);
	// A uniformly emissive, non-opaque field: every direction sees the same emission per cell, so
	// the trace has a closed form - the chain is checked against it rather than against itself.
	for (std::uint32_t y = 0; y < field.height; ++y) {
		for (std::uint32_t x = 0; x < field.width; ++x) {
			field.setCell(x, y, glm::fvec3(0.25f), 0.0f);
		}
	}
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 4;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const RadianceCascadeChain chain = buildRadianceCascadeChain(field, settings);
	REQUIRE(chain.ladder.size() == 3u);
	REQUIRE(chain.levels.size() == 3u);
	// Level 0: 4 probes per axis (32/8) x 4 directions. A 4-unit span with 4 steps samples four
	// cells; the probe at (4, 4) looking along +x stays inside the field, so it reads 4 * 0.25.
	const std::vector<RadianceInterval>& level0 = chain.levels[0];
	REQUIRE(level0.size() == 16u * 4u);
	const RadianceInterval traced = level0[(1u * 4u + 0u) * 4u + 0u];
	CHECK(traced.radiance.x == Catch::Approx(1.0f));
	CHECK(traced.transmittance == Catch::Approx(1.0f));
	// Every direction sees the same cells of a uniform field: the fan agrees.
	for (std::uint32_t k = 0; k < 4u; ++k) {
		CHECK(level0[(1u * 4u + 0u) * 4u + k].radiance.x == Catch::Approx(1.0f));
	}
	// Higher levels are derived (no second trace): the shifted sample of a uniform, unoccluded
	// field is the same interval again, and each level quarters its probes.
	REQUIRE(chain.levels[1].size() == 2u * 2u * 8u);
	CHECK(chain.ladder[1].probesX == 2u);
	CHECK(chain.ladder[2].probesX == 1u);
	for (const RadianceInterval& interval : chain.levels[1]) {
		CHECK(interval.radiance.x == Catch::Approx(1.0f));
		CHECK(interval.transmittance == Catch::Approx(1.0f));
	}
	// The read-out merges every level: three levels of 1.0 each = 3.0 along one direction, and
	// the diffuse fan averages to the same value in a uniform field.
	const RadianceInterval merged = mergeRadianceCascades(chain, glm::vec2(4.0f, 4.0f), 0.0f);
	CHECK(merged.radiance.x == Catch::Approx(3.0f));
	CHECK(merged.transmittance == Catch::Approx(1.0f));
	const glm::fvec3 diffuse = diffuseRadiance(chain, glm::vec2(4.0f, 4.0f));
	CHECK(diffuse.x == Catch::Approx(3.0f));
	CHECK(diffuse.y == Catch::Approx(diffuse.x));

	// An opaque wall between the probe and the far cells cuts both the radiance and the
	// transmittance, and the coarser cascades see it too because they derive from the finer one.
	FlatlandRadianceField walled = FlatlandRadianceField::create(32u, 32u, 1.0f);
	for (std::uint32_t x = 0; x < walled.width; ++x) {
		walled.setCell(x, 4u, glm::fvec3(0.0f), 1.0f);
	}
	const RadianceCascadeChain occluded = buildRadianceCascadeChain(walled, settings);
	const RadianceInterval behind = occluded.levels[0][(0u * 4u + 0u) * 4u + 1u]; // probe (4,4), +y
	CHECK(behind.transmittance == Catch::Approx(0.0f));
	// Integrating the merged chain at that probe sees no emission from the empty half.
	CHECK(diffuseRadiance(occluded, glm::vec2(4.0f, 4.0f)).x == Catch::Approx(0.0f));

	// Sampling out of range is vacuum; clamping keeps an off-grid position finite.
	CHECK(sampleRadianceCascade(chain, 9u, glm::vec2(1.0f), 0.0f).transmittance
		== Catch::Approx(1.0f));
	CHECK(sampleRadianceCascade(chain, 0u, glm::vec2(1.0f), 0.0f).radiance.x
		== Catch::Approx(1.0f));
	CHECK(sampleRadianceCascade(chain, 0u, glm::vec2(10000.0f), 1.0f).radiance.x
		== Catch::Approx(1.0f));
	// An empty settings chain builds nothing and reads vacuum.
	RadianceCascadeSettings none;
	none.cascadeCount = 0;
	const RadianceCascadeChain empty = buildRadianceCascadeChain(field, none);
	CHECK(empty.levels.empty());
	CHECK(diffuseRadiance(empty, glm::vec2(20.0f)) == glm::fvec3(0.0f));
}

TEST_CASE("The radiance cascade pass records one dispatch per cascade", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	FlatlandRadianceField field = FlatlandRadianceField::create(32u, 32u, 1.0f);
	field.setCell(4u, 4u, glm::fvec3(1.0f), 0.0f);
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 4;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	RadianceCascadePass pass = RadianceCascadePass::create(factory, field, settings);
	REQUIRE(pass.isValid());
	CHECK(pass.cascadeCount() == 3u);
	const RadianceCascadeBudget budget = radianceCascadeBudget(pass.ladder());
	CHECK(pass.cascadeTexels() == budget.totalTexels);
	CHECK(pass.cascadeBuffer() != 0);
	const std::size_t before = writeOps(commands).size();
	pass.record(commands);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(ops.size() > before);
	// Three dispatches; each binds the pipeline, the three storage buffers and dispatches once.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 9u);
	// The first dispatch covers cascade 0's texels, 4 x 4 probes x 4 directions = 64 -> one group.
	const auto firstDispatch = std::find_if(ops.begin() + static_cast<std::ptrdiff_t>(before),
		ops.end(), [](const Kld::GfxOp& op) {
			return op.opcode == Kld::Opcode::DispatchCompute;
		});
	REQUIRE(firstDispatch != ops.end());
	CHECK(firstDispatch->opt.opDispatchCompute.groupCountX == 1u);
	// Degenerate inputs are refused, not silently accepted.
	FlatlandRadianceField emptyField;
	CHECK_THROWS_AS(RadianceCascadePass::create(factory, emptyField, settings),
		std::invalid_argument);
	RadianceCascadeSettings noCascade = settings;
	noCascade.cascadeCount = 0u;
	CHECK_THROWS_AS(RadianceCascadePass::create(factory, field, noCascade),
		std::invalid_argument);
}

TEST_CASE("The cascade angular grid is the tree's cube-map convention", "[gi][cascades][ibl]")
{
	using namespace Lotte::Material;
	// The six axes are the six face centres, in the +X,-X,+Y,-Y,+Z,-Z order `CubemapImage` uses.
	const glm::vec3 axes[6] = {
		glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, -1.0f)
	};
	for (std::uint32_t face = 0; face < 6u; ++face) {
		std::uint32_t mapped = 99u;
		glm::fvec2 uv(0.0f);
		cubemapFaceUv(axes[face], mapped, uv);
		CHECK(mapped == face);
		CHECK(uv.x == Catch::Approx(0.5f));
		CHECK(uv.y == Catch::Approx(0.5f));
		// The inverse puts the face centre back on the axis.
		const glm::vec3 back = cubemapFaceDirection(face, glm::fvec2(0.5f, 0.5f));
		CHECK(back.x == Catch::Approx(axes[face].x).margin(1e-5f));
		CHECK(back.y == Catch::Approx(axes[face].y).margin(1e-5f));
		CHECK(back.z == Catch::Approx(axes[face].z).margin(1e-5f));
	}
	// A round trip over a spread of directions stays on the unit sphere and maps back.
	for (const glm::vec3& direction : { glm::vec3(1.0f, 0.5f, -0.25f),
					    glm::vec3(-0.3f, -1.0f, 0.7f),
					    glm::vec3(0.2f, 0.4f, -1.0f),
					    glm::vec3(-0.6f, 0.2f, -0.9f) }) {
		std::uint32_t face = 0u;
		glm::fvec2 uv(0.0f);
		cubemapFaceUv(direction, face, uv);
		CHECK(face < 6u);
		CHECK(uv.x >= 0.0f);
		CHECK(uv.x <= 1.0f);
		CHECK(uv.y >= 0.0f);
		CHECK(uv.y <= 1.0f);
		const glm::vec3 back = cubemapFaceDirection(face, uv);
		const glm::vec3 unit = glm::normalize(direction);
		CHECK(glm::length(back) == Catch::Approx(1.0f));
		CHECK(glm::dot(back, unit) == Catch::Approx(1.0f).margin(1e-5f));
	}
	// A zero direction has no face; it maps to the `+Z` centre rather than escaping uninitialised.
	std::uint32_t zeroFace = 99u;
	glm::fvec2 zeroUv(0.0f);
	cubemapFaceUv(glm::vec3(0.0f), zeroFace, zeroUv);
	CHECK(zeroFace == 4u);
	CHECK(zeroUv.x == Catch::Approx(0.5f));
	CHECK(zeroUv.y == Catch::Approx(0.5f));
}

TEST_CASE("A volume cascade ladder eighths its probes and quadruples the direction grid",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	settings.angularGrowth = 2.0f;
	const std::vector<RadianceCascadeLevel> ladder =
		radianceCascadeLadder(settings, 64u, 64u, 64u);
	REQUIRE(ladder.size() == 3u);
	CHECK(ladder[0].domain == RadianceCascadeDomain::Volume);
	// Probes: 64/8 = 8 per axis, then 4, then 2 - one eighth per level.
	CHECK(ladder[0].probesX == 8u);
	CHECK(ladder[0].probesY == 8u);
	CHECK(ladder[0].probesZ == 8u);
	CHECK(ladder[1].probesX == 4u);
	CHECK(ladder[1].probesZ == 4u);
	CHECK(ladder[2].probesX == 2u);
	CHECK(ladder[2].probesZ == 2u);
	// Angular: the face edge doubles, so a probe's cube map quadruples: 6*2^2, 6*4^2, 6*8^2.
	CHECK(ladder[0].angularCount == 2u);
	CHECK(ladder[1].angularCount == 4u);
	CHECK(ladder[2].angularCount == 8u);
	CHECK(ladder[0].directionsPerProbe() == 24u);
	CHECK(ladder[1].directionsPerProbe() == 96u);
	CHECK(ladder[2].directionsPerProbe() == 384u);
	CHECK(ladder[0].probes() == 512u);
	CHECK(ladder[0].texels() == 512u * 24u);
	CHECK(ladder[1].texels() == 64u * 96u);
	CHECK(ladder[2].texels() == 8u * 384u);
	// The ranges are the same doubling ladder as the flatland domain: 4, 8, 16.
	CHECK(ladder[0].rangeEnd == Catch::Approx(4.0f));
	CHECK(ladder[1].rangeStart == Catch::Approx(4.0f));
	CHECK(ladder[1].rangeEnd == Catch::Approx(12.0f));
	CHECK(ladder[2].rangeStart == Catch::Approx(12.0f));
	CHECK(ladder[2].rangeEnd == Catch::Approx(28.0f));

	// The paper's 3D bound: probes eighth while the angular grid quadruples, so M_i ~ M_0 / 2^i.
	const RadianceCascadeBudget budget = radianceCascadeBudget(ladder);
	CHECK(budget.texels0 == 512u * 24u);
	CHECK(budget.totalTexels == 12288u + 6144u + 3072u);
	CHECK(budget.ratio == Catch::Approx(1.75f));
	CHECK(budget.withinMemoryBound);
	// Growth 4 turns the per-level cost into M_0 * 2^i: the bound breaks and is reported.
	settings.angularGrowth = 4.0f;
	settings.cascadeCount = 4;
	const RadianceCascadeBudget runaway = radianceCascadeBudget(
		radianceCascadeLadder(settings, 64u, 64u, 64u));
	CHECK(runaway.texels0 == 512u * 24u);
	CHECK(runaway.totalTexels == 12288u * (1u + 2u + 4u + 8u));
	CHECK_FALSE(runaway.withinMemoryBound);
	// A flatland ladder keeps `probesZ == 1` and the fan's `angularCount` directions whatever the
	// depth argument says.
	settings.domain = RadianceCascadeDomain::Flatland;
	settings.angularGrowth = 2.0f;
	settings.cascadeCount = 2;
	const std::vector<RadianceCascadeLevel> flat =
		radianceCascadeLadder(settings, 64u, 64u, 64u);
	REQUIRE(flat.size() == 2u);
	CHECK(flat[0].probesZ == 1u);
	CHECK(flat[0].probes() == 64u);
	CHECK(flat[0].directionsPerProbe() == 2u);
	CHECK(flat[0].texels() == 128u);
}

TEST_CASE("A voxel trace accumulates emission in front of the voxel's opacity", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	VoxelRadianceField field = VoxelRadianceField::create(8u, 1u, 1u, 1.0f);
	// Voxel 2 emits, voxel 3 is opaque, voxel 4 emits behind the barrier.
	field.setCell(2u, 0u, 0u, glm::fvec3(1.0f, 0.0f, 0.0f), 0.0f);
	field.setCell(3u, 0u, 0u, glm::fvec3(0.0f), 1.0f);
	field.setCell(4u, 0u, 0u, glm::fvec3(0.0f, 1.0f, 0.0f), 0.0f);
	const RadianceInterval seen = traceRadianceInterval(field, glm::vec3(0.5f, 0.5f, 0.5f),
		glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(seen.radiance.x == Catch::Approx(1.0f));
	CHECK(seen.radiance.y == Catch::Approx(0.0f));
	CHECK(seen.transmittance == Catch::Approx(0.0f));
	// From the far side the barrier hides the red voxel and the green one shows.
	const RadianceInterval fromRight = traceRadianceInterval(field, glm::vec3(7.5f, 0.5f, 0.5f),
		glm::vec3(-1.0f, 0.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(fromRight.radiance.y == Catch::Approx(1.0f));
	CHECK(fromRight.radiance.x == Catch::Approx(0.0f));
	CHECK(fromRight.transmittance == Catch::Approx(0.0f));
	// Off the volume is vacuum; a zero direction is too.
	const RadianceInterval vacuum = traceRadianceInterval(field, glm::vec3(0.5f, 100.0f, 0.5f),
		glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(vacuum.radiance == glm::fvec3(0.0f));
	CHECK(vacuum.transmittance == Catch::Approx(1.0f));
	CHECK(traceRadianceInterval(field, glm::vec3(0.5f), glm::vec3(0.0f), 0.0f, 8.0f, 8u).radiance
		== glm::fvec3(0.0f));
	// A short ray inside the emitters, along the volume's thin axis, still sees the red voxel.
	const RadianceInterval inLayer = traceRadianceInterval(field,
		glm::vec3(2.5f, 0.5f, 0.5f), glm::vec3(0.0f, 0.0f, 1.0f), 0.0f, 0.5f, 1u);
	CHECK(inLayer.radiance.x == Catch::Approx(1.0f));
	// Sampling outside the volume is vacuum; setCell clamps opacity and ignores bad voxels.
	CHECK(field.emissionAt(glm::vec3(2.5f, 0.5f, 0.5f)).x == Catch::Approx(1.0f));
	CHECK(field.emissionAt(glm::vec3(-1.0f, 0.5f, 0.5f)) == glm::fvec3(0.0f));
	CHECK(field.emissionAt(glm::vec3(2.5f, 0.5f, 1.5f)) == glm::fvec3(0.0f));
	CHECK(field.opacityAt(glm::vec3(3.5f, 0.5f, 0.5f)) == Catch::Approx(1.0f));
	CHECK(field.opacityAt(glm::vec3(0.5f, 0.5f, 99.0f)) == Catch::Approx(0.0f));
	field.setCell(2u, 0u, 0u, glm::fvec3(1.0f), 5.0f);
	CHECK(field.opacityAt(glm::vec3(2.5f, 0.5f, 0.5f)) == Catch::Approx(1.0f));
	field.setCell(99u, 99u, 99u, glm::fvec3(1.0f), 1.0f);
	CHECK(field.extent() == glm::vec3(8.0f, 1.0f, 1.0f));
}

TEST_CASE("A volume cascade chain traces level 0 and derives the rest by shifting",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	VoxelRadianceField field = VoxelRadianceField::create(64u, 64u, 64u, 1.0f);
	// A uniformly emissive volume: every cube-map texel of every probe sees the same voxels, so
	// the chain has a closed form - `steps * emission` per level.
	for (std::uint32_t z = 0; z < field.depth; ++z) {
		for (std::uint32_t y = 0; y < field.height; ++y) {
			for (std::uint32_t x = 0; x < field.width; ++x) {
				field.setCell(x, y, z, glm::fvec3(0.25f), 0.0f);
			}
		}
	}
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const RadianceCascadeChain chain = buildRadianceCascadeChain(field, settings);
	REQUIRE(chain.ladder.size() == 3u);
	REQUIRE(chain.levels.size() == 3u);
	CHECK(chain.ladder[0].domain == RadianceCascadeDomain::Volume);
	// Level 0: 8^3 probes x 24 cube-map texels. With two trace steps over a 4-unit span both
	// samples land inside the volume, so every texel reads `2 * 0.25`.
	REQUIRE(chain.levels[0].size() == 512u * 24u);
	for (const RadianceInterval& interval : chain.levels[0]) {
		CHECK(interval.radiance.x == Catch::Approx(0.5f));
		CHECK(interval.transmittance == Catch::Approx(1.0f));
	}
	// Higher levels are derived: the shifted trilinear/bilinear sample of a uniform field is the
	// same interval again, on quarter the probes with the face edge doubled.
	REQUIRE(chain.levels[1].size() == 64u * 96u);
	REQUIRE(chain.levels[2].size() == 8u * 384u);
	for (const RadianceInterval& interval : chain.levels[2]) {
		CHECK(interval.radiance.x == Catch::Approx(0.5f));
		CHECK(interval.transmittance == Catch::Approx(1.0f));
	}
	// The read-out merges every level: three levels of 0.5 = 1.5 along one direction, and the
	// six-axis diffuse mean agrees.
	const glm::vec3 probeAt(4.0f, 4.0f, 4.0f);
	const RadianceInterval merged =
		mergeRadianceCascades(chain, probeAt, glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(merged.radiance.x == Catch::Approx(1.5f));
	CHECK(merged.transmittance == Catch::Approx(1.0f));
	const glm::fvec3 diffuse = diffuseRadiance(chain, probeAt);
	CHECK(diffuse.x == Catch::Approx(1.5f));
	CHECK(diffuse.y == Catch::Approx(diffuse.x));

	// An opaque slab cuts the probes whose trace lands in it, and the derived levels inherit the
	// cut because they sample the traced level.
	VoxelRadianceField slabbed = VoxelRadianceField::create(64u, 64u, 64u, 1.0f);
	for (std::uint32_t z = 0; z < slabbed.depth; ++z) {
		for (std::uint32_t y = 0; y < slabbed.height; ++y) {
			for (std::uint32_t x = 0; x < slabbed.width; ++x) {
				const bool inside = x >= 4u && x < 8u;
				slabbed.setCell(x, y, z, inside ? glm::fvec3(0.0f) : glm::fvec3(0.25f),
						inside ? 1.0f : 0.0f);
			}
		}
	}
	const RadianceCascadeChain blocked = buildRadianceCascadeChain(slabbed, settings);
	// Probe (4, 4, 4) is probe index 0; face 0 is the +X face, so its texels look into the slab.
	CHECK(blocked.levels[0][0u].transmittance == Catch::Approx(0.0f));
	CHECK(blocked.levels[0][0u].radiance.x == Catch::Approx(0.0f));
	// Face 1 (-X) looks out of the slab: two vacuum samples of 0.25 each, no occlusion.
	CHECK(blocked.levels[0][4u].transmittance == Catch::Approx(1.0f));
	CHECK(blocked.levels[0][4u].radiance.x == Catch::Approx(0.5f));

	// Sampling out of range is vacuum; clamping keeps an off-grid position finite.
	CHECK(sampleRadianceCascade(chain, 9u, probeAt, glm::vec3(1.0f, 0.0f, 0.0f)).transmittance
		== Catch::Approx(1.0f));
	CHECK(sampleRadianceCascade(chain, 0u, probeAt, glm::vec3(1.0f, 0.0f, 0.0f)).radiance.x
		== Catch::Approx(0.5f));
	CHECK(sampleRadianceCascade(chain, 0u, glm::vec3(10000.0f), glm::vec3(1.0f, 0.0f, 0.0f))
		.radiance.x == Catch::Approx(0.5f));
	CHECK(sampleRadianceCascade(chain, 0u, probeAt, glm::vec3(0.0f)).radiance.x
		== Catch::Approx(0.0f));
	// An empty settings chain builds nothing and reads vacuum.
	RadianceCascadeSettings none;
	none.cascadeCount = 0u;
	const RadianceCascadeChain empty = buildRadianceCascadeChain(field, none);
	CHECK(empty.levels.empty());
	CHECK(diffuseRadiance(empty, probeAt) == glm::fvec3(0.0f));
}

TEST_CASE("The volume cascade pass records one dispatch per cascade", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	VoxelRadianceField field = VoxelRadianceField::create(32u, 32u, 32u, 1.0f);
	field.setCell(4u, 4u, 4u, glm::fvec3(1.0f), 0.0f);
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	RadianceCascadePass pass = RadianceCascadePass::create(factory, field, settings);
	REQUIRE(pass.isValid());
	CHECK(pass.cascadeCount() == 3u);
	CHECK(pass.ladder()[0].domain == RadianceCascadeDomain::Volume);
	const RadianceCascadeBudget budget = radianceCascadeBudget(pass.ladder());
	CHECK(pass.cascadeTexels() == budget.totalTexels);
	CHECK(pass.cascadeBuffer() != 0);
	const std::vector<Kld::GfxOp> created = writeOps(commands);
	bool namedVolume = false;
	for (const Kld::GfxOp& op : created) {
		if (op.opcode == Kld::Opcode::CreateComputePipeline
		    && op.opt.opCreateComputePipeline.name != nullptr
		    && std::string(op.opt.opCreateComputePipeline.name) == "LotteRadianceCascade3D") {
			namedVolume = true;
		}
	}
	CHECK(namedVolume);
	const std::size_t before = created.size();
	pass.record(commands);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(ops.size() > before);
	// Three dispatches; each binds the pipeline, the three storage buffers and dispatches once.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 9u);
	// Cascade 0 is 4^3 probes x 24 cube-map texels = 1536 invocations -> 24 groups of 64.
	const auto firstDispatch = std::find_if(ops.begin() + static_cast<std::ptrdiff_t>(before),
		ops.end(), [](const Kld::GfxOp& op) {
			return op.opcode == Kld::Opcode::DispatchCompute;
		});
	REQUIRE(firstDispatch != ops.end());
	CHECK(firstDispatch->opt.opDispatchCompute.groupCountX == 24u);
	// Degenerate inputs are refused, not silently accepted.
	VoxelRadianceField emptyVolume;
	CHECK_THROWS_AS(RadianceCascadePass::create(factory, emptyVolume, settings),
		std::invalid_argument);
	RadianceCascadeSettings noCascade = settings;
	noCascade.cascadeCount = 0u;
	CHECK_THROWS_AS(RadianceCascadePass::create(factory, field, noCascade),
		std::invalid_argument);
}

TEST_CASE("A volume level samples trilinearly and picks the face the direction names",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// A hand-built 2 x 2 x 2 level: probe value = `0.1 * face + z`, so the direction decides the
	// face and the position decides the trilinear weights. `angularCount == 1` puts the single
	// texel of each face on that face's centre - the six axes.
	RadianceCascadeChain chain;
	chain.settings.domain = RadianceCascadeDomain::Volume;
	RadianceCascadeLevel level;
	level.domain = RadianceCascadeDomain::Volume;
	level.angularCount = 1u;
	level.probeSpacing = 1.0f;
	level.rangeEnd = 1.0f;
	level.probesX = 2u;
	level.probesY = 2u;
	level.probesZ = 2u;
	chain.ladder.push_back(level);
	std::vector<RadianceInterval> grid(2u * 2u * 2u * 6u);
	for (std::uint32_t z = 0; z < 2u; ++z) {
		for (std::uint32_t y = 0; y < 2u; ++y) {
			for (std::uint32_t x = 0; x < 2u; ++x) {
				const std::size_t probe = (static_cast<std::size_t>(z) * 2u + y) * 2u + x;
				for (std::uint32_t face = 0; face < 6u; ++face) {
					grid[probe * 6u + face] = RadianceInterval {
						glm::fvec3(0.1f * static_cast<float>(face)
							   + static_cast<float>(z)),
						1.0f };
				}
			}
		}
	}
	chain.levels.push_back(std::move(grid));
	// Probe centres are at (i + 0.5) * 1: the +X face centre of probe (0,0,0) is 0.0, and the
	// lattice's middle - one cell further along each axis - is the average of the z=0 and z=1
	// probes at that face (0.5 for value = z).
	const RadianceInterval low = sampleRadianceCascade(chain, 0u, glm::vec3(0.5f),
		glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(low.radiance.x == Catch::Approx(0.0f));
	const RadianceInterval high = sampleRadianceCascade(chain, 0u, glm::vec3(1.5f),
		glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(high.radiance.x == Catch::Approx(1.0f));
	const RadianceInterval middle = sampleRadianceCascade(chain, 0u, glm::vec3(1.0f),
		glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(middle.radiance.x == Catch::Approx(0.5f));
	// Same point, the -Z face: `0.1 * 5 + z` averaged over z -> 1.0.
	const RadianceInterval back = sampleRadianceCascade(chain, 0u, glm::vec3(1.0f),
		glm::vec3(0.0f, 0.0f, -1.0f));
	CHECK(back.radiance.x == Catch::Approx(1.0f));
	// A point inside the lower z slab keeps z = 0 on the +X face.
	const RadianceInterval slab = sampleRadianceCascade(chain, 0u, glm::vec3(1.0f, 1.0f, 0.5f),
		glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(slab.radiance.x == Catch::Approx(0.0f));
}

TEST_CASE("The specular read-out merges the cascade prefix the cone admits", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// Texel angles: the flatland fan wraps the whole turn, a cube face spans pi/2 across its edge.
	RadianceCascadeLevel fan;
	fan.domain = RadianceCascadeDomain::Flatland;
	fan.angularCount = 4u;
	CHECK(radianceCascadeTexelAngle(fan) == Catch::Approx(6.2831853f / 4.0f));
	RadianceCascadeLevel face;
	face.domain = RadianceCascadeDomain::Volume;
	face.angularCount = 4u;
	CHECK(radianceCascadeTexelAngle(face) == Catch::Approx(1.5707963f / 4.0f));

	// A hand-built 3-level chain where every level's texels hold their own constant: with
	// transmittance 1 a prefix merge is an arithmetic series, so the read-out is exact.
	// Face edges 2, 4, 8 -> texel angles pi/4 (0.785), pi/8 (0.393), pi/16 (0.196).
	RadianceCascadeChain chain;
	chain.settings.domain = RadianceCascadeDomain::Volume;
	for (std::uint32_t index = 0; index < 3u; ++index) {
		RadianceCascadeLevel level;
		level.domain = RadianceCascadeDomain::Volume;
		level.angularCount = 2u << index;
		level.probeSpacing = 1.0f;
		level.rangeStart = index == 0u ? 0.0f : chain.ladder.back().rangeEnd;
		level.rangeEnd = level.rangeStart + static_cast<float>(1u << index);
		level.probesX = 2u;
		level.probesY = 2u;
		level.probesZ = 2u;
		chain.ladder.push_back(level);
		chain.levels.push_back(std::vector<RadianceInterval>(level.texels(),
			RadianceInterval { glm::fvec3(static_cast<float>(index) + 1.0f), 1.0f }));
	}
	// A cone narrower than the finest texel is resolved by no cascade: the whole ladder.
	CHECK(radianceCascadeConeLevel(chain, 0.1f) == 2u);
	CHECK(radianceCascadeConeLevel(chain, 0.0f) == 2u);
	// From here the coarsest cascade that still fits the cone wins.
	CHECK(radianceCascadeConeLevel(chain, 0.2f) == 2u);
	CHECK(radianceCascadeConeLevel(chain, 0.4f) == 1u);
	CHECK(radianceCascadeConeLevel(chain, 0.8f) == 0u);
	CHECK(radianceCascadeConeLevel(chain, 3.0f) == 0u);
	CHECK(radianceCascadeConeLevel(chain, 9.0f) == 0u);

	const glm::vec3 at(0.5f, 0.5f, 0.5f);
	const glm::vec3 alongX(1.0f, 0.0f, 0.0f);
	CHECK(specularRadiance(chain, at, alongX, 0.8f).radiance.x == Catch::Approx(1.0f));
	CHECK(specularRadiance(chain, at, alongX, 0.4f).radiance.x == Catch::Approx(3.0f));
	CHECK(specularRadiance(chain, at, alongX, 0.2f).radiance.x == Catch::Approx(6.0f));
	CHECK(specularRadiance(chain, at, alongX, 0.1f).radiance.x == Catch::Approx(6.0f));
	CHECK(specularRadiance(chain, at, alongX, 0.1f).transmittance == Catch::Approx(1.0f));

	// On a real chain the two limits are the read-outs that already existed: an unresolved cone is
	// the full merge, and a cone wider than cascade 0's texel is cascade 0 alone.
	VoxelRadianceField uniform = VoxelRadianceField::create(32u, 32u, 32u, 1.0f);
	for (std::uint32_t z = 0; z < uniform.depth; ++z) {
		for (std::uint32_t y = 0; y < uniform.height; ++y) {
			for (std::uint32_t x = 0; x < uniform.width; ++x) {
				uniform.setCell(x, y, z, glm::fvec3(0.25f), 0.0f);
			}
		}
	}
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const RadianceCascadeChain built = buildRadianceCascadeChain(uniform, settings);
	const glm::vec3 probeAt(4.0f, 4.0f, 4.0f);
	const RadianceInterval merged = mergeRadianceCascades(built, probeAt, alongX);
	const RadianceInterval mirror = specularRadiance(built, probeAt, alongX, 0.0f);
	CHECK(mirror.radiance.x == Catch::Approx(merged.radiance.x));
	CHECK(mirror.radiance.x == Catch::Approx(1.5f));
	const RadianceInterval rough = specularRadiance(built, probeAt, alongX, 1.0f);
	CHECK(rough.radiance.x == Catch::Approx(sampleRadianceCascade(built, 0u, probeAt, alongX)
			.radiance.x));
	CHECK(rough.radiance.x == Catch::Approx(0.5f));

	// The flatland read-out is the same rule over the fan: an empty chain reads vacuum.
	RadianceCascadeChain empty;
	CHECK(radianceCascadeConeLevel(empty, 0.5f) == 0u);
	CHECK(specularRadiance(empty, glm::vec2(0.5f), 0.0f, 0.5f).radiance == glm::fvec3(0.0f));
	CHECK(specularRadiance(empty, glm::vec3(0.5f), alongX, 0.5f).transmittance
		== Catch::Approx(1.0f));
}

TEST_CASE("A volume produced from scene boxes matches a hand-built field", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// 16 x 8 x 4 world box, 2-unit voxels: 8 x 4 x 2 voxels whose centres sit at 1, 3, 5, ...
	RadianceVolumeSource emitter;
	emitter.bounds.minimum = glm::vec3(0.0f);
	emitter.bounds.maximum = glm::vec3(4.0f, 8.0f, 4.0f);
	emitter.emission = glm::vec3(1.0f, 0.0f, 0.0f);
	emitter.opacity = 1.0f;
	RadianceVolumeSource glow;
	glow.bounds.minimum = glm::vec3(2.0f, 0.0f, 0.0f);
	glow.bounds.maximum = glm::vec3(8.0f, 4.0f, 4.0f);
	glow.emission = glm::vec3(0.0f, 0.5f, 0.0f);
	glow.opacity = 0.5f;
	RadianceVolumeSource outside;
	outside.bounds.minimum = glm::vec3(100.0f);
	outside.bounds.maximum = glm::vec3(110.0f);
	outside.emission = glm::vec3(1.0f);
	outside.opacity = 1.0f;
	RadianceVolumeSource emptyBox;
	const std::vector<RadianceVolumeSource> sources { emitter, glow, outside, emptyBox };
	const VoxelRadianceField field = voxeliseRadianceVolume(glm::vec3(16.0f, 8.0f, 4.0f), 2.0f,
			sources);
	REQUIRE(field.width == 8u);
	REQUIRE(field.height == 4u);
	REQUIRE(field.depth == 2u);
	CHECK(field.cellSize == Catch::Approx(2.0f));
	// Voxel (1, 0, 0) - centre (3, 1, 1) - is inside both boxes: emissions add, the strongest
	// occluder wins.
	CHECK(field.emissionAt(glm::vec3(3.0f, 1.0f, 1.0f)).x == Catch::Approx(1.0f));
	CHECK(field.emissionAt(glm::vec3(3.0f, 1.0f, 1.0f)).y == Catch::Approx(0.5f));
	CHECK(field.opacityAt(glm::vec3(3.0f, 1.0f, 1.0f)) == Catch::Approx(1.0f));
	// Voxel (2, 0, 0) - centre (5, 1, 1) - is only in the glow box.
	CHECK(field.emissionAt(glm::vec3(5.0f, 1.0f, 1.0f)).x == Catch::Approx(0.0f));
	CHECK(field.emissionAt(glm::vec3(5.0f, 1.0f, 1.0f)).y == Catch::Approx(0.5f));
	CHECK(field.opacityAt(glm::vec3(5.0f, 1.0f, 1.0f)) == Catch::Approx(0.5f));
	// Outside every box is vacuum - the missing and the far-away box contributed nothing.
	CHECK(field.emissionAt(glm::vec3(15.0f, 7.0f, 3.0f)) == glm::fvec3(0.0f));
	CHECK(field.opacityAt(glm::vec3(15.0f, 7.0f, 3.0f)) == Catch::Approx(0.0f));

	// A repeated box on the same voxels sums the emission before the trace sees it.
	const std::vector<RadianceVolumeSource> twice { emitter, emitter };
	const VoxelRadianceField doubled = voxeliseRadianceVolume(glm::vec3(16.0f, 8.0f, 4.0f), 2.0f,
			twice);
	CHECK(doubled.emissionAt(glm::vec3(1.0f, 1.0f, 1.0f)).x == Catch::Approx(2.0f));

	// Degenerate inputs: an empty extent yields no field.
	const VoxelRadianceField none = voxeliseRadianceVolume(glm::vec3(0.0f), 2.0f, {});
	CHECK(none.width == 0u);
	// No sources is a vacuum field of the right size.
	const VoxelRadianceField vacuum = voxeliseRadianceVolume(glm::vec3(4.0f, 4.0f, 4.0f), 2.0f, {});
	CHECK(vacuum.width == 2u);
	CHECK(vacuum.emissionAt(glm::vec3(1.0f, 1.0f, 1.0f)) == glm::fvec3(0.0f));

	// The volume producer feeds the 2D tier too: a z layer is a flatland field.
	const FlatlandRadianceField slice = flatlandRadianceFieldAt(field, 1u);
	REQUIRE(slice.width == 8u);
	REQUIRE(slice.height == 4u);
	CHECK(slice.cellSize == Catch::Approx(2.0f));
	CHECK(slice.emissionAt(glm::vec2(3.0f, 1.0f)).x == Catch::Approx(1.0f));
	CHECK(slice.emissionAt(glm::vec2(3.0f, 1.0f)).y == Catch::Approx(0.5f));
	CHECK(slice.opacityAt(glm::vec2(5.0f, 1.0f)) == Catch::Approx(0.5f));
	CHECK(flatlandRadianceFieldAt(field, 2u).width == 0u);

	// The produced field traces the way a hand-built one does: the opaque box blocks the ray.
	const RadianceInterval throughEmitter = traceRadianceInterval(field,
		glm::vec3(1.0f, 1.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, 8.0f, 8u);
	CHECK(throughEmitter.radiance.x > 0.0f);
	CHECK(throughEmitter.transmittance == Catch::Approx(0.0f));
}

TEST_CASE("A temporal blend mixes the previous chain and keeps the newest when shapes differ",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	const auto makeChain = [](float value) {
		RadianceCascadeChain chain;
		chain.settings.domain = RadianceCascadeDomain::Volume;
		RadianceCascadeLevel level;
		level.domain = RadianceCascadeDomain::Volume;
		level.angularCount = 1u;
		level.probeSpacing = 1.0f;
		level.rangeEnd = 1.0f;
		level.probesX = 2u;
		level.probesY = 2u;
		level.probesZ = 2u;
		chain.ladder.push_back(level);
		chain.levels.push_back(std::vector<RadianceInterval>(level.texels(),
			RadianceInterval { glm::fvec3(value), value }));
		return chain;
	};
	const RadianceCascadeChain previous = makeChain(0.25f);
	const RadianceCascadeChain current = makeChain(0.75f);
	const glm::vec3 at(0.5f, 0.5f, 0.5f);
	const glm::vec3 alongX(1.0f, 0.0f, 0.0f);

	// alpha 1 is the current frame untouched; alpha 0 is the history.
	CHECK(blendRadianceCascades(previous, current, 1.0f).levels[0][0].radiance.x
		== Catch::Approx(0.75f));
	CHECK(blendRadianceCascades(previous, current, 0.0f).levels[0][0].radiance.x
		== Catch::Approx(0.25f));
	// A half blend is the midpoint, for radiance and transmittance both.
	const RadianceCascadeChain half = blendRadianceCascades(previous, current, 0.5f);
	CHECK(half.levels[0][0].radiance.x == Catch::Approx(0.5f));
	CHECK(half.levels[0][0].transmittance == Catch::Approx(0.5f));
	CHECK(half.ladder.size() == 1u);
	// The blended chain answers the read-outs: the merged radiance sits between the two frames.
	CHECK(mergeRadianceCascades(half, at, alongX).radiance.x == Catch::Approx(0.5f));
	// A history of a different shape is not blended: the current frame is kept.
	RadianceCascadeChain grown = makeChain(0.75f);
	grown.levels[0].resize(grown.levels[0].size() * 2u);
	const RadianceCascadeChain kept = blendRadianceCascades(grown, current, 0.5f);
	REQUIRE(kept.levels[0].size() == current.levels[0].size());
	CHECK(kept.levels[0][0].radiance.x == Catch::Approx(0.75f));
}

TEST_CASE("The cascade cost model counts the trace, the derives and the traffic", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// Flatland: 32 x 32 cells, 3 cascades, Q0 4, dp 8, span 4.
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 4;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const std::vector<RadianceCascadeLevel> flat = radianceCascadeLadder(settings, 32u, 32u);
	// Texels: 4x4 probes x 4 dirs = 64, then 2x2 x 8 = 32, then 1x1 x 16 = 16.
	const RadianceCascadeCost flatCost = radianceCascadeCost(flat, settings, 32u * 32u);
	CHECK(flatCost.dispatches == 3u);
	CHECK(flatCost.traceInvocations == 64u);
	CHECK(flatCost.deriveInvocations == 48u);
	CHECK(flatCost.traceSamples == 64u * 4u);
	CHECK(flatCost.deriveReads == 48u * 8u);
	CHECK(flatCost.intervalWrites == 112u);
	CHECK(flatCost.cascadeBytes == 112u * 16u);
	CHECK(flatCost.fieldBytes == 32u * 32u * 16u);
	CHECK(flatCost.trafficBytes == 112u * 16u + 256u * 16u + 384u * 16u);

	// Volume: 64^3 voxels, 3 cascades, Q0 2 (24 cube-map texels per probe), dp 8, span 4.
	RadianceCascadeSettings volume = settings;
	volume.domain = RadianceCascadeDomain::Volume;
	volume.angularCount = 2;
	const std::vector<RadianceCascadeLevel> cubes = radianceCascadeLadder(volume, 64u, 64u, 64u);
	const RadianceCascadeCost volumeCost = radianceCascadeCost(cubes, volume, 64u * 64u * 64u);
	CHECK(volumeCost.dispatches == 3u);
	CHECK(volumeCost.traceInvocations == 12288u);
	CHECK(volumeCost.deriveInvocations == 6144u + 3072u);
	CHECK(volumeCost.traceSamples == 12288u * 2u);
	// A derived volume texel reads 8 probes x 4 face texels = 32 intervals.
	CHECK(volumeCost.deriveReads == (6144u + 3072u) * 32u);
	CHECK(volumeCost.intervalWrites == 12288u + 6144u + 3072u);
	CHECK(volumeCost.cascadeBytes == 21504u * 16u);
	CHECK(volumeCost.fieldBytes == 64u * 64u * 64u * 16u);
	CHECK(volumeCost.trafficBytes == 21504u * 16u + 24576u * 16u + 9216u * 32u * 16u);
	// An empty ladder costs nothing.
	const RadianceCascadeCost none = radianceCascadeCost({}, settings, 1024u);
	CHECK(none.dispatches == 0u);
	CHECK(none.trafficBytes == 0u);
	CHECK(none.fieldBytes == 0u);
}

TEST_CASE("A cascade chain answers the irradiance-field contract", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// A uniform volume: every direction of every level reads `2 * 0.25` on three levels, so the
	// field is uniform and its answer must be the white-furnace value 1.5.
	VoxelRadianceField uniform = VoxelRadianceField::create(32u, 32u, 32u, 1.0f);
	for (std::uint32_t z = 0; z < uniform.depth; ++z) {
		for (std::uint32_t y = 0; y < uniform.height; ++y) {
			for (std::uint32_t x = 0; x < uniform.width; ++x) {
				uniform.setCell(x, y, z, glm::fvec3(0.25f), 0.0f);
			}
		}
	}
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const RadianceCascadeChain chain = buildRadianceCascadeChain(uniform, settings);
	const glm::vec3 probeAt(4.0f, 4.0f, 4.0f);
	const CascadeIrradianceField field(chain);
	CHECK(field.meanRadiance(probeAt).x == Catch::Approx(1.5f));
	// Any normal answers the same value in a uniform field, and it is the L0 the diffuse read-out
	// reports - the convention `shadePbr` states (no `1/pi` on the ambient term).
	CHECK(field.irradiance(probeAt, glm::vec3(0.0f, 1.0f, 0.0f)).x == Catch::Approx(1.5f));
	CHECK(field.irradiance(probeAt, glm::vec3(0.6f, 0.8f, 0.0f)).x == Catch::Approx(1.5f));
	// A degenerate normal has no hemisphere to integrate: the mean stands in.
	CHECK(field.irradiance(probeAt, glm::vec3(0.0f)).x == Catch::Approx(1.5f));
	// Through the contract: a half-albedo dielectric takes half of it.
	Lotte::Material::SurfaceInputs surface;
	surface.worldPosition = probeAt;
	surface.geometricNormal = glm::vec3(0.0f, 1.0f, 0.0f);
	surface.albedo = glm::vec3(0.5f);
	Lotte::Material::MaterialSample material;
	const glm::vec3 shaded = Lotte::Material::shadeIrradiance(surface, material, field);
	CHECK(shaded.x == Catch::Approx(0.75f));
	CHECK(field.chain().ladder.size() == 3u);

	// A directional field: emission only above y = 16, so a +y normal sees red where a -y normal
	// sees nothing. The six-axis quadrature is what turns the chain into a normal-dependent answer.
	VoxelRadianceField upper = VoxelRadianceField::create(32u, 32u, 32u, 1.0f);
	for (std::uint32_t z = 0; z < upper.depth; ++z) {
		for (std::uint32_t y = 16u; y < upper.height; ++y) {
			for (std::uint32_t x = 0; x < upper.width; ++x) {
				upper.setCell(x, y, z, glm::fvec3(0.25f), 0.0f);
			}
		}
	}
	const RadianceCascadeChain sided = buildRadianceCascadeChain(upper, settings);
	const CascadeIrradianceField sidedField(sided);
	const glm::vec3 up = sidedField.irradiance(probeAt, glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::vec3 down = sidedField.irradiance(probeAt, glm::vec3(0.0f, -1.0f, 0.0f));
	CHECK(up.x > 0.4f);
	// Looking down sees (almost) nothing: the small residue is the derived-level sample clamping to
	// the lattice edge of probes that do look at the emitting slab from inside it.
	CHECK(down.x < 0.05f);
	CHECK(up.x > 10.0f * down.x);
	// The L0 mean is still positive: the upward-emissive volume brightens it.
	CHECK(sidedField.meanRadiance(probeAt).x > 0.0f);

	// An empty chain answers zero, not a crash.
	const RadianceCascadeChain empty;
	const CascadeIrradianceField none(empty);
	CHECK(none.irradiance(probeAt, glm::vec3(0.0f, 1.0f, 0.0f)) == glm::fvec3(0.0f));
	CHECK(none.meanRadiance(probeAt) == glm::fvec3(0.0f));
}

TEST_CASE("The cascade pass blends with its history when temporal reuse is on", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	VoxelRadianceField field = VoxelRadianceField::create(32u, 32u, 32u, 1.0f);
	field.setCell(4u, 4u, 4u, glm::fvec3(1.0f), 0.0f);
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	RadianceCascadeTemporal temporal;
	temporal.enabled = true;
	temporal.blend = 0.25f;
	RadianceCascadePass pass = RadianceCascadePass::create(factory, field, settings, temporal);
	REQUIRE(pass.isValid());
	CHECK(pass.temporal());
	CHECK(pass.historyBuffer() != 0);
	CHECK(pass.temporalSettings().blend == Catch::Approx(0.25f));
	// A temporal pass names the blend pipeline and allocates the history buffer and its block.
	const std::vector<Kld::GfxOp> created = writeOps(commands);
	bool namedTemporal = false;
	for (const Kld::GfxOp& op : created) {
		if (op.opcode == Kld::Opcode::CreateComputePipeline
		    && op.opt.opCreateComputePipeline.name != nullptr
		    && std::string(op.opt.opCreateComputePipeline.name) == "LotteRadianceCascadeTemporal") {
			namedTemporal = true;
		}
	}
	CHECK(namedTemporal);
	const std::size_t before = created.size();
	pass.record(commands);
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(ops.size() > before);
	// Three level dispatches plus the blend; nine binds for the levels plus three for the blend.
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 4u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 12u);
	// The blend is the last dispatch and covers the whole chain: 1536 + 768 + 384 = 2688 intervals
	// over 64 invocations per group = 42 groups.
	const auto blendDispatch = std::find_if(ops.rbegin(), ops.rend(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::DispatchCompute;
	});
	REQUIRE(blendDispatch != ops.rend());
	CHECK(blendDispatch->opt.opDispatchCompute.groupCountX == 42u);
	CHECK(pass.cascadeTexels() == 2688u);
	// The blend weight can be changed per frame; out-of-range values clamp.
	pass.setTemporalBlend(1.0f);
	CHECK(pass.temporalSettings().blend == Catch::Approx(1.0f));
	pass.setTemporalBlend(9.0f);
	CHECK(pass.temporalSettings().blend == Catch::Approx(1.0f));
	pass.setTemporalBlend(-1.0f);
	CHECK(pass.temporalSettings().blend == Catch::Approx(0.0f));
	// Without the flag the pass records neither a history buffer nor the blend dispatch.
	RadianceCascadePass plain = RadianceCascadePass::create(factory, field, settings);
	CHECK_FALSE(plain.temporal());
	CHECK(plain.historyBuffer() == 0u);
	plain.setTemporalBlend(0.5f);
	CHECK(plain.temporalSettings().blend == Catch::Approx(0.1f));
	// A flatland pass takes the same flag: the blend is domain-independent.
	FlatlandRadianceField flat = FlatlandRadianceField::create(32u, 32u, 1.0f);
	RadianceCascadeSettings flatSettings = settings;
	flatSettings.angularCount = 4;
	RadianceCascadePass flatPass = RadianceCascadePass::create(factory, flat, flatSettings,
			temporal);
	REQUIRE(flatPass.isValid());
	CHECK(flatPass.temporal());
}

TEST_CASE("A screen-space trace marches depth and collects the surface it reaches",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	// A 4x4 scene from the origin looking down -z: every pixel sits on a plane 4 units away and
	// glows `(1, 0.5, 0.25)`.
	ScreenRadianceScene scene;
	scene.width = 4u;
	scene.height = 4u;
	scene.viewProjection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 1.0f, 100.0f)
		* glm::lookAtRH(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	scene.inverseViewProjection = glm::inverse(scene.viewProjection);
	scene.cameraPosition = glm::vec3(0.0f);
	const glm::vec4 planeClip = scene.viewProjection * glm::vec4(0.0f, 0.0f, -4.0f, 1.0f);
	scene.depth.assign(16u, planeClip.z / planeClip.w);
	scene.emission.assign(16u, glm::fvec3(1.0f, 0.5f, 0.25f));
	ScreenRadianceTrace trace;
	trace.steps = 8u;
	trace.tolerance = 0.02f;

	// A ray straight ahead reaches the plane inside the interval: its emission, and the interval
	// stops there - no transmittance left.
	const RadianceInterval hit = traceScreenRadianceInterval(scene, glm::vec3(0.0f),
		glm::vec3(0.0f, 0.0f, -1.0f), 0.0f, 8.0f, trace);
	CHECK(hit.radiance.x == Catch::Approx(1.0f));
	CHECK(hit.radiance.y == Catch::Approx(0.5f));
	CHECK(hit.transmittance == Catch::Approx(0.0f));
	// An interval that stops in front of the plane sees nothing.
	const RadianceInterval before = traceScreenRadianceInterval(scene, glm::vec3(0.0f),
		glm::vec3(0.0f, 0.0f, -1.0f), 0.0f, 2.0f, trace);
	CHECK(before.radiance == glm::fvec3(0.0f));
	CHECK(before.transmittance == Catch::Approx(1.0f));
	// Behind the camera and steeply off-screen are empty space.
	CHECK(traceScreenRadianceInterval(scene, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), 0.0f,
		8.0f, trace).transmittance == Catch::Approx(1.0f));
	CHECK(traceScreenRadianceInterval(scene, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f,
		8.0f, trace).radiance == glm::fvec3(0.0f));
	// A zero direction, an empty scene and a pixel without emission are all vacuum or black.
	CHECK(traceScreenRadianceInterval(scene, glm::vec3(0.0f), glm::vec3(0.0f), 0.0f, 8.0f, trace)
		.transmittance == Catch::Approx(1.0f));
	const ScreenRadianceScene empty;
	CHECK(traceScreenRadianceInterval(empty, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
		0.0f, 8.0f, trace).transmittance == Catch::Approx(1.0f));
	ScreenRadianceScene dark = scene;
	dark.emission.clear();
	CHECK(traceScreenRadianceInterval(dark, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
		0.0f, 8.0f, trace).radiance == glm::fvec3(0.0f));
	CHECK(traceScreenRadianceInterval(dark, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
		0.0f, 8.0f, trace).transmittance == Catch::Approx(0.0f));
}

TEST_CASE("A screen-space cascade chain shares the ladder and derive of the voxel tier",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	// The same extent and voxel size as the voxel tier's tests: 32^3 cells -> the same ladder.
	const glm::vec3 extent(32.0f);
	const std::vector<RadianceCascadeLevel> reference = radianceCascadeLadder(settings, 32u, 32u,
			32u);
	ScreenRadianceScene emptyScene;
	emptyScene.width = 8u;
	emptyScene.height = 8u;
	emptyScene.viewProjection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 1.0f, 100.0f);
	emptyScene.inverseViewProjection = glm::inverse(emptyScene.viewProjection);
	emptyScene.depth.assign(64u, 1.0f);
	emptyScene.emission.assign(64u, glm::fvec3(0.0f));
	ScreenRadianceTrace trace;
	trace.steps = 4u;
	// A scene whose depth is at the far plane and whose emission is black is an empty screen: no
	// ray reaches a surface, so every interval is vacuum - and vacuum derives into vacuum.
	const RadianceCascadeChain chain = buildScreenRadianceChain(emptyScene, extent, settings,
			trace);
	REQUIRE(chain.ladder.size() == reference.size());
	CHECK(chain.settings.domain == RadianceCascadeDomain::Volume);
	for (std::size_t index = 0; index < chain.ladder.size(); ++index) {
		CHECK(chain.ladder[index].probesX == reference[index].probesX);
		CHECK(chain.ladder[index].probesY == reference[index].probesY);
		CHECK(chain.ladder[index].probesZ == reference[index].probesZ);
		CHECK(chain.ladder[index].angularCount == reference[index].angularCount);
		CHECK(chain.ladder[index].probeSpacing == Catch::Approx(reference[index].probeSpacing));
		CHECK(chain.ladder[index].rangeEnd == Catch::Approx(reference[index].rangeEnd));
		CHECK(chain.levels[index].size() == reference[index].texels());
	}
	for (const RadianceInterval& interval : chain.levels[0]) {
		CHECK(interval.radiance == glm::fvec3(0.0f));
		CHECK(interval.transmittance == Catch::Approx(1.0f));
	}
	CHECK(mergeRadianceCascades(chain, glm::vec3(4.0f), glm::vec3(1.0f, 0.0f, 0.0f))
		.transmittance == Catch::Approx(1.0f));

	// A camera at (4, 4, 30) looking at the cascade's centre, with a glowing wall at z = 8 in
	// front of it: the depth buffer holds that wall, and a probe at (4, 4, 4) looking towards the
	// camera marches past it and collects its emission.
	ScreenRadianceScene wallScene = emptyScene;
	wallScene.width = 64u;
	wallScene.height = 64u;
	wallScene.cameraPosition = glm::vec3(4.0f, 4.0f, 30.0f);
	wallScene.viewProjection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 1.0f, 100.0f)
		* glm::lookAtRH(wallScene.cameraPosition, glm::vec3(4.0f, 4.0f, 4.0f),
				glm::vec3(0.0f, 1.0f, 0.0f));
	wallScene.inverseViewProjection = glm::inverse(wallScene.viewProjection);
	const glm::vec4 wallClip = wallScene.viewProjection * glm::vec4(4.0f, 4.0f, 8.0f, 1.0f);
	wallScene.depth.assign(64u * 64u, wallClip.z / wallClip.w);
	wallScene.emission.assign(64u * 64u, glm::fvec3(0.5f, 0.25f, 0.0f));
	const RadianceCascadeChain lit = buildScreenRadianceChain(wallScene, extent, settings, trace);
	REQUIRE(lit.levels.size() == 3u);
	glm::fvec3 collected(0.0f);
	for (const RadianceInterval& interval : lit.levels[0]) {
		collected = glm::max(collected, interval.radiance);
	}
	CHECK(collected.x == Catch::Approx(0.5f));
	CHECK(collected.y == Catch::Approx(0.25f));
	// The probe at (4, 4, 4) answers the read-out with the wall's emission: it is the +Z texel
	// whose ray marched past the wall's depth.
	CHECK(diffuseRadiance(lit, glm::vec3(4.0f, 4.0f, 4.0f)).x > 0.0f);
	// The empty screen answers the same read-out as before: vacuum everywhere.
	CHECK(diffuseRadiance(chain, glm::vec3(4.0f, 4.0f, 4.0f)) == glm::fvec3(0.0f));
}

TEST_CASE("The screen-space producer traces level 0 and derives the rest", "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	RadianceCascadeSettings settings;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	ScreenRadianceTraceSettings trace;
	trace.steps = 4u;
	RadianceCascadeProducerPass producer = RadianceCascadeProducerPass::create(factory,
			glm::vec3(32.0f), settings, trace);
	REQUIRE(producer.isValid());
	REQUIRE(producer.cascade().ladder().size() == 3u);
	CHECK(producer.cascade().ladder()[0].domain == RadianceCascadeDomain::Volume);
	// The chain is the voxel tier's: 1536 + 768 + 384 intervals for 4^3, 2^3, 1 probe lattices.
	CHECK(producer.cascadeTexels() == 2688u);
	CHECK(producer.cascadeBuffer() == producer.cascade().cascadeBuffer());
	CHECK(producer.cascadeBuffer() != 0);
	const std::vector<Kld::GfxOp> created = writeOps(commands);
	bool namedProducer = false;
	for (const Kld::GfxOp& op : created) {
		if (op.opcode == Kld::Opcode::CreateComputePipeline
		    && op.opt.opCreateComputePipeline.name != nullptr
		    && std::string(op.opt.opCreateComputePipeline.name) == "LotteRadianceCascadeProducer") {
			namedProducer = true;
		}
	}
	CHECK(namedProducer);
	const std::size_t before = created.size();
	producer.record(commands, 4242u, 4343u, glm::mat4(1.0f), glm::mat4(1.0f));
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(ops.size() > before);
	// One producer dispatch (level 0) plus two derive dispatches (levels 1 and 2).
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 3u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 3u);
	// The producer binds the scene colour and depth textures, and two storage buffers (the
	// interval buffer and its block); each derive binds the cascade, field and uniform blocks.
	CHECK(countOps(ops, Kld::Opcode::BindTexture) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 8u);
	// The producer dispatch covers cascade 0: 1536 invocations -> 24 groups of 64.
	const auto firstDispatch = std::find_if(ops.begin() + static_cast<std::ptrdiff_t>(before),
		ops.end(), [](const Kld::GfxOp& op) {
			return op.opcode == Kld::Opcode::DispatchCompute;
		});
	REQUIRE(firstDispatch != ops.end());
	CHECK(firstDispatch->opt.opDispatchCompute.groupCountX == 24u);
	// Degenerate inputs are refused.
	CHECK_THROWS_AS(RadianceCascadeProducerPass::create(factory, glm::vec3(0.0f), settings, trace),
		std::invalid_argument);
	RadianceCascadeSettings noCascade = settings;
	noCascade.cascadeCount = 0u;
	CHECK_THROWS_AS(RadianceCascadeProducerPass::create(factory, glm::vec3(32.0f), noCascade,
			trace), std::invalid_argument);
	// A producer over a single cascade records the producer dispatch alone.
	RadianceCascadeSettings single = settings;
	single.cascadeCount = 1u;
	RadianceCascadeProducerPass one = RadianceCascadeProducerPass::create(factory, glm::vec3(32.0f),
			single, trace);
	REQUIRE(one.isValid());
	const std::size_t singleBefore = writeOps(commands).size();
	one.record(commands, 1u, 2u, glm::mat4(1.0f), glm::mat4(1.0f));
	CHECK(countOps(writeOps(commands), Kld::Opcode::DispatchCompute)
		== 3u + 1u);
	CHECK(writeOps(commands).size() > singleBefore);
}

TEST_CASE("The read-out descriptor carries the ladder layout a shader read-out binds",
	  "[gi][cascades]")
{
	using namespace Lotte::Gfx;
	RadianceCascadeSettings settings;
	settings.domain = RadianceCascadeDomain::Volume;
	settings.cascadeCount = 3;
	settings.angularCount = 2;
	settings.probeSpacing = 8.0f;
	settings.baseRange = 4.0f;
	const std::vector<RadianceCascadeLevel> ladder = radianceCascadeLadder(settings, 32u, 32u,
			32u);
	const std::vector<RadianceCascadeReadoutEntry> entries = radianceCascadeReadout(ladder);
	REQUIRE(entries.size() == 4u);
	// Entry 0 is the header: the level count and the chain's total interval count.
	CHECK(entries[0].layout.x == 3u);
	CHECK(entries[0].layout.y == 1536u + 768u + 384u);
	CHECK(entries[0].layout.y == radianceCascadeBudget(ladder).totalTexels);
	// Entries 1..3 carry each level's layout, its place in the interval buffer and its range.
	CHECK(entries[1].layout == glm::uvec4(4u, 4u, 4u, 2u));
	CHECK(entries[1].offset.x == 0u);
	CHECK(entries[1].range.x == Catch::Approx(8.0f));
	CHECK(entries[1].range.y == Catch::Approx(0.0f));
	CHECK(entries[1].range.z == Catch::Approx(4.0f));
	CHECK(entries[2].layout == glm::uvec4(2u, 2u, 2u, 4u));
	CHECK(entries[2].offset.x == 1536u);
	CHECK(entries[2].range.z == Catch::Approx(12.0f));
	CHECK(entries[3].layout == glm::uvec4(1u, 1u, 1u, 8u));
	CHECK(entries[3].offset.x == 1536u + 768u);
	// An empty ladder is a single zeroed header: a shader reads that as "no cascade".
	const std::vector<RadianceCascadeReadoutEntry> none = radianceCascadeReadout({});
	REQUIRE(none.size() == 1u);
	CHECK(none[0].layout.x == 0u);
	CHECK(none[0].layout.y == 0u);
	CHECK(none[0].range.x == Catch::Approx(0.0f));
	// A ladder longer than the descriptor is truncated; the header counts what it describes.
	settings.cascadeCount = 12u;
	const std::vector<RadianceCascadeReadoutEntry> clipped =
		radianceCascadeReadout(radianceCascadeLadder(settings, 32u, 32u, 32u));
	CHECK(clipped.size() == 1u + RadianceCascadeReadoutMaxLevels);
	CHECK(clipped[0].layout.x == RadianceCascadeReadoutMaxLevels);
	CHECK(clipped[0].layout.y > 0u);
}
