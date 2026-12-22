#ifndef LTESHADOWCASCADES_HPP
#define LTESHADOWCASCADES_HPP
/**
 * @file LteShadowCascades.hpp
 * @brief The cascaded-shadow-map seam of `docs/graphics/RENDERING_ROADMAP.md` §5.3: split distances,
 *        per-cascade light cameras and texel snapping.
 *
 * `DirectionalShadowMap` (`GFX/LteShadowMap.hpp`) already owns one map: the light camera, the 3x3 PCF
 * reference and the depth-only pass. Cascades do not change any of that - they change *which box*
 * the light camera covers, and the roadmap names the two things that make them more than a loop:
 *
 * 1. **The split scheme.** A uniform split wastes resolution on the near field; a logarithmic split
 *    wastes it on the far field. The practical scheme blends the two with one parameter, and a
 *    `[cascades]` test pins the endpoints (`lambda = 0` is uniform, `lambda = 1` is logarithmic).
 * 2. **Texel snapping.** A light camera that follows the view frustum sub-texel-exactly makes every
 *    shadow edge crawl when the camera moves. Snapping the box's centre to whole shadow texels is
 *    what makes the picture stable, and it is the property that is hard to see and easy to lose.
 *
 * What is *not* here: the atlas layout (a single sheet with per-cascade viewports is the GLES-safe
 * storage choice §5.3 records), the cascade *selection* in a shader, and blending between cascades.
 * Those consume the matrices this header produces.
 *
 * @section lte_cascades_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the camera's slice of space | `CascadeView`, the same parameters `Gfx::Camera` holds | a second camera |
 * | the light-space box | `glm`'s `lookAt`/`ortho`, as `DirectionalShadowMap` builds them | a private projection builder |
 * | the split distances | the practical split scheme, described below | a ladder of magic numbers |
 * | per-cascade caster bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) when a caller culls casters | a second box type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Gfx {

struct FrameUniforms;

/**
 * @brief The camera a cascade set is built for, as parameters rather than an object.
 *
 * Deliberately not a `Gfx::Camera`: a cascade builder is CPU math a test drives directly, and the
 * camera's job is to adapt a projection to a backend. Passing the four numbers keeps the builder
 * usable from a tool or a bake, and `Gfx::Camera` already exposes the view matrix a caller fills
 * this from.
 */
struct CascadeView {
	/// @brief World-to-view matrix; the canonical right-handed, looking down `-z` form.
	glm::mat4 view { 1.0f };
	/// @brief Vertical field of view, radians.
	float fovYRadians = 1.0f;
	/// @brief Width/height ratio.
	float aspect = 1.0f;
	/// @brief Near distance.
	float nearPlane = 0.1f;
	/// @brief Far distance; the last cascade ends here.
	float farPlane = 200.0f;
};

/** @brief The cascade set's shape. */
struct CascadeSettings {
	/// @brief Number of cascades; `0` produces an empty set.
	std::uint8_t count = 3;
	/// @brief Blend between the uniform (`0`) and logarithmic (`1`) split schemes.
	float splitLambda = 0.7f;
	/// @brief Shadow map edge length in texels; the snapping granularity.
	std::uint16_t resolution = 1024;
	/// @brief Extra light-space depth on both sides of each cascade's box.
	float depthPadding = 1.0f;
	/// @brief World-unit quantum the cascade radius is rounded up to; `0` disables quantisation.
	///
	/// Quantising the box's half-extent keeps the texel size and projection stable while the camera
	/// moves sub-texel distances; without it the radius changes every frame and the whole shadow
	/// grid swims even when the origin is snapped.
	float radiusQuantum = 0.25f;
};

/** @brief Two-cascade blend weights for one receiver distance. */
struct CascadeSelection {
	/// @brief Cascade whose visibility is sampled first.
	std::uint32_t primary = 0;
	/// @brief Cascade blended towards near a split; equal to `primary` when there is no blend.
	std::uint32_t secondary = 0;
	/// @brief Blend weight towards @ref secondary in `[0, 0.5]`.
	float blend = 0.0f;
};

/**
 * @brief Selects the primary/secondary cascade and blend weight for a view distance.
 * @param viewDistance Distance from the camera in world units.
 * @param split0 First cascade far distance.
 * @param split1 Second cascade far distance.
 * @param count Number of active cascades (1..3).
 * @param blendFraction Transition half-band as a fraction of the split distance; `0` disables it.
 * @return The selection; the shader's cascade selector transcribes the same rule.
 */
[[nodiscard]] MH_LOTTE_API CascadeSelection selectCascade(float viewDistance, float split0,
														  float split1, std::uint32_t count,
														  float blendFraction) noexcept;

/** @brief One cascade: its slice of the view frustum and the light camera that covers it. */
struct Cascade {
	/// @brief View-space distance where this cascade starts.
	float nearDistance = 0.0f;
	/// @brief View-space distance where the next cascade takes over.
	float farDistance = 0.0f;
	/// @brief The orthographic light camera's world-to-clip matrix.
	glm::mat4 lightViewProjection { 1.0f };
	/// @brief World-space centre of the (snapped) light box.
	glm::vec3 lightSpaceOrigin { 0.0f };
	/// @brief World units per shadow texel; a receiver's bias is scaled by it.
	float texelWorldSize = 0.0f;
};

/**
 * @brief The eight world-space corners of one slice of the view frustum.
 * @param view The camera.
 * @param nearDistance Slice start, view-space distance.
 * @param farDistance Slice end.
 * @return Corners in the order `(-x,-y) (+x,-y) (+x,+y) (-x,+y)` for the near plane, then the same
 *         four for the far plane.
 */
[[nodiscard]] MH_LOTTE_API std::array<glm::vec3, 8> cascadeCorners(const CascadeView& view,
																  float nearDistance,
																  float farDistance) noexcept;

/**
 * @brief Snaps a light-space point to whole shadow texels.
 * @param lightSpacePoint Point in the light camera's space.
 * @param texelWorldSize World units per texel; `0` returns the point unchanged.
 * @return The point with each coordinate floored to a texel boundary.
 *
 * Floor rather than round-to-nearest, so the snapped value is stable under any sub-texel motion of
 * the camera and a comparison against a reference is exact. This is the function that stops a
 * moving camera from making a shadow's edge crawl.
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 snapToTexel(const glm::vec3& lightSpacePoint,
												 float texelWorldSize) noexcept;

/**
 * @brief The practical split scheme's distances.
 * @param view The camera.
 * @param settings The cascade shape.
 * @return One distance per cascade, ascending; empty when the settings are unusable.
 *
 * `lambda * near (far/near)^p + (1 - lambda) * (near + (far - near) p)` for `p = i / count`. The
 * endpoints are exact: the first split is above the near plane and the last is the far plane.
 */
[[nodiscard]] MH_LOTTE_API std::vector<float> cascadeSplits(const CascadeView& view,
															const CascadeSettings& settings);

/**
 * @brief Builds one cascade per split.
 * @param view The camera.
 * @param lightDirection Direction **towards** the light; normalized here.
 * @param settings The cascade shape.
 * @return The cascades in near-to-far order; empty when the settings are unusable.
 *
 * Each cascade gets a box that encloses its slice's eight corners, a light camera looking along
 * @p lightDirection, and a texel-snapped centre. Snapping happens in light space *after* the box is
 * measured, because the box's size is what decides the texel size - snapping before would quantise
 * the wrong quantity.
 */
[[nodiscard]] MH_LOTTE_API std::vector<Cascade> computeCascades(
	const CascadeView& view, const glm::vec3& lightDirection, const CascadeSettings& settings);

/// @brief Default columns of the cascade depth atlas (`3 x 1` for the three cascades).
inline constexpr std::uint32_t CascadeShadowAtlasColumns = 3;
/// @brief Default rows of the cascade depth atlas.
inline constexpr std::uint32_t CascadeShadowAtlasRows = 1;

/**
 * @brief Tile of cascade @p cascade in a default `3 x 1` cascade depth atlas.
 * @param cascade Cascade index in `[0, 3)`.
 * @param tileSize Edge length of one square cascade tile in pixels.
 * @return Tile rectangle in top-left pixels; empty for an invalid cascade.
 */
[[nodiscard]] MH_LOTTE_API PixelRect cascadeShadowAtlasTile(std::uint32_t cascade,
		std::uint16_t tileSize) noexcept;

/**
 * @brief One depth target holding every cascade as a square tile.
 *
 * The atlas keeps the three cascade maps in one depth image while the forward shader still binds
 * that image at the cascade slots; `FrameUniforms::shadowAtlas` tells it the tile grid so each
 * sample remaps into the selected cascade. `ShadowPass` already records into a `PixelRect` tile,
 * so no atlas-specific depth pass is needed.
 *
 * @section lte_cascade_atlas_reuse What this is built from
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | depth target and pass | `RenderTarget`, `RenderPassScope` (`GFX/LteRenderTarget.hpp`) | a second framebuffer wrapper |
 * | tile recording | `ShadowPass::record(..., PixelRect, ...)` (`GFX/LteShadowMap.hpp`) | a second depth-only draw path |
 * | frame metadata | `FrameUniforms::shadowAtlas` (`GFX/LteForwardPass.hpp`) | a second uniform layout |
 */
class MH_LOTTE_API CascadeShadowAtlas {
public:
	CascadeShadowAtlas() = default;
	~CascadeShadowAtlas() = default;
	CascadeShadowAtlas(const CascadeShadowAtlas&) = delete;
	CascadeShadowAtlas& operator=(const CascadeShadowAtlas&) = delete;
	CascadeShadowAtlas(CascadeShadowAtlas&&) noexcept = default;
	CascadeShadowAtlas& operator=(CascadeShadowAtlas&&) noexcept = default;

	/**
	 * @brief Creates one depth target with @p cascadeCount square tiles.
	 * @param factory Factory recording the target.
	 * @param tileSize Edge length of one tile in pixels; zero throws.
	 * @param cascadeCount Number of cascade tiles, `1..3`; zero throws.
	 * @param columns Preferred atlas columns; clamped to @p cascadeCount and at least one.
	 */
	[[nodiscard]] static CascadeShadowAtlas create(ResourceFactory& factory,
			std::uint16_t tileSize, std::uint32_t cascadeCount = 3,
			std::uint32_t columns = CascadeShadowAtlasColumns);

	[[nodiscard]] bool isValid() const noexcept { return target_.isValid(); }
	/// @brief The shared target whose depth attachment holds every tile.
	[[nodiscard]] const RenderTarget* target() const noexcept
	{ return isValid() ? &target_ : nullptr; }
	/// @brief Depth image of the atlas, or zero when invalid.
	[[nodiscard]] Kld::HandleId depthImage() const noexcept
	{ return isValid() ? target_.depthImage().id() : Kld::HandleId{ 0 }; }
	[[nodiscard]] std::uint16_t tileSize() const noexcept { return tileSize_; }
	[[nodiscard]] std::uint32_t cascadeCount() const noexcept { return cascadeCount_; }
	[[nodiscard]] std::uint32_t columns() const noexcept { return columns_; }
	[[nodiscard]] std::uint32_t rows() const noexcept { return rows_; }
	/// @brief Tile for @p cascade, or an empty rect when out of range.
	[[nodiscard]] PixelRect tile(std::uint32_t cascade) const noexcept;
	/// @brief Writes this atlas' grid into @p frame's `shadowAtlas`/`shadowQuality`.
	void applyTo(FrameUniforms& frame) const noexcept;

private:
	RenderTarget target_;
	std::uint16_t tileSize_ = 0;
	std::uint32_t cascadeCount_ = 0;
	std::uint32_t columns_ = 0;
	std::uint32_t rows_ = 0;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESHADOWCASCADES_HPP

