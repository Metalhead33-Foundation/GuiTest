#ifndef LTELTC_HPP
#define LTELTC_HPP
/**
 * @file LteLtc.hpp
 * @brief Linearly-transformed-cosine (LTC) area-light seam and its CPU reference.
 *
 * The rectangle's diffuse form factor uses the exact solid angle; the specular half is the
 * linearly transformed cosine of Heitz et al. (2016): a 64 x 64 table of inverse transforms and
 * magnitude/grazing terms fitted to GGX, indexed by `(roughness, N·V)`. The transform maps the
 * light polygon into the cosine lobe's space, clips it to the upper hemisphere and integrates
 * the clamped cosine analytically over the resulting polygon. The table is offline data
 * (`LteLtcTableData.inc`), generated from the reference fit; `LtcTable` decodes it once, the
 * CPU reference and the forward shader read the same values, and a caller can still supply its
 * own `LtcTable` without changing the seam. The binary16 words in `LteLtcTableData.inc` are
 * decoded through `half_float::half` (`Elvavena/Util/Math/half.hpp`).
 *
 * @section lte_ltc_limits What the LTC path does not cover
 *
 * | Limit | Current behaviour |
 * |---|---|
 * | Isotropic GGX only | the table is the isotropic Heitz fit; an anisotropic material's area-light highlight uses that isotropic lobe while its directional and punctual lobes stay anisotropic |
 * | Diffuse is not LTC | `areaLightRadiance` remains the representative-point exact-solid-angle factor; only the specular half is the transformed-cosine integral |
 * | No area-light shadows or occlusion | the forward loop does not multiply area lights by a shadow map or SSAO; an emitter is only culled when it is entirely behind the receiver's tangent plane |
 * | Two-sided emitters | `AreaLight` has no one-sided flag; the winding-independent unsigned integral is used, and the emitter's own normal is not tested |
 * | 64 x 64 binary16 table | lookup is bilinear over the offline half-precision table; there is no higher-resolution table or runtime table selection through `ForwardPass` (a caller can still pass a custom `LtcTable` to the CPU functions) |
 * | Fitted Fresnel | the table carries the lobe magnitude and the Schlick grazing integral; `f0` is multiplied into the fitted lobe rather than evaluated per light direction |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Material {

/**
 * @brief One LTC cell: the inverse transform and its GGX magnitude/grazing terms.
 *
 * @ref matrix is the normalized LTC inverse matrix (`Minv[1][1] == 1`). A direction is first
 * rotated into the `(T1, T2, N)` basis around the view direction, then multiplied by
 * @ref matrix, clipped to the upper hemisphere and integrated. `magnitude.x` is the lobe
 * magnitude (the white-furnace integral for `F0 = 1`) and `magnitude.y` is the Schlick
 * grazing integral (average `(1 - V·H)^5` weighted by the lobe), so the specular factor for a
 * colour `f0` is `f0 * magnitude.x + (1 - f0) * magnitude.y` per channel.
 */
struct LtcMatrix {
	glm::mat3 matrix { 1.0f };
	glm::fvec2 magnitude { 1.0f, 0.0f };
};

/// @brief Table of LTC cells indexed by `(roughness, sqrt(1 - N·V))`.
class MH_LOTTE_API LtcTable {
public:
	static constexpr std::uint32_t Size = 64;

	/// @brief Decodes the bundled 64 x 64 Heitz LTC table once.
	LtcTable();

	/** @brief The process-wide default table. */
	static const LtcTable& defaultTable()
	{
		static const LtcTable table;
		return table;
	}

	/**
	 * @brief Bilinear lookup with clamped coordinates.
	 * @param roughness Perceptual roughness, the table's x axis.
	 * @param nDotV `clamp(N·V, 0, 1)`; the table's y axis is `sqrt(1 - nDotV)`.
	 * @return The interpolated inverse transform and magnitude/grazing pair.
	 */
	[[nodiscard]] LtcMatrix lookup(float roughness, float nDotV) const noexcept
	{
		if (matrices_.empty()) return LtcMatrix {};
		const float u = std::clamp(roughness, 0.0f, 1.0f) * float(Size - 1);
		const float v = std::sqrt(std::clamp(1.0f - nDotV, 0.0f, 1.0f)) * float(Size - 1);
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

	/** @brief The decoded cells in row-major `(y, x)` order, for GPU upload and tests. */
	[[nodiscard]] std::span<const LtcMatrix> data() const noexcept { return matrices_; }

private:
	std::vector<LtcMatrix> matrices_;
};

/// @brief Internals shared by the CPU reference and the shader transcription.
namespace LtcDetail {

/**
 * @brief The edge integral of the clamped cosine (the LTC edge polynomial).
 * @param v1,v2 Unit edge endpoints in the transformed space.
 * @return The edge's vector form factor; the `.z` component is the scalar contribution.
 *
 * This is the polynomial from the reference shader: it approximates
 * `theta / (2 π sin(theta))` without a division by `sin(theta)` near the degenerate edge.
 */
[[nodiscard]] inline glm::vec3 integrateEdgeVec(const glm::vec3& v1,
						 const glm::vec3& v2) noexcept
{
	const float x = glm::dot(v1, v2);
	const float y = std::abs(x);
	const float a = 0.8543985f + (0.4965155f + 0.0145206f * y) * y;
	const float b = 3.4175940f + (4.1616724f + y) * y;
	const float v = a / b;
	const float thetaSinTheta = x > 0.0f
		? v
		: 0.5f / std::sqrt(std::max(1.0f - x * x, 1e-7f)) - v;
	return glm::cross(v1, v2) * thetaSinTheta;
}

/**
 * @brief Clips a transformed quad to the upper hemisphere, in place.
 * @param L Four quad vertices followed by the scratch fifth slot.
 * @return The number of vertices after clipping (`0`..`5`).
 *
 * The exact branch structure of the reference `ClipQuadToHorizon` is kept, because the
 * generated vertex order is part of the edge-integral result. `L[3]`/`L[4]` are duplicated from
 * `L[0]` for the 3- and 4-vertex cases so the caller can always walk the closed polygon.
 */
[[nodiscard]] inline int clipQuadToHorizon(std::array<glm::vec3, 5>& L) noexcept
{
	int config = 0;
	if (L[0].z > 0.0f) config += 1;
	if (L[1].z > 0.0f) config += 2;
	if (L[2].z > 0.0f) config += 4;
	if (L[3].z > 0.0f) config += 8;
	int n = 0;
	switch (config) {
	case 0:
		break;
	case 1:
		n = 3;
		L[1] = -L[1].z * L[0] + L[0].z * L[1];
		L[2] = -L[3].z * L[0] + L[0].z * L[3];
		break;
	case 2:
		n = 3;
		L[0] = -L[0].z * L[1] + L[1].z * L[0];
		L[2] = -L[2].z * L[1] + L[1].z * L[2];
		break;
	case 3:
		n = 4;
		L[2] = -L[2].z * L[1] + L[1].z * L[2];
		L[3] = -L[3].z * L[0] + L[0].z * L[3];
		break;
	case 4:
		n = 3;
		L[0] = -L[3].z * L[2] + L[2].z * L[3];
		L[1] = -L[1].z * L[2] + L[2].z * L[1];
		break;
	case 5:
		n = 0;
		break;
	case 6:
		n = 4;
		L[0] = -L[0].z * L[1] + L[1].z * L[0];
		L[3] = -L[3].z * L[2] + L[2].z * L[3];
		break;
	case 7:
		n = 5;
		L[4] = -L[3].z * L[0] + L[0].z * L[3];
		L[3] = -L[3].z * L[2] + L[2].z * L[3];
		break;
	case 8:
		n = 3;
		L[0] = -L[0].z * L[3] + L[3].z * L[0];
		L[1] = -L[2].z * L[3] + L[3].z * L[2];
		L[2] = L[3];
		break;
	case 9:
		n = 4;
		L[1] = -L[1].z * L[0] + L[0].z * L[1];
		L[2] = -L[2].z * L[3] + L[3].z * L[2];
		break;
	case 10:
		n = 0;
		break;
	case 11:
		n = 5;
		L[4] = L[3];
		L[3] = -L[2].z * L[3] + L[3].z * L[2];
		L[2] = -L[2].z * L[1] + L[1].z * L[2];
		break;
	case 12:
		n = 4;
		L[1] = -L[1].z * L[2] + L[2].z * L[1];
		L[0] = -L[0].z * L[3] + L[3].z * L[0];
		break;
	case 13:
		n = 5;
		L[4] = L[3];
		L[3] = L[2];
		L[2] = -L[1].z * L[2] + L[2].z * L[1];
		L[1] = -L[1].z * L[0] + L[0].z * L[1];
		break;
	case 14:
		n = 5;
		L[4] = -L[0].z * L[3] + L[3].z * L[0];
		L[0] = -L[0].z * L[1] + L[1].z * L[0];
		break;
	default:
		n = 4;
		break;
	}
	if (n == 3) L[3] = L[0];
	if (n == 4) L[4] = L[0];
	return n;
}

/**
 * @brief Evaluates the LTC integral of a quad light.
 * @param minv The LTC inverse transform (`LtcMatrix::matrix`).
 * @param corners World-space quad corners in `(-,-), (+,-), (+,+), (-,+)` order.
 * @param worldPosition Surface point.
 * @param normal Unit surface normal.
 * @param viewDirection Unit vector towards the eye.
 * @return The clamped-cosine integral over the transformed, hemisphere-clipped quad; zero if
 *         the quad is entirely outside the transformed upper hemisphere.
 *
 * The first step is the reference shader's `LTC_Evaluate`: build the tangent frame with `T1`
 * aligned to the view direction projected onto the surface, rotate the corner offsets into
 * `(T1, T2, N)`, apply `Minv`, clip the quad to `z > 0`, normalize the resulting vertices and
 * sum the edge integrals. The scalar result already contains the `1/π` normalization of the
 * fitted cosine lobe, so the caller only applies the table's magnitude/grazing factor and the
 * light colour.
 */
[[nodiscard]] inline float evaluateQuad(const glm::mat3& minv,
	const std::array<glm::vec3, 4>& corners, const glm::vec3& worldPosition,
	const glm::vec3& normal, const glm::vec3& viewDirection) noexcept
{
	const glm::vec3 n = glm::normalize(normal);
	const glm::vec3 v = glm::normalize(viewDirection);
	glm::vec3 tangent = v - n * glm::dot(v, n);
	const float tangentLengthSquared = glm::dot(tangent, tangent);
	if (tangentLengthSquared > 1e-8f) {
		tangent /= std::sqrt(tangentLengthSquared);
	} else {
		const glm::vec3 fallback = std::abs(n.y) < 0.9f
			? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
		tangent = glm::normalize(glm::cross(n, fallback));
	}
	const glm::vec3 bitangent = glm::cross(n, tangent);
	std::array<glm::vec3, 5> L {};
	for (std::size_t i = 0; i < 4u; ++i) {
		const glm::vec3 offset = corners[i] - worldPosition;
		const glm::vec3 local(glm::dot(tangent, offset), glm::dot(bitangent, offset),
			glm::dot(n, offset));
		L[i] = minv * local;
	}
	L[4] = L[0];
	const int count = clipQuadToHorizon(L);
	if (count == 0) return 0.0f;
	for (int i = 0; i < 5; ++i) L[i] = glm::normalize(L[i]);
	float sum = 0.0f;
	sum += integrateEdgeVec(L[0], L[1]).z;
	sum += integrateEdgeVec(L[1], L[2]).z;
	sum += integrateEdgeVec(L[2], L[3]).z;
	if (count >= 4) sum += integrateEdgeVec(L[3], L[4]).z;
	if (count == 5) sum += integrateEdgeVec(L[4], L[0]).z;
	// The edge-integral sign follows the light polygon's winding; `AreaLight` is two-sided, so
	// the emitted integral is the unsigned magnitude (the reference shader's two-sided branch).
	return std::abs(sum);
}

} // namespace LtcDetail

/**
 * @brief Packs the LTC table into the two `fvec4` texels per cell the forward shader reads.
 * @param table Table to pack.
 * @return `table.data().size() * 2` texels: first
 *         `(Minv[0][0], Minv[0][2], Minv[2][0], Minv[2][2])`, second
 *         `(magnitude.x, magnitude.y, 0, 0)`.
 *
 * The forward shader has no sampler unit left for two 64 x 64 textures (its 32-slot table is at
 * the GL fragment-stage ceiling), so the same table travels as a `StructuredBuffer<float4>`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> ltcTableTexels(
	const LtcTable& table = LtcTable::defaultTable());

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
 * @brief Evaluates the LTC specular half of a rectangular area light.
 * @param light The rectangle.
 * @param worldPosition Surface point.
 * @param normal Unit surface normal.
 * @param viewDirection Unit vector towards the eye.
 * @param roughness Perceptual roughness (the table's x axis).
 * @param f0 Fresnel reflectance at normal incidence; the metallic mix is the caller's job.
 * @param table LTC table; defaults to the bundled 64 x 64 Heitz table.
 * @return The GGX-lobe radiance over the quad, zero when the emitter is entirely behind the
 *         tangent plane.
 *
 * Unlike @ref areaLightSpecular (the representative-point approximation), this integrates the
 * linearly transformed cosine over the actual light polygon: the table supplies `Minv` for
 * `(roughness, N·V)`, @ref LtcDetail::evaluateQuad clips and integrates the transformed quad,
 * and the fitted magnitude/grazing pair weights the `F0` and `(1 - F0)` terms per channel.
 */
[[nodiscard]] inline glm::vec3 areaLightLtcSpecular(const AreaLight& light,
	const glm::vec3& worldPosition, const glm::vec3& normal,
	const glm::vec3& viewDirection, float roughness, const glm::vec3& f0,
	const LtcTable& table = LtcTable::defaultTable()) noexcept
{
	const glm::vec3 n = glm::normalize(normal);
	const glm::vec3 v = glm::normalize(viewDirection);
	const std::array<glm::vec3, 4> corners = areaLightCorners(light);
	std::array<glm::vec3, 4> relative {};
	for (std::size_t i = 0; i < 4u; ++i) relative[i] = corners[i] - worldPosition;
	if (clipQuadToHemisphere(relative, n).empty()) return glm::vec3(0.0f);
	const float nDotV = Elv::Util::clamp01(glm::dot(n, v));
	const LtcMatrix ltc = table.lookup(roughness, nDotV);
	const float formFactor = LtcDetail::evaluateQuad(ltc.matrix, corners, worldPosition,
							 n, v);
	if (formFactor <= 0.0f) return glm::vec3(0.0f);
	const glm::vec3 grazing = glm::vec3(1.0f) - f0;
	const glm::vec3 factor = f0 * ltc.magnitude.x + grazing * ltc.magnitude.y;
	return light.colour * factor * formFactor;
}

/**
 * @brief Evaluates a rectangular area light with the LTC seam.
 * @return Diffuse irradiance factor plus LTC specular radiance; zero when the emitter is
 *         entirely behind the plane.
 */
[[nodiscard]] inline glm::vec3 areaLightLtc(const AreaLight& light,
	const glm::vec3& worldPosition, const glm::vec3& normal,
	const glm::vec3& viewDirection, float metallic, float roughness,
	const glm::vec3& f0, const LtcTable& table = LtcTable::defaultTable()) noexcept
{
	(void)metallic;
	const glm::vec3 n = glm::normalize(normal);
	return areaLightRadiance(light, worldPosition, n)
		+ areaLightLtcSpecular(light, worldPosition, n, viewDirection, roughness, f0, table);
}

/**
 * @brief Shades one rectangular area light through its albedo diffuse and the LTC specular.
 * @param surface Fragment inputs.
 * @param light Rectangle light.
 * @param material Metallic-roughness pair.
 * @param table LTC table; defaults to the bundled 64 x 64 Heitz table.
 * @return The CPU twin of the forward shader's area-light loop: the Lambert diffuse plus the
 *         LTC specular.
 */
[[nodiscard]] inline glm::vec3 shadeAreaLtc(const SurfaceInputs& surface,
	const AreaLight& light, const MaterialSample& material,
	const LtcTable& table = LtcTable::defaultTable()) noexcept
{
	const glm::vec3 n = shadingNormal(surface);
	const glm::fvec3 albedo = glm::max(surface.albedo, glm::vec3(0.0f));
	const glm::vec3 f0 = glm::mix(
		glm::clamp(material.dielectricF0, glm::vec3(0.0f), glm::vec3(1.0f)),
		albedo, Elv::Util::clamp01(material.metallic));
	const glm::vec3 diffuse = albedo * (1.0f - Elv::Util::clamp01(material.metallic))
		* areaLightRadiance(light, surface.worldPosition, n);
	return diffuse + areaLightLtcSpecular(light, surface.worldPosition, n,
		glm::normalize(surface.viewDirection), material.roughness, f0, table);
}

} // namespace Material
} // namespace Lotte

#endif // LTELTC_HPP
