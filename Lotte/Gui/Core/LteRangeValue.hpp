#ifndef LTERANGEVALUE_HPP
#define LTERANGEVALUE_HPP
/**
 * @file LteRangeValue.hpp
 * @brief The clamp-and-snap value model every range control shares.
 *
 * `Slider` had this arithmetic first, spelled out in its own members; a dial, a scroll bar and a
 * progress bar need exactly the same rules - clamp into `[minimum, maximum]`, snap to a step that
 * is *relative to the minimum* (so `[0.2, 1]` with step `0.2` lands on 0.2/0.4/...), and a
 * degenerate range that collapses instead of dividing by zero. Copying those rules three times is
 * the kind of duplicate `docs/REUSE.md` exists to stop, so they live here once and the controls
 * hold a @ref Lotte::Gui::RangeValue.
 *
 * @section lte_range_value_no_signal Why there is no signal here
 *
 * "Did the value change?" is the answer @ref Lotte::Gui::RangeValue::setValue returns, not an event: the
 * *widget* owns its notifications (`Slider::valueChanged` and friends), because a signal's
 * arguments (which widget? which consumer?) are a widget's business. A model that emitted would
 * have to know about widget lifetimes, which is how a model becomes a second widget base.
 *
 * @section lte_range_value_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the `[0, 1]` clamp | `Elv::Util::clamp01` (`Elvavena/Util/Math/ElvMathUtil.hpp`) | another clamp |
 * | the clamp/snap policy | extracted from `Slider` - the same code, moved | a second rounding rule |
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

/**
 * @brief A value inside a range, with an optional snap step.
 *
 * The stored value is always normalised: a caller can set `1e9` or `-3` and read back the
 * clamped, snapped value. `fraction()`/`valueAtFraction()` are the pointer mapping every control
 * draws its handle from, so a slider, a dial and a scroll bar agree on where "half way" is.
 */
struct RangeValue {
	/** @brief Value at fraction 0. */
	float minimum = 0.0f;
	/** @brief Value at fraction 1. */
	float maximum = 1.0f;
	/** @brief Snap granularity measured from @ref minimum; `0` means continuous. */
	float step = 0.0f;

	/**
	 * @brief Replaces the bounds and the snap, then re-normalises the value.
	 * @param newMinimum Value at fraction 0.
	 * @param newMaximum Value at fraction 1; a maximum below the minimum is swapped.
	 * @param newStep Snap granularity; a negative step means "no snapping".
	 */
	void setRange(float newMinimum, float newMaximum, float newStep = 0.0f) noexcept
	{
		if (newMaximum < newMinimum) {
			std::swap(newMinimum, newMaximum);
		}
		minimum = newMinimum;
		maximum = newMaximum;
		step = newStep > 0.0f ? newStep : 0.0f;
		stored = normalise(stored);
	}

	/**
	 * @brief Clamps @p candidate and snaps it to @ref step.
	 * @param candidate Requested value.
	 * @return The value that would be stored.
	 */
	[[nodiscard]] float normalise(float candidate) const noexcept
	{
		if (maximum <= minimum) {
			return minimum;
		}
		float result = std::clamp(candidate, minimum, maximum);
		if (step > 0.0f) {
			// Snapping is relative to the minimum, so a `[0.2, 1]` range with a 0.2 step lands
			// on 0.2 / 0.4 / ... rather than on multiples of 0.2 from zero.
			const float steps = std::round((result - minimum) / step);
			result = std::clamp(minimum + steps * step, minimum, maximum);
		}
		return result;
	}

	/** @brief The stored, already normalised value. */
	[[nodiscard]] float value() const noexcept { return stored; }

	/**
	 * @brief Stores @p candidate if it survives normalisation.
	 * @param candidate Requested value.
	 * @return True when the stored value actually changed.
	 */
	bool setValue(float candidate) noexcept
	{
		const float normalised = normalise(candidate);
		if (normalised == stored) {
			return false;
		}
		stored = normalised;
		return true;
	}

	/** @brief Position of the value in `[0, 1]`; zero for a degenerate range. */
	[[nodiscard]] float fraction() const noexcept
	{
		if (maximum <= minimum) {
			return 0.0f;
		}
		return Elv::Util::clamp01((stored - minimum) / (maximum - minimum));
	}

	/** @brief The value at @p fraction, snapped like @ref setValue. */
	[[nodiscard]] float valueAtFraction(float fractionOfValue) const noexcept
	{
		const float clamped = Elv::Util::clamp01(fractionOfValue);
		return normalise(minimum + clamped * (maximum - minimum));
	}

	/** @brief True when the range has no width. */
	[[nodiscard]] bool empty() const noexcept { return !(maximum > minimum); }

private:
	/** @brief The normalised value; only @ref setRange and @ref setValue write it. */
	float stored = 0.0f;
};

} // namespace Gui
} // namespace Lotte

#endif // LTERANGEVALUE_HPP
