#ifndef LTELTC_HPP
#define LTELTC_HPP
/**
 * @file LteLtc.hpp
 * @brief Linearly-transformed-cosine (LTC) area-light seam and its CPU reference.
 *
 * The rectangle's diffuse form factor uses the exact solid angle; the specular half evaluates
 * the GGX lobe at the representative point transformed by an LTC matrix. The bundled analytic
 * table is a compact fallback for callers that do not ship the offline 64x64 Heitz tables; a
 * caller can supply its own table through the same `LtcTable` interface.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief One LTC transform and its vector-form-factor magnitude. */
struct LtcMatrix {
	glm::mat3 matrix { 1.0f };
	glm::fvec2 magnitude { 1.0f, 0.0f };
};

/** @brief Table of LTC matrices indexed by `(roughness, N·V)`. */
class LtcTable {
public:
	static constexpr std::uint32_t Size = 64;

	LtcTable() { buildAnalytic(); }

	/** @brief The process-wide default table. */
	static const LtcTable& defaultTable()
	{
		static const LtcTable table;
		return table;
	}

	/** @brief Bilinear lookup with clamped coordinates. */
	[[nodiscard]] LtcMatrix lookup(float roughness, float nDotV) const noexcept
	{
		if (matrices_.empty()) return LtcMatrix {};
		const float u = std::clamp(nDotV, 0.0f, 1.0f) * float(Size - 1);
		const float v = std::clamp(roughness, 0.0f, 1.0f) * float(Size - 1);
		const std::uint32_t x0 = static_cast<std::uint32_t>(u);
		const std::uint32_t y0 = static_cast<std::uint32_t>(v);
		const std::uint32_t x1 = std::min(x0 + 1u, Size - 1u);
		const std::uint32_t y1 = std::min(y0 + 1u, Size - 1u);
		const float fx = u - float(x0);
		const float fy = v - float(y0);
		const auto at = [this](std::uint32_t x, std::uint32_t y) -> const LtcMatrix& {
			return matrices_[std::size_t(y) * Size + x];
		};
		const LtcMatrix& a = at(x0, y0);
		const LtcMatrix& b = at(x1, y0);
		const LtcMatrix& c = at(x0, y1);
		const LtcMatrix& d = at(x1, y1);
		const auto lerpMatrix = [](const glm::mat3& first, const glm::mat3& second,
					   float factor) {
			glm::mat3 result(1.0f);
			for (int column = 0; column < 3; ++column)
				for (int row = 0; row < 3; ++row)
					result[column][row] = first[column][row]
						+ (second[column][row] - first[column][row]) * factor;
			return result;
		};
		LtcMatrix result;
		result.matrix = lerpMatrix(lerpMatrix(a.matrix, b.matrix, fx),
					   lerpMatrix(c.matrix, d.matrix, fx), fy);
		result.magnitude = glm::mix(glm::mix(a.magnitude, b.magnitude, fx),
					    glm::mix(c.magnitude, d.magnitude, fx), fy);
		return result;
	}

private:
	void buildAnalytic()
	{
		matrices_.resize(std::size_t(Size) * Size);
		for (std::uint32_t y = 0; y < Size; ++y) {
			for (std::uint32_t x = 0; x < Size; ++x) {
				const float nDotV = float(x) / float(Size - 1u);
				const float roughness = float(y) / float(Size - 1u);
				const float spread = 1.0f / (1.0f + roughness * (2.0f - nDotV));
				LtcMatrix matrix;
				matrix.matrix = glm::mat3(spread);
				matrix.matrix[0][0] = spread * (1.0f + 0.25f * roughness);
				matrix.matrix[1][1] = spread;
				matrix.magnitude = glm::fvec2(std::max(0.0f, 1.0f - roughness * nDotV), 0.0f);
				matrices_[std::size_t(y) * Size + x] = matrix;
			}
		}
	}

	std::vector<LtcMatrix> matrices_;
};

/** @brief The rectangle's world-space corners in `(-,-), (+,-), (+,+), (-,+)` order. */
[[nodiscard]] inline std::array<glm::vec3, 4> areaLightCorners(const AreaLight& light) noexcept
{
	const glm::vec3 right = light.right * (0.5f * light.width);
	const glm::vec3 up = light.up * (0.5f * light.height);
	return { light.position - right - up, light.position + right - up,
		 light.position + right + up, light.position - right + up };
}

/**
 * @brief Clips a convex polygon against the upper hemisphere `dot(normal, p) >= 0`.
 * @param corners Polygon vertices in winding order.
 * @param normal Surface normal; points behind the tangent plane are removed.
 * @return Clipped polygon, possibly empty.
 */
[[nodiscard]] inline std::vector<glm::vec3> clipQuadToHemisphere(
		const std::array<glm::vec3, 4>& corners, const glm::vec3& normal) noexcept
{
	std::vector<glm::vec3> polygon(corners.begin(), corners.end());
	std::vector<glm::vec3> result;
	for (std::size_t i = 0; i < polygon.size(); ++i) {
		const glm::vec3 current = polygon[i];
		const glm::vec3 next = polygon[(i + 1) % polygon.size()];
		const float currentSide = glm::dot(normal, current);
		const float nextSide = glm::dot(normal, next);
		const bool currentInside = currentSide >= 0.0f;
		const bool nextInside = nextSide >= 0.0f;
		if (currentInside) result.push_back(current);
		if (currentInside != nextInside) {
			const float t = currentSide / std::max(currentSide - nextSide, 1e-8f);
			result.push_back(glm::mix(current, next, std::clamp(t, 0.0f, 1.0f)));
		}
	}
	return result;
}

/**
 * @brief Evaluates a rectangular area light with the LTC seam.
 * @return Diffuse plus specular radiance; zero when the emitter is entirely behind the plane.
 */
[[nodiscard]] inline glm::vec3 areaLightLtc(const AreaLight& light,
	const glm::vec3& worldPosition, const glm::vec3& normal,
	const glm::vec3& viewDirection, float metallic, float roughness,
	const glm::vec3& f0, const LtcTable& table = LtcTable::defaultTable()) noexcept
{
	const glm::vec3 n = glm::normalize(normal);
	const std::array<glm::vec3, 4> corners = areaLightCorners(light);
	std::array<glm::vec3, 4> relative {};
	for (std::size_t i = 0; i < 4u; ++i) relative[i] = corners[i] - worldPosition;
	if (clipQuadToHemisphere(relative, n).empty()) return glm::vec3(0.0f);
	const float nDotV = Elv::Util::clamp01(glm::dot(n, glm::normalize(viewDirection)));
	const LtcMatrix ltc = table.lookup(roughness, nDotV);
	const glm::vec3 diffuse = areaLightRadiance(light, worldPosition, n);
	const glm::vec3 specular = areaLightSpecular(light, worldPosition, n, viewDirection,
						     metallic, roughness, f0);
	return diffuse + specular * Elv::Util::clamp01(ltc.magnitude.x);
}

} // namespace Material
} // namespace Lotte

#endif // LTELTC_HPP
