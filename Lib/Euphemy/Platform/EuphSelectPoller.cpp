#include "EuphSelectPoller.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <vector>

#if defined(_WIN32)
// Winsock's select exists, but WSAPoll is strictly better and already implemented.
#else
#include <sys/select.h>
#include <sys/types.h>
#endif

namespace Euph {
namespace Platform {

struct SelectPoller::Impl {
	/** @brief One registered handle and the token its events carry back. */
	struct Registration {
		Elv::Io::NativeHandle handle = Elv::Io::InvalidNativeHandle;
		Elv::Io::EventMask interest = Elv::Io::EventMask::None;
		std::uint64_t token = 0;
	};

	std::vector<Registration> registrations; ///< Registration table, in insertion order.
	int lastErrorValue = 0;					 ///< `errno` of the last failed `select`.

	/** @brief Finds a registration by handle. */
	[[nodiscard]] Registration* find(Elv::Io::NativeHandle handle) {
		auto it = std::find_if(registrations.begin(), registrations.end(),
							   [handle](const Registration& r) { return r.handle == handle; });
		return it == registrations.end() ? nullptr : &*it;
	}
};

SelectPoller::SelectPoller() : impl(std::make_unique<Impl>()) {}

SelectPoller::~SelectPoller() = default;

bool SelectPoller::add(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
					   std::uint64_t token, Elv::Io::PollFlags flags)
{
#if defined(_WIN32)
	(void)handle;
	(void)interest;
	(void)token;
	(void)flags;
	return false;
#else
	(void)flags; // level triggering only; see the class documentation
	if (handle < 0 || interest == Elv::Io::EventMask::None) {
		return false;
	}
	// `fd_set` is a fixed bitmap: a handle beyond FD_SETSIZE cannot be represented, and silently
	// dropping it from the set would turn "never fires" into a mystery instead of an error.
	if (handle >= FD_SETSIZE) {
		return false;
	}
	if (impl->find(handle) != nullptr) {
		return false; // already registered; modify() is the call for that
	}
	impl->registrations.push_back({ handle, interest, token });
	return true;
#endif
}

bool SelectPoller::modify(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
						  std::uint64_t token, Elv::Io::PollFlags flags)
{
	(void)flags;
	if (interest == Elv::Io::EventMask::None) {
		return false;
	}
	Impl::Registration* registration = impl->find(handle);
	if (registration == nullptr) {
		return false;
	}
	registration->interest = interest;
	registration->token = token;
	return true;
}

bool SelectPoller::remove(Elv::Io::NativeHandle handle)
{
	auto it = std::find_if(impl->registrations.begin(), impl->registrations.end(),
						   [handle](const Impl::Registration& r) { return r.handle == handle; });
	if (it == impl->registrations.end()) {
		return false;
	}
	impl->registrations.erase(it);
	return true;
}

int SelectPoller::wait(std::span<Elv::Io::PollEvent> events,
					   std::optional<Elv::Io::EventDuration> timeout)
{
#if defined(_WIN32)
	(void)events;
	(void)timeout;
	return -1;
#else
	if (events.empty()) {
		return 0;
	}
	fd_set readSet;
	fd_set writeSet;
	fd_set errorSet;
	FD_ZERO(&readSet);
	FD_ZERO(&writeSet);
	FD_ZERO(&errorSet);

	int maxHandle = -1;
	for (const Impl::Registration& registration : impl->registrations) {
		const int fd = static_cast<int>(registration.handle);
		if (Elv::Io::hasEvent(registration.interest, Elv::Io::EventMask::Read)) {
			FD_SET(fd, &readSet);
		}
		if (Elv::Io::hasEvent(registration.interest, Elv::Io::EventMask::Write)) {
			FD_SET(fd, &writeSet);
			// A socket failure surfaces on the write set and/or the exception set depending on
			// the platform; asking for both is what makes a closed peer arrive as Error/Hangup.
			FD_SET(fd, &errorSet);
		}
		if (Elv::Io::hasEvent(registration.interest, Elv::Io::EventMask::Error) ||
			Elv::Io::hasEvent(registration.interest, Elv::Io::EventMask::Hangup)) {
			FD_SET(fd, &errorSet);
		}
		maxHandle = std::max(maxHandle, fd);
	}

	timeval timeValue {};
	timeval* timeValuePtr = nullptr;
	if (timeout.has_value()) {
		// Round up: a sub-millisecond wait must not become a zero timeout, which would spin.
		const auto microseconds =
			std::chrono::ceil<std::chrono::microseconds>(std::max(*timeout, Elv::Io::EventDuration::zero()));
		timeValue.tv_sec = static_cast<decltype(timeValue.tv_sec)>(microseconds.count() / 1000000);
		timeValue.tv_usec = static_cast<decltype(timeValue.tv_usec)>(microseconds.count() % 1000000);
		timeValuePtr = &timeValue;
	}

	const int ready = ::select(maxHandle + 1, &readSet, &writeSet, &errorSet, timeValuePtr);
	if (ready < 0) {
		impl->lastErrorValue = errno;
		// A signal interrupted the wait: that is not an error, it is "nothing to report yet".
		return errno == EINTR ? 0 : -1;
	}
	if (ready == 0) {
		return 0;
	}

	int filled = 0;
	for (const Impl::Registration& registration : impl->registrations) {
		if (filled >= static_cast<int>(events.size())) {
			break;
		}
		const int fd = static_cast<int>(registration.handle);
		Elv::Io::EventMask mask = Elv::Io::EventMask::None;
		if (FD_ISSET(fd, &readSet)) {
			mask |= Elv::Io::EventMask::Read;
		}
		if (FD_ISSET(fd, &writeSet)) {
			mask |= Elv::Io::EventMask::Write;
		}
		if (FD_ISSET(fd, &errorSet)) {
			mask |= Elv::Io::EventMask::Error;
		}
		if (mask == Elv::Io::EventMask::None) {
			continue;
		}
		events[filled++] = Elv::Io::PollEvent { registration.handle, registration.token, mask };
	}
	return filled;
#endif
}

bool SelectPoller::isValid() const
{
#if defined(_WIN32)
	return false;
#else
	return FD_SETSIZE > 0;
#endif
}

const char* SelectPoller::backendName() const noexcept
{
	return "select";
}

int SelectPoller::lastError() const noexcept
{
	return impl->lastErrorValue;
}

}
}
