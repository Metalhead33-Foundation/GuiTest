#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Encoded sRGB channel to linear light, per the standard transfer function.
float toLinearChannel(float channel) noexcept
{
	const float clamped = std::clamp(channel, 0.0f, 1.0f);
	return clamped <= 0.04045f ? clamped / 12.92f
		: std::pow((clamped + 0.055f) / 1.055f, 2.4f);
}

/// @brief Linear-light channel back to the encoded sRGB value.
float toEncodedChannel(float channel) noexcept
{
	const float clamped = std::clamp(channel, 0.0f, 1.0f);
	return clamped <= 0.0031308f ? clamped * 12.92f
		: 1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f;
}

/// @brief Linear-light RGB of a display-encoded colour.
glm::fvec3 linearRgb(const Text::Colour& colour) noexcept
{
	return glm::fvec3(toLinearChannel(colour.r), toLinearChannel(colour.g),
		toLinearChannel(colour.b));
}

/// @brief Re-encodes a linear-light colour, keeping @p alpha.
Text::Colour encodedColour(const glm::fvec3& linear, float alpha) noexcept
{
	return Text::Colour(toEncodedChannel(linear.r), toEncodedChannel(linear.g),
		toEncodedChannel(linear.b), alpha);
}

/**
 * @brief A colour with the same appearance moved to a target luminance.
 * @param colour Source colour.
 * @param target Luminance to reach, in `[0, 1]`.
 * @return Mixed toward white when brightening (in gamut, exact luminance), scaled when darkening
 *         (exact luminance, hue preserved); alpha kept.
 */
Text::Colour withLuminance(const Text::Colour& colour, float target) noexcept
{
	const float luminance = relativeLuminance(colour);
	if (target >= luminance) {
		if (luminance >= 1.0f) {
			return colour;
		}
		const float amount = std::clamp((target - luminance) / (1.0f - luminance), 0.0f, 1.0f);
		const glm::fvec3 linear = linearRgb(colour);
		return encodedColour(linear + (glm::fvec3(1.0f) - linear) * amount, colour.a);
	}
	if (luminance <= 0.0f) {
		return Text::Colour(0.0f, 0.0f, 0.0f, colour.a);
	}
	const float factor = std::clamp(target / luminance, 0.0f, 1.0f);
	return encodedColour(linearRgb(colour) * factor, colour.a);
}

} // namespace

float lineariseColourChannel(float channel) noexcept
{
	return toLinearChannel(channel);
}

float relativeLuminance(const Text::Colour& colour) noexcept
{
	const glm::fvec3 linear = linearRgb(colour);
	return 0.2126f * linear.r + 0.7152f * linear.g + 0.0722f * linear.b;
}

float contrastRatio(const Text::Colour& a, const Text::Colour& b) noexcept
{
	const float aLuminance = relativeLuminance(a);
	const float bLuminance = relativeLuminance(b);
	const float lighter = std::max(aLuminance, bLuminance);
	const float darker = std::min(aLuminance, bLuminance);
	return (lighter + 0.05f) / (darker + 0.05f);
}

bool isLargeText(const Text::TextAttributes& attributes) noexcept
{
	if (attributes.size >= largeTextPixels) {
		return true;
	}
	return attributes.isBold() && attributes.size >= largeBoldTextPixels;
}

float requiredTextContrast(const Text::TextAttributes& attributes, bool highContrast) noexcept
{
	const bool large = isLargeText(attributes);
	if (highContrast) {
		return large ? minimumHighContrastLargeTextContrast : minimumHighContrastTextContrast;
	}
	return large ? minimumLargeTextContrast : minimumNormalTextContrast;
}

Text::Colour ensureContrast(const Text::Colour& foreground, const Text::Colour& background,
	float minimumRatio) noexcept
{
	if (!(minimumRatio > 1.0f) || !std::isfinite(minimumRatio)) {
		return foreground;
	}
	if (contrastRatio(foreground, background) >= minimumRatio) {
		return foreground;
	}
	const float backgroundLuminance = relativeLuminance(background);
	const float foregroundLuminance = relativeLuminance(foreground);
	// The luminances that satisfy the ratio against this background form two half-lines; a failing
	// foreground sits strictly between them.
	const float lighterTarget = minimumRatio * (backgroundLuminance + 0.05f) - 0.05f;
	const float darkerTarget = (backgroundLuminance + 0.05f) / minimumRatio - 0.05f;
	const bool canLighten = lighterTarget <= 1.0f;
	const bool canDarken = darkerTarget >= 0.0f;
	if (!canLighten && !canDarken) {
		const Text::Colour white(1.0f, 1.0f, 1.0f, foreground.a);
		const Text::Colour black(0.0f, 0.0f, 0.0f, foreground.a);
		return contrastRatio(white, background) >= contrastRatio(black, background) ? white : black;
	}
	// Move the shorter distance: the nearer compliant luminance is the smaller change of look.
	float target = lighterTarget;
	if (canLighten && canDarken) {
		target = (lighterTarget - foregroundLuminance) <= (foregroundLuminance - darkerTarget)
			? lighterTarget : darkerTarget;
	} else if (canDarken) {
		target = darkerTarget;
	}
	target = std::clamp(target, 0.0f, 1.0f);
	Text::Colour candidate = withLuminance(foreground, target);
	// Float round trips can land a hair under the threshold; nudge away from the background a
	// bounded number of times before giving up on the near solution.
	const float nudge = target >= foregroundLuminance ? 1.0e-3f : -1.0e-3f;
	for (int attempt = 0; attempt < 8 && contrastRatio(candidate, background) < minimumRatio;
		 ++attempt) {
		target = std::clamp(target + nudge, 0.0f, 1.0f);
		candidate = withLuminance(foreground, target);
	}
	if (contrastRatio(candidate, background) < minimumRatio) {
		// The near solution did not survive the encoded round trip; the extremes are exact.
		const Text::Colour white(1.0f, 1.0f, 1.0f, foreground.a);
		const Text::Colour black(0.0f, 0.0f, 0.0f, foreground.a);
		const bool whiteWins = contrastRatio(white, background) >= contrastRatio(black, background);
		const Text::Colour extreme = whiteWins ? white : black;
		if (contrastRatio(extreme, background) >= minimumRatio) {
			candidate = extreme;
		}
	}
	return candidate;
}

Text::Colour blendTowards(const Text::Colour& colour, const Text::Colour& target,
	float amount) noexcept
{
	const float fraction = std::clamp(amount, 0.0f, 1.0f);
	return Text::Colour(colour.r + (target.r - colour.r) * fraction,
		colour.g + (target.g - colour.g) * fraction,
		colour.b + (target.b - colour.b) * fraction,
		colour.a + (target.a - colour.a) * fraction);
}

Text::Colour disabledForeground(const Text::Colour& foreground, const Text::Colour& surface,
	float floor) noexcept
{
	return ensureContrast(blendTowards(foreground, surface, 0.45f), surface, floor);
}

Text::Colour disabledTint(const Text::Colour& tint) noexcept
{
	Text::Colour dimmed = blendTowards(tint, Text::Colour(0.0f, 0.0f, 0.0f, tint.a), 0.45f);
	dimmed.a = tint.a * 0.75f;
	return dimmed;
}

} // namespace Gui
} // namespace Lotte

