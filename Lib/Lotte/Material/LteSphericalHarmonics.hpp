#ifndef LTESPHERICALHARMONICS_HPP
#define LTESPHERICALHARMONICS_HPP
/**
 * @file LteSphericalHarmonics.hpp
 * @brief The L2 spherical-harmonic irradiance basis: `ShIrradiance` and its projection (§5.5).
 *
 * A probe that stores one radiance per direction is a function of the normal; the cheapest form
 * that keeps a direction is the first three spherical-harmonic bands (L2, nine coefficients). This
 * header is the one definition of that basis: `IrradianceProbeGrid` stores a `ShIrradiance` per
 * probe, `Gfx::updateProbeGrid` and `probe_update.comp.hlsl` project the direct lights onto it,
 * and `lambert.frag.hlsl` evaluates it along the shading (bent) normal.
 *
 * ## The basis
 *
 * The real spherical harmonics up to `l = 2` - `Y_0 = K_0`, `Y_1 = K_1 (y, z, x)`,
 * `Y_2 = K_2 (xy, yz, 3z^2 - 1, xz, x^2 - y^2)` - with their normalisation constants folded into
 * the stored coefficients, so a coefficient is already the term's weight in
 *
 *     E(n) = c0 + c1 y + c2 z + c3 x + c4 xy + c5 yz + c6 (3z^2 - 1) + c7 xz + c8 (x^2 - y^2).
 *
 * `coefficients[0]` is therefore the mean irradiance (@ref Lotte::Material::ShIrradiance::mean), and
 * `ShIrradiance::constant(v)` is `{v, 0, ...}` - evaluation returns `v` exactly for every normal,
 * which is what keeps a direction-independent probe storing exactly the number `setProbe` was
 * given.
 *
 * ## The projection
 *
 * @ref Lotte::Material::ShIrradiance::addDirectionalLight projects a delta light of radiance `L` along `d` with the
 * Lambertian cosine-lobe convolution `A_l = (pi, 2pi/3, pi/4)` (Ramamoorthi & Hanrahan, "An
 * Efficient Representation for Irradiance Environment Maps", 2001):
 *
 *     c_i += A_l K_i^2 L B_i(d) = kShIrradianceProjection[i] * L * B_i(d),
 *
 * the nine products being @ref Lotte::Material::kShIrradianceProjection. Evaluation along `d` returns 1.06 `L` for
 * a light along `z` and a little under `L` along `x` - the truncation error of three bands, which
 * is also why @ref Lotte::Material::ShIrradiance::evaluate clamps to `>= 0`: behind the light the bands ring
 * negative.
 *
 * @section lte_spherical_harmonics_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the coefficients and their arithmetic | `glm::vec3`, `std::array` | a hand-rolled vector or a 27-float struct |
 * | the irradiance query it feeds | `IrradianceField` (`LteLighting.hpp`) | a second irradiance contract |
 * | probe storage and interpolation | `IrradianceProbeGrid`, `trilinearCell` (`LteProbeGrid.hpp`) | a second probe volume |
 * | the GPU half | `probe_update.comp.hlsl`, `lambert.frag.hlsl` (twins of this header) | a shader-only basis |
 *
 * `ShIrradiance` is one new type because nothing in the tree held a directional irradiance: every
 * `IrradianceField` returned one `glm::vec3` per position.
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace Lotte {
namespace Material {

/// @brief Coefficients of the L2 irradiance basis: one per spherical-harmonic term.
inline constexpr std::size_t ShIrradianceCoefficients = 9;

/// @brief `float4` slots one probe's @ref ShIrradiance occupies in the GPU probe buffer: one per
///        coefficient, `rgb` used - the layout `probe_update.comp.hlsl` writes and
///        `lambert.frag.hlsl` reads.
inline constexpr std::uint32_t ShProbeFloat4s = 9;

/// @brief `A_l K_i^2`: what a delta light of unit radiance contributes to basis term `i` along
///        its own direction (the Lambertian band factors `pi, 2pi/3, pi/4` times the squared
///        real-SH constants); see @ref ShIrradiance::addDirectionalLight.
inline constexpr std::array<float, ShIrradianceCoefficients> kShIrradianceProjection {
	0.25f, 0.5f, 0.5f, 0.5f, 0.9375f, 0.9375f, 0.078125f, 0.9375f, 0.234375f
};

/// @brief The nine basis polynomials `B_i(n)` - what a direction multiplies, the SH normalisation
///        already folded into the coefficients.
[[nodiscard]] inline std::array<float, ShIrradianceCoefficients> shBasis(
		const glm::vec3& direction) noexcept
{
	return { 1.0f, direction.y, direction.z, direction.x,
		direction.x * direction.y, direction.y * direction.z,
		3.0f * direction.z * direction.z - 1.0f, direction.x * direction.z,
		direction.x * direction.x - direction.y * direction.y };
}

/**
 * @brief An L2 spherical-harmonic irradiance: `E(n)` over the normal.
 *
 * Stored as nine `glm::vec3` coefficients in the basis @ref shBasis describes; `coefficients[0]`
 * is the mean irradiance. The arithmetic is coefficient-wise, so a diffuse bounce (a neighbour
 * average times an albedo) is `a + bounceAlbedo * b`.
 */
struct ShIrradiance {
	std::array<glm::vec3, ShIrradianceCoefficients> coefficients { };

	/// @brief The irradiance @p irradiance in every direction (the L0 band alone).
	[[nodiscard]] static ShIrradiance constant(const glm::vec3& irradiance) noexcept
	{
		ShIrradiance sh;
		sh.coefficients[0] = irradiance;
		return sh;
	}

	/**
	 * @brief Adds a delta light of @p radiance arriving from @p direction.
	 * @param direction Direction from the shading point towards the light; normalised here (a
	 *        zero vector contributes the mean term only).
	 * @param radiance Radiance arriving from that direction (the attenuated light colour).
	 */
	void addDirectionalLight(const glm::vec3& direction, const glm::vec3& radiance) noexcept
	{
		const float lengthSquared = glm::dot(direction, direction);
		if (!(lengthSquared > 1e-12f)) {
			coefficients[0] += radiance * kShIrradianceProjection[0];
			return;
		}
		const std::array<float, ShIrradianceCoefficients> basis =
			shBasis(direction / std::sqrt(lengthSquared));
		for (std::size_t index = 0; index < ShIrradianceCoefficients; ++index) {
			coefficients[index] += radiance * (kShIrradianceProjection[index] * basis[index]);
		}
	}

	/// @brief `E(normal)`, clamped to non-negative (three bands ring below zero behind a light).
	///        A zero-length @p normal returns the mean irradiance (@ref mean).
	[[nodiscard]] glm::vec3 evaluate(const glm::vec3& normal) const noexcept
	{
		const float lengthSquared = glm::dot(normal, normal);
		if (!(lengthSquared > 1e-12f)) {
			return glm::max(coefficients[0], glm::vec3(0.0f));
		}
		const std::array<float, ShIrradianceCoefficients> basis =
			shBasis(normal / std::sqrt(lengthSquared));
		glm::vec3 result = coefficients[0];
		for (std::size_t index = 1; index < ShIrradianceCoefficients; ++index) {
			result += coefficients[index] * basis[index];
		}
		return glm::max(result, glm::vec3(0.0f));
	}

	/// @brief The mean irradiance (the L0 band): what a single number per probe means.
	[[nodiscard]] const glm::vec3& mean() const noexcept { return coefficients[0]; }

	ShIrradiance& operator+=(const ShIrradiance& other) noexcept
	{
		for (std::size_t index = 0; index < ShIrradianceCoefficients; ++index) {
			coefficients[index] += other.coefficients[index];
		}
		return *this;
	}
};

/// @brief Coefficient-wise sum (the diffuse bounce adds a field to the direct one).
[[nodiscard]] inline ShIrradiance operator+(const ShIrradiance& a, const ShIrradiance& b) noexcept
{
	ShIrradiance sum = a;
	sum += b;
	return sum;
}

/// @brief Coefficient-wise scalar scale (a neighbour average after one bounce).
[[nodiscard]] inline ShIrradiance operator*(const ShIrradiance& sh, float scale) noexcept
{
	ShIrradiance scaled = sh;
	for (glm::vec3& coefficient : scaled.coefficients) {
		coefficient *= scale;
	}
	return scaled;
}

/// @brief Coefficient-wise per-channel scale (the bounce albedo).
[[nodiscard]] inline ShIrradiance operator*(const ShIrradiance& sh,
		const glm::vec3& scale) noexcept
{
	ShIrradiance scaled = sh;
	for (glm::vec3& coefficient : scaled.coefficients) {
		coefficient *= scale;
	}
	return scaled;
}

} // namespace Material
} // namespace Lotte

#endif // LTESPHERICALHARMONICS_HPP
