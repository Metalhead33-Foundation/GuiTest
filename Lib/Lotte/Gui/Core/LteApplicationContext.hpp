#ifndef LTEAPPLICATIONCONTEXT_HPP
#define LTEAPPLICATIONCONTEXT_HPP
/**
 * @file LteApplicationContext.hpp
 * @brief Application-level loop state: idle callbacks, timers, exit request and exit hooks.
 *
 * A host owns one `ApplicationContext` for its GUI lifetime. `run(pump)` repeats
 * `pump(); runIdle(); timers.advance(...); dispatcher->drain()` until the pump returns false or
 * `requestExit()` is called, then runs the exit hooks once and returns the exit code. Idle
 * callbacks are prioritised (higher first, FIFO within a priority) and each runs once per
 * `runIdle` call; callbacks posted while idle is running wait for the next pass, so a callback
 * that re-posts itself cannot spin.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteTimer.hpp>
#include <cstddef>
#include <functional>
#include <vector>

namespace Lotte {
namespace Gui {

class UiDispatcher;
class FormHost;

/** @brief Idle callbacks, timers, exit request and exit hooks for a host loop. */
class MH_LOTTE_API ApplicationContext {
public:
	/// @brief Creates a context; both collaborators are borrowed and may be null.
	explicit ApplicationContext(UiDispatcher* dispatcher = nullptr, FormHost* host = nullptr);
	/// @brief Replaces the dispatcher drained by @ref run (may be null).
	void setDispatcher(UiDispatcher* dispatcher) noexcept { dispatcher_ = dispatcher; }
	/// @brief Replaces the form host (may be null).
	void setFormHost(FormHost* host) noexcept { host_ = host; }
	/// @brief The timer queue driven by @ref run and accessible to the host.
	[[nodiscard]] TimerQueue& timers() noexcept { return timers_; }
	/// @brief The timer queue (const).
	[[nodiscard]] const TimerQueue& timers() const noexcept { return timers_; }

	/// @brief Queues an idle callback; higher @p priority runs first (FIFO within a priority).
	void postIdle(std::function<void()> callback, int priority = 0);
	/// @brief Runs every currently queued idle callback once; returns how many ran.
	std::size_t runIdle();
	/// @brief Number of queued idle callbacks.
	[[nodiscard]] std::size_t idlePending() const noexcept { return idleEntries_.size(); }
	/// @brief Drops every queued idle callback.
	void clearIdle();

	/// @brief Requests exit with @p exitCode; runs exit hooks once; false when already exiting.
	bool requestExit(int exitCode = 0);
	/// @brief True once @ref requestExit or a stopped pump ended the loop.
	[[nodiscard]] bool isExiting() const noexcept { return exiting_; }
	/// @brief Exit code reported by @ref run.
	[[nodiscard]] int exitCode() const noexcept { return exitCode_; }
	/// @brief Adds an exit hook run once when the loop ends (requestExit or pump returning false).
	void onExit(std::function<void()> hook);

	///
	/// @brief Runs the loop: pump, idle, timers, dispatcher drain until exit.
	/// @param pump Called once per iteration; returning false ends the loop with code 0.
	/// @param deltaSeconds Frame delta forwarded to @ref TimerQueue::advance.
	/// @return The exit code.
	int run(const std::function<bool()>& pump, double deltaSeconds = 0.0);

private:
	/// @brief One queued idle callback.
	struct IdleEntry {
		int priority = 0;
		std::uint64_t sequence = 0;
		std::function<void()> callback;
	};
	void finish(int code);

	UiDispatcher* dispatcher_ = nullptr;
	FormHost* host_ = nullptr;
	TimerQueue timers_;
	std::vector<IdleEntry> idleEntries_;
	std::uint64_t nextIdleSequence_ = 1;
	std::vector<std::function<void()>> exitHooks_;
	bool exiting_ = false;
	int exitCode_ = 0;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEAPPLICATIONCONTEXT_HPP
