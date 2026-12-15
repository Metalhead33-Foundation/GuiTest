/**
 * @file EnvironmentTests.cpp
 * @brief CPU IBL preprocessing, the split-sum BRDF LUT and irradiance probe-grid interpolation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <cmath>

using namespace Lotte::Material;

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
