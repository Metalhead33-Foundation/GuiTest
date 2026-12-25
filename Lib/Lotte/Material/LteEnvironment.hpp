#ifndef LTEENVIRONMENT_HPP
#define LTEENVIRONMENT_HPP
/**
 * @file LteEnvironment.hpp
 * @brief CPU cubemap environment utilities: irradiance convolution, GGX prefiltering and the
 *        split-sum BRDF lookup table.
 *
 * These are the CPU reference halves of the §5.2 image-based-lighting family. They operate on
 * plain six-face `RGBA`-like radiance arrays with no device dependency, so the white-furnace
 * properties can be pinned by `[ibl][prefilter]` and a `CubemapEnvironment` can implement the
 * existing `EnvironmentLight` seam without changing the shading function. The runtime GPU twin
 * is `Gfx::IblPrefilterPass` (`GFX/LteIblPrefilter.hpp`), which writes the same face order as
 * six-layer `Texture2DArray`s.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief Six faces of linear HDR radiance, face order `+X,-X,+Y,-Y,+Z,-Z`. */
struct CubemapImage {
	std::uint32_t size = 0; ///< Face edge length in texels.
	std::array<std::vector<glm::vec3>, 6> faces; ///< Row-major face payloads.

	/** @brief Builds a cube whose every texel is @p radiance. */
	[[nodiscard]] static CubemapImage constant(std::uint32_t size, const glm::vec3& radiance);
	/** @brief True when all six faces hold `size * size` texels. */
	[[nodiscard]] bool valid() const noexcept;
};

/** @brief Samples a cubemap direction with bilinear filtering and clamp-to-edge per face. */
[[nodiscard]] MH_LOTTE_API glm::vec3 sampleCubemap(const CubemapImage& cube,
		const glm::vec3& direction) noexcept;

/**
 * @brief Maps a direction to the cube face and uv this header's convention uses.
 * @param direction Direction to classify; normalized here. A zero vector maps to the `+Z` centre.
 * @param face Receives the face index, `+X,-X,+Y,-Y,+Z,-Z` order.
 * @param uv Receives the `[0, 1]` face coordinate.
 *
 * The CPU twin of `iblCubeFaceUv` in `ibl_common.hlsl`. It is public because the angular grid of a
 * 3D radiance cascade (`GFX/LteRadianceCascades.hpp`) is a cube map in this same convention: one
 * direction-to-grid rule serves the environment, the IBL prefilter and the cascade's probes.
 */
MH_LOTTE_API void cubemapFaceUv(const glm::vec3& direction, std::uint32_t& face,
				glm::fvec2& uv) noexcept;

/**
 * @brief The inverse of @ref cubemapFaceUv - the unit direction of a face and uv.
 * @param face Face index, `+X,-X,+Y,-Y,+Z,-Z` order (wrapped modulo six).
 * @param uv `[0, 1]` face coordinate.
 * @return The normalized direction (`iblFaceDirection` in `ibl_common.hlsl`).
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 cubemapFaceDirection(std::uint32_t face, glm::fvec2 uv) noexcept;

/** @brief Clamped-cosine irradiance convolution; the stored value is `E(n) / pi`. */
[[nodiscard]] MH_LOTTE_API CubemapImage convolveIrradiance(const CubemapImage& source,
		std::uint32_t outputSize = 0, std::uint32_t sampleCount = 64);

/** @brief GGX-prefiltered radiance mip chain, level 0 smooth and the last level at roughness 1. */
[[nodiscard]] MH_LOTTE_API std::vector<CubemapImage> prefilterRadiance(const CubemapImage& source,
		std::uint32_t levelCount = 5, std::uint32_t baseSize = 0, std::uint32_t sampleCount = 64);

/** @brief Split-sum `(scale, bias)` table: x is roughness, y is `N·V`, both in `[0, 1]`. */
struct BrdfLut {
	std::uint32_t size = 0;
	std::vector<glm::fvec2> texels;
	/// @brief Bilinear lookup; clamps both inputs to `[0, 1]`.
	[[nodiscard]] glm::fvec2 sample(float nDotV, float roughness) const noexcept;
};

/// @brief Generates the split-sum BRDF LUT by deterministic GGX importance sampling.
[[nodiscard]] MH_LOTTE_API BrdfLut generateBrdfLut(std::uint32_t size = 64,
		std::uint32_t sampleCount = 128);

/**
 * @brief An `EnvironmentLight` backed by generated irradiance/prefiltered cubes and a BRDF LUT.
 *
 * `fromCubemap` runs the CPU preprocessing; a caller that already owns prefiltered data can pass
 * the maps directly. Missing/empty maps degrade to zero/constant fallback rather than throwing.
 */
class CubemapEnvironment final : public EnvironmentLight {
public:
	CubemapEnvironment() = default;
	CubemapEnvironment(CubemapImage irradiance, std::vector<CubemapImage> prefiltered,
			BrdfLut lut = {});

	/** @brief Builds the irradiance cube, prefilter chain and BRDF LUT from one source cube. */
	[[nodiscard]] static CubemapEnvironment fromCubemap(const CubemapImage& source,
			std::uint32_t irradianceSize = 16, std::uint32_t prefilterBaseSize = 32,
			std::uint32_t levelCount = 5, std::uint32_t sampleCount = 64,
			std::uint32_t brdfSize = 32, std::uint32_t brdfSamples = 64);

	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& normal) const override;
	[[nodiscard]] glm::vec3 prefiltered(const glm::vec3& reflection,
			float roughness) const override;
	[[nodiscard]] glm::fvec2 brdf(float nDotV, float roughness) const noexcept override;
	/// @brief The LUT's `scale + bias`: the `F0 = 1` directional albedo the compensation divides by.
	[[nodiscard]] float specularEnergy(float nDotV, float roughness) const noexcept override;

	[[nodiscard]] const CubemapImage& irradianceMap() const noexcept { return irradiance_; }
	[[nodiscard]] const std::vector<CubemapImage>& prefilteredMaps() const noexcept
	{
		return prefiltered_;
	}
	[[nodiscard]] const BrdfLut& brdfLut() const noexcept { return lut_; }

private:
	CubemapImage irradiance_;
	std::vector<CubemapImage> prefiltered_;
	BrdfLut lut_;
};

} // namespace Material
} // namespace Lotte

#endif // LTEENVIRONMENT_HPP
