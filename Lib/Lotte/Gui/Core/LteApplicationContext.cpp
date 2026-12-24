#include <Lotte/Gui/Core/LteApplicationContext.hpp>
#include <Lotte/Gui/Core/LteFormHost.hpp>
#include <Lotte/Gui/Core/LteUiDispatcher.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

ApplicationContext::ApplicationContext(UiDispatcher* dispatcher, FormHost* host)
	: dispatcher_(dispatcher)
	, host_(host)
{
	(void)host_;
}

void ApplicationContext::postIdle(std::function<void()> callback, int priority)
{
	if (!callback)
		return;
	IdleEntry entry;
	entry.priority = priority;
	entry.sequence = nextIdleSequence_++;
	entry.callback = std::move(callback);
	idleEntries_.push_back(std::move(entry));
}

std::size_t ApplicationContext::runIdle()
{
	if (idleEntries_.empty())
		return 0;
	std::vector<IdleEntry> snapshot = std::move(idleEntries_);
	idleEntries_.clear();
	std::stable_sort(snapshot.begin(), snapshot.end(), [](const IdleEntry& left, const IdleEntry& right) {
		if (left.priority != right.priority)
			return left.priority > right.priority;
		return left.sequence < right.sequence;
	});
	std::size_t ran = 0;
	for (IdleEntry& entry : snapshot) {
		++ran;
		if (entry.callback)
			entry.callback();
	}
	return ran;
}

void ApplicationContext::clearIdle()
{
	idleEntries_.clear();
}

void ApplicationContext::onExit(std::function<void()> hook)
{
	if (hook)
		exitHooks_.push_back(std::move(hook));
}

void ApplicationContext::finish(int code)
{
	if (exiting_)
		return;
	exiting_ = true;
	exitCode_ = code;
	const std::vector<std::function<void()>> hooks = std::move(exitHooks_);
	exitHooks_.clear();
	for (const std::function<void()>& hook : hooks)
		if (hook)
			hook();
}

bool ApplicationContext::requestExit(int exitCode)
{
	if (exiting_)
		return false;
	finish(exitCode);
	return true;
}

int ApplicationContext::run(const std::function<bool()>& pump, double deltaSeconds)
{
	while (!exiting_) {
		bool keepGoing = true;
		if (pump)
			keepGoing = pump();
		if (!keepGoing) {
			finish(0);
			break;
		}
		runIdle();
		if (deltaSeconds > 0.0)
			timers_.advance(deltaSeconds);
		if (dispatcher_ != nullptr)
			dispatcher_->drain();
	}
	return exitCode_;
}

} // namespace Gui
} // namespace Lotte
