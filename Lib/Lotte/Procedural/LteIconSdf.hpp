#ifndef LTEICONSDF_HPP
#define LTEICONSDF_HPP
/**
 * @file LteIconSdf.hpp
 * @brief The SDF/MSDFA payload an icon is cut from, its padding block, and the rasteriser.
 *
 * The five reference icon generators in `AI_Archives/forceicons2` all consume the same
 * thing: a square signed-distance texture where 0.5 is the contour, a *smooth* channel for
 * glows and bevels and a *sharp* channel that keeps corners (MSDF). They all also had their
 * own idea of what the payload is - `SdfImage` (claude), `SDF`/`MSDFA` (grok), `SdfTexture`
 * (gemini), `FieldView` (chatgpt), `SDFLayer` (deepseek) - and their own private bilinear
 * ladder, median and gradient. This header is that payload, once.
 *
 * The padding block is **not** a new convention: it is the FontPacker one, which
 * [`LteFontFace.hpp`](../Text/LteFontFace.hpp) and
 * [`LteStoredVectorImage.hpp`](../VectorGraphic/LteStoredVectorImage.hpp) already implement
 * for glyphs and vector images. `processingSize` `L`, `actualSize` `S` and `padding` `P`
 * mean exactly what they mean there: the padding is *inside* the generated square, the
 * content box is `(L - 2P)`, and a consumer expands the drawing quad by
 * `L / (L - 2P)` per axis instead of adding padding of its own. A payload written by
 * `toStoredVectorImage` is a real `WODI` file, so the same asset pipeline (and the same
 * `distanceRange`-based quad expansion) feeds an icon and a glyph.
 *
 * The traffic runs both ways: `iconSdfFromStoredVectorImage` and
 * `iconSdfFromStoredCharacter` decode a `WODI` level or a stored glyph back into a payload,
 * so a vector asset authored by FontPacker (or by any SVG pipeline that writes `WODI`) is an
 * icon layer next to the stock glyphs and the procedural fields - not instead of them - and
 * `iconSdfFunction` hands any payload to `SurfaceCanvas` as an ordinary distance field.
 *
 * @section lte_icon_sdf_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | a 2D pixel container | `Image2D<PixelGreyscale_U8/PixelRGBA_U8>` | a byte vector with a hand-multiplied stride |
 * | 8-bit channel storage | `PixelGreyscale_U8`, `PixelRGBA_U8` and their `toKernel`/`fromKernel` | per-channel byte arithmetic |
 * | unorm conversion | `Elv::Util::toUnorm8` / `fromUnorm8` | a private encoder |
 * | bilinear filtering | `Elv::Util::blerp` | a fourth lerp ladder |
 * | padding, processing size, distance range, UV mapping | `StoredVectorImage`, `StoredCharacter` | a second padding convention with its own names |
 * | the analytic shape vocabulary | `LteSdf.hpp` (`polygon`, `unite`, `subtract`, `intersect`, `inset`) | a second polygon/parity implementation |
 * | PNG payload encoding | `PNG::encode` over `Euph::Io::MemoryDevice` | a private stored-icon format |
 * | decoding a stored payload | `PNG`/`TGA`/`JPEG`/`WEBP` from Euphemy through `Gfx::decodeImagePayload` | a second format dispatch (the font atlas uses the same one) |
 *
 * The one new type is the *raster* of a distance field: an analytic `SdfFunction` cannot
 * carry an affine resample of an encoded texture, MSDF's per-channel distances, or the
 * saturated interior that a deep-distance reconstruction recovers. That is a strictly
 * narrower contract than `SdfFunction` (REUSE section 3.3), not a second copy of it.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Procedural/LteSdf.hpp>
#include <Lotte/Text/LteFontFace.hpp>
#include <Lotte/VectorGraphic/LteStoredVectorImage.hpp>
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <Euphemy/Media/Image/EuphPixelFormat.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Encoded channel layout of an icon distance payload. */
enum class IconSdfFormat : std::uint8_t {
	Grey8,     /**< One byte per texel: a single-channel signed distance field. */
	MsdfaRgba8 /**< Four bytes per texel: RGB multi-channel SDF, A the smooth SDF. */
};

/**
 * @brief Bytes one texel of @p format occupies in memory.
 * @param format Encoded layout.
 * @return 1 for @ref IconSdfFormat::Grey8, 4 for @ref IconSdfFormat::MsdfaRgba8.
 */
inline constexpr std::uint32_t iconSdfBytesPerTexel(IconSdfFormat format) noexcept
{
	return format == IconSdfFormat::Grey8 ? 1u : 4u;
}

/**
 * @brief The padding block of an icon payload: `L`, `S`, `P` and the encoded radius.
 *
 * Same fields, same meaning and same formulas as `StoredVectorImage` and
 * `PreprocessedFontFace`, so one code path can size an icon quad and a glyph quad.
 */
struct IconSdfMetrics {
	/** @brief Generation square size `L`; the padding is inside it. */
	std::uint32_t processingSize = 0;
	/** @brief Stored square size `S`; the size of the payload. */
	std::uint32_t actualSize = 0;
	/** @brief Padding `P` on all four sides, in pixels of the `L` grid. */
	std::uint32_t padding = 0;
	/** @brief Nominal encoded radius in X, in level-0 texels. */
	float distanceRangeX = 0.0f;
	/** @brief Nominal encoded radius in Y, in level-0 texels. */
	float distanceRangeY = 0.0f;

	/** @brief True when the block names a stored square. */
	bool isValid() const noexcept { return actualSize != 0; }

	/** @brief Padding in level-0 texels: `P * S / L`, fractional unless `P` divides evenly. */
	float paddingInTexels() const noexcept
	{
		return processingSize ? static_cast<float>(padding) * static_cast<float>(actualSize) /
									static_cast<float>(processingSize)
							  : 0.0f;
	}

	/** @brief Fraction of the payload the content box occupies, `(L - 2P) / L`. */
	float contentFraction() const noexcept
	{
		if (!processingSize) return 0.0f;
		const float pad = static_cast<float>(padding) / static_cast<float>(processingSize);
		return 1.0f - 2.0f * pad;
	}

	/**
	 * @brief Per-axis factor a drawing quad grows by, `L / (L - 2P)`.
	 * @return The scale that turns the content box into the stored square.
	 */
	glm::fvec2 quadExpansion() const noexcept
	{
		const float content = contentFraction();
		return content > 0.0f ? glm::fvec2(1.0f / content) : glm::fvec2(1.0f);
	}

	/**
	 * @brief Maps a payload UV to the content box UV.
	 * @param uv Texture coordinate in `[0, 1]`.
	 * @return Content coordinate; values outside `[0, 1]` are extrapolated, which is the
	 *         padding runway.
	 */
	glm::fvec2 uvToContent(glm::fvec2 uv) const noexcept
	{
		if (!processingSize) return uv;
		const float pad = static_cast<float>(padding) / static_cast<float>(processingSize);
		const float span = 1.0f - 2.0f * pad;
		if (!(span > 0.0f)) return glm::fvec2(0.0f);
		return (uv - glm::fvec2(pad)) / span;
	}

	/**
	 * @brief Maps a content box UV into the payload.
	 * @param content Content coordinate in `[0, 1]`.
	 * @return Texture coordinate; the content box lands in `[P/L, (L-P)/L]`.
	 */
	glm::fvec2 contentToUv(glm::fvec2 content) const noexcept
	{
		if (!processingSize) return content;
		const float pad = static_cast<float>(padding) / static_cast<float>(processingSize);
		const float span = 1.0f - 2.0f * pad;
		return glm::fvec2(pad) + content * span;
	}
};

/**
 * @brief Reads the padding block of a stored vector image.
 * @param image FontPacker `WODI` vector image.
 * @return The same `L`/`S`/`P`/distance-range values, in icon terms.
 */
MH_LOTTE_API IconSdfMetrics iconSdfMetricsOf(const VectorGraphic::StoredVectorImage& image);

/**
 * @brief Reads the padding block of one stored glyph.
 * @param character Glyph record of a FontPacker font face.
 * @param face Face the glyph belongs to; supplies `L`, `P` and the distance ranges.
 * @return The same `L`/`S`/`P`/distance-range values, in icon terms.
 * @note `StoredCharacter` does not repeat `L`/`P` per glyph (they are face-level), which is
 *       why the face is a parameter instead of a second copy of the fields.
 */
MH_LOTTE_API IconSdfMetrics iconSdfMetricsOf(const Text::StoredCharacter& character,
										   const Text::PreprocessedFontFace& face);

/** @brief One filtered distance sample: the edge-preserving and the smooth value. */
struct IconSdfSample {
	/** @brief Corner-preserving value: the median of RGB for MSDFA, the one channel otherwise. */
	float sharp = 0.5f;
	/** @brief Smooth value: alpha for MSDFA, the one channel otherwise. */
	float smooth = 0.5f;
};

/**
 * @brief Non-owning view over an icon distance payload.
 *
 * Sampling follows the semantics the five reference implementations agreed on: texel
 * centres sit at `+0.5`, filtering happens *before* the MSDF median (the other order is the
 * classic corner artefact), the MSDF error guard falls back to the smooth channel where
 * `abs(median - alpha)` exceeds @ref IconSdfView::msdfTrust, and a sample outside the
 * rectangle loses the distance to the rectangle so a shape touching the border stays well
 * behaved.
 */
struct IconSdfView {
	/** @brief Row-major texels of a @ref IconSdfFormat::Grey8 payload. */
	const Euph::Media::Image::PixelGreyscale_U8* grey = nullptr;
	/** @brief Row-major texels of a @ref IconSdfFormat::MsdfaRgba8 payload. */
	const Euph::Media::Image::PixelRGBA_U8* rgba = nullptr;
	/** @brief Payload width in texels. */
	std::uint32_t width = 0;
	/** @brief Payload height in texels. */
	std::uint32_t height = 0;
	/** @brief Row pitch in bytes; zero means tightly packed. */
	std::uint32_t strideBytes = 0;
	/** @brief Which pointer above is the payload. */
	IconSdfFormat format = IconSdfFormat::Grey8;
	/** @brief Padding block, including the encoded distance radius. */
	IconSdfMetrics metrics;
	/** @brief MSDF error guard: where the median strays further from the alpha than this. */
	float msdfTrust = 0.25f;

	/** @brief Row pitch in texels, derived from @ref strideBytes. */
	std::uint32_t rowTexels() const noexcept
	{
		const std::uint32_t bytes = iconSdfBytesPerTexel(format);
		return strideBytes >= width * bytes ? strideBytes / bytes : width;
	}

	/** @brief True when the payload pointer and the dimensions agree. */
	bool isValid() const noexcept
	{
		if (width == 0 || height == 0) return false;
		return format == IconSdfFormat::Grey8 ? grey != nullptr : rgba != nullptr;
	}

	/**
	 * @brief Reads one channel of one texel, without any clamping.
	 * @param channelIndex Channel index; 0 for grey, 0-3 for MSDFA.
	 * @param x Column inside the row.
	 * @param y Row inside the payload.
	 * @return The channel in `[0, 1]`.
	 */
	float channel(std::uint8_t channelIndex, std::uint32_t x, std::uint32_t y) const noexcept
	{
		const std::size_t index = std::size_t(y) * rowTexels() + x;
		if (format == IconSdfFormat::Grey8) return Elv::Util::fromUnorm8(grey[index].pixel);
		const Euph::Media::Image::PixelRGBA_U8& pixel = rgba[index];
		switch (channelIndex) {
		case 0: return Elv::Util::fromUnorm8(pixel.r);
		case 1: return Elv::Util::fromUnorm8(pixel.g);
		case 2: return Elv::Util::fromUnorm8(pixel.b);
		default: return Elv::Util::fromUnorm8(pixel.a);
		}
	}

	/**
	 * @brief Bilinearly samples one channel at continuous texel coordinates.
	 * @param channelIndex Channel index.
	 * @param texel Position in texels; centres at `+0.5`.
	 * @return The filtered channel value.
	 */
	float bilinear(std::uint8_t channelIndex, glm::fvec2 texel) const noexcept
	{
		const float x = std::clamp(texel.x, 0.0f, static_cast<float>(width));
		const float y = std::clamp(texel.y, 0.0f, static_cast<float>(height));
		const float localX = x - 0.5f;
		const float localY = y - 0.5f;
		const int x0 = static_cast<int>(std::floor(localX));
		const int y0 = static_cast<int>(std::floor(localY));
		const float weightX = localX - static_cast<float>(x0);
		const float weightY = localY - static_cast<float>(y0);
		const int lastX = static_cast<int>(width) - 1;
		const int lastY = static_cast<int>(height) - 1;
		const auto fetch = [this, channelIndex, lastX, lastY](int ix, int iy) {
			const std::uint32_t cx = static_cast<std::uint32_t>(std::clamp(ix, 0, lastX));
			const std::uint32_t cy = static_cast<std::uint32_t>(std::clamp(iy, 0, lastY));
			return this->channel(channelIndex, cx, cy);
		};
		return Elv::Util::blerp(fetch(x0, y0), fetch(x0 + 1, y0), fetch(x0, y0 + 1),
								fetch(x0 + 1, y0 + 1), weightX, weightY);
	}

	/**
	 * @brief Filters the payload at a texel position.
	 * @param texel Position in texels; centres at `+0.5`.
	 * @return The sharp and smooth distances, corrected for the payload rectangle.
	 */
	IconSdfSample sample(glm::fvec2 texel) const noexcept
	{
		IconSdfSample result;
		if (!isValid()) return result;
		const float outX = std::max(std::max(-texel.x, texel.x - static_cast<float>(width)), 0.0f);
		const float outY = std::max(std::max(-texel.y, texel.y - static_cast<float>(height)), 0.0f);
		const float range = std::max(metrics.distanceRangeX, 1.0e-6f);
		const float outside = std::sqrt(outX * outX + outY * outY) / range;
		if (format == IconSdfFormat::Grey8) {
			result.sharp = result.smooth = bilinear(0, texel);
		} else {
			const float red = bilinear(0, texel);
			const float green = bilinear(1, texel);
			const float blue = bilinear(2, texel);
			const float median = std::max(std::min(red, green), std::min(std::max(red, green), blue));
			const float alpha = bilinear(3, texel);
			result.smooth = alpha;
			result.sharp = std::fabs(median - alpha) > msdfTrust ? alpha : median;
		}
		result.sharp -= outside;
		result.smooth -= outside;
		return result;
	}

	/**
	 * @brief Samples the corner-preserving channel only.
	 * @param texel Position in texels.
	 * @return The sharp value.
	 */
	float sampleSharp(glm::fvec2 texel) const noexcept { return sample(texel).sharp; }

	/**
	 * @brief Samples the smooth channel only.
	 * @param texel Position in texels.
	 * @return The smooth value.
	 */
	float sampleSmooth(glm::fvec2 texel) const noexcept { return sample(texel).smooth; }

	/**
	 * @brief Derivative of the smooth field, per texel.
	 * @param texel Position in texels.
	 * @param step Half distance of the central difference, in texels.
	 * @return The gradient; it points towards the interior.
	 */
	glm::fvec2 gradientSmooth(glm::fvec2 texel, float step = 1.0f) const noexcept
	{
		const float delta = std::max(step, 1.0e-3f);
		const float dx = sampleSmooth(texel + glm::fvec2(delta, 0.0f)) -
						 sampleSmooth(texel - glm::fvec2(delta, 0.0f));
		const float dy = sampleSmooth(texel + glm::fvec2(0.0f, delta)) -
						 sampleSmooth(texel - glm::fvec2(0.0f, delta));
		return glm::fvec2(dx, dy) / (2.0f * delta);
	}
};



/** @brief One closed polygon contour of an icon shape, in content-box coordinates. */
using IconContour = std::vector<glm::fvec2>;

/**
 * @brief A closed polygon shape: the outer contour followed by its holes.
 *
 * The contours are read with even-odd parity, the convention every reference shape builder
 * used (a ring, an eye, a gear), so the odd entries are holes without a flag of their own.
 */
using IconShape = std::vector<IconContour>;

/**
 * @brief The analytic SDF of an even-odd polygon shape.
 * @param shape Contours in content-box coordinates.
 * @return The distance field: negative inside, positive outside, in content-box units.
 *
 * This is what makes a shape usable by `SurfaceCanvas` and by the `LteSdf` operators - the
 * polygon vocabulary of the rasteriser is the same one the analytic algebra speaks.
 */
MH_LOTTE_API SdfFunction shapeSdf(const IconShape& shape);

/** @brief How an icon payload is rasterised. */
struct IconSdfRasterSettings {
	/** @brief Stored square size `S` in texels. */
	std::uint32_t size = 64;
	/** @brief Padding `P` on all four sides, in processing-grid pixels. */
	std::uint32_t padding = 6;
	/** @brief Supersampling factor; the processing grid is `L = S * supersample`. */
	std::uint32_t supersample = 2;
	/**
	 * @brief Encoded span of the `0..1` range, in level-0 texels.
	 *
	 * `0` means `size`, so the payload encodes a whole interior distance and saturates only
	 * at the far side of the shape. A smaller value (FontPacker uses the padding radius)
	 * spends the byte range on the edge instead, which is what a glow-only bound wants.
	 */
	float distanceRange = 0.0f;
	/** @brief Encoded layout; MSDFA keeps corners, Grey8 is one channel. */
	IconSdfFormat format = IconSdfFormat::Grey8;
};

/** @brief An icon distance payload and the padding block that describes it. */
struct IconSdfImage {
	/** @brief Grey payload; the one that is populated for @ref IconSdfFormat::Grey8. */
	Euph::Media::Image::Image2D<Euph::Media::Image::PixelGreyscale_U8> grey;
	/** @brief MSDFA payload; the one that is populated for @ref IconSdfFormat::MsdfaRgba8. */
	Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8> rgba;
	/** @brief Padding block of the payload. */
	IconSdfMetrics metrics;
	/** @brief MSDF error guard carried by the payload. */
	float msdfTrust = 0.25f;

	/** @brief Which payload is populated. */
	IconSdfFormat format() const noexcept
	{
		return rgba.getDimensions().width != 0 ? IconSdfFormat::MsdfaRgba8 : IconSdfFormat::Grey8;
	}

	/** @brief Payload width in texels. */
	std::uint32_t width() const noexcept
	{
		return format() == IconSdfFormat::MsdfaRgba8 ? rgba.getDimensions().width
													 : grey.getDimensions().width;
	}

	/** @brief Payload height in texels. */
	std::uint32_t height() const noexcept
	{
		return format() == IconSdfFormat::MsdfaRgba8 ? rgba.getDimensions().height
													 : grey.getDimensions().height;
	}

	/** @brief True when a payload exists. */
	bool isValid() const noexcept { return width() != 0 && height() != 0; }

	/**
	 * @brief A non-owning view over the payload.
	 * @return The view the renderer samples; its pointer aliases this image.
	 */
	IconSdfView view() const noexcept
	{
		IconSdfView result;
		result.format = format();
		result.width = width();
		result.height = height();
		result.metrics = metrics;
		result.msdfTrust = msdfTrust;
		if (result.format == IconSdfFormat::MsdfaRgba8) {
			const std::span<const Euph::Media::Image::PixelRGBA_U8> pixels = rgba.getPixels();
			result.rgba = pixels.empty() ? nullptr : pixels.data();
		} else {
			const std::span<const Euph::Media::Image::PixelGreyscale_U8> pixels = grey.getPixels();
			result.grey = pixels.empty() ? nullptr : pixels.data();
		}
		return result;
	}
};

/**
 * @brief Rasterises a polygon shape into a padded distance payload.
 * @param shape Contours in content-box coordinates, a `[0, 1]` square with y down.
 * @param settings Size, padding, supersampling, encoded range and channel layout.
 * @return The payload; empty when the settings or the shape describe nothing.
 *
 * `Grey8` encodes the exact Euclidean distance of @ref shapeSdf; `MsdfaRgba8` encodes the
 * per-corner multi-channel distances, split by the corner-aware colouring the reference
 * MSDF generator used (three channels in rotation, the last segment of a contour taking the
 * channel its neighbours left free).
 */
MH_LOTTE_API IconSdfImage rasteriseIconShape(const IconShape& shape,
										   const IconSdfRasterSettings& settings);

/**
 * @brief Rasterises an analytic distance field into a padded single-channel payload.
 * @param shape Distance field in content-box coordinates (`[0, 1]` square, negative inside).
 * @param settings Size, padding, supersampling and encoded range.
 * @return The payload; empty when the settings describe nothing.
 * @note MSDF cannot be produced from an analytic field: it needs the contours to know which
 *       channel an edge belongs to, so @p settings' format is treated as
 *       @ref IconSdfFormat::Grey8. That is documented rather than silently ignored.
 */
MH_LOTTE_API IconSdfImage rasteriseIconSdf(const SdfFunction& shape,
										 const IconSdfRasterSettings& settings);

/**
 * @brief Wraps a payload as a FontPacker `WODI` stored vector image.
 * @param image Payload to store.
 * @param compressionLevel PNG compression level in `[0, 1]`; `0` is the deterministic
 *        stored-deflate setting the tests use.
 * @return A one-mip `StoredVectorImage` whose level 0 is the PNG-encoded payload, with `L`,
 *         `S`, `P` and the distance ranges copied from the payload's padding block.
 * @throws std::runtime_error When the payload is empty or Euphemy refuses the encode.
 */
MH_LOTTE_API VectorGraphic::StoredVectorImage toStoredVectorImage(const IconSdfImage& image,
																 float compressionLevel = 0.0f);

/**
 * @brief Decodes one stored vector image into an icon payload.
 * @param image `WODI` image whose level @p level holds the payload.
 * @param level Mip level to decode; level 0 is the stored square.
 * @return The typed payload, with its padding block taken from the container.
 * @throws std::runtime_error When the level does not exist or the payload cannot be decoded.
 *
 * The input half of the container traffic: a vector asset authored or generated elsewhere
 * (FontPacker, an SVG pipeline, a previous run of this generator) becomes an icon layer with
 * no second container and no second decoder. The container's `type` decides the layout -
 * `SDF` decodes to @ref IconSdfFormat::Grey8, `MSDF` and `MSDFA` to
 * @ref IconSdfFormat::MsdfaRgba8 - and an `MSDF` payload, which carries no alpha channel,
 * gets its smooth channel synthesised from the median so a glow still has a field to read.
 */
MH_LOTTE_API IconSdfImage iconSdfFromStoredVectorImage(
	const VectorGraphic::StoredVectorImage& image, std::size_t level = 0);

/**
 * @brief Decodes one stored glyph of a font face into an icon payload.
 * @param character Glyph record to decode.
 * @param face Face the glyph belongs to; supplies the codec tag, `L`, `P` and the distances.
 * @return The typed payload; an invalid one when the glyph has no payload.
 * @throws std::runtime_error When the payload cannot be decoded.
 *
 * This is how an icon font dresses a widget: the glyphs are already generated, padded and
 * ranged for text, and an icon that wants one reads it through the same padding block text
 * uses instead of re-rasterising the outline.
 */
MH_LOTTE_API IconSdfImage iconSdfFromStoredCharacter(const Text::StoredCharacter& character,
													const Text::PreprocessedFontFace& face);

/**
 * @brief Wraps a payload as an analytic distance field over a placed rectangle.
 * @param field Payload to place.
 * @param origin Top-left corner of the payload in the caller's pixels.
 * @param extent Size of the payload in the caller's pixels.
 * @param grow Pixels the shape grows by; negative erodes it.
 * @return A distance field in the caller's pixels - what `SurfaceCanvas::paint` and the
 *         `LteSdf` operators take.
 *
 * The payload's padding is part of @p extent, exactly as it is part of a drawing quad, so the
 * content box is `contentFraction()` of it and the painter adds no padding of its own. The
 * *smooth* channel is sampled, because that is the well-behaved field a bevel, an engraving or
 * a glow follows; an analytic `SdfFunction` from `LteSdf` and a decoded `WODI` payload are
 * therefore interchangeable at every call site that takes one.
 */
MH_LOTTE_API SdfFunction iconSdfFunction(const IconSdfView& field, glm::fvec2 origin,
										 glm::fvec2 extent, float grow = 0.0f);

} // namespace Procedural
} // namespace Lotte

#endif // LTEICONSDF_HPP

