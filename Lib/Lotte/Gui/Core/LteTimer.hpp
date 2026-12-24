#ifndef LTETIMER_HPP
#define LTETIMER_HPP
/**
 * @file LteTimer.hpp
 * @brief Host-driven timers: one-shot and repeating callbacks on a deterministic clock.
 *
 * `TimerQueue` owns no thread. A host calls `fire` (or `advance`) once per frame with its
 * clock; due callbacks run in `(due, sequence)` order, a repeating timer reschedules from its
 * previous due time, and callbacks added while firing become due on the next call. That makes
 * tests deterministic and lets a UI host with its own event loop decide the cadence.
 */
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Opaque timer id; default-constructed is invalid. */
struct TimerHandle {
	std::uint64_t id = 0; ///< Timer id.
	/// @brief True when the handle refers to a timer.
	[[nodiscard]] bool valid() const noexcept { return id != 0; }
	/// @brief Equality by id.
	bool operator==(const TimerHandle& other) const noexcept = default;
};

/** @brief Deterministic queue of one-shot and repeating timers. */
class MH_LOTTE_API TimerQueue {
public:
	/// @brief Callback kind.
	using Callback = std::function<void()>;

	/// @brief Posts a one-shot timer due after @p delaySeconds (clamped to `>= 0`).
	TimerHandle postOnce(double delaySeconds, Callback callback);
	/// @brief Posts a repeating timer with @p intervalSeconds (clamped to `> 0`).
	TimerHandle postRepeating(double intervalSeconds, Callback callback);
	/// @brief Cancels a timer; false when the handle is unknown or already fired.
	bool cancel(TimerHandle handle);
	/// @brief Removes every timer.
	void clear();
	/// @brief Number of live timers.
	[[nodiscard]] std::size_t pending() const noexcept { return timers_.size(); }
	/// @brief Current clock time in seconds.
	[[nodiscard]] double now() const noexcept { return now_; }
	/// @brief Advances the clock to @p nowSeconds and fires timers due up to it.
	///
	/// A backwards @p nowSeconds leaves the clock unchanged and fires nothing. Callbacks posted
	/// while firing are not run in the same call (they are due on the next `fire`).
	[[nodiscard]] std::size_t fire(double nowSeconds);
	/// @brief Advances the clock by @p deltaSeconds and calls `fire`.
	[[nodiscard]] std::size_t advance(double deltaSeconds);
	/// @brief Sets the clock without firing (for a host's first frame).
void setNow(double nowSeconds) noexcept;

private:
/// @brief One queued timer.
struct Timer {
std::uint64_t id = 0;   ///< Id.
double due = 0.0;       ///< Absolute due time.
double interval = 0.0;  ///< Repetition period; `0` is one-shot.
std::uint64_t sequence = 0; ///< Insertion order tie-break.
Callback callback;
};
double now_ = 0.0;
std::uint64_t nextId_ = 1;
std::uint64_t nextSequence_ = 1;
std::vector<Timer> timers_;
};

} // namespace Gui
} // namespace Lotte
#endif // LTETIMER_HPP
