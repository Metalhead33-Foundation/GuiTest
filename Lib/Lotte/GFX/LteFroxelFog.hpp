#ifndef LTEFROXELFOG_HPP
#define LTEFROXELFOG_HPP
/**
 * @file LteFroxelFog.hpp
 * @brief Bounded volumetric fog: extinction/phase reference, a cluster-grid 3D froxel volume and
 *        the fullscreen fog composite recorder.
 *
 * The composite is a bounded screen-space integration along each view ray (distance clamped to
 * `FogSettings::maxDistance`), with the Henyey-Greenstein phase for the directional light. The
 * `FroxelVolume` CPU storage is filled by `buildFroxelVolume`; the GPU path fills a 3D storage
 * texture on `ClusterGrid` dimensions in `fog.fill` and samples it in `fog.comp`.
 *
 * @section lte_froxel_fog_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the grid dimensions and depth convention | `ClusterGrid` (`GFX/LteLightClusters.hpp`) | a second froxel-grid struct |
 * | the CPU volume and ray reference | `FroxelVolume`, `buildFroxelVolume`, `integrateFogSegment`, `henyeyGreenstein` | a second fog integrator |
 * | the compute-writable volume | `StorageTexture3D` (`GFX/LteRenderTarget.hpp`), `ResourceFactory::createTexture3D`, `OpCreateTexture3D::usage` | a private 3D storage resource |
 * | the sampled read in the composite | `TextureBindingType::Texture3D` and the pass's existing clamp sampler | a second 3D sampling path |
 * | the barriers and destination | `recordImageBarrier` (`GFX/LteRenderTarget.hpp`) | a private barrier encoder |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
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
	/**
	 * @brief Slice distribution along the view ray; @ref ClusterSliceDistribution::Linear (the
	 *        default) divides `maxDistance` evenly and keeps the historical behaviour.
	 *
	 * @ref ClusterSliceDistribution::Logarithmic spaces the slices between @ref nearPlane and
	 * @ref farPlane as `n (f/n)^(k/z)` - the same distribution and the same planes as a
	 * `ClusterGrid` with logarithmic slices, so the fog's slabs and the cluster cells line up.
	 */
	ClusterSliceDistribution slices = ClusterSliceDistribution::Linear;
	/// @brief View distance of the first slice boundary, for logarithmic slices.
	float nearPlane = 0.0f;
	/// @brief View distance of the last slice boundary, for logarithmic slices.
	float farPlane = 0.0f;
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

/**
 * @brief A CPU froxel grid: per-cell segment transmittance and phase-free in-scattered radiance.
 *
 * `transmittance[cell]` is the transmittance across that cell segment.
 * `inscatter[cell]` is phase-free scattered radiance for that segment (scattering and light
 * colour, without the view-dependent Henyey-Greenstein phase). The composite and
 * @ref integrateFroxelVolume apply the phase once per view ray. The layout is x fastest, then
 * y, then z: `(z * height + y) * width + x`.
 */
struct FroxelVolume {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t depth = 0;
	/// @brief Slice distribution the volume was built with; @ref integrateFroxelVolume follows it.
	ClusterSliceDistribution slices = ClusterSliceDistribution::Linear;
	/// @brief View distance of the first slice boundary, for logarithmic slices.
	float nearPlane = 0.0f;
	/// @brief View distance of the last slice boundary, for logarithmic slices.
	float farPlane = 0.0f;
	std::vector<float> transmittance;
	std::vector<glm::fvec3> inscatter;

	/// @brief Trilinear sample at `(u, v, w)` in `[0, 1]`; clamp-to-edge.
	[[nodiscard]] float sampleTransmittance(glm::fvec3 uvz) const noexcept;
	/// @brief Trilinear in-scatter sample at `(u, v, w)` in `[0, 1]`.
	[[nodiscard]] glm::fvec3 sampleInscatter(glm::fvec3 uvz) const noexcept;
};

/**
 * @brief Builds a per-cell homogeneous froxel grid from @p settings (CPU reference).
 *
 * Each depth slice is one segment. A linear slice's thickness is `maxDistance / depth`; a
 * logarithmic slice `k`'s is the gap between its two boundaries, `n (f/n)^((k+1)/depth) - n
 * (f/n)^(k/depth)` (`clusterSliceViewDepth` on the same planes), so the far slabs grow with
 * distance. A slice's transmittance is `exp(-density * thickness)` and its phase-free in-scatter
 * is `scattering * lightColour * (1 - transmittance)`. The view-dependent phase stays in
 * @ref integrateFroxelVolume and the composite. The distribution is recorded on the volume so
 * the march uses the same one.
 */
[[nodiscard]] MH_LOTTE_API FroxelVolume buildFroxelVolume(std::uint32_t width,
		std::uint32_t height, std::uint32_t depth, const FogSettings& settings);

/**
 * @brief CPU reference for integrating a froxel volume along one bounded view ray.
 * @param sceneColor Linear scene radiance behind the fog.
 * @param viewDirection Normalized camera-to-point direction.
 * @param distance Segment length in world units; clamped to `settings.maxDistance`.
 * @param volumeUv Screen tile coordinate `(u, v)` in `[0, 1]` selecting the x/y column.
 * @param volume Per-cell froxel volume.
 * @param settings Fog parameters, including the Henyey-Greenstein phase.
 * @return The fogged colour, matching the shader's per-cell front-to-back integration.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 integrateFroxelVolume(const glm::fvec3& sceneColor,
		const glm::fvec3& viewDirection, float distance, const glm::fvec2& volumeUv,
		const FroxelVolume& volume, const FogSettings& settings) noexcept;

/** @brief Records the cluster-grid fog fill and the bounded fullscreen fog composite. */
class MH_LOTTE_API FroxelFogPass {
public:
	FroxelFogPass();
	~FroxelFogPass();
	FroxelFogPass(const FroxelFogPass&) = delete;
	FroxelFogPass& operator=(const FroxelFogPass&) = delete;
	FroxelFogPass(FroxelFogPass&&) noexcept;
	FroxelFogPass& operator=(FroxelFogPass&&) noexcept;

	[[nodiscard]] static FroxelFogPass create(ResourceFactory& factory,
			ClipSpaceConventions conventions = {}, ClusterGrid grid = {});
	[[nodiscard]] bool isValid() const noexcept
	{
		return fillPipeline_.id() != 0 && pipeline_.id() != 0 && volume_.isValid()
			&& uniforms_.id() != 0;
	}
	/** @brief The cluster grid the fill is dispatched over. */
	[[nodiscard]] const ClusterGrid& grid() const noexcept { return grid_; }
	/** @brief The 3D RGBA16F fog volume sampled by the composite. */
	[[nodiscard]] Kld::HandleId volumeTexture() const noexcept { return volume_.imageHandle(); }
	/** @brief Number of cells in the fog volume. */
	[[nodiscard]] std::uint32_t volumeCellCount() const noexcept { return grid_.x * grid_.y * grid_.z; }
	/** @brief The fill pipeline handle. */
	[[nodiscard]] Kld::HandleId fillPipeline() const noexcept { return fillPipeline_.id(); }
	/** @brief The composite pipeline handle. */
	[[nodiscard]] Kld::HandleId compositePipeline() const noexcept { return pipeline_.id(); }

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
	 *
	 * Records `fog.fill` into the pass-owned 3D volume, an image barrier from compute write to
	 * compute/fragment read, then the `fog.comp` composite reading that volume.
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
		/// x/y/z froxel grid, w reserved.
		glm::uvec4 froxelGrid { 0u };
		/// x near plane, y far plane, z logarithmic flag, w reserved (`FogSettings::slices`).
		glm::fvec4 sliceDepth { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 192,
				  "fog uniforms must stay a 192-byte std140 block");

	ResourceFactory* factory_ = nullptr;
	ClusterGrid grid_ {};
	Lotte::ComputePipeline fillPipeline_;
	Lotte::ComputePipeline pipeline_;
	StorageTexture3D volume_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFROXELFOG_HPP
