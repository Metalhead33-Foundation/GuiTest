#include "Lotte/Gui/Core/LteTween.hpp"
#include "Lotte/Gui/Core/LteWidget.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kMaxSpringStep = 1.0f / 120.0f;

float easeBounceOut(float t) noexcept
{
	constexpr float n1 = 7.5625f;
	constexpr float d1 = 2.75f;
	if (t < 1.0f / d1) {
		return n1 * t * t;
	}
	if (t < 2.0f / d1) {
		t -= 1.5f / d1;
		return n1 * t * t + 0.75f;
	}
	if (t < 2.5f / d1) {
		t -= 2.25f / d1;
		return n1 * t * t + 0.9375f;
	}
	t -= 2.625f / d1;
	return n1 * t * t + 0.984375f;
}

} // namespace

float evaluateEasing(EasingFunction easing, float t) noexcept
{
	if (t <= 0.0f) {
		return 0.0f;
	}
	if (t >= 1.0f) {
		return 1.0f;
	}
	switch (easing) {
	case EasingFunction::Linear:
		return t;
	case EasingFunction::QuadIn:
		return t * t;
	case EasingFunction::QuadOut: {
		const float inv = 1.0f - t;
		return 1.0f - inv * inv;
	}
	case EasingFunction::QuadInOut:
		if (t < 0.5f) {
			return 2.0f * t * t;
		}
		{
			const float u = -2.0f * t + 2.0f;
			return 1.0f - (u * u) * 0.5f;
		}
	case EasingFunction::CubicIn:
		return t * t * t;
	case EasingFunction::CubicOut: {
		const float inv = 1.0f - t;
		return 1.0f - inv * inv * inv;
	}
	case EasingFunction::CubicInOut:
		if (t < 0.5f) {
			return 4.0f * t * t * t;
		}
		{
			const float u = -2.0f * t + 2.0f;
			return 1.0f - (u * u * u) * 0.5f;
		}
	case EasingFunction::ExpoIn:
		return std::pow(2.0f, 10.0f * t - 10.0f);
	case EasingFunction::ExpoOut:
		return 1.0f - std::pow(2.0f, -10.0f * t);
	case EasingFunction::ExpoInOut:
		if (t < 0.5f) {
			return std::pow(2.0f, 20.0f * t - 10.0f) * 0.5f;
		}
		return (2.0f - std::pow(2.0f, -20.0f * t + 10.0f)) * 0.5f;
	case EasingFunction::BackOut: {
		constexpr float c1 = 1.70158f;
		constexpr float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}
	case EasingFunction::BackInOut: {
		constexpr float c1 = 1.70158f;
		constexpr float c2 = c1 * 1.525f;
		if (t < 0.5f) {
			const float u = 2.0f * t;
			return (u * u * ((c2 + 1.0f) * u - c2)) * 0.5f;
		}
		const float u = 2.0f * t - 2.0f;
		return (u * u * ((c2 + 1.0f) * u + c2) + 2.0f) * 0.5f;
	}
	case EasingFunction::BounceOut:
		return easeBounceOut(t);
	}
	(void)kPi;
	return t;
}

bool SpringState::advance(float deltaSeconds, const SpringParams& params) noexcept
{
	if (deltaSeconds <= 0.0f) {
		return std::abs(target - value) > params.restEpsilon
			|| std::abs(velocity) > params.restEpsilon;
	}
	const float mass = std::max(params.mass, 1e-4f);
	float remaining = std::min(deltaSeconds, 0.5f);
	while (remaining > 0.0f) {
		const float dt = std::min(remaining, kMaxSpringStep);
		const float force = -params.stiffness * (value - target) - params.damping * velocity;
		const float accel = force / mass;
		velocity += accel * dt;
		value += velocity * dt;
		remaining -= dt;
	}
	if (std::abs(target - value) <= params.restEpsilon
		&& std::abs(velocity) <= params.restEpsilon) {
		value = target;
		velocity = 0.0f;
		return false;
	}
	return true;
}

void TrailingDeltaValue::setImmediate(float value) noexcept
{
	current = value;
	trailing = value;
	holdRemaining = 0.0f;
}

void TrailingDeltaValue::setValue(float value) noexcept
{
	if (value < current) {
		holdRemaining = std::max(holdSeconds, 0.0f);
	} else {
		trailing = std::max(trailing, value);
		if (trailing <= value) {
			holdRemaining = 0.0f;
		}
	}
	current = value;
}

bool TrailingDeltaValue::advance(float deltaSeconds) noexcept
{
	if (deltaSeconds <= 0.0f) {
		return std::abs(trailing - current) > 1e-4f;
	}
	if (trailing <= current) {
		trailing = current;
		holdRemaining = 0.0f;
		return false;
	}
	if (holdRemaining > 0.0f) {
		if (deltaSeconds < holdRemaining) {
			holdRemaining -= deltaSeconds;
			return true;
		}
		deltaSeconds -= holdRemaining;
		holdRemaining = 0.0f;
	}
	const float step = std::max(drainSpeed, 0.0f) * deltaSeconds;
	trailing = std::max(current, trailing - step);
	return trailing > current + 1e-4f;
}

TweenHandle TweenManager::insertEntry(Entry entry)
{
	if (entry.targetKey != nullptr) {
		cancelProperty(entry.targetKey, entry.property);
	}
	entry.handle = nextHandle_++;
	const TweenHandle handle = entry.handle;
	entries_.push_back(std::move(entry));
	return handle;
}

TweenHandle TweenManager::tweenScalar(const void* targetKey, float from, float to,
									  std::function<void(float)> setter,
									  TweenOptions options, TweenProperty property)
{
	if (!setter) {
		return 0;
	}
	if (options.duration <= 0.0f && options.delay <= 0.0f) {
		if (targetKey != nullptr) {
			cancelProperty(targetKey, property);
		}
		setter(to);
		if (options.onComplete) {
			options.onComplete();
		}
		return 0;
	}
	Entry entry;
	entry.targetKey = targetKey;
	entry.property = property;
	entry.options = std::move(options);
	entry.onComplete = entry.options.onComplete;
	entry.options.onComplete = {};
	entry.apply = [from, to, fn = std::move(setter)](float eased) {
		fn(Elv::Util::Interpolation<float, float>::lerp(from, to, eased));
	};
	return insertEntry(std::move(entry));
}

TweenHandle TweenManager::tweenVec2(const void* targetKey, glm::fvec2 from, glm::fvec2 to,
									std::function<void(const glm::fvec2&)> setter,
									TweenOptions options, TweenProperty property)
{
	if (!setter) {
		return 0;
	}
	if (options.duration <= 0.0f && options.delay <= 0.0f) {
		if (targetKey != nullptr) {
			cancelProperty(targetKey, property);
		}
		setter(to);
		if (options.onComplete) {
			options.onComplete();
		}
		return 0;
	}
	Entry entry;
	entry.targetKey = targetKey;
	entry.property = property;
	entry.options = std::move(options);
	entry.onComplete = entry.options.onComplete;
	entry.options.onComplete = {};
	entry.apply = [from, to, fn = std::move(setter)](float eased) {
		fn(Elv::Util::Interpolation<glm::fvec2, float>::lerp(from, to, eased));
	};
	return insertEntry(std::move(entry));
}

TweenHandle TweenManager::tweenVec4(const void* targetKey, glm::fvec4 from, glm::fvec4 to,
									std::function<void(const glm::fvec4&)> setter,
									TweenOptions options, TweenProperty property)
{
	if (!setter) {
		return 0;
	}
	if (options.duration <= 0.0f && options.delay <= 0.0f) {
		if (targetKey != nullptr) {
			cancelProperty(targetKey, property);
		}
		setter(to);
		if (options.onComplete) {
			options.onComplete();
		}
		return 0;
	}
	Entry entry;
	entry.targetKey = targetKey;
	entry.property = property;
	entry.options = std::move(options);
	entry.onComplete = entry.options.onComplete;
	entry.options.onComplete = {};
	entry.apply = [from, to, fn = std::move(setter)](float eased) {
		fn(Elv::Util::Interpolation<glm::fvec4, float>::lerp(from, to, eased));
	};
	return insertEntry(std::move(entry));
}

TweenHandle TweenManager::springScalar(const void* targetKey, float initialValue,
									   float targetValue, std::function<void(float)> setter,
									   SpringParams params, std::function<void()> onComplete,
									   TweenProperty property)
{
	if (!setter) {
		return 0;
	}
	Entry entry;
	entry.targetKey = targetKey;
	entry.property = property;
	entry.isSpring = true;
	entry.onComplete = std::move(onComplete);
	SpringState state;
	state.value = initialValue;
	state.target = targetValue;
	entry.stepSpring = [state, params, fn = std::move(setter)](float dt) mutable {
		const bool moving = state.advance(dt, params);
		fn(state.value);
		return !moving;
	};
	return insertEntry(std::move(entry));
}

TweenHandle TweenManager::animateOpacity(Widget& widget, float targetOpacity, TweenOptions options)
{
	const float clamped = std::clamp(targetOpacity, 0.0f, 1.0f);
	return tweenScalar(&widget, widget.opacity(), clamped,
					   [&widget](float value) { widget.setOpacity(value); },
					   std::move(options), TweenProperty::Opacity);
}

TweenHandle TweenManager::animateTint(Widget& widget, const glm::fvec4& targetTint,
									  TweenOptions options)
{
	return tweenVec4(&widget, widget.tint(), targetTint,
					 [&widget](const glm::fvec4& value) { widget.setTint(value); },
					 std::move(options), TweenProperty::Tint);
}

TweenHandle TweenManager::animateTranslation(Widget& widget, const glm::fvec2& targetOffset,
											 TweenOptions options)
{
	return tweenVec2(&widget, widget.transform().translation, targetOffset,
					 [&widget](const glm::fvec2& value) {
						 GuiTransform2D xf = widget.transform();
						 xf.translation = value;
						 widget.setTransform(xf);
					 },
					 std::move(options), TweenProperty::Translation);
}

TweenHandle TweenManager::animateScale(Widget& widget, const glm::fvec2& targetScale,
									   TweenOptions options)
{
	return tweenVec2(&widget, widget.transform().scale, targetScale,
					 [&widget](const glm::fvec2& value) {
						 GuiTransform2D xf = widget.transform();
						 xf.scale = value;
						 widget.setTransform(xf);
					 },
					 std::move(options), TweenProperty::Scale);
}

TweenHandle TweenManager::animateRotation(Widget& widget, float targetRadians, TweenOptions options)
{
	return tweenScalar(&widget, widget.transform().rotationRadians, targetRadians,
					   [&widget](float value) {
						   GuiTransform2D xf = widget.transform();
						   xf.rotationRadians = value;
						   widget.setTransform(xf);
					   },
					   std::move(options), TweenProperty::Rotation);
}

TweenHandle TweenManager::springScale(Widget& widget, const glm::fvec2& targetScale,
									  SpringParams params)
{
	Entry entry;
	entry.targetKey = &widget;
	entry.property = TweenProperty::Scale;
	entry.isSpring = true;
	SpringState sx { widget.transform().scale.x, 0.0f, targetScale.x };
	SpringState sy { widget.transform().scale.y, 0.0f, targetScale.y };
	entry.stepSpring = [sx, sy, params, &widget](float dt) mutable {
		const bool movingX = sx.advance(dt, params);
		const bool movingY = sy.advance(dt, params);
		GuiTransform2D xf = widget.transform();
		xf.scale = glm::fvec2(sx.value, sy.value);
		widget.setTransform(xf);
		return !movingX && !movingY;
	};
	return insertEntry(std::move(entry));
}

TweenHandle TweenManager::springTranslation(Widget& widget, const glm::fvec2& targetOffset,
											SpringParams params)
{
	Entry entry;
	entry.targetKey = &widget;
	entry.property = TweenProperty::Translation;
	entry.isSpring = true;
	SpringState sx { widget.transform().translation.x, 0.0f, targetOffset.x };
	SpringState sy { widget.transform().translation.y, 0.0f, targetOffset.y };
	entry.stepSpring = [sx, sy, params, &widget](float dt) mutable {
		const bool movingX = sx.advance(dt, params);
		const bool movingY = sy.advance(dt, params);
		GuiTransform2D xf = widget.transform();
		xf.translation = glm::fvec2(sx.value, sy.value);
		widget.setTransform(xf);
		return !movingX && !movingY;
	};
	return insertEntry(std::move(entry));
}

void TweenManager::advance(float deltaSeconds)
{
	if (deltaSeconds <= 0.0f || entries_.empty()) {
		return;
	}
	std::vector<std::function<void()>> completions;
	const std::size_t count = entries_.size();
	for (std::size_t i = 0; i < count; ++i) {
		Entry& entry = entries_[i];
		if (entry.cancelled) {
			continue;
		}
		if (entry.isSpring) {
			const bool done = entry.stepSpring(deltaSeconds);
			if (done) {
				entry.cancelled = true;
				if (entry.onComplete) {
					completions.push_back(std::move(entry.onComplete));
				}
			}
			continue;
		}

		entry.elapsed += deltaSeconds;
		if (entry.elapsed < entry.options.delay) {
			continue;
		}
		const float duration = std::max(entry.options.duration, 1e-5f);
		float activeTime = entry.elapsed - entry.options.delay;
		bool finished = false;
		float normalized = 0.0f;

		if (entry.options.loopMode == TweenLoopMode::Once) {
			if (activeTime >= duration) {
				normalized = 1.0f;
				finished = true;
			} else {
				normalized = activeTime / duration;
			}
		} else {
			const std::uint32_t totalCycles = entry.options.repeatCount;
			while (activeTime >= duration) {
				activeTime -= duration;
				++entry.completedCycles;
				if (totalCycles > 0 && entry.completedCycles >= totalCycles) {
					finished = true;
					break;
				}
			}
			if (finished) {
				normalized = (entry.options.loopMode == TweenLoopMode::PingPong
							  && (entry.completedCycles % 2u) == 0u)
					? 0.0f : 1.0f;
			} else {
				const float phase = activeTime / duration;
				normalized = (entry.options.loopMode == TweenLoopMode::PingPong
							  && (entry.completedCycles % 2u) == 1u)
					? (1.0f - phase) : phase;
			}
		}

		entry.apply(evaluateEasing(entry.options.easing, normalized));
		if (finished) {
			entry.cancelled = true;
			if (entry.onComplete) {
				completions.push_back(std::move(entry.onComplete));
			}
		}
	}

	entries_.erase(
		std::remove_if(entries_.begin(), entries_.end(),
					   [](const Entry& entry) { return entry.cancelled; }),
		entries_.end());

	for (auto& callback : completions) {
		if (callback) {
			callback();
		}
	}
}

bool TweenManager::cancel(TweenHandle handle)
{
	if (handle == 0) {
		return false;
	}
	const auto it = std::find_if(entries_.begin(), entries_.end(),
								 [handle](const Entry& entry) { return entry.handle == handle; });
	if (it == entries_.end()) {
		return false;
	}
	entries_.erase(it);
	return true;
}

std::size_t TweenManager::cancelTarget(const void* targetKey)
{
	if (targetKey == nullptr) {
		return 0;
	}
	const std::size_t before = entries_.size();
	entries_.erase(
		std::remove_if(entries_.begin(), entries_.end(),
					   [targetKey](const Entry& entry) { return entry.targetKey == targetKey; }),
		entries_.end());
	return before - entries_.size();
}

std::size_t TweenManager::cancelProperty(const void* targetKey, TweenProperty property)
{
	if (targetKey == nullptr) {
		return 0;
	}
	const std::size_t before = entries_.size();
	entries_.erase(
		std::remove_if(entries_.begin(), entries_.end(),
					   [targetKey, property](const Entry& entry) {
						   return entry.targetKey == targetKey && entry.property == property;
					   }),
		entries_.end());
	return before - entries_.size();
}

void TweenManager::clear()
{
	entries_.clear();
}

bool TweenManager::isActive(TweenHandle handle) const noexcept
{
	if (handle == 0) {
		return false;
	}
	return std::any_of(entries_.begin(), entries_.end(),
					   [handle](const Entry& entry) { return entry.handle == handle && !entry.cancelled; });
}

} // namespace Gui
} // namespace Lotte
