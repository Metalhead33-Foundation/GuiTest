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
 * @section euph_iouring_incremental Incremental buffer consumption
 *
 * Registering the ring with `incremental = true` (`IOU_PBUF_RING_INC`) changes what one buffer is
 * for. Normally the kernel fills a buffer and hands it over whole; incrementally it keeps the
 * buffer and fills it in pieces, which suits a byte stream where the reads are smaller than the
 * buffer:
 *
 * - a 64-byte buffer receiving three 10-byte writes produces three completions, all naming the
 *   same buffer id, each with `more` and `bufferMore` set while the buffer still has room;
 * - the offsets are not in the completion, because the kernel is treating the buffer as a stream -
 *   the application is expected to keep the cursor. `providedBufferUsed(id)` is that cursor: the
 *   bytes written into the buffer since it was last published, so the newest data is
 *   `[used - result, used)`;
 * - the buffer returns to the caller when a completion clears `bufferMore`, and only then may it
 *   be republished, which also resets the cursor.
 *
 * `IORING_CQE_F_BUF_MORE` is set *only* by incremental rings, so seeing it is the definitive sign
 * that a ring was registered in this mode.
 *
 * @section euph_iouring_multishot Multishot requests, zero-copy sends and SQPOLL
 *
 * Three operations keep one request alive across several completions. `Elv::Io::AsyncCompletion`
 * can already describe what each one needs to say, so the wrapper only has to arm them:
 *
 * - `submitAcceptMultishot` arms an accept that keeps producing connections. Every completion sets
 *   `more` while the request stays armed; a completion *without* it is the last one and the
 *   caller re-arms. Closing the listening socket does not end the request and produces no
 *   completion, so a server stops by cancelling the request (or by tearing the ring down), not
 *   by closing the listener and waiting for a final completion.
 * - `submitRecvMultishot` is the same for receives over a provided-buffer ring: one submission
 *   serves a whole stream. Each data completion reports the `bufferId` it filled and consumes that
 *   buffer, so the stream still needs `returnProvidedBuffer` per completion - multishot saves
 *   submissions, not recycling. Republishing must wait until a completion no longer sets
 *   `bufferMore`, or the ring hands the same memory to two receives.
 * - `submitSendZc`/`submitSendmsgZc` ask for zero-copy and post *two* completions per submission:
 *   the send result (with `more` set) and then a notification that the data is no longer
 *   referenced (`notification`). The notification is posted even when the send failed, so the
 *   result completion is what decides success - and a caller that counts completions per
 *   submission must count two. `IORING_SEND_ZC_REPORT_USAGE` (see `zcReportUsage`) makes the
 *   notification report whether the kernel actually elided the copy.
 *
 * `IoUringOptions` adds `IORING_SETUP_SQPOLL`: a kernel thread drains the submission queue, so
 * `submit()` may legitimately return 0 because the SQEs were already taken, while `wait()` is
 * still what reaps completions. Unprivileged SQPOLL needs kernel 5.13 or newer; older kernels
 * answer `-EPERM`, which surfaces as an invalid queue like any other initialisation failure.
 *
 * @section euph_iouring_files_links_bundles Fixed files, link chains and bundles
 *
 * Three more mechanisms, each of which changes what a number in the API means:
 *
 * - **Fixed files** (`registerFiles`, then `submitAcceptDirect`/`submitAcceptMultishotDirect`).
 *   `io_uring` has two unrelated things called "fixed". `submitReadFixed`/`submitWriteFixed` use a
 *   *registered buffer*; a fixed *file* is a descriptor parked in a table and addressed by index.
 *   Accepting into that table is the point: the completion's `result` is then **not a descriptor**
 *   - the allocating form reports the slot it chose, and naming a slot reports 0 because the caller
 *   already knows it - and every later operation on the connection carries `IOSQE_FIXED_FILE`.
 *   `submitRecvFixedFile`/`submitSendFixedFile` do that for the two common cases, and
 *   `submitCloseDirect` frees the slot (calling `close()` on an index closes whatever descriptor
 *   happens to carry that number, which is a bug that only shows up under load).
 *   The other half of the family opens *into* a slot: `submitOpenDirect` is `openat` that parks
 *   the file in the table (`allocFileIndex` lets the kernel choose where), after which
 *   `submitReadFixedFile`/`submitWriteFixedFile` are the ordinary file read and write with
 *   `IOSQE_FIXED_FILE` applied for the caller. `submitStatx` stays a plain call on purpose: on
 *   6.18 a `statx` addressed at a slot answers `-EBADF`, so there is no direct form to wrap.
 * - **Link chains** (`linkLastQueued`). `IOSQE_IO_LINK` makes the next queued request depend on
 *   the last one: if the head fails, the dependent completion is `-ECANCELED` without being
 *   executed, which is how a request sequence becomes atomic without a user-space state machine.
 *   `IOSQE_IO_HARDLINK` runs the chain anyway and only reports the failures.
 * - **Cancellation** (`submitCancel`). A request is cancelled by the user data it went out with:
 *   the cancel completes 0 when it found something and `-ENOENT` when it did not, and the
 *   cancelled request completes `-ECANCELED`. This is also how a multishot accept is stopped,
 *   because closing the listener does not end it.
 * - **Bundles** (`submitRecvBundles`, `submitSendBundles`). With `IOSQE_BUFFER_SELECT` and
 *   `IORING_RECVSEND_BUNDLE` one request consumes as many provided buffers as it needs. The
 *   completion reports the **byte count** in `result` and the first buffer id in `bufferId`;
 *   buffers are contiguous from there, and `bundledBufferCount()` turns the byte count into the
 *   number of ids to republish. A receive fills consecutive buffers and only the last may be
 *   partial, so that conversion is exact; a send transmits whole buffers, so it drains the ring
 *   and the caller publishes exactly the batch it wants sent.
 *
 * @section euph_iouring_loop Signalling a readiness loop
 *
 * A completion queue is not pollable by itself. `registerEventFd` attaches a counter descriptor
 * that the kernel increments whenever completions are posted, which is how one ring joins the
 * same `Elv::Io::EventPoller` as the sockets - the alternative is a thread per ring:
 *
 * 1. create an `eventfd` (or any writable counter), `registerEventFd` it;
 * 2. add it to the poller with `Elv::Io::EventMask::Read`;
 * 3. when it reports ready, drain the counter and then reap with `wait({}, 0)` until it returns
 *    zero - the counter counts notifications, not completions;
 * 4. `unregisterEventFd` before closing the descriptor, since the kernel holds a reference to it.
 *
 * `asyncOnly` (`io_uring_register_eventfd_async`) signals only for completions produced by
 * asynchronous work, so a caller that submits inline does not wake itself up for work it already
 * reaped. One event descriptor per ring.
 *
 * @section euph_iouring_control Waiting on the outside world
 *
 * The remaining operations are the ones that turn a ring into something a process can *wait* on
 * rather than a list of file descriptors:
 *
 * - **`msg_ring`** posts a completion into another ring (or this one, from another thread). This
 *   is how two rings hand work over without a pipe: the sender's own completion is 0, and the
 *   target receives `user_data = data` and `result = payload`. `ringFd()` supplies the descriptor
 *   another ring needs to address this one. `submitMsgRingFile` moves a *registered* descriptor
 *   into a slot of the target ring, which is how a socket accepted by one ring becomes readable in
 *   another.
 * - **Futex** operations wait on a word without a thread: `submitFutexWait` parks in the kernel
 *   until `submitFutexWake` publishes the word, `submitFutexWaitv` waits on a vector of words at
 *   once. The wait completes 0 when woken, `-EAGAIN` when the word already differs from the
 *   expected value, and the wake reports how many waiters it moved.
 *   The liburing signature is a trap here: its fifth argument is *not* `FUTEX_WAIT`/`FUTEX_WAKE`
 *   (the opcode is the io_uring op) but the futex2 word-size and hash-domain bits, and the mask
 *   has to fit the word - passing the familiar constants or a 64-bit mask answers `-EINVAL`. The
 *   wrapper takes a `FutexDomain` and always uses an all-bits mask, so neither is expressible.
 * - **`waitid`** collects a child's exit `siginfo_t` as a completion, so reaping does not need its
 *   own thread. `options` is the usual `WEXITED`/`WNOWAIT` set.
 *
 * @section euph_iouring_slots Filling slots from the kernel side
 *
 * `submitSocketDirect`/`submitSocketDirectAlloc` create a socket straight into the fixed-file
 * table, and `submitFilesUpdate` rewrites slots in place (its `result` is the number updated). The
 * inverse move is `submitFixedFdInstall`, which turns a slot into an ordinary descriptor - and
 * after it runs the slot *remains occupied*, so both names refer to the same file and both have to
 * be closed.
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
 * @struct IoUringOptions
 * @brief Queue parameters that have no flag form.
 *
 * `IoUring(entries, flags)` covers the common case. This exists for the two SQPOLL parameters
 * that live in `struct io_uring_params` rather than in the flag word - the polling thread's CPU
 * and its idle timeout - and so that asking for SQPOLL does not require the caller to know the
 * `IORING_SETUP_*` bit.
 */
struct IoUringOptions {
	unsigned entries = 256;                   ///< Requested queue depth.
	bool sqPoll = false;                      ///< Run a kernel thread that drains the SQ.
	std::optional<unsigned> sqThreadCpu = {}; ///< Pin the SQPOLL thread; implies `sqPoll`.
	unsigned sqThreadIdleMs = 0;              ///< Idle before that thread sleeps; 0 = default.
	unsigned setupFlags = 0;                  ///< Further `IORING_SETUP_*` bits, passed verbatim.
};

/**
 * @enum FutexDomain
 * @brief Futex word width and hash domain for the io_uring futex operations.
 *
 * The kernel expects futex2 size/domain bits here, not the classic `FUTEX_WAIT`/`FUTEX_WAKE`
 * opcodes - the opcode is the io_uring operation itself - so these are named after the *domain* a
 * caller is waiting in, which is the choice that actually has to be made.
 */
enum class FutexDomain : unsigned {
	Private32, ///< One process, 32-bit word; the ordinary case for waking a worker.
	Shared32,  ///< 32-bit word in shared memory, visible across processes.
};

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

	/**
	 * @brief Initializes an io_uring queue from explicit options.
	 * @param options Queue depth, SQPOLL and thread-affinity parameters.
	 */
	explicit IoUring(const IoUringOptions& options);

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

	/** @brief Returns the `IORING_SETUP_*` flags the queue was created with. */
	[[nodiscard]] unsigned setupFlags() const;

	/**
	 * @brief Returns the descriptor of this ring.
	 *
	 * Another ring addresses this one with it, which is what `submitMsgRing` needs.
	 */
	[[nodiscard]] int ringFd() const;

	/**
	 * @brief Returns whether the queue runs a submission-queue polling thread.
	 *
	 * With SQPOLL the kernel drains the SQ instead of the caller, so `submit()` returning zero
	 * means "already picked up", not "nothing happened".
	 */
	[[nodiscard]] bool sqPollEnabled() const;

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
	 * @brief Queues one accept that keeps producing connections.
	 * @param fd Listening socket.
	 * @param address Platform `sockaddr*`, or null.
	 * @param addressLength Platform `socklen_t*`, or null.
	 * @param userData Token returned in every completion.
	 * @return True when an SQE was available.
	 *
	 * Every accepted connection arrives as its own completion with `more` set while the request
	 * stays armed; `result` is the new descriptor. A completion without `more` is the last one -
	 * the request ended because of an error and has to be resubmitted. Closing `fd` produces no
	 * completion at all, so a server stops by cancelling the request.
	 */
	bool submitAcceptMultishot(int fd, void* address, unsigned* addressLength,
		std::uint64_t userData);

	/**
	 * @brief Queues an accept that lands directly in a fixed-file slot.
	 * @param fd Listening socket.
	 * @param address Platform `sockaddr*`, or null.
	 * @param addressLength Platform `socklen_t*`, or null.
	 * @param fileIndex Slot to fill, or `allocFileIndex` to let the kernel choose.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is 0 on success when a slot was named - **not** a descriptor, and not the index
	 * echoed back, because the caller chose it and the connection is already in it - and the
	 * allocated slot when `allocFileIndex` was passed. See
	 * @ref euph_iouring_files_links_bundles. The slot is freed with `submitCloseDirect`, not
	 * `close`.
	 */
	bool submitAcceptDirect(int fd, void* address, unsigned* addressLength, unsigned fileIndex,
		std::uint64_t userData);

	/**
	 * @brief Queues one accept that keeps landing connections in free fixed-file slots.
	 * @param fd Listening socket.
	 * @param address Platform `sockaddr*`, or null.
	 * @param addressLength Platform `socklen_t*`, or null.
	 * @param userData Token returned in every completion.
	 * @return True when an SQE was available.
	 *
	 * Each completion reports the slot the kernel allocated and keeps `more` set while armed,
	 * exactly like the descriptor form - this is the form that *does* echo an index. A full table
	 * ends the request with `-ENFILE`, so a server either sizes the table for its connection limit
	 * or re-arms on that error.
	 */
	bool submitAcceptMultishotDirect(int fd, void* address, unsigned* addressLength,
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
	 * @param incremental Let the kernel keep a buffer and fill it in pieces
	 *        (`IOU_PBUF_RING_INC`); see @ref euph_iouring_incremental.
	 * @return True on success.
	 *
	 * The memory is owned by this object and stays valid until the ring is unregistered or the
	 * queue is destroyed. One ring per queue is supported; a second call replaces nothing and
	 * fails, because two groups on one class would make `providedBuffer` ambiguous.
	 */
	bool registerProvidedBufferRing(unsigned entries, unsigned bufferSize, std::uint16_t bgid,
		bool incremental = false);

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

	/** @brief Returns whether the ring consumes its buffers incrementally. */
	[[nodiscard]] bool providedBufferIncremental() const;

	/**
	 * @brief Returns how much of one buffer the kernel has filled since it was published.
	 * @param bufferId Id reported in `AsyncCompletion::bufferId`.
	 * @return Bytes written into the buffer, or 0 for an unknown id or a non-incremental ring.
	 *
	 * Only incremental rings report partial buffers, and the completion carries no offset, so this
	 * is the cursor the caller needs: after a completion reporting `result` bytes, the new data is
	 * `[providedBufferUsed(id) - result, providedBufferUsed(id))`. Republishing the buffer resets
	 * it.
	 */
	[[nodiscard]] unsigned providedBufferUsed(std::uint16_t bufferId) const;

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
	 * @brief Queues a receive that keeps filling provided buffers from one submission.
	 * @param fd Socket.
	 * @param bgid Buffer-group id of the registered ring.
	 * @param flags `recv` flags; zero for defaults.
	 * @param userData Token returned in every completion.
	 * @return True when an SQE was available and a ring is registered for `bgid`.
	 *
	 * Data completions carry `bufferId` plus `more` while the request stays armed; the kernel
	 * takes the next buffer from the ring for each one, so successive completions usually name
	 * different buffers as the ring advances. Each also *consumes* its buffer: a long-lived
	 * receive republishes with `returnProvidedBuffer` as it drains, or the stream stops with
	 * `-ENOBUFS` after `entries` completions. `socketNotEmpty` says more data is already queued. A
	 * completion with `result` 0 (end of stream) or a negative result carries no buffer and ends
	 * the request. `bufferMore`, when set, means the reported buffer has not been released yet and
	 * must not be republished.
	 *
	 * A ring must exist first: a multishot receive carries no buffer of its own, and this returns
	 * false rather than arming an operation the kernel would fail with `-ENOBUFS`.
	 */
	bool submitRecvMultishot(int fd, std::uint16_t bgid, unsigned flags, std::uint64_t userData);

	/**
	 * @brief Queues a receive that consumes as many provided buffers as the data needs.
	 * @param fd Socket.
	 * @param bgid Buffer-group id of the registered ring.
	 * @param flags `recv` flags; zero for defaults.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available and a ring is registered for `bgid`.
	 *
	 * `IOSQE_BUFFER_SELECT` plus `IORING_RECVSEND_BUNDLE`: one request fills consecutive buffers
	 * until the data runs out. The completion reports the byte count in `result` - not a buffer
	 * count - and the first buffer id in `bufferId`; `bundledBufferCount()` gives the number of
	 * ids the completion consumed, which is what a caller republishes. Nothing is returned
	 * automatically, so skipping that step drains the ring like every other form.
	 */
	bool submitRecvBundles(int fd, std::uint16_t bgid, unsigned flags, std::uint64_t userData);

	/**
	 * @brief Queues a `sendmsg`.
	 * @param fd Socket.
	 * @param messageHeader `const struct msghdr*`.
	 * @param flags `sendmsg` flags; `MSG_ZEROCOPY` needs a ring created with that support.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitSendmsg(int fd, const void* messageHeader, unsigned flags, std::uint64_t userData);

	/// `IORING_SEND_ZC_REPORT_USAGE`: make the notification completion report whether a copy happened.
	static constexpr unsigned zcReportUsage = 1U << 3;

	/// `IORING_NOTIF_USAGE_ZC_COPIED`: what such a notification puts in `result` instead of zero.
	static constexpr int zcCopied = static_cast<int>(0x80000000U);

	/**
	 * @brief Queues a zero-copy send from a caller-owned buffer.
	 * @param fd Socket.
	 * @param buffer Source buffer; must not be modified until the notification completion.
	 * @param flags `send` flags; zero for defaults.
	 * @param zcFlags Zero-copy flags, e.g. `zcReportUsage`; zero for none.
	 * @param userData Token returned in both completions.
	 * @return True when an SQE was available.
	 *
	 * Two completions arrive per submission: the send result with `more` set, then a notification
	 * with `notification` set once the kernel no longer reads `buffer`. The notification is posted
	 * even when the send failed - a socket family without zero-copy support (`AF_UNIX`) answers
	 * `-EOPNOTSUPP` on the result completion and still notifies - so success is the result
	 * completion's `result` and never the notification's.
	 *
	 * With `zcReportUsage` the notification's `result` is 0 when the kernel really sent without
	 * copying, and `zcCopied` when it copied at least part of the data. The two are not the same
	 * question: a send that fell back to a copy succeeded, it just was not zero-copy.
	 */
	bool submitSendZc(int fd, std::span<const std::byte> buffer, unsigned flags, unsigned zcFlags,
		std::uint64_t userData);

	/**
	 * @brief Queues a zero-copy `sendmsg` with the same two-completion contract.
	 * @param fd Socket.
	 * @param messageHeader `const struct msghdr*`, which must outlive the notification.
	 * @param flags `sendmsg` flags; zero for defaults.
	 * @param userData Token returned in both completions.
	 * @return True when an SQE was available.
	 */
	bool submitSendmsgZc(int fd, const void* messageHeader, unsigned flags,
		std::uint64_t userData);

	/**
	 * @brief Queues a send that transmits whole provided buffers.
	 * @param fd Socket.
	 * @param bgid Buffer-group id of the registered ring.
	 * @param flags `send` flags; zero for defaults.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available and a ring is registered for `bgid`.
	 *
	 * The send half of @ref submitRecvBundles, with one difference that matters: the kernel sends
	 * the buffers *as published*, so a bundle send drains the ring and the caller publishes
	 * exactly the batch it wants sent - a buffer published with a stale length goes out with that
	 * length. `result` is the byte count and `bufferId` the first buffer of the batch.
	 */
	bool submitSendBundles(int fd, std::uint16_t bgid, unsigned flags, std::uint64_t userData);

	/**
	 * @brief Number of provided buffers a bundle completion consumed.
	 * @param completion Completion whose `bufferId` is the first of the run.
	 * @return Buffers from `bufferId` onwards, zero when the completion carries no bundle.
	 *
	 * A bundle reports bytes, and the buffers are fixed-size and filled in order, so the count is
	 * `ceil(result / providedBufferSize())`. It is exact for a receive, whose last buffer may be
	 * partial, and the identity only holds for a send when the buffers were published at full
	 * size - which is the contract that makes the byte count sufficient.
	 */
	[[nodiscard]] unsigned bundledBufferCount(const Elv::Io::AsyncCompletion& completion) const;

	/**
	 * @brief Registers fixed buffers for zero-copy read/write operations.
	 * @param buffers Caller-owned buffers that stay alive until unregistered.
	 * @return True on success.
	 */
	bool registerBuffers(std::span<const std::span<std::byte>> buffers);

	/** @brief Unregisters fixed buffers. */
	bool unregisterBuffers();

	/**
	 * @brief `fileIndex` sentinel asking the kernel to pick a free slot.
	 *
	 * `IORING_FILE_INDEX_ALLOC`: the completion reports the slot it chose.
	 */
	static constexpr unsigned allocFileIndex = ~0U;

	/**
	 * @brief Registers a fixed-file table.
	 * @param files Descriptors to park; -1 marks an empty slot the kernel may fill.
	 * @return True on success.
	 *
	 * The table is the prerequisite for `submitAcceptDirect`, which needs somewhere to put the
	 * accepted descriptor. Registering a table of -1 entries is the usual way to start a server:
	 * the slots exist, the descriptors do not.
	 */
	bool registerFiles(std::span<const int> files);

	/** @brief Unregisters the fixed-file table and forgets its size. */
	bool unregisterFiles();

	/** @brief Number of slots in the fixed-file table, or 0. */
	[[nodiscard]] unsigned fileCount() const;

	/**
	 * @brief Rewrites entries of the fixed-file table in place.
	 * @param files Descriptors to install; -1 empties a slot. Must outlive the operation.
	 * @param offset First slot to rewrite.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is the number of slots updated. The array is non-const because liburing's prototype
	 * is: the kernel interface is allowed to write back, so the wrapper does not cast that away.
	 */
	bool submitFilesUpdate(std::span<int> files, unsigned offset, std::uint64_t userData);

	/**
	 * @brief Creates a socket directly in a fixed-file slot.
	 * @param domain `AF_INET`, `AF_UNIX`, ...
	 * @param type `SOCK_STREAM`, `SOCK_DGRAM`, ...
	 * @param protocol Protocol, usually 0.
	 * @param fileIndex Slot to fill, or `allocFileIndex`.
	 * @param flags `SOCK_CLOEXEC`/`SOCK_NONBLOCK`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is 0 when a slot was named and the allocated slot otherwise, exactly like the accept
	 * forms.
	 */
	bool submitSocketDirect(int domain, int type, int protocol, unsigned fileIndex,
		unsigned flags, std::uint64_t userData);

	/**
	 * @brief Creates a socket in whichever fixed-file slot is free.
	 * @param domain Address family.
	 * @param type Socket type.
	 * @param protocol Protocol, usually 0.
	 * @param flags `SOCK_CLOEXEC`/`SOCK_NONBLOCK`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitSocketDirectAlloc(int domain, int type, int protocol, unsigned flags,
		std::uint64_t userData);

	/**
	 * @brief Installs a fixed-file slot as an ordinary descriptor.
	 * @param fileIndex Slot to install.
	 * @param closeOnExec Mark the new descriptor `O_CLOEXEC`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is the new descriptor. The slot stays occupied, so the slot and the descriptor refer
	 * to the same file and both have to be released.
	 */
	bool submitFixedFdInstall(unsigned fileIndex, bool closeOnExec, std::uint64_t userData);

	/**
	 * @brief Opens a path into a fixed-file slot.
	 * @param dirFd Directory the path is relative to; `AT_FDCWD` for the working directory.
	 * @param path Path to open, kept alive until the completion.
	 * @param flags `open` flags.
	 * @param mode Creation mode, for `O_CREAT`.
	 * @param fileIndex Slot to fill, or `allocFileIndex`.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is 0 when a slot was named and the allocated slot when `allocFileIndex` was passed,
	 * exactly like the accept forms. The file is then read and written through
	 * `submitReadFixedFile`/`submitWriteFixedFile` and released with `submitCloseDirect`.
	 */
	bool submitOpenDirect(int dirFd, const char* path, int flags, unsigned mode,
		unsigned fileIndex, std::uint64_t userData);

	/**
	 * @brief Queues a read from a fixed-file slot.
	 * @param fileIndex Slot, not a descriptor: `IOSQE_FIXED_FILE` is set for the caller.
	 * @param buffer Destination buffer; must outlive the operation.
	 * @param offset File offset.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitReadFixedFile(unsigned fileIndex, std::span<std::byte> buffer,
		std::uint64_t offset, std::uint64_t userData);

	/**
	 * @brief Queues a write to a fixed-file slot.
	 * @param fileIndex Slot, not a descriptor.
	 * @param buffer Source buffer; must outlive the operation.
	 * @param offset File offset.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitWriteFixedFile(unsigned fileIndex, std::span<const std::byte> buffer,
		std::uint64_t offset, std::uint64_t userData);

	/**
	 * @brief Queues a `statx`.
	 * @param dirFd Directory the path is relative to, or a descriptor with `AT_EMPTY_PATH`.
	 * @param path Path; empty with `AT_EMPTY_PATH`.
	 * @param flags `AT_*` flags.
	 * @param mask `STATX_*` fields to fill.
	 * @param statxBuffer `struct statx*`, filled by the kernel.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * There is no direct form of this operation: addressing `statx` at a fixed-file slot answers
	 * `-EBADF` on 6.18, so this takes an ordinary descriptor and the wrapper does not pretend
	 * otherwise.
	 */
	bool submitStatx(int dirFd, const char* path, int flags, unsigned mask, void* statxBuffer,
		std::uint64_t userData);

	/**
	 * @brief Attaches an event descriptor the kernel signals when completions are posted.
	 * @param fd Writable counter, typically an `eventfd`.
	 * @param asyncOnly Signal only for completions from asynchronous work.
	 * @return True on success.
	 *
	 * See @ref euph_iouring_loop for the loop this enables. The descriptor stays the caller's: it
	 * has to outlive the registration, and `unregisterEventFd` must happen before it is closed.
	 */
	bool registerEventFd(int fd, bool asyncOnly = false);

	/** @brief Detaches the registered event descriptor. */
	bool unregisterEventFd();

	/** @brief Registered event descriptor, or -1. */
	[[nodiscard]] int eventFd() const;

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
	 * @brief Queues a close of a fixed-file slot.
	 * @param fileIndex Slot reported by an `accept`-direct completion.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `close(fileIndex)` closes whichever descriptor carries that number and leaves the slot
	 * pointing at a closed file; this is the operation that frees it.
	 */
	bool submitCloseDirect(unsigned fileIndex, std::uint64_t userData);

	/**
	 * @brief Queues a receive on a fixed-file slot.
	 * @param fileIndex Slot, not a descriptor: `IOSQE_FIXED_FILE` is set for the caller.
	 * @param buffer Destination buffer; must outlive the operation.
	 * @param flags `recv` flags; zero for defaults.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * Reads and writes on slots work the same way; this exists because a connection accepted into
	 * the table is almost always read from next, and hand-setting the flag is where callers slip.
	 */
	bool submitRecvFixedFile(unsigned fileIndex, std::span<std::byte> buffer, unsigned flags,
		std::uint64_t userData);

	/**
	 * @brief Queues a send on a fixed-file slot.
	 * @param fileIndex Slot, not a descriptor.
	 * @param buffer Source buffer; must outlive the operation.
	 * @param flags `send` flags; zero for defaults.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitSendFixedFile(unsigned fileIndex, std::span<const std::byte> buffer,
		unsigned flags, std::uint64_t userData);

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
	 * @brief Links the most recently queued SQE to the one queued after it.
	 * @param hard Continue the chain when this request fails (`IOSQE_IO_HARDLINK`).
	 * @return True when a pending SQE was marked; false when nothing is queued.
	 *
	 * `IOSQE_IO_LINK` makes the next request depend on this one: if it fails, the dependent
	 * completes with `-ECANCELED` and never runs, which is how a sequence becomes atomic without a
	 * user-space state machine. `hard` runs the chain regardless and only reports the failures.
	 *
	 * Both SQEs must go out in the same batch, so this belongs between two queueing calls and
	 * before `submit()`/`wait()`. After a submission the SQE slot has been handed back to the
	 * kernel, and the answer is false rather than a write into a slot that now belongs to someone
	 * else.
	 */
	bool linkLastQueued(bool hard = false);

	/**
	 * @brief Queues a cancellation of the request submitted with a given token.
	 * @param targetUserData `userData` of the request to cancel.
	 * @param userData Token returned in the cancel's own completion.
	 * @return True when an SQE was available.
	 *
	 * The cancel completes 0 when it found the request and `-ENOENT` when it did not; the target
	 * completes `-ECANCELED`. Cancelling is the documented way to stop a multishot accept, since
	 * closing the listener leaves it armed.
	 */
	bool submitCancel(std::uint64_t targetUserData, std::uint64_t userData);

	/**
	 * @brief Posts a completion into another ring.
	 * @param targetRing Descriptor of the ring to notify, or this ring's own `ringFd()`.
	 * @param payload Value the target sees as its `result`.
	 * @param data Value the target sees as its `user_data`.
	 * @param userData Token returned in *this* ring's completion.
	 * @return True when an SQE was available.
	 *
	 * Two completions appear: ours reports 0, and the target's reports `result = payload` with
	 * `user_data = data`. A ring notifying itself is how another thread hands work to the thread
	 * that owns the ring.
	 */
	bool submitMsgRing(int targetRing, unsigned payload, std::uint64_t data,
		std::uint64_t userData);

	/**
	 * @brief Moves a registered descriptor from this ring into a slot of another.
	 * @param targetRing Descriptor of the receiving ring.
	 * @param sourceFile Slot in *this* ring's table holding the descriptor.
	 * @param targetFile Slot in the target's table, or `allocFileIndex`.
	 * @param data Value the target sees as its `user_data`.
	 * @param userData Token returned in this ring's completion.
	 * @return True when an SQE was available.
	 *
	 * This is how a socket accepted by one ring becomes readable in another; the descriptor lands
	 * in the target's table, so the target reads it with `submitRecvFixedFile`.
	 */
	bool submitMsgRingFile(int targetRing, unsigned sourceFile, unsigned targetFile,
		std::uint64_t data, std::uint64_t userData);

	/**
	 * @brief Queues a wait on a futex word.
	 * @param word Word to wait on; must stay mapped until the completion.
	 * @param expected Value the word must still hold, or the wait completes `-EAGAIN` at once.
	 * @param domain Word width and hash domain.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * Completes 0 when woken and `-EAGAIN` when the word already differs.
	 */
	bool submitFutexWait(const std::uint32_t* word, std::uint32_t expected, FutexDomain domain,
		std::uint64_t userData);

	/**
	 * @brief Queues a wake of futex waiters.
	 * @param word Word the waiters are parked on.
	 * @param waiters Maximum number of waiters to move; `UINT_MAX` wakes all of them.
	 * @param domain Word width and hash domain.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * `result` is how many waiters were woken, which is 0 when nobody was waiting.
	 */
	bool submitFutexWake(const std::uint32_t* word, unsigned waiters, FutexDomain domain,
		std::uint64_t userData);

	/**
	 * @brief Queues one wait across several futex words.
	 * @param waits `struct futex_waitv` array, passed untyped to keep this header platform-free.
	 * @param count Elements in `waits`; at most 128.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 *
	 * The vector form reports the index of the word that woke it.
	 */
	bool submitFutexWaitv(const void* waits, unsigned count, std::uint64_t userData);

	/**
	 * @brief Queues a `waitid`, so reaping a child needs no thread of its own.
	 * @param idType `P_PID`, `P_PIDFD`, `P_ALL`, ...
	 * @param id Process id the type refers to.
	 * @param info `siginfo_t*` filled with the exit information.
	 * @param options `WEXITED`/`WNOWAIT`/... flags.
	 * @param userData Token returned in the completion.
	 * @return True when an SQE was available.
	 */
	bool submitWaitid(int idType, int id, void* info, int options, std::uint64_t userData);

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
	/**
	 * @brief Updates per-buffer bookkeeping from a completion that is about to be handed over.
	 * @param completion Completion just reaped.
	 *
	 * Incremental rings report no offset, so the fill cursor is maintained here, where every
	 * completion passes, rather than asking the caller to keep it.
	 */
	void noteCompletion(const Elv::Io::AsyncCompletion& completion);

	struct Impl;                ///< Hidden liburing state.
	std::unique_ptr<Impl> impl; ///< Pimpl.
};

} // namespace Platform
} // namespace Euph

#endif // EUPHIOURING_HPP
