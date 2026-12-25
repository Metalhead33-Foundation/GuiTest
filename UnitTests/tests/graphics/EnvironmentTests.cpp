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
