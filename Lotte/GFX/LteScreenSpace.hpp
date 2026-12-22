#ifndef LTESCREENSPACE_HPP
#define LTESCREENSPACE_HPP
/**
 * @file LteScreenSpace.hpp
 * @brief The screen-space seams of `RENDERING_ROADMAP.md` §5.4 and §5.7: the depth/normal source,
 *        SSAO, depth of field, motion vectors, the TAA jitter sequence and film grain.
 *
 * Every effect in this file is a function of the depth buffer (and sometimes of normals), which is
 * what makes them seams rather than passes: the *source* is an interface, and the arithmetic is a
 * CPU reference the shader transcribes. That is the house pattern (`GradeSettings::shade`,
 * `DirectionalShadowMap::visibility`) and it is the only way to prove a screen-space effect in a
 * suite with no device.
 *
 * @section lte_screen_space_seams What each seam is for
 *
 * | Family | Seam | Reference |
 * |---|---|---|
 * | SSAO (§5.4) | `DepthNormalSource`, `computeOcclusion` | the Crytek-style depth-difference estimate: sample a spiral, compare depths, average |
 * | SSR (§5.4) | `DepthNormalSource` + the Hi-Z pyramid in `GFX/LteOcclusion.hpp` | *named, not placed*: the march's thickness convention has to be decided with the depth-pass owner, and a trace without it would be the stub §1 refuses |
 * | depth of field (§5.7) | `DofSettings`, `circleOfConfusion` | the thin-lens circle of confusion, clamped to the shader's maximum |
 * | motion blur and TAA (§5.7) | `velocityOf` | reprojection of a world point through two view-projections |
 * | TAA (§5.7) | `haltonJitter` | a Halton(2,3) sub-pixel sequence, the standard resolve input |
 * | film grain (§5.7) | `filmGrain` | a deterministic per-pixel hash, scaled by strength |
 *
 * @section lte_screen_space_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the depth/normal pair SSAO and SSR read | `DepthNormalSource`, over the image contract `GFX/LteOcclusion` documents | a second depth-buffer description |
 * | the projection maths motion vectors need | `glm` | a hand-rolled matrix type |
 * | the noise for grain | `Material::interleavedGradientNoise` (`Material/LteTransparency.hpp`) | a second hash |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteTransparency.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Lotte {
namespace Gfx {

/**
 * @brief The depth and normal image every screen-space effect reads.
 *
 * Depth is window-space, `[0, 1]`, row 0 at the top - the same convention `HierarchicalDepthBuffer`
 * documents and `RenderTarget` produces. The interface exists so an effect can be tested against a
 * synthetic plane instead of a GPU readback, which is what `[screenspace]` does.
 */
class DepthNormalSource {
public:
	/// @brief Virtual destructor for the polymorphic seam.
	virtual ~DepthNormalSource() = default;
	/// @brief Image width in pixels.
	[[nodiscard]] virtual std::uint32_t width() const noexcept = 0;
	/// @brief Image height in pixels.
	[[nodiscard]] virtual std::uint32_t height() const noexcept = 0;
	/// @brief Window-space depth at a pixel; coordinates outside are clamped.
	[[nodiscard]] virtual float depthAt(std::uint32_t x, std::uint32_t y) const noexcept = 0;
	/// @brief The normal at a pixel; coordinates outside are clamped.
	[[nodiscard]] virtual glm::vec3 normalAt(std::uint32_t x, std::uint32_t y) const noexcept = 0;
};

/** @brief A constant-depth, constant-normal image: the degenerate case every effect must pass. */
class PlaneDepthSource final : public DepthNormalSource {
public:
	/** @brief Builds a plane of @p depth with @p normal. */
	PlaneDepthSource(std::uint32_t width, std::uint32_t height, float depth,
					 const glm::vec3& normal = glm::vec3(0.0f, 0.0f, 1.0f)) noexcept
		: width_(width), height_(height), depth_(depth), normal_(normal)
	{
	}
	/// @brief Image width.
	[[nodiscard]] std::uint32_t width() const noexcept override { return width_; }
	/// @brief Image height.
	[[nodiscard]] std::uint32_t height() const noexcept override { return height_; }
	/// @brief The constant depth.
	[[nodiscard]] float depthAt(std::uint32_t x, std::uint32_t y) const noexcept override
	{
		(void)x;
		(void)y;
		return depth_;
	}
	/// @brief The constant normal.
	[[nodiscard]] glm::vec3 normalAt(std::uint32_t x, std::uint32_t y) const noexcept override
	{
		(void)x;
		(void)y;
		return normal_;
	}

private:
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	float depth_ = 1.0f;
	glm::vec3 normal_ { 0.0f, 0.0f, 1.0f };
};

/**
 * @brief Ambient-occlusion estimator variants in the SSAO family.
 *
 * `DepthDifference` is the Crytek-style golden-angle spiral (`computeOcclusion`) and the estimate
 * `ssao.comp.hlsl` runs by default. The other three are the horizon estimator's variants
 * (`computeSsaoVariant`): they share the direction/ring structure and differ in the weight a
 * sample gets - HBAO's screen-plane orientation, SAO's `(1 - t)^2` radius falloff, GTAO's cosine
 * weight. The GPU shader mirrors that structure in world space (see `ssao.comp.hlsl`).
 */
enum class SsaoVariant : std::uint8_t {
	DepthDifference, ///< Existing golden-angle depth-difference estimate.
	Hbao,            ///< Horizon-based ambient occlusion: eight directional horizon samples.
	Sao,             ///< Scalable ambient obscurance: multi-radius normal-weighted taps.
	Gtao             ///< Ground-truth ambient occlusion: horizon integration with cosine weights.
};

/** @brief SSAO's shape. */
struct SsaoSettings {
	/// @brief Sampling radius in pixels; the spiral's outermost ring.
	float radius = 8.0f;
	/**
	 * @brief Bias against same-surface neighbours.
	 *
	 * The CPU reference treats this as a depth difference; the GPU pass treats it as a
	 * world-space minimum separation, because a normalized-depth bias is unusable with the
	 * scene's large near/far ratio.
	 */
	float bias = 0.002f;
	/// @brief Strength of the estimate; `1` is the raw average.
	float intensity = 1.0f;
	/// @brief World-space radius of the occlusion falloff, in scene units.
	float worldRadius = 1.5f;
	/// @brief Number of taps in the spiral; more is smoother and slower.
	std::uint32_t sampleCount = 8;
	/**
	 * @brief Which estimator the pass runs.
	 *
	 * `DepthDifference` is the default and the only one `ssao.comp.hlsl` ran before the variants
	 * landed; the other three select the horizon estimate (`computeSsaoVariant` is the CPU
	 * reference). `sampleCount` and `radius` keep their meaning for the spirals; a variant uses
	 * its own direction/ring counts (`SsaoVariant`: 8x2, 6x3, 6x4) and the same `pixelRadius`
	 * projected from `worldRadius`.
	 */
	SsaoVariant variant = SsaoVariant::DepthDifference;
};

/**
 * @brief One pixel's ambient occlusion, from a spiral of depth comparisons.
 * @param source The depth image.
 * @param x Column of the pixel to shade.
 * @param y Row of the pixel to shade.
 * @param settings Radius, bias, strength and tap count.
 * @return `1` fully unoccluded, `0` fully occluded.
 *
 * A neighbour that is *nearer* than the centre by more than the bias occludes it, and the taps are
 * placed on a golden-angle spiral so a small `sampleCount` covers the disc evenly. This is the
 * Crytek-style estimate (no view-space reconstruction, no horizon test): the cheap rung §5.4 names
 * as the depth-only variant, and the HBAO/SAO/GTAO family replaces this function rather than a
 * caller.
 */
[[nodiscard]] inline float computeOcclusion(const DepthNormalSource& source, std::uint32_t x,
											std::uint32_t y, const SsaoSettings& settings) noexcept
{
	const std::uint32_t width = source.width();
	const std::uint32_t height = source.height();
	if (width == 0 || height == 0 || x >= width || y >= height) {
		return 1.0f;
	}
	const std::uint32_t taps = std::max<std::uint32_t>(settings.sampleCount, 1u);
	const float centre = source.depthAt(x, y);
	const float radius = std::max(settings.radius, 0.0f);
	const float bias = std::max(settings.bias, 0.0f);
	float occlusion = 0.0f;
	for (std::uint32_t tap = 0; tap < taps; ++tap) {
		const float angle = float(tap) * 2.39996323f; // the golden angle, in radians
		const float distance = radius * std::sqrt((float(tap) + 0.5f) / float(taps));
		const int offsetX = static_cast<int>(std::lround(std::cos(angle) * distance));
		const int offsetY = static_cast<int>(std::lround(std::sin(angle) * distance));
		const int sampleX = std::clamp(static_cast<int>(x) + offsetX, 0, static_cast<int>(width) - 1);
		const int sampleY = std::clamp(static_cast<int>(y) + offsetY, 0,
									   static_cast<int>(height) - 1);
		const float neighbour = source.depthAt(std::uint32_t(sampleX), std::uint32_t(sampleY));
		// A nearer neighbour is in front of this surface, so it hides part of the hemisphere. The
		// difference is scaled by the radius so a bigger disc weighs a bigger occlusion.
		const float difference = (centre - neighbour) - bias;
		if (difference > 0.0f) {
			occlusion += std::min(difference * radius, 1.0f);
		}
	}
	const float estimate = occlusion / float(taps);
	return Elv::Util::clamp01(1.0f - estimate * std::max(settings.intensity, 0.0f));
}

namespace SsaoDetail {

[[nodiscard]] inline float horizonEstimate(const DepthNormalSource& source, std::uint32_t x,
					   std::uint32_t y, const SsaoSettings& settings,
					   SsaoVariant variant) noexcept
{
	const std::uint32_t width = source.width();
	const std::uint32_t height = source.height();
	if (width == 0 || height == 0 || x >= width || y >= height) return 1.0f;
	const float centre = source.depthAt(x, y);
	const float radius = std::max(settings.radius, 0.0f);
	const float bias = std::max(settings.bias, 0.0f);
	if (!(radius > 0.0f)) return 1.0f;
	const glm::vec3 normal = glm::normalize(source.normalAt(x, y));
	const std::uint32_t directions = variant == SsaoVariant::Hbao ? 8u : 6u;
	const std::uint32_t radiiPerDirection =
		variant == SsaoVariant::Gtao ? 4u : (variant == SsaoVariant::Sao ? 3u : 2u);
	float occlusion = 0.0f;
	float weightSum = 0.0f;
	for (std::uint32_t direction = 0; direction < directions; ++direction) {
		const float angle = float(direction) * 2.0f * 3.141592653589793f
			/ float(directions);
		const glm::fvec2 axis(std::cos(angle), std::sin(angle));
		for (std::uint32_t ring = 1; ring <= radiiPerDirection; ++ring) {
			const float t = float(ring) / float(radiiPerDirection);
			const float distance = radius * t;
			const int sx = std::clamp(static_cast<int>(x) + static_cast<int>(std::lround(axis.x * distance)),
						  0, static_cast<int>(width) - 1);
			const int sy = std::clamp(static_cast<int>(y) + static_cast<int>(std::lround(axis.y * distance)),
						  0, static_cast<int>(height) - 1);
			const float neighbour = source.depthAt(std::uint32_t(sx), std::uint32_t(sy));
			const float delta = (centre - neighbour) - bias;
			if (!(delta > 0.0f)) continue;
			float weight = 1.0f;
			if (variant == SsaoVariant::Hbao) {
				weight = std::max(0.0f,
					glm::dot(glm::fvec2(normal.x, normal.y), axis) + 0.5f);
			} else if (variant == SsaoVariant::Sao) {
				weight = (1.0f - t) * (1.0f - t);
			} else if (variant == SsaoVariant::Gtao) {
				weight = std::max(0.0f, 1.0f - t) * (0.5f + 0.5f * std::abs(axis.x));
			}
			occlusion += std::min(delta * radius, 1.0f) * weight;
			weightSum += weight;
		}
	}
	if (!(weightSum > 0.0f)) return 1.0f;
	const float estimate = occlusion / std::max(weightSum, 1.0f);
	return Elv::Util::clamp01(1.0f - estimate * std::max(settings.intensity, 0.0f));
}

} // namespace SsaoDetail

/** @brief Dispatches one pixel through the requested SSAO-family estimator. */
[[nodiscard]] inline float computeSsaoVariant(const DepthNormalSource& source, std::uint32_t x,
					      std::uint32_t y, const SsaoSettings& settings,
					      SsaoVariant variant) noexcept
{
	if (variant == SsaoVariant::DepthDifference)
		return computeOcclusion(source, x, y, settings);
	return SsaoDetail::horizonEstimate(source, x, y, settings, variant);
}

/** @brief HBAO: eight-direction horizon estimate over the depth/normal pair. */
[[nodiscard]] inline float computeHbaoOcclusion(const DepthNormalSource& source, std::uint32_t x,
						std::uint32_t y,
						const SsaoSettings& settings = {}) noexcept
{
	return SsaoDetail::horizonEstimate(source, x, y, settings, SsaoVariant::Hbao);
}

/** @brief SAO: multi-radius normal-weighted obscurance estimate. */
[[nodiscard]] inline float computeSaoOcclusion(const DepthNormalSource& source, std::uint32_t x,
					       std::uint32_t y,
					       const SsaoSettings& settings = {}) noexcept
{
	return SsaoDetail::horizonEstimate(source, x, y, settings, SsaoVariant::Sao);
}

/** @brief GTAO: horizon-integrated ambient occlusion estimate. */
[[nodiscard]] inline float computeGtaoOcclusion(const DepthNormalSource& source, std::uint32_t x,
						std::uint32_t y,
						const SsaoSettings& settings = {}) noexcept
{
	return SsaoDetail::horizonEstimate(source, x, y, settings, SsaoVariant::Gtao);
}

/** @brief Depth of field's shape, in the thin-lens model. */
struct DofSettings {
	/// @brief Distance in world units that is in focus.
	float focusDistance = 10.0f;
	/// @brief Lens aperture; larger is blurrier.
	float aperture = 0.02f;
	/// @brief Focal length in world units.
	float focalLength = 0.05f;
	/// @brief Largest circle of confusion, in pixels; the shader's kernel bound.
	float maxCircleOfConfusion = 8.0f;
	/// @brief Bound on disc samples per pixel in the bounded DOF pass.
	std::uint32_t maxSamples = 16;
};

/**
 * @brief The circle of confusion for a fragment.
 * @param depth View-space depth in world units.
 * @param settings Focus distance, aperture, focal length and the clamp.
 * @return The blur radius in pixels; `0` at the focus plane, never above the clamp.
 *
 * The thin-lens `|d - focus| / d * focal^2 / (aperture * (focus - focal))`, clamped. A zero or
 * negative depth returns zero rather than an infinity - that is a background pixel, not a lens
 * problem.
 */
[[nodiscard]] inline float circleOfConfusion(float depth, const DofSettings& settings) noexcept
{
	if (!(depth > 0.0f) || !(settings.focusDistance > 0.0f)) {
		return 0.0f;
	}
	const float focal = std::max(settings.focalLength, 1e-4f);
	const float aperture = std::max(settings.aperture, 1e-6f);
	const float denominator = aperture * std::max(settings.focusDistance - focal, 1e-4f);
	const float coc =
		std::abs(depth - settings.focusDistance) / depth * focal * focal / denominator;
	return std::min(coc, std::max(settings.maxCircleOfConfusion, 0.0f));
}

/**
 * @brief The aperture shapes the near/far bokeh gather can use.
 *
 * Circle is a golden-angle disc; the polygonal shapes sample crossed line sets (0/90, 45/135,
 * and three or four lines for the hexagon, octagon and star), matching the crossed-line kernel
 * family of AcerolaFX's bokeh blur (MIT, <https://github.com/GarrettGunnell/AcerolaFX>).
 */
enum class BokehShape : std::uint8_t {
	Circle,   ///< Golden-angle disc.
	Square,   ///< Crossed lines at 0 and 90 degrees.
	Diamond,  ///< Crossed lines at 45 and 135 degrees.
	Hexagon,  ///< Three crossed lines with the polygon radial profile.
	Octagon,  ///< Four crossed lines with the polygon radial profile.
	Star      ///< Four crossed lines with alternating long and short radii.
};

/**
 * @brief Split near/far bokeh depth-of-field settings.
 *
 * The richer sibling of @ref DofSettings. One signed depth is split into disjoint near and far
 * circle-of-confusion ramps around an in-focus band, with an aperture shape and Karis weighting.
 * @ref DofSettings and @ref circleOfConfusion stay untouched for the bounded pass.
 */
struct BokehSettings {
	/// @brief Distance in world units at the centre of the in-focus band.
	float focusDistance = 10.0f;
	/// @brief Half-width of the in-focus band in world units; `0` is a hard step.
	float focusRange = 5.0f;
	/// @brief Lens aperture; larger is blurrier.
	float aperture = 0.02f;
	/// @brief Focal length in world units.
	float focalLength = 0.05f;
	/// @brief Largest circle of confusion, in pixels.
	float maxCircleOfConfusion = 8.0f;
	/// @brief Per-pixel gather bound, clamped to `1..64`.
	std::uint32_t maxSamples = 32;
	/// @brief Aperture shape of the gather kernel.
	BokehShape shape = BokehShape::Circle;
	/// @brief Kernel rotation in degrees.
	float rotationDegrees = 0.0f;
	/// @brief Karis weight exponent on sample luminance.
	float karisExponent = 1.0f;
	/// @brief Karis weight bias, so a black sample still has a small weight.
	float karisBias = 0.0f;
	/// @brief Max-filter radius on the CoC before the gather.
	std::uint32_t cocFillRadius = 4;
	/// @brief Box-blur radius on the CoC after the max filter.
	std::uint32_t cocBlurRadius = 2;
	/// @brief Enables the near-field composite.
	bool nearField = true;
	/// @brief Enables the far-field composite.
	bool farField = true;
};

/** @brief The near and far circle-of-confusion weights for one fragment. */
struct BokehCoc {
	float near = 0.0f; ///< Near ramp: 1 at `focus - range`, 0 at `focus`.
	float far = 0.0f;  ///< Far ramp: 0 at `focus`, 1 at `focus + range`.
};

/**
 * @brief Splits one view-space depth into disjoint near and far CoC ramps.
 * @param depth View-space depth in world units.
 * @param settings Focus distance, focus range and the lens parameters.
 * @param skyAtInfinity When true, a non-positive or non-finite depth maps to far = 1.
 * @return Both weights in `[0, 1]`; exactly zero at the focus plane, disjoint away from it, and a
 *         hard step when `focusRange` is zero.
 */
[[nodiscard]] inline BokehCoc bokehCocSplit(float depth, const BokehSettings& settings,
		bool skyAtInfinity = false) noexcept
{
	BokehCoc coc;
	if (!std::isfinite(depth) || !(depth > 0.0f)) {
		if (skyAtInfinity) {
			coc.far = 1.0f;
		}
		return coc;
	}
	const float focus = std::max(settings.focusDistance, 0.0f);
	const float range = std::max(settings.focusRange, 0.0f);
	if (range <= 1e-6f) {
		coc.near = depth < focus ? 1.0f : 0.0f;
		coc.far = depth > focus ? 1.0f : 0.0f;
		return coc;
	}
	coc.near = std::clamp((focus - depth) / range, 0.0f, 1.0f);
	coc.far = std::clamp((depth - focus) / range, 0.0f, 1.0f);
	return coc;
}

/** @brief Converts the bounded lens settings to a @ref BokehSettings with the same lens. */
[[nodiscard]] inline BokehSettings bokehSettingsFromDof(const DofSettings& dof) noexcept
{
	BokehSettings bokeh;
	bokeh.focusDistance = dof.focusDistance;
	bokeh.aperture = dof.aperture;
	bokeh.focalLength = dof.focalLength;
	bokeh.maxCircleOfConfusion = dof.maxCircleOfConfusion;
	bokeh.maxSamples = dof.maxSamples;
	return bokeh;
}


/** @brief Temporal anti-aliasing parameters and the CPU reference's blend rule. */
struct TaaSettings {
	/// @brief Enables the temporal history stage in `HdrChain`.
	bool enabled = false;
	/// @brief Weight of the clamped history colour, in `[0, 0.98]`; `0` is current-only.
	float historyWeight = 0.9f;
	/// @brief Length of the Halton jitter sequence used by callers.
	std::uint32_t sequenceLength = 8;
};

/**
 * @brief Clamps history colour to the current frame's neighbourhood bounds.
 * @param history Previous resolved colour.
 * @param minimum Neighbourhood minimum colour (from the current frame).
 * @param maximum Neighbourhood maximum colour (from the current frame).
 * @return The history colour boxed into the (ordered) bounds.
 */
[[nodiscard]] inline glm::fvec3 clampTemporalHistory(const glm::fvec3& history,
		const glm::fvec3& minimum, const glm::fvec3& maximum) noexcept
{
	const glm::fvec3 lower = glm::min(minimum, maximum);
	const glm::fvec3 upper = glm::max(minimum, maximum);
	return glm::min(glm::max(history, lower), upper);
}

/**
 * @brief The CPU twin of `taa.comp`: clamp history, then blend it with the current colour.
 * @param current Current frame colour.
 * @param history Previous resolved colour.
 * @param minimum Current 3x3 neighbourhood minimum.
 * @param maximum Current 3x3 neighbourhood maximum.
 * @param settings Blend weight and sequence settings.
 * @return `mix(current, clampedHistory, historyWeight)`; `current` when weight is zero.
 */
[[nodiscard]] inline glm::fvec3 resolveTemporal(const glm::fvec3& current,
		const glm::fvec3& history, const glm::fvec3& minimum, const glm::fvec3& maximum,
		const TaaSettings& settings) noexcept
{
	const float weight = std::clamp(settings.historyWeight, 0.0f, 0.98f);
	if (weight <= 0.0f) {
		return current;
	}
	const glm::fvec3 clamped = clampTemporalHistory(history, minimum, maximum);
	return glm::mix(current, clamped, weight);
}

/**
 * @brief A world point's motion in normalized screen space.
 * @param previousViewProjection Last frame's `projection * view`.
 * @param currentViewProjection This frame's.
 * @param world World-space point.
 * @return The `(u, v)` delta in `[0, 1]` screen units; zero when the point is behind either camera.
 *
 * The reprojection motion blur and TAA both consume, in the units a texture coordinate uses rather
 * than NDC - a `-1..1` vector would silently halve a blur or a history fetch.
 */
[[nodiscard]] inline glm::fvec2 velocityOf(const glm::mat4& previousViewProjection,
										   const glm::mat4& currentViewProjection,
										   const glm::vec3& world) noexcept
{
	const glm::vec4 previousClip = previousViewProjection * glm::vec4(world, 1.0f);
	const glm::vec4 currentClip = currentViewProjection * glm::vec4(world, 1.0f);
	if (previousClip.w <= 1e-6f || currentClip.w <= 1e-6f) {
		return glm::fvec2(0.0f);
	}
	const glm::fvec2 previous = glm::fvec2(previousClip) / previousClip.w;
	const glm::fvec2 current = glm::fvec2(currentClip) / currentClip.w;
	return (current - previous) * 0.5f;
}

/**
 * @brief The velocity one depth pixel reconstructs, in the uv units @ref MotionBlurPass consumes.
 *
 * The GPU twin is `Shaders/velocity.comp.hlsl`: unproject @p uv with @p inverseViewProjection,
 * reproject the world point with @p previousViewProjection and subtract. A far-plane depth
 * (`>= 1`, the cleared depth) or a point clip behind the previous eye returns exactly zero, so a
 * sky pixel and a first frame never blur.
 * @param depth Depth at @p uv in the canonical `[0, 1]` range.
 * @param inverseViewProjection Inverse of the current **canonical** view-projection.
 * @param previousViewProjection Previous frame's unjittered canonical view-projection.
 * @param uv NDC-up screen coordinate (y up, `(0, 0)` bottom-left) - the space @ref velocityOf uses.
 * @return `uv - previousUv`, in the units a texture coordinate uses rather than NDC.
 */
[[nodiscard]] inline glm::fvec2 screenVelocity(float depth, const glm::mat4& inverseViewProjection,
		const glm::mat4& previousViewProjection, const glm::fvec2& uv) noexcept
{
	if (depth >= 1.0f) {
		return glm::fvec2(0.0f);
	}
	const glm::fvec4 clip = inverseViewProjection
		* glm::fvec4(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f, depth, 1.0f);
	const glm::fvec3 world = glm::vec3(clip) / std::max(clip.w, 1e-6f);
	const glm::fvec4 previousClip = previousViewProjection * glm::fvec4(world, 1.0f);
	if (previousClip.w <= 1e-6f) {
		return glm::fvec2(0.0f);
	}
	const glm::fvec2 previousUv = glm::fvec2(previousClip) / previousClip.w * 0.5f + 0.5f;
	return uv - previousUv;
}

/**
 * @brief One sub-pixel jitter offset for temporal anti-aliasing.
 * @param frame Frame index; reduced modulo the sequence length.
 * @param sequenceLength Frames in the sequence; `0` or `1` gives a zero offset.
 * @return An offset in `[-0.5, 0.5]` screen pixels, from the Halton(2,3) sequence.
 *
 * Halton because its low-discrepancy property is what makes a short history converge; the offset is
 * in *pixels* so a caller can add it to a pixel coordinate. A zero-length sequence is a still frame,
 * which is why it returns exactly zero rather than dividing by zero.
 */
[[nodiscard]] inline glm::fvec2 haltonJitter(std::uint32_t frame,
											 std::uint32_t sequenceLength) noexcept
{
	if (sequenceLength <= 1) {
		return glm::fvec2(0.0f);
	}
	const auto radicalInverse = [](std::uint32_t index, std::uint32_t base) {
		float result = 0.0f;
		float fraction = 1.0f / float(base);
		while (index > 0) {
			result += float(index % base) * fraction;
			index /= base;
			fraction /= float(base);
		}
		return result;
	};
	// Halton's index starts at 1, so frame 0 is the first sample rather than the origin.
	const std::uint32_t index = (frame % sequenceLength) + 1u;
	const glm::fvec2 sample(radicalInverse(index, 2u), radicalInverse(index, 3u));
	return sample - glm::fvec2(0.5f);
}

/**
 * @brief A deterministic per-pixel grain offset.
 * @param uv Pixel coordinate or a `[0, 1]` texture coordinate - only the pattern's adjacency matters.
 * @param frame Frame index, so the grain animates.
 * @param strength Amplitude; `0` is off.
 * @return An offset in `[-strength, strength]`.
 *
 * Applied *after* the tonemap and scaled by luminance by the caller: grain in the shadows and not in
 * the highlights is what hides 8-bit banding without looking like noise on a white wall (§5.7).
 */
[[nodiscard]] inline float filmGrain(const glm::fvec2& uv, std::uint32_t frame,
									 float strength) noexcept
{
	if (strength <= 0.0f) {
		return 0.0f;
	}
	return (Material::interleavedGradientNoise(uv, frame) - 0.5f) * 2.0f * strength;
}

} // namespace Gfx
} // namespace Lotte

#endif // LTESCREENSPACE_HPP

