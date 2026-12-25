#ifndef LTECOLORGRADING_HPP
#define LTECOLORGRADING_HPP
/**
 * @file LteColorGrading.hpp
 * @brief Tonemapping and the colour-lookup fetch: the composite pass that closes the HDR chain.
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §5.7 puts exposure, the tonemap curve and the CLUT in one
 * pass, in that order, because a grading table is built for display-referred values. §5.10 adds
 * the LUT itself (`Euph::Media::Image::Clut` -> a 3D texture). This class is that pass: a
 * fullscreen triangle, two texture bindings (the scene target and the optional LUT), one
 * sampler, one small uniform block.
 *
 * @section lte_grading_cpu_reference The CPU half
 *
 * `GradeSettings::shade()` implements the same arithmetic the fragment shader does - exposure,
 * the same three curves, the same `saturate`, the same LUT coordinate - so the look can be
 * asserted without a GPU. That is the house pattern (`LteLightClusters`, `EuphClut`), and it is
 * the only way to test a post effect in a suite that has no device.
 *
 * The LUT fetch in the shader insets by half a texel (`(n-1)/n * c + 0.5/n`), which is the
 * coordinate that lands on texel centres; `Clut::sample` maps `c` to `c * (n - 1)` in index
 * space, and those are the same interpolation, so the reference uses `Clut::sample` directly.
 *
 * @section lte_grading_scene_input What the scene binding is
 *
 * It is whatever handle the frame graph hands over: a sampled texture, or a **render target's
 * colour image**. The backends bind an image where a texture is expected (Kaldi's `bindTexture`
 * falls through to the image table when the texture table misses), which is what makes
 * render-to-texture -> post-process work without a copy.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Euphemy/Media/Image/EuphClut.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/** @brief The tonemap operator applied before the LUT. */
enum class ToneMap : std::uint32_t {
	None = 0,     ///< Linear, clamped.
	Reinhard = 1, ///< `c / (1 + c)`.
	Aces = 2,     ///< Narkowicz's ACES fit.
	Hable = 3,    ///< Hable's Uncharted 2 curve, white-normalised.
	Lottes = 4,   ///< Lottes-style filmic shoulder, `c (1 + c/2) / (1 + c)`.
	/// Uchimura's Gran Turismo curve (GDC 2017, "HDR theory and practice"): a power toe, a linear
	/// section starting at middle grey `0.22` and an exponential shoulder that approaches `1`
	/// asymptotically, blended by the curve's own smooth weights. The classic filmic S-curve of
	/// the set - see `uchimura` in `LteColorGrading.cpp` for the parameters.
	Uchimura = 5
};

/**
 * @brief Quantises one display-referred colour to a VDR channel depth.
 * @param colour Linear/display values in `[0, 1]` (sRGB-encoded when called after the transform).
 * @param bits Output channel bits; `0` disables quantisation.
 * @return Values rounded to `2^bits - 1` levels per channel.
 */
[[nodiscard]] inline glm::fvec3 quantizeVdr(const glm::fvec3& colour,
					    std::uint32_t bits = 10u) noexcept
{
	if (bits == 0u) return colour;
	const float levels = std::min(std::pow(2.0f, float(std::min(bits, 16u))) - 1.0f, 65535.0f);
	return glm::fvec3(std::round(Elv::Util::clamp01(colour.x) * levels) / levels,
			  std::round(Elv::Util::clamp01(colour.y) * levels) / levels,
			  std::round(Elv::Util::clamp01(colour.z) * levels) / levels);
}

/** @brief Which dither pattern the composite applies after the output transform. */
enum class DitherMode : std::uint32_t {
	Off = 0,      ///< No dither; the legacy `dither` flag also disables it.
	Ordered = 1,  ///< The 4x4 ordered table.
	BlueNoise = 2 ///< Deterministic interleaved-gradient blue-noise threshold.
};

/**
 * @brief The precision of the target the composite writes, and therefore its dither step.
 *
 * One step of an 8-bit target is `1/255`; of a 10-bit target (`RGB10A2U`) `1/1023`. A dither
 * tuned for 8 bits quantised into a 10-bit target is four times too coarse - visible as noise in
 * smooth gradients - so the two travel together: the caller that chooses a 10-bit output target
 * (`HdrChainDescription::outputFormat`, `HalCapabilities::presentationFormat`) sets the matching
 * @ref DitherDepth here.
 */
enum class DitherDepth : std::uint32_t {
	EightBit = 0, ///< 8-bit target (`RGBA8U`): the 255-step dither.
	TenBit = 1    ///< 10-bit target (`RGB10A2U`): the 1023-step dither.
};

/** @brief The grade constants, in the layout the shader's uniform block expects. */
struct GradeSettings {
	/** @brief Multiplier applied to the HDR colour before the curve. */
	float exposure = 1.0f;
	/** @brief Weight of the graded colour, `0` (bypass) to `1` (full). */
	float lutStrength = 1.0f;
	/** @brief Curve applied after exposure. */
	ToneMap toneMap = ToneMap::None;
	/** @brief Whether the LUT binding is sampled at all. */
	bool lutEnabled = false;
	/** @brief Apply the sRGB output transform after the LUT (the linear pipeline's last step). */
	bool outputSrgb = true;
	/** @brief Master switch for dithering; `false` disables it regardless of @ref ditherMode. */
	bool dither = true;
	/** @brief Dither pattern: ordered table (default) or deterministic blue-noise threshold. */
	DitherMode ditherMode = DitherMode::Ordered;
	/** @brief Precision of the dither's step: the target's own (@ref DitherDepth). */
	DitherDepth ditherDepth = DitherDepth::EightBit;
	/** @brief Film-grain amplitude in display-referred units; `0` disables it. */
	float grain = 0.0f;
	/** @brief Frame seed for the animated interleaved-gradient grain. */
	std::uint32_t grainFrame = 0;

	/**
	 * @brief The CPU reference of the fragment shader.
	 * @param hdr Linear HDR colour from the scene target.
	 * @param lut Optional table; ignored unless @ref lutEnabled is set.
	 * @param pixel Pixel coordinate for the ordered-dither and film-grain fetches.
	 * @param frame Animation frame for the film-grain hash.
	 * @param adaptedExposure Optional auto-exposure multiplier (`g` of the 1x1 exposure image the
	 *        shader samples); when present the effective exposure is `exposure * *adaptedExposure`.
	 * @return Display-referred colour in `[0, 1]`, dithered/grainy when enabled.
	 */
	[[nodiscard]] MH_LOTTE_API glm::fvec3 shade(
		const glm::fvec3& hdr,
		const Euph::Media::Image::Clut* lut = nullptr,
		glm::ivec2 pixel = glm::ivec2(0),
		std::uint32_t frame = 0,
		std::optional<float> adaptedExposure = std::nullopt) const;
};

/**
 * @brief The composite pass: pipeline, sampler and the uniform block it records with.
 *
 * Move-only (the proxies own Kaldi handles). Create it once, then call @ref record each frame.
 */
class MH_LOTTE_API ColorGradingPass {
public:
	/** @brief Creates an empty, invalid pass. */
	ColorGradingPass();
	~ColorGradingPass();

	ColorGradingPass(const ColorGradingPass&) = delete;
	ColorGradingPass& operator=(const ColorGradingPass&) = delete;
	ColorGradingPass(ColorGradingPass&&) noexcept;
	ColorGradingPass& operator=(ColorGradingPass&&) noexcept;

	/**
	 * @brief Records the pipeline, the sampler and the embedded shader modules.
	 * @param factory Factory that records the create/destroy commands.
	 * @param conventions Clip-space conventions of the target; the vertex shader needs the y sign.
	 * @return The pass.
	 */
	static ColorGradingPass create(ResourceFactory& factory,
								   ClipSpaceConventions conventions = {});

	/** @brief True when the pipeline and the sampler exist. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/** @brief The compute pipeline handle the pass binds. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept { return pipeline_.id(); }

	/**
	 * @brief Records one composite dispatch.
	 * @param scene Scene target: a texture, or a render target's colour image.
	 * @param settings Grade constants; identical settings reuse the existing buffer.
	 * @param destination Storage-capable destination image (a render target's colour image).
	 * @param width Destination width in pixels; @param height Destination height in pixels.
	 * @param lut 3D texture holding the colour cube; `0` binds the pass's identity fallback.
	 * @param exposureImage Optional 1x1 `RGBA32F` image whose `g` is an auto-exposure multiplier
	 *        (`AutoExposurePass::exposureImage()`); `0` binds the pass's neutral fallback and
	 *        multiplies by `GradeSettings::exposure` alone.
	 *
	 * The cube edge is **not** a parameter: the shader reads it from the bound texture
	 * (`GetDimensions`), so a size that disagrees with the table cannot shift the grade by half a
	 * texel - the correction the coordinate formula needs (`Clut::sample` uses `c * (N - 1)`, the
	 * hardware uses texel centres) comes from the texture itself.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * The commands go to the dispatcher the pass was created with, and every resource the pass
	 * owns - including the uniform buffer and the fallback cube - belongs to that factory too.
	 * Handing a second factory in here produced resources whose owning proxies outlived their
	 * dispatcher, which is a use-after-free the first test run found the hard way.
	 */
	void record(Kld::HandleId scene, const GradeSettings& settings, Kld::HandleId destination,
			std::uint16_t width, std::uint16_t height, Kld::HandleId lut = 0,
			Kld::HandleId exposureImage = 0);

private:
	struct Uniforms {
		float exposure = 1.0f;
		float lutStrength = 1.0f;
		std::uint32_t toneMap = 0;
		std::uint32_t lutEnabled = 0;
		float flipV = 0.0f;
		/// @brief 1 to apply the sRGB curve, 0 to leave linear values.
		float srgbEncode = 1.0f;
		/// @brief 1 to apply the 4x4 ordered-dither threshold, 0 to bypass it.
		float dither = 1.0f;
		/// @brief Film-grain amplitude; 0 disables the grain.
		float grain = 0.0f;
		/// @brief Animation frame for the interleaved-gradient grain hash.
		float grainFrame = 0.0f;
		/// @brief 0 ordered, 1 blue-noise threshold.
		float ditherMode = 0.0f;
		/// @brief 1 samples the 1x1 exposure image at slot 2 and multiplies its `g` in.
		float autoExposure = 0.0f;
		/// @brief Reciprocal of the ordered table's quantiser: 1/2047 (8-bit) or 1/8191 (10-bit).
		float ditherScale = 1.0f / 2047.0f;
		/// @brief Blue-noise offset spacing: 1/255 (8-bit) or 1/1023 (10-bit).
		float noiseStep = 1.0f / 255.0f;
		/// @brief Unused, keeps the block 16-byte aligned for the backends.
		float padding1 = 0.0f;
		/// @brief Unused, keeps the block 16-byte aligned for the backends.
		float padding2 = 0.0f;
		/// @brief Unused, keeps `targetRect` at its 16-byte offset.
		float padding3 = 0.0f;
		/// @brief x/y one destination texel, z/w destination size.
		glm::fvec4 targetRect { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 80, "the grade block must stay one 80-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	/// @brief Identity 3D cube bound at slot 1 when no LUT is supplied (a declared binding
	/// must always have a descriptor, even when the shader never samples it).
	std::optional<Texture> fallbackLut_;
	/// @brief Backing store of `fallbackLut_`: the upload payload points into it, so it must
	/// outlive submission exactly like the texture does.
	std::optional<Euph::Media::Image::Clut> fallbackClut_;
	/// @brief Neutral 1x1 exposure image bound at slot 2 when no auto exposure is supplied.
	std::optional<Texture> fallbackExposure_;
	/// @brief Backing store of `fallbackExposure_`: `r` 0.18 luminance, `g` 1 exposure.
	std::array<float, 4> fallbackExposurePixels_ { 0.18f, 1.0f, 0.0f, 1.0f };
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	GradeSettings lastSettings_ {};
	bool hasUniforms_ = false;
	bool lastAutoExposure_ = false;
	std::uint16_t lastWidth_ = 0;
	std::uint16_t lastHeight_ = 0;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTECOLORGRADING_HPP
