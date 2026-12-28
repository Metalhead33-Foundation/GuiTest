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
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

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

/** @brief What a portal surface does when a view looks into it. */
enum class PortalKind : std::uint8_t {
	Portal, ///< A window into another view; one level of recursion is typical.
	Mirror  ///< A mirror; reflects the scene, including other mirrors.
};

/** @brief One portal or mirror quad a view can create a child view through. */
struct PortalSurface {
	/** @brief World-space centre of the quad. */
	glm::vec3 centre { 0.0f };
	/** @brief Plane normal the quad faces; degenerate normals skip the portal. */
	glm::vec3 normal { 0.0f, 0.0f, 1.0f };
	/** @brief Quad half-extents along the plane's tangent and bitangent. */
	glm::vec2 halfExtent { 0.5f, 0.5f };
	/** @brief Mirror or one-way portal. */
	PortalKind kind = PortalKind::Portal;
};

/** @brief Bounds for @ref buildPortalViews. */
struct PortalViewSettings {
	/** @brief How many child-view levels to build recursively; `0` builds nothing. */
	std::uint32_t maxDepth = 3;
};

/** @brief One recursive child view produced by a portal or mirror. */
struct PortalChildView {
	/** @brief Always true for a produced view; a placeholder for future rejection records. */
	bool valid = true;
	/** @brief 0 for a view directly through a portal; each nested child adds one. */
	std::uint32_t depth = 0;
	/** @brief Index of the parent view in the returned vector, or `-1` for the root camera. */
	std::int32_t parent = -1;
	/** @brief Index of the @ref PortalSurface this view looks through. */
	std::uint32_t portal = 0;
	/** @brief `parentViewProjection * mirror(portal plane)` (or the pair teleport matrix). */
	glm::mat4 viewProjection { 1.0f };
	/** @brief World-to-view matrix of this child view (needed for the clip projection). */
	glm::mat4 view { 1.0f };
	/** @brief View-to-clip projection of this child view. */
	glm::mat4 projection { 1.0f };
	/** @brief Clip-depth range of @ref projection; carried for culling and oblique clipping. */
	Elv::Util::ClipDepthRange depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
	/** @brief World clip plane `(n, d)`; positive side kept. */
	glm::vec4 clipPlane { 0.0f, 0.0f, 0.0f, 1.0f };
	/** @brief The virtual eye position (reflected for mirrors, teleported for portal pairs). */
	glm::vec3 eye { 0.0f };
	/** @brief True when triangle winding is reversed (odd number of mirror reflections). */
	bool windingFlipped = true;
};

/**
 * @brief Builds the recursive child-view set for a frame.
 * @param camera Camera that sees the portals.
 * @param portals Portal/mirror quads in the scene.
 * @param settings Recursion bound.
 * @return Child views in breadth-first order (depth by depth, portals in list order); empty when
 *         @ref PortalViewSettings::maxDepth is zero or no portal is visible.
 *
 * A portal is visible to a view when it is front-facing (`dot(normal, eye - centre) > 0`), in
 * front of the eye and at least one of its centre/corner points projects inside the clip volume.
 * Each child mirrors its parent's view across the portal plane and clips at that plane; a portal
 * already on a view's own ancestor path is skipped, so a mirror cannot reflect itself forever.
 */
[[nodiscard]] MH_LOTTE_API std::vector<PortalChildView> buildPortalViews(const Camera& camera,
		std::span<const PortalSurface> portals, PortalViewSettings settings = {});

/** @brief A portal quad and the exit quad its view is teleported to. */
struct PortalPair {
	PortalSurface entry; ///< Portal the camera looks into.
	PortalSurface exit;  ///< Portal the virtual camera looks out of.
};

/**
 * @brief Proper rigid transform (`det = +1`) mapping the entry frame onto the exit frame rotated
 *        by 180 degrees around the exit bitangent so the viewer looks out through the exit normal
 *        without left-right mirroring or triangle-winding reversal.
 * @param entry Entry portal quad.
 * @param exit Exit portal quad.
 * @return A world-space rigid matrix; degenerate normals yield the identity.
 */
[[nodiscard]] MH_LOTTE_API glm::mat4 portalTransform(const PortalSurface& entry,
		const PortalSurface& exit) noexcept;

/**
 * @brief Builds recursive child views through portal pairs.
 * @param camera Camera that sees the entry portals.
 * @param pairs Portal pairs in scene order.
 * @param settings Recursion bound; `0` builds nothing.
 * @return Child views breadth-first: `eye = transform * parentEye`,
 *         `viewProjection = parentViewProjection * inverse(transform)`, `windingFlipped = false`,
 *         clip plane = the exit plane oriented to keep the side beyond the exit portal (opposite
 *         the virtual eye); entry visibility and per-path ancestor exclusion match
 *         @ref buildPortalViews.
 */
[[nodiscard]] MH_LOTTE_API std::vector<PortalChildView> buildPortalPairViews(const Camera& camera,
		std::span<const PortalPair> pairs, PortalViewSettings settings = {});

/**
 * @brief Applies the child view's world clip plane as an oblique near plane.
 * @param view Child view from @ref buildPortalViews / @ref buildPortalPairViews.
 * @return `projection' * view`, or `view.viewProjection` when the view has no usable plane.
 *
 * This is the Lengyel oblique near-plane construction in view space; it keeps the mirrored
 * view's depth ordering while clipping away geometry on the parent-eye side of the portal.
 */
[[nodiscard]] MH_LOTTE_API glm::mat4 portalClipViewProjection(
		const PortalChildView& view) noexcept;

/**
 * @brief Extracts the world-space frustum of a portal child view.
 * @param view Child view; its oblique clip plane is folded in.
 * @return The six frustum planes, ready for `Elv::Util::cullByFrustum`.
 */
[[nodiscard]] MH_LOTTE_API Elv::Util::Frustum portalViewFrustum(
		const PortalChildView& view) noexcept;

/**
 * @brief Tests whether an AABB is visible to a portal child view.
 * @param view Child view with its frustum and clip plane.
 * @param bounds World-space box to test.
 * @return False when the box is outside the child frustum or wholly behind its clip plane.
 */
[[nodiscard]] MH_LOTTE_API bool portalBoundsVisible(const PortalChildView& view,
		const Elv::Util::Aabb& bounds) noexcept;

/** @brief One RGBA16F colour-plus-depth render target per portal view slot. Move-only. */
class MH_LOTTE_API PortalViewTargets {
public:
	PortalViewTargets();
	~PortalViewTargets();
	PortalViewTargets(const PortalViewTargets&) = delete;
	PortalViewTargets& operator=(const PortalViewTargets&) = delete;
	PortalViewTargets(PortalViewTargets&&) noexcept;
	PortalViewTargets& operator=(PortalViewTargets&&) noexcept;
	/**
	 * @brief Creates @p levels targets with optional depth-stencil format.
	 * @param factory Resource factory owning the created images and framebuffers.
	 * @param width Target width in pixels; must be non-zero.
	 * @param height Target height in pixels; must be non-zero.
	 * @param levels Number of target slots to allocate; must be non-zero.
	 * @param depthFormat Depth or combined depth-stencil format (`DEPTH_COMPONENT24` by default).
	 * @return Allocated target collection.
	 * @throws std::invalid_argument For a zero width, height, or level count.
	 */
	[[nodiscard]] static PortalViewTargets create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, std::uint32_t levels,
			Kld::TextureFormat depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24);
	/// @brief True when at least one target exists and is valid.
	[[nodiscard]] bool isValid() const noexcept;
	/// @brief Number of targets.
	[[nodiscard]] std::uint32_t levelCount() const noexcept
	{
		return static_cast<std::uint32_t>(targets_.size());
	}
	/// @brief Target for @p level, or null when out of range.
	[[nodiscard]] const RenderTarget* target(std::uint32_t level) const noexcept;
	/// @brief Colour image handle for @p level, or 0 when out of range.
	[[nodiscard]] Kld::HandleId colorImage(std::uint32_t level) const noexcept;

private:
	std::vector<RenderTarget> targets_;
};

/** @brief Settings for the screen-space reflection march (bounded, or Hi-Z over a pyramid). */
struct ReflectionSettings {
	std::uint32_t maxSteps = 24;   ///< Hard bound on iterations per reflected ray: samples in the
								   ///< bounded march, samples plus tile skips in the Hi-Z traversal.
	float stepLength = 0.05f;      ///< World-space length of the shortest step; a tile skip is never shorter.
	float hitTolerance = 0.01f;    ///< Depth margin below the ray for a surface hit.
	float thickness = 0.05f;       ///< Maximum depth difference behind the surface.
	float maxDistance = 10.0f;     ///< Maximum ray distance in world units.
};

class HierarchicalDepthBuffer;

/** @brief A CPU view of the scene colour/depth images, projection and optional Hi-Z pyramid. */
struct ReflectionFrame {
	/// @brief Canonical (`+y` up, `[0, 1]` depth) view-projection that produced the depth image.
	glm::mat4 viewProjection { 1.0f };
	std::uint32_t width = 0;           ///< Image width.
	std::uint32_t height = 0;          ///< Image height.
	std::span<const float> depth;      ///< Row-major window depth, row 0 at top.
	std::span<const glm::fvec3> colour; ///< Row-major linear scene colour.
	/**
	 * @brief Optional Hi-Z pyramid built from @p depth; null runs the bounded march.
	 *
	 * With a built hierarchy @ref marchScreenSpaceReflection traverses it: a tile of the
	 * pyramid's nearest-depth channel that the ray passes entirely in front of is skipped in one
	 * iteration, so the same iteration budget reaches farther than fixed steps. Build the
	 * pyramid from this frame's @p depth image - its level 0 is the depth the traversal tests.
	 */
	const HierarchicalDepthBuffer* hierarchy = nullptr;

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
 *
 * Two traversals share one hit criterion (`rayDepth` inside `[scene - hitTolerance, scene +
 * thickness]`, `travelled` as a fraction of `maxDistance`, the entry colour on a miss):
 *
 * - **bounded**: uniform world-space steps of `stepLength`, one depth sample per iteration;
 * - **Hi-Z** (when @p frame carries a built `hierarchy`): at the sample, the coarsest tile of the
 *   pyramid's nearest-depth channel that the ray passes in front of for the whole crossing is
 *   skipped in one iteration; where no tile can be skipped the bounded step of `stepLength` is
 *   taken. A hit needs the ray to be within `hitTolerance` of a depth in the tile and every depth
 *   in the tile is at least its nearest value, so the ray being in front of `nearest -
 *   hitTolerance` at both ends of the crossing (the depth is monotone along the segment) proves
 *   the tile empty for the ray.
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
	 * @param inverseViewProjection Inverse of the **canonical** (y-up, `[0, 1]`-depth) view-projection
	 *        (`Gfx::Camera::canonicalViewProjection()`). The shader unprojects depth and re-projects
	 *        march points in canonical clip space, so a backend-mirrored matrix turns the
	 *        reflection upside down on a y-down backend.
	 * @param cameraPosition World-space camera position.
	 * @param settings Step bounds and tolerances.
	 * @param width Output width in pixels.
	 * @param height Output height in pixels.
	 * @param destination Storage-capable output image (a render target's colour image).
	 * @param surfaceNormal Optional encoded world-space normal of a surface drawn in front of the
	 *        opaque scene (`WaterPass::recordSurface`'s colour attachment); `0` means none.
	 * @param surfaceDepth Optional depth of that surface (`WaterPass::recordSurface`'s depth
	 *        attachment, same size as the output); `0` means none. Where it is nearer than
	 *        @p sceneDepth the trace starts from that surface, while hits are still tested against
	 *        @p sceneDepth - that is what lets a water surface reflect the geometry above it.
	 * @param hierarchy Optional nearest-depth Hi-Z chain (`DepthHierarchyPass::nearestImageHandle()`,
	 *        built from @p sceneDepth this frame); `0` runs the bounded uniform-step march.
	 * @param hierarchyLevels Level count of @p hierarchy (`DepthHierarchyPass::levelCount()`);
	 *        ignored when @p hierarchy is `0`. With a chain bound the shader traverses it
	 *        (`ssr.comp.hlsl`: `traceHierarchy`), the GPU twin of `marchScreenSpaceReflection`'s
	 *        Hi-Z path.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			Kld::HandleId sceneNormal, const glm::mat4& inverseViewProjection,
			const glm::vec3& cameraPosition, const ReflectionSettings& settings,
			std::uint16_t width, std::uint16_t height, Kld::HandleId destination,
			Kld::HandleId surfaceNormal = 0, Kld::HandleId surfaceDepth = 0,
			Kld::HandleId hierarchy = 0, std::uint32_t hierarchyLevels = 0);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 cameraPosition { 0.0f };
		/// x step length, y hit tolerance, z thickness, w max steps.
		glm::fvec4 parameters { 0.05f, 0.01f, 0.05f, 24.0f };
		/// x/y one texel, z y-flip, w max distance.
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 10.0f };
		/// x level count of the Hi-Z chain, y 1 to traverse it, z/w reserved.
		glm::fvec4 hierarchyInfo { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 192,
				  "reflection uniforms must stay a 192-byte std140 block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	std::optional<Texture> surfaceNormalFallback_;
	std::optional<Texture> surfaceDepthFallback_;
	std::optional<Texture> hierarchyFallback_;
	std::array<std::uint8_t, 4> neutralNormal_ { 128u, 128u, 255u, 255u };
	std::array<float, 1> whiteDepth_ { 1.0f };
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEREFLECTION_HPP
