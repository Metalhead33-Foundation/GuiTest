#include <Lotte/Material/LteEnvironment.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Lotte {
namespace Material {
namespace {

constexpr float kEnvironmentPi = 3.141592653589793f;

float radicalInverse(std::uint32_t index, std::uint32_t base) noexcept
{
	float result = 0.0f;
	float fraction = 1.0f / float(base);
	while (index > 0) {
		result += float(index % base) * fraction;
		index /= base;
		fraction /= float(base);
	}
	return result;
}

glm::fvec2 hammersley(std::uint32_t index, std::uint32_t count) noexcept
{
	const float u = (float(index) + 0.5f) / float(std::max(count, 1u));
	return glm::fvec2(u, radicalInverse(index, 2u));
}

void basisFromNormal(const glm::vec3& normal, glm::vec3& tangent, glm::vec3& bitangent) noexcept
{
	const glm::vec3 helper = std::abs(normal.y) < 0.999f
		? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
	tangent = glm::normalize(glm::cross(helper, normal));
	bitangent = glm::cross(normal, tangent);
}

void directionToFaceUv(const glm::vec3& direction, std::uint32_t& face, glm::fvec2& uv) noexcept
{
	const glm::vec3 absolute = glm::abs(direction);
	float major = 0.0f;
	float sc = 0.0f;
	float tc = 0.0f;
	if (absolute.x >= absolute.y && absolute.x >= absolute.z) {
		major = absolute.x;
		if (direction.x >= 0.0f) {
			face = 0; sc = -direction.z; tc = -direction.y;
		} else {
			face = 1; sc = direction.z; tc = -direction.y;
		}
	} else if (absolute.y >= absolute.x && absolute.y >= absolute.z) {
		major = absolute.y;
		if (direction.y >= 0.0f) {
			face = 2; sc = direction.x; tc = direction.z;
		} else {
			face = 3; sc = direction.x; tc = -direction.z;
		}
	} else {
		major = absolute.z;
		if (direction.z >= 0.0f) {
			face = 4; sc = direction.x; tc = -direction.y;
		} else {
			face = 5; sc = -direction.x; tc = -direction.y;
		}
	}
	const float inverse = 1.0f / std::max(major, 1e-20f);
	uv = glm::fvec2((sc * inverse + 1.0f) * 0.5f, (tc * inverse + 1.0f) * 0.5f);
}

glm::vec3 faceUvDirection(std::uint32_t face, glm::fvec2 uv) noexcept
{
	const float sc = uv.x * 2.0f - 1.0f;
	const float tc = uv.y * 2.0f - 1.0f;
	glm::vec3 direction;
	switch (face % 6u) {
		case 0: direction = glm::vec3(1.0f, -tc, -sc); break;
		case 1: direction = glm::vec3(-1.0f, -tc, sc); break;
		case 2: direction = glm::vec3(sc, 1.0f, tc); break;
		case 3: direction = glm::vec3(sc, -1.0f, -tc); break;
		case 4: direction = glm::vec3(sc, -tc, 1.0f); break;
		default: direction = glm::vec3(-sc, -tc, -1.0f); break;
	}
	return glm::normalize(direction);
}

float texelClamp(float coordinate, std::uint32_t size, std::uint32_t& index) noexcept
{
	const float scaled = std::clamp(coordinate, 0.0f, 1.0f) * float(size) - 0.5f;
	const int lower = static_cast<int>(std::floor(scaled));
	const int clamped = std::clamp(lower, 0, static_cast<int>(size) - 1);
	index = static_cast<std::uint32_t>(clamped);
	return std::clamp(scaled - float(lower), 0.0f, 1.0f);
}

} // namespace

void cubemapFaceUv(const glm::vec3& direction, std::uint32_t& face, glm::fvec2& uv) noexcept
{
	if (glm::dot(direction, direction) < 1e-24f) {
		// A zero direction has no face; the `+Z` centre is the documented stand-in.
		face = 4u;
		uv = glm::fvec2(0.5f, 0.5f);
		return;
	}
	directionToFaceUv(glm::normalize(direction), face, uv);
}

glm::vec3 cubemapFaceDirection(std::uint32_t face, glm::fvec2 uv) noexcept
{
	return faceUvDirection(face, uv);
}

CubemapImage CubemapImage::constant(std::uint32_t faceSize, const glm::vec3& radiance)
{
	CubemapImage cube;
	if (faceSize == 0)
		return cube;
	cube.size = faceSize;
	for (std::vector<glm::vec3>& face : cube.faces)
		face.assign(std::size_t(faceSize) * faceSize, radiance);
	return cube;
}

bool CubemapImage::valid() const noexcept
{
	if (size == 0)
		return false;
	const std::size_t count = std::size_t(size) * size;
	for (const std::vector<glm::vec3>& face : faces)
		if (face.size() != count)
			return false;
	return true;
}

glm::vec3 sampleCubemap(const CubemapImage& cube, const glm::vec3& direction) noexcept
{
	if (!cube.valid() || glm::dot(direction, direction) < 1e-12f)
		return glm::vec3(0.0f);
	std::uint32_t face = 0;
	glm::fvec2 uv;
	directionToFaceUv(glm::normalize(direction), face, uv);
	const std::vector<glm::vec3>& image = cube.faces[face];
	std::uint32_t x0 = 0;
	std::uint32_t y0 = 0;
	const float fx = texelClamp(uv.x, cube.size, x0);
	const float fy = texelClamp(uv.y, cube.size, y0);
	const std::uint32_t x1 = std::min(x0 + 1u, cube.size - 1u);
	const std::uint32_t y1 = std::min(y0 + 1u, cube.size - 1u);
	const auto at = [&image, &cube](std::uint32_t x, std::uint32_t y) {
		return image[std::size_t(y) * cube.size + x];
	};
	const glm::vec3 top = glm::mix(at(x0, y0), at(x1, y0), fx);
	const glm::vec3 bottom = glm::mix(at(x0, y1), at(x1, y1), fx);
	return glm::mix(top, bottom, fy);
}

CubemapImage convolveIrradiance(const CubemapImage& source, std::uint32_t outputSize,
		std::uint32_t sampleCount)
{
	if (!source.valid())
		return {};
	const std::uint32_t size = outputSize == 0 ? source.size : outputSize;
	if (size == 0)
		return {};
	CubemapImage result;
	result.size = size;
	const std::uint32_t requested = std::max(sampleCount, 1u);
	const std::uint32_t side = std::max<std::uint32_t>(
		1u, static_cast<std::uint32_t>(std::ceil(std::sqrt(float(requested)))));
	const float samples = float(side * side);
	for (std::uint32_t face = 0; face < 6; ++face) {
		std::vector<glm::vec3>& output = result.faces[face];
		output.resize(std::size_t(size) * size, glm::vec3(0.0f));
		for (std::uint32_t y = 0; y < size; ++y) {
			for (std::uint32_t x = 0; x < size; ++x) {
				const glm::fvec2 uv((float(x) + 0.5f) / float(size),
					(float(y) + 0.5f) / float(size));
				const glm::vec3 normal = faceUvDirection(face, uv);
				glm::vec3 tangent;
				glm::vec3 bitangent;
				basisFromNormal(normal, tangent, bitangent);
				glm::vec3 sum(0.0f);
				for (std::uint32_t j = 0; j < side; ++j) {
					for (std::uint32_t i = 0; i < side; ++i) {
						const float xi = (float(i) + 0.5f) / float(side);
						const float yj = (float(j) + 0.5f) / float(side);
						const float phi = 2.0f * kPi * xi;
						const float cosTheta = std::sqrt(std::max(0.0f, 1.0f - yj));
						const float sinTheta = std::sqrt(std::clamp(yj, 0.0f, 1.0f));
						const glm::vec3 local(sinTheta * std::cos(phi), sinTheta * std::sin(phi),
							cosTheta);
						const glm::vec3 direction = glm::normalize(tangent * local.x
							+ bitangent * local.y + normal * local.z);
						sum += sampleCubemap(source, direction);
					}
				}
				output[std::size_t(y) * size + x] = sum / samples;
			}
		}
	}
	return result;
}

std::vector<CubemapImage> prefilterRadiance(const CubemapImage& source, std::uint32_t levelCount,
		std::uint32_t baseSize, std::uint32_t sampleCount)
{
	if (!source.valid())
		return {};
	const std::uint32_t levels = std::max(levelCount, 1u);
	const std::uint32_t size = baseSize == 0 ? source.size : baseSize;
	std::vector<CubemapImage> result(levels);
	const std::uint32_t samples = std::max(sampleCount, 1u);
	for (std::uint32_t level = 0; level < levels; ++level) {
		const std::uint32_t faceSize = std::max(1u, size >> level);
		CubemapImage& output = result[level];
		output.size = faceSize;
		const float roughness = levels > 1 ? float(level) / float(levels - 1) : 0.0f;
		const float alpha = std::max(roughness * roughness, 1e-4f);
		const float alphaSquared = alpha * alpha;
		for (std::uint32_t face = 0; face < 6; ++face) {
			output.faces[face].resize(std::size_t(faceSize) * faceSize, glm::vec3(0.0f));
			for (std::uint32_t y = 0; y < faceSize; ++y) {
				for (std::uint32_t x = 0; x < faceSize; ++x) {
					const glm::fvec2 uv((float(x) + 0.5f) / float(faceSize),
						(float(y) + 0.5f) / float(faceSize));
					const glm::vec3 reflection = faceUvDirection(face, uv);
					const glm::vec3 normal = reflection;
					glm::vec3 tangent;
					glm::vec3 bitangent;
					basisFromNormal(normal, tangent, bitangent);
					glm::vec3 sum(0.0f);
					float weightSum = 0.0f;
					for (std::uint32_t sample = 0; sample < samples; ++sample) {
						const glm::fvec2 xi = hammersley(sample, samples);
						const float phi = 2.0f * kPi * xi.x;
						const float cosTheta = std::sqrt(std::clamp(
							(1.0f - xi.y) / (1.0f + (alphaSquared - 1.0f) * xi.y),
							0.0f, 1.0f));
						const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
						const glm::vec3 halfLocal(sinTheta * std::cos(phi), sinTheta * std::sin(phi),
							cosTheta);
						const glm::vec3 half = glm::normalize(tangent * halfLocal.x
							+ bitangent * halfLocal.y + normal * halfLocal.z);
						const glm::vec3 light = glm::normalize(
							2.0f * glm::dot(reflection, half) * half - reflection);
						const float nDotL = std::max(glm::dot(normal, light), 0.0f);
						if (nDotL <= 0.0f)
							continue;
						sum += sampleCubemap(source, light) * nDotL;
						weightSum += nDotL;
					}
					output.faces[face][std::size_t(y) * faceSize + x] =
						weightSum > 0.0f ? sum / weightSum : sampleCubemap(source, reflection);
				}
			}
		}
	}
	return result;
}

glm::fvec2 BrdfLut::sample(float nDotV, float roughness) const noexcept
{
	if (size == 0 || texels.size() < std::size_t(size) * size)
		return integrateBrdf(nDotV, roughness);
	const float u = std::clamp(roughness, 0.0f, 1.0f);
	const float v = std::clamp(nDotV, 0.0f, 1.0f);
	const float scaledU = u * float(size - 1);
	const float scaledV = v * float(size - 1);
	const std::uint32_t x0 = std::min(static_cast<std::uint32_t>(scaledU), size - 1u);
	const std::uint32_t y0 = std::min(static_cast<std::uint32_t>(scaledV), size - 1u);
	const std::uint32_t x1 = std::min(x0 + 1u, size - 1u);
	const std::uint32_t y1 = std::min(y0 + 1u, size - 1u);
	const float fx = scaledU - float(x0);
	const float fy = scaledV - float(y0);
	const auto at = [this](std::uint32_t x, std::uint32_t y) {
		return texels[std::size_t(y) * size + x];
	};
	const glm::fvec2 top = glm::mix(at(x0, y0), at(x1, y0), fx);
	const glm::fvec2 bottom = glm::mix(at(x0, y1), at(x1, y1), fx);
	return glm::mix(top, bottom, fy);
}

BrdfLut generateBrdfLut(std::uint32_t size, std::uint32_t sampleCount)
{
	BrdfLut lut;
	if (size == 0)
		return lut;
	lut.size = size;
	lut.texels.resize(std::size_t(size) * size, glm::fvec2(0.0f));
	const std::uint32_t samples = std::max(sampleCount, 1u);
	for (std::uint32_t y = 0; y < size; ++y) {
		const float nDotV = std::max((float(y) + 0.5f) / float(size), 1e-4f);
		const glm::vec3 view(std::sqrt(std::max(0.0f, 1.0f - nDotV * nDotV)), 0.0f, nDotV);
		for (std::uint32_t x = 0; x < size; ++x) {
			const float roughness = (float(x) + 0.5f) / float(size);
			const float alpha = std::max(roughness * roughness, 1e-4f);
			const float alphaSquared = alpha * alpha;
			glm::fvec2 sum(0.0f);
			for (std::uint32_t sample = 0; sample < samples; ++sample) {
				const glm::fvec2 xi = hammersley(sample, samples);
				const float phi = 2.0f * kPi * xi.x;
				const float cosTheta = std::sqrt(std::clamp(
					(1.0f - xi.y) / (1.0f + (alphaSquared - 1.0f) * xi.y), 0.0f, 1.0f));
				const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
				const glm::vec3 half(sinTheta * std::cos(phi), sinTheta * std::sin(phi), cosTheta);
				const glm::vec3 light = 2.0f * glm::dot(view, half) * half - view;
				const float nDotL = light.z;
				const float nDotH = std::max(half.z, 0.0f);
				if (nDotL <= 0.0f || nDotH <= 0.0f)
					continue;
				const float vDotH = std::max(glm::dot(view, half), 0.0f);
				const float visibility = visibilitySmithGgx(nDotV, nDotL, alpha);
				const float weight = visibility * 4.0f * nDotL * vDotH / nDotH;
				const float fresnel = std::pow(1.0f - vDotH, 5.0f);
				sum.x += (1.0f - fresnel) * weight;
				sum.y += fresnel * weight;
			}
			lut.texels[std::size_t(y) * size + x] = sum / float(samples);
		}
	}
	return lut;
}

CubemapEnvironment::CubemapEnvironment(CubemapImage irradiance,
		std::vector<CubemapImage> prefiltered, BrdfLut lut)
	: irradiance_(std::move(irradiance))
	, prefiltered_(std::move(prefiltered))
	, lut_(std::move(lut))
{
}

CubemapEnvironment CubemapEnvironment::fromCubemap(const CubemapImage& source,
		std::uint32_t irradianceSize, std::uint32_t prefilterBaseSize, std::uint32_t levelCount,
		std::uint32_t sampleCount, std::uint32_t brdfSize, std::uint32_t brdfSamples)
{
	CubemapEnvironment environment;
	if (!source.valid())
		return environment;
	environment.irradiance_ = convolveIrradiance(source, irradianceSize, sampleCount);
	environment.prefiltered_ =
		prefilterRadiance(source, levelCount, prefilterBaseSize, sampleCount);
	environment.lut_ = generateBrdfLut(brdfSize, brdfSamples);
	return environment;
}

glm::vec3 CubemapEnvironment::irradiance(const glm::vec3& normal) const
{
	return sampleCubemap(irradiance_, normal);
}

glm::vec3 CubemapEnvironment::prefiltered(const glm::vec3& reflection, float roughness) const
{
	if (prefiltered_.empty())
		return glm::vec3(0.0f);
	const float clamped = std::clamp(roughness, 0.0f, 1.0f);
	const float level = clamped * float(prefiltered_.size() - 1u);
	const std::uint32_t lower = std::min(static_cast<std::uint32_t>(level),
		static_cast<std::uint32_t>(prefiltered_.size() - 1u));
	const std::uint32_t upper = std::min(lower + 1u,
		static_cast<std::uint32_t>(prefiltered_.size() - 1u));
	const float fraction = level - float(lower);
	const glm::vec3 first = sampleCubemap(prefiltered_[lower], reflection);
	if (fraction <= 0.0f || upper == lower)
		return first;
	const glm::vec3 second = sampleCubemap(prefiltered_[upper], reflection);
	return glm::mix(first, second, fraction);
}

glm::fvec2 CubemapEnvironment::brdf(float nDotV, float roughness) const noexcept
{
	return lut_.sample(nDotV, roughness);
}

float CubemapEnvironment::specularEnergy(float nDotV, float roughness) const noexcept
{
	// The LUT's two channels are the split-sum pair, and their sum is the `F0 = 1` directional
	// albedo - the same quantity the shader reads as `brdf.x + brdf.y`.
	const glm::fvec2 brdf = lut_.sample(nDotV, roughness);
	return std::max(brdf.x + brdf.y, kMinSpecularEnergy);
}

} // namespace Material
} // namespace Lotte

