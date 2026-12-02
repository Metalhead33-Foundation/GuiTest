#ifndef EUPHIOURING_HPP
#define EUPHIOURING_HPP
/**
 * @file EuphIoUring.hpp
 * @brief Convenience RAII wrapper around Linux io_uring.
 *
 * io_uring is a completion API: submit read/write/poll/timeout operations and
 * wait for completion records. It is not a readiness poller and is not forced
 * into `Elv::Io::EventPoller`.
 *
 * The wrapper is compiled against liburing when it is available. On platforms
 * where io_uring is disabled (or liburing is absent), the class still exists but
 * `isValid()` is false and operations report `-ENOSYS`; callers should fall back
 * to epoll/WSAPoll for readiness or `Elv::Io::Async<ThreadPool>` for file I/O.
 *
 * @section euph_iouring_buffers Provided buffers and the socket fast path
 *
 * A fixed buffer is registered ahead of time and addressed by index; a *provided buffer ring* is
 * the opposite trade: the kernel picks the buffer when the data arrives. That is what makes
 * `recvmsg`/`sendmsg` cheap for a server - the application publishes a ring of buffers once,
 * submits a receive with `IOSQE_BUFFER_SELECT`, and the completion says which buffer was filled.
 *
 * The flow is:
 *
 * 1. `registerProvidedBufferRing(entries, bufferSize, bgid)` publishes `entries` buffers of
 *    `bufferSize` bytes under a buffer-group id;
 * 2. `submitRecvBufferSelect(...)` (or `submitRecvmsg(..., bgid, ...)`) asks the kernel to pick
 *    one;
 * 3. the completion reports `bufferId`; `providedBuffer(id)` gives the bytes;
 * 4. `returnProvidedBuffer(id)` republishes it, so the ring does not drain.
 *
 * Step 4 is the part that is easy to forget: a consumed buffer stays consumed until it is added
 * back, so a server that handles a request and forgets to return the buffer serves exactly
 * `entries` requests and then stalls with `-ENOBUFS`.
 *
 * @note Runtime availability is separate from compile-time availability:
 *       Docker seccomp, Android and ChromeOS can disable `io_uring_setup` even
 *       when liburing is linked. Always check `isValid()` or call
 *       `runtimeAvailable()` before selecting this backend.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvAsyncCompletion.hpp>
#include <Elvavena/Io/ElvEventPoller.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace Euph {
namespace Platform {

/**
 * @class IoUring
 * @brief RAII io_uring queue with common submission helpers.
 */
class MH_EUPH_API IoUring {
public:
	/**
	 * @brief Initializes an io_uring queue.
	 * @param entries Requested queue depth.
	 * @param flags `io_uring_queue_init` flags; zero for defaults.
	 */
	explicit IoUring(unsigned entries = 256, unsigned flags = 0);

	/** @brief Exits the io_uring queue. */
	~IoUring();

	IoUring(const IoUring&) = delete;
	IoUring& operator=(const IoUring&) = delete;
	IoUring(IoUring&&) = delete;
	IoUring& operator=(IoUring&&) = delete;

	/** @brief Returns whether the queue was created successfully. */
	[[nodiscard]] bool isValid() const;

	/** @brief Returns the last negative errno, or zero. */
	[[nodiscard]] int lastError() const;

	/** @brief Returns the configured queue depth. */
	[[nodiscard]] unsigned queueDepth() const;

	/**
	 * @brief Queues a no-op completion.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitNop(std::uint64_t userData);

	/**
	 * @brief Queues a read into a caller-owned buffer.
	 * @param fd File descriptor.
	 * @param buffer Destination buffer; must outlive the operation.
	 * @param offset File offset.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitRead(int fd, std::span<std::byte> buffer, std::uint64_t offset,
		std::uint64_t userData);

	/**
	 * @brief Queues a write from a caller-owned buffer.
	 * @param fd File descriptor.
	 * @param buffer Source buffer; must outlive the operation.
	 * @param offset File offset.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitWrite(int fd, std::span<const std::byte> buffer, std::uint64_t offset,
		std::uint64_t userData);

	/**
	 * @brief Queues an accept operation.
	 * @param fd Listening socket.
	 * @param address Platform `sockaddr*`, or null.
	 * @param addressLength Platform `socklen_t*`, or null.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitAccept(int fd, void* address, unsigned* addressLength,
		std::uint64_t userData);

	/**
	 * @brief Queues a connect operation.
	 * @param fd Socket.
	 * @param address Platform `sockaddr*`.
	 * @param addressLength Platform sockaddr length.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitConnect(int fd, const void* address, unsigned addressLength,
		std::uint64_t userData);

	/**
	 * @brief Publishes a ring of buffers the kernel can pick from on receive.
	 * @param entries Number of buffers in the ring; must be a power of two.
	 * @param bufferSize Bytes per buffer.
	 * @param bgid Buffer-group id used by `IOSQE_BUFFER_SELECT` submissions.
	 * @return True on success.
	 *
	 * The memory is owned by this object and stays valid until the ring is unregistered or the
	 * queue is destroyed. One ring per queue is supported; a second call replaces nothing and
	 * fails, because two groups on one class would make `providedBuffer` ambiguous.
	 */
	bool registerProvidedBufferRing(unsigned entries, unsigned bufferSize, std::uint16_t bgid);

	/**
	 * @brief Unregisters the provided buffer ring.
	 * @return True on success.
	 */
	bool unregisterProvidedBufferRing();

	/** @brief Number of buffers in the registered ring, or 0. */
	[[nodiscard]] unsigned providedBufferCount() const;

	/** @brief Bytes per buffer in the registered ring, or 0. */
	[[nodiscard]] unsigned providedBufferSize() const;

	/**
	 * @brief Returns the bytes of one buffer of the ring.
	 * @param bufferId Id reported in `AsyncCompletion::bufferId`.
	 * @return A view over the buffer, empty when the id is out of range.
	 */
	[[nodiscard]] std::span<std::byte> providedBuffer(std::uint16_t bufferId) const;

	/**
	 * @brief Publishes a consumed buffer back to the ring.
	 * @param bufferId Id reported in `AsyncCompletion::bufferId`.
	 * @return True when the id was in range and the buffer was added back.
	 */
	bool returnProvidedBuffer(std::uint16_t bufferId);

	/**
	 * @brief Queues a `recvmsg` that lets the kernel pick a provided buffer.
	 * @param fd Socket.
	 * @param messageHeader `struct msghdr*`, passed untyped to keep this header platform-free.
	 * @param flags `recvmsg` flags; zero for defaults.
	 * @param bgid Buffer-group id of the registered ring.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * The `msghdr` must outlive the operation, and its `msg_iov` is filled in by the kernel: the
	 * buffer-select path rewrites the iovec to the chosen buffer.
	 */
	bool submitRecvmsg(int fd, void* messageHeader, unsigned flags, std::uint16_t bgid,
		std::uint64_t userData);

	/**
	 * @brief Queues a plain `recv` that lets the kernel pick a provided buffer.
	 * @param fd Socket.
	 * @param length Maximum bytes to receive (clamped by the buffer size).
	 * @param flags `recv` flags; zero for defaults.
	 * @param bgid Buffer-group id of the registered ring.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * The cheaper sibling of @ref submitRecvmsg - no scatter/gather array, no control messages.
	 */
	bool submitRecvBufferSelect(int fd, unsigned length, unsigned flags, std::uint16_t bgid,
		std::uint64_t userData);

	/**
	 * @brief Queues a `sendmsg`.
	 * @param fd Socket.
	 * @param messageHeader `const struct msghdr*`.
	 * @param flags `sendmsg` flags; `MSG_ZEROCOPY` needs a ring created with that support.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitSendmsg(int fd, const void* messageHeader, unsigned flags, std::uint64_t userData);

	/**
	 * @brief Registers fixed buffers for zero-copy read/write operations.
	 * @param buffers Caller-owned buffers that stay alive until unregistered.
	 * @return True on success.
	 */
	bool registerBuffers(std::span<const std::span<std::byte>> buffers);

	/** @brief Unregisters fixed buffers. */
	bool unregisterBuffers();

	/**
	 * @brief Queues a read from a registered buffer.
	 * @param fd File descriptor.
	 * @param buffer Registered buffer.
	 * @param offset File offset.
	 * @param bufferIndex Index passed to `registerBuffers`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitReadFixed(int fd, std::span<std::byte> buffer, std::uint64_t offset,
		unsigned bufferIndex, std::uint64_t userData);

	/**
	 * @brief Queues a write from a registered buffer.
	 * @param fd File descriptor.
	 * @param buffer Registered buffer.
	 * @param offset File offset.
	 * @param bufferIndex Index passed to `registerBuffers`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitWriteFixed(int fd, std::span<const std::byte> buffer, std::uint64_t offset,
		unsigned bufferIndex, std::uint64_t userData);

	/**
	 * @brief Queues a poll-add operation.
	 * @param fd File descriptor to poll.
	 * @param interest Read/write/error/hangup interest.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitPollAdd(int fd, Elv::Io::EventMask interest, std::uint64_t userData);

	/**
	 * @brief Queues a relative timeout.
	 * @param timeout Timeout duration.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitTimeout(Elv::Io::EventDuration timeout, std::uint64_t userData);

	/**
	 * @brief Submits all currently queued SQEs.
	 * @return Number submitted, or a negative errno.
	 */
	int submit();

	/**
	 * @brief Submits pending work and waits for completions.
	 * @param completions Destination span.
	 * @param timeout Empty for infinite, zero for a non-blocking poll.
	 * @return Number of completions written, or a negative errno.
	 */
	int wait(std::span<Elv::Io::AsyncCompletion> completions,
		std::optional<Elv::Io::EventDuration> timeout);

	/**
	 * @brief Pops one completion if one is ready.
	 * @param completion Receives the completion.
	 * @return True when a completion was available.
	 */
	bool tryPop(Elv::Io::AsyncCompletion& completion);

	/**
	 * @brief Probes whether io_uring can be initialized on this machine.
	 * @return True when a temporary queue can be created and destroyed.
	 */
	[[nodiscard]] static bool runtimeAvailable();

private:
	struct Impl;                ///< Hidden liburing state.
	std::unique_ptr<Impl> impl; ///< Pimpl.
};

} // namespace Platform
} // namespace Euph

#endif // EUPHIOURING_HPP
