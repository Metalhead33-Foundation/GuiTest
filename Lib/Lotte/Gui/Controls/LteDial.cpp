#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/** @brief One full turn. */
constexpr float kTwoPi = 6.28318530718f;

/// @brief Unit direction of a screen angle (`0` is right, the angle grows clockwise).
glm::fvec2 directionOf(float angle) noexcept
{
	return glm::fvec2(static_cast<float>(std::cos(angle)),
					  static_cast<float>(std::sin(angle)));
}

} // namespace

Dial::Dial(DialStyle style_)
	: style(style_)
{
	// A dial is usable unless the caller says otherwise, like every other control here.
	setFlag(true, WidgetStateFlag::Enabled);
}

glm::fvec2 Dial::centre() const noexcept
{
	return glm::min(topLeft(), bottomRight()) + glm::abs(bottomRight() - topLeft()) * 0.5f;
}

float Dial::radius() const noexcept
{
	const glm::fvec2 extent = glm::abs(bottomRight() - topLeft());
	return std::min(extent.x, extent.y) * 0.5f;
}

float Dial::angleForFraction(float fractionOfValue) const noexcept
{
	const float t = Elv::Util::clamp01(fractionOfValue);
	return style.startAngle + t * (style.endAngle - style.startAngle);
}

float Dial::angleAt(const glm::fvec2& offset) const noexcept
{
	// `offset` is widget-local; the local centre is half the extent regardless of corner order.
	const glm::fvec2 localCentre = glm::abs(bottomRight() - topLeft()) * 0.5f;
	const glm::fvec2 delta = offset - localCentre;
	float angle = static_cast<float>(std::atan2(delta.y, delta.x));
	if (angle < 0.0f) {
		angle += kTwoPi;
	}
	return angle;
}

float Dial::fractionAt(const glm::fvec2& offset) const noexcept
{
	float start = std::fmod(style.startAngle, kTwoPi);
	if (start < 0.0f) {
		start += kTwoPi;
	}
	const float span = style.endAngle - style.startAngle;
	if (!(span > 0.0f)) {
		return 0.0f;
	}
	const float end = start + span;
	float angle = angleAt(offset);
	if (angle < start) {
		// Below the numeric start can mean two things: an angle inside the sweep after wrapping
		// past 2pi (a dial whose arc spans 360 degrees of screen), or the gap between the maximum
		// and the minimum. The wrapped angle decides, and a gap pointer snaps to the nearer end so
		// dragging past an end cannot flip the value.
		const float wrapped = angle + kTwoPi;
		if (wrapped <= end) {
			angle = wrapped;
		} else {
			angle = (wrapped - end) < (start - angle) ? end : start;
		}
	}
	return Elv::Util::clamp01((angle - start) / span);
}

glm::fvec2 Dial::pointerTip() const noexcept
{
	return centre() + directionOf(angleForFraction(fraction())) * (radius() * style.pointerLength);
}

bool Dial::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				   std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return true;
	}
	if (state != 0) {
		setFlag(true, WidgetStateFlag::Clicked);
		setValue(valueAtFraction(fractionAt(offset)));
		return true;
	}
	if (isDown()) {
		setValue(valueAtFraction(fractionAt(offset)));
	}
	setFlag(false, WidgetStateFlag::Clicked);
	return true;
}

void Dial::onPointerMove(const glm::fvec2& offset)
{
	if (isDown()) {
		setValue(valueAtFraction(fractionAt(offset)));
	}
}

glm::fvec4 Dial::faceColour() const noexcept
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return style.faceDisabled;
	}
	if (isDown()) {
		return style.faceHover;
	}
	if (getFlag(WidgetStateFlag::InMouseFocus)) {
		return style.faceHover;
	}
	return style.face;
}

void Dial::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 centrePoint = centre();
	const float dialRadius = radius();

	// The face: a themed knob skin, or a flat quad. A theme makes it round; the fallback is the
	// cheapest shape that still reads as "a control is here".
	bool faceFromTheme = false;
	if (themedTheme != nullptr) {
		if (const auto skin = themedTheme->skin(ThemeElement::Dial, state())) {
			// A dial face can be a framed piece of art too; the shared path keeps any authored bands
			// at their source size and falls back to one quad when the skin has no slice.
			drawSkin(renderer, *skin, minimum, maximum);
			faceFromTheme = true;
		}
	} else {
		ColouredQuad face;
		face.topLeft = minimum;
		face.bottomRight = maximum;
		face.colour = faceColour();
		renderer.render(face);
	}

	if (dialRadius <= 0.0f) {
		return;
	}

	// A thin ring is the fallback's way of making the control read as round even when the face
	// skin is a gem or a simple quad. It is painting only; the angle and value logic do not know
	// whether a gear, a speedometer or a gem is drawn.
	if (!faceFromTheme && style.ringSegments >= 3 && style.ringThickness > 0.0f) {
		const float ringRadius = dialRadius * style.ringRadius;
		for (int index = 0; index < style.ringSegments; ++index) {
			const float first = kTwoPi * static_cast<float>(index)
				/ static_cast<float>(style.ringSegments);
			const float second = kTwoPi * static_cast<float>(index + 1)
				/ static_cast<float>(style.ringSegments);
			ColouredLine segment;
			segment.position[0] = centrePoint + directionOf(first) * ringRadius;
			segment.position[1] = centrePoint + directionOf(second) * ringRadius;
			segment.colour = style.ring;
			segment.thickness = style.ringThickness;
			renderer.render(segment);
		}
	}

	// Ticks: lines along the same arc the value travels on. A discrete dial puts one tick on every
	// stop, so the gear's teeth and the values it can select are the same list; a continuous dial
	// uses the evenly spaced `tickCount`.
	const bool stopped = range.discrete();
	const int tickCount = stopped ? static_cast<int>(range.stopCount()) : style.tickCount;
	const std::optional<ThemeSkin> tickSkin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::DialTick, state()) : std::nullopt;
	const std::optional<ThemeSkin> needleSkin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::DialNeedle, state()) : std::nullopt;
	const auto drawSprite = [&renderer](const ThemeSkin& skin, const glm::fvec2& topLeft,
		const glm::fvec2& topRight, const glm::fvec2& bottomLeft,
		const glm::fvec2& bottomRight) {
		ColouredTexturedQuadCorners sprite;
		sprite.position[0] = topLeft;
		sprite.position[1] = topRight;
		sprite.position[2] = bottomLeft;
		sprite.position[3] = bottomRight;
		sprite.uv[0] = glm::fvec2(skin.uv[0].x, skin.uv[0].y);
		sprite.uv[1] = glm::fvec2(skin.uv[1].x, skin.uv[0].y);
		sprite.uv[2] = glm::fvec2(skin.uv[0].x, skin.uv[1].y);
		sprite.uv[3] = glm::fvec2(skin.uv[1].x, skin.uv[1].y);
		sprite.binding = skin.binding;
		sprite.colour = skin.tint;
		renderer.render(sprite);
	};

	if (style.tickCount != 0) {
		for (int index = 0; index < tickCount; ++index) {
			const float t = stopped
				? range.stopFraction(static_cast<std::size_t>(index))
				: (tickCount <= 1 ? 0.0f
					: static_cast<float>(index) / static_cast<float>(tickCount - 1));
			const glm::fvec2 direction = directionOf(angleForFraction(t));
			const glm::fvec2 outer = centrePoint + direction * (dialRadius * style.tickRadius);
			const glm::fvec2 inner = centrePoint
				+ direction * (dialRadius * (style.tickRadius - style.tickLength));
			if (tickSkin.has_value() && tickSkin->binding.texture != 0) {
				const glm::fvec2 across(-direction.y, direction.x);
				const float half = std::max(style.tickThickness, 1.0f) * 0.5f;
				drawSprite(*tickSkin, outer - across * half, outer + across * half,
					inner - across * half, inner + across * half);
			} else {
				ColouredLine tick;
				tick.position[0] = outer;
				tick.position[1] = inner;
				tick.colour = style.ticks;
				tick.thickness = style.tickThickness;
				renderer.render(tick);
			}
		}
	}

	// The needle. A themed needle is the same SDF blade rendered through an angled quad.
	const glm::fvec2 needleDirection = directionOf(angleForFraction(fraction()));
	const glm::fvec2 pivot = centrePoint + needleDirection * (dialRadius * style.pointerInset);
	const glm::fvec2 tip = centrePoint + needleDirection * (dialRadius * style.pointerLength);
	if (needleSkin.has_value() && needleSkin->binding.texture != 0) {
		const glm::fvec2 across(-needleDirection.y, needleDirection.x);
		const float half = std::max(style.pointerThickness, 1.0f) * 0.5f;
		drawSprite(*needleSkin, tip - across * half, tip + across * half,
			pivot - across * half, pivot + across * half);
	} else {
		ColouredLine needle;
		needle.position[0] = pivot;
		needle.position[1] = tip;
		needle.colour = style.pointer;
		needle.thickness = style.pointerThickness;
		renderer.render(needle);
	}
}

void Dial::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void Dial::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void Dial::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

} // namespace Gui
} // namespace Lotte
