#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvFft.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

constexpr float kOceanTwoPi = 6.283185307179586f;

float hash01(std::uint32_t x, std::uint32_t y) noexcept
{
	const float value = std::sin(float(x) * 12.9898f + float(y) * 78.233f) * 43758.5453f;
	return value - std::floor(value);
}

} // namespace

glm::fvec2 OceanSpectrum::at(std::uint32_t u, std::uint32_t v) const noexcept
{
	if (size == 0 || u >= size || v >= size || coefficients.size() < std::size_t(size) * size)
	return glm::fvec2(0.0f);
	return coefficients[std::size_t(v) * size + u];
}

OceanSpectrum buildOceanSpectrum(const OceanSettings& settings)
{
	OceanSpectrum result;
	if (settings.size == 0)
	return result;
	result.size = settings.size;
	result.coefficients.assign(std::size_t(settings.size) * settings.size, glm::fvec2(0.0f));
	const int half = static_cast<int>(settings.size) / 2;
	const float patch = std::max(settings.patchSize, 1e-4f);
	const glm::fvec2 wind = glm::length(settings.windDirection) > 1e-6f
	? glm::normalize(settings.windDirection) : glm::fvec2(1.0f, 0.0f);
	const float gravity = std::max(settings.gravity, 1e-4f);
	for (std::uint32_t v = 0; v < settings.size; ++v) {
		for (std::uint32_t u = 0; u < settings.size; ++u) {
			const float kx = float(static_cast<int>(u) - half) * kOceanTwoPi / patch;
			const float ky = float(static_cast<int>(v) - half) * kOceanTwoPi / patch;
			const float kLength = std::sqrt(kx * kx + ky * ky);
			if (kLength <= 1e-6f) {
				result.coefficients[std::size_t(v) * settings.size + u] = glm::fvec2(0.0f);
				continue;
			}
			const float windAlign = (kx * wind.x + ky * wind.y) / kLength;
			const float directional = std::max(0.0f, windAlign * windAlign);
			const float amplitude = settings.amplitude
			 * std::exp(-0.5f * kLength * kLength * 0.02f)
			 * std::pow(std::max(directional, 1e-4f), 0.5f) / float(settings.size);
			const float phase = hash01(u, v) * kOceanTwoPi;
			const float omega = std::sqrt(gravity * kLength) * (1.0f + 0.1f * settings.windSpeed);
			const float angle = omega * settings.time + phase;
			result.coefficients[std::size_t(v) * settings.size + u] =
			glm::fvec2(std::cos(angle) * amplitude, std::sin(angle) * amplitude);
		}
	}
	return result;
}

std::vector<float> inverseDftHeights(const OceanSpectrum& spectrum)
{
	if (spectrum.size == 0 || spectrum.coefficients.size() < std::size_t(spectrum.size) * spectrum.size)
	return {};
	const std::uint32_t n = spectrum.size;
	std::vector<float> heights(std::size_t(n) * n, 0.0f);
	for (std::uint32_t y = 0; y < n; ++y) {
		for (std::uint32_t x = 0; x < n; ++x) {
			float height = 0.0f;
			for (std::uint32_t v = 0; v < n; ++v) {
				for (std::uint32_t u = 0; u < n; ++u) {
					const float angle = kOceanTwoPi
					 * (float(u) * float(x) + float(v) * float(y)) / float(n);
					const glm::fvec2 coefficient = spectrum.at(u, v);
					height += coefficient.x * std::cos(angle) - coefficient.y * std::sin(angle);
				}
			}
			heights[std::size_t(y) * n + x] = height;
		}
	}
	return heights;
}

glm::fvec2 forwardDft(const std::vector<float>& heights, std::uint32_t size,
	std::uint32_t u, std::uint32_t v)
{
	if (size == 0 || heights.size() < std::size_t(size) * size || u >= size || v >= size)
	return glm::fvec2(0.0f);
	float real = 0.0f;
	float imaginary = 0.0f;
	for (std::uint32_t y = 0; y < size; ++y) {
		for (std::uint32_t x = 0; x < size; ++x) {
			const float angle = kOceanTwoPi
			 * (float(u) * float(x) + float(v) * float(y)) / float(size);
			const float height = heights[std::size_t(y) * size + x];
			real += height * std::cos(angle);
			imaginary -= height * std::sin(angle);
		}
	}
	const float inverse = 1.0f / float(size * size);
	return glm::fvec2(real * inverse, imaginary * inverse);
}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
			Kld::StorageBufferBindingLayout { 0, 8, Kld::StorageAccess::ReadOnly,
				Kld::ShaderStage::Compute },
			Kld::StorageBufferBindingLayout { 1, 16, Kld::StorageAccess::ReadOnly,
				Kld::ShaderStage::Compute },
			Kld::StorageBufferBindingLayout { 2, 4, Kld::StorageAccess::ReadWrite,
				Kld::ShaderStage::Compute },
		} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

OceanComputePass::OceanComputePass() = default;
OceanComputePass::~OceanComputePass() = default;
OceanComputePass::OceanComputePass(OceanComputePass&&) noexcept = default;
OceanComputePass& OceanComputePass::operator=(OceanComputePass&&) noexcept = default;

OceanComputePass OceanComputePass::create(ResourceFactory& factory, std::uint32_t size)
{
	if (size == 0)
	throw std::invalid_argument("OceanComputePass: size must be non-zero");
	OceanComputePass pass;
	pass.factory_ = &factory;
	pass.size_ = size;
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("ocean.comp");
	layout->shader = compute.descriptor();
	layout->storage[0].size = size * size * static_cast<std::uint32_t>(sizeof(glm::fvec2));
	layout->storage[1].size = 16u;
	layout->storage[2].size = size * size * static_cast<std::uint32_t>(sizeof(float));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteOcean", &layout->shader,
		&layout->binding);
	pass.spectrum_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.heights_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	pass.spectrumData_.assign(std::size_t(size) * size, glm::fvec2(0.0f));
	pass.heightData_.assign(std::size_t(size) * size, 0.0f);
	return pass;
}

void OceanComputePass::record(CommandBuffer& commands, const OceanSpectrum& spectrum)
{
	if (!isValid())
	return;
	if (spectrum.size != size_)
	throw std::invalid_argument("OceanComputePass: spectrum size does not match the pass");
	spectrumData_ = spectrum.coefficients;
	const std::uint32_t spectrumBytes = size_ * size_
	 * static_cast<std::uint32_t>(sizeof(glm::fvec2));
	const std::uint32_t heightBytes = size_ * size_
	 * static_cast<std::uint32_t>(sizeof(float));
	const std::array<std::uint32_t, 4> parameters { size_, 0u, 0u, 0u };
	spectrum_.update(0, spectrumBytes, spectrumData_.data());
	settings_.update(0, 16u, parameters.data());
	commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, spectrum_.id(), 0, spectrumBytes,
					Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, settings_.id(), 0, 16u,
					Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 2, heights_.id(), 0, heightBytes,
					Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (size_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, groups, 1u } } });
}



namespace {

/// @brief Complex product of two `(real, imaginary)` pairs.
glm::fvec2 complexMultiply(glm::fvec2 a, glm::fvec2 b) noexcept
{
	return glm::fvec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

/// @brief Complex product with a real scalar.
glm::fvec2 complexScale(glm::fvec2 value, float scale) noexcept
{
	return glm::fvec2(value.x * scale, value.y * scale);
}

/**
 * @brief One uniform hash sample for the Box-Muller pair of `(u, v)` in @p cascade.
 *
 * The shader twin is `procCellRandom2D(int(u), int(v), seed + cascade * 7919 + sample * 104729)`
 * over `procedural_noise.hlsl`'s hash, i.e. `Euph::Util::Noise::cellRandom2D` here.
 */
float oceanUniform(std::uint32_t u, std::uint32_t v, std::uint32_t cascade, std::uint32_t sample,
	std::uint32_t seed) noexcept
{
	return Euph::Util::Noise::cellRandom2D(static_cast<std::int32_t>(u),
		static_cast<std::int32_t>(v), seed + cascade * 7919u + sample * 104729u);
}

/// @brief Box-Muller: two `[0, 1)` uniforms become two standard normal samples.
glm::fvec2 boxMuller(float u1, float u2) noexcept
{
	const float radius = std::sqrt(-2.0f * std::log(std::max(u1, 1.0e-6f)));
	const float theta = kOceanTwoPi * u2;
	return glm::fvec2(radius * std::cos(theta), radius * std::sin(theta));
}

/// @brief Fourth-order fit of the `cos^{2s}` normalisation constant (A-WA `NormalizationFactor`).
float cosineSpreadNormalisation(float s) noexcept
{
	const float s2 = s * s;
	const float s3 = s2 * s;
	const float s4 = s3 * s;
	if (s < 5.0f) {
		return -0.000564f * s4 + 0.00776f * s3 - 0.044f * s2 + 0.192f * s + 0.163f;
	}
	return -4.80e-08f * s4 + 1.07e-05f * s3 - 9.53e-04f * s2 + 5.90e-02f * s + 3.93e-01f;
}

/// @brief The spread exponent `s(ω)` of the `cos^{2s}` lobe (A-WA `SpreadPower` plus swell).
float spreadPower(float omega, const OceanSpectrumSettings& spectrum) noexcept
{
	const float peak = std::max(spectrum.peakOmega, 1.0e-4f);
	const float ratio = omega / peak;
	const float power = omega > peak ? 9.77f * std::pow(std::abs(ratio), -2.5f)
	: 6.97f * std::pow(std::abs(ratio), 5.0f);
	return power + 16.0f * std::tanh(std::min(ratio, 20.0f)) * spectrum.swell * spectrum.swell;
}

} // namespace

float oceanCascadePatchSize(std::uint32_t cascade, const OceanSettings& settings) noexcept
{
	const float base = std::max(settings.patchSize, 1.0e-4f);
	const std::uint32_t shift = std::min(cascade, 16u);
	return base / float(1u << shift);
}

float tmaCorrection(float omega, const OceanSettings& settings) noexcept
{
	const float gravity = std::max(settings.gravity, 1.0e-4f);
	const float omegaH = omega * std::sqrt(std::max(settings.depth, 0.0f) / gravity);
	if (omegaH <= 1.0f) {
		return 0.5f * omegaH * omegaH;
	}
	if (omegaH < 2.0f) {
		const float delta = 2.0f - omegaH;
		return 1.0f - 0.5f * delta * delta;
	}
	return 1.0f;
}

float jonswapSpectrum(float omega, const OceanSpectrumSettings& spectrum,
	const OceanSettings& settings) noexcept
{
	if (!(omega > 0.0f)) {
		return 0.0f;
	}
	const float peak = std::max(spectrum.peakOmega, 1.0e-4f);
	const float sigma = omega <= peak ? 0.07f : 0.09f;
	const float delta = omega - peak;
	const float exponent = -(delta * delta) / (2.0f * sigma * sigma * peak * peak);
	const float ratio = peak / omega;
	const float ratio2 = ratio * ratio;
	const float gravity = std::max(settings.gravity, 1.0e-4f);
	const float inverseOmega = 1.0f / omega;
	return spectrum.scale * tmaCorrection(omega, settings) * spectrum.alpha * gravity * gravity
	 * std::pow(inverseOmega, 5.0f) * std::exp(-1.25f * ratio2 * ratio2)
	 * std::pow(std::max(spectrum.gamma, 1.0f), std::exp(exponent));
}

float directionalSpread(float theta, float omega, const OceanSpectrumSettings& spectrum) noexcept
{
	const float s = spreadPower(omega, spectrum);
	const float cosine2s = cosineSpreadNormalisation(s)
	 * std::pow(std::abs(std::cos(0.5f * (theta - spectrum.angle))), 2.0f * s);
	const float cosine2 = (2.0f / 3.1415f) * std::cos(theta) * std::cos(theta);
	return cosine2 + (cosine2s - cosine2) * spectrum.spreadBlend;
}

float shortWavesFade(float kLength, const OceanSpectrumSettings& spectrum) noexcept
{
	const float fade = spectrum.shortWavesFade * kLength;
	return std::exp(-fade * fade);
}

float dispersion(float kLength, const OceanSettings& settings) noexcept
{
	const float gravity = std::max(settings.gravity, 1.0e-4f);
	const float depth = std::max(settings.depth, 0.0f);
	const float k = std::max(kLength, 0.0f);
	return std::sqrt(gravity * k * std::tanh(std::min(k * depth, 20.0f)));
}

float dispersionDerivative(float kLength, const OceanSettings& settings) noexcept
{
	const float gravity = std::max(settings.gravity, 1.0e-4f);
	const float depth = std::max(settings.depth, 0.0f);
	const float k = std::max(kLength, 0.0f);
	const float kd = k * depth;
	const float th = std::tanh(std::min(kd, 20.0f));
	const float ch = std::cosh(kd);
	const float omega = dispersion(k, settings);
	if (!(omega > 0.0f) || !std::isfinite(ch)) {
		return 0.0f;
	}
	const float sech2 = 1.0f / (ch * ch);
	return gravity * (depth * k * sech2 + th) / omega / 2.0f;
}


float quantisedDispersion(float kLength, const OceanSettings& settings) noexcept
{
	const float repeat = std::max(settings.repeatTime, 1.0e-4f);
	const float w0 = kOceanTwoPi / repeat;
	if (!(w0 > 0.0f)) {
		return 0.0f;
	}
	const float gravity = std::max(settings.gravity, 1.0e-4f);
	const float k = std::max(kLength, 0.0f);
	return std::floor(std::sqrt(gravity * k) / w0) * w0;
}

glm::fvec2 initialSpectrumCoefficient(std::uint32_t u, std::uint32_t v, std::uint32_t cascade,
	const OceanSettings& settings)
{
	if (settings.size == 0u) {
		return glm::fvec2(0.0f);
	}
	const float halfN = 0.5f * float(settings.size);
	const float deltaK = kOceanTwoPi / oceanCascadePatchSize(cascade, settings);
	const glm::fvec2 k((float(u) - halfN) * deltaK, (float(v) - halfN) * deltaK);
	const float kLength = glm::length(k);
	if (!(kLength > 1.0e-6f) || kLength < settings.lowCutoff || kLength > settings.highCutoff) {
		return glm::fvec2(0.0f);
	}
	const OceanSpectrumSettings& spectrum = settings.spectrum[std::min(cascade, 3u)];
	const glm::fvec2 gauss1 = boxMuller(oceanUniform(u, v, cascade, 0u, settings.seed),
		oceanUniform(u, v, cascade, 1u, settings.seed));
	const glm::fvec2 gauss2 = boxMuller(oceanUniform(u, v, cascade, 2u, settings.seed),
		oceanUniform(u, v, cascade, 3u, settings.seed));
	const float omega = dispersion(kLength, settings);
	const float dOmega = dispersionDerivative(kLength, settings);
	const float theta = std::atan2(k.y, k.x);
	const float spectrumValue = std::max(0.0f, jonswapSpectrum(omega, spectrum, settings)
		 * directionalSpread(theta, omega, spectrum) * shortWavesFade(kLength, spectrum));
	const float amplitude = std::sqrt(
		2.0f * spectrumValue * std::abs(dOmega) / kLength * deltaK * deltaK);
	if (!std::isfinite(amplitude)) {
		return glm::fvec2(0.0f);
	}
	return glm::fvec2(gauss2.x, gauss1.y) * amplitude;
}

std::array<OceanSpectrumSettings, 4> oceanCascadeSpectra(const OceanSettings& settings,
	const OceanWindSea& sea) noexcept
{
	std::array<OceanSpectrumSettings, 4> spectra {};
	const float size = float(std::max(settings.size, 1u));
	const float peakFactor = std::max(sea.peakFactor, 0.0f);
	const float fade = std::max(sea.shortWavesFade, 0.0f);
	for (std::uint32_t cascade = 0u; cascade < spectra.size(); ++cascade) {
		const float deltaK = kOceanTwoPi / oceanCascadePatchSize(cascade, settings);
		const float nyquist = 0.5f * size * deltaK;
		OceanSpectrumSettings& spectrum = spectra[cascade];
		spectrum.scale = 1.0f;
		spectrum.angle = sea.windDirection;
		spectrum.spreadBlend = std::clamp(sea.spreadBlend, 0.0f, 1.0f);
		spectrum.swell = std::max(sea.swell, 0.0f);
		spectrum.alpha = std::max(sea.alpha, 0.0f);
		spectrum.peakOmega = peakFactor * dispersion(deltaK, settings);
		spectrum.gamma = std::max(sea.gamma, 1.0f);
		spectrum.shortWavesFade = fade / std::max(nyquist, 1.0e-6f);
	}
	return spectra;
}

OceanSpectrumTexel evolveSpectrum(glm::fvec2 h0, glm::fvec2 h0Conjugate, glm::fvec2 k, float time,
	const OceanSettings& settings) noexcept
{
	OceanSpectrumTexel result;
	const float kLength = glm::length(k);
	const float kMagRcp = kLength > 1.0e-4f ? 1.0f / kLength : 1.0f;
	const float phase = quantisedDispersion(kLength, settings) * time;
	const glm::fvec2 euler(std::cos(phase), std::sin(phase));
	const glm::fvec2 htilde = complexMultiply(h0, euler)
	+ complexMultiply(h0Conjugate, glm::fvec2(euler.x, -euler.y));
	const glm::fvec2 ih(-htilde.y, htilde.x);
	const glm::fvec2 displacementX = complexScale(ih, k.x * kMagRcp);
	const glm::fvec2 displacementZ = complexScale(ih, k.y * kMagRcp);
	const glm::fvec2 displacementY = htilde;
	const glm::fvec2 displacementY_dx = complexScale(ih, k.x);
	const glm::fvec2 displacementY_dz = complexScale(ih, k.y);
	const glm::fvec2 displacementX_dx = complexScale(htilde, -k.x * k.x * kMagRcp);
	const glm::fvec2 displacementZ_dz = complexScale(htilde, -k.y * k.y * kMagRcp);
	const glm::fvec2 displacementZ_dx = complexScale(htilde, -k.x * k.y * kMagRcp);
	// The A-WA packing: two complex fields per plane, so one float4 carries two of them.
	const glm::fvec2 p0(displacementX.x - displacementZ.y, displacementX.y + displacementZ.x);
	const glm::fvec2 p1(displacementY.x - displacementZ_dx.y, displacementY.y + displacementZ_dx.x);
	const glm::fvec2 p2(displacementY_dx.x - displacementY_dz.y, displacementY_dx.y + displacementY_dz.x);
	const glm::fvec2 p3(displacementX_dx.x - displacementZ_dz.y, displacementX_dx.y + displacementZ_dz.x);
	result.displacementPair = glm::fvec4(p0.x, p0.y, p1.x, p1.y);
	result.slopePair = glm::fvec4(p2.x, p2.y, p3.x, p3.y);
	return result;
}

OceanCascadeMaps assembleOceanMaps(std::span<const glm::fvec4> displacementPair,
	std::span<const glm::fvec4> slopePair, std::span<const float> previousFoam, std::uint32_t size,
	const OceanSettings& settings)
{
	OceanCascadeMaps maps;
	if (size == 0u || displacementPair.size() < std::size_t(size) * size
		|| slopePair.size() < std::size_t(size) * size) {
		return maps;
	}
	maps.size = size;
	const std::size_t count = std::size_t(size) * size;
	maps.displacement.assign(count, glm::fvec4(0.0f));
	maps.slopes.assign(count, glm::fvec2(0.0f));
	maps.buoyancy.assign(count, 0.0f);
	const float lambdaX = settings.choppiness;
	const float lambdaZ = settings.choppiness;
	const float decay = std::exp(-settings.foamDecay);
	for (std::uint32_t y = 0; y < size; ++y) {
		for (std::uint32_t x = 0; x < size; ++x) {
			const std::size_t index = std::size_t(y) * size + x;
			// The spectrum's zero frequency sits at `size / 2`, so the spatial field is shifted by
			// half a period: `(-1)^(x + y)` moves it back (A-WA `Permute`).
			const float parity = ((x + y) % 2u == 0u) ? 1.0f : -1.0f;
			const glm::fvec4 plane = displacementPair[index] * parity;
			const glm::fvec4 slopePlane = slopePair[index] * parity;
			const glm::fvec2 dxdz(plane.x, plane.y);
			const glm::fvec2 dydxz(plane.z, plane.w);
			const glm::fvec2 dyxdyz(slopePlane.x, slopePlane.y);
			const glm::fvec2 dxxdzz(slopePlane.z, slopePlane.w);
			const float jacobian = (1.0f + lambdaX * dxxdzz.x) * (1.0f + lambdaZ * dxxdzz.y)
			- lambdaX * lambdaZ * dydxz.y * dydxz.y;
			const glm::fvec3 displacement(lambdaX * dxdz.x, dydxz.x, lambdaZ * dxdz.y);
			const glm::fvec2 slopes(dyxdyz.x / (1.0f + std::abs(lambdaX * dxxdzz.x)),
				dyxdyz.y / (1.0f + std::abs(lambdaZ * dxxdzz.y)));
			float foam = index < previousFoam.size() ? previousFoam[index] : 0.0f;
			foam = Elv::Util::clamp01(foam * decay);
			const float biased = std::max(0.0f, -(jacobian - settings.foamBias));
			if (biased > settings.foamThreshold) {
				foam += settings.foamAdd * biased;
			}
			foam = Elv::Util::clamp01(foam);
			maps.displacement[index] = glm::fvec4(displacement, foam);
			maps.slopes[index] = slopes;
			maps.buoyancy[index] = displacement.y;
		}
	}
	return maps;
}

float oceanHeightAt(const OceanSpectrum& spectrum, float x, float z)
{
	if (spectrum.size == 0u
		|| spectrum.coefficients.size() < std::size_t(spectrum.size) * spectrum.size) {
		return 0.0f;
	}
	const std::uint32_t n = spectrum.size;
	const float fn = float(n);
	float height = 0.0f;
	for (std::uint32_t v = 0; v < n; ++v) {
		for (std::uint32_t u = 0; u < n; ++u) {
			const float angle = kOceanTwoPi * (float(u) * x + float(v) * z) / fn;
			const glm::fvec2 coefficient = spectrum.at(u, v);
			height += coefficient.x * std::cos(angle) - coefficient.y * std::sin(angle);
		}
	}
	return height;
}

std::vector<float> diffuseOceanFoam(std::span<const float> foam, std::uint32_t size, float rate)
{
	if (size == 0u || foam.size() < std::size_t(size) * size) {
		return {};
	}
	const float blend = std::clamp(rate, 0.0f, 1.0f);
	std::vector<float> result(std::size_t(size) * size, 0.0f);
	for (std::uint32_t y = 0; y < size; ++y) {
		for (std::uint32_t x = 0; x < size; ++x) {
			const std::uint32_t left = (x + size - 1u) % size;
			const std::uint32_t right = (x + 1u) % size;
			const std::uint32_t up = (y + size - 1u) % size;
			const std::uint32_t down = (y + 1u) % size;
			const float centre = foam[std::size_t(y) * size + x];
			const float mean = 0.25f * (foam[std::size_t(y) * size + left]
				+ foam[std::size_t(y) * size + right] + foam[std::size_t(up) * size + x]
				+ foam[std::size_t(down) * size + x]);
			result[std::size_t(y) * size + x] = Elv::Util::clamp01(centre + (mean - centre) * blend);
		}
	}
	return result;
}


namespace {

/// @brief Heap layout block: the ocean create ops keep pointers into it until submission.
struct OceanKernelLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
			Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(OceanFftBlock)),
				Kld::ShaderStage::Compute },
		} };
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
			Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
				Kld::ShaderStage::Compute },
			Kld::StorageBufferBindingLayout { 1, 0, Kld::StorageAccess::ReadOnly,
				Kld::ShaderStage::Compute },
		} };
	std::array<Kld::StorageImageBindingLayout, 3> images { {
			Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::ReadWrite,
				Kld::ShaderStage::Compute, 1u },
			Kld::StorageImageBindingLayout { 1, Kld::StorageAccess::ReadWrite,
				Kld::ShaderStage::Compute, 1u },
			Kld::StorageImageBindingLayout { 2, Kld::StorageAccess::WriteOnly,
				Kld::ShaderStage::Compute, 1u },
		} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Creates one ocean kernel pipeline: the shared block plus its buffers and images.
Lotte::ComputePipeline makeOceanKernel(ResourceFactory& factory, const char* shaderName,
	const char* debugName, std::uint32_t storageCount, Kld::StorageAccess firstAccess,
	std::uint32_t firstBytes, Kld::StorageAccess secondAccess, std::uint32_t secondBytes,
	std::uint32_t imageCount, Kld::StorageAccess secondImageAccess = Kld::StorageAccess::ReadWrite)
{
	auto layout = std::make_shared<OceanKernelLayout>();
	layout->shader = embeddedShader(shaderName).descriptor();
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1u;
	if (storageCount > 0u) {
		layout->storage[0].access = firstAccess;
		layout->storage[0].size = firstBytes;
		layout->binding.storageBuffers = layout->storage.data();
		layout->binding.storageBufferCount = 1u;
	}
	if (storageCount > 1u) {
		layout->storage[1].access = secondAccess;
		layout->storage[1].size = secondBytes;
		layout->binding.storageBufferCount = 2u;
	}
	if (imageCount > 0u) {
		layout->images[1].access = secondImageAccess;
		layout->binding.storageImages = layout->images.data();
		layout->binding.storageImageCount = imageCount;
	}
	factory.retain(layout);
	return factory.createComputePipeline(debugName, &layout->shader, &layout->binding);
}

} // namespace

OceanFftPass::OceanFftPass() = default;
OceanFftPass::~OceanFftPass() = default;
OceanFftPass::OceanFftPass(OceanFftPass&&) noexcept = default;
OceanFftPass& OceanFftPass::operator=(OceanFftPass&&) noexcept = default;

OceanFftPass OceanFftPass::create(ResourceFactory& factory, std::uint32_t size,
	std::uint32_t cascades)
{
	static_assert(sizeof(OceanFftBlock) == 208,
		"the ocean block must stay one 208-byte uniform block");
	if (!Elv::Util::isPowerOfTwo(size) || size < 4u || size > 256u) {
		throw std::invalid_argument("OceanFftPass: size must be a power of two in [4, 256]");
	}
	if (cascades == 0u || cascades > 4u) {
		throw std::invalid_argument("OceanFftPass: cascades must be in [1, 4]");
	}
	const std::uint32_t texels = size * size;
	const std::uint32_t h0Bytes = cascades * texels * 8u;
	const std::uint32_t spectrumBytes = cascades * 2u * texels * 16u;
	OceanFftPass pass;
	pass.factory_ = &factory;
	pass.size_ = size;
	pass.cascades_ = cascades;
	for (std::uint32_t index = 0; index < kBlockCount; ++index) {
		pass.blockData_[index] = std::make_shared<OceanFftBlock>();
		pass.blocks_[index] = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(OceanFftBlock)), Kld::BUFFER_USAGE_UNIFORM,
			pass.blockData_[index].get(), pass.blockData_[index]);
	}
	pass.initialSpectrum_ = factory.createBuffer(h0Bytes, Kld::BUFFER_USAGE_STORAGE);
	pass.spectrum_ = factory.createBuffer(spectrumBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.spectrumPipeline_ = makeOceanKernel(factory, "ocean_spectrum.comp",
		"LotteOceanSpectrum", 1u, Kld::StorageAccess::ReadWrite, h0Bytes,
		Kld::StorageAccess::ReadOnly, 0u, 0u);
	pass.evolvePipeline_ = makeOceanKernel(factory, "ocean_evolve.comp", "LotteOceanEvolve", 2u,
		Kld::StorageAccess::ReadOnly, h0Bytes, Kld::StorageAccess::ReadWrite, spectrumBytes, 0u);
	pass.fftPipeline_ = makeOceanKernel(factory, "ocean_fft.comp", "LotteOceanFft", 1u,
		Kld::StorageAccess::ReadWrite, spectrumBytes, Kld::StorageAccess::ReadOnly, 0u, 0u);
	pass.assemblePipeline_ = makeOceanKernel(factory, "ocean_assemble.comp",
		"LotteOceanAssemble", 1u, Kld::StorageAccess::ReadOnly, spectrumBytes,
		Kld::StorageAccess::ReadOnly, 0u, 3u);
	pass.foamPipeline_ = makeOceanKernel(factory, "ocean_foam.comp", "LotteOceanFoam", 0u,
		Kld::StorageAccess::ReadOnly, 0u, Kld::StorageAccess::ReadOnly, 0u, 2u,
		Kld::StorageAccess::WriteOnly);
	StorageTextureArrayDescription displacementDescription;
	displacementDescription.width = static_cast<std::uint16_t>(size);
	displacementDescription.height = static_cast<std::uint16_t>(size);
	displacementDescription.layers = static_cast<std::uint16_t>(cascades);
	displacementDescription.format = Kld::TextureFormat::RGBA32F;
	// A mip chain per array: the vertex stage displaces the mesh from a fixed lattice and the
	// fragment stage samples the slopes and foam per pixel, so both need the filtered levels or
	// the fine cascades alias (a slowly rotating moire on the vertices, pixelated foam).
	std::uint8_t mipLevels = 1;
	for (std::uint32_t extent = size; extent > 1u; extent /= 2u) {
		++mipLevels;
	}
	displacementDescription.mipLevels = mipLevels;
	pass.displacement_ = StorageTextureArray::create(factory, displacementDescription);
	StorageTextureArrayDescription slopeDescription = displacementDescription;
	slopeDescription.format = Kld::TextureFormat::RG32F;
	pass.slopes_ = StorageTextureArray::create(factory, slopeDescription);
	StorageTextureArrayDescription foamDescription = displacementDescription;
	foamDescription.format = Kld::TextureFormat::R32F;
	pass.foam_ = StorageTextureArray::create(factory, foamDescription);
	StorageTargetDescription buoyancyDescription;
	buoyancyDescription.width = static_cast<std::uint16_t>(size);
	buoyancyDescription.height = static_cast<std::uint16_t>(size);
	buoyancyDescription.format = Kld::TextureFormat::R32F;
	pass.buoyancy_ = StorageTarget::create(factory, buoyancyDescription);
	return pass;
}

bool OceanFftPass::isValid() const noexcept
{
	return factory_ != nullptr && spectrumPipeline_.id() != 0 && evolvePipeline_.id() != 0
	&& fftPipeline_.id() != 0 && assemblePipeline_.id() != 0 && foamPipeline_.id() != 0
	&& displacement_.isValid() && slopes_.isValid() && foam_.isValid()
	&& buoyancy_.isValid();
}


void OceanFftPass::record(CommandBuffer& commands, const OceanSettings& settings)
{
	if (!isValid()) {
		throw std::logic_error("OceanFftPass: the pass is invalid");
	}
	if (settings.size != size_) {
		throw std::invalid_argument("OceanFftPass: settings.size does not match the pass");
	}
	if (settings.cascades == 0u || settings.cascades > cascades_) {
		throw std::invalid_argument("OceanFftPass: settings.cascades does not fit the pass");
	}
	const std::uint32_t texels = size_ * size_;
	const std::uint32_t h0Bytes = cascades_ * texels * 8u;
	const std::uint32_t spectrumBytes = cascades_ * 2u * texels * 16u;
	const std::uint32_t blockBytes = static_cast<std::uint32_t>(sizeof(OceanFftBlock));
	const std::uint32_t groups = (size_ + 7u) / 8u;

	// Every copy carries this frame's settings; only the FFT copies differ (`layout.w` selects
	// rows or columns). See `kBlockCount`: the backend reads the upload's bytes at submit time,
	// so each dispatch needs its own buffer.
	for (std::uint32_t index = 0; index < kBlockCount; ++index) {
		OceanFftBlock& block = *blockData_[index];
		block.ocean = glm::fvec4(settings.gravity, settings.depth, settings.lowCutoff,
			settings.highCutoff);
		block.timing = glm::fvec4(settings.frameTime, settings.repeatTime, settings.choppiness,
			foamPrimed_ ? 1.0f : 0.0f);
		block.foam = glm::fvec4(settings.foamDecay, settings.foamAdd, settings.foamThreshold,
			settings.foamBias);
		block.layout = glm::uvec4(size_, cascades_, settings.seed, 0u);
		block.patch = glm::fvec4(settings.patchSize,
			std::clamp(settings.foamDiffusion, 0.0f, 1.0f), 0.0f, 0.0f);
		for (std::uint32_t cascade = 0; cascade < 4u; ++cascade) {
			const OceanSpectrumSettings& spectrum = settings.spectrum[cascade];
			block.spectrum[cascade].shape = glm::fvec4(spectrum.scale, spectrum.angle,
				spectrum.spreadBlend, spectrum.swell);
			block.spectrum[cascade].waves = glm::fvec4(spectrum.alpha, spectrum.peakOmega,
				spectrum.gamma, spectrum.shortWavesFade);
		}
	}
	// Copies: 0 = initial spectrum, 1 = evolve, 2 = FFT rows, 3 = FFT columns, 4 = assemble/foam.
	blockData_[3]->layout.w = 1u;
	for (std::uint32_t index = 0; index < kBlockCount; ++index) {
		blocks_[index].update(0, blockBytes, blockData_[index].get());
	}
	const auto bindBlock = [&](std::uint32_t index) {
		commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 0, blocks_[index].id(), 0, blockBytes } } });
	};

	// 1. The initial spectrum h0(k), one texel per (u, v) and cascade.
	commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { spectrumPipeline_.id() } } });
	bindBlock(0u);
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, initialSpectrum_.id(), 0, h0Bytes,
					Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, groups, 1u } } });

	// 2. The conjugate pair becomes the evolved displacement/slope pairs.
	commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { evolvePipeline_.id() } } });
	bindBlock(1u);
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, initialSpectrum_.id(), 0, h0Bytes,
					Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, spectrum_.id(), 0, spectrumBytes,
					Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, groups, 1u } } });

	// 3. The radix-2 FFT: rows (direction 0), then columns (direction 1); one group per line.
	for (std::uint32_t direction = 0; direction < 2u; ++direction) {
		commands.push({ Kld::Opcode::BindComputePipeline,
				{ .opBindComputePipeline = { fftPipeline_.id() } } });
		// Copy 2 has `layout.w == 0` (rows), copy 3 `layout.w == 1` (columns).
		bindBlock(2u + direction);
		commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 0, spectrum_.id(), 0, spectrumBytes,
						Kld::StorageAccess::ReadWrite } } });
		commands.push({ Kld::Opcode::DispatchCompute,
				{ .opDispatchCompute = { 2u * cascades_ * size_, 1u, 1u } } });
	}

	// 4. Assemble every cascade in one dispatch: the outputs are layered storage images.
	commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { assemblePipeline_.id() } } });
	bindBlock(4u);
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, spectrum_.id(), 0, spectrumBytes,
					Kld::StorageAccess::ReadOnly } } });
	recordBindStorageImage(commands, displacement_.imageHandle(), 0u, 0u, true,
		Kld::StorageAccess::ReadWrite);
	recordBindStorageImage(commands, slopes_.imageHandle(), 1u, 0u, true,
		Kld::StorageAccess::ReadWrite);
	recordBindStorageImage(commands, buoyancy_.imageHandle(), 2u, 0u, false,
		Kld::StorageAccess::WriteOnly);
	commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, groups, 1u } } });

	// 5. The foam diffusion: the assembled foam field (displacement alpha) spreads into the foam
	// array the water shader samples.
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { foamPipeline_.id() } } });
	bindBlock(4u);
	recordBindStorageImage(commands, displacement_.imageHandle(), 0u, 0u, true,
		Kld::StorageAccess::ReadOnly);
	recordBindStorageImage(commands, foam_.imageHandle(), 1u, 0u, true,
		Kld::StorageAccess::WriteOnly);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groups, groups, 1u } } });

	// 6. The filtered levels of the three arrays: level 0 is what the compute dispatches wrote,
	// the rest is generated here so a sampler reads the cascade at the resolution it needs.
	displacement_.generateMipmaps();
	slopes_.generateMipmaps();
	foam_.generateMipmaps();

	// 7. Publish the outputs to the vertex and fragment stages that sample them.
	const std::array<Kld::HandleId, 4> outputs {
		displacement_.imageHandle(), slopes_.imageHandle(), buoyancy_.imageHandle(),
		foam_.imageHandle()
	};
	for (const Kld::HandleId handle : outputs) {
		recordImageBarrier(commands, handle, Kld::ResourceState::ShaderWrite,
			Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_VERTEX_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	}
	foamPrimed_ = true;
}

} // namespace Gfx
} // namespace Lotte
