#include <Lotte/Gui/Core/LteTimer.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

TimerHandle TimerQueue::postOnce(double delaySeconds, Callback callback)
{
	if (!callback)
		return {};
	Timer timer;
	timer.id = nextId_++;
	timer.due = now_ + std::max(delaySeconds, 0.0);
	timer.sequence = nextSequence_++;
	timer.callback = std::move(callback);
	timers_.push_back(std::move(timer));
	return TimerHandle { timers_.back().id };
}

TimerHandle TimerQueue::postRepeating(double intervalSeconds, Callback callback)
{
	if (!callback)
		return {};
	const double interval = intervalSeconds > 0.0 ? intervalSeconds : 1e-6;
	Timer timer;
	timer.id = nextId_++;
	timer.due = now_ + interval;
	timer.interval = interval;
	timer.sequence = nextSequence_++;
	timer.callback = std::move(callback);
	timers_.push_back(std::move(timer));
	return TimerHandle { timers_.back().id };
}

bool TimerQueue::cancel(TimerHandle handle)
{
	const auto found = std::find_if(timers_.begin(), timers_.end(),
		[handle](const Timer& timer) { return timer.id == handle.id; });
	if (found == timers_.end())
		return false;
	timers_.erase(found);
	return true;
}

void TimerQueue::clear()
{
	timers_.clear();
}

std::size_t TimerQueue::fire(double nowSeconds)
{
	if (!(nowSeconds >= now_))
		return 0;
	now_ = nowSeconds;
	std::vector<Timer> due;
	std::vector<Timer> keep;
	for (Timer& timer : timers_) {
		if (timer.due <= now_)
			due.push_back(std::move(timer));
		else
			keep.push_back(std::move(timer));
	}
	std::sort(due.begin(), due.end(), [](const Timer& left, const Timer& right) {
		if (left.due != right.due)
			return left.due < right.due;
		return left.sequence < right.sequence;
	});
	timers_ = std::move(keep);
	std::size_t fired = 0;
	for (Timer& timer : due) {
		++fired;
		Callback callback = timer.callback;
		if (timer.interval > 0.0) {
			timer.due += timer.interval;
			while (timer.due <= now_)
				timer.due += timer.interval;
			timers_.push_back(std::move(timer));
		}
		if (callback)
			callback();
	}
	return fired;
}

std::size_t TimerQueue::advance(double deltaSeconds)
{
	return fire(now_ + std::max(deltaSeconds, 0.0));
}

void TimerQueue::setNow(double nowSeconds) noexcept
{
	now_ = nowSeconds;
}

} // namespace Gui
} // namespace Lotte
