#include <Lotte/Gui/Core/LteUiDispatcher.hpp>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace Lotte {
namespace Gui {

namespace {

/** @brief Shared state between an `invoke` caller and the task it posted. */
struct Invocation {
	/** @brief What the task threw, if anything. */
	std::exception_ptr error;
	/** @brief True once the task ran (successfully or not). */
	bool done = false;
	/** @brief Guards @ref done. */
	std::mutex mutex;
	/** @brief Signals the waiting caller that @ref done is set. */
	std::condition_variable signal;
};

} // namespace

UiDispatcher::~UiDispatcher() = default;

void UiDispatcher::post(std::function<void()> task)
{
	if (!task) {
		return;
	}
	queue.push_back(Item { std::move(task) });
}

std::size_t UiDispatcher::drain()
{
	std::size_t ran = 0;
	Item item;
	while (queue.try_pop_front(item)) {
		++ran;
		try {
			item.task();
		} catch (...) {
			// Report and keep going: one failed callback must not wedge the rest of the queue.
			const std::function<void(std::exception_ptr)> handler = control.access(
				[](const Control& state) { return state.errorHandler; });
			if (handler) {
				handler(std::current_exception());
			}
		}
	}
	return ran;
}

void UiDispatcher::invoke(std::function<void()> task)
{
	if (!task) {
		return;
	}
	if (isOwnerThread()) {
		// Already on the UI thread: inline, so exceptions come straight back to the caller.
		task();
		return;
	}
	auto state = std::make_shared<Invocation>();
	post([state, task = std::move(task)] {
		try {
			task();
		} catch (...) {
			state->error = std::current_exception();
		}
		std::unique_lock<std::mutex> lock(state->mutex);
		state->done = true;
		lock.unlock();
		state->signal.notify_one();
	});
	std::unique_lock<std::mutex> lock(state->mutex);
	state->signal.wait(lock, [&state] { return state->done; });
	std::exception_ptr error = state->error;
	lock.unlock();
	if (error) {
		std::rethrow_exception(error);
	}
}

std::size_t UiDispatcher::pending() const
{
	return queue.size();
}

void UiDispatcher::setOwnerThread(std::thread::id owner) noexcept
{
	control.access([owner](Control& state) { state.owner = owner; });
}

std::thread::id UiDispatcher::ownerThread() const noexcept
{
	return control.access([](const Control& state) { return state.owner; });
}

bool UiDispatcher::isOwnerThread() const noexcept
{
	const std::thread::id current = ownerThread();
	return current == std::thread::id {} || current == std::this_thread::get_id();
}

void UiDispatcher::setErrorHandler(std::function<void(std::exception_ptr)> handler)
{
	control.access([&handler](Control& state) { state.errorHandler = std::move(handler); });
}

} // namespace Gui
} // namespace Lotte
