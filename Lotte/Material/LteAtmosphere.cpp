#include <Lotte/Material/LteAtmosphere.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {
namespace {

constexpr float kPi = 3.141592653589793f;

float rayleighPhase(float cosTheta) noexcept
{
	return 3.0f / (16.0f * kPi) * (1.0f + cosTheta * cosTheta);
}

float miePhase(float cosTheta, float anisotropy) noexcept
{
	const float g = std::clamp(anisotropy, -0.99f, 0.99f);
	const float denominator = 1.0f + g * g - 2.0f * g * cosTheta;
	return (1.0f - g * g) / (4.0f * kPi * denominator * std::sqrt(std::max(denominator, 1e-5f)));
}

} // namespace

glm::vec3 atmosphereScattering(const AtmosphereSettings& settings, const glm::vec3& viewDirection,
		const glm::vec3& sunDirection, float altitude) noexcept
{
	const glm::vec3 view = glm::length(viewDirection) > 1e-6f
		? glm::normalize(viewDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	const glm::vec3 sun = glm::length(sunDirection) > 1e-6f
		? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	const float cosTheta = glm::clamp(glm::dot(view, sun), -1.0f, 1.0f);
	const float height = std::max(altitude, 0.0f);
	const float atmosphereThickness = std::max(settings.atmosphereRadius - settings.planetRadius, 1.0f);
	const float path = atmosphereThickness * std::exp(-height / std::max(settings.rayleighScaleHeight, 1.0f))
		/ std::max(view.y * 0.5f + 0.5f, 0.15f);
	const float miePath = atmosphereThickness * std::exp(-height / std::max(settings.mieScaleHeight, 1.0f))
		/ std::max(view.y * 0.5f + 0.5f, 0.15f);
	const float sunVisibility = glm::smoothstep(-0.1f, 0.25f, sun.y);
	const glm::vec3 rayleigh = settings.rayleighScattering * path * rayleighPhase(cosTheta);
	const float mie = settings.mieScattering * miePath * miePhase(cosTheta, settings.mieAnisotropy);
	const glm::vec3 scatter = (rayleigh + glm::vec3(mie)) * settings.sunIntensity * sunVisibility;
	// A bounded extinction keeps a low view ray from producing an unbounded LUT entry.
	const glm::vec3 extinction = glm::exp(-(settings.rayleighScattering * path
		+ glm::vec3(settings.mieScattering * miePath)) * 0.5f);
	return scatter * extinction;
}

glm::fvec3 AtmosphereLut::sample(float viewZenith01, float sunZenith01) const noexcept
{
	if (width == 0 || height == 0 || texels.size() < std::size_t(width) * height)
		return glm::fvec3(0.0f);
	const float u = std::clamp(viewZenith01, 0.0f, 1.0f) * float(width - 1);
	const float v = std::clamp(sunZenith01, 0.0f, 1.0f) * float(height - 1);
	const std::uint32_t x0 = std::min(static_cast<std::uint32_t>(u), width - 1u);
	const std::uint32_t y0 = std::min(static_cast<std::uint32_t>(v), height - 1u);
	const std::uint32_t x1 = std::min(x0 + 1u, width - 1u);
	const std::uint32_t y1 = std::min(y0 + 1u, height - 1u);
	const float fx = u - float(x0);
	const float fy = v - float(y0);
	const auto at = [this](std::uint32_t x, std::uint32_t y) {
		return texels[std::size_t(y) * width + x];
	};
	return glm::mix(glm::mix(at(x0, y0), at(x1, y0), fx),
		glm::mix(at(x0, y1), at(x1, y1), fx), fy);
}

AtmosphereLut generateAtmosphereLut(const AtmosphereSettings& settings, std::uint32_t width,
		std::uint32_t height, float altitude)
{
	AtmosphereLut lut;
	if (width == 0 || height == 0)
		return lut;
	lut.width = width;
	lut.height = height;
	lut.texels.resize(std::size_t(width) * height, glm::fvec3(0.0f));
	for (std::uint32_t y = 0; y < height; ++y) {
		const float sunZenith = float(y) / float(std::max(height - 1u, 1u));
		const glm::fvec3 sun(std::sin(sunZenith * kPi * 0.5f), std::cos(sunZenith * kPi * 0.5f), 0.0f);
		for (std::uint32_t x = 0; x < width; ++x) {
			const float viewZenith = float(x) / float(std::max(width - 1u, 1u));
			const glm::fvec3 view(std::sin(viewZenith * kPi * 0.5f),
				std::cos(viewZenith * kPi * 0.5f), 0.0f);
			lut.texels[std::size_t(y) * width + x] =
				atmosphereScattering(settings, view, sun, altitude);
		}
	}
	return lut;
}

} // namespace Material
} // namespace Lotte
