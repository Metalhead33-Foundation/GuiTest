#ifndef LTETWEEN_HPP
#define LTETWEEN_HPP
/**
 * @file LteTween.hpp
 * @brief Continuous property tweening, damped springs and trailing-delta gauges.
 *
 * Complements the discrete sprite-frame graphs (`WidgetAnimationGraph`,
 * `LabelAnimationGraph`) with smooth time-driven interpolation for opacity, tint,
 * transforms and scalar values. Reuses @ref Elv::Util::Interpolation::lerp.
 */

#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace Lotte {
namespace Gui {

class Widget;

/** @brief Normalized easing curve applied to tween progress `t` in `[0, 1]`. */
enum class EasingFunction : std::uint8_t {
	Linear,     /**< Constant velocity. */
	QuadIn,     /**< Accelerating quadratic. */
	QuadOut,    /**< Decelerating quadratic. */
	QuadInOut,  /**< Smooth quadratic S-curve. */
	CubicIn,    /**< Accelerating cubic. */
	CubicOut,   /**< Decelerating cubic. */
	CubicInOut, /**< Smooth cubic S-curve. */
	ExpoIn,     /**< Sharp exponential acceleration. */
	ExpoOut,    /**< Fast start with crisp settle. */
	ExpoInOut,  /**< Symmetric exponential S-curve. */
	BackOut,    /**< Slight overshoot past `1` before settling. */
	BackInOut,  /**< Anticipation + overshoot S-curve. */
	BounceOut   /**< Decaying elastic bounces landing at `1`. */
};

/**
 * @brief Evaluates @p easing at normalized time @p t (clamped to `[0, 1]`).
 * @return Exact `0` at `t <= 0` and exact `1` at `t >= 1`.
 */
MH_LOTTE_API float evaluateEasing(EasingFunction easing, float t) noexcept;

/** @brief Physical parameters of a damped harmonic oscillator. */
struct SpringParams {
	/** @brief Spring stiffness constant (`k`). */
	float stiffness = 180.0f;
	/** @brief Damping coefficient (`c`). */
	float damping = 20.0f;
	/** @brief Mass (`m`); clamped positive during integration. */
	float mass = 1.0f;
	/** @brief Distance and velocity threshold below which the spring snaps to rest. */
	float restEpsilon = 1e-3f;

	/** @brief Returns a critically damped spring tuned to @p frequencyHz. */
	[[nodiscard]] static SpringParams criticallyDamped(float frequencyHz = 4.0f) noexcept
	{
		const float freq = std::max(frequencyHz, 0.1f);
		constexpr float twoPi = 6.28318530718f;
		const float omega = twoPi * freq;
		SpringParams out;
		out.mass = 1.0f;
		out.stiffness = omega * omega;
		out.damping = 2.0f * omega;
		out.restEpsilon = 1e-3f;
		return out;
	}
};

/** @brief Scalar damped spring state with substepped semi-implicit Euler integration. */
struct MH_LOTTE_API SpringState {
	/** @brief Current spring position. */
	float value = 0.0f;
	/** @brief Current spring velocity. */
	float velocity = 0.0f;
	/** @brief Equilibrium target position. */
	float target = 0.0f;

	/**
	 * @brief Advances the spring by @p deltaSeconds.
	 * @return `true` while still moving; `false` once snapped cleanly to @ref target.
	 */
	bool advance(float deltaSeconds, const SpringParams& params = {}) noexcept;
};

/**
 * @brief Damage/heal lag bar value (e.g. health bars with a trailing white/red drain).
 *
 * Dropping @ref current holds @ref trailing steady for @ref holdSeconds before draining
 * toward @ref current at @ref drainSpeed units/second. Increasing @ref current snaps
 * @ref trailing up immediately so heals never lag behind.
 */
struct MH_LOTTE_API TrailingDeltaValue {
	/** @brief Instant authoritative value. */
	float current = 0.0f;
	/** @brief Delayed visual bar value catching up after decreases. */
	float trailing = 0.0f;
	/** @brief Seconds to hold @ref trailing before draining after a decrease. */
	float holdSeconds = 0.35f;
	/** @brief Drain rate in units per second once the hold expires. */
	float drainSpeed = 0.75f;
	/** @brief Remaining hold time in seconds. */
	float holdRemaining = 0.0f;

	/** @brief Sets both @ref current and @ref trailing immediately with zero hold. */
	void setImmediate(float value) noexcept;
	/** @brief Updates @ref current, triggering a trailing hold on decrease. */
	void setValue(float value) noexcept;
	/**
	 * @brief Advances the hold countdown and drain.
	 * @return `true` while @ref trailing is still catching up to @ref current.
	 */
	bool advance(float deltaSeconds) noexcept;
};

/** @brief Opaque handle identifying one active tween or spring (`0` = invalid). */
using TweenHandle = std::uint64_t;

/** @brief Logical property slot used for clean mid-flight retargeting per widget. */
enum class TweenProperty : std::uint8_t {
	Custom,
	Opacity,
	Tint,
	Translation,
	Scale,
	Rotation,
	Skew,
	Scalar
};

/** @brief Repetition strategy after one tween duration elapses. */
enum class TweenLoopMode : std::uint8_t {
	Once,     /**< Stop at `t = 1`. */
	Loop,     /**< Wrap back to `t = 0`. */
	PingPong  /**< Reverse direction at each endpoint. */
};

/** @brief Timing, easing and completion options for a tween. */
struct TweenOptions {
	/** @brief Duration of one forward pass in seconds. */
	float duration = 0.2f;
	/** @brief Initial delay before motion begins, in seconds. */
	float delay = 0.0f;
	/** @brief Curve mapping linear progress to eased progress. */
	EasingFunction easing = EasingFunction::CubicOut;
	/** @brief Repetition behaviour. */
	TweenLoopMode loopMode = TweenLoopMode::Once;
	/**
	 * @brief Extra cycles beyond the first pass (`0` = play once for `Once`;
	 *        for `Loop`/`PingPong`, `0` repeats forever, `> 0` repeats that many extra times).
	 */
	std::uint32_t repeatCount = 0;
	/** @brief Optional callback invoked once when the tween finishes normally. */
	std::function<void()> onComplete;
};

/**
 * @brief Non-owning scheduler for continuous property tweens and damped springs.
 *
 * Adding a new tween with the same non-null `(targetKey, property)` automatically
 * cancels the previous one so rapid hover/focus flips retarget seamlessly.
 * `advance()` snapshots/defers completion callbacks so callbacks may safely spawn or
 * cancel tweens mid-tick.
 */
class MH_LOTTE_API TweenManager {
public:
	TweenManager() = default;

	/** @brief Animates a scalar from @p from to @p to. */
	TweenHandle tweenScalar(const void* targetKey, float from, float to,
							std::function<void(float)> setter,
							TweenOptions options = {},
							TweenProperty property = TweenProperty::Scalar);

	/** @brief Animates a `vec2` from @p from to @p to. */
	TweenHandle tweenVec2(const void* targetKey, glm::fvec2 from, glm::fvec2 to,
						  std::function<void(const glm::fvec2&)> setter,
						  TweenOptions options = {},
						  TweenProperty property = TweenProperty::Custom);

	/** @brief Animates a `vec4` (e.g. colour tint) from @p from to @p to. */
	TweenHandle tweenVec4(const void* targetKey, glm::fvec4 from, glm::fvec4 to,
						  std::function<void(const glm::fvec4&)> setter,
						  TweenOptions options = {},
						  TweenProperty property = TweenProperty::Custom);

	/** @brief Drives a scalar toward @p targetValue with a damped spring. */
	TweenHandle springScalar(const void* targetKey, float initialValue, float targetValue,
							 std::function<void(float)> setter,
							 SpringParams params = {},
							 std::function<void()> onComplete = {},
							 TweenProperty property = TweenProperty::Scalar);

	/// @name Widget convenience helpers
	///@{
	/** @brief Tweens `widget.opacity()` toward @p targetOpacity. */
	TweenHandle animateOpacity(Widget& widget, float targetOpacity, TweenOptions options = {});
	/** @brief Tweens `widget.tint()` toward @p targetTint. */
	TweenHandle animateTint(Widget& widget, const glm::fvec4& targetTint, TweenOptions options = {});
	/** @brief Tweens `widget.transform().translation` toward @p targetOffset. */
	TweenHandle animateTranslation(Widget& widget, const glm::fvec2& targetOffset,
								   TweenOptions options = {});
	/** @brief Tweens `widget.transform().scale` toward @p targetScale. */
	TweenHandle animateScale(Widget& widget, const glm::fvec2& targetScale,
							 TweenOptions options = {});
	/** @brief Tweens `widget.transform().rotationRadians` toward @p targetRadians. */
	TweenHandle animateRotation(Widget& widget, float targetRadians, TweenOptions options = {});
	/** @brief Drives `widget.transform().scale` toward @p targetScale using a damped spring. */
	TweenHandle springScale(Widget& widget, const glm::fvec2& targetScale,
							SpringParams params = {});
	/** @brief Drives `widget.transform().translation` toward @p targetOffset using a damped spring. */
	TweenHandle springTranslation(Widget& widget, const glm::fvec2& targetOffset,
								  SpringParams params = {});
	///@}

	/** @brief Advances all active tweens and springs by @p deltaSeconds. */
	void advance(float deltaSeconds);
	/** @brief Cancels one tween by handle; returns `true` if found. */
	bool cancel(TweenHandle handle);
	/** @brief Cancels every tween bound to @p targetKey; returns count removed. */
	std::size_t cancelTarget(const void* targetKey);
	/** @brief Cancels every tween bound to `(targetKey, property)`; returns count removed. */
	std::size_t cancelProperty(const void* targetKey, TweenProperty property);
	/** @brief Cancels and clears all active tweens. */
	void clear();
	/** @brief True when @p handle refers to a currently active tween. */
	[[nodiscard]] bool isActive(TweenHandle handle) const noexcept;
	/** @brief Number of currently active tweens. */
	[[nodiscard]] std::size_t activeCount() const noexcept { return entries_.size(); }

private:
	/** @brief One active tween or spring entry. */
	struct Entry {
		TweenHandle handle = 0;
		const void* targetKey = nullptr;
		TweenProperty property = TweenProperty::Custom;
		bool isSpring = false;
		bool cancelled = false;
		TweenOptions options {};
		float elapsed = 0.0f;
		std::uint32_t completedCycles = 0;
		std::function<void(float)> apply;
		std::function<bool(float)> stepSpring;
		std::function<void()> onComplete;
	};

	/** @brief Cancels matching `(targetKey, property)` slot and assigns a fresh handle. */
	TweenHandle insertEntry(Entry entry);

	/** @brief Monotonic handle counter (starts at 1; `0` is invalid). */
	TweenHandle nextHandle_ = 1;
	/** @brief Active entries. */
	std::vector<Entry> entries_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETWEEN_HPP
