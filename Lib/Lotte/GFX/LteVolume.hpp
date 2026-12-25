#ifndef LTEVOLUME_HPP
#define LTEVOLUME_HPP
/**
 * @file LteVolume.hpp
 * @brief Box-bounded homogeneous volume: the CPU reference and the volume composite pass.
 *
 * A volume is an axis-aligned box with an extinction coefficient (`density`) and an emission
 * colour, the simplest readable volume renderer: a ray enters at `near`, leaves at `far` (or at
 * the scene depth, whichever comes first), and the homogeneous segment is integrated in closed
 * form - transmittance `T = exp(-density * length)` and `scene * T + emission * (1 - T)`.
 * `Shaders/volume.comp.hlsl` is the GPU twin of @ref Lotte::Gfx::integrateVolume and @ref Lotte::Gfx::volumeSegment.
 *
 * @section lte_volume_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | ray-box slab test | `Elv::Util::intersects(const Ray&, const Aabb&, float*, float*)` (`ElvRay.hpp`) | a second slab test |
 * | Beer-Lambert transmittance | `fogTransmittance` (`GFX/LteFroxelFog.hpp`) | a second extinction law |
 * | screen ray reconstruction | `fog.comp.hlsl`'s convention (`inverseViewProjection`, `texelSize.z` y-flip) | a second screen-space convention |
 * | compute pipeline and barriers | `ResourceFactory`, `recordImageBarrier`, `recordBindStorageImage` (`LteRenderTarget.hpp`) | a private barrier encoder |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief A box-bounded homogeneous volume: the slab, its extinction and its emission. */
struct VolumeSettings {
	/// @brief Corner with the smallest coordinates (world space, origin already subtracted).
	glm::fvec3 boundsMin { 0.0f };
	/// @brief Corner with the largest coordinates (world space, origin already subtracted).
	glm::fvec3 boundsMax { 0.0f };
	/// @brief Extinction per world unit; `0` leaves the scene untouched.
	float density = 0.0f;
	/// @brief Radiance emitted per unit optical depth; the in-scatter colour.
	glm::fvec3 emission { 1.0f };
	/** @brief True when the box is non-empty and the volume can change a pixel. */
	[[nodiscard]] bool valid() const noexcept
	{
		return boundsMin.x <= boundsMax.x && boundsMin.y <= boundsMax.y
			&& boundsMin.z <= boundsMax.z && density > 0.0f;
	}
};

/** @brief The segment of a camera-to-fragment ray inside a volume. */
struct VolumeSegment {
	bool hit = false;  ///< True when the ray spends a positive length inside the volume.
	float near = 0.0f; ///< Distance along the ray where the segment starts.
	float far = 0.0f;  ///< Distance along the ray where it ends (never past the fragment).
};

/**
 * @brief The slab segment of the ray from @p cameraPosition towards @p worldPosition.
 * @param cameraPosition Ray origin (the camera).
 * @param worldPosition The fragment the pixel's ray ends at.
 * @param settings The volume's box and density.
 * @return The entry/exit distances clamped to `[0, fragmentDistance]`; `hit` false when the
 *         ray misses the box or the segment is empty.
 */
[[nodiscard]] MH_LOTTE_API VolumeSegment volumeSegment(const glm::fvec3& cameraPosition,
		const glm::fvec3& worldPosition, const VolumeSettings& settings) noexcept;

/**
 * @brief The CPU reference of the volume composite for one pixel.
 * @param sceneColor Linear scene radiance sampled at the pixel.
 * @param cameraPosition Ray origin.
 * @param worldPosition World position reconstructed from the pixel's depth.
 * @param settings The volume's box, density and emission.
 * @return The segment's homogeneous integration over @p sceneColor, the twin of
 *         `volume.comp.hlsl`'s `main`.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 integrateVolume(const glm::fvec3& sceneColor,
		const glm::fvec3& cameraPosition, const glm::fvec3& worldPosition,
		const VolumeSettings& settings) noexcept;

/**
 * @brief Records the volume composite: one fullscreen compute pass over the scene and depth.
 *
 * The pass reads the scene colour and the scene depth, reconstructs each pixel's world position
 * through the inverse view-projection (the same convention `fog.comp.hlsl` uses, including its
 * y-flip flag) and writes the integrated colour into @p destination - a storage image, so the
 * caller runs it on its own copy of the scene colour or on the scene target before the HDR
 * chain consumes it.
 */
class MH_LOTTE_API VolumePass {
public:
	VolumePass();
	~VolumePass();
	VolumePass(const VolumePass&) = delete;
	VolumePass& operator=(const VolumePass&) = delete;
	VolumePass(VolumePass&&) noexcept;
	VolumePass& operator=(VolumePass&&) noexcept;

	/** @brief Creates the compute pipeline, sampler and uniform block. */
	[[nodiscard]] static VolumePass create(ResourceFactory& factory,
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Records the volume composite for one volume.
	 * @param sceneColor Scene colour texture (or render target image) to sample.
	 * @param sceneDepth Scene depth in the canonical `[0, 1]` range.
	 * @param destination Storage image written with the composited colour.
	 * @param settings Volume box, density and emission.
	 * @param inverseViewProjection Inverse of the current canonical view-projection.
	 * @param cameraPosition Camera position in the frame's world space.
	 * @param width Destination width in pixels; @param height Destination height in pixels.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth, Kld::HandleId destination,
			const VolumeSettings& settings, const glm::mat4& inverseViewProjection,
			const glm::vec3& cameraPosition, std::uint16_t width, std::uint16_t height);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::fvec4 cameraPosition { 0.0f };
		/// @brief The box's minimum corner; `w` is the extinction per world unit.
		glm::fvec4 volumeMin { 0.0f };
		/// @brief The box's maximum corner; `w` reserved.
		glm::fvec4 volumeMax { 0.0f };
		/// @brief Emission colour; `w` reserved.
		glm::fvec4 emission { 1.0f };
		/// @brief x/y one texel, z y-flip flag, w reserved.
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 144,
			"the volume block must stay one 144-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEVOLUME_HPP
