#include <Lotte/Material/LteAtmosphere.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Lotte {
namespace Material {
namespace {

constexpr float kPi = 3.141592653589793f;
constexpr std::uint32_t kViewSteps = 16u;
constexpr std::uint32_t kSunSteps = 6u;
constexpr std::uint32_t kSphereDirections = 6u;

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

bool raySphere(const glm::vec3& origin, const glm::vec3& direction, float radius,
		float& nearT, float& farT) noexcept
{
	const float b = glm::dot(origin, direction);
	const float c = glm::dot(origin, origin) - radius * radius;
	const float discriminant = b * b - c;
	if (discriminant < 0.0f)
		return false;
	const float root = std::sqrt(discriminant);
	nearT = -b - root;
	farT = -b + root;
	return true;
}

float density(float height, float scaleHeight) noexcept
{
	return std::exp(-std::max(height, 0.0f) / std::max(scaleHeight, 1.0f));
}

glm::vec3 extinction(const AtmosphereSettings& settings, float rayleighDensity, float mieDensity) noexcept
{
	const glm::vec3 rayleigh = settings.rayleighScattering + settings.rayleighAbsorption;
	const float mie = settings.mieScattering + settings.mieAbsorption;
	return rayleigh * rayleighDensity + glm::vec3(mie * mieDensity);
}

glm::vec3 opticalDepth(const AtmosphereSettings& settings, const glm::vec3& origin,
		const glm::vec3& direction, float distance, std::uint32_t steps) noexcept
{
	if (distance <= 0.0f)
		return glm::vec3(0.0f);
	const std::uint32_t count = std::max(steps, 1u);
	const float step = distance / float(count);
	glm::vec3 depth(0.0f);
	for (std::uint32_t i = 0; i < count; ++i) {
		const glm::vec3 point = origin + direction * ((float(i) + 0.5f) * step);
		const float height = glm::length(point) - settings.planetRadius;
		depth += extinction(settings,
			density(height, settings.rayleighScaleHeight),
			density(height, settings.mieScaleHeight)) * step;
	}
	return depth;
}

glm::vec3 sunTransmittance(const AtmosphereSettings& settings, const glm::vec3& point,
		const glm::vec3& sunDirection) noexcept
{
	float nearT = 0.0f;
	float farT = 0.0f;
	if (raySphere(point, sunDirection, settings.planetRadius, nearT, farT)
	    && nearT >= 0.0f && nearT < 1.0e7f
	    && (nearT > 1.0e-3f || glm::dot(point, sunDirection) < 0.0f)) {
		return glm::vec3(0.0f);
	}
	if (!raySphere(point, sunDirection, settings.atmosphereRadius, nearT, farT)
	    || farT <= 0.0f) {
		return glm::vec3(0.0f);
	}
	return glm::exp(-opticalDepth(settings, point, sunDirection, farT, kSunSteps));
}

glm::vec3 singleScattering(const AtmosphereSettings& settings, const glm::vec3& origin,
		const glm::vec3& viewDirection, const glm::vec3& sunDirection, float distance,
		std::uint32_t steps) noexcept
{
	if (distance <= 0.0f)
		return glm::vec3(0.0f);
	const std::uint32_t count = std::max(steps, 1u);
	const float step = distance / float(count);
	const float cosTheta = glm::clamp(glm::dot(viewDirection, sunDirection), -1.0f, 1.0f);
	const float phaseR = rayleighPhase(cosTheta);
	const float phaseM = miePhase(cosTheta, settings.mieAnisotropy);
	glm::vec3 sum(0.0f);
	glm::vec3 viewDepth(0.0f);
	for (std::uint32_t i = 0; i < count; ++i) {
		const glm::vec3 point = origin + viewDirection * ((float(i) + 0.5f) * step);
		const float height = glm::length(point) - settings.planetRadius;
		const float rayleighDensity = density(height, settings.rayleighScaleHeight);
		const float mieDensity = density(height, settings.mieScaleHeight);
		viewDepth += extinction(settings, rayleighDensity, mieDensity) * step;
		const glm::vec3 sunlight = sunTransmittance(settings, point, sunDirection);
		if (sunlight.x + sunlight.y + sunlight.z <= 0.0f)
			continue;
		const glm::vec3 source = settings.rayleighScattering * (rayleighDensity * phaseR)
			+ glm::vec3(settings.mieScattering * mieDensity * phaseM);
		sum += source * sunlight * glm::exp(-viewDepth) * step;
	}
	return sum * settings.sunIntensity;
}

glm::vec3 multipleScattering(const AtmosphereSettings& settings, const glm::vec3& origin,
		const glm::vec3& viewDirection, const glm::vec3& sunDirection, float distance,
		std::uint32_t orders) noexcept
{
	if (orders < 2u || distance <= 0.0f)
		return glm::vec3(0.0f);
	static const std::array<glm::vec3, kSphereDirections> sphereDirections { {
		glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f),
		glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, -1.0f),
	} };
	const float step = distance / float(kViewSteps);
	glm::vec3 sum(0.0f);
	glm::vec3 viewDepth(0.0f);
	for (std::uint32_t i = 0; i < kViewSteps; ++i) {
		const glm::vec3 point = origin + viewDirection * ((float(i) + 0.5f) * step);
		const float height = glm::length(point) - settings.planetRadius;
		const float rayleighDensity = density(height, settings.rayleighScaleHeight);
		const float mieDensity = density(height, settings.mieScaleHeight);
		const glm::vec3 sigmaS = settings.rayleighScattering * rayleighDensity
			+ glm::vec3(settings.mieScattering * mieDensity);
		const glm::vec3 sigmaExt = extinction(settings, rayleighDensity, mieDensity) * step;
		viewDepth += sigmaExt;
		glm::vec3 average(0.0f);
		for (const glm::vec3& direction : sphereDirections) {
			float nearT = 0.0f;
			float farT = 0.0f;
			if (raySphere(point, direction, settings.planetRadius, nearT, farT)
			    && nearT >= 0.0f && nearT < 1.0e7f
			    && (nearT > 1.0e-3f || glm::dot(point, direction) < 0.0f)) {
				const glm::vec3 normal = glm::normalize(point);
				const float sunCosine = std::max(glm::dot(normal, sunDirection), 0.0f);
				average += sunTransmittance(settings, point, sunDirection)
					* (settings.sunIntensity * settings.groundAlbedo / kPi * sunCosine);
				continue;
			}
			if (raySphere(point, direction, settings.atmosphereRadius, nearT, farT)
			    && farT > 0.0f) {
				average += singleScattering(settings, point, direction, sunDirection,
						farT, 3u);
			}
		}
		average /= float(kSphereDirections);
		const glm::vec3 omega = sigmaS / glm::max(
			settings.rayleighScattering + settings.rayleighAbsorption
				+ glm::vec3(settings.mieScattering + settings.mieAbsorption),
			glm::vec3(1e-12f));
		glm::vec3 source(0.0f);
		glm::vec3 scale(1.0f);
		for (std::uint32_t order = 2u; order <= orders; ++order) {
			source += sigmaS * average * scale;
			scale *= omega;
		}
		sum += source * glm::exp(-viewDepth) * step;
	}
	return sum;
}

} // namespace

glm::vec3 atmosphereScattering(const AtmosphereSettings& settings, const glm::vec3& viewDirection,
		const glm::vec3& sunDirection, float altitude) noexcept
{
	const glm::vec3 view = glm::length(viewDirection) > 1e-6f
		? glm::normalize(viewDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	const glm::vec3 sun = glm::length(sunDirection) > 1e-6f
		? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	const glm::vec3 origin(0.0f, settings.planetRadius + std::max(altitude, 0.0f), 0.0f);
	float nearT = 0.0f;
	float farT = 0.0f;
	if (!raySphere(origin, view, settings.atmosphereRadius, nearT, farT) || farT <= 0.0f)
		return glm::vec3(0.0f);
	float maxDistance = farT;
	if (raySphere(origin, view, settings.planetRadius, nearT, farT)
	    && nearT >= 0.0f && nearT < maxDistance
	    && (nearT > 1.0e-3f || glm::dot(origin, view) < 0.0f)) {
		maxDistance = nearT;
	}
	if (maxDistance <= 0.0f)
		return glm::vec3(0.0f);
	return singleScattering(settings, origin, view, sun, maxDistance, kViewSteps)
		+ multipleScattering(settings, origin, view, sun, maxDistance,
			settings.multiScatteringOrder);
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

glm::fvec3 AtmosphereSkyViewLut::sample(float viewZenith01, float sunZenith01,
		float viewAzimuth01) const noexcept
{
	if (width == 0 || height == 0 || depth == 0) {
		return glm::fvec3(0.0f);
	}
	const float x = std::clamp(viewZenith01, 0.0f, 1.0f) * float(width - 1);
	const float y = std::clamp(sunZenith01, 0.0f, 1.0f) * float(height - 1);
	const float z = std::clamp(viewAzimuth01, 0.0f, 1.0f) * float(depth - 1);
	return Elv::Util::trilinearSample(std::span<const glm::fvec3>(texels), width, height,
		depth, x, y, z);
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

AtmosphereSkyViewLut generateAtmosphereSkyViewLut(const AtmosphereSettings& settings,
		std::uint32_t width, std::uint32_t height, std::uint32_t depth, float altitude)
{
	AtmosphereSkyViewLut lut;
	if (width == 0 || height == 0 || depth == 0) {
		return lut;
	}
	lut.width = width;
	lut.height = height;
	lut.depth = depth;
	lut.texels.resize(std::size_t(width) * height * depth, glm::fvec3(0.0f));
	for (std::uint32_t z = 0; z < depth; ++z) {
		const float azimuth = float(z) / float(std::max(depth - 1u, 1u));
		const float angle = azimuth * kPi * 2.0f;
		for (std::uint32_t y = 0; y < height; ++y) {
			const float sunZenith = float(y) / float(std::max(height - 1u, 1u));
			const glm::fvec3 sunDirection(std::sin(sunZenith * kPi * 0.5f),
				std::cos(sunZenith * kPi * 0.5f), 0.0f);
			for (std::uint32_t x = 0; x < width; ++x) {
				const float viewZenith = float(x) / float(std::max(width - 1u, 1u));
				const float sinZenith = std::sin(viewZenith * kPi * 0.5f);
				const glm::fvec3 view(std::cos(angle) * sinZenith,
					std::cos(viewZenith * kPi * 0.5f),
					std::sin(angle) * sinZenith);
				lut.texels[(std::size_t(z) * height + y) * width + x] =
					atmosphereScattering(settings, view, sunDirection, altitude);
			}
		}
	}
	return lut;
}

} // namespace Material
} // namespace Lotte
