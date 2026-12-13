#include "EuphEventPollerFactory.hpp"
#include "EuphEpollPoller.hpp"
#include "EuphEventLoopWakeup.hpp"
#include "EuphIoUring.hpp"
#include "EuphKqueuePoller.hpp"
#include "EuphSelectPoller.hpp"
#include "EuphWSAPollPoller.hpp"
#include <Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp>
#include <memory>
#include <thread>

namespace Euph {
namespace Platform {

namespace {

/** @brief Creates one backend without any fallback. */
std::unique_ptr<Elv::Io::EventPoller> createPollerFor(PollerBackend backend) {
	if (backend == PollerBackend::Epoll) {
		auto poller = std::make_unique<EpollPoller>();
		if (poller->isValid()) return poller;
	}
	if (backend == PollerBackend::Kqueue) {
		auto poller = std::make_unique<KqueuePoller>();
		if (poller->isValid()) return poller;
	}
	if (backend == PollerBackend::WSAPoll) {
		auto poller = std::make_unique<WSAPollPoller>();
		if (poller->isValid()) return poller;
	}
	if (backend == PollerBackend::Select) {
		auto poller = std::make_unique<SelectPoller>();
		if (poller->isValid()) return poller;
	}
	return nullptr;
}

/** @brief The backend `Auto` prefers on this platform, or `Select` when there is no preference. */
PollerBackend preferredBackend() noexcept {
#if defined(__linux__)
	return PollerBackend::Epoll;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) \
	|| defined(__OpenBSD__) || defined(__DragonFly__)
	return PollerBackend::Kqueue;
#elif defined(_WIN32)
	return PollerBackend::WSAPoll;
#else
	return PollerBackend::Select;
#endif
}

} // namespace

std::unique_ptr<Elv::Io::EventPoller> createEventPoller(PollerBackend backend) {
	if (backend == PollerBackend::Auto) {
		// `Auto` promises *a* poller: the preferred backend for the platform, then `select`, which
		// exists everywhere. A kernel that refuses epoll is a runtime condition, not a reason for
		// an application to have no event loop at all.
		if (auto poller = createPollerFor(preferredBackend())) {
			return poller;
		}
		return createPollerFor(PollerBackend::Select);
	}
	// An explicit request is honoured literally: a caller that asks for kqueue on Linux wants to
	// know it is unavailable, not to be quietly handed a slower backend it did not choose. The
	// fallback for that caller is the same call with `Auto`.
	return createPollerFor(backend);
}

const char* defaultEventPollerName() noexcept {
	switch (preferredBackend()) {
		case PollerBackend::Epoll: return "epoll";
		case PollerBackend::Kqueue: return "kqueue";
		case PollerBackend::WSAPoll: return "WSAPoll";
		case PollerBackend::Select:
		case PollerBackend::Auto: break;
	}
	return "select";
}

std::unique_ptr<IoUring> createIoUringIfAvailable(unsigned entries) {
	auto ring = std::make_unique<IoUring>(entries);
	if (!ring->isValid()) return nullptr;
	return ring;
}

AsyncIoBackend selectAsyncIoBackend(unsigned entries) {
	if (createIoUringIfAvailable(entries)) {
		return AsyncIoBackend::IoUring;
	}
	// The ring is unusable here (no liburing, an old kernel, or seccomp). Completion-style work
	// still has somewhere to go: a worker pool running the same blocking calls.
	return AsyncIoBackend::ThreadPool;
}

std::unique_ptr<Elv::Util::ThreadPool> createIoThreadPool(unsigned threads,
	std::pmr::memory_resource* memoryResource) {
	if (threads == 0) {
		threads = std::thread::hardware_concurrency();
		if (threads == 0) {
			threads = 1;
		}
	}
	try {
		return std::make_unique<Elv::Util::ThreadPool>(threads, memoryResource);
	} catch (...) {
		// Thread creation is the one part of this that can fail for environmental reasons
		// (a rlimit, a container cgroup), and a null pool is a better answer than a throw from a
		// capability probe.
		return nullptr;
	}
}

std::unique_ptr<Elv::Util::PollingEventLoop> createPollingEventLoop(
	std::pmr::memory_resource* memoryResource) {
	auto poller = createEventPoller();
	auto wakeup = createWakeupEvent();
	if (!poller || !wakeup) return nullptr;
	auto loop = std::make_unique<Elv::Util::PollingEventLoop>(
		std::move(poller), std::move(wakeup), memoryResource);
	if (!loop->isValid()) return nullptr;
	return loop;
}

} // namespace Platform
} // namespace Euph
