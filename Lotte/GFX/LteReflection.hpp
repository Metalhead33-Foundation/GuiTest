#ifndef LTEREFLECTION_HPP
#define LTEREFLECTION_HPP
/**
 * @file LteReflection.hpp
 * @brief Planar-reflection math and a bounded screen-space reflection reference/pass.
 *
 * Reflections stay screen-space: the CPU march walks a reflected ray against the scene depth
 * image, and the GPU pass transcribes the same bounded march/fallback. There is no hardware
 * ray tracing and no scene BVH. Planar mirrors are represented by the reflected view-projection;
 * the caller clips geometry against the mirror plane when it renders the reflection target.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>

namespace Lotte {
namespace Gfx {

/** @brief The mirror-plane geometry and reflected camera matrices for one planar reflection. */
struct PlanarReflection {
	/// @brief True when the supplied plane normal was usable.
	bool valid = false;
	/// @brief Normalized plane `(nx, ny, nz, d)` with `n·p + d = 0`.
	glm::vec4 plane { 0.0f, 1.0f, 0.0f, 0.0f };
	/// @brief World reflection matrix across the plane (involution).
	glm::mat4 mirror { 1.0f };
	/// @brief The mirrored camera's view matrix (`view * mirror`).
	glm::mat4 virtualView { 1.0f };
	/// @brief The original projection, used for the mirrored render.
	glm::mat4 virtualProjection { 1.0f };
	/// @brief `virtualProjection * virtualView`.
	glm::mat4 virtualViewProjection { 1.0f };
	/// @brief The mirrored eye position.
	glm::vec3 virtualEye { 0.0f };
	/// @brief The mirrored view direction.
	glm::vec3 virtualForward { 0.0f, 0.0f, -1.0f };
};

/**
 * @brief Builds the reflected view-projection for a mirror plane.
 * @param camera Camera that sees the mirror.
 * @param planePoint A point on the mirror plane.
 * @param planeNormal Plane normal; non-unit and degenerate normals are handled safely.
 * @return The reflection; @ref PlanarReflection::valid is false for a degenerate plane.
 */
[[nodiscard]] MH_LOTTE_API PlanarReflection planarReflection(const Camera& camera,
		const glm::vec3& planePoint, const glm::vec3& planeNormal) noexcept;

/// @brief Reflects a world point across a plane as returned in @ref PlanarReflection::plane.
[[nodiscard]] MH_LOTTE_API glm::vec3 reflectAcrossPlane(const glm::vec3& point,
		const glm::vec4& plane) noexcept;

/** @brief Settings for the bounded screen-space reflection march. */
struct ReflectionSettings {
	std::uint32_t maxSteps = 24;   ///< Hard bound on samples per reflected ray.
	float stepLength = 0.05f;      ///< World-space length per screen-space step.
	float hitTolerance = 0.01f;    ///< Depth margin below the ray for a surface hit.
	float thickness = 0.05f;       ///< Maximum depth difference behind the surface.
	float maxDistance = 10.0f;     ///< Maximum ray distance in world units.
};

/** @brief A CPU view of the scene colour/depth images and projection for the reflection march. */
struct ReflectionFrame {
	glm::mat4 viewProjection { 1.0f }; ///< Projection that produced the depth image.
	std::uint32_t width = 0;           ///< Image width.
	std::uint32_t height = 0;          ///< Image height.
	std::span<const float> depth;      ///< Row-major window depth, row 0 at top.
	std::span<const glm::fvec3> colour; ///< Row-major linear scene colour.

	[[nodiscard]] float depthAt(glm::fvec2 uv) const noexcept;
	[[nodiscard]] glm::fvec3 colourAt(glm::fvec2 uv) const noexcept;
};

/** @brief What one screen-space reflection march found. */
struct ReflectionResult {
	bool hit = false;           ///< True when a scene surface was hit.
	glm::fvec2 uv { 0.0f };     ///< Screen coordinate of the sample (clamped on a miss).
	float travelled = 0.0f;     ///< Distance travelled as a fraction of `maxDistance`.
	glm::vec3 colour { 0.0f };  ///< Hit colour, or the entry colour on a miss.
};

/**
 * @brief Marches one reflected ray in screen space.
 * @param frame Scene colour/depth and projection.
 * @param entryUv Entry pixel's normalized screen coordinate.
 * @param entryWorld World-space point on the reflecting surface.
 * @param direction Unit reflected world direction.
 * @param settings Bounds and tolerances.
 * @return The hit or the entry colour fallback; never throws.
 */
[[nodiscard]] MH_LOTTE_API ReflectionResult marchScreenSpaceReflection(
		const ReflectionFrame& frame, glm::fvec2 entryUv, const glm::vec3& entryWorld,
		const glm::vec3& direction, const ReflectionSettings& settings = {});

/** @brief Records a bounded screen-space reflection resolve into a separate target. */
class MH_LOTTE_API ScreenSpaceReflectionPass {
public:
	ScreenSpaceReflectionPass();
	~ScreenSpaceReflectionPass();
	ScreenSpaceReflectionPass(const ScreenSpaceReflectionPass&) = delete;
	ScreenSpaceReflectionPass& operator=(const ScreenSpaceReflectionPass&) = delete;
	ScreenSpaceReflectionPass(ScreenSpaceReflectionPass&&) noexcept;
	ScreenSpaceReflectionPass& operator=(ScreenSpaceReflectionPass&&) noexcept;

	[[nodiscard]] static ScreenSpaceReflectionPass create(ResourceFactory& factory,
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Records one reflection resolve.
	 * @param sceneColor Linear HDR scene colour.
	 * @param sceneDepth Sampleable scene depth.
	 * @param sceneNormal Encoded world-space geometric normal (`normal * 0.5 + 0.5`).
	 * @param inverseViewProjection Inverse of the current view-projection.
	 * @param cameraPosition World-space camera position.
	 * @param settings Step bounds and tolerances.
	 * @param width Output width in pixels.
	 * @param height Output height in pixels.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			Kld::HandleId sceneNormal, const glm::mat4& inverseViewProjection,
			const glm::vec3& cameraPosition, const ReflectionSettings& settings,
			std::uint16_t width, std::uint16_t height);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 cameraPosition { 0.0f };
		/// x step length, y hit tolerance, z thickness, w max steps.
		glm::fvec4 parameters { 0.05f, 0.01f, 0.05f, 24.0f };
		/// x/y one texel, z y-flip, w max distance.
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 10.0f };
	};
	static_assert(sizeof(Uniforms) == 176,
				  "reflection uniforms must stay a 176-byte std140 block");

	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEREFLECTION_HPP
