#include <Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp>
#include <algorithm>
#include <array>
#include <chrono>

namespace Elv {
namespace Util {

PollingEventLoop::PollingEventLoop(std::unique_ptr<Elv::Io::EventPoller> poller,
	std::unique_ptr<Elv::Io::EventLoopWakeup> wakeup,
	std::pmr::memory_resource* memoryResource)
	: poller(std::move(poller))
	, wakeup(std::move(wakeup))
	, writeBuffer(memoryResource != nullptr ? memoryResource : std::pmr::get_default_resource())
	, memoryResource(memoryResource != nullptr ? memoryResource : std::pmr::get_default_resource())
{
	if (!this->poller || !this->wakeup || !this->poller->isValid() || !this->wakeup->isValid()) return;
	wakeupHandle = this->wakeup->nativeHandle();
	if (wakeupHandle == Elv::Io::InvalidNativeHandle) return;
	if (!this->poller->add(wakeupHandle, Elv::Io::EventMask::Read, WakeupToken)) return;
	valid = true;
	// The stop callback runs on the thread that requests cancellation. It only notifies the
	// wakeup handle, so the loop's in-flight poll returns even when it waits with no timeout.
	cancellationCallback = std::make_unique<std::stop_callback<std::function<void()>>>(
		cancellationSource.get_token(), [this] { if (this->wakeup) this->wakeup->notify(); });
	isRunning.store(true, std::memory_order_release);
	loopThread = std::thread(&PollingEventLoop::loopFunction, this);
}

PollingEventLoop::~PollingEventLoop()
{
	stop();
}

bool PollingEventLoop::isValid() const noexcept { return valid; }

bool PollingEventLoop::running() const noexcept
{
	return isRunning.load(std::memory_order_acquire);
}

int PollingEventLoop::lastError() const noexcept
{
	return lastErrorMessage.load(std::memory_order_acquire);
}

void PollingEventLoop::enqueue(Command&& callable)
{
	if (!isRunning.load(std::memory_order_acquire)) return;
	{
		std::scoped_lock lock(commandsMutex);
		writeBuffer.emplace_back(std::move(callable));
	}
	if (wakeup) wakeup->notify();
}

void PollingEventLoop::cancel()
{
	isRunning.store(false, std::memory_order_release);
	cancellationSource.request_stop();
	if (wakeup) wakeup->notify();
}

void PollingEventLoop::stop()
{
	isRunning.store(false, std::memory_order_release);
	cancellationSource.request_stop();
	if (wakeup) wakeup->notify();
	if (loopThread.joinable() && std::this_thread::get_id() != loopThread.get_id()) {
		loopThread.join();
	}
}

void PollingEventLoop::loopFunction()
{
	std::pmr::vector<Command> readBuffer(memoryResource);
	std::array<Elv::Io::PollEvent, 64> events {};
	while (isRunning.load(std::memory_order_acquire)
		&& !cancellationSource.stop_requested()) {
		{
			std::scoped_lock lock(commandsMutex);
			std::swap(readBuffer, writeBuffer);
		}
		for (Command& command : readBuffer) {
			if (command) command();
		}
		readBuffer.clear();
		if (!isRunning.load(std::memory_order_acquire)
			|| cancellationSource.stop_requested()) {
			break;
		}
		if (!runDueTimers()) break;

		const int ready = poller->wait(events, nextTimerWait());
		if (ready < 0) {
			const int error = poller->lastError();
			lastErrorMessage.store(error, std::memory_order_release);
			if (error == EINTR) continue;
			break;
		}
		for (int index = 0; index < ready; ++index) {
			const Elv::Io::PollEvent& event = events[static_cast<std::size_t>(index)];
			if (event.handle == wakeupHandle && event.token == WakeupToken) {
				wakeup->drain();
				continue;
			}
			const auto handler = handlers.find(event.token);
			if (handler != handlers.end() && handler->second.callback != nullptr) {
				handler->second.callback(handler->second.userData, event);
			}
		}
	}
}

bool PollingEventLoop::runDueTimers()
{
	const auto now = std::chrono::steady_clock::now();
	while (!timerQueue.empty() && timerQueue.begin()->first <= now) {
		const auto due = timerQueue.begin();
		const auto ids = due->second;
		timerQueue.erase(due);
		const auto timer = timers.find(ids);
		if (timer == timers.end()) continue;
		Timer& current = timer->second;
		if (current.deadline > now) {
			// A stale index entry; the timer was rescheduled after this node was inserted.
			timerQueue.emplace(current.deadline, current.id);
			continue;
		}
		const TimerHandler handler = current.handler;
		const TimerEvent event { current.id, current.handle };
		if (current.interval) {
			current.deadline = now + std::max(*current.interval,
				Elv::Io::EventDuration(1));
			timerQueue.emplace(current.deadline, current.id);
		} else {
			timers.erase(timer);
		}
		if (handler.callback != nullptr) {
			handler.callback(handler.userData, event);
		}
		if (cancellationSource.stop_requested()) return false;
	}
	return true;
}

std::optional<Elv::Io::EventDuration> PollingEventLoop::nextTimerWait() const
{
	if (timers.empty()) return std::nullopt;
	auto earliest = std::chrono::steady_clock::time_point::max();
	for (const auto& [id, timer] : timers) {
		(void)id;
		earliest = std::min(earliest, timer.deadline);
	}
	const auto now = std::chrono::steady_clock::now();
	return earliest <= now ? Elv::Io::EventDuration(0) : earliest - now;
}

bool PollingEventLoop::add(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
	std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags)
{
	if (!valid) return false;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return addImpl(handle, interest, token, handler, flags);
	}
	return enqueueSync([this, handle, interest, token, handler, flags]() {
		return addImpl(handle, interest, token, handler, flags);
	});
}

bool PollingEventLoop::modify(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
	std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags)
{
	if (!valid) return false;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return modifyImpl(handle, interest, token, handler, flags);
	}
	return enqueueSync([this, handle, interest, token, handler, flags]() {
		return modifyImpl(handle, interest, token, handler, flags);
	});
}

bool PollingEventLoop::remove(Elv::Io::NativeHandle handle)
{
	if (!valid) return false;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return removeImpl(handle);
	}
	return enqueueSync([this, handle]() { return removeImpl(handle); });
}

bool PollingEventLoop::addImpl(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
	std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags)
{
	if (handle == Elv::Io::InvalidNativeHandle || token == WakeupToken) return false;
	if (registrations.find(handle) != registrations.end()) return false;
	if (handlers.find(token) != handlers.end()) return false;
	if (!poller->add(handle, interest, token, flags)) return false;
	try {
		registrations.emplace(handle, Registration { token, interest, flags });
		handlers.emplace(token, handler);
	} catch (...) {
		poller->remove(handle);
		registrations.erase(handle);
		handlers.erase(token);
		return false;
	}
	return true;
}

bool PollingEventLoop::modifyImpl(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
	std::uint64_t token, EventHandler handler, Elv::Io::PollFlags flags)
{
	const auto registration = registrations.find(handle);
	if (registration == registrations.end()) return false;
	if (token != registration->second.token && handlers.find(token) != handlers.end()) {
		return false;
	}
	if (!poller->modify(handle, interest, token, flags)) return false;
	const std::uint64_t oldToken = registration->second.token;
	registration->second = Registration { token, interest, flags };
	handlers.erase(oldToken);
	handlers[token] = handler;
	return true;
}

bool PollingEventLoop::removeImpl(Elv::Io::NativeHandle handle)
{
	const auto registration = registrations.find(handle);
	if (registration == registrations.end()) {
		// A timer-only handle has nothing in the poller, but removing it still cancels its timers.
		return cancelTimersImpl(handle) > 0;
	}
	if (!poller->remove(handle)) return false;
	handlers.erase(registration->second.token);
	registrations.erase(registration);
	cancelTimersImpl(handle);
	return true;
}

PollingEventLoop::TimerId PollingEventLoop::addTimer(Elv::Io::NativeHandle handle,
	Elv::Io::EventDuration delay, TimerHandler handler,
	std::optional<Elv::Io::EventDuration> interval)
{
	if (!valid || !isRunning.load(std::memory_order_acquire)) return 0;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return addTimerImpl(handle, delay, handler, interval);
	}
	return enqueueSync([this, handle, delay, handler, interval]() {
		return addTimerImpl(handle, delay, handler, interval);
	});
}

PollingEventLoop::TimerId PollingEventLoop::addTimerImpl(Elv::Io::NativeHandle handle,
	Elv::Io::EventDuration delay, TimerHandler handler,
	std::optional<Elv::Io::EventDuration> interval)
{
	if (nextTimerId == 0) nextTimerId = 1;
	Timer timer;
	timer.id = nextTimerId++;
	timer.handle = handle;
	timer.handler = handler;
	timer.deadline = std::chrono::steady_clock::now() + std::max(delay, Elv::Io::EventDuration(0));
	if (interval) {
		timer.interval = std::max(*interval, Elv::Io::EventDuration(1));
	}
	timers.emplace(timer.id, timer);
	timerQueue.emplace(timer.deadline, timer.id);
	return timer.id;
}

bool PollingEventLoop::cancelTimer(TimerId id)
{
	if (!valid || !isRunning.load(std::memory_order_acquire) || id == 0) return false;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return cancelTimerImpl(id);
	}
	return enqueueSync([this, id]() { return cancelTimerImpl(id); });
}

bool PollingEventLoop::cancelTimerImpl(TimerId id)
{
	return timers.erase(id) != 0;
}

int PollingEventLoop::cancelTimers(Elv::Io::NativeHandle handle)
{
	if (!valid || !isRunning.load(std::memory_order_acquire)) return 0;
	if (std::this_thread::get_id() == loopThread.get_id()) {
		return cancelTimersImpl(handle);
	}
	return enqueueSync([this, handle]() { return cancelTimersImpl(handle); });
}

int PollingEventLoop::cancelTimersImpl(Elv::Io::NativeHandle handle)
{
	int cancelled = 0;
	for (auto it = timers.begin(); it != timers.end();) {
		if (it->second.handle == handle) {
			it = timers.erase(it);
			++cancelled;
		} else {
			++it;
		}
	}
	return cancelled;
}

} // namespace Util
} // namespace Elv

