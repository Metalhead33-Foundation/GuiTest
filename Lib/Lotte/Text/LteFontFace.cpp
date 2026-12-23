/**
 * @file LteFontFace.cpp
 * @brief HarfBuzz face construction from the OpenType tables stored in a WODF face.
 *
 * Version 4 and later `WODF` containers carry the shaping tables (`cmap`,
 * `hmtx`, `GSUB`, `GPOS`, ...) so a consumer can rebuild a HarfBuzz face without
 * the original font file. This is the exact recipe BINARY_FORMAT.md prescribes:
 * `hb_face_builder_create()` plus `hb_face_builder_add_table()` over a duplicated
 * blob, which makes the face independent of the container's lifetime.
 */
#include <Lotte/Text/LteFontFace.hpp>
#include <harfbuzz/hb.h>

namespace Lotte {
namespace Text {

namespace {

/** @brief Converts a 4-byte OpenType tag to the HarfBuzz integer tag. */
hb_tag_t toHarfbuzzTag(const std::string& tag)
{
	return HB_TAG(static_cast<unsigned char>(tag[0]),
				  static_cast<unsigned char>(tag[1]),
				  static_cast<unsigned char>(tag[2]),
				  static_cast<unsigned char>(tag[3]));
}

} // namespace

hb_face_t* PreprocessedFontFace::createHarfBuzzFace() const
{
	if (openTypeTables.empty()) {
		return nullptr;
	}
	hb_face_t* face = hb_face_builder_create();
	if (face == nullptr) {
		return nullptr;
	}
	unsigned int added = 0;
	for (const auto& entry : openTypeTables) {
		if (entry.first.size() != 4 || entry.second.empty()) {
			continue;
		}
		hb_blob_t* blob = hb_blob_create(
			reinterpret_cast<const char*>(entry.second.data()),
			static_cast<unsigned int>(entry.second.size()),
			HB_MEMORY_MODE_DUPLICATE, nullptr, nullptr);
		if (blob == nullptr) {
			continue;
		}
		hb_face_builder_add_table(face, toHarfbuzzTag(entry.first), blob);
		hb_blob_destroy(blob);
		++added;
	}
	if (added == 0) {
		hb_face_destroy(face);
		return nullptr;
	}
	return face;
}

} // namespace Text
} // namespace Lotte
