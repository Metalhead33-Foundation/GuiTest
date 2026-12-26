/**
 * @file LteShaping.cpp
 * @brief Implementation of the HarfBuzz shaping helper.
 */
#include <Lotte/Text/LteShaping.hpp>
#include <harfbuzz/hb-ot.h>
#include <harfbuzz/hb.h>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Text {

std::vector<hb_variation_t> harfBuzzVariations(const PreprocessedFontFace& face,
		std::span<const VariationSetting> variations)
{
	std::vector<hb_variation_t> values;
	const std::vector<VariationSetting> settings = face.clampedVariations(variations);
	values.reserve(settings.size());
	for (const VariationSetting& setting : settings) {
		if (setting.tag.size() != 4) {
			continue;
		}
		hb_variation_t value {};
		value.tag = HB_TAG(setting.tag[0], setting.tag[1], setting.tag[2], setting.tag[3]);
		value.value = setting.value;
		values.push_back(value);
	}
	return values;
}

std::vector<ShapedGlyph> shapeTextInContext(const PreprocessedFontFace& face,
										   std::u32string_view fullText,
										   std::size_t itemOffset,
										   std::size_t itemLength,
										   float referencePixelSize,
										   TextDirection direction,
										   std::string_view language,
										   std::span<const VariationSetting> variations)
{
	std::vector<ShapedGlyph> result;
	if (itemOffset >= fullText.size() || !face.hasOpenTypeTables() || !(referencePixelSize > 0.0f)) {
		return result;
	}
	itemLength = std::min(itemLength, fullText.size() - itemOffset);
	if (itemLength == 0) {
		return result;
	}

	hb_face_t* hbFace = face.createHarfBuzzFace();
	if (hbFace == nullptr) {
		return result;
	}
	hb_font_t* font = hb_font_create(hbFace);
	if (font == nullptr) {
		hb_face_destroy(hbFace);
		return result;
	}
	hb_ot_font_set_funcs(font);
	// Variable-font coordinates: the face clamps each value to its axis range and drops the tags
	// it does not declare, so a static face and a request for an unknown axis both leave HarfBuzz
	// at the default instance. `hb_font_set_variations` takes user-space values, the same space
	// `VariationAxis::defaultValue` and `NamedInstance::coordinates` use.
	const std::vector<hb_variation_t> hbValues = harfBuzzVariations(face, variations);
	if (!hbValues.empty()) {
		hb_font_set_variations(font, hbValues.data(),
							   static_cast<unsigned int>(hbValues.size()));
	}
	const int scale = std::max(1, static_cast<int>(std::lround(referencePixelSize * 64.0f)));
	hb_font_set_scale(font, scale, scale);

	hb_buffer_t* buffer = hb_buffer_create();
	if (buffer == nullptr) {
		hb_font_destroy(font);
		hb_face_destroy(hbFace);
		return result;
	}

	static_assert(sizeof(char32_t) == sizeof(hb_codepoint_t));
	const hb_codepoint_t* codePoints = reinterpret_cast<const hb_codepoint_t*>(fullText.data());
	hb_buffer_add_utf32(buffer, codePoints, static_cast<int>(fullText.size()),
						static_cast<unsigned int>(itemOffset),
						static_cast<int>(itemLength));
	if (direction == TextDirection::LeftToRight) {
		hb_buffer_set_direction(buffer, HB_DIRECTION_LTR);
	} else if (direction == TextDirection::RightToLeft) {
		hb_buffer_set_direction(buffer, HB_DIRECTION_RTL);
	}
	hb_buffer_guess_segment_properties(buffer);
	if (!language.empty()) {
		hb_buffer_set_language(buffer,
			hb_language_from_string(language.data(), static_cast<int>(language.size())));
	}

	hb_shape(font, buffer, nullptr, 0);

	unsigned int count = 0;
	const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
	const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
	if (infos != nullptr && positions != nullptr) {
		result.reserve(count);
		for (unsigned int index = 0; index < count; ++index) {
			ShapedGlyph glyph;
			glyph.glyphIndex = static_cast<std::uint32_t>(infos[index].codepoint);
			const std::uint32_t rawCluster = static_cast<std::uint32_t>(infos[index].cluster);
			glyph.cluster = rawCluster >= itemOffset
				? static_cast<std::uint32_t>(rawCluster - itemOffset)
				: 0u;
			glyph.codePoint = rawCluster < fullText.size()
				? fullText[rawCluster]
				: char32_t(0);
			glyph.xOffset = static_cast<float>(positions[index].x_offset) / 64.0f;
			glyph.yOffset = static_cast<float>(positions[index].y_offset) / 64.0f;
			glyph.xAdvance = static_cast<float>(positions[index].x_advance) / 64.0f;
			glyph.yAdvance = static_cast<float>(positions[index].y_advance) / 64.0f;
			result.push_back(glyph);
		}
	}

	hb_buffer_destroy(buffer);
	hb_font_destroy(font);
	hb_face_destroy(hbFace);
	return result;
}

std::vector<ShapedGlyph> shapeText(const PreprocessedFontFace& face, std::u32string_view text,
								   float referencePixelSize, TextDirection direction,
								   std::string_view language,
								   std::span<const VariationSetting> variations)
{
	return shapeTextInContext(face, text, 0, text.size(), referencePixelSize, direction,
							  language, variations);
}

} // namespace Text
} // namespace Lotte
