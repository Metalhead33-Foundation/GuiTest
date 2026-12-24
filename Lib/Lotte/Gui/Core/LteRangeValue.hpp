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
#include <cstddef>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief A value inside a range, with an optional snap step or explicit stops.
 *
 * The stored value is always normalised: a caller can set `1e9` or `-3` and read back the
 * clamped, snapped value. `fraction()`/`valueAtFraction()` are the pointer mapping every control
 * draws its handle from, so a slider, a dial and a scroll bar agree on where "half way" is.
 *
 * @section lte_range_value_stops Explicit stops
 *
 * A range may instead be a finite, sorted list of permitted values. This is the small-enum
 * form of a range control: `{1, 5, 15, 100}` is four positions on the track, not a linear
 * numeric interval. Stops are equally spaced in *fraction* (index / (n - 1)) even when their
 * numeric values are not, so a slider's teeth and a dial's ticks line up with the values they
 * select. `setRange()` clears the stops again; `step` is ignored while stops are present.
 */
struct RangeValue {
	/** @brief Value at fraction 0. */
	float minimum = 0.0f;
	/** @brief Value at fraction 1. */
	float maximum = 1.0f;
	/** @brief Snap granularity measured from @ref minimum; `0` means continuous. */
	float step = 0.0f;
	/** @brief Sorted explicit stops; fewer than two means "use the continuous range". */
	std::vector<float> stops;

	/**
	 * @brief Replaces the bounds and the snap, then re-normalises the value.
	 * @param newMinimum Value at fraction 0.
	 * @param newMaximum Value at fraction 1; a maximum below the minimum is swapped.
	 * @param newStep Snap granularity; a negative step means "no snapping".
	 *
	 * This clears the @ref stops list: a continuous range and a finite choice list are
	 * alternatives, not two snap rules layered on one another.
	 */
	void setRange(float newMinimum, float newMaximum, float newStep = 0.0f) noexcept
	{
		stops.clear();
		if (newMaximum < newMinimum) {
			std::swap(newMinimum, newMaximum);
		}
		minimum = newMinimum;
		maximum = newMaximum;
		step = newStep > 0.0f ? newStep : 0.0f;
		stored = normalise(stored);
	}

	/**
	 * @brief Replaces the range with an explicit, sorted stop list.
	 * @param newStops Values in any order; non-finite entries and duplicates are removed.
	 *
	 * Fewer than two usable values clears the stops and leaves the current continuous range
	 * alone. A successful call sets @ref minimum and @ref maximum to the first and last stop and
	 * removes the numeric step, because the stops are the snap rule.
	 */
	void setStops(std::vector<float> newStops)
	{
		newStops.erase(std::remove_if(newStops.begin(), newStops.end(),
			[](float value) { return !std::isfinite(value); }), newStops.end());
		std::sort(newStops.begin(), newStops.end());
		newStops.erase(std::unique(newStops.begin(), newStops.end()), newStops.end());
		if (newStops.size() < 2) {
			stops.clear();
			return;
		}
		stops = std::move(newStops);
		minimum = stops.front();
		maximum = stops.back();
		step = 0.0f;
		stored = normalise(stored);
	}

	/** @brief Removes explicit stops, leaving the current continuous range in force. */
	void clearStops() noexcept
	{
		stops.clear();
		stored = normalise(stored);
	}

	/** @brief True when the range is a finite list of explicit values. */
	[[nodiscard]] bool discrete() const noexcept { return stops.size() >= 2; }

	/** @brief Number of explicit stops; zero for a continuous range. */
	[[nodiscard]] std::size_t stopCount() const noexcept { return stops.size(); }

	/** @brief Stop at @p index, clamped into the list; zero when the range is continuous. */
	[[nodiscard]] float stopValue(std::size_t index) const noexcept
	{
		if (stops.empty()) {
			return 0.0f;
		}
		return stops[std::min(index, stops.size() - 1)];
	}

	/** @brief The stop's equally spaced fraction in `[0, 1]`. */
	[[nodiscard]] float stopFraction(std::size_t index) const noexcept
	{
		if (!discrete()) {
			return 0.0f;
		}
		const std::size_t clamped = std::min(index, stops.size() - 1);
		return static_cast<float>(clamped) / static_cast<float>(stops.size() - 1);
	}

	/** @brief Index of the stop nearest to the stored value. */
	[[nodiscard]] std::size_t stopIndex() const noexcept
	{
		if (!discrete()) {
			return 0;
		}
		std::size_t best = 0;
		float bestDistance = std::abs(stored - stops.front());
		for (std::size_t index = 1; index < stops.size(); ++index) {
			const float distance = std::abs(stored - stops[index]);
			if (distance < bestDistance) {
				bestDistance = distance;
				best = index;
			}
		}
		return best;
	}

	/**
	 * @brief Clamps @p candidate and snaps it to @ref step or the nearest explicit stop.
	 * @param candidate Requested value.
	 * @return The value that would be stored.
	 */
	[[nodiscard]] float normalise(float candidate) const noexcept
	{
		if (discrete()) {
			if (!std::isfinite(candidate)) {
				return stops.front();
			}
			std::size_t best = 0;
			float bestDistance = std::abs(candidate - stops.front());
			for (std::size_t index = 1; index < stops.size(); ++index) {
				const float distance = std::abs(candidate - stops[index]);
				if (distance < bestDistance) {
					bestDistance = distance;
					best = index;
				}
			}
			return stops[best];
		}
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
		if (discrete()) {
			return stopFraction(stopIndex());
		}
		if (maximum <= minimum) {
			return 0.0f;
		}
		return Elv::Util::clamp01((stored - minimum) / (maximum - minimum));
	}

	/** @brief The value at @p fraction, snapped like @ref setValue. */
	[[nodiscard]] float valueAtFraction(float fractionOfValue) const noexcept
	{
		const float clamped = Elv::Util::clamp01(fractionOfValue);
		if (discrete()) {
			const std::size_t index = static_cast<std::size_t>(
				std::lround(clamped * static_cast<float>(stops.size() - 1)));
			return stops[std::min(index, stops.size() - 1)];
		}
		return normalise(minimum + clamped * (maximum - minimum));
	}

	/** @brief True when the range has no width. */
	[[nodiscard]] bool empty() const noexcept
	{
		return discrete() ? false : !(maximum > minimum);
	}

private:
	/** @brief The normalised value; only @ref setRange and @ref setValue write it. */
	float stored = 0.0f;
};

} // namespace Gui
} // namespace Lotte

#endif // LTERANGEVALUE_HPP
