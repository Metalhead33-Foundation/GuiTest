#ifndef EUPHSELECTPOLLER_HPP
#define EUPHSELECTPOLLER_HPP
/**
 * @file EuphSelectPoller.hpp
 * @brief `select(2)` implementation of `Elv::Io::EventPoller` - the portable floor.
 *
 * `select` is the only readiness mechanism that exists on every POSIX system, and it is the
 * fallback for every situation where the preferred backend is unavailable: a kernel too old for
 * `epoll`, a container that denies it, an unusual libc on an embedded target. It is not fast -
 * three bitmaps are rebuilt and cleared on every wait, and the kernel scans all `FD_SETSIZE`
 * descriptors - so it is the fallback rather than the default.
 *
 * @section euph_select_limits Known limits, enforced rather than assumed
 *
 * - **Handle range.** `select` addresses descriptors through `fd_set`, so a handle must be below
 *   `FD_SETSIZE` (1024 with glibc). `add` refuses anything larger instead of silently dropping it
 *   from the bitmap, which is the failure mode a caller would otherwise debug for hours.
 * - **No edge triggering.** `PollFlags::EdgeTriggered` and `OneShot` are level-trigger
 *   approximations here: `select` reports readiness, not transitions. `wait` returns the mask the
 *   handle currently satisfies.
 * - **No user data.** The token is stored next to the registration and returned by `wait`, which
 *   is why the class keeps a small table instead of the kernel's queues.
 *
 * On Windows this backend reports `isValid() == false`: Winsock's `select` exists, but `WSAPoll`
 * is strictly better and already implemented, so the factory prefers it.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvEventPoller.hpp>
#include <memory>

namespace Euph {
namespace Platform {

/**
 * @class SelectPoller
 * @brief `select(2)`-backed readiness poller for POSIX systems.
 */
class MH_EUPH_API SelectPoller final : public Elv::Io::EventPoller {
public:
	/** @brief Creates an empty poller. */
	SelectPoller();

	/** @brief Releases the registration table. */
	~SelectPoller() override;

	SelectPoller(const SelectPoller&) = delete;
	SelectPoller& operator=(const SelectPoller&) = delete;
	SelectPoller(SelectPoller&&) = delete;
	SelectPoller& operator=(SelectPoller&&) = delete;

	bool add(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
			 std::uint64_t token, Elv::Io::PollFlags flags = Elv::Io::PollFlags::None) override;

	bool modify(Elv::Io::NativeHandle handle, Elv::Io::EventMask interest,
				std::uint64_t token, Elv::Io::PollFlags flags = Elv::Io::PollFlags::None) override;

	bool remove(Elv::Io::NativeHandle handle) override;

	int wait(std::span<Elv::Io::PollEvent> events,
			 std::optional<Elv::Io::EventDuration> timeout) override;

	[[nodiscard]] bool isValid() const override;
	[[nodiscard]] const char* backendName() const noexcept override;
	[[nodiscard]] int lastError() const noexcept override;

private:
	struct Impl;				///< Hidden registration table and error slot.
	std::unique_ptr<Impl> impl; ///< Pimpl.
};

}
}
#endif // EUPHSELECTPOLLER_HPP
