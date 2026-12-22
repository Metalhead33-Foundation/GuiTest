#ifndef LTELENSFLARE_HPP
#define LTELENSFLARE_HPP
/**
 * @file LteLensFlare.hpp
 * @brief The image-space lens-flare look pass: ghosts, a halo and a horizontal streak drawn over
 *        the `ScreenFlare` list @ref Lotte::Gfx::resolveScreenFlares returns.
 *
 * @section lte_lens_flare_what What this is, and what it is not
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §5.7 splits lens flares in two: the *visibility* question
 * ("is this light visible, where, how big, how occluded") belongs to `GFX/LteFlares.hpp`, and the
 * *look* is this file. Nothing here projects, fades or occludes a light: the pass consumes the
 * already resolved @ref Lotte::Gfx::ScreenFlare list - `ndc` (canonical, y up), `sizePixels`,
 * `visibility` and `colour` - and turns it into an additive HDR layer composited over the scene
 * before bloom.
 *
 * @section lte_lens_flare_layer The layer
 *
 * Everything is measured in *height units* around the screen centre: with `aspect = width/height`
 * and `p = (uv - 0.5) * (aspect, 1)`, the screen spans `y` in `[-0.5, 0.5]`. The screen flare's
 * `sizePixels` is a diameter in pixels, so its radius is `0.5 * sizePixels / height` height units.
 * Per visible flare, with `lightPoint = (ndc * 0.5) * (aspect, 1)`:
 *
 * | Term | Formula | Reference |
 * |---|---|---|
 * | window | `1 - s^2 (3 - 2s)`, `s = min(|x - c| / r, 1)` | Acerola's `WindowCubic` (`AcerolaLensFlare.shader`) |
 * | ghosts | `ghostCount` discs at `lightPoint * (1 - (i + 1) * ghostSpacing)`, radius `radius * ghostSizeScale * (1 + 0.35 i)`, weight `1 / (i + 1)` | the reference samples the bright pass along the ghost vector; with an explicit light list the same axis is walked analytically |
 * | halo | a ring of radius `haloRadius` and half-width `haloThickness` around the screen centre, weight `haloWeight` | the reference's radial halo sample |
 * | streak | a horizontal band through the light, half-length `streakLength`, half-width `streakWidth`, weight `streakWeight`, multiplied by the angular noise mask | the reference's noise mask selects the streak; `flareStreakNoise` transcribes it |
 * | chromatic ghosts | each ghost's red/green/blue centers scale by `1 -/+ ghostChromaticAberration` around the green center | per-channel ghost split; `0` is the legacy coincident ghost |
 *
 * The sum is multiplied by `intensity` and added to the scene colour: `scene + layer`. Flares with
 * `visible == false` or `visibility <= 0` are skipped, the remainder are capped at
 * `LensFlareLookSettings::MaximumFlares` and the ghost loop at `MaximumGhosts`, so both the shader
 * (`Shaders/lens_flare.comp.hlsl`) and the CPU reference (`lensFlareLayer`) are bounded by constant
 * loop limits.
 *
 * @section lte_lens_flare_cpu The CPU half
 *
 * @ref Lotte::Gfx::flareWindow, @ref Lotte::Gfx::lensFlareLayer and @ref Lotte::Gfx::lensFlarePixel
 * are the device-free twin of the shader, term by term; `[occlusion][flare][lensflare]` pins the
 * window shape, the zero cases (no flares, invisible flare, zero intensity), linearity in
 * `intensity` / `visibility` / colour, the ghost mirror axis, the halo radius and the streak band.
 *
 * @section lte_lens_flare_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the light list and its visibility | `ScreenFlare`, `resolveScreenFlares` (`GFX/LteFlares.hpp`) | a second occlusion test |
 * | the pipeline, sampler, uniform and storage buffer | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second resource cache |
 * | the additive HDR target | `RenderTarget` (`GFX/LteRenderTarget.hpp`) | another RGBA16F wrapper |
 * | the NDC-up UV convention and the y flip | `ClipSpaceConventions` (`GFX/LteClipSpaceConventions.hpp`) | a second flip flag |
 * | the chain position | `HdrChain` (`GFX/LtePostChain.hpp`), node `lensflare` between the exposure measurement and bloom | a private scheduler |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteFlares.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief The lens-flare look: intensities, ghost axis and the halo/streak shape. */
struct LensFlareLookSettings {
	/// @brief Multiplier on the whole flare layer; `0` disables the pass.
	float intensity = 1.0f;
	/// @brief Ghost images along the light-to-centre axis, clamped to @ref MaximumGhosts.
	std::uint32_t ghostCount = 4;
	/// @brief Distance between neighbouring ghosts as a fraction of the light-to-centre vector.
	float ghostSpacing = 0.35f;
	/// @brief Ghost radius relative to the screen flare's own radius.
	float ghostSizeScale = 0.5f;
	/// @brief Halo ring radius around the screen centre, in screen-height fractions.
	float haloRadius = 0.45f;
	/// @brief Half-width of the halo ring's cubic window, in screen-height fractions.
	float haloThickness = 0.12f;
	/// @brief Multiplier on the halo ring.
	float haloWeight = 0.35f;
	/// @brief Half-length of the horizontal streak, in screen-height fractions.
	float streakLength = 0.35f;
	/// @brief Half-width of the horizontal streak, in screen-height fractions.
	float streakWidth = 0.02f;
	/// @brief Multiplier on the horizontal streak.
	float streakWeight = 0.4f;
	/// @brief Strength of the angular noise mask on the streak; `0` keeps the legacy flat band.
	float streakNoiseStrength = 0.0f;
	/// @brief Angular/radial frequency of the streak noise mask.
	float streakNoiseFrequency = 12.0f;
	/// @brief Seed of the deterministic angular noise mask (masked to 24 bits for GPU packing).
	std::uint32_t streakNoiseSeed = 1337u;
	/// @brief Per-ghost radial chromatic aberration fraction (`0` keeps the legacy ghost).
	float ghostChromaticAberration = 0.0f;

	/// @brief The most screen flares the pass draws; the rest are dropped.
	static constexpr std::uint32_t MaximumFlares = 64;
	/// @brief The most ghosts drawn per flare.
	static constexpr std::uint32_t MaximumGhosts = 8;
};

/**
 * @brief The cubic window the reference shader uses (`WindowCubic`).
 * @param x Sample coordinate.
 * @param centre Window centre.
 * @param radius Half-width; `<= 0` yields zero.
 * @return `1 - s^2 (3 - 2s)` with `s = min(|x - centre| / radius, 1)`.
 */
[[nodiscard]] MH_LOTTE_API float flareWindow(float x, float centre, float radius) noexcept;

/**
 * @brief Angular noise mask applied to the streak, mirroring the compute shader.
 * @param offset Screen-space offset from the flare's light point in height units.
 * @param settings Look settings; `streakNoiseStrength == 0` returns exactly `1`.
 * @return A mask in `[0.35, 1]` interpolated by `streakNoiseStrength`; the noise is the shared
 *         `Euph::Util::latticeGradient2D` evaluated in polar (angle, radius) coordinates.
 */
[[nodiscard]] MH_LOTTE_API float flareStreakNoise(const glm::fvec2& offset,
		const LensFlareLookSettings& settings) noexcept;

/**
 * @brief The additive flare layer at one screen position, mirrors `lens_flare.comp.hlsl`.
 * @param flares Resolved screen flares; invisible entries are skipped, the rest capped.
 * @param uv NDC-up screen coordinate: `(0, 0)` is the bottom-left of the picture.
 * @param width Target width in pixels; @param height Target height in pixels.
 * @param settings Look settings; loop counts are clamped to the `Maximum*` constants.
 * @return The layer colour before it is added to the scene.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 lensFlareLayer(std::span<const ScreenFlare> flares,
		const glm::fvec2& uv, std::uint32_t width, std::uint32_t height,
		const LensFlareLookSettings& settings = {});

/**
 * @brief One composited pixel: @p scene plus @ref lensFlareLayer.
 * @param scene Linear scene colour at @p uv.
 * @param flares Resolved screen flares.
 * @param uv NDC-up screen coordinate.
 * @param width Target width in pixels; @param height Target height in pixels.
 * @param settings Look settings.
 * @return `scene + lensFlareLayer(flares, uv, width, height, settings)`.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 lensFlarePixel(const glm::fvec3& scene,
		std::span<const ScreenFlare> flares, const glm::fvec2& uv, std::uint32_t width,
		std::uint32_t height, const LensFlareLookSettings& settings = {});

/** @brief Records the additive image-space lens-flare layer into an `RGBA16F` target. */
class MH_LOTTE_API LensFlarePass {
public:
	LensFlarePass();
	~LensFlarePass();
	LensFlarePass(const LensFlarePass&) = delete;
	LensFlarePass& operator=(const LensFlarePass&) = delete;
	LensFlarePass(LensFlarePass&&) noexcept;
	LensFlarePass& operator=(LensFlarePass&&) noexcept;

	[[nodiscard]] static LensFlarePass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const LensFlareLookSettings& settings = {},
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && result_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	[[nodiscard]] const LensFlareLookSettings& settings() const noexcept { return settings_; }
	/// @brief The number of flares packed by the last @ref setFlares call.
	[[nodiscard]] std::uint32_t flareCount() const noexcept { return flareCount_; }

	/**
	 * @brief Replaces the screen-flare list the pass draws.
	 *
	 * Invisible entries (`!visible` or `visibility <= 0`) are skipped and the remainder capped at
	 * `LensFlareLookSettings::MaximumFlares`; the colour is premultiplied by the visibility, the
	 * same packing the CPU reference applies.
	 */
	void setFlares(std::span<const ScreenFlare> flares);

	/** @brief Records the fullscreen flare composite over @p sceneColor into @ref resultTarget. */
	void record(Kld::HandleId sceneColor);

private:
	struct Uniforms {
		glm::fvec4 layer { 1.0f, 4.0f, 0.35f, 0.5f };
		glm::fvec4 ring { 0.45f, 0.12f, 0.35f, 0.0f };
		glm::fvec4 ray { 0.35f, 0.02f, 0.4f, 0.0f };
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
		/// @brief `x` streak noise frequency, `y` strength, `z` ghost CA, `w` seed (24-bit float).
		glm::fvec4 noise { 12.0f, 0.0f, 0.0f, 1337.0f };
	};
	static_assert(sizeof(Uniforms) == 80,
			"the lens-flare block must stay one 80-byte uniform block");

	struct FlareRecord {
		glm::fvec4 positionSize { 0.0f };
		glm::fvec4 colourVisibility { 0.0f };
	};
	static_assert(sizeof(FlareRecord) == 32, "one flare record must stay two 16-byte vectors");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget result_;
	Buffer uniforms_;
	Buffer flares_;
	std::shared_ptr<Uniforms> uniformData_;
	std::vector<FlareRecord> flareData_;
	std::uint32_t flareCount_ = 0;
	LensFlareLookSettings settings_ {};
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTELENSFLARE_HPP
