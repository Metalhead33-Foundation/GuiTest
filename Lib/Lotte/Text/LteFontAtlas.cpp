#include "LteFontAtlas.hpp"
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace Lotte {
namespace Text {

namespace {

/**
 * @brief Decodes one stored glyph payload into tightly packed RGBA8.
 * @param face Face that names the payload's codec.
 * @param bytes Encoded payload of one glyph.
 * @return The decoded glyph tile.
 *
 * The decode itself is `Gfx::decodeImagePayload`, shared with the icon payload reader: a
 * `.wodf` glyph and a `.wodi` level are the same kind of encoded image, so the two must not
 * each own a copy of the format dispatch.
 */
Gfx::Rgba8Image decodePayload(const PreprocessedFontFace& face, const std::vector<std::byte>& bytes)
{
	if (bytes.empty()) {
		throw std::runtime_error("the glyph has an empty SDF payload");
	}
	const std::span<const std::byte> span(bytes.data(), bytes.size());
	return Gfx::decodeImagePayload(span, face.imageFormatName());
}

/** @brief Builds the atlas key for a code point (low 32 bits) or glyph index (bit 32 set). */
std::uint64_t glyphKey(bool indexed, std::uint32_t id) noexcept
{
	return (indexed ? (std::uint64_t(1) << 32) : std::uint64_t(0)) | std::uint64_t(id);
}

} // namespace

FontAtlas::FontAtlas(Gfx::ResourceFactory& factory, std::shared_ptr<const PreprocessedFontFace> face,
					 FontAtlasSettings settings)
	: factory_(&factory), face_(std::move(face)), settings_(settings)
{
	if (!face_) {
		throw std::invalid_argument("FontAtlas: the font face is null");
	}
	if (settings_.pageWidth == 0 || settings_.pageHeight == 0) {
		throw std::invalid_argument("FontAtlas: zero page extents");
	}
	tileSize_ = face_->storedBitmapSize();
	if (tileSize_ == 0) {
		throw std::invalid_argument("FontAtlas: the face has no stored tile size");
	}
	cellSize_ = tileSize_ + 2u * std::uint32_t(settings_.gutter);
	if (cellSize_ > settings_.pageWidth || cellSize_ > settings_.pageHeight) {
		throw std::invalid_argument("FontAtlas: a tile does not fit on a page");
	}
}

FontAtlas::~FontAtlas() = default;

void FontAtlas::touchPage(std::uint32_t page) const noexcept
{
	if (page >= pages_.size()) {
		return;
	}
	pages_[page].lastUsedTick = ++useCounter_;
	pages_[page].lastFrameUsed = frameIndex_;
}

std::optional<std::uint32_t> FontAtlas::evictLeastRecentlyUsedPage()
{
	if (pages_.empty()) {
		return std::nullopt;
	}
	std::optional<std::uint32_t> victimPriorFrame;
	std::uint64_t bestPriorTick = std::numeric_limits<std::uint64_t>::max();
	std::uint32_t victimAny = 0;
	std::uint64_t bestAnyTick = std::numeric_limits<std::uint64_t>::max();
	for (std::uint32_t page = 0; page < pages_.size(); ++page) {
		const Page& entry = pages_[page];
		if (entry.lastUsedTick < bestAnyTick) {
			bestAnyTick = entry.lastUsedTick;
			victimAny = page;
		}
		if (entry.lastFrameUsed < frameIndex_ && entry.lastUsedTick < bestPriorTick) {
			bestPriorTick = entry.lastUsedTick;
			victimPriorFrame = page;
		}
	}
	const std::uint32_t victim = victimPriorFrame.value_or(victimAny);
	for (auto it = glyphs_.begin(); it != glyphs_.end();) {
		if (it->second.page == victim) {
			it = glyphs_.erase(it);
		} else {
			++it;
		}
	}
	Page& recycled = pages_[victim];
	recycled.texture.fill(0, 0, 0, 0);
	recycled.nextX = 0;
	recycled.nextY = 0;
	pendingUploads_ = true;
	++evictionCount_;
	touchPage(victim);
	return victim;
}

void FontAtlas::createPage()
{
	pages_.push_back(Page{ Gfx::WriteableTexture2D::create(*factory_, settings_.pageWidth,
														   settings_.pageHeight) });
	touchPage(static_cast<std::uint32_t>(pages_.size() - 1));
	// The create call already queued a full transparent upload.
	pendingUploads_ = true;
}

bool FontAtlas::allocateTile(FontAtlasGlyph& glyph)
{
	for (std::uint32_t page = 0; page < pages_.size(); ++page) {
		Page& candidate = pages_[page];
		if (candidate.nextX + cellSize_ > settings_.pageWidth) {
			candidate.nextX = 0;
			candidate.nextY += cellSize_;
		}
		if (candidate.nextY + cellSize_ > settings_.pageHeight) {
			continue;
		}
		glyph.page = page;
		glyph.x = static_cast<std::uint16_t>(candidate.nextX + settings_.gutter);
		glyph.y = static_cast<std::uint16_t>(candidate.nextY + settings_.gutter);
		candidate.nextX += cellSize_;
		touchPage(page);
		return true;
	}

	if (settings_.maxPages != 0 && pages_.size() >= settings_.maxPages) {
		if (!settings_.evictLruPage) {
			throw std::runtime_error("FontAtlas: the page budget is exhausted");
		}
		const std::optional<std::uint32_t> victim = evictLeastRecentlyUsedPage();
		if (!victim.has_value()) {
			throw std::runtime_error("FontAtlas: the page budget is exhausted");
		}
		glyph.page = *victim;
		glyph.x = settings_.gutter;
		glyph.y = settings_.gutter;
		pages_[*victim].nextX = cellSize_;
		pages_[*victim].nextY = 0;
		touchPage(*victim);
		return true;
	}
	createPage();
	glyph.page = static_cast<std::uint32_t>(pages_.size() - 1);
	glyph.x = settings_.gutter;
	glyph.y = settings_.gutter;
	pages_.back().nextX = cellSize_;
	touchPage(glyph.page);
	return true;
}

void FontAtlas::stampGlyph(std::uint64_t key, const StoredCharacter& glyph,
						   const FontAtlasGlyph& target)
{
	Gfx::Rgba8Image image;
	const std::string label = (key >> 32) != 0
		? "glyph #" + std::to_string(key & 0xFFFFFFFFu)
		: "U+" + std::to_string(key & 0xFFFFFFFFu);
	try {
		image = decodePayload(*face_, glyph.sdf);
	} catch (const std::exception& error) {
		throw std::runtime_error("FontAtlas: failed to decode " + label + ": " + error.what());
	}
	const Euph::Media::Image::ImageDimensions& dimensions = image.getDimensions();
	if (dimensions.width != tileSize_ || dimensions.height != tileSize_) {
		throw std::runtime_error("FontAtlas: decoded tile for " + label +
								 " is not " + std::to_string(tileSize_) + "x" +
								 std::to_string(tileSize_));
	}
	if (target.page >= pages_.size()) {
		throw std::runtime_error("FontAtlas: invalid target page");
	}
	if (!pages_[target.page].texture.blitRgba8(image, target.x, target.y)) {
		throw std::runtime_error("FontAtlas: failed to stamp a glyph tile");
	}
	pendingUploads_ = true;
}

bool FontAtlas::ensureGlyphKey(std::uint64_t key, const StoredCharacter* glyph)
{
	if (const auto existing = glyphs_.find(key); existing != glyphs_.end()) {
		touchPage(existing->second.page);
		return true;
	}
	if (unavailable_.find(key) != unavailable_.end()) {
		return false;
	}
	if (glyph == nullptr || !glyph->valid || glyph->sdf.empty()) {
		unavailable_.insert(key);
		return false;
	}

	FontAtlasGlyph target;
	allocateTile(target);
	stampGlyph(key, *glyph, target);
	glyphs_.emplace(key, target);
	touchPage(target.page);
	return true;
}

bool FontAtlas::ensureGlyph(char32_t codePoint)
{
	const std::uint32_t id = static_cast<std::uint32_t>(codePoint);
	const auto found = face_->glyphs.find(id);
	const StoredCharacter* glyph =
		found == face_->glyphs.end() ? nullptr : &found->second;
	return ensureGlyphKey(glyphKey(false, id), glyph);
}

bool FontAtlas::ensureGlyphIndex(std::uint32_t glyphIndex)
{
	const StoredCharacter* glyph = face_->findGlyph(glyphIndex);
	return ensureGlyphKey(glyphKey(true, glyphIndex), glyph);
}

std::size_t FontAtlas::ensureGlyphs(const TextLayout& layout)
{
	// First mark pages referenced by already-cached glyphs in this layout as hot
	// so ensuring missing glyphs cannot evict a page the same layout needs.
	for (const PlacedGlyph& glyph : layout.glyphs) {
		if (glyph.faceIndex >= layout.faces.size() || layout.faces[glyph.faceIndex] != face_.get()) {
			continue;
		}
		const std::uint64_t key = glyph.glyphIndex.has_value()
			? glyphKey(true, *glyph.glyphIndex)
			: glyphKey(false, static_cast<std::uint32_t>(glyph.codePoint));
		if (const auto existing = glyphs_.find(key); existing != glyphs_.end()) {
			touchPage(existing->second.page);
		}
	}
	std::size_t added = 0;
	for (const PlacedGlyph& glyph : layout.glyphs) {
		if (glyph.faceIndex >= layout.faces.size() || layout.faces[glyph.faceIndex] != face_.get()) {
			continue;
		}
		const std::uint64_t key = glyph.glyphIndex.has_value()
			? glyphKey(true, *glyph.glyphIndex)
			: glyphKey(false, static_cast<std::uint32_t>(glyph.codePoint));
		if (glyphs_.find(key) != glyphs_.end() ||
			unavailable_.find(key) != unavailable_.end()) {
			continue;
		}
		const bool ensured = glyph.glyphIndex.has_value()
			? ensureGlyphIndex(*glyph.glyphIndex)
			: ensureGlyph(glyph.codePoint);
		if (ensured) {
			++added;
		}
	}
	return added;
}

bool FontAtlas::recordUpdates()
{
	bool recorded = pendingUploads_;
	const std::uint64_t pageArea = std::uint64_t(settings_.pageWidth) * settings_.pageHeight;
	for (Page& page : pages_) {
		if (!page.texture.hasDirtyRegion()) {
			continue;
		}
		const Gfx::WriteableTexture2D::DirtyRegion region = page.texture.dirtyRegion();
		const std::uint64_t dirtyArea = std::uint64_t(region.width) * region.height;
		// Bulk loads touch most of a page; a full-page upload is one command, while a
		// narrow rectangle would need one command per row.
		if (dirtyArea * 4u >= pageArea || std::uint32_t(region.width) * 2u >= settings_.pageWidth) {
			page.texture.markAllDirty();
		}
		page.texture.recordUpdate();
		recorded = true;
	}
	pendingUploads_ = false;
	return recorded;
}

const FontAtlasGlyph* FontAtlas::findGlyph(char32_t codePoint) const
{
	const auto found = glyphs_.find(glyphKey(false, static_cast<std::uint32_t>(codePoint)));
	return found == glyphs_.end() ? nullptr : &found->second;
}

const FontAtlasGlyph* FontAtlas::findGlyphIndex(std::uint32_t glyphIndex) const
{
	const auto found = glyphs_.find(glyphKey(true, glyphIndex));
	return found == glyphs_.end() ? nullptr : &found->second;
}

namespace {

/** @brief Maps a located atlas glyph to normalized page coordinates. */
bool mapAtlasGlyph(const FontAtlasGlyph* glyph, std::uint32_t tileSize,
				   std::uint32_t pageWidth, std::uint32_t pageHeight,
				   std::size_t pageCount, glm::fvec2& uv0, glm::fvec2& uv1)
{
	if (glyph == nullptr || glyph->page >= pageCount) {
		return false;
	}
	const float width = static_cast<float>(pageWidth);
	const float height = static_cast<float>(pageHeight);
	const float left = static_cast<float>(glyph->x) / width;
	const float top = static_cast<float>(glyph->y) / height;
	const float right = static_cast<float>(glyph->x + tileSize) / width;
	const float bottom = static_cast<float>(glyph->y + tileSize) / height;
	uv0 = glm::fvec2(left, top);
	uv1 = glm::fvec2(right, bottom);
	return true;
}

} // namespace

bool FontAtlas::mapGlyph(char32_t codePoint, glm::fvec2& uv0, glm::fvec2& uv1) const
{
	return mapAtlasGlyph(findGlyph(codePoint), tileSize_, settings_.pageWidth,
						 settings_.pageHeight, pages_.size(), uv0, uv1);
}

bool FontAtlas::mapGlyphIndex(std::uint32_t glyphIndex, glm::fvec2& uv0, glm::fvec2& uv1) const
{
	return mapAtlasGlyph(findGlyphIndex(glyphIndex), tileSize_, settings_.pageWidth,
						 settings_.pageHeight, pages_.size(), uv0, uv1);
}

std::uint32_t FontAtlas::pageForGlyph(char32_t codePoint) const
{
	const FontAtlasGlyph* glyph = findGlyph(codePoint);
	return glyph == nullptr ? InvalidAtlasPage : glyph->page;
}

std::uint32_t FontAtlas::pageForGlyphIndex(std::uint32_t glyphIndex) const
{
	const FontAtlasGlyph* glyph = findGlyphIndex(glyphIndex);
	return glyph == nullptr ? InvalidAtlasPage : glyph->page;
}

Kld::HandleId FontAtlas::pageTexture(std::uint32_t page) const
{
	if (page >= pages_.size()) {
		return Kld::HandleId(0);
	}
	return pages_[page].texture.handle();
}

const Gfx::WriteableTexture2D* FontAtlas::pageSurface(std::uint32_t page) const
{
	return page < pages_.size() ? &pages_[page].texture : nullptr;
}

} // namespace Text
} // namespace Lotte
