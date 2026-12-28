/**
 * @file OceanTests.cpp
 * @brief The FFT ocean: spectrum, radix-2 IFFT parity, assemble maps and the compute recorder.
 *
 * The suite is device-free: the CPU references are the parity oracles the shaders transcribe and
 * the GPU path is asserted through the recorded `GfxOp` stream (`OceanFftPass`).
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWaterPass.hpp>
#include <Lotte/Material/LteWater.hpp>
#include <Elvavena/Util/Math/ElvFft.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

/// @brief The write-buffer ops recorded after @p before.
std::vector<Kld::GfxOp> opsSince(Lotte::CommandBuffer& commands, std::size_t before)
{
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	return before < all.size() ? std::vector<Kld::GfxOp>(all.begin() + before, all.end())
							   : std::vector<Kld::GfxOp> {};
}

std::vector<Kld::GfxOp> opsOf(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	std::vector<Kld::GfxOp> selected;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == opcode) {
			selected.push_back(op);
		}
	}
	return selected;
}

/// @brief Settings whose cascade 0 is a plain wind sea with the defaults the card lists.
OceanSettings testSettings(std::uint32_t size)
{
	OceanSettings settings;
	settings.size = size;
	settings.cascades = 4;
	settings.patchSize = 100.0f;
	for (OceanSpectrumSettings& spectrum : settings.spectrum) {
		spectrum = OceanSpectrumSettings {};
	}
	return settings;
}

/// @brief Inverse FFT of both complex pairs packed in each `float4` (the shader's FFT layout).
std::vector<glm::fvec4> inverseFftPair(std::vector<glm::fvec4> packed, std::uint32_t size)
{
	const std::size_t count = packed.size();
	std::vector<glm::fvec2> first(count);
	std::vector<glm::fvec2> second(count);
	for (std::size_t index = 0; index < count; ++index) {
		first[index] = glm::fvec2(packed[index].x, packed[index].y);
		second[index] = glm::fvec2(packed[index].z, packed[index].w);
	}
	REQUIRE(Elv::Util::fft2D(first, size, Elv::Util::FftDirection::Inverse));
	REQUIRE(Elv::Util::fft2D(second, size, Elv::Util::FftDirection::Inverse));
	std::vector<glm::fvec4> result(count);
	for (std::size_t index = 0; index < count; ++index) {
		result[index] = glm::fvec4(first[index].x, first[index].y, second[index].x,
			second[index].y);
	}
	return result;
}

} // namespace

TEST_CASE("The radix-2 IFFT agrees with the direct inverse DFT at 4, 8 and 16", "[ocean][fft]")
{
	for (const std::uint32_t size : { 4u, 8u, 16u }) {
		OceanSettings settings = testSettings(size);
		settings.time = 1.25f;
		const OceanSpectrum spectrum = buildOceanSpectrum(settings);
		const std::vector<float> direct = inverseDftHeights(spectrum);
		REQUIRE(direct.size() == std::size_t(size) * size);

		std::vector<glm::fvec2> coefficients = spectrum.coefficients;
		REQUIRE(Elv::Util::fft2D(coefficients, size, Elv::Util::FftDirection::Inverse));

		float scale = 0.0f;
		for (const float height : direct) {
			scale = std::max(scale, std::abs(height));
		}
		REQUIRE(scale > 1.0e-4f);
		for (std::size_t index = 0; index < direct.size(); ++index) {
			CHECK(coefficients[index].x == Catch::Approx(direct[index]).margin(1.0e-3f * scale));
		}
	}
}

TEST_CASE("Dispersion, its derivative and the loop quantisation are consistent", "[ocean][fft]")
{
	OceanSettings settings = testSettings(16);
	settings.gravity = 9.81f;
	settings.depth = 20.0f;
	settings.repeatTime = 200.0f;
	for (const float k : { 0.05f, 0.2f, 0.8f, 3.0f }) {
		const float omega = dispersion(k, settings);
		const float expected = std::sqrt(settings.gravity * k
			 * std::tanh(std::min(k * settings.depth, 20.0f)));
		CHECK(omega == Catch::Approx(expected).epsilon(1.0e-5));
		// The derivative is the central difference of the dispersion.
		const float step = k * 1.0e-3f;
		const float difference = (dispersion(k + step, settings) - dispersion(k - step, settings))
		/ (2.0f * step);
		CHECK(dispersionDerivative(k, settings) == Catch::Approx(difference).epsilon(2.0e-2));
		// The quantised frequency is the nearest lower multiple of 2π / repeatTime.
		const float w0 = 6.283185307179586f / settings.repeatTime;
		const float quantised = quantisedDispersion(k, settings);
		CHECK(quantised <= std::sqrt(settings.gravity * k) + 1.0e-4f);
		CHECK(quantised >= std::sqrt(settings.gravity * k) - w0 - 1.0e-4f);
		CHECK(quantised == Catch::Approx(std::floor(quantised / w0) * w0).margin(1.0e-5f));
	}
	CHECK(dispersion(0.0f, settings) == 0.0f);
}

TEST_CASE("JONSWAP peaks at peakOmega and the spectrum is zero outside the cutoffs",
	"[ocean][fft]")
{
	OceanSettings settings = testSettings(16);
	const OceanSpectrumSettings& spectrum = settings.spectrum[0];
	CHECK(spectrum.alpha > 0.0f);
	CHECK(spectrum.gamma >= 1.0f);
	// Rising below the peak, falling above it.
	const float peak = spectrum.peakOmega;
	CHECK(jonswapSpectrum(peak * 0.5f, spectrum, settings)
		< jonswapSpectrum(peak * 0.95f, spectrum, settings));
	CHECK(jonswapSpectrum(peak * 1.05f, spectrum, settings)
		> jonswapSpectrum(peak * 2.0f, spectrum, settings));
	CHECK(jonswapSpectrum(0.0f, spectrum, settings) == 0.0f);
	// TMA and the short-wave fade are bounded.
	for (const float omega : { 0.1f, 0.5f, 1.0f, 2.0f, 10.0f }) {
		const float tma = tmaCorrection(omega, settings);
		CHECK(tma >= 0.0f);
		CHECK(tma <= 1.0f + 1.0e-4f);
	}
	CHECK(shortWavesFade(0.0f, spectrum) == Catch::Approx(1.0f));
	CHECK(shortWavesFade(50.0f, spectrum) < shortWavesFade(1.0f, spectrum));
	// Spread: positive along the mean direction, small across it for the cos^2 blend.
	OceanSpectrumSettings cosineSpread = spectrum;
	cosineSpread.spreadBlend = 0.0f;
	CHECK(directionalSpread(0.0f, peak, cosineSpread) > 0.5f);
	CHECK(directionalSpread(1.5707963f, peak, cosineSpread)
		== Catch::Approx(0.0f).margin(1.0e-3f));

	// The initial spectrum is zero outside the cutoffs and non-zero inside them.
	settings.lowCutoff = 0.5f;
	settings.highCutoff = 1.5f;
	bool anyInside = false;
	bool anyOutside = false;
	const float deltaK = 6.283185307179586f / oceanCascadePatchSize(0u, settings);
	for (std::uint32_t v = 0; v < settings.size; ++v) {
		for (std::uint32_t u = 0; u < settings.size; ++u) {
			const float half = 0.5f * float(settings.size);
			const float kLength = std::hypot((float(u) - half) * deltaK,
				(float(v) - half) * deltaK);
			const glm::fvec2 h0 = initialSpectrumCoefficient(u, v, 0u, settings);
			if (kLength < settings.lowCutoff || kLength > settings.highCutoff
				|| kLength <= 1.0e-6f) {
				CHECK(h0 == glm::fvec2(0.0f));
				anyOutside = true;
			} else if (std::abs(h0.x) + std::abs(h0.y) > 1.0e-6f) {
				anyInside = true;
			}
		}
	}
	CHECK(anyInside);
	CHECK(anyOutside);
	// A cascade's patch halves per level.
	CHECK(oceanCascadePatchSize(0u, settings) == Catch::Approx(settings.patchSize));
	CHECK(oceanCascadePatchSize(1u, settings) == Catch::Approx(settings.patchSize * 0.5f));
	CHECK(oceanCascadePatchSize(3u, settings) == Catch::Approx(settings.patchSize * 0.125f));
}

TEST_CASE("oceanCascadeSpectra partitions one wind sea across the four cascades",
	"[ocean][spectrum]")
{
	OceanSettings settings = testSettings(64u);
	OceanWindSea sea;
	sea.alpha = 0.0162f;
	sea.gamma = 2.7f;
	sea.spreadBlend = 0.35f;
	sea.swell = 0.8f;
	sea.windDirection = 0.6f;
	sea.peakFactor = 2.6f;
	sea.shortWavesFade = 0.9f;
	const std::array<OceanSpectrumSettings, 4> spectra = oceanCascadeSpectra(settings, sea);
	for (std::uint32_t cascade = 0u; cascade < spectra.size(); ++cascade) {
		const OceanSpectrumSettings& spectrum = spectra[cascade];
		const float deltaK = 6.283185307179586f / oceanCascadePatchSize(cascade, settings);
		const float nyquist = 0.5f * float(settings.size) * deltaK;
		// The peak sits at peakFactor times the cascade's own lowest band frequency...
		CHECK(spectrum.peakOmega == Catch::Approx(sea.peakFactor * dispersion(deltaK, settings)));
		// ...which rises with every cascade: the bands are staggered, not identical.
		if (cascade > 0u) {
			CHECK(spectrum.peakOmega > spectra[cascade - 1u].peakOmega);
		}
		// The fade tapers at 1 / k_nyquist: exp(-shortWavesFade^2) at the band's top.
		CHECK(spectrum.shortWavesFade == Catch::Approx(sea.shortWavesFade / nyquist));
		CHECK(shortWavesFade(nyquist, spectrum)
			== Catch::Approx(std::exp(-sea.shortWavesFade * sea.shortWavesFade)).margin(1.0e-3f));
		CHECK(spectrum.alpha == Catch::Approx(sea.alpha));
		CHECK(spectrum.gamma == Catch::Approx(sea.gamma));
		CHECK(spectrum.spreadBlend == Catch::Approx(sea.spreadBlend));
		CHECK(spectrum.swell == Catch::Approx(sea.swell));
		CHECK(spectrum.angle == Catch::Approx(sea.windDirection));
		CHECK(spectrum.scale == Catch::Approx(1.0f));
	}
	// Out-of-range inputs clamp rather than produce NaN: a negative fade gives no fade, a zero
	// gamma becomes one, and a zero peak factor puts the peak at zero.
	OceanWindSea clamped;
	clamped.gamma = 0.0f;
	clamped.peakFactor = 0.0f;
	clamped.shortWavesFade = -2.0f;
	clamped.spreadBlend = 4.0f;
	const std::array<OceanSpectrumSettings, 4> edge = oceanCascadeSpectra(settings, clamped);
	for (const OceanSpectrumSettings& spectrum : edge) {
		CHECK(spectrum.gamma == Catch::Approx(1.0f));
		CHECK(spectrum.peakOmega == 0.0f);
		CHECK(spectrum.shortWavesFade == 0.0f);
		CHECK(spectrum.spreadBlend == Catch::Approx(1.0f));
		CHECK(std::isfinite(spectrum.alpha));
	}
	// The sea is neither flat nor a storm: at 16 the summed four-cascade field has a finite
	// height with an rms below one patch unit and a slope rms well under 1.
	OceanSettings small = testSettings(16u);
	small.frameTime = 0.3f;
	small.seed = 3u;
	small.spectrum = oceanCascadeSpectra(small, sea);
	double heightSquared = 0.0;
	double slopeSquared = 0.0;
	std::size_t texels = 0;
	for (std::uint32_t cascade = 0u; cascade < 4u; ++cascade) {
		const std::size_t count = std::size_t(small.size) * small.size;
		std::vector<glm::fvec2> h0(count);
		for (std::uint32_t v = 0; v < small.size; ++v) {
			for (std::uint32_t u = 0; u < small.size; ++u) {
				h0[std::size_t(v) * small.size + u] =
					initialSpectrumCoefficient(u, v, cascade, small);
			}
		}
		const float deltaK = 6.283185307179586f / oceanCascadePatchSize(cascade, small);
		const float half = 0.5f * float(small.size);
		std::vector<glm::fvec4> displacementPair(count, glm::fvec4(0.0f));
		std::vector<glm::fvec4> slopePair(count, glm::fvec4(0.0f));
		for (std::uint32_t v = 0; v < small.size; ++v) {
			for (std::uint32_t u = 0; u < small.size; ++u) {
				const std::size_t index = std::size_t(v) * small.size + u;
				const glm::fvec2 k((float(u) - half) * deltaK, (float(v) - half) * deltaK);
				const glm::fvec2 other =
					h0[std::size_t((small.size - v) % small.size) * small.size
						+ ((small.size - u) % small.size)];
				const OceanSpectrumTexel evolved = evolveSpectrum(h0[index],
					glm::fvec2(other.x, -other.y), k, small.frameTime, small);
				displacementPair[index] = evolved.displacementPair;
				slopePair[index] = evolved.slopePair;
			}
		}
		const OceanCascadeMaps maps = assembleOceanMaps(inverseFftPair(displacementPair, small.size),
			inverseFftPair(slopePair, small.size), {}, small.size, small);
		REQUIRE(maps.displacement.size() == count);
		for (std::size_t index = 0; index < count; ++index) {
			heightSquared += double(maps.displacement[index].y) * maps.displacement[index].y;
			slopeSquared += double(maps.slopes[index].x) * maps.slopes[index].x
				+ double(maps.slopes[index].y) * maps.slopes[index].y;
			++texels;
		}
	}
	const double heightRms = std::sqrt(heightSquared / double(texels));
	const double slopeRms = std::sqrt(slopeSquared / double(texels) / 2.0);
	CHECK(heightRms > 1.0e-3);
	CHECK(heightRms < 1.0);
	CHECK(slopeRms > 1.0e-3);
	CHECK(slopeRms < 1.0);
}

TEST_CASE("The evolved spectrum loops at repeatTime", "[ocean][fft]")
{
	OceanSettings settings = testSettings(8u);
	settings.repeatTime = 50.0f;
	const glm::fvec2 k(1.3f, -0.7f);
	const glm::fvec2 h0 = initialSpectrumCoefficient(5u, 3u, 0u, settings);
	const glm::fvec2 h0Conjugate = initialSpectrumCoefficient(3u, 5u, 0u, settings);
	const OceanSpectrumTexel start = evolveSpectrum(h0, h0Conjugate, k, 0.0f, settings);
	const OceanSpectrumTexel looped =
	evolveSpectrum(h0, h0Conjugate, k, settings.repeatTime, settings);
	// An irrational fraction of the period, so the phase is not a multiple of pi.
	const OceanSpectrumTexel midway =
	evolveSpectrum(h0, h0Conjugate, k, settings.repeatTime * 0.13f, settings);
	for (int component = 0; component < 4; ++component) {
		CHECK(looped.displacementPair[component]
			== Catch::Approx(start.displacementPair[component]).margin(1.0e-3f));
		CHECK(looped.slopePair[component]
			== Catch::Approx(start.slopePair[component]).margin(1.0e-3f));
	}
	bool differs = false;
	for (int component = 0; component < 4; ++component) {
		differs = differs
		|| std::abs(midway.displacementPair[component] - start.displacementPair[component])
		> 1.0e-3f;
	}
	CHECK(differs);
}

TEST_CASE("oceanHeightAt samples the inverse DFT at any grid position", "[ocean][fft]")
{
	OceanSettings settings = testSettings(8u);
	settings.time = 0.75f;
	const OceanSpectrum spectrum = buildOceanSpectrum(settings);
	const std::vector<float> heights = inverseDftHeights(spectrum);
	for (std::uint32_t z = 0; z < 8u; ++z) {
		for (std::uint32_t x = 0; x < 8u; ++x) {
			CHECK(oceanHeightAt(spectrum, float(x), float(z))
				== Catch::Approx(heights[z * 8u + x]).margin(1.0e-4f));
		}
	}
	CHECK(std::isfinite(oceanHeightAt(spectrum, 2.5f, 1.25f)));
}


TEST_CASE("The assemble step applies parity, Jacobian, slopes, foam and buoyancy",
	"[ocean][assemble]")
{
	OceanSettings settings;
	settings.choppiness = 1.0f;
	settings.foamBias = 0.5f;
	settings.foamDecay = 0.01f;
	settings.foamAdd = 0.5f;
	settings.foamThreshold = 0.2f;
	const std::uint32_t size = 2u;
	std::vector<glm::fvec4> displacementPair(4, glm::fvec4(0.0f));
	std::vector<glm::fvec4> slopePair(4, glm::fvec4(0.0f));
	displacementPair[0] = glm::fvec4(1.0f, 2.0f, 3.0f, 0.0f);
	slopePair[1] = glm::fvec4(1.0f, 2.0f, -0.5f, -0.5f);
	displacementPair[2] = glm::fvec4(-1.0f, 0.0f, 2.0f, 0.0f);
	displacementPair[3] = glm::fvec4(0.0f, 0.0f, 4.0f, 0.0f);
	std::vector<float> previousFoam(4, 0.0f);
	previousFoam[3] = 1.0f;
	const OceanCascadeMaps maps =
	assembleOceanMaps(displacementPair, slopePair, previousFoam, size, settings);
	REQUIRE(maps.size == size);
	REQUIRE(maps.displacement.size() == 4u);
	REQUIRE(maps.buoyancy.size() == 4u);
	// (0,0): parity +1 -> displacement (1, 3, 2), no slopes, no foam, buoyancy 3.
	CHECK(maps.displacement[0].x == Catch::Approx(1.0f));
	CHECK(maps.displacement[0].y == Catch::Approx(3.0f));
	CHECK(maps.displacement[0].z == Catch::Approx(2.0f));
	CHECK(maps.displacement[0].w == 0.0f);
	CHECK(maps.slopes[0] == glm::fvec2(0.0f));
	CHECK(maps.buoyancy[0] == Catch::Approx(3.0f));
	// (1,0): parity -1 -> slopes -(1, 2) / (1 + |lambda dxxdzz|).
	CHECK(maps.slopes[1].x == Catch::Approx(-1.0f / 1.5f));
	CHECK(maps.slopes[1].y == Catch::Approx(-2.0f / 1.5f));
	// (0,1): parity -1 -> displacement (1, -2, 0).
	CHECK(maps.displacement[2].x == Catch::Approx(1.0f));
	CHECK(maps.displacement[2].y == Catch::Approx(-2.0f));
	CHECK(maps.displacement[2].z == Catch::Approx(0.0f));
	// (1,1): the carried foam decays, and the plane is flat so the Jacobian adds nothing.
	CHECK(maps.displacement[3].w == Catch::Approx(std::exp(-settings.foamDecay)).margin(1.0e-5f));
	CHECK(maps.buoyancy[3] == Catch::Approx(4.0f));
	const OceanCascadeMaps first = assembleOceanMaps(displacementPair, slopePair, {}, size, settings);
	CHECK(first.displacement[3].w == 0.0f);
	// A biased Jacobian above the threshold adds foam: dxxdzz = (-0.5, -0.5), dydxz.y = 0 gives
	// J = 0.25, biased = 0.25 > 0.2, foam = 0.5 * 0.25.
	std::vector<glm::fvec4> foamSlopePair(4, glm::fvec4(0.0f));
	foamSlopePair[0] = glm::fvec4(0.0f, 0.0f, -0.5f, -0.5f);
	const OceanCascadeMaps foamed =
	assembleOceanMaps(displacementPair, foamSlopePair, {}, size, settings);
	CHECK(foamed.displacement[0].w == Catch::Approx(settings.foamAdd * 0.25f).margin(1.0e-5f));
	// Foam is clamped to [0, 1] and decay 0 keeps it.
	std::vector<float> highFoam(4, 4.0f);
	settings.foamDecay = 0.0f;
	const OceanCascadeMaps clamped =
	assembleOceanMaps(displacementPair, foamSlopePair, highFoam, size, settings);
	CHECK(clamped.displacement[0].w == 1.0f);
	// Short inputs return empty maps.
	CHECK(assembleOceanMaps(std::span<const glm::fvec4>(displacementPair).first(2), slopePair, {},
		size, settings)
		.displacement.empty());
}

TEST_CASE("A full spectrum-evolve-FFT-assemble pass stays finite", "[ocean][assemble]")
{
	const std::uint32_t size = 8u;
	OceanSettings settings = testSettings(size);
	settings.frameTime = 2.5f;
	settings.seed = 11u;
	const std::size_t count = std::size_t(size) * size;
	std::vector<glm::fvec2> h0(count);
	for (std::uint32_t v = 0; v < size; ++v) {
		for (std::uint32_t u = 0; u < size; ++u) {
			h0[std::size_t(v) * size + u] = initialSpectrumCoefficient(u, v, 0u, settings);
		}
	}
	const float deltaK = 6.283185307179586f / oceanCascadePatchSize(0u, settings);
	const float half = 0.5f * float(size);
	std::vector<glm::fvec4> displacementPair(count, glm::fvec4(0.0f));
	std::vector<glm::fvec4> slopePair(count, glm::fvec4(0.0f));
	for (std::uint32_t v = 0; v < size; ++v) {
		for (std::uint32_t u = 0; u < size; ++u) {
			const std::size_t index = std::size_t(v) * size + u;
			const glm::fvec2 k((float(u) - half) * deltaK, (float(v) - half) * deltaK);
			const glm::fvec2 other = h0[std::size_t((size - v) % size) * size + ((size - u) % size)];
			const OceanSpectrumTexel evolved = evolveSpectrum(h0[index],
				glm::fvec2(other.x, -other.y), k, settings.frameTime, settings);
			displacementPair[index] = evolved.displacementPair;
			slopePair[index] = evolved.slopePair;
		}
	}
	const std::vector<glm::fvec4> spatialDisplacement = inverseFftPair(displacementPair, size);
	const std::vector<glm::fvec4> spatialSlope = inverseFftPair(slopePair, size);
	const OceanCascadeMaps maps =
	assembleOceanMaps(spatialDisplacement, spatialSlope, {}, size, settings);
	REQUIRE(maps.displacement.size() == count);
	float heightScale = 0.0f;
	for (std::size_t index = 0; index < count; ++index) {
		const glm::fvec4& value = maps.displacement[index];
		CHECK(std::isfinite(value.x));
		CHECK(std::isfinite(value.y));
		CHECK(std::isfinite(value.z));
		CHECK(value.w >= 0.0f);
		CHECK(value.w <= 1.0f);
		CHECK(std::isfinite(maps.slopes[index].x));
		CHECK(std::isfinite(maps.slopes[index].y));
		CHECK(maps.buoyancy[index] == Catch::Approx(value.y));
		heightScale = std::max(heightScale, std::abs(value.y));
	}
	// A wind sea of this amplitude is not identically flat.
	CHECK(heightScale > 1.0e-4f);
}

TEST_CASE("OceanFftPass records five dispatches and publishes its three outputs", "[ocean][pass]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(OceanFftPass::create(factory, 3u, 4u));
	CHECK_THROWS(OceanFftPass::create(factory, 0u, 4u));
	CHECK_THROWS(OceanFftPass::create(factory, 512u, 4u));
	CHECK_THROWS(OceanFftPass::create(factory, 16u, 0u));
	CHECK_THROWS(OceanFftPass::create(factory, 16u, 5u));

	OceanFftPass pass = OceanFftPass::create(factory, 16u, 4u);
	REQUIRE(pass.isValid());
	CHECK(pass.size() == 16u);
	CHECK(pass.cascadeCount() == 4u);
	CHECK(pass.displacementTexture() != 0);
	CHECK(pass.slopeTexture() != 0);
	CHECK(pass.buoyancyTarget() != 0);
	// The transform output buffer (diagnostics/readback) is its own storage buffer.
	CHECK(pass.spectrumBuffer() != 0u);
	CHECK(pass.spectrumBuffer() != pass.displacementTexture());
	CHECK(pass.spectrumBuffer() != pass.slopeTexture());
	CHECK(pass.displacementTexture() != pass.slopeTexture());
	CHECK(pass.foamTexture() != 0u);
	CHECK(pass.foamTexture() != pass.displacementTexture());
	CHECK(pass.foamTexture() != pass.slopeTexture());

	// The three output arrays carry STORAGE usage so compute can write their layers, and a full
	// mip chain (16 -> 1 is five levels) so the vertex and fragment stages read a filtered level.
	const std::vector<Kld::GfxOp> created = writeOps(commands);
	const std::vector<Kld::GfxOp> arrays = opsOf(created, Kld::Opcode::CreateTexture2DArray);
	REQUIRE(arrays.size() == 3u);
	for (const Kld::GfxOp& op : arrays) {
		CHECK((op.opt.opCreateTexture2DArray.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
		CHECK(op.opt.opCreateTexture2DArray.layers == 4);
		CHECK(op.opt.opCreateTexture2DArray.width == 16);
		CHECK(op.opt.opCreateTexture2DArray.mipLevels == 5);
	}

	OceanSettings settings = testSettings(16u);
	settings.frameTime = 1.5f;
	settings.seed = 5u;
	const std::size_t before = writeOps(commands).size();
	pass.record(commands, settings);
	std::vector<Kld::GfxOp> all = writeOps(commands);
	std::vector<Kld::GfxOp> ops(all.begin() + before, all.end());
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 6u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 6u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 6u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 6u); // 1 + 2 + 2 + 1
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 5u);
	CHECK(countOps(ops, Kld::Opcode::ImageBarrier) == 4u);
	// The filtered levels of the three arrays are generated after the dispatches, before the
	// publish barriers.
	CHECK(countOps(ops, Kld::Opcode::GenerateTextureMipmaps) == 3u);

	// Five block copies in five buffers (the backend reads an upload's bytes at submit time, so
	// the dispatches cannot share one block - and ranges of one buffer would need the offset to
	// be a multiple of GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT): 0 spectrum, 1 evolve, 2 FFT rows,
	// 3 FFT columns, 4 assemble + foam. After the first record they all say "no foam carried".
	std::vector<Kld::GfxOp> updates = opsOf(ops, Kld::Opcode::UpdateBufferObject);
	REQUIRE(updates.size() == 5u);
	for (std::size_t index = 0; index < 5u; ++index) {
		CHECK(updates[index].opt.opUpdateBufferObject.size == sizeof(OceanFftBlock));
		const auto* block =
			static_cast<const OceanFftBlock*>(updates[index].opt.opUpdateBufferObject.data);
		REQUIRE(block != nullptr);
		CHECK(block->layout.x == 16u);
		CHECK(block->layout.y == 4u);
		CHECK(block->layout.z == 5u);
		CHECK(block->timing.x == Catch::Approx(1.5f));
		CHECK(block->timing.w == 0.0f);
		// Only the column FFT copy asks for the column transform.
		CHECK(block->layout.w == (index == 3u ? 1u : 0u));
	}
	// The six dispatches bind their block buffers in dispatch order, each at offset 0; the foam
	// dispatch (5) reuses the assemble buffer (4).
	std::vector<Kld::GfxOp> blockBinds = opsOf(ops, Kld::Opcode::BindUniformBuffer);
	REQUIRE(blockBinds.size() == 6u);
	const std::uint32_t expectedBlock[6] { 0u, 1u, 2u, 3u, 4u, 4u };
	for (std::size_t index = 0; index < 6u; ++index) {
		const Kld::OpBindUniformBuffer& bind = blockBinds[index].opt.opBindUniformBuffer;
		CHECK(bind.offset == 0u);
		CHECK(bind.size == sizeof(OceanFftBlock));
		CHECK(bind.buffer == updates[expectedBlock[index]].opt.opUpdateBufferObject.id);
	}
	// The five copies are five distinct buffers.
	for (std::size_t index = 1; index < 5u; ++index) {
		CHECK(updates[index].opt.opUpdateBufferObject.id
			!= updates[index - 1u].opt.opUpdateBufferObject.id);
	}

	// The assemble dispatch binds the arrays layered and the buoyancy target as one 2D slice; the
	// foam diffusion reads the displacement array and writes the foam array, both layered.
	std::vector<Kld::GfxOp> binds = opsOf(ops, Kld::Opcode::BindStorageImage);
	REQUIRE(binds.size() == 5u);
	CHECK(binds[0].opt.opBindStorageImage.image == pass.displacementTexture());
	CHECK(binds[0].opt.opBindStorageImage.layered);
	CHECK(binds[1].opt.opBindStorageImage.image == pass.slopeTexture());
	CHECK(binds[1].opt.opBindStorageImage.layered);
	CHECK(binds[2].opt.opBindStorageImage.image == pass.buoyancyTarget());
	CHECK(binds[2].opt.opBindStorageImage.layered == false);
	CHECK(binds[3].opt.opBindStorageImage.image == pass.displacementTexture());
	CHECK(binds[3].opt.opBindStorageImage.layered);
	CHECK(binds[3].opt.opBindStorageImage.access == Kld::StorageAccess::ReadOnly);
	CHECK(binds[4].opt.opBindStorageImage.image == pass.foamTexture());
	CHECK(binds[4].opt.opBindStorageImage.layered);
	CHECK(binds[4].opt.opBindStorageImage.access == Kld::StorageAccess::WriteOnly);
	// One barrier per output, compute write to vertex/fragment read.
	std::vector<Kld::GfxOp> barriers = opsOf(ops, Kld::Opcode::ImageBarrier);
	REQUIRE(barriers.size() == 4u);
	for (const Kld::GfxOp& barrier : barriers) {
		CHECK(barrier.opt.opImageBarrier.oldState == Kld::ResourceState::ShaderWrite);
		CHECK(barrier.opt.opImageBarrier.newState == Kld::ResourceState::ShaderRead);
		CHECK(barrier.opt.opImageBarrier.sourceStages == Kld::PIPELINE_STAGE_COMPUTE_SHADER);
	}

	// The second record carries the foam across frames.
	const std::size_t secondBefore = writeOps(commands).size();
	pass.record(commands, settings);
	all = writeOps(commands);
	std::vector<Kld::GfxOp> second(all.begin() + secondBefore, all.end());
	std::vector<Kld::GfxOp> secondUpdates = opsOf(second, Kld::Opcode::UpdateBufferObject);
	REQUIRE(secondUpdates.size() == 5u);
	const auto* secondFirst =
		static_cast<const OceanFftBlock*>(secondUpdates[0].opt.opUpdateBufferObject.data);
	const auto* secondColumns =
		static_cast<const OceanFftBlock*>(secondUpdates[3].opt.opUpdateBufferObject.data);
	REQUIRE(secondFirst != nullptr);
	REQUIRE(secondColumns != nullptr);
	CHECK(secondFirst->timing.w == 1.0f);
	CHECK(secondColumns->layout.w == 1u);

	// Size and cascade mismatches throw, as does an invalid pass.
	OceanSettings smaller = settings;
	smaller.size = 8u;
	CHECK_THROWS(pass.record(commands, smaller));
	OceanSettings tooMany = settings;
	tooMany.cascades = 5u;
	CHECK_THROWS(pass.record(commands, tooMany));
	OceanFftPass invalid;
	CHECK_FALSE(invalid.isValid());
	CHECK_THROWS(invalid.record(commands, settings));
	// A storage array with no mip chain refuses the mip generation rather than recording a no-op.
	StorageTextureArray invalidArray;
	CHECK_THROWS(invalidArray.generateMipmaps());
}

namespace {

/// @brief Component-wise closeness for glm vectors (Catch::Approx only takes scalars).
bool nearVec3(const glm::fvec3& a, const glm::fvec3& b, float margin = 1.0e-4f)
{
	return glm::length(a - b) <= margin;
}

} // namespace

TEST_CASE("The water material twins blend normal, Fresnel, scatter and foam", "[ocean][material]")
{
	using namespace Lotte::Material;
	const WaterSettings settings;
	// The meso normal: flat at depth weight 0, tilted against the slope at 1.
	CHECK(waterNormalFromSlopes(glm::fvec2(0.0f), 1.0f) == glm::fvec3(0.0f, 1.0f, 0.0f));
	const glm::fvec3 tilted = waterNormalFromSlopes(glm::fvec2(1.0f, 0.0f), 1.0f);
	CHECK(nearVec3(tilted, glm::normalize(glm::fvec3(-1.0f, 1.0f, 0.0f))));
	CHECK(waterNormalFromSlopes(glm::fvec2(1.0f, 0.0f), 0.0f) == glm::fvec3(0.0f, 1.0f, 0.0f));
	// Fresnel: 0.02 grazing to normal.
	CHECK(waterFresnel(1.0f) == Catch::Approx(kWaterF0));
	CHECK(waterFresnel(0.0f) == Catch::Approx(1.0f));
	CHECK(waterFresnel(0.5f) < waterFresnel(0.25f));
	// Depth weights and displacement fade.
	CHECK(waterDepthWeight(2.0f, 1.0f) == Catch::Approx(1.0f));
	CHECK(waterDepthWeight(0.0f, 1.0f) == 0.0f);
	CHECK(waterDisplacementFade(0.0f, settings) == Catch::Approx(1.0f));
	CHECK(waterDisplacementFade(settings.displacementFadeDistance, settings) == 0.0f);
	CHECK(waterDisplacementFade(settings.displacementFadeDistance * 2.0f, settings) == 0.0f);
	CHECK(waterDisplacementFade(100.0f, settings) < waterDisplacementFade(10.0f, settings));
	// Foam scales with strength and depth.
	CHECK(waterFoam(1.0f, 1.0f, settings) == Catch::Approx(1.0f));
	CHECK(waterFoam(1.0f, 0.0f, settings) == 0.0f);
	CHECK(waterFoam(2.0f, 1.0f, settings) == Catch::Approx(1.0f));
	// Foam combines across cascades as a coverage union, not a sum: bounded by 1, and two
	// saturated layers stay 1 instead of doubling, while zero is the identity.
	CHECK(waterFoamCombine(0.0f, 0.0f) == 0.0f);
	CHECK(waterFoamCombine(0.3f, 0.0f) == Catch::Approx(0.3f));
	CHECK(waterFoamCombine(0.0f, 0.3f) == Catch::Approx(0.3f));
	CHECK(waterFoamCombine(0.5f, 0.5f) == Catch::Approx(0.75f));
	CHECK(waterFoamCombine(1.0f, 0.6f) == Catch::Approx(1.0f));
	CHECK(waterFoamCombine(0.4f, 0.4f) < 0.4f + 0.4f);
	CHECK(waterFoamCombine(0.3f, 0.6f) == Catch::Approx(waterFoamCombine(0.6f, 0.3f)));
	// Four saturated cascades stay at 1 rather than summing to 4.
	float unionFoam = 0.0f;
	for (int cascade = 0; cascade < 4; ++cascade) {
		unionFoam = waterFoamCombine(unionFoam, 1.0f);
	}
	CHECK(unionFoam == Catch::Approx(1.0f));
	// Subsurface: no sun, no scatter; a flat normal facing the light has the view and shadow terms.
	const glm::fvec3 normal(0.0f, 1.0f, 0.0f);
	const glm::fvec3 light(0.0f, 1.0f, 0.0f);
	const glm::fvec3 view(0.0f, 1.0f, 0.0f);
	const glm::fvec3 sun(2.0f, 2.0f, 2.0f);
	CHECK(waterSubsurface(normal, light, view, 1.0f, glm::fvec3(0.0f), settings)
		== glm::fvec3(0.0f));
	const glm::fvec3 scatter = waterSubsurface(normal, light, view, 1.0f, sun, settings);
	const float scatterWeight = settings.scatterStrength + settings.scatterShadowStrength;
	// The bubble term is `bubbleDensity * bubbleColour` on top of the scatter colour's sum.
	CHECK(nearVec3(scatter, sun * (settings.scatterColour * scatterWeight
		+ settings.bubbleColour * settings.bubbleDensity)));
	WaterSettings noBubbles = settings;
	noBubbles.bubbleDensity = 0.0f;
	CHECK(nearVec3(waterSubsurface(normal, light, view, 1.0f, sun, noBubbles),
		sun * settings.scatterColour * scatterWeight));
	// Radiance: F = 1 is the environment, F = 0 the scatter plus specular, foam wins last.
	const glm::fvec3 environment(0.5f, 0.6f, 0.7f);
	const glm::fvec3 specular(0.1f, 0.1f, 0.1f);
	CHECK(nearVec3(waterRadiance(1.0f, environment, scatter, glm::fvec3(0.0f), 0.0f, settings),
		environment));
	CHECK(nearVec3(waterRadiance(0.0f, environment, scatter, specular, 0.0f, settings), scatter + specular));
	CHECK(nearVec3(waterRadiance(0.5f, environment, scatter, specular, 1.0f, settings), settings.foamColour));
	// The reflection overload adds the screen-space reflection into the environment before F.
	CHECK(nearVec3(waterRadiance(1.0f, environment, glm::fvec3(0.2f), scatter, glm::fvec3(0.0f),
		0.0f, settings),
		environment + glm::fvec3(0.2f)));
	// Negative radiance is clamped before the foam mix.
	CHECK(waterRadiance(0.5f, glm::fvec3(-10.0f), glm::fvec3(-10.0f), glm::fvec3(0.0f), 0.0f,
			  settings)
		== glm::fvec3(0.0f));
}

TEST_CASE("WaterPass records one draw with the cascade arrays and the shadow slots",
		  "[ocean][water]")
{
	const MeshData grid = waterGridMesh(4u, 10.0f);
	CHECK(grid.vertexCount() == 25u);
	CHECK(grid.indexCount() == 96u);
	CHECK(grid.submeshes().size() == 1u);
	for (const std::uint32_t index : grid.indices()) {
		CHECK(index < grid.vertexCount());
	}
	float first[3] { 0.0f, 0.0f, 0.0f };
	std::memcpy(first, grid.vertexBytes().data(), sizeof(first));
	CHECK(first[0] == Catch::Approx(-5.0f));
	CHECK(first[1] == Catch::Approx(0.0f));
	CHECK(first[2] == Catch::Approx(-5.0f));
	// Zero divisions and extent still build one quad.
	CHECK(waterGridMesh(0u, 0.0f).indexCount() == 6u);

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	WaterPass pass = WaterPass::create(factory);
	REQUIRE(pass.isValid());
	const UploadedMesh uploaded = uploadMesh(commands, grid);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(grid);
	REQUIRE(ranges.size() == 1u);
	RenderTargetDescription targetDescription;
	targetDescription.width = 64;
	targetDescription.height = 32;
	const RenderTarget target = RenderTarget::create(factory, targetDescription);
	const FrameUniforms frame;

	CHECK_THROWS(pass.record(target, frame, 0u, 0u, uploaded.view(grid), ranges.front()));
	RenderTarget invalidTarget;
	CHECK_THROWS(pass.record(invalidTarget, frame, 1u, 2u, uploaded.view(grid), ranges.front()));
	WaterPass invalidPass;
	CHECK_FALSE(invalidPass.isValid());
	CHECK_THROWS(invalidPass.record(target, frame, 1u, 2u, uploaded.view(grid), ranges.front()));
	// No index range: nothing recorded.
	const std::size_t emptyBefore = writeOps(commands).size();
	pass.record(target, frame, 1u, 2u, uploaded.view(grid), MeshDrawRange {});
	CHECK(writeOps(commands).size() == emptyBefore);

	const std::size_t before = writeOps(commands).size();
	WaterDrawOptions options;
	options.cascades = 3u;
	options.patchSize = 100.0f;
	pass.record(target, frame, 41u, 42u, uploaded.view(grid), ranges.front(), options);
	const std::vector<Kld::GfxOp> all = writeOps(commands);
	const std::vector<Kld::GfxOp> ops(all.begin() + before, all.end());
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindUniformBuffer) == 2u);
	CHECK(countOps(ops, Kld::Opcode::BindSampler) == 3u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTriangles) == 1u);
	CHECK(countOps(ops, Kld::Opcode::DrawIndexedTrianglesInstanced) == 0u);
	const std::vector<Kld::GfxOp> textures = opsOf(ops, Kld::Opcode::BindTexture);
	REQUIRE(textures.size() == 10u);
	CHECK(textures[0].opt.opBindTexture.slot == 14u);
	CHECK(textures[0].opt.opBindTexture.texture == 41u);
	CHECK(textures[0].opt.opBindTexture.type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(textures[1].opt.opBindTexture.slot == 15u);
	CHECK(textures[1].opt.opBindTexture.texture == 42u);
	CHECK(textures[1].opt.opBindTexture.type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(textures[2].opt.opBindTexture.slot == 10u);
	CHECK(textures[2].opt.opBindTexture.type == Kld::TextureBindingType::TextureCube);
	CHECK(textures[2].opt.opBindTexture.texture != 0u);
	CHECK(textures[3].opt.opBindTexture.slot == 16u);
	CHECK(textures[3].opt.opBindTexture.type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(textures[3].opt.opBindTexture.texture != 0u); // 1x1 zero foam fallback
	CHECK(textures[4].opt.opBindTexture.slot == 17u);
	CHECK(textures[4].opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);
	CHECK(textures[4].opt.opBindTexture.texture != 0u); // 1x1 black reflection fallback
	const std::uint32_t shadowSlots[5] { 0u, 7u, 8u, 9u, 11u };
	for (std::size_t index = 0; index < 5u; ++index) {
		CHECK(textures[5u + index].opt.opBindTexture.slot == shadowSlots[index]);
		CHECK(textures[5u + index].opt.opBindTexture.texture != 0u);
		CHECK(textures[5u + index].opt.opBindTexture.type == Kld::TextureBindingType::Texture2D);
	}
	const std::vector<Kld::GfxOp> updates = opsOf(ops, Kld::Opcode::UpdateBufferObject);
	REQUIRE(updates.size() == 2u);
	const auto* block = static_cast<const WaterConstants*>(updates[1].opt.opUpdateBufferObject.data);
	REQUIRE(block != nullptr);
	CHECK(block->cascadeTiles.x == Catch::Approx(1.0f / 100.0f));
	CHECK(block->cascadeTiles.y == Catch::Approx(1.0f / 50.0f));
	CHECK(block->cascadeTiles.z == Catch::Approx(1.0f / 25.0f));
	CHECK(block->cascadeTiles.w == Catch::Approx(1.0f / 12.5f));
	CHECK(block->counts.x == 3u);
	CHECK(block->counts.y == 0u); // no foam texture bound: the shader sums the displacement alpha
	CHECK(block->surface.w == 0.0f); // no reflection strength
	CHECK(block->texelSize.x == Catch::Approx(1.0f / 64.0f));
	CHECK(block->texelSize.y == Catch::Approx(1.0f / 32.0f));
	// A foam array and a reflection target take slots 16 and 17 and set their flags.
	const std::size_t foamBefore = writeOps(commands).size();
	WaterDrawOptions withMaps = options;
	withMaps.foamTexture = 51u;
	withMaps.reflectionTexture = 52u;
	withMaps.reflectionStrength = 0.75f;
	pass.record(target, frame, 41u, 42u, uploaded.view(grid), ranges.front(), withMaps);
	const std::vector<Kld::GfxOp> mapped = opsSince(commands, foamBefore);
	const std::vector<Kld::GfxOp> mappedTextures = opsOf(mapped, Kld::Opcode::BindTexture);
	REQUIRE(mappedTextures.size() == 10u);
	CHECK(mappedTextures[3].opt.opBindTexture.texture == 51u);
	CHECK(mappedTextures[4].opt.opBindTexture.texture == 52u);
	const std::vector<Kld::GfxOp> mappedUpdates = opsOf(mapped, Kld::Opcode::UpdateBufferObject);
	const auto* mappedBlock =
		static_cast<const WaterConstants*>(mappedUpdates[1].opt.opUpdateBufferObject.data);
	REQUIRE(mappedBlock != nullptr);
	CHECK(mappedBlock->counts.y == 1u);
	CHECK(mappedBlock->surface.w == 0.75f);
	// The surface prepass (`recordSurface`): same mesh and constants, the surface pipeline, and
	// the vertex LOD bias lands in `displacement.w` for the vertex stage.
	CHECK(block->displacement.w == 0.0f);
	const std::size_t surfaceBefore = writeOps(commands).size();
	WaterDrawOptions surfaceOptions = options;
	surfaceOptions.vertexLodBias = 1.5f;
	pass.recordSurface(target, frame, 41u, 42u, uploaded.view(grid), ranges.front(),
		surfaceOptions);
	const std::vector<Kld::GfxOp> surfaceOps = opsSince(commands, surfaceBefore);
	CHECK(countOps(surfaceOps, Kld::Opcode::BeginRenderPass) == 1u);
	CHECK(countOps(surfaceOps, Kld::Opcode::BindPipeline) == 1u);
	CHECK(countOps(surfaceOps, Kld::Opcode::DrawIndexedTriangles) == 1u);
	CHECK(countOps(surfaceOps, Kld::Opcode::BindSampler) == 3u);
	const std::vector<Kld::GfxOp> surfaceUpdates =
		opsOf(surfaceOps, Kld::Opcode::UpdateBufferObject);
	REQUIRE(surfaceUpdates.size() == 2u);
	const auto* surfaceBlock =
		static_cast<const WaterConstants*>(surfaceUpdates[1].opt.opUpdateBufferObject.data);
	REQUIRE(surfaceBlock != nullptr);
	CHECK(surfaceBlock->displacement.w == Catch::Approx(1.5f));
	CHECK(surfaceBlock->cascadeTiles.x == Catch::Approx(1.0f / 100.0f));
	// The surface prepass validates its inputs exactly like the shading pass.
	CHECK_THROWS(pass.recordSurface(target, frame, 0u, 0u, uploaded.view(grid), ranges.front()));
	RenderTarget invalidSurfaceTarget;
	CHECK_THROWS(pass.recordSurface(invalidSurfaceTarget, frame, 41u, 42u, uploaded.view(grid),
		ranges.front()));
	const std::size_t surfaceEmptyBefore = writeOps(commands).size();
	pass.recordSurface(target, frame, 41u, 42u, uploaded.view(grid), MeshDrawRange {});
	CHECK(writeOps(commands).size() == surfaceEmptyBefore);
}

TEST_CASE("The foam diffusion spreads a spike periodically and leaves a flat field alone",
		  "[ocean][foam]")
{
	const std::uint32_t size = 4u;
	const std::vector<float> flat(16u, 0.25f);
	const std::vector<float> unchanged = diffuseOceanFoam(flat, size, 0.0f);
	REQUIRE(unchanged.size() == 16u);
	for (const float value : unchanged) {
		CHECK(value == Catch::Approx(0.25f));
	}
	for (const float value : diffuseOceanFoam(flat, size, 1.0f)) {
		CHECK(value == Catch::Approx(0.25f));
	}
	// A spike at (0, 0): the centre becomes its neighbours' mean, the four wrapped neighbours a
	// quarter of the spike.
	std::vector<float> spike(16u, 0.0f);
	spike[0] = 1.0f;
	const std::vector<float> spread = diffuseOceanFoam(spike, size, 1.0f);
	CHECK(spread[0] == Catch::Approx(0.0f));
	CHECK(spread[1] == Catch::Approx(0.25f));
	CHECK(spread[3] == Catch::Approx(0.25f));
	CHECK(spread[4] == Catch::Approx(0.25f));
	CHECK(spread[12] == Catch::Approx(0.25f));
	CHECK(spread[2] == Catch::Approx(0.0f));
	CHECK(spread[5] == Catch::Approx(0.0f));
	// Half the rate is the halfway blend.
	const std::vector<float> half = diffuseOceanFoam(spike, size, 0.5f);
	CHECK(half[1] == Catch::Approx(0.125f));
	CHECK(half[0] == Catch::Approx(0.5f));
	// The rate clamps to [0, 1], and a short or zero-sized input returns empty.
	CHECK(diffuseOceanFoam(spike, size, 2.0f)[1] == Catch::Approx(0.25f));
	CHECK(diffuseOceanFoam(spike, size, -1.0f)[0] == Catch::Approx(1.0f));
	CHECK(diffuseOceanFoam(std::span<const float>(spike).first(8), size, 0.5f).empty());
	CHECK(diffuseOceanFoam(spike, 0u, 0.5f).empty());
}

TEST_CASE("WaterPass emits OpDrawPatches with controlPoints=3 when dynamicTessellation is enabled",
	"[ocean][water][tess]")
{
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands);
	WaterPass water = WaterPass::create(factory);
	REQUIRE(water.isValid());
	REQUIRE(water.supportsTessellation());

	RenderTargetDescription desc;
	desc.width = 64;
	desc.height = 64;
	desc.colorFormat = Kld::TextureFormat::RGBA16F;
	desc.depth = true;
	const RenderTarget target = RenderTarget::create(factory, desc);
	const MeshData grid = waterGridMesh(2u, 20.0f);
	const UploadedMesh uploaded = uploadMesh(commands, grid);
	const std::vector<MeshDrawRange> ranges = drawRangesOf(grid);
	REQUIRE_FALSE(ranges.empty());

	FrameUniforms frame {};
	WaterDrawOptions options;
	options.dynamicTessellation = true;
	options.doubleSided = true;
	options.tessMinEdgeLength = 1.25f;
	options.tessDistanceScale = 0.08f;
	options.tessMaxFactor = 12.0f;

	const std::size_t beforeTess = writeOps(commands).size();
	water.record(target, frame, 42u, 43u, uploaded.view(grid), ranges.front(), options);
	const std::vector<Kld::GfxOp> tessOps = opsSince(commands, beforeTess);
	const std::vector<Kld::GfxOp> patches = opsOf(tessOps, Kld::Opcode::DrawPatches);
	REQUIRE(patches.size() == 1u);
	CHECK(patches.front().opt.opDrawPatches.controlPoints == 3u);
	CHECK(patches.front().opt.opDrawPatches.patchCount == ranges.front().indexCount / 3u);
	CHECK(countOps(tessOps, Kld::Opcode::DrawIndexedTriangles) == 0u);

	bool foundTessConstants = false;
	for (const Kld::GfxOp& op : opsOf(tessOps, Kld::Opcode::UpdateBufferObject)) {
		if (op.opt.opUpdateBufferObject.size == sizeof(WaterConstants)
			&& op.opt.opUpdateBufferObject.data != nullptr) {
			WaterConstants constants {};
			std::memcpy(&constants, op.opt.opUpdateBufferObject.data, sizeof(constants));
			if (constants.texelSize.z == Catch::Approx(1.25f)
				&& constants.texelSize.w == Catch::Approx(0.08f)
				&& constants.foamColour.w == Catch::Approx(12.0f)) {
				foundTessConstants = true;
			}
		}
	}
	CHECK(foundTessConstants);

	options.dynamicTessellation = false;
	const std::size_t beforeFlat = writeOps(commands).size();
	water.record(target, frame, 42u, 43u, uploaded.view(grid), ranges.front(), options);
	const std::vector<Kld::GfxOp> flatOps = opsSince(commands, beforeFlat);
	CHECK(countOps(flatOps, Kld::Opcode::DrawPatches) == 0u);
	CHECK(countOps(flatOps, Kld::Opcode::DrawIndexedTriangles) == 1u);
}
