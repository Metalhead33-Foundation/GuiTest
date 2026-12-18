#include <Lotte/Material/LteLegacyOracle.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

float legacyFogFactor(float distance, const LegacyFog& fog) noexcept
{
	if (!(fog.end > fog.start))
		return 0.0f;
	const float linear = std::clamp((distance - fog.start) / (fog.end - fog.start), 0.0f, 1.0f);
	return linear * std::clamp(fog.density, 0.0f, 1.0f);
}

glm::vec3 legacyFogColour(const glm::vec3& base, float distance, const LegacyFog& fog) noexcept
{
	return glm::mix(base, fog.colour, legacyFogFactor(distance, fog));
}

glm::vec3 legacyVertexLight(const glm::vec3& baseColour, const glm::vec3& normal,
		std::span<const LegacyLight> lights, const glm::vec3& ambient) noexcept
{
	glm::vec3 total = ambient;
	const float length = glm::length(normal);
	const glm::vec3 unit = length > 1e-6f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
	for (const LegacyLight& light : lights) {
		const float lightLength = glm::length(light.direction);
		if (!(lightLength > 1e-6f))
			continue;
		const float lambert = std::max(glm::dot(unit, -light.direction / lightLength), 0.0f);
		total += light.colour * (light.intensity * lambert);
	}
	return baseColour * total;
}

glm::vec3 sampleOracleTexture(const OracleTexture& texture, const glm::fvec2& uv) noexcept
{
	if (texture.width == 0 || texture.height == 0
		|| texture.texels.size() < std::size_t(texture.width) * texture.height)
		return glm::vec3(0.0f);
	const float u = uv.x - std::floor(uv.x);
	const float v = uv.y - std::floor(uv.y);
	const std::uint32_t x = std::min<std::uint32_t>(
		static_cast<std::uint32_t>(u * float(texture.width)), texture.width - 1u);
	const std::uint32_t y = std::min<std::uint32_t>(
		static_cast<std::uint32_t>(v * float(texture.height)), texture.height - 1u);
	return texture.texels[std::size_t(y) * texture.width + x];
}

namespace {

float edge(const glm::fvec2& a, const glm::fvec2& b, const glm::fvec2& p) noexcept
{
	return (p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x);
}

glm::fvec2 perspective(const glm::fvec2 (&values)[3], const float (&weights)[3],
		float inverseW) noexcept
{
	glm::fvec2 result(0.0f);
	for (int index = 0; index < 3; ++index)
		result += values[index] * (weights[index] * inverseW);
	return result;
}

} // namespace

std::vector<glm::vec3> rasterizeLegacyTriangle(const std::array<OracleVertex, 3>& vertices,
		std::uint32_t width, std::uint32_t height, const OracleTexture& base,
		const OracleTexture& detail, const OracleTexture& lightmap, const OracleSettings& settings)
{
	std::vector<glm::vec3> image(std::size_t(width) * height, settings.clearColour);
	if (width == 0u || height == 0u)
		return image;
	const float area = edge(vertices[0].position, vertices[1].position, vertices[2].position);
	if (std::abs(area) <= 1e-8f)
		return image;
	const float sign = area > 0.0f ? 1.0f : -1.0f;
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const glm::fvec2 pixel(float(x) + 0.5f, float(y) + 0.5f);
			const float w0 = sign * edge(vertices[1].position, vertices[2].position, pixel);
			const float w1 = sign * edge(vertices[2].position, vertices[0].position, pixel);
			const float w2 = sign * edge(vertices[0].position, vertices[1].position, pixel);
			if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
				continue;
			const float inverseArea = 1.0f / (std::abs(area));
			const float weights[3] { w0 * inverseArea, w1 * inverseArea, w2 * inverseArea };
			float inverseW = 0.0f;
			for (int index = 0; index < 3; ++index)
				inverseW += weights[index] / std::max(vertices[index].clipW, 1e-5f);
			const float normalize = 1.0f / std::max(inverseW, 1e-5f);
			glm::fvec2 uvs[3];
			glm::fvec2 lightmapUvs[3];
			float distances[3];
			for (int index = 0; index < 3; ++index) {
				uvs[index] = vertices[index].uv;
				lightmapUvs[index] = vertices[index].lightmapUv;
				distances[index] = vertices[index].cameraDistance;
			}
			const glm::fvec2 uv = perspective(uvs, weights, normalize);
			float distance = 0.0f;
			for (int index = 0; index < 3; ++index)
				distance += distances[index] * (weights[index] / std::max(vertices[index].clipW, 1e-5f))
					* normalize;
			glm::vec3 colour = glm::vec3(0.0f);
			for (int index = 0; index < 3; ++index)
				colour += vertices[index].colour * weights[index];
			glm::vec3 surface = colour * sampleOracleTexture(base, uv);
			if (settings.sampleDetail)
				surface = blendDetail(surface, sampleOracleTexture(detail, detailUv(uv, settings.detail)),
settings.detail);
			if (settings.sampleLightmap)
				surface *= sampleOracleTexture(lightmap, perspective(lightmapUvs, weights, normalize));
			image[std::size_t(y) * width + x] = legacyFogColour(surface, distance, settings.fog);
		}
	}
	return image;
}

} // namespace Material
} // namespace Lotte
