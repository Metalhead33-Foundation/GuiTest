#include <Lotte/Gui/Controls/LteResourceBar.hpp>
#include <Lotte/Gui/Core/LteGuiTransform.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

ResourceBar::ResourceBar(ResourceBarShape shape)
	: shape_(shape)
{
	setFlag(true, WidgetStateFlag::Enabled);
	trail_.setImmediate(value_);
	trail_.holdSeconds = 0.35f;
	trail_.drainSpeed = 80.0f;
}

float ResourceBar::normalize(float v) const noexcept
{
	const float span = max_ - min_;
	if (span <= 1e-6f) {
		return 0.0f;
	}
	return std::clamp((v - min_) / span, 0.0f, 1.0f);
}

void ResourceBar::setRange(float minValue, float maxValue)
{
	min_ = minValue;
	max_ = std::max(minValue, maxValue);
	value_ = std::clamp(value_, min_, max_);
	trail_.current = std::clamp(trail_.current, min_, max_);
	trail_.trailing = std::clamp(trail_.trailing, min_, max_);
}

void ResourceBar::setValue(float newValue, bool immediate)
{
	const float clamped = std::clamp(newValue, min_, max_);
	value_ = clamped;
	if (immediate) {
		trail_.setImmediate(clamped);
	} else {
		trail_.setValue(clamped);
	}
}

float ResourceBar::fraction() const noexcept
{
	return normalize(value_);
}

float ResourceBar::trailingFraction() const noexcept
{
	return normalize(trail_.trailing);
}

void ResourceBar::setTrailTiming(float holdSeconds, float drainRatePerSecond) noexcept
{
	trail_.holdSeconds = std::max(0.0f, holdSeconds);
	trail_.drainSpeed = std::max(0.0f, drainRatePerSecond);
}

void ResourceBar::setTextFormatter(std::function<std::string(float value, float max)> formatter)
{
	formatter_ = std::move(formatter);
}

void ResourceBar::timedUpdate(float deltaSeconds)
{
	trail_.advance(deltaSeconds);
}

std::string ResourceBar::resolvedText() const
{
	if (formatter_) {
		return formatter_(value_, max_);
	}
	return overlayText_;
}

AccessibleInfo ResourceBar::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = AccessibleRole::ProgressBar;
	info.value = std::to_string(static_cast<int>(std::round(fraction() * 100.0f))) + "%";
	return info;
}

void ResourceBar::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float w = br.x - tl.x;
	const float h = br.y - tl.y;
	if (w <= 0.0f || h <= 0.0f) {
		return;
	}

	const float frac = fraction();
	const float trailFrac = trailingFraction();

	if (shape_ == ResourceBarShape::RadialArc) {
		const glm::fvec2 center = (tl + br) * 0.5f;
		const float outerR = std::min(w, h) * 0.5f;
		const float innerR = outerR * std::clamp(style_.arcInnerRatio, 0.0f, 0.95f);

		SdfArc track;
		track.centre = center;
		track.innerRadius = innerR;
		track.outerRadius = outerR;
		track.startAngleRadians = style_.arcStartRadians;
		track.sweepAngleRadians = style_.arcSweepRadians;
		track.fillColour = style_.trackColour;
		track.borderWidth = style_.borderWidth;
		track.borderColour = style_.borderColour;
		renderer.render(track);

		if (trailFrac > frac + 1e-4f) {
			SdfArc trailArc;
			trailArc.centre = center;
			trailArc.innerRadius = innerR;
			trailArc.outerRadius = outerR;
			trailArc.startAngleRadians = style_.arcStartRadians;
			trailArc.sweepAngleRadians = style_.arcSweepRadians * trailFrac;
			trailArc.fillColour = style_.damageTrailColour;
			renderer.render(trailArc);
		} else if (frac > trailFrac + 1e-4f) {
			SdfArc healArc;
			healArc.centre = center;
			healArc.innerRadius = innerR;
			healArc.outerRadius = outerR;
			healArc.startAngleRadians = style_.arcStartRadians;
			healArc.sweepAngleRadians = style_.arcSweepRadians * frac;
			healArc.fillColour = style_.healTrailColour;
			renderer.render(healArc);
		}

		const float activeFrac = (frac > trailFrac + 1e-4f) ? trailFrac : frac;
		if (activeFrac > 1e-4f) {
			SdfArc fillArc;
			fillArc.centre = center;
			fillArc.innerRadius = innerR;
			fillArc.outerRadius = outerR;
			fillArc.startAngleRadians = style_.arcStartRadians;
			fillArc.sweepAngleRadians = style_.arcSweepRadians * activeFrac;
			fillArc.fillColour = style_.fillColour;
			renderer.render(fillArc);
		}
	} else {
		const bool angled = (shape_ == ResourceBarShape::Angled);
		if (angled) {
			GuiTransform2D skew;
			skew.skewRadians = glm::fvec2(style_.skewRadians, 0.0f);
			renderer.pushTransform(skew.matrix((tl + br) * 0.5f));
		}

		SdfRect track;
		track.topLeft = tl;
		track.bottomRight = br;
		track.cornerRadii = glm::fvec4(std::max(0.0f, style_.cornerRadius));
		track.fillColour = style_.trackColour;
		track.borderWidth = std::max(0.0f, style_.borderWidth);
		track.borderColour = style_.borderColour;
		renderer.render(track);

		const auto subRect = [&](float f) {
			if (shape_ == ResourceBarShape::Vertical) {
				return std::pair<glm::fvec2, glm::fvec2>{
					glm::fvec2(tl.x, br.y - h * f), br
				};
			}
			return std::pair<glm::fvec2, glm::fvec2>{
				tl, glm::fvec2(tl.x + w * f, br.y)
			};
		};

		if (trailFrac > frac + 1e-4f) {
			const auto [rTl, rBr] = subRect(trailFrac);
			ColouredQuad lag;
			lag.topLeft = rTl;
			lag.bottomRight = rBr;
			lag.colour = style_.damageTrailColour;
			renderer.render(lag);
		} else if (frac > trailFrac + 1e-4f) {
			const auto [rTl, rBr] = subRect(frac);
			ColouredQuad heal;
			heal.topLeft = rTl;
			heal.bottomRight = rBr;
			heal.colour = style_.healTrailColour;
			renderer.render(heal);
		}

		const float primaryFrac = (frac > trailFrac + 1e-4f) ? trailFrac : frac;
		if (primaryFrac > 1e-4f) {
			const auto [fTl, fBr] = subRect(primaryFrac);
			SdfRect fill;
			fill.topLeft = fTl;
			fill.bottomRight = fBr;
			fill.cornerRadii = glm::fvec4(std::max(0.0f, style_.cornerRadius));
			fill.fillColour = style_.fillColour;
			fill.fillBottomColour = style_.fillBottomColour;
			renderer.render(fill);
		}

		if (style_.segments > 1) {
			const float halfNotch = std::max(0.5f, style_.notchWidth * 0.5f);
			for (std::uint32_t i = 1; i < style_.segments; ++i) {
				const float t = float(i) / float(style_.segments);
				ColouredQuad notch;
				if (shape_ == ResourceBarShape::Vertical) {
					const float y = br.y - h * t;
					notch.topLeft = glm::fvec2(tl.x, y - halfNotch);
					notch.bottomRight = glm::fvec2(br.x, y + halfNotch);
				} else {
					const float x = tl.x + w * t;
					notch.topLeft = glm::fvec2(x - halfNotch, tl.y);
					notch.bottomRight = glm::fvec2(x + halfNotch, br.y);
				}
				notch.colour = style_.notchColour;
				renderer.render(notch);
			}
		}

		if (angled) {
			renderer.popTransform();
		}
	}

	if (style_.showOverlayText && textPainter_) {
		const std::string text = resolvedText();
		if (!text.empty()) {
			TextBlock block;
			block.text = text;
			block.attributes.colour = style_.textColour;
			block.attributes.size = 13.0f;
			block.attributes.bold = true;
			block.topLeft = tl;
			block.bottomRight = br;
			block.align = LabelAlign::Centre;
			textPainter_(block, renderer);
		}
	}
}

} // namespace Gui
} // namespace Lotte
