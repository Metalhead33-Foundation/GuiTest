#ifndef LTEFONTFACE_HPP
#define LTEFONTFACE_HPP
/**
 * @file LteFontFace.hpp
 * @brief Declares FontPacker-compatible preprocessed font data for Lotte.
 *
 * @see https://github.com/Metalhead33-Foundation/FontPacker/blob/master/BINARY_FORMAT.md
 */

#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Elv {
namespace Io {

/**
 * @brief Writes a GLM two-component float vector to an Elv data stream.
 * @details This overload lets DataStream serialize glm::fvec2 values found
 * inside generic STL containers such as std::unordered_map.
 * @tparam endianness Byte order used by the DataStream.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Data stream to write to.
 * @param right Vector to write.
 * @return Reference to the stream.
 */
template <Elv::Util::Endian endianness, DeviceLike IoType>
inline DataStream<endianness, IoType>& operator<<(DataStream<endianness, IoType>& left, const glm::fvec2& right)
{
	return left << right.x << right.y;
}

/**
 * @brief Reads a GLM two-component float vector from an Elv data stream.
 * @details This overload lets DataStream deserialize glm::fvec2 values found
 * inside generic STL containers such as std::unordered_map.
 * @tparam endianness Byte order used by the DataStream.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Data stream to read from.
 * @param right Destination vector.
 * @return Reference to the stream.
 */
template <Elv::Util::Endian endianness, DeviceLike IoType>
inline DataStream<endianness, IoType>& operator>>(DataStream<endianness, IoType>& left, glm::fvec2& right)
{
	return left >> right.x >> right.y;
}

} // namespace Io
} // namespace Elv

/** @brief Opaque HarfBuzz face handle; only a pointer type is needed here. */
struct hb_face_t;

namespace Lotte {
/** @brief Text and font data APIs for Lotte. */
namespace Text {

/** @brief Four-byte magic identifier for FontPacker preprocessed font files. */
inline constexpr std::array<char, 4> FontFaceMagic = { 'W', 'O', 'D', 'F' };

/**
 * @brief Format version written by new font faces.
 *
 * FontPacker's current version is 5. Version 2 added the nominal distance
 * ranges, the encoding flags and the midpoint adjustment to the header;
 * version 3 changed each glyph's `advance_x`/`advance_y` from a raw 26.6
 * fixed-point integer to a float in pixels; version 4 added the raw OpenType
 * shaping tables (`openTypeTables`) so HarfBuzz can shape the face without the
 * original font; version 5 added the face/typographic metadata block, the
 * glyph-index mappings (`codePointToGlyphIndex`, `glyphToCodePoints`,
 * `glyphCharacters`) and the per-glyph extended block (`glyphIndex`, linear
 * advances, ink bounds and glyph name). A loaded older file keeps its version.
 */
inline constexpr std::uint32_t FontFaceVersion = 5;

/** @brief Oldest reader-supported font face version. */
inline constexpr std::uint32_t FontFaceMinVersion = 1;

/** @brief Version at which `advance_x`/`advance_y` became float pixels. */
inline constexpr std::uint32_t FontFaceFloatAdvanceVersion = 3;

/** @brief Version that added the raw OpenType shaping tables. */
inline constexpr std::uint32_t FontFaceOpenTypeTableVersion = 4;

/** @brief Version that added face metadata, glyph-index mappings and the extended glyph block. */
inline constexpr std::uint32_t FontFaceExtendedGlyphVersion = 5;

/** @brief Scale of the raw 26.6 fixed-point advances stored by versions 1 and 2. */
inline constexpr float FixedPoint26_6 = 64.0f;

/** @brief Fixed byte count for FontPacker image format tags. */
inline constexpr std::size_t ImageFormatLength = 8;

/** @brief Null-terminated, zero-padded FontPacker image format tag. */
using ImageFormatTag = std::array<char, ImageFormatLength>;

/**
 * @brief Normalizes an image codec name into a FontPacker image format tag.
 *
 * Mirrors FontPacker's `setImageFormat()`: the value is trimmed, upper-cased,
 * truncated to seven characters and zero padded. An empty value becomes `PNG`.
 * @param tag Tag to overwrite.
 * @param format Codec name accepted by the image decoder.
 */
inline void setImageFormatTag(ImageFormatTag& tag, std::string_view format)
{
	tag.fill('\0');
	const std::string_view trimmed = Elv::Util::trim(format);
	const std::size_t length = std::min(trimmed.size(), ImageFormatLength - 1);
	if (length == 0) {
		tag[0] = 'P';
		tag[1] = 'N';
		tag[2] = 'G';
		return;
	}
	for (std::size_t i = 0; i < length; ++i)
		tag[i] = Elv::Util::asciiUpperChar(trimmed[i]);
}

/**
 * @brief Returns the codec name stored in an image format tag.
 * @param tag Tag to inspect; reading stops at the first NUL.
 */
inline std::string_view imageFormatTagName(const ImageFormatTag& tag)
{
	const auto terminator = std::find(tag.begin(), tag.end(), '\0');
	return std::string_view(tag.data(), static_cast<std::size_t>(terminator - tag.begin()));
}

/** @brief FontPacker SDF channel layout. */
enum class SDFType : std::uint8_t {
	SDF = 0,   /**< Single-channel signed distance field. */
	MSDF = 1,  /**< Multi-channel signed distance field. */
	MSDFA = 2  /**< Multi-channel signed distance field with alpha. */
};

/** @brief FontPacker distance metric used while generating the SDF. */
enum class DistanceType : std::uint8_t {
	Manhattan = 0, /**< L1 distance. */
	Euclidean = 1  /**< L2 distance. */
};

/**
 * @brief Transforms that were baked into the encoded SDF payloads.
 *
 * Bit values are shared by `.wodf` (version 2+) and `.wodi`, and match
 * `StoredVectorImage::encodingFlags` in FontPacker's BINARY_FORMAT.md.
 */
enum class EncodingFlag : std::uint32_t {
	Inverted = 0x00000001,            /**< Values were inverted (`1 - x`). */
	GammaCorrected = 0x00000002,      /**< The cubic gamma adjustment was applied. */
	MaximumDownsampling = 0x00000004, /**< Downsampling used maximum instead of average. */
	MidpointAdjusted = 0x00000008     /**< @ref PreprocessedFontFace::midpointAdjustment holds a baked divisor. */
};

/**
 * @brief Kerning offsets keyed by the second Unicode code point.
 *
 * Values are kerning offsets in **pixels at the face's reference size** (FontPacker
 * produces version 4+ faces from HarfBuzz shaping, covering `GPOS` as well as the legacy
 * `kern` table; older files came from `FT_Get_Kerning()`), so they are used exactly like
 * `bearingX`/`width` once scaled to the requested run size. The map stores one simple
 * pair adjustment; contextual or ligature-dependent positioning comes from the stored
 * OpenType tables instead. Most fonts carry no kerning at all, in which case the whole
 * map is empty.
 */
using PerCharacterKerning = std::unordered_map<std::uint32_t, glm::fvec2>;

/** @brief Sparse kerning table keyed first by the first Unicode code point. */
using KerningMap = std::unordered_map<std::uint32_t, PerCharacterKerning>;

/**
 * @brief Raw OpenType shaping tables keyed by their 4-byte table tag.
 *
 * Version 4 and later store the tables HarfBuzz needs (`cmap`, `hmtx`, `GSUB`,
 * `GPOS`, ...) verbatim. The map's ascending key order is the serialization
 * order, which is what FontPacker's `QMap` writes.
 */
using OpenTypeTableMap = std::map<std::string, std::vector<std::byte>>;

/** @brief One OpenType variation axis (version 5+). */
struct VariationAxis {
	/** @brief 4-byte axis tag, e.g. `wght`. */
	std::string tag;
	/** @brief Resolved axis display name; may be empty. */
	std::string name;
	/** @brief Minimum user-space value. */
	float minValue = 0.0f;
	/** @brief Default user-space value. */
	float defaultValue = 0.0f;
	/** @brief Maximum user-space value. */
	float maxValue = 0.0f;
	/** @brief HarfBuzz `hb_ot_var_axis_flags_t` bits. */
	std::uint32_t flags = 0;
	/** @brief Compares every field. */
	bool operator==(const VariationAxis&) const = default;
};

/** @brief One named instance of a variable font (version 5+). */
struct NamedInstance {
	/** @brief Subfamily name resolved from the `name` table; may be empty. */
	std::string subfamilyName;
	/** @brief PostScript name resolved from the `name` table; may be empty. */
	std::string postScriptName;
	/** @brief Design-space coordinates, one per variation axis. */
	std::vector<float> coordinates;
	/** @brief Compares every field. */
	bool operator==(const NamedInstance&) const = default;
};

/**
 * @brief One design-space variation to apply to a variable face: an axis tag and a value.
 *
 * `value` is in the axis's own **user space** (`wght` 400 is regular) - the same space as
 * `VariationAxis::defaultValue` and `NamedInstance::coordinates` - because that is what
 * `hb_font_set_variations()` takes. A request is clamped to the axis range and an unknown tag is
 * dropped by `PreprocessedFontFace::clampedVariations()`, so the shaper never hands HarfBuzz a
 * value the face cannot use.
 */
struct VariationSetting {
	/** @brief 4-byte axis tag, e.g. `wght`. */
	std::string tag;
	/** @brief User-space value for that axis. */
	float value = 0.0f;
	/** @brief Compares both fields. */
	bool operator==(const VariationSetting&) const = default;
};

/** @brief One localized `name` table entry (version 5+). */
struct LocalizedName {
	/** @brief OpenType name ID. */
	std::uint32_t nameId = 0;
	/** @brief BCP 47 language tag; may be empty for the default language. */
	std::string language;
	/** @brief Decoded UTF-8 text. */
	std::string text;
	/** @brief Compares every field. */
	bool operator==(const LocalizedName&) const = default;
};

/** @brief One embedded bitmap strike (version 5+). */
struct BitmapStrike {
	/** @brief Horizontal ppem in pixels. */
	float xPpem = 0.0f;
	/** @brief Vertical ppem in pixels. */
	float yPpem = 0.0f;
	/** @brief Average glyph width in pixels. */
	float width = 0.0f;
	/** @brief Baseline-to-baseline height in pixels. */
	float height = 0.0f;
	/** @brief Nominal point size. */
	float size = 0.0f;
	/** @brief Compares every field. */
	bool operator==(const BitmapStrike&) const = default;
};

/** @brief One sampled Type1/AFM track-kerning value (version 5+). */
struct TrackKerningSample {
	/** @brief Tracking degree passed to the source font API. */
	float degree = 0.0f;
	/** @brief Uniform kerning adjustment in pixels at `em = L - P`. */
	float kerning = 0.0f;
	/** @brief Compares every field. */
	bool operator==(const TrackKerningSample&) const = default;
};

/**
 * @brief One ligature substitution rule for a preprocessed face.
 *
 * The rule is a code-point sequence mapped to another code-point sequence whose
 * glyphs must exist in the face. Version 4+ faces carry the real OpenType `GSUB`
 * table and are shaped by HarfBuzz; this runtime table remains for legacy faces
 * and for hosts whose ligature glyphs are keyed by code point in a hand-built face.
 */
struct LigatureRule {
	/** @brief Input code points to match, longest rules first when installed. */
	std::u32string sequence;
	/** @brief Replacement code points placed as glyphs. */
	std::u32string replacement;
};

/** @brief Offset table entry used internally by the FontPacker binary format. */
struct GlyphTOCEntry {
	/** @brief Unicode code point of the glyph. */
	std::uint32_t codePoint = 0;
	/** @brief Absolute byte offset from the start of the file to glyph data. */
	std::uint32_t offset = 0;
};

/**
 * @brief Stored glyph metrics and SDF bitmap payload.
 *
 * FontPacker fills this from FreeType. Two layout boxes are stored:
 *
 * - `width`/`height`/`bearingX`/`bearingY` come from `FT_GlyphSlot.bitmap.width`,
 *   `bitmap.rows`, `bitmap_left` and `bitmap_top`. They are the **intended layout
 *   box** in whole pixels, with the padding excluded. The runtime draws the
 *   content box at this size and offset and expands it by the padding runway so
 *   the SDF glow has room (see `LteTextLayout.hpp` and `LteFontAtlas.hpp`).
 * - `metricWidth`/`metricHeight`/`horiBearingX`/`horiBearingY` are the
 *   **FreeType metric box** (float pixels). FontPacker stretches exactly this
 *   box over the square SDF content box, so it describes the box the payload was
 *   generated from. It is *not* modified by the fit, so the aspect ratio survives
 *   in `width`/`height`.
 *
 * For SVG-backed faces (`familyName == "SVG"`) both boxes are the SVG viewport
 * and the bearings are 0; the texture holds the whole viewport.
 *
 * Units: every field is in **pixels at `em = bitmapLogicalSize - bitmapPadding`**
 * for font input, and in SVG user units for SVG input. Version 3 and later store
 * `advanceX`/`advanceY` as float pixels. Versions 1 and 2 stored raw 26.6
 * integers (version 1 SVG faces stored plain pixels); the importer converts them
 * to float pixels, and the exporter re-encodes them when writing an older
 * container version. Version 5 adds the `glyphIndex`, linear advances, ink
 * bounding box and glyph name, which are in the same pixel/user unit space.
 */
struct StoredCharacter {
	/** @brief Whether this glyph entry contains usable metric and bitmap data. */
	bool valid = false;
	/** @brief Intended glyph box width in whole pixels; excludes padding. */
	std::uint32_t width = 0;
	/** @brief Intended glyph box height in whole pixels; excludes padding. */
	std::uint32_t height = 0;
	/** @brief Offset from the pen origin to the left edge of the box, in whole pixels. */
	std::int32_t bearingX = 0;
	/** @brief Offset from the baseline up to the top edge of the box, in whole pixels. */
	std::int32_t bearingY = 0;
	/** @brief Horizontal advance in float pixels (versions 1/2 are decoded from 26.6 on import). */
	float advanceX = 0.0f;
	/** @brief Vertical advance in float pixels (usually 0 for horizontal fonts). */
	float advanceY = 0.0f;
	/** @brief Metric-box width in float pixels; the box stretched onto the SDF square. */
	float metricWidth = 0.0f;
	/** @brief Metric-box height in float pixels; the box stretched onto the SDF square. */
	float metricHeight = 0.0f;
	/** @brief Horizontal offset of the metric box from the pen position, in float pixels. */
	float horiBearingX = 0.0f;
	/** @brief Vertical offset of the metric box from the baseline, in float pixels (positive = above). */
	float horiBearingY = 0.0f;
	/** @brief Horizontal advance in float pixels; normally equal to @ref advanceX. */
	float horiAdvance = 0.0f;
	/** @brief Vertical bearing X in float pixels; valid only when `hasVert` is true. */
	float vertBearingX = 0.0f;
	/** @brief Vertical bearing Y in float pixels; valid only when `hasVert` is true. */
	float vertBearingY = 0.0f;
	/** @brief Vertical advance in float pixels; valid only when `hasVert` is true. */
	float vertAdvance = 0.0f;
	/** @brief Version 5+: FreeType glyph index used to generate the tile (0 for SVG/unset). */
	std::uint32_t glyphIndex = 0;
	/** @brief Version 5+: unhinted linear horizontal advance in float pixels. */
	float linearHoriAdvance = 0.0f;
	/** @brief Version 5+: unhinted linear vertical advance in float pixels. */
	float linearVertAdvance = 0.0f;
	/** @brief Version 5+: ink bounding box minimum X, in face pixels (y up). */
	float inkMinX = 0.0f;
	/** @brief Version 5+: ink bounding box minimum Y, in face pixels (y up). */
	float inkMinY = 0.0f;
	/** @brief Version 5+: ink bounding box maximum X, in face pixels (y up). */
	float inkMaxX = 0.0f;
	/** @brief Version 5+: ink bounding box maximum Y, in face pixels (y up). */
	float inkMaxY = 0.0f;
	/** @brief Version 5+: glyph name from `FT_Get_Glyph_Name`; may be empty. */
	std::string glyphName;
	/** @brief Raw encoded SDF bitmap bytes using the parent font's imageFormat. */
	std::vector<std::byte> sdf;
};

/** @brief Complete FontPacker preprocessed font face payload. */
struct PreprocessedFontFace {
	/**
	 * @brief FontPacker binary format version written after the WODF magic.
	 *
	 * New faces are written as version 5. A loaded older face keeps its version.
	 * Version 1 is legacy: its four float metric fields hold outline bounds for
	 * outline/SVG glyphs, its SVG advances are plain pixels and its `bitmapSize`
	 * may be 0; regenerate the asset to obtain version 5.
	 */
	std::uint32_t version = FontFaceVersion;
	/** @brief UTF-8 font family name. */
	std::string familyName;
	/** @brief SDF channel layout. */
	SDFType type = SDFType::SDF;
	/** @brief Distance metric used to generate the SDF. */
	DistanceType distType = DistanceType::Manhattan;
	/**
	 * @brief Stored square size `S` of every glyph payload.
	 *
	 * Writers always write the real size. Only a historical version 1 file may
	 * contain `0`, which means "the stored images are `bitmapLogicalSize` x
	 * `bitmapLogicalSize`". Use @ref storedBitmapSize() instead of reading this
	 * field directly.
	 */
	std::uint32_t bitmapSize = 0;
	/**
	 * @brief Generation square size `L`; the padding is inside it.
	 *
	 * FontPacker generates each glyph at `internalProcessSize` and then
	 * downsamples to @ref bitmapSize (power-of-two halving plus a final resize),
	 * so this is the resolution the outlined glyph - and its padding - was
	 * scaled into.
	 */
	std::uint32_t bitmapLogicalSize = 0;
	/**
	 * @brief Padding `P` on all four sides, in pixels of the `L` grid.
	 *
	 * The padding is inside `L`, so the content box is `(L - 2P)^2`. It is baked
	 * into the SDF and shrinks with the downsample: the padding of the stored
	 * payload is `P_final = bitmapPadding * bitmapSize / bitmapLogicalSize`. The
	 * atlas must not add padding of its own, but the drawing quad must expand by
	 * `width * P / (L - 2P)` (see `LteTextLayout.hpp`).
	 */
	std::uint32_t bitmapPadding = 0;
	/** @brief Whether vertical layout metrics are available. */
	bool hasVert = false;
	/** @brief Null-terminated image format tag used by encoded glyph payloads. */
	ImageFormatTag imageFormat = { 'P', 'N', 'G', '\0', '\0', '\0', '\0', '\0' };
	/** @brief Scaled face ascender in pixels (SVG: viewport height in user units). */
	float ascender = 0.0f;
	/** @brief Scaled face descender in pixels (usually negative; 0 for SVG). */
	float descender = 0.0f;
	/** @brief Scaled baseline-to-baseline distance in pixels (SVG: viewport height). */
	float faceHeight = 0.0f;
	/** @brief Scaled maximum advance in pixels (SVG: viewport width). */
	float maxAdvance = 0.0f;
	/** @brief Original font design units per EM (SVG: viewport height). */
	std::uint32_t unitsPerEm = 0;
	/**
	 * @brief Version 2+: nominal encoded radius in X, in level-0 texels.
	 *
	 * This is `(samplesToCheckX / 2 or bitmapPadding) * S / L`, i.e. the search
	 * radius expressed in stored texels. Both generators normalise each image by
	 * its own observed maximum, so this is an upper bound for `screenPxRange`,
	 * not an exact per-glyph scale. Version 1 files have no such field; the
	 * importer reconstructs `bitmapPadding * S / L` in memory.
	 */
	float distanceRangeX = 0.0f;
	/** @brief Version 2+: nominal encoded radius in Y, in level-0 texels. */
	float distanceRangeY = 0.0f;
	/** @brief Version 2+: bitmask of @ref EncodingFlag values baked into the pixels. */
	std::uint32_t encodingFlags = 0;
	/** @brief Version 2+: baked midpoint divisor; only meaningful with @ref EncodingFlag::MidpointAdjusted. */
	float midpointAdjustment = 1.0f;
	/** @brief Sparse font kerning table keyed as first code point, second code point, offset. */
	KerningMap kerning;
	/**
	 * @brief Version 4+: raw OpenType shaping tables keyed by their 4-byte tag.
	 *
	 * Contains `cmap`, metrics, layout and variation tables (never outlines).
	 * Empty for SVG-backed faces and legacy files.
	 */
	OpenTypeTableMap openTypeTables;
	/** @brief Optional runtime ligature substitutions; empty means no substitution. */
	std::vector<LigatureRule> ligatures;
	/** @brief Stored glyph payloads keyed by Unicode code point. */
	std::unordered_map<std::uint32_t, StoredCharacter> glyphs;

	/** @brief Version 5+: face style name. */
	std::string styleName;
	/** @brief Version 5+: PostScript name. */
	std::string postScriptName;
	/** @brief Version 5+: FreeType `FT_STYLE_FLAG_*` bits. */
	std::uint32_t styleFlags = 0;
	/** @brief Version 5+: number of glyphs in the face. */
	std::uint32_t numGlyphs = 0;
	/** @brief Version 5+: FreeType `FT_FACE_FLAG_*` bits. */
	std::uint32_t faceFlags = 0;
	/** @brief Version 5+: OS/2 `usWeightClass` (400 regular; 0 when unavailable). */
	std::uint32_t weightClass = 0;
	/** @brief Version 5+: OS/2 `usWidthClass` (1-9; 0 when unavailable). */
	std::uint32_t widthClass = 0;
	/** @brief Version 5+: selected charmap platform ID. */
	std::uint32_t charmapPlatformId = 0;
	/** @brief Version 5+: selected charmap encoding ID. */
	std::uint32_t charmapEncodingId = 0;
	/** @brief Version 5+: selected FreeType `FT_Encoding` tag. */
	std::uint32_t charmapEncoding = 0;
	/** @brief Version 5+: font-wide bounding box minimum X. */
	float bboxMinX = 0.0f;
	/** @brief Version 5+: font-wide bounding box minimum Y (y up). */
	float bboxMinY = 0.0f;
	/** @brief Version 5+: font-wide bounding box maximum X. */
	float bboxMaxX = 0.0f;
	/** @brief Version 5+: font-wide bounding box maximum Y (y up). */
	float bboxMaxY = 0.0f;
	/** @brief Version 5+: underline centre line offset. */
	float underlinePosition = 0.0f;
	/** @brief Version 5+: underline thickness. */
	float underlineThickness = 0.0f;
	/** @brief Version 5+: face maximum horizontal advance. */
	float maxAdvanceWidth = 0.0f;
	/** @brief Version 5+: face maximum vertical advance. */
	float maxAdvanceHeight = 0.0f;
	/** @brief Version 5+: typographic x-height. */
	float xHeight = 0.0f;
	/** @brief Version 5+: typographic cap height. */
	float capHeight = 0.0f;
	/** @brief Version 5+: strikeout line offset. */
	float strikeoutPosition = 0.0f;
	/** @brief Version 5+: strikeout line thickness. */
	float strikeoutSize = 0.0f;
	/** @brief Version 5+: subscript em X size. */
	float subscriptXSize = 0.0f;
	/** @brief Version 5+: subscript em Y size. */
	float subscriptYSize = 0.0f;
	/** @brief Version 5+: subscript X offset. */
	float subscriptXOffset = 0.0f;
	/** @brief Version 5+: subscript Y offset. */
	float subscriptYOffset = 0.0f;
	/** @brief Version 5+: superscript em X size. */
	float superscriptXSize = 0.0f;
	/** @brief Version 5+: superscript em Y size. */
	float superscriptYSize = 0.0f;
	/** @brief Version 5+: superscript X offset. */
	float superscriptXOffset = 0.0f;
	/** @brief Version 5+: superscript Y offset. */
	float superscriptYOffset = 0.0f;
	/** @brief Version 5+: horizontal caret rise (slope). */
	float caretRise = 0.0f;
	/** @brief Version 5+: horizontal caret run. */
	float caretRun = 0.0f;
	/** @brief Version 5+: horizontal caret offset. */
	float caretOffset = 0.0f;
	/** @brief Version 5+: horizontal line gap. */
	float horizontalLineGap = 0.0f;
	/** @brief Version 5+: vertical line gap. */
	float verticalLineGap = 0.0f;
	/** @brief Version 5+: horizontal clipping ascent. */
	float horizontalClippingAscent = 0.0f;
	/** @brief Version 5+: horizontal clipping descent. */
	float horizontalClippingDescent = 0.0f;
	/** @brief Version 5+: vertical ascender. */
	float verticalAscender = 0.0f;
	/** @brief Version 5+: vertical descender. */
	float verticalDescender = 0.0f;
	/** @brief Version 5+: variable-font axes; empty for static fonts. */
	std::vector<VariationAxis> variationAxes;
	/** @brief Version 5+: variable-font named instances. */
	std::vector<NamedInstance> namedInstances;
	/** @brief Version 5+: localized `name` table entries. */
	std::vector<LocalizedName> localizedNames;
	/** @brief Version 5+: embedded bitmap strikes. */
	std::vector<BitmapStrike> bitmapStrikes;
	/** @brief Version 5+: sampled Type1/AFM track kerning. */
	std::vector<TrackKerningSample> trackKerning;
	/** @brief Version 5+: variation selector -> (base code point -> variation glyph index). */
	std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> variationSelectorGlyphs;
	/** @brief Version 5+: processed code point -> glyph index. */
	std::map<std::uint32_t, std::uint32_t> codePointToGlyphIndex;
	/** @brief Version 5+: glyph index -> processed code points that map to it. */
	std::map<std::uint32_t, std::vector<std::uint32_t>> glyphToCodePoints;
	/**
	 * @brief Version 5+: glyph-index-keyed payloads for glyphs without a code point.
	 *
	 * These are the GSUB ligature/alternate and extra glyphs added with a glyph
	 * range; they have no code point, so @ref findGlyph resolves them here first.
	 */
	std::map<std::uint32_t, StoredCharacter> glyphCharacters;

	/** @brief Resolves the stored square size, falling back to `L` for legacy version 1 files. */
	std::uint32_t storedBitmapSize() const { return bitmapSize ? bitmapSize : bitmapLogicalSize; }

	/** @brief Whether the face carries stored HarfBuzz OpenType tables (version 4+). */
	bool hasOpenTypeTables() const noexcept { return !openTypeTables.empty(); }

	/** @brief Whether the face carries version 5 glyph-index mappings. */
	bool hasGlyphIndexMappings() const noexcept
	{
		return !glyphCharacters.empty() || !glyphToCodePoints.empty() || !codePointToGlyphIndex.empty();
	}

	/** @brief Whether the face is a variable font: the version 5 axes are present. */
	[[nodiscard]] bool isVariableFont() const noexcept { return !variationAxes.empty(); }

	/**
	 * @brief Finds the variation axis with a 4-byte tag.
	 * @param tag Axis tag, e.g. `wght`.
	 * @return Pointer into @ref variationAxes, or null when the face has no such axis.
	 */
	[[nodiscard]] const VariationAxis* findVariationAxis(std::string_view tag) const noexcept
	{
		for (const VariationAxis& axis : variationAxes) {
			if (axis.tag == tag) {
				return &axis;
			}
		}
		return nullptr;
	}

	/**
	 * @brief Finds a named instance by its subfamily name.
	 * @param subfamilyName Exact `NamedInstance::subfamilyName`, e.g. `Bold`.
	 * @return Pointer into @ref namedInstances, or null when there is no such instance.
	 */
	[[nodiscard]] const NamedInstance* findNamedInstance(std::string_view subfamilyName) const noexcept
	{
		for (const NamedInstance& instance : namedInstances) {
			if (instance.subfamilyName == subfamilyName) {
				return &instance;
			}
		}
		return nullptr;
	}

	/**
	 * @brief The design-space settings of a named instance, one per axis it carries a coordinate for.
	 * @param instance Instance from @ref namedInstances; extra coordinates are ignored.
	 * @return One @ref VariationSetting per axis with a coordinate, in axis order.
	 *
	 * `NamedInstance::coordinates` is positional over @ref variationAxes, so the tags a shaper
	 * needs come from here. An instance whose coordinate list is shorter than the axis list
	 * yields the prefix it has.
	 */
	[[nodiscard]] std::vector<VariationSetting> instanceVariations(
			const NamedInstance& instance) const
	{
		std::vector<VariationSetting> settings;
		const std::size_t count = std::min(instance.coordinates.size(), variationAxes.size());
		settings.reserve(count);
		for (std::size_t index = 0; index < count; ++index) {
			settings.push_back(VariationSetting { variationAxes[index].tag,
				instance.coordinates[index] });
		}
		return settings;
	}

	/**
	 * @brief The design-space settings of the named instance called @p subfamilyName.
	 * @return The instance's settings, or an empty vector when it has no such instance.
	 */
	[[nodiscard]] std::vector<VariationSetting> namedInstanceVariations(
			std::string_view subfamilyName) const
	{
		const NamedInstance* instance = findNamedInstance(subfamilyName);
		return instance != nullptr ? instanceVariations(*instance) : std::vector<VariationSetting> {};
	}

	/**
	 * @brief Clamps a variation request to the face's axes: in-range values, unknown tags dropped.
	 * @param requested Settings a caller asked for; may name axes the face does not have.
	 * @return One setting per requested axis the face declares, its value clamped to
	 *         `[minValue, maxValue]`; a non-finite value becomes the axis default.
	 *
	 * This is what `Text::shapeText()` hands HarfBuzz, so a caller can pass whatever a UI
	 * produced without knowing the face. A static face has no axes and returns an empty vector:
	 * the request is ignored rather than an error.
	 */
	[[nodiscard]] std::vector<VariationSetting> clampedVariations(
			std::span<const VariationSetting> requested) const
	{
		std::vector<VariationSetting> settings;
		settings.reserve(requested.size());
		for (const VariationSetting& setting : requested) {
			const VariationAxis* axis = findVariationAxis(setting.tag);
			if (axis == nullptr) {
				continue;
			}
			const float low = std::min(axis->minValue, axis->maxValue);
			const float high = std::max(axis->minValue, axis->maxValue);
			const float value = std::isfinite(setting.value)
				? std::clamp(setting.value, low, high) : axis->defaultValue;
			settings.push_back(VariationSetting { axis->tag, value });
		}
		return settings;
	}

	/**
	 * @brief Finds the stored glyph for a glyph index.
	 *
	 * Checks @ref glyphCharacters first, then resolves through
	 * @ref glyphToCodePoints to the first matching @ref glyphs entry. Faces
	 * without the reverse map fall back to scanning `StoredCharacter::glyphIndex`.
	 * @param glyphIndex Glyph index to resolve.
	 * @return Pointer to the stored glyph, or null when it is not present.
	 */
	const StoredCharacter* findGlyph(std::uint32_t glyphIndex) const
	{
		const auto extra = glyphCharacters.find(glyphIndex);
		if (extra != glyphCharacters.end()) return &extra->second;
		const auto codePoints = glyphToCodePoints.find(glyphIndex);
		if (codePoints != glyphToCodePoints.end()) {
			for (const std::uint32_t codePoint : codePoints->second) {
				const auto found = glyphs.find(codePoint);
				if (found != glyphs.end()) return &found->second;
			}
		}
		if (glyphToCodePoints.empty()) {
			// Hand-built faces may set StoredCharacter::glyphIndex without
			// filling the reverse map.
			for (const auto& entry : glyphs) {
				if (entry.second.glyphIndex == glyphIndex) return &entry.second;
			}
		}
		return nullptr;
	}

	/**
	 * @brief Builds a HarfBuzz face from the stored OpenType tables.
	 *
	 * The returned face copies the table bytes, so it is independent of this
	 * object's lifetime. Callers own the result and release it with
	 * `hb_face_destroy`. Shape with `hb_font_create()` +
	 * `hb_ot_font_set_funcs()`; the text pipeline does this in
	 * `LteShaping.hpp`.
	 * @return A new `hb_face_t`, or null when no tables are stored.
	 */
	MH_LOTTE_API hb_face_t* createHarfBuzzFace() const;

	/** @brief Returns the effective em size the metrics are expressed in, or 0 when unknown. */
	std::uint32_t referenceEmSize() const
	{
		return bitmapLogicalSize > bitmapPadding ? bitmapLogicalSize - bitmapPadding : 0;
	}

	/** @brief Whether this face was generated from an SVG (FontPacker names those faces "SVG"). */
	bool isSvgBacked() const { return familyName == "SVG"; }

	/** @brief Whether the non-versioned 26.6 advance interpretation is the version 1 SVG exception. */
	bool hasLegacySvgAdvances() const { return version == 1 && isSvgBacked(); }

	/** @brief Returns whether a given @ref EncodingFlag bit is set (version 2+ files). */
	bool hasEncodingFlag(EncodingFlag flag) const
	{
		return (encodingFlags & static_cast<std::uint32_t>(flag)) != 0;
	}

	/** @brief Normalizes and stores an image codec name (trimmed, upper-case, max 7 characters). */
	void setImageFormat(std::string_view format) { setImageFormatTag(imageFormat, format); }

	/** @brief Returns the stored image codec name, without NUL padding. */
	std::string_view imageFormatName() const { return imageFormatTagName(imageFormat); }
};

/** @brief Short public alias for the only top-level record in the format. */
using FontFace = PreprocessedFontFace;

/**
 * @brief Big-endian Elv data stream type for FontPacker binary font files.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 */
template <Elv::Io::DeviceLike IoType = Elv::Io::Device>
using FontDataStream = Elv::Io::DataStream<Elv::Util::Endian::Big, IoType>;

/** @brief Internal helpers for FontPacker binary stream operators. */
namespace Detail {

/**
 * @brief Verifies a four-byte FontPacker container magic.
 * @param actual Magic read from the stream.
 * @param expected Magic required by the container.
 * @param container Human-readable container name for diagnostics.
 * @throws std::runtime_error if the magic does not match.
 */
inline void validateMagic(const std::array<char, 4>& actual, const std::array<char, 4>& expected, const char* container)
{
	if (actual != expected)
		throw std::runtime_error(std::string("Unsupported ") + container + " magic");
}

/**
 * @brief Verifies a FontPacker container version against the supported range.
 * @param version Version read from the stream.
 * @param minVersion Oldest supported version (inclusive).
 * @param maxVersion Newest supported version (inclusive).
 * @param container Human-readable container name for diagnostics.
 * @throws std::runtime_error if the version is unsupported.
 */
inline void validateVersion(std::uint32_t version, std::uint32_t minVersion, std::uint32_t maxVersion, const char* container)
{
	if (version < minVersion || version > maxVersion)
		throw std::runtime_error(std::string("Unsupported ") + container + " version");
}

/**
 * @brief Converts an STL container size to the format's uint32_t size field.
 * @param value STL container size.
 * @param field Human-readable field name used in overflow diagnostics.
 * @return Value narrowed to uint32_t.
 * @throws std::overflow_error if the value cannot fit in uint32_t.
 */
inline std::uint32_t checkedUint32Size(std::size_t value, const char* field)
{
	if (value > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
		throw std::overflow_error(std::string(field) + " exceeds the FontPacker uint32_t range");
	return static_cast<std::uint32_t>(value);
}

/**
 * @brief Converts a device tell position to the format's uint32_t offset field.
 * @param value Device position returned by tell().
 * @param field Human-readable field name used in overflow diagnostics.
 * @return Value narrowed to uint32_t.
 * @throws std::overflow_error if the value is negative or too large.
 */
inline std::uint32_t checkedFileOffset(long value, const char* field)
{
	if (value < 0 || static_cast<unsigned long long>(value) > std::numeric_limits<std::uint32_t>::max())
		throw std::overflow_error(std::string(field) + " exceeds the FontPacker uint32_t offset range");
	return static_cast<std::uint32_t>(value);
}

/**
 * @brief Converts a format offset to the platform seek type.
 * @param value FontPacker uint32_t offset.
 * @param field Human-readable field name used in overflow diagnostics.
 * @return Value widened to long for Elv::Io::Device::seek().
 * @throws std::overflow_error if the platform cannot represent the offset.
 */
inline long checkedSeekOffset(std::uint32_t value, const char* field)
{
	if (static_cast<unsigned long long>(value) > static_cast<unsigned long long>(std::numeric_limits<long>::max()))
		throw std::overflow_error(std::string(field) + " exceeds this platform's seek range");
	return static_cast<long>(value);
}

/**
 * @brief Seeks a device to an absolute offset or throws on failure.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param device Device to seek.
 * @param offset Absolute byte offset from the start of the file.
 * @param field Human-readable target name used in diagnostics.
 * @throws std::runtime_error if the seek fails.
 */
template <Elv::Io::DeviceLike IoType>
inline void seekAbsolute(IoType& device, long offset, const char* field)
{
	if (offset < 0 || device.seek(offset, Elv::Io::SeekOrigin::SET) != 0)
		throw std::runtime_error(std::string("Failed to seek to ") + field);
}

/**
 * @brief Decodes a version 1/2 raw 26.6 fixed-point advance into float pixels.
 * @param raw Raw integer stored by the container.
 * @return Advance in pixels.
 */
inline float decodeFixed26_6(std::uint32_t raw)
{
	return static_cast<float>(raw) / FixedPoint26_6;
}

/**
 * @brief Encodes a float pixel advance as a raw 26.6 fixed-point integer.
 * @param value Advance in pixels.
 * @return Rounded integer, matching FontPacker's `std::round(value * 64)`.
 */
inline std::uint32_t encodeFixed26_6(float value)
{
	if (!(value > 0.0f)) return 0;
	const double scaled = std::round(static_cast<double>(value) * static_cast<double>(FixedPoint26_6));
	if (scaled >= static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
		return std::numeric_limits<std::uint32_t>::max();
	return static_cast<std::uint32_t>(scaled);
}

/**
 * @brief Encodes a float pixel advance as the plain integer used by version 1 SVG faces.
 * @param value Advance in pixels.
 * @return Rounded integer.
 */
inline std::uint32_t encodePlainAdvance(float value)
{
	if (!(value > 0.0f)) return 0;
	const double rounded = std::round(static_cast<double>(value));
	if (rounded >= static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
		return std::numeric_limits<std::uint32_t>::max();
	return static_cast<std::uint32_t>(rounded);
}

/**
 * @brief Writes raw bytes with no length prefix.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param data Bytes to write.
 * @param size Number of bytes to write.
 * @param field Human-readable field name used in diagnostics.
 * @throws std::runtime_error if the device accepts fewer bytes than requested.
 */
template <Elv::Io::DeviceLike IoType>
inline void writeRawBytes(FontDataStream<IoType>& stream, const void* data, std::size_t size, const char* field)
{
	if (size == 0) return;
	if (stream.device.write(data, 1, size) != size)
		throw std::runtime_error(std::string("Failed to write ") + field);
}

/**
 * @brief Reads raw bytes with no length prefix.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param data Destination buffer.
 * @param size Number of bytes to read.
 * @param field Human-readable field name used in diagnostics.
 * @throws std::runtime_error if the device provides fewer bytes than requested.
 */
template <Elv::Io::DeviceLike IoType>
inline void readRawBytes(FontDataStream<IoType>& stream, void* data, std::size_t size, const char* field)
{
	if (size == 0) return;
	if (stream.device.read(data, 1, size) != size)
		throw std::runtime_error(std::string("Failed to read ") + field);
}

} // namespace Detail

/**
 * @brief Writes an SDFType enumeration as its uint8_t binary value.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Enumeration value to write.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator<<(FontDataStream<IoType>& left, SDFType right)
{
	return left << static_cast<std::uint8_t>(right);
}

/**
 * @brief Reads an SDFType enumeration from its uint8_t binary value.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination enumeration value.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator>>(FontDataStream<IoType>& left, SDFType& right)
{
	std::uint8_t value = 0;
	left >> value;
	right = static_cast<SDFType>(value);
	return left;
}

/**
 * @brief Writes a DistanceType enumeration as its uint8_t binary value.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Enumeration value to write.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator<<(FontDataStream<IoType>& left, DistanceType right)
{
	return left << static_cast<std::uint8_t>(right);
}

/**
 * @brief Reads a DistanceType enumeration from its uint8_t binary value.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination enumeration value.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator>>(FontDataStream<IoType>& left, DistanceType& right)
{
	std::uint8_t value = 0;
	left >> value;
	right = static_cast<DistanceType>(value);
	return left;
}

/**
 * @brief Writes one glyph table-of-contents entry.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right TOC entry to write.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator<<(FontDataStream<IoType>& left, const GlyphTOCEntry& right)
{
	return left << right.codePoint << right.offset;
}

/**
 * @brief Reads one glyph table-of-contents entry.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination TOC entry.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator>>(FontDataStream<IoType>& left, GlyphTOCEntry& right)
{
	return left >> right.codePoint >> right.offset;
}

/**
 * @brief Writes a stored glyph payload in a specific container version.
 *
 * The layout changes by version: versions 1 and 2 encode the advances as raw
 * 26.6 fixed-point integers (version 1 SVG faces as plain pixels), version 3
 * writes them as float pixels, version 4 is identical to version 3, and version
 * 5 inserts the extended block (`glyphIndex`, linear advances, ink bounds and
 * the length-prefixed glyph name) before the SDF payload.
 *
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Glyph payload to write.
 * @param version Container version that governs the record layout.
 * @param legacySvgAdvances Whether this is a version 1 SVG-backed face.
 */
template <Elv::Io::DeviceLike IoType>
inline void writeStoredCharacter(FontDataStream<IoType>& left, const StoredCharacter& right,
								 std::uint32_t version, bool legacySvgAdvances = false)
{
	left << right.valid;
	if (!right.valid)
		return;

	left << right.width << right.height << right.bearingX << right.bearingY;
	if (version >= FontFaceFloatAdvanceVersion) {
		left << right.advanceX << right.advanceY;
	} else if (legacySvgAdvances) {
		left << Detail::encodePlainAdvance(right.advanceX) << Detail::encodePlainAdvance(right.advanceY);
	} else {
		left << Detail::encodeFixed26_6(right.advanceX) << Detail::encodeFixed26_6(right.advanceY);
	}
	left << right.metricWidth << right.metricHeight
		 << right.horiBearingX << right.horiBearingY << right.horiAdvance
		 << right.vertBearingX << right.vertBearingY << right.vertAdvance;
	if (version >= FontFaceExtendedGlyphVersion) {
		left << right.glyphIndex << right.linearHoriAdvance << right.linearVertAdvance
			 << right.inkMinX << right.inkMinY << right.inkMaxX << right.inkMaxY
			 << right.glyphName;
	}
	Detail::checkedUint32Size(right.sdf.size(), "sdf length");
	left << right.sdf;
}

/**
 * @brief Reads a stored glyph payload written in a specific container version.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination glyph payload.
 * @param version Container version that governs the advance encoding.
 * @param legacySvgAdvances Whether this is a version 1 SVG-backed face.
 */
template <Elv::Io::DeviceLike IoType>
inline void readStoredCharacter(FontDataStream<IoType>& left, StoredCharacter& right,
								std::uint32_t version, bool legacySvgAdvances = false)
{
	StoredCharacter decoded;
	left >> decoded.valid;
	if (decoded.valid) {
		left >> decoded.width >> decoded.height >> decoded.bearingX >> decoded.bearingY;
		if (version >= FontFaceFloatAdvanceVersion) {
			left >> decoded.advanceX >> decoded.advanceY;
		} else {
			std::uint32_t rawX = 0;
			std::uint32_t rawY = 0;
			left >> rawX >> rawY;
			if (legacySvgAdvances) {
				decoded.advanceX = static_cast<float>(rawX);
				decoded.advanceY = static_cast<float>(rawY);
			} else {
				decoded.advanceX = Detail::decodeFixed26_6(rawX);
				decoded.advanceY = Detail::decodeFixed26_6(rawY);
			}
		}
		left >> decoded.metricWidth >> decoded.metricHeight
			 >> decoded.horiBearingX >> decoded.horiBearingY >> decoded.horiAdvance
			 >> decoded.vertBearingX >> decoded.vertBearingY >> decoded.vertAdvance;
		if (version >= FontFaceExtendedGlyphVersion) {
			left >> decoded.glyphIndex >> decoded.linearHoriAdvance >> decoded.linearVertAdvance
				 >> decoded.inkMinX >> decoded.inkMinY >> decoded.inkMaxX >> decoded.inkMaxY
				 >> decoded.glyphName;
		}
		left >> decoded.sdf;
	}
	right = std::move(decoded);
}

/**
 * @brief Writes a stored glyph payload in the current container version.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Glyph payload to write.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator<<(FontDataStream<IoType>& left, const StoredCharacter& right)
{
	writeStoredCharacter(left, right, FontFaceVersion, false);
	return left;
}

/**
 * @brief Reads a stored glyph payload written in the current container version.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination glyph payload.
 * @return Reference to the stream.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator>>(FontDataStream<IoType>& left, StoredCharacter& right)
{
	readStoredCharacter(left, right, FontFaceVersion, false);
	return left;
}

/** @brief Internal helpers for the version 5 blocks of a font face. */
namespace Detail {

/**
 * @brief Writes the version 5 face metadata / typographic header.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param face Face whose version 5 fields are written.
 * @throws std::runtime_error if a variation-axis tag is not exactly four bytes.
 */
template <Elv::Io::DeviceLike IoType>
inline void writeV5Header(FontDataStream<IoType>& stream, const PreprocessedFontFace& face)
{
	stream << face.styleName << face.postScriptName
		   << face.styleFlags << face.numGlyphs << face.faceFlags
		   << face.weightClass << face.widthClass
		   << face.charmapPlatformId << face.charmapEncodingId << face.charmapEncoding
		   << face.bboxMinX << face.bboxMinY << face.bboxMaxX << face.bboxMaxY
		   << face.underlinePosition << face.underlineThickness
		   << face.maxAdvanceWidth << face.maxAdvanceHeight
		   << face.xHeight << face.capHeight
		   << face.strikeoutPosition << face.strikeoutSize
		   << face.subscriptXSize << face.subscriptYSize << face.subscriptXOffset << face.subscriptYOffset
		   << face.superscriptXSize << face.superscriptYSize << face.superscriptXOffset << face.superscriptYOffset
		   << face.caretRise << face.caretRun << face.caretOffset
		   << face.horizontalLineGap << face.verticalLineGap
		   << face.horizontalClippingAscent << face.horizontalClippingDescent
		   << face.verticalAscender << face.verticalDescender;

	stream << checkedUint32Size(face.variationAxes.size(), "variation axis count");
	for (const VariationAxis& axis : face.variationAxes) {
		if (axis.tag.size() != 4)
			throw std::runtime_error("Variation axis tags must be exactly 4 bytes.");
		writeRawBytes(stream, axis.tag.data(), 4, "variation axis tag");
		stream << axis.minValue << axis.defaultValue << axis.maxValue << axis.flags << axis.name;
	}

	stream << checkedUint32Size(face.namedInstances.size(), "named instance count");
	for (const NamedInstance& instance : face.namedInstances) {
		stream << instance.subfamilyName << instance.postScriptName << instance.coordinates;
	}

	stream << checkedUint32Size(face.localizedNames.size(), "localized name count");
	for (const LocalizedName& name : face.localizedNames) {
		stream << name.nameId << name.language << name.text;
	}

	stream << checkedUint32Size(face.bitmapStrikes.size(), "bitmap strike count");
	for (const BitmapStrike& strike : face.bitmapStrikes) {
		stream << strike.xPpem << strike.yPpem << strike.width << strike.height << strike.size;
	}

	stream << checkedUint32Size(face.trackKerning.size(), "track kerning count");
	for (const TrackKerningSample& sample : face.trackKerning) {
		stream << sample.degree << sample.kerning;
	}

	stream << checkedUint32Size(face.variationSelectorGlyphs.size(), "variation selector count");
	for (const auto& selector : face.variationSelectorGlyphs) {
		stream << selector.first << selector.second;
	}
}

/**
 * @brief Reads the version 5 face metadata / typographic header.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param face Destination face.
 * @throws std::runtime_error if a variation-axis tag is truncated.
 */
template <Elv::Io::DeviceLike IoType>
inline void readV5Header(FontDataStream<IoType>& stream, PreprocessedFontFace& face)
{
	stream >> face.styleName >> face.postScriptName
		   >> face.styleFlags >> face.numGlyphs >> face.faceFlags
		   >> face.weightClass >> face.widthClass
		   >> face.charmapPlatformId >> face.charmapEncodingId >> face.charmapEncoding
		   >> face.bboxMinX >> face.bboxMinY >> face.bboxMaxX >> face.bboxMaxY
		   >> face.underlinePosition >> face.underlineThickness
		   >> face.maxAdvanceWidth >> face.maxAdvanceHeight
		   >> face.xHeight >> face.capHeight
		   >> face.strikeoutPosition >> face.strikeoutSize
		   >> face.subscriptXSize >> face.subscriptYSize >> face.subscriptXOffset >> face.subscriptYOffset
		   >> face.superscriptXSize >> face.superscriptYSize >> face.superscriptXOffset >> face.superscriptYOffset
		   >> face.caretRise >> face.caretRun >> face.caretOffset
		   >> face.horizontalLineGap >> face.verticalLineGap
		   >> face.horizontalClippingAscent >> face.horizontalClippingDescent
		   >> face.verticalAscender >> face.verticalDescender;

	std::uint32_t axisCount = 0;
	stream >> axisCount;
	face.variationAxes.reserve(axisCount);
	for (std::uint32_t i = 0; i < axisCount; ++i) {
		VariationAxis axis;
		char tag[4] = {};
		readRawBytes(stream, tag, 4, "variation axis tag");
		axis.tag.assign(tag, 4);
		stream >> axis.minValue >> axis.defaultValue >> axis.maxValue >> axis.flags >> axis.name;
		face.variationAxes.push_back(std::move(axis));
	}

	std::uint32_t instanceCount = 0;
	stream >> instanceCount;
	face.namedInstances.reserve(instanceCount);
	for (std::uint32_t i = 0; i < instanceCount; ++i) {
		NamedInstance instance;
		stream >> instance.subfamilyName >> instance.postScriptName;
		std::uint32_t coordinateCount = 0;
		stream >> coordinateCount;
		instance.coordinates.reserve(coordinateCount);
		for (std::uint32_t j = 0; j < coordinateCount; ++j) {
			float coordinate = 0.0f;
			stream >> coordinate;
			instance.coordinates.push_back(coordinate);
		}
		face.namedInstances.push_back(std::move(instance));
	}

	std::uint32_t nameCount = 0;
	stream >> nameCount;
	face.localizedNames.reserve(nameCount);
	for (std::uint32_t i = 0; i < nameCount; ++i) {
		LocalizedName name;
		stream >> name.nameId >> name.language >> name.text;
		face.localizedNames.push_back(std::move(name));
	}

	std::uint32_t strikeCount = 0;
	stream >> strikeCount;
	face.bitmapStrikes.reserve(strikeCount);
	for (std::uint32_t i = 0; i < strikeCount; ++i) {
		BitmapStrike strike;
		stream >> strike.xPpem >> strike.yPpem >> strike.width >> strike.height >> strike.size;
		face.bitmapStrikes.push_back(strike);
	}

	std::uint32_t trackCount = 0;
	stream >> trackCount;
	face.trackKerning.reserve(trackCount);
	for (std::uint32_t i = 0; i < trackCount; ++i) {
		TrackKerningSample sample;
		stream >> sample.degree >> sample.kerning;
		face.trackKerning.push_back(sample);
	}

	std::uint32_t selectorCount = 0;
	stream >> selectorCount;
	for (std::uint32_t i = 0; i < selectorCount; ++i) {
		std::uint32_t selector = 0;
		std::uint32_t mappingCount = 0;
		stream >> selector >> mappingCount;
		std::map<std::uint32_t, std::uint32_t> mappings;
		for (std::uint32_t j = 0; j < mappingCount; ++j) {
			std::uint32_t base = 0;
			std::uint32_t glyph = 0;
			stream >> base >> glyph;
			mappings.emplace(base, glyph);
		}
		face.variationSelectorGlyphs.emplace(selector, std::move(mappings));
	}
}

/**
 * @brief Writes the version 5 glyph-index mappings and glyph-indexed payloads.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param face Face whose version 5 index data is written.
 * @param version Container version that governs the inline glyph payloads.
 */
template <Elv::Io::DeviceLike IoType>
inline void writeV5IndexData(FontDataStream<IoType>& stream, const PreprocessedFontFace& face,
							 std::uint32_t version)
{
	stream << face.codePointToGlyphIndex;
	stream << face.glyphToCodePoints;
	stream << checkedUint32Size(face.glyphCharacters.size(), "glyph character count");
	for (const auto& entry : face.glyphCharacters) {
		stream << entry.first;
		writeStoredCharacter(stream, entry.second, version, false);
	}
}

/**
 * @brief Reads the version 5 glyph-index mappings and glyph-indexed payloads.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param stream Big-endian FontPacker data stream.
 * @param face Destination face.
 * @param version Container version that governs the inline glyph payloads.
 */
template <Elv::Io::DeviceLike IoType>
inline void readV5IndexData(FontDataStream<IoType>& stream, PreprocessedFontFace& face,
							std::uint32_t version)
{
	stream >> face.codePointToGlyphIndex;
	stream >> face.glyphToCodePoints;
	std::uint32_t glyphCharacterCount = 0;
	stream >> glyphCharacterCount;
	for (std::uint32_t i = 0; i < glyphCharacterCount; ++i) {
		std::uint32_t glyphIndex = 0;
		stream >> glyphIndex;
		StoredCharacter character;
		readStoredCharacter(stream, character, version, false);
		face.glyphCharacters.emplace(glyphIndex, std::move(character));
	}
}

} // namespace Detail

/**
 * @brief Writes a complete FontPacker preprocessed font face.
 * @details The exporter writes placeholder TOC entries, writes kerning and
 * glyph payloads, then seeks back to patch absolute glyph offsets into the TOC.
 * Glyphs and kerning pairs are written in ascending code-point order, so the
 * output is byte-deterministic and matches FontPacker's `QMap` ordering.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Font face to write.
 * @return Reference to the stream.
 * @throws std::overflow_error if a count or offset cannot fit the binary format.
 * @throws std::runtime_error if the version is unsupported or required seeking fails.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator<<(FontDataStream<IoType>& left, const PreprocessedFontFace& right)
{
	Detail::validateVersion(right.version, FontFaceMinVersion, FontFaceVersion, "PreprocessedFontFace");

	left
		<< FontFaceMagic
		<< right.version
		<< right.familyName
		<< right.type
		<< right.distType
		<< right.storedBitmapSize()
		<< right.bitmapLogicalSize
		<< right.bitmapPadding
		<< right.hasVert;
	// The tag is fixed-width and must be NUL-terminated; the last byte is reserved.
	ImageFormatTag imageFormat = right.imageFormat;
	imageFormat.back() = '\0';
	left << imageFormat
		<< right.ascender
		<< right.descender
		<< right.faceHeight
		<< right.maxAdvance
		<< right.unitsPerEm;
	if (right.version >= 2) {
		const float midpoint = right.hasEncodingFlag(EncodingFlag::MidpointAdjusted)
							 ? right.midpointAdjustment : 1.0f;
		left << right.distanceRangeX << right.distanceRangeY
			 << right.encodingFlags << midpoint;
	}
	if (right.version >= FontFaceExtendedGlyphVersion) {
		Detail::writeV5Header(left, right);
	}
	if (right.version >= FontFaceOpenTypeTableVersion) {
		left << Detail::checkedUint32Size(right.openTypeTables.size(), "OpenType table count");
		for (const auto& table : right.openTypeTables) {
			if (table.first.size() != 4)
				throw std::runtime_error("OpenType table tags must be exactly 4 bytes.");
			Detail::writeRawBytes(left, table.first.data(), 4, "OpenType table tag");
			left << Detail::checkedUint32Size(table.second.size(), "OpenType table length");
			Detail::writeRawBytes(left, table.second.data(), table.second.size(), "OpenType table data");
		}
	}

	const std::uint32_t charCount = Detail::checkedUint32Size(right.glyphs.size(), "glyph count");
	std::vector<GlyphTOCEntry> placeholders(charCount);

	const long tocPosition = left.device.tell();
	left << placeholders;

	// Order both maps so the file does not depend on hash iteration order.
	std::map<std::uint32_t, std::map<std::uint32_t, glm::fvec2>> orderedKerning;
	for (const auto& first : right.kerning) {
		for (const auto& second : first.second)
			orderedKerning[first.first][second.first] = second.second;
	}
	left << orderedKerning;
	if (right.version >= FontFaceExtendedGlyphVersion) {
		Detail::writeV5IndexData(left, right, right.version);
	}

	std::vector<std::uint32_t> codePoints;
	codePoints.reserve(right.glyphs.size());
	for (const auto& glyph : right.glyphs)
		codePoints.push_back(glyph.first);
	std::sort(codePoints.begin(), codePoints.end());

	const bool legacySvgAdvances = right.hasLegacySvgAdvances();
	std::vector<GlyphTOCEntry> toc;
	toc.reserve(codePoints.size());
	for (const std::uint32_t codePoint : codePoints) {
		toc.push_back({ codePoint, Detail::checkedFileOffset(left.device.tell(), "glyph offset") });
		writeStoredCharacter(left, right.glyphs.at(codePoint), right.version, legacySvgAdvances);
	}

	const long endPosition = left.device.tell();
	Detail::seekAbsolute(left.device, tocPosition, "glyph table of contents");
	left << toc;
	Detail::seekAbsolute(left.device, endPosition, "end of font face");
	return left;
}

/**
 * @brief Reads a complete FontPacker preprocessed font face.
 * @details The importer reads the header, the version 5 metadata block, the
 * version 4 OpenType tables, the TOC, kerning and the version 5 index data, then
 * seeks to each absolute glyph offset to import stored glyph payloads. Versions
 * 1-5 are accepted; version 1 files get the nominal distance ranges
 * reconstructed in memory, and versions 1/2 advances are converted from 26.6 to
 * float pixels.
 * @tparam IoType Elv device-like type wrapped by the DataStream.
 * @param left Big-endian FontPacker data stream.
 * @param right Destination font face.
 * @return Reference to the stream.
 * @throws std::overflow_error if an offset cannot be represented for seeking.
 * @throws std::runtime_error if the magic/version is unsupported or required seeking fails.
 */
template <Elv::Io::DeviceLike IoType>
inline FontDataStream<IoType>& operator>>(FontDataStream<IoType>& left, PreprocessedFontFace& right)
{
	std::array<char, 4> magic {};
	PreprocessedFontFace decoded;
	left
		>> magic
		>> decoded.version;
	Detail::validateMagic(magic, FontFaceMagic, "PreprocessedFontFace");
	Detail::validateVersion(decoded.version, FontFaceMinVersion, FontFaceVersion, "PreprocessedFontFace");

	left
		>> decoded.familyName
		>> decoded.type
		>> decoded.distType
		>> decoded.bitmapSize
		>> decoded.bitmapLogicalSize
		>> decoded.bitmapPadding
		>> decoded.hasVert
		>> decoded.imageFormat
		>> decoded.ascender
		>> decoded.descender
		>> decoded.faceHeight
		>> decoded.maxAdvance
		>> decoded.unitsPerEm;
	// FontPacker's reader forces the last byte of the fixed-width tag to NUL.
	decoded.imageFormat.back() = '\0';
	if (decoded.version >= 2) {
		left >> decoded.distanceRangeX >> decoded.distanceRangeY
			 >> decoded.encodingFlags >> decoded.midpointAdjustment;
	} else {
		// Version 1 did not store the ranges or the baked transforms.
		decoded.encodingFlags = 0;
		decoded.midpointAdjustment = 1.0f;
		if (decoded.bitmapLogicalSize > 0) {
			const float storedSize = static_cast<float>(decoded.storedBitmapSize());
			const float nominal = static_cast<float>(decoded.bitmapPadding) * storedSize
								  / static_cast<float>(decoded.bitmapLogicalSize);
			decoded.distanceRangeX = nominal;
			decoded.distanceRangeY = nominal;
		}
	}
	if (decoded.version >= FontFaceExtendedGlyphVersion) {
		Detail::readV5Header(left, decoded);
	}
	if (decoded.version >= FontFaceOpenTypeTableVersion) {
		std::uint32_t tableCount = 0;
		left >> tableCount;
		for (std::uint32_t i = 0; i < tableCount; ++i) {
			char tag[4] = {};
			Detail::readRawBytes(left, tag, 4, "OpenType table tag");
			std::uint32_t tableSize = 0;
			left >> tableSize;
			if (tableSize > static_cast<std::uint32_t>(std::numeric_limits<int>::max()))
				throw std::runtime_error("OpenType table is too large to load.");
			std::vector<std::byte> contents(tableSize);
			Detail::readRawBytes(left, contents.data(), contents.size(), "OpenType table data");
			if (tableSize != 0)
				decoded.openTypeTables.emplace(std::string(tag, 4), std::move(contents));
		}
	}

	std::vector<GlyphTOCEntry> toc;
	left >> toc;

	left >> decoded.kerning;
	if (decoded.version >= FontFaceExtendedGlyphVersion) {
		Detail::readV5IndexData(left, decoded, decoded.version);
	}

	const bool legacySvgAdvances = decoded.hasLegacySvgAdvances();
	decoded.glyphs.reserve(toc.size());
	long endPosition = left.device.tell();
	for (const GlyphTOCEntry& entry : toc) {
		Detail::seekAbsolute(left.device, Detail::checkedSeekOffset(entry.offset, "glyph offset"), "glyph data");
		StoredCharacter character;
		readStoredCharacter(left, character, decoded.version, legacySvgAdvances);
		endPosition = std::max(endPosition, left.device.tell());
		decoded.glyphs.emplace(entry.codePoint, std::move(character));
	}

	Detail::seekAbsolute(left.device, endPosition, "end of font face");
	right = std::move(decoded);
	return left;
}

} // namespace Text
} // namespace Lotte

#endif // LTEFONTFACE_HPP
