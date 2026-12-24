#include "LteIconGlyphs.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace Lotte {
namespace Procedural {

namespace {

/** @brief Names in the same order as the @ref IconGlyph enumerators. */
constexpr std::array<const char*, IconGlyphCount> GlyphNames = {
	"none", "circle", "ring",  "diamond", "octagon", "cross",
	"bolt", "spire",  "wedge", "star4",   "star5",   "eye",
	"flower", "gear", "burst", "chevrons", "claw"
};

/// @brief One full turn; the shape builders measure their rings in turns of it.
constexpr float Pi = 3.14159265358979323846f;

/// @brief A circle as a closed contour.
IconContour circleContour(glm::fvec2 centre, float radius, int segments)
{
	IconContour contour;
	contour.reserve(std::size_t(segments));
	for (int index = 0; index < segments; ++index) {
		const float angle = 2.0f * Pi * static_cast<float>(index) / static_cast<float>(segments);
		contour.push_back(centre + glm::fvec2(std::cos(angle), std::sin(angle)) * radius);
	}
	return contour;
}

/// @brief A regular polygon as a closed contour.
IconContour regularContour(glm::fvec2 centre, float radius, int segments, float rotation)
{
	IconContour contour;
	contour.reserve(std::size_t(segments));
	for (int index = 0; index < segments; ++index) {
		const float angle =
			rotation + 2.0f * Pi * static_cast<float>(index) / static_cast<float>(segments);
		contour.push_back(centre + glm::fvec2(std::cos(angle), std::sin(angle)) * radius);
	}
	return contour;
}

/// @brief An alternating-radius star, first tip pointing up.
IconContour starContour(glm::fvec2 centre, float outer, float inner, int tips)
{
	IconContour contour;
	contour.reserve(std::size_t(tips) * 2);
	for (int index = 0; index < tips * 2; ++index) {
		const float angle = -Pi * 0.5f + Pi * static_cast<float>(index) / static_cast<float>(tips);
		const float radius = index % 2 == 0 ? outer : inner;
		contour.push_back(centre + glm::fvec2(std::cos(angle), std::sin(angle)) * radius);
	}
	return contour;
}

/// @brief A contour from a table of points.
IconContour fromPoints(std::initializer_list<glm::fvec2> points)
{
	return IconContour(points.begin(), points.end());
}

/// @brief The plus sign of `demo_main.cpp`, square arms and all.
IconContour crossContour()
{
	const float width = 0.14f;
	const float length = 0.40f;
	const std::array<glm::fvec2, 12> points = {
		glm::fvec2(-width, -length), glm::fvec2(width, -length), glm::fvec2(width, -width),
		glm::fvec2(length, -width),  glm::fvec2(length, width),  glm::fvec2(width, width),
		glm::fvec2(width, length),   glm::fvec2(-width, length), glm::fvec2(-width, width),
		glm::fvec2(-length, width),  glm::fvec2(-length, -width), glm::fvec2(-width, -width)
	};
	IconContour contour;
	contour.reserve(points.size());
	for (const glm::fvec2& point : points) contour.push_back(point + glm::fvec2(0.5f));
	return contour;
}

/// @brief The eight-tooth cog of `demo_main.cpp`, hub hole included.
IconShape gearShape()
{
	IconContour teeth;
	teeth.reserve(32);
	for (int tooth = 0; tooth < 8; ++tooth) {
		const float angle = static_cast<float>(tooth) * Pi * 0.25f;
		const std::array<glm::fvec2, 4> profile = {
			glm::fvec2(0.31f, -0.30f), glm::fvec2(0.43f, -0.15f), glm::fvec2(0.43f, 0.15f),
			glm::fvec2(0.31f, 0.30f)
		};
		for (const glm::fvec2& point : profile) {
			const float local = angle + point.y;
			teeth.push_back(glm::fvec2(0.5f + point.x * std::cos(local),
									   0.5f + point.x * std::sin(local)));
		}
	}
	return { teeth, circleContour(glm::fvec2(0.5f), 0.14f, 48) };
}

/// @brief The spindle-shaped eye: lens, iris hole, pupil island.
IconShape eyeShape()
{
	IconContour lens;
	lens.reserve(50);
	for (int index = 0; index <= 24; ++index) {
		const float x = -0.42f + 0.84f * static_cast<float>(index) / 24.0f;
		lens.push_back(glm::fvec2(0.5f + x, 0.5f - 0.26f * (1.0f - (x / 0.42f) * (x / 0.42f))));
	}
	for (int index = 23; index >= 1; --index) {
		const float x = -0.42f + 0.84f * static_cast<float>(index) / 24.0f;
		lens.push_back(glm::fvec2(0.5f + x, 0.5f + 0.26f * (1.0f - (x / 0.42f) * (x / 0.42f))));
	}
	return { lens, circleContour(glm::fvec2(0.5f), 0.15f, 48),
			 circleContour(glm::fvec2(0.5f), 0.06f, 32) };
}

/// @brief The five-lobed bloom, centre hole and all.
IconShape flowerShape()
{
	IconContour petals;
	petals.reserve(160);
	for (int index = 0; index < 160; ++index) {
		const float angle = 2.0f * Pi * static_cast<float>(index) / 160.0f;
		const float radius = 0.31f + 0.10f * std::cos(5.0f * angle);
		petals.push_back(glm::fvec2(0.5f + radius * std::cos(angle - Pi * 0.5f),
									0.5f + radius * std::sin(angle - Pi * 0.5f)));
	}
	return { petals, circleContour(glm::fvec2(0.5f), 0.09f, 40) };
}

/// @brief The claw: a half disc with three talons bitten out of its lower edge.
IconShape clawShape()
{
	IconContour contour;
	contour.reserve(50);
	for (int index = 0; index <= 28; ++index) {
		const float angle = Pi + Pi * static_cast<float>(index) / 28.0f;
		contour.push_back(
			glm::fvec2(0.5f + 0.38f * std::cos(angle), 0.42f + 0.34f * std::sin(angle)));
	}
	const std::array<glm::fvec2, 5> talons = { glm::fvec2(0.86f, 0.93f),
											   glm::fvec2(0.64f, 0.52f),
											   glm::fvec2(0.5f, 0.95f),
											   glm::fvec2(0.36f, 0.52f),
											   glm::fvec2(0.14f, 0.93f) };
	for (const glm::fvec2& point : talons) contour.push_back(point);
	return { contour };
}

/// @brief Eight spikes around a small core, as eight separate triangular islands.
IconShape burstShape()
{
	IconShape shape;
	shape.reserve(8);
	for (int spike = 0; spike < 8; ++spike) {
		const float angle = static_cast<float>(spike) * Pi * 0.25f + Pi * 0.125f;
		const glm::fvec2 middle(0.5f + 0.45f * std::cos(angle), 0.5f + 0.45f * std::sin(angle));
		const glm::fvec2 before(0.5f + 0.27f * std::cos(angle - 0.2f),
								0.5f + 0.27f * std::sin(angle - 0.2f));
		const glm::fvec2 after(0.5f + 0.27f * std::cos(angle + 0.2f),
							   0.5f + 0.27f * std::sin(angle + 0.2f));
		shape.push_back({ before, middle, after });
	}
	return shape;
}

/// @brief Two stacked chevrons, as two separate islands.
IconShape chevronsShape()
{
	IconShape shape;
	for (const float shift : { 0.0f, 0.22f }) {
		shape.push_back(fromPoints({ glm::fvec2(0.1f, 0.5f + shift),
									 glm::fvec2(0.5f, 0.12f + shift),
									 glm::fvec2(0.9f, 0.5f + shift),
									 glm::fvec2(0.9f, 0.68f + shift),
									 glm::fvec2(0.5f, 0.30f + shift),
									 glm::fvec2(0.1f, 0.68f + shift) }));
	}
	return shape;
}


} // namespace

const char* iconGlyphName(IconGlyph glyph) noexcept
{
	const auto index = static_cast<std::size_t>(glyph);
	return index < GlyphNames.size() ? GlyphNames[index] : "";
}

bool parseIconGlyph(std::string_view name, IconGlyph& glyph) noexcept
{
	for (std::size_t index = 0; index < GlyphNames.size(); ++index) {
		if (name == GlyphNames[index]) {
			glyph = static_cast<IconGlyph>(index);
			return true;
		}
	}
	return false;
}

IconShape iconGlyphShape(IconGlyph glyph, float scale, glm::fvec2 offset)
{
	const glm::fvec2 centre(0.5f);
	IconShape shape;
	switch (glyph) {
	case IconGlyph::Circle:
		shape = { circleContour(centre, 0.44f, 96) };
		break;
	case IconGlyph::Ring:
		shape = { circleContour(centre, 0.42f, 96), circleContour(centre, 0.26f, 96) };
		break;
	case IconGlyph::Diamond:
		shape = { regularContour(centre, 0.48f, 4, 0.0f) };
		break;
	case IconGlyph::Octagon:
		shape = { regularContour(centre, 0.47f, 8, Pi * 0.125f) };
		break;
	case IconGlyph::Cross:
		shape = { crossContour() };
		break;
	case IconGlyph::Bolt:
		shape = { fromPoints({ glm::fvec2(0.64f, 0.06f), glm::fvec2(0.26f, 0.56f),
							   glm::fvec2(0.45f, 0.56f), glm::fvec2(0.34f, 0.94f),
							   glm::fvec2(0.76f, 0.40f), glm::fvec2(0.56f, 0.40f),
							   glm::fvec2(0.72f, 0.06f) }) };
		break;
	case IconGlyph::Spire:
		shape = { fromPoints({ glm::fvec2(0.5f, 0.06f), glm::fvec2(0.88f, 0.94f),
							   glm::fvec2(0.12f, 0.94f) }) };
		break;
	case IconGlyph::Wedge:
		shape = { fromPoints({ glm::fvec2(0.10f, 0.22f), glm::fvec2(0.92f, 0.50f),
							   glm::fvec2(0.10f, 0.78f) }) };
		break;
	case IconGlyph::Star4:
		shape = { starContour(centre, 0.44f, 0.14f, 4) };
		break;
	case IconGlyph::Star5:
		shape = { starContour(centre, 0.46f, 0.19f, 5) };
		break;
	case IconGlyph::Eye:
		shape = eyeShape();
		break;
	case IconGlyph::Flower:
		shape = flowerShape();
		break;
	case IconGlyph::Gear:
		shape = gearShape();
		break;
	case IconGlyph::Burst:
		shape = burstShape();
		break;
	case IconGlyph::Chevrons:
		shape = chevronsShape();
		break;
	case IconGlyph::Claw:
		shape = clawShape();
		break;
	case IconGlyph::None:
	case IconGlyph::Count:
		break;
	}

	// The reference builders were unit-box shapes, so the transform is a scale about the
	// centre plus a translation: no per-glyph origin to remember.
	if (scale != 1.0f || offset != glm::fvec2(0.0f)) {
		for (IconContour& contour : shape) {
			for (glm::fvec2& point : contour) point = centre + (point - centre) * scale + offset;
		}
	}
	return shape;
}

} // namespace Procedural
} // namespace Lotte

