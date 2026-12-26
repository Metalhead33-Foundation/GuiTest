#include "LteTextLayout.hpp"
#include "LteBidi.hpp"
#include "LteShaping.hpp"
#include "LteWordBreak.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace Lotte {
namespace Text {

namespace {

/** @brief Geometry of one glyph, expressed in face pixels (the reference em size). */
struct GlyphBox {
	/** @brief Intended layout-box width. */
	float width = 0.0f;
	/** @brief Intended layout-box height. */
	float height = 0.0f;
	/** @brief Horizontal offset of the box from the pen position. */
	float bearingX = 0.0f;
	/** @brief Vertical offset of the box from the baseline (positive = above). */
	float bearingY = 0.0f;
	/** @brief Horizontal advance, including side bearings. */
	float advance = 0.0f;
	/** @brief Whether the glyph has a drawable box. */
	bool drawable = false;
};

/**
 * @brief Extracts the intended layout box and advance of one stored glyph.
 * @param glyph Stored glyph data.
 * @return Geometry in face pixels.
 *
 * FontPacker stores the **intended layout box** in `width`/`height`/`bearingX`/
 * `bearingY` (FreeType's bitmap dimensions, `bitmap_left` and `bitmap_top`), and
 * the box the SDF was stretched from in `metricWidth`/`metricHeight`/
 * `horiBearingX`/`horiBearingY`. The runtime draws the glyph at the intended box
 * (plus the padding runway), so those whole-pixel fields are preferred. Faces
 * assembled by hand may leave them zero and carry only the float metric box;
 * that is the fallback.
 */
GlyphBox glyphBox(const StoredCharacter& glyph)
{
GlyphBox box;
if (glyph.width > 0 && glyph.height > 0) {
box.width = float(glyph.width);
box.height = float(glyph.height);
box.bearingX = float(glyph.bearingX);
box.bearingY = float(glyph.bearingY);
} else {
box.width = glyph.metricWidth;
box.height = glyph.metricHeight;
box.bearingX = glyph.horiBearingX;
box.bearingY = glyph.horiBearingY;
}
box.advance = glyph.horiAdvance > 0.0f ? glyph.horiAdvance : glyph.advanceX;
box.drawable = box.width > 0.0f && box.height > 0.0f;
return box;
}

/** @brief Returns the style index for an attribute set, adding it when new. */
std::uint32_t findOrAddStyle(TextLayout& layout, const TextAttributes& attributes, float scale)
{
TextStyle style;
style.colour = attributes.colour;
style.italic = attributes.italic;
style.bold = attributes.isBold();
style.weight = attributes.effectiveWeight();
style.underline = attributes.underline;
style.strikethrough = attributes.strikethrough;
style.bottomColour = attributes.bottomColour;
style.outlineColour = attributes.outlineColour;
style.outlineWidth = attributes.outlineWidth * scale;
style.shadowColour = attributes.shadowColour;
style.shadowOffset = attributes.shadowOffset * scale;
style.shadowSoftness = attributes.shadowSoftness * scale;
style.glowColour = attributes.glowColour;
style.glowRadius = attributes.glowRadius * scale;
for (std::size_t i = 0; i < layout.styles.size(); ++i) {
if (layout.styles[i] == style) return std::uint32_t(i);
}
layout.styles.push_back(style);
return std::uint32_t(layout.styles.size() - 1);
}

/** @brief Returns the face index for a face, adding it when new. */
std::uint32_t findOrAddFace(TextLayout& layout, const PreprocessedFontFace& face)
{
for (std::size_t i = 0; i < layout.faces.size(); ++i) {
if (layout.faces[i] == &face) return std::uint32_t(i);
}
layout.faces.push_back(&face);
return std::uint32_t(layout.faces.size() - 1);
}

/**
 * @brief Looks up the horizontal kerning adjustment between two code points.
 * @param face Face that owns the kerning table.
 * @param first Code point of the preceding glyph.
 * @param second Code point of the following glyph.
 * @return Kerning offset in face pixels; `0` when the pair is not kerned.
 *
 * FontPacker stores these offsets in pixels (see @ref lte_text_layout_kerning), so
 * the caller scales them like any other face metric. Version 4+ faces also carry
 * OpenType tables, so HarfBuzz applies the full positioning model on the shaping
 * path and this table is the fallback for legacy faces.
 */
float kerningOffset(const PreprocessedFontFace& face, char32_t first, char32_t second)
{
const auto firstIt = face.kerning.find(std::uint32_t(first));
if (firstIt == face.kerning.end()) return 0.0f;
const auto secondIt = firstIt->second.find(std::uint32_t(second));
if (secondIt == firstIt->second.end()) return 0.0f;
return secondIt->second.x;
}

/**
 * @brief Emits the decoration segments of one run segment.
 * @param segmentStartX Left edge of the segment that just ended.
 * @param penX Current pen position; the segment spans `segmentStartX..penX`.
 * @param baselineY Baseline of the line, in layout space.
 * @param lineHeight Measured height of the line.
 * @param styleIndex Style referenced by the emitted segments.
 * @param attributes Styling of the run that ended the segment.
 * @param layout Destination layout.
 */
void emitDecorations(float segmentStartX, float penX, float baselineY, float lineHeight,
 std::uint32_t styleIndex, const TextAttributes& attributes, TextLayout& layout)
{
if (penX <= segmentStartX) return;
const float thickness = std::max(1.0f, lineHeight * 0.05f);
if (attributes.strikethrough) {
const float y = baselineY + lineHeight * StrikethroughOffset;
layout.lines.push_back(DecorationLine{ glm::fvec2(segmentStartX, y), glm::fvec2(penX, y),
   thickness, styleIndex });
}
if (attributes.underline) {
const float y = baselineY + lineHeight * UnderlineOffset;
layout.lines.push_back(DecorationLine{ glm::fvec2(segmentStartX, y), glm::fvec2(penX, y),
   thickness, styleIndex });
}
}

/** @brief Longest valid ligature whose input matches at @p index. */
const LigatureRule* matchLigature(const PreprocessedFontFace& face, std::u32string_view text,
  std::size_t index) noexcept
{
const LigatureRule* best = nullptr;
for (const LigatureRule& rule : face.ligatures) {
if (rule.sequence.size() < 2 || index + rule.sequence.size() > text.size()) continue;
if (text.substr(index, rule.sequence.size()) != rule.sequence) continue;
bool valid = !rule.replacement.empty();
for (const char32_t replacement : rule.replacement) {
const auto found = face.glyphs.find(std::uint32_t(replacement));
if (found == face.glyphs.end() || !found->second.valid) {
valid = false;
break;
}
}
if (!valid) continue;
if (best == nullptr || rule.sequence.size() > best->sequence.size()) best = &rule;
}
return best;
}

/** @brief One code point with its resolved face, attributes and shaping direction. */
struct StyledCodePoint {
char32_t codePoint = 0;
const PreprocessedFontFace* face = nullptr;
TextAttributes attributes;
TextDirection direction = TextDirection::Auto;
/** @brief True when UAX#14 permits a line break immediately after this code point. */
bool breakAfter = false;
};

float runScaleOf(const PreprocessedFontFace& face, const TextAttributes& attributes, float globalScale) noexcept
{
const float reference = getReferencePixelSize(face);
const float requested = attributes.size > 0.0f ? attributes.size : reference;
return globalScale * (requested / reference);
}

float measuredAdvance(const StyledCodePoint& current, char32_t previousCodePoint,
      const PreprocessedFontFace* previousFace, float previousScale, float scale) noexcept
{
const auto found = current.face->glyphs.find(std::uint32_t(current.codePoint));
if (found == current.face->glyphs.end() || !found->second.valid) return 0.0f;
float advance = glyphBox(found->second).advance * scale;
if (previousCodePoint != 0 && previousFace == current.face
    && std::abs(previousScale - scale) < 1e-4f) {
advance += kerningOffset(*current.face, previousCodePoint, current.codePoint) * scale;
}
return advance;
}

void appendStyledRuns(const std::vector<StyledCodePoint>& line, std::vector<ResolvedTextRun>& out)
{
std::size_t index = 0;
while (index < line.size()) {
const StyledCodePoint& first = line[index];
std::size_t end = index + 1;
std::u32string text;
text.push_back(first.codePoint);
while (end < line.size() && line[end].face == first.face
       && line[end].attributes == first.attributes
       && line[end].direction == first.direction) {
text.push_back(line[end].codePoint);
++end;
}
out.push_back(ResolvedTextRun { first.face, TextRun { std::move(text), first.attributes },
first.direction });
index = end;
}
}

void appendNewline(std::vector<ResolvedTextRun>& out, const PreprocessedFontFace* face,
   const TextAttributes& attributes, TextDirection direction)
{
if (face == nullptr) return;
out.push_back(ResolvedTextRun { face, TextRun { U"\n", attributes }, direction });
}

std::vector<ResolvedTextRun> wrapRuns(const std::vector<ResolvedTextRun>& runs,
      const TextLayoutOptions& options)
{
if (!(options.maxWidth > 0.0f)) return runs;
std::vector<ResolvedTextRun> out;
std::vector<StyledCodePoint> line;
float lineWidth = 0.0f;
char32_t previousCodePoint = 0;
const PreprocessedFontFace* previousFace = nullptr;
float previousScale = 1.0f;
const auto resetMeasure = [&]() {
lineWidth = 0.0f;
previousCodePoint = 0;
previousFace = nullptr;
};
const auto flushLine = [&](bool newline) {
if (!line.empty()) {
const PreprocessedFontFace* face = line.back().face;
const TextAttributes attributes = line.back().attributes;
const TextDirection direction = line.back().direction;
appendStyledRuns(line, out);
if (newline) appendNewline(out, face, attributes, direction);
line.clear();
} else if (newline && !out.empty()) {
appendNewline(out, out.back().face, out.back().run.attributes, out.back().direction);
}
resetMeasure();
};
for (const ResolvedTextRun& resolved : runs) {
if (resolved.face == nullptr) continue;
const float scale = runScaleOf(*resolved.face, resolved.run.attributes, options.scale);
for (const char32_t cp : resolved.run.text) {
if (cp == U'\f') continue;
if (cp == U'\n') {
if (line.empty()) {
appendNewline(out, resolved.face, resolved.run.attributes, resolved.direction);
} else {
flushLine(true);
}
continue;
}
StyledCodePoint item { cp, resolved.face, resolved.run.attributes, resolved.direction, false };
const float advance = measuredAdvance(item, previousCodePoint, previousFace,
      previousScale, scale);
if (!line.empty()) {
const char32_t before = line.back().codePoint;
line.back().breakAfter = isLineBreakAllowed(before, cp)
|| before == U' ' || before == U'\t' || before == U'-';
}
if (!line.empty() && lineWidth + advance > options.maxWidth + 1e-4f) {
std::size_t breakAt = line.size();
for (std::size_t candidate = line.size(); candidate > 0; --candidate) {
if (line[candidate - 1].breakAfter) {
breakAt = candidate;
break;
}
}
std::vector<StyledCodePoint> remainder;
if (breakAt < line.size()) {
remainder.assign(line.begin() + static_cast<std::ptrdiff_t>(breakAt),
 line.end());
line.erase(line.begin() + static_cast<std::ptrdiff_t>(breakAt), line.end());
}
flushLine(true);
line = std::move(remainder);
for (const StyledCodePoint& carried : line) {
const float carriedScale = runScaleOf(*carried.face,
     carried.attributes,
     options.scale);
lineWidth += measuredAdvance(carried, previousCodePoint,
     previousFace, previousScale,
     carriedScale);
previousCodePoint = carried.codePoint;
previousFace = carried.face;
previousScale = carriedScale;
}
if (options.wordSpacing != 0.0f && !line.empty()
    && line.back().codePoint == U' ') {
lineWidth += options.wordSpacing;
}
}
line.push_back(item);
lineWidth += advance;
if (cp == U' ') lineWidth += options.wordSpacing;
previousCodePoint = cp;
previousFace = resolved.face;
previousScale = scale;
}
}
flushLine(false);
return out;
}

} // namespace

void layoutRun(const PreprocessedFontFace& face, std::u32string_view text, const TextAttributes& attributes,
   TextLayoutState& state, TextLayout& layout, TextDirection direction)
{
layoutRunInContext(face, text, attributes, state, layout, direction, {}, 0);
}

void layoutRunInContext(const PreprocessedFontFace& face, std::u32string_view text,
const TextAttributes& attributes, TextLayoutState& state, TextLayout& layout,
TextDirection direction, std::u32string_view fullContext, std::size_t itemOffset)
{
const float referenceSize = getReferencePixelSize(face);
const float requestedSize = attributes.size > 0.0f ? attributes.size : referenceSize;
const float runScale = state.scale * (requestedSize / referenceSize);
const float paddingRatio = getGlyphPaddingRatio(face);
const std::uint32_t styleIndex = findOrAddStyle(layout, attributes, state.scale);
const std::uint32_t faceIndex = findOrAddFace(layout, face);
const float emSize = requestedSize * state.scale;
const std::string_view effectiveLanguage = !attributes.language.empty()
? std::string_view(attributes.language)
: std::string_view(state.language);

const float lineStartX = state.origin.x;
float segmentStartX = state.cursor.x;
float penX = state.cursor.x;
float penY = state.cursor.y;
const float startY = penY;
const float ascent = face.ascender > 0.0f
? face.ascender * runScale
: (face.faceHeight > 0.0f ? face.faceHeight * runScale * 0.8f : emSize * 0.8f);
const float descent = face.descender < 0.0f
? -face.descender * runScale
: (face.faceHeight > 0.0f ? face.faceHeight * runScale * 0.2f : emSize * 0.2f);
const auto recordTypographicLine = [&](float baselineY) {
const float lineTop = baselineY - ascent;
const float lineBottom = baselineY + descent;
if (!layout.hasTypographicMetrics) {
layout.typographicTop = lineTop;
layout.typographicBottom = lineBottom;
layout.hasTypographicMetrics = true;
} else {
layout.typographicTop = std::min(layout.typographicTop, lineTop);
layout.typographicBottom = std::max(layout.typographicBottom, lineBottom);
}
};
recordTypographicLine(startY);

const auto placeGlyph = [&](char32_t codePoint) {
const auto glyphIt = face.glyphs.find(std::uint32_t(codePoint));
if (glyphIt == face.glyphs.end() || !glyphIt->second.valid) return;
const StoredCharacter& glyph = glyphIt->second;
if (state.hasPreviousGlyph && state.previousFace == &face
    && std::abs(state.previousRunScale - runScale) < 1e-4f) {
penX += kerningOffset(face, state.previousCodePoint, codePoint) * runScale;
}
state.previousCodePoint = codePoint;
state.previousFace = &face;
state.previousRunScale = runScale;
state.hasPreviousGlyph = true;

const GlyphBox box = glyphBox(glyph);
if (box.drawable) {
const float glyphWidth = box.width * runScale;
const float glyphHeight = box.height * runScale;
const float padX = glyphWidth * paddingRatio;
const float padY = glyphHeight * paddingRatio;
PlacedGlyph placed;
placed.codePoint = codePoint;
placed.position = glm::fvec2(penX + box.bearingX * runScale - padX,
 penY - box.bearingY * runScale - padY);
placed.size = glm::fvec2(glyphWidth + 2.0f * padX, glyphHeight + 2.0f * padY);
placed.contentSize = glm::fvec2(glyphWidth, glyphHeight);
placed.shear = attributes.italic ? glyphHeight * ItalicShear : 0.0f;
placed.emSize = emSize;
placed.styleIndex = styleIndex;
placed.faceIndex = faceIndex;
layout.glyphs.push_back(placed);
state.lineHeight = std::max(state.lineHeight, glyphHeight);
}
penX += box.advance * runScale;
if (codePoint == U' ') penX += state.wordSpacing;
};

const auto layoutShaped = [&](std::u32string_view segment, bool useContext) {
const std::vector<ShapedGlyph> shaped = useContext
? shapeTextInContext(face, fullContext, itemOffset, segment.size(),
referenceSize, direction, effectiveLanguage)
: shapeText(face, segment, referenceSize, direction, effectiveLanguage);
if (shaped.empty()) {
for (std::size_t i = 0; i < segment.size(); ++i) placeGlyph(segment[i]);
return;
}
const bool indexed = face.hasGlyphIndexMappings();
for (const ShapedGlyph& glyph : shaped) {
const char32_t source = glyph.cluster < segment.size() ? segment[glyph.cluster] : char32_t(0);
const StoredCharacter* stored = nullptr;
std::optional<std::uint32_t> glyphIndex;
if (indexed) {
stored = face.findGlyph(glyph.glyphIndex);
if (stored != nullptr) glyphIndex = glyph.glyphIndex;
}
if (stored == nullptr) {
const auto found = face.glyphs.find(static_cast<std::uint32_t>(source));
if (found != face.glyphs.end() && found->second.valid) stored = &found->second;
}
if (stored == nullptr || !stored->valid) {
penX += glyph.xAdvance * runScale;
penY -= glyph.yAdvance * runScale;
continue;
}
const GlyphBox box = glyphBox(*stored);
if (box.drawable) {
const float glyphWidth = box.width * runScale;
const float glyphHeight = box.height * runScale;
const float padX = glyphWidth * paddingRatio;
const float padY = glyphHeight * paddingRatio;
PlacedGlyph placed;
placed.codePoint = source;
placed.glyphIndex = glyphIndex;
placed.position = glm::fvec2(penX + glyph.xOffset * runScale + box.bearingX * runScale - padX,
 penY - glyph.yOffset * runScale - box.bearingY * runScale - padY);
placed.size = glm::fvec2(glyphWidth + 2.0f * padX, glyphHeight + 2.0f * padY);
placed.contentSize = glm::fvec2(glyphWidth, glyphHeight);
placed.shear = attributes.italic ? glyphHeight * ItalicShear : 0.0f;
placed.emSize = emSize;
placed.styleIndex = styleIndex;
placed.faceIndex = faceIndex;
layout.glyphs.push_back(placed);
state.lineHeight = std::max(state.lineHeight, glyphHeight);
}
penX += glyph.xAdvance * runScale;
penY -= glyph.yAdvance * runScale;
if (source == U' ') penX += state.wordSpacing;
}
if (!shaped.empty()) {
const ShapedGlyph& last = shaped.back();
state.previousCodePoint = last.cluster < segment.size() ? segment[last.cluster] : char32_t(0);
state.previousFace = &face;
state.previousRunScale = runScale;
state.hasPreviousGlyph = true;
}
};

for (std::size_t index = 0; index < text.size();) {
const char32_t codePoint = text[index];
if (codePoint == U'\f') {
++index;
continue;
}
if (codePoint == U'\n') {
emitDecorations(segmentStartX, penX, penY, state.lineHeight, styleIndex, attributes, layout);
recordTypographicLine(penY);
const float nominalHeight = face.faceHeight > 0.0f ? face.faceHeight * runScale : 0.0f;
penY += std::max(state.lineHeight, nominalHeight) + state.spacing;
penX = lineStartX;
segmentStartX = lineStartX;
state.lineHeight = 0.0f;
state.previousCodePoint = 0;
state.previousFace = nullptr;
state.hasPreviousGlyph = false;
++index;
continue;
}
std::size_t end = index;
while (end < text.size() && text[end] != U'\n' && text[end] != U'\f') ++end;
const std::u32string_view segment = text.substr(index, end - index);
if (face.hasOpenTypeTables()) {
const bool useContext = !fullContext.empty() && index == 0 && end == text.size();
layoutShaped(segment, useContext);
} else {
for (std::size_t i = 0; i < segment.size();) {
if (const LigatureRule* rule = matchLigature(face, segment, i)) {
for (const char32_t replacement : rule->replacement) placeGlyph(replacement);
i += rule->sequence.size();
continue;
}
placeGlyph(segment[i]);
++i;
}
}
index = end;
}

emitDecorations(segmentStartX, penX, penY, state.lineHeight, styleIndex, attributes, layout);
state.cursor = glm::fvec2(penX, penY);
recordTypographicLine(penY);
layout.height = std::max(layout.height, penY + (face.descender < 0.0f ? -face.descender * runScale : 0.0f));
}

TextLayout layoutResolvedRuns(const std::vector<ResolvedTextRun>& runs,
      const TextLayoutOptions& options)
{
std::vector<ResolvedTextRun> prepared;
prepared.reserve(runs.size());
for (const ResolvedTextRun& resolved : runs) {
if (resolved.face != nullptr && !resolved.run.text.empty()) prepared.push_back(resolved);
}

bool needsBidi = options.direction != TextDirection::Auto;
for (const ResolvedTextRun& resolved : prepared) {
if (containsRightToLeft(resolved.run.text)) {
needsBidi = true;
break;
}
}
if (needsBidi && !prepared.empty()) {
std::u32string logical;
std::vector<StyledCodePoint> chars;
for (const ResolvedTextRun& resolved : prepared) {
for (const char32_t cp : resolved.run.text) {
logical.push_back(cp);
chars.push_back(StyledCodePoint { cp, resolved.face, resolved.run.attributes,
                                  resolved.direction, false });
}
}
const std::vector<BidiVisualRun> visualRuns = resolveBidiRuns(logical, options.direction);
std::vector<ResolvedTextRun> reordered;
for (const BidiVisualRun& visualRun : visualRuns) {
const std::size_t begin = std::min(visualRun.begin, chars.size());
const std::size_t end = std::min(visualRun.end, chars.size());
if (visualRun.rightToLeft()) {
std::size_t cursor = end;
while (cursor > begin) {
const PreprocessedFontFace* face = chars[cursor - 1].face;
const TextAttributes attributes = chars[cursor - 1].attributes;
std::size_t groupStart = cursor - 1;
while (groupStart > begin && chars[groupStart - 1].face == face
       && chars[groupStart - 1].attributes == attributes) {
--groupStart;
}
std::u32string part;
if (face != nullptr && face->hasOpenTypeTables()) {
for (std::size_t i = groupStart; i < cursor; ++i) part.push_back(chars[i].codePoint);
reordered.push_back(ResolvedTextRun { face, TextRun { std::move(part), attributes },
                                      TextDirection::RightToLeft });
} else {
for (std::size_t i = cursor; i > groupStart; --i) part.push_back(chars[i - 1].codePoint);
reordered.push_back(ResolvedTextRun { face, TextRun { std::move(part), attributes },
                                      TextDirection::Auto });
}
cursor = groupStart;
}
} else {
std::size_t cursor = begin;
while (cursor < end) {
const PreprocessedFontFace* face = chars[cursor].face;
const TextAttributes attributes = chars[cursor].attributes;
std::size_t groupEnd = cursor + 1;
while (groupEnd < end && chars[groupEnd].face == face
       && chars[groupEnd].attributes == attributes) {
++groupEnd;
}
std::u32string part;
for (std::size_t i = cursor; i < groupEnd; ++i) part.push_back(chars[i].codePoint);
const TextDirection runDirection = (face != nullptr && face->hasOpenTypeTables())
? TextDirection::LeftToRight
: TextDirection::Auto;
reordered.push_back(ResolvedTextRun { face, TextRun { std::move(part), attributes }, runDirection });
cursor = groupEnd;
}
}
}
if (!reordered.empty()) prepared = std::move(reordered);
}
if (options.maxWidth > 0.0f) prepared = wrapRuns(prepared, options);

TextLayout layout;
TextLayoutState state;
state.origin = options.origin;
state.cursor = options.origin;
state.spacing = options.spacing;
state.wordSpacing = options.wordSpacing;
state.scale = options.scale;
state.language = options.language;

const auto effectiveLangOf = [&](const ResolvedTextRun& resolved) noexcept -> std::string_view {
return !resolved.run.attributes.language.empty()
? std::string_view(resolved.run.attributes.language)
: std::string_view(options.language);
};
const auto canShareContext = [&](const ResolvedTextRun& a, const ResolvedTextRun& b) noexcept {
if (a.face == nullptr || b.face == nullptr || a.face != b.face) return false;
if (!a.face->hasOpenTypeTables()) return false;
if (a.direction != b.direction) return false;
if (effectiveLangOf(a) != effectiveLangOf(b)) return false;
if (std::abs(a.run.attributes.size - b.run.attributes.size) > 1e-4f) return false;
return a.run.text.find_first_of(U"\n\f") == std::u32string_view::npos
&& b.run.text.find_first_of(U"\n\f") == std::u32string_view::npos;
};

for (std::size_t groupBegin = 0; groupBegin < prepared.size();) {
const ResolvedTextRun& first = prepared[groupBegin];
if (first.face == nullptr) {
++groupBegin;
continue;
}
std::size_t groupEnd = groupBegin + 1;
while (groupEnd < prepared.size() && canShareContext(first, prepared[groupEnd])) {
++groupEnd;
}
if (groupEnd - groupBegin == 1) {
layoutRun(*first.face, first.run.text, first.run.attributes, state, layout,
          first.direction);
} else {
std::u32string fullText;
std::vector<std::size_t> offsets(groupEnd - groupBegin, 0);
if (first.direction == TextDirection::RightToLeft) {
// Visual order within one RTL bidi run is reversed relative to logical order;
// rebuild logical order so HarfBuzz sees true neighbouring context.
for (std::size_t idx = groupEnd; idx > groupBegin; --idx) {
const std::size_t local = idx - 1 - groupBegin;
offsets[local] = fullText.size();
fullText.append(prepared[idx - 1].run.text);
}
} else {
for (std::size_t idx = groupBegin; idx < groupEnd; ++idx) {
const std::size_t local = idx - groupBegin;
offsets[local] = fullText.size();
fullText.append(prepared[idx].run.text);
}
}
for (std::size_t idx = groupBegin; idx < groupEnd; ++idx) {
const ResolvedTextRun& resolved = prepared[idx];
layoutRunInContext(*resolved.face, resolved.run.text, resolved.run.attributes,
                   state, layout, resolved.direction, fullText,
                   offsets[idx - groupBegin]);
}
}
groupBegin = groupEnd;
}
layout.endOffset = state.cursor;
return layout;
}

}
}
