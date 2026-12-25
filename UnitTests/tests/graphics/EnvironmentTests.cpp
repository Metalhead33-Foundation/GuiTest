/**
 * @file EnvironmentTests.cpp
 * @brief CPU IBL preprocessing, the split-sum BRDF LUT and irradiance probe-grid interpolation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteIblPrefilter.hpp>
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

