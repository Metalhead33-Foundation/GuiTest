#ifndef LTEFROXELFOG_HPP
#define LTEFROXELFOG_HPP
/**
 * @file LteFroxelFog.hpp
 * @brief Bounded volumetric fog: extinction/phase reference, a small CPU froxel volume seam and
 *        the fullscreen fog composite recorder.
 *
 * The composite is a bounded screen-space integration along each view ray (distance clamped to
 * `FogSettings::maxDistance`), with the Henyey-Greenstein phase for the directional light. The
 * `FroxelVolume` CPU storage is the seam a cluster-grid compute pass can fill later; the
 * arithmetic is shared so the two paths agree.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Homogeneous fog and one directional light. */
struct FogSettings {
	bool enabled = false;                  ///< Enables the pass in a caller's pipeline.
	float density = 0.02f;                 ///< Extinction per world unit.
	float anisotropy = 0.6f;               ///< Henyey-Greenstein g in `(-1, 1)`.
	float maxDistance = 64.0f;             ///< Longest integrated ray in world units.
	glm::fvec3 scattering { 0.7f, 0.8f, 0.9f }; ///< Scattering colour.
	glm::fvec3 lightDirection { 0.0f, -1.0f, 0.0f }; ///< Direction towards the light.
	glm::fvec3 lightColour { 1.0f };       ///< Incoming directional radiance.
};

/// @brief Henyey-Greenstein phase function; returns `1 / (4*pi)` at `g = 0`.
[[nodiscard]] MH_LOTTE_API float henyeyGreenstein(float cosTheta, float anisotropy) noexcept;

/// @brief Beer-Lambert transmittance `exp(-density * distance)`.
[[nodiscard]] MH_LOTTE_API float fogTransmittance(float density, float distance) noexcept;

/**
 * @brief Integrates one homogeneous fog segment over @p sceneColor.
 * @param sceneColor Linear scene radiance behind the fog.
 * @param viewDirection Normalized camera-to-point direction.
 * @param distance Segment length in world units.
 * @param settings Fog and light parameters.
 * @return `sceneColor * T + scattering * lightColour * phase * (1 - T)`.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 integrateFogSegment(const glm::fvec3& sceneColor,
		const glm::fvec3& viewDirection, float distance, const FogSettings& settings) noexcept;

/** @brief A small CPU froxel grid: per-cell transmittance and in-scattered radiance. */
struct FroxelVolume {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t depth = 0;
	std::vector<float> transmittance;
	std::vector<glm::fvec3> inscatter;

	/// @brief Trilinear sample at `(u, v, w)` in `[0, 1]`; clamp-to-edge.
	[[nodiscard]] float sampleTransmittance(glm::fvec3 uvz) const noexcept;
	/// @brief Trilinear in-scatter sample at `(u, v, w)` in `[0, 1]`.
	[[nodiscard]] glm::fvec3 sampleInscatter(glm::fvec3 uvz) const noexcept;
};

/// @brief Builds a homogeneous froxel grid from @p settings (CPU reference/seam).
[[nodiscard]] MH_LOTTE_API FroxelVolume buildFroxelVolume(std::uint32_t width,
		std::uint32_t height, std::uint32_t depth, const FogSettings& settings);

/** @brief Records the bounded fullscreen fog composite into the currently open pass. */
class MH_LOTTE_API FroxelFogPass {
public:
	FroxelFogPass();
	~FroxelFogPass();
	FroxelFogPass(const FroxelFogPass&) = delete;
	FroxelFogPass& operator=(const FroxelFogPass&) = delete;
	FroxelFogPass(FroxelFogPass&&) noexcept;
	FroxelFogPass& operator=(FroxelFogPass&&) noexcept;

	[[nodiscard]] static FroxelFogPass create(ResourceFactory& factory,
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Records the fog composite.
	 * @param sceneColor Linear scene colour image.
	 * @param sceneDepth Scene depth attachment (`[0, 1]`).
	 * @param inverseViewProjection Inverse of the frame's view-projection.
	 * @param cameraPosition World-space camera position.
	 * @param settings Fog and light parameters.
	 * @param width Output width in pixels.
	 * @param height Output height in pixels.
	 * @param destination Storage-capable output image (a render target's colour image).
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
			const FogSettings& settings, std::uint16_t width, std::uint16_t height,
			Kld::HandleId destination);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::fvec4 cameraPosition { 0.0f };
		/// x density, y anisotropy, z max distance, w reserved.
		glm::fvec4 parameters { 0.02f, 0.6f, 64.0f, 0.0f };
		glm::fvec4 scattering { 0.7f, 0.8f, 0.9f, 0.0f };
		glm::fvec4 lightDirection { 0.0f, -1.0f, 0.0f, 0.0f };
		glm::fvec4 lightColour { 1.0f, 1.0f, 1.0f, 0.0f };
		/// x/y one texel, z y-flip flag, w reserved.
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 160,
				  "fog uniforms must stay a 160-byte std140 block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFROXELFOG_HPP
