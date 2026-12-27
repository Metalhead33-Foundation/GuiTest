#include "EuphIoUring.hpp"
#include <cerrno>
#include <chrono>
#include <cstdint>
#ifndef ENOSYS
#define ENOSYS 38
#endif
#include <cstring>
#include <deque>
#include <limits>
#include <vector>

#if defined(MH_HAS_IO_URING)
#include <liburing.h>
#include <liburing/io_uring_version.h>
#include <linux/futex.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>

// These operations arrived in liburing 2.3 (`IORING_OP_SEND_ZC`, recv multishot, the CQE flags
// that describe them). An older header still gets a working wrapper for everything else, and the
// four calls that cannot exist there report failure instead of breaking the build.
#if IO_URING_VERSION_MAJOR > 2 \
	|| (IO_URING_VERSION_MAJOR == 2 && IO_URING_VERSION_MINOR >= 3)
#define EUPH_URING_MULTISHOT_AND_ZC 1
#endif

// Bundles are kernel 6.11+, and only recent headers define the flag. Gating on the constant itself
// means an older header loses these two calls and keeps everything else.
#if defined(IORING_RECVSEND_BUNDLE)
#define EUPH_URING_BUNDLE 1
#endif

// Incremental provided-buffer rings arrived in kernel 6.12 / liburing 2.7 alongside
// `IORING_CQE_F_BUF_MORE` (a `#define`; `IOU_PBUF_RING_INC` is an enum constant in the same release).
#if defined(IORING_CQE_F_BUF_MORE)
#define EUPH_URING_INCREMENTAL_BUF 1
#endif

// Futex operations and fixed-descriptor installation need liburing 2.6; a 2.3-2.5 header still
// builds the rest and answers false for these.
#if IO_URING_VERSION_MAJOR > 2 \
	|| (IO_URING_VERSION_MAJOR == 2 && IO_URING_VERSION_MINOR >= 6)
#define EUPH_URING_EXTENDED 1
#endif
#endif

namespace Euph {
namespace Platform {

#if defined(MH_HAS_IO_URING)

namespace {

/**
 * @brief Converts an abstract event mask to poll flags.
 * @param interest Read/write/error/hangup interest.
 * @return Poll mask.
 */
unsigned toPollMask(Elv::Io::EventMask interest) {
	unsigned mask = 0;
	if (Elv::Io::hasEvent(interest, Elv::Io::EventMask::Read)) mask |= POLLIN;
	if (Elv::Io::hasEvent(interest, Elv::Io::EventMask::Write)) mask |= POLLOUT;
	if (Elv::Io::hasEvent(interest, Elv::Io::EventMask::Error)) mask |= POLLERR;
	if (Elv::Io::hasEvent(interest, Elv::Io::EventMask::Hangup)) mask |= POLLHUP;
	return mask;
}

/**
 * @brief Converts a duration to a relative kernel timespec.
 * @param timeout Duration.
 * @return Timespec.
 */
__kernel_timespec toTimespec(Elv::Io::EventDuration timeout) {
	using namespace std::chrono;
	const auto safe = timeout > Elv::Io::EventDuration::zero()
		? timeout : Elv::Io::EventDuration::zero();
	const auto secondsPart = duration_cast<seconds>(safe);
	const auto nanosPart = duration_cast<nanoseconds>(safe - secondsPart);
	__kernel_timespec spec {};
	spec.tv_sec = static_cast<std::int64_t>(secondsPart.count());
	spec.tv_nsec = static_cast<std::int64_t>(nanosPart.count());
	return spec;
}

/**
 * @brief Copies a completion queue entry into the public record.
 * @param cqe Kernel completion.
 * @param completion Destination.
 */
void fillCompletion(const io_uring_cqe* cqe, Elv::Io::AsyncCompletion& completion) {
	completion.userData = cqe->user_data;
	completion.result = cqe->res;
	completion.flags = cqe->flags;
	completion.bytesTransferred = cqe->res > 0
		? static_cast<std::uint32_t>(cqe->res) : 0;
	// A buffer-select receive reports the buffer it filled in the upper half of `flags`; the
	// lower half carries the multishot markers. All of it is part of the answer, not diagnostics:
	// `more` says the request is still armed, `notification` says this completion is a zero-copy
	// release rather than a transfer, and `bufferMore` says the reported buffer is still the
	// kernel's.
	completion.bufferId = (cqe->flags & IORING_CQE_F_BUFFER) != 0
		? static_cast<std::uint16_t>(cqe->flags >> IORING_CQE_BUFFER_SHIFT) : 0;
	completion.more = (cqe->flags & IORING_CQE_F_MORE) != 0;
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	completion.notification = (cqe->flags & IORING_CQE_F_NOTIF) != 0;
	completion.socketNotEmpty = (cqe->flags & IORING_CQE_F_SOCK_NONEMPTY) != 0;
#if defined(EUPH_URING_INCREMENTAL_BUF)
	completion.bufferMore = (cqe->flags & IORING_CQE_F_BUF_MORE) != 0;
#endif
#endif
}

} // namespace

/** @brief Page alignment the kernel requires for the provided-buffer ring metadata. */
constexpr std::size_t providedRingAlignment = 4096;

/**
 * @brief Futex2 size and domain bits, which io_uring stores in the descriptor field.
 * @param domain Word width and hash domain.
 * @return `FUTEX_32`, plus `FUTEX_PRIVATE_FLAG` for a word private to this process.
 *
 * `FUTEX_32` is the uapi's historical alias for `FUTEX2_SIZE_U32`; the kernel reverses the mapping
 * in `futex2_to_flags`, where *absence* of the private bit means a shared word.
 */
unsigned toFutexFlags(Euph::Platform::FutexDomain domain) {
	return FUTEX_32
		| (domain == Euph::Platform::FutexDomain::Private32 ? FUTEX_PRIVATE_FLAG : 0u);
}

/** @brief All futex bits; a wider mask is rejected because it cannot fit a 32-bit word. */
constexpr unsigned futexAllBits = 0xFFFFFFFFu;

struct IoUring::Impl {
	io_uring ring {};
	bool initialized = false;
	int error = 0;
	unsigned flags = 0;  ///< Setup flags the queue was actually created with.
	bool sqPoll = false; ///< A kernel thread drains the SQ.
	unsigned files = 0;  ///< Slots in the registered fixed-file table.
	int eventFd = -1;    ///< Descriptor the kernel signals on new completions, or -1.
	io_uring_sqe* lastSqe = nullptr; ///< SQE most recently filled, for `linkLastQueued`.
	std::deque<__kernel_timespec> timeouts; ///< Stable storage for timeout SQEs.

	/**
	 * @brief One registered provided-buffer ring and the memory it points into.
	 *
	 * The metadata has to be page-aligned because the kernel maps it; the buffers themselves have
	 * no alignment requirement but are kept in one allocation so that `providedBuffer` is an
	 * offset computation and not a lookup.
	 */
	struct ProvidedRing {
		std::uint16_t bgid = 0;
		unsigned entries = 0;
		unsigned bufferSize = 0;
		bool incremental = false;          ///< Kernel keeps a buffer across completions.
		io_uring_buf_ring* ring = nullptr;
		void* metadata = nullptr;		   ///< Aligned allocation backing `ring`.
		std::unique_ptr<std::byte[]> data; ///< `entries * bufferSize` bytes of buffers.
		std::vector<unsigned> used;        ///< Per-buffer fill cursor, for incremental rings.
	};
	std::optional<ProvidedRing> providedRing;
};

static_assert(IoUring::zcReportUsage == IORING_SEND_ZC_REPORT_USAGE,
	"zcReportUsage must mirror the kernel's IORING_SEND_ZC_REPORT_USAGE");
static_assert(static_cast<unsigned>(IoUring::zcCopied) == IORING_NOTIF_USAGE_ZC_COPIED,
	"zcCopied must mirror the kernel's IORING_NOTIF_USAGE_ZC_COPIED");
static_assert(IoUring::allocFileIndex == IORING_FILE_INDEX_ALLOC,
	"allocFileIndex must mirror the kernel's IORING_FILE_INDEX_ALLOC");

IoUring::IoUring(unsigned entries, unsigned flags) : impl(std::make_unique<Impl>()) {
	// The flag word is taken literally here: no member of the options struct is inferred from it.
	io_uring_params params {};
	params.flags = flags;
	const int result = io_uring_queue_init_params(entries, &impl->ring, &params);
	if (result < 0) {
		impl->error = result;
		return;
	}
	impl->initialized = true;
	impl->flags = params.flags;
	impl->sqPoll = (params.flags & IORING_SETUP_SQPOLL) != 0;
}

IoUring::IoUring(const IoUringOptions& options) : impl(std::make_unique<Impl>()) {
	// `io_uring_queue_init` is this same call with a zeroed params struct; going through the
	// params form is what makes the SQ thread's CPU and idle timeout reachable at all.
	io_uring_params params {};
	params.flags = options.setupFlags;
	if (options.sqPoll || options.sqThreadCpu.has_value()) params.flags |= IORING_SETUP_SQPOLL;
	if (options.sqThreadCpu.has_value()) {
		params.flags |= IORING_SETUP_SQ_AFF;
		params.sq_thread_cpu = *options.sqThreadCpu;
	}
	params.sq_thread_idle = options.sqThreadIdleMs;
	const int result = io_uring_queue_init_params(options.entries, &impl->ring, &params);
	if (result < 0) {
		// SQPOLL needs privileges before kernel 5.13 and can be refused in containers; that is
		// the same shape as any other init failure, so the caller's fallback path is unchanged.
		impl->error = result;
		return;
	}
	impl->initialized = true;
	impl->flags = params.flags;
	impl->sqPoll = (params.flags & IORING_SETUP_SQPOLL) != 0;
}

IoUring::~IoUring() {
	if (impl == nullptr) {
		return;
	}
	if (impl->providedRing.has_value()) {
		io_uring_unregister_buf_ring(&impl->ring, impl->providedRing->bgid);
		::operator delete(impl->providedRing->metadata, std::align_val_t(providedRingAlignment));
		impl->providedRing.reset();
	}
	// The kernel holds a reference to the event descriptor until this call, so it has to happen
	// before the queue goes away - the caller owns the descriptor and may close it any time after.
	if (impl->eventFd >= 0) io_uring_unregister_eventfd(&impl->ring);
	if (impl->initialized) io_uring_queue_exit(&impl->ring);
}

bool IoUring::isValid() const { return impl != nullptr && impl->initialized; }

int IoUring::lastError() const { return impl != nullptr ? impl->error : -ENOSYS; }

unsigned IoUring::queueDepth() const {
	return impl != nullptr && impl->initialized ? impl->ring.sq.ring_entries : 0;
}

unsigned IoUring::setupFlags() const { return impl != nullptr ? impl->flags : 0; }

int IoUring::ringFd() const {
	return impl != nullptr && impl->initialized ? impl->ring.ring_fd : -1;
}

bool IoUring::sqPollEnabled() const { return impl != nullptr && impl->sqPoll; }

bool IoUring::submitNop(std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_nop(sqe);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitRead(int fd, std::span<std::byte> buffer, std::uint64_t offset,
	std::uint64_t userData) {
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_read(sqe, fd, buffer.data(), static_cast<unsigned>(buffer.size()), offset);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitWrite(int fd, std::span<const std::byte> buffer, std::uint64_t offset,
	std::uint64_t userData) {
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_write(sqe, fd, buffer.data(), static_cast<unsigned>(buffer.size()), offset);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitAccept(int fd, void* address, unsigned* addressLength,
	std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_accept(sqe, fd, static_cast<sockaddr*>(address),
		reinterpret_cast<socklen_t*>(addressLength), 0);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitAcceptMultishotDirect(int fd, void* address, unsigned* addressLength,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	// Without a table there is nowhere to put the connection; the kernel would fail the request
	// rather than the submission, which hides the caller's mistake behind a completion.
	if (impl->files == 0) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_multishot_accept_direct(sqe, fd, static_cast<sockaddr*>(address),
		reinterpret_cast<socklen_t*>(addressLength), 0);
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) address; (void) addressLength; (void) userData;
	return false;
#endif
}

bool IoUring::submitAcceptDirect(int fd, void* address, unsigned* addressLength,
	unsigned fileIndex, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	if (impl->files == 0 || (fileIndex != allocFileIndex && fileIndex >= impl->files)) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_accept_direct(sqe, fd, static_cast<sockaddr*>(address),
		reinterpret_cast<socklen_t*>(addressLength), 0, fileIndex);
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) address; (void) addressLength; (void) fileIndex; (void) userData;
	return false;
#endif
}

bool IoUring::submitAcceptMultishot(int fd, void* address, unsigned* addressLength,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_multishot_accept(sqe, fd, static_cast<sockaddr*>(address),
		reinterpret_cast<socklen_t*>(addressLength), 0);
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) address; (void) addressLength; (void) userData;
	return false;
#endif
}

bool IoUring::submitConnect(int fd, const void* address, unsigned addressLength,
	std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_connect(sqe, fd, static_cast<const sockaddr*>(address),
		static_cast<socklen_t>(addressLength));
	sqe->user_data = userData;
	return true;
}

bool IoUring::registerBuffers(std::span<const std::span<std::byte>> buffers) {
	if (!isValid() || buffers.size() > std::numeric_limits<unsigned>::max()) return false;
	std::vector<iovec> vectors;
	vectors.reserve(buffers.size());
	for (const auto& buffer : buffers) {
		vectors.push_back(iovec { buffer.data(), buffer.size() });
	}
	const int result = io_uring_register_buffers(&impl->ring, vectors.data(),
		static_cast<unsigned>(vectors.size()));
	if (result < 0) {
		impl->error = result;
		return false;
	}
	return true;
}

bool IoUring::unregisterBuffers() {
	if (!isValid()) return false;
	const int result = io_uring_unregister_buffers(&impl->ring);
	if (result < 0) {
		impl->error = result;
		return false;
	}
	return true;
}

bool IoUring::registerFiles(std::span<const int> files) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || files.empty()) return false;
	const int result = io_uring_register_files(&impl->ring, files.data(),
		static_cast<unsigned>(files.size()));
	if (result < 0) {
		impl->error = result;
		return false;
	}
	impl->files = static_cast<unsigned>(files.size());
	return true;
#else
	(void) files;
	return false;
#endif
}

bool IoUring::unregisterFiles() {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->files == 0) return false;
	const int result = io_uring_unregister_files(&impl->ring);
	if (result < 0) {
		impl->error = result;
		return false;
	}
	impl->files = 0;
	return true;
#else
	return false;
#endif
}

unsigned IoUring::fileCount() const { return impl != nullptr ? impl->files : 0; }

bool IoUring::submitOpenDirect(int dirFd, const char* path, int flags, unsigned mode,
	unsigned fileIndex, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || path == nullptr) return false;
	if (impl->files == 0 || (fileIndex != allocFileIndex && fileIndex >= impl->files)) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_openat_direct(sqe, dirFd, path, flags, static_cast<mode_t>(mode), fileIndex);
	sqe->user_data = userData;
	return true;
#else
	(void) dirFd; (void) path; (void) flags; (void) mode; (void) fileIndex; (void) userData;
	return false;
#endif
}

bool IoUring::submitReadFixedFile(unsigned fileIndex, std::span<std::byte> buffer,
	std::uint64_t offset, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->files == 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_read(sqe, static_cast<int>(fileIndex), buffer.data(), buffer.size(), offset);
	sqe->flags |= IOSQE_FIXED_FILE;
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) buffer; (void) offset; (void) userData;
	return false;
#endif
}

bool IoUring::submitWriteFixedFile(unsigned fileIndex, std::span<const std::byte> buffer,
	std::uint64_t offset, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->files == 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_write(sqe, static_cast<int>(fileIndex), buffer.data(), buffer.size(), offset);
	sqe->flags |= IOSQE_FIXED_FILE;
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) buffer; (void) offset; (void) userData;
	return false;
#endif
}

bool IoUring::submitStatx(int dirFd, const char* path, int flags, unsigned mask,
	void* statxBuffer, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || path == nullptr || statxBuffer == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_statx(sqe, dirFd, path, flags, mask,
		static_cast<struct statx*>(statxBuffer));
	sqe->user_data = userData;
	return true;
#else
	(void) dirFd; (void) path; (void) flags; (void) mask; (void) statxBuffer; (void) userData;
	return false;
#endif
}

bool IoUring::registerEventFd(int fd, bool asyncOnly) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || fd < 0) return false;
	const int result = asyncOnly ? io_uring_register_eventfd_async(&impl->ring, fd)
								 : io_uring_register_eventfd(&impl->ring, fd);
	if (result < 0) {
		impl->error = result;
		return false;
	}
	impl->eventFd = fd;
	return true;
#else
	(void) fd; (void) asyncOnly;
	return false;
#endif
}

bool IoUring::unregisterEventFd() {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->eventFd < 0) return false;
	const int result = io_uring_unregister_eventfd(&impl->ring);
	if (result < 0) {
		impl->error = result;
		return false;
	}
	impl->eventFd = -1;
	return true;
#else
	return false;
#endif
}

int IoUring::eventFd() const { return impl != nullptr ? impl->eventFd : -1; }

bool IoUring::submitReadFixed(int fd, std::span<std::byte> buffer, std::uint64_t offset,
	unsigned bufferIndex, std::uint64_t userData) {
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_read_fixed(sqe, fd, buffer.data(), static_cast<unsigned>(buffer.size()),
		offset, static_cast<int>(bufferIndex));
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitWriteFixed(int fd, std::span<const std::byte> buffer, std::uint64_t offset,
	unsigned bufferIndex, std::uint64_t userData) {
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_write_fixed(sqe, fd, buffer.data(), static_cast<unsigned>(buffer.size()),
		offset, static_cast<int>(bufferIndex));
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitCloseDirect(unsigned fileIndex, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	if (impl->files == 0 || fileIndex >= impl->files) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_close_direct(sqe, fileIndex);
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) userData;
	return false;
#endif
}

bool IoUring::submitRecvFixedFile(unsigned fileIndex, std::span<std::byte> buffer, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->files == 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_recv(sqe, static_cast<int>(fileIndex), buffer.data(), buffer.size(),
		static_cast<int>(flags));
	// The index is a slot, not a descriptor: without this flag the kernel reads the number as an
	// fd and either fails or, worse, talks to whatever descriptor carries it.
	sqe->flags |= IOSQE_FIXED_FILE;
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) buffer; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSendFixedFile(unsigned fileIndex, std::span<const std::byte> buffer,
	unsigned flags, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || impl->files == 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_send(sqe, static_cast<int>(fileIndex), buffer.data(), buffer.size(),
		static_cast<int>(flags));
	sqe->flags |= IOSQE_FIXED_FILE;
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) buffer; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSocketDirect(int domain, int type, int protocol, unsigned fileIndex,
	unsigned flags, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	if (impl->files == 0 || (fileIndex != allocFileIndex && fileIndex >= impl->files)) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_socket_direct(sqe, domain, type, protocol, fileIndex, flags);
	sqe->user_data = userData;
	return true;
#else
	(void) domain; (void) type; (void) protocol; (void) fileIndex; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSocketDirectAlloc(int domain, int type, int protocol, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	if (impl->files == 0) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_socket_direct_alloc(sqe, domain, type, protocol, flags);
	sqe->user_data = userData;
	return true;
#else
	(void) domain; (void) type; (void) protocol; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitFilesUpdate(std::span<int> files, unsigned offset, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || files.empty() || impl->files == 0) return false;
	if (files.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_files_update(sqe, files.data(), static_cast<unsigned>(files.size()),
		static_cast<int>(offset));
	sqe->user_data = userData;
	return true;
#else
	(void) files; (void) offset; (void) userData;
	return false;
#endif
}

bool IoUring::submitFixedFdInstall(unsigned fileIndex, bool closeOnExec,
	std::uint64_t userData) {
#if defined(EUPH_URING_EXTENDED)
	if (!isValid()) return false;
	if (impl->files == 0 || fileIndex >= impl->files) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_fixed_fd_install(sqe, static_cast<int>(fileIndex),
		closeOnExec ? 0 : IORING_FIXED_FD_NO_CLOEXEC);
	sqe->user_data = userData;
	return true;
#else
	(void) fileIndex; (void) closeOnExec; (void) userData;
	return false;
#endif
}

bool IoUring::registerProvidedBufferRing(unsigned entries, unsigned bufferSize,
	std::uint16_t bgid, bool incremental) {
	if (!isValid() || entries == 0 || bufferSize == 0) return false;
	// The kernel masks the id with `entries - 1`, so a non-power-of-two ring would alias buffers.
	if ((entries & (entries - 1)) != 0) {
		impl->error = -EINVAL;
		return false;
	}
	if (impl->providedRing.has_value()) {
		impl->error = -EEXIST;
		return false;
	}

#if !defined(EUPH_URING_INCREMENTAL_BUF)
	if (incremental) {
		impl->error = -ENOSYS;
		return false;
	}
#endif

	const std::size_t metadataBytes = std::size_t(entries) * sizeof(io_uring_buf);
	void* metadata = ::operator new(metadataBytes, std::align_val_t(providedRingAlignment));
	std::memset(metadata, 0, metadataBytes);
	auto data = std::make_unique<std::byte[]>(std::size_t(entries) * bufferSize);

	io_uring_buf_ring* ring = static_cast<io_uring_buf_ring*>(metadata);
	io_uring_buf_ring_init(ring);
	for (unsigned index = 0; index < entries; ++index) {
		io_uring_buf_ring_add(ring, data.get() + std::size_t(index) * bufferSize, bufferSize,
			static_cast<unsigned short>(index), static_cast<int>(entries - 1),
			static_cast<int>(index));
	}
	io_uring_buf_ring_advance(ring, static_cast<int>(entries));

	io_uring_buf_reg registration {};
	registration.ring_addr = reinterpret_cast<std::uint64_t>(metadata);
	registration.ring_entries = entries;
	registration.bgid = bgid;
#if defined(EUPH_URING_INCREMENTAL_BUF)
	const unsigned regFlags = incremental ? IOU_PBUF_RING_INC : 0;
#else
	const unsigned regFlags = 0;
#endif
	const int result = io_uring_register_buf_ring(&impl->ring, &registration, regFlags);
	if (result < 0) {
		::operator delete(metadata, std::align_val_t(providedRingAlignment));
		impl->error = result;
		return false;
	}

	Impl::ProvidedRing provided;
	provided.bgid = bgid;
	provided.entries = entries;
	provided.bufferSize = bufferSize;
	provided.incremental = incremental;
	provided.ring = ring;
	provided.metadata = metadata;
	provided.data = std::move(data);
	provided.used.assign(entries, 0);
	impl->providedRing = std::move(provided);
	return true;
}

bool IoUring::unregisterProvidedBufferRing() {
	if (!isValid() || !impl->providedRing.has_value()) return false;
	const int result = io_uring_unregister_buf_ring(&impl->ring, impl->providedRing->bgid);
	if (result < 0) {
		impl->error = result;
		return false;
	}
	::operator delete(impl->providedRing->metadata, std::align_val_t(providedRingAlignment));
	impl->providedRing.reset();
	return true;
}

unsigned IoUring::providedBufferCount() const {
	return impl != nullptr && impl->providedRing.has_value() ? impl->providedRing->entries : 0;
}

unsigned IoUring::providedBufferSize() const {
	return impl != nullptr && impl->providedRing.has_value() ? impl->providedRing->bufferSize : 0;
}

std::span<std::byte> IoUring::providedBuffer(std::uint16_t bufferId) const {
	if (impl == nullptr || !impl->providedRing.has_value()) return {};
	const Impl::ProvidedRing& provided = *impl->providedRing;
	if (bufferId >= provided.entries) return {};
	return std::span<std::byte>(provided.data.get() + std::size_t(bufferId) * provided.bufferSize,
		provided.bufferSize);
}

bool IoUring::providedBufferIncremental() const {
	return impl != nullptr && impl->providedRing.has_value()
		&& impl->providedRing->incremental;
}

unsigned IoUring::providedBufferUsed(std::uint16_t bufferId) const {
	if (impl == nullptr || !impl->providedRing.has_value()) return 0;
	const Impl::ProvidedRing& provided = *impl->providedRing;
	if (!provided.incremental || bufferId >= provided.entries) return 0;
	return provided.used[bufferId];
}

bool IoUring::returnProvidedBuffer(std::uint16_t bufferId) {
	if (impl == nullptr || !impl->providedRing.has_value()) return false;
	Impl::ProvidedRing& provided = *impl->providedRing;
	if (bufferId >= provided.entries) return false;
	// Re-publishing is a ring operation, not a submission: the kernel reads the ring directly,
	// so `advance` is what makes the buffer visible to it again. The fill cursor belongs to the
	// publication, so it restarts here.
	provided.used[bufferId] = 0;
	io_uring_buf_ring_add(provided.ring,
		provided.data.get() + std::size_t(bufferId) * provided.bufferSize, provided.bufferSize,
		bufferId, static_cast<int>(provided.entries - 1), 0);
	io_uring_buf_ring_advance(provided.ring, 1);
	return true;
}

bool IoUring::submitRecvmsg(int fd, void* messageHeader, unsigned flags, std::uint16_t bgid,
	std::uint64_t userData) {
	if (!isValid() || messageHeader == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_recvmsg(sqe, fd, static_cast<msghdr*>(messageHeader), static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitRecvBufferSelect(int fd, unsigned length, unsigned flags,
	std::uint16_t bgid, std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	// `recv` with a null buffer plus IOSQE_BUFFER_SELECT: the kernel substitutes the chosen buffer
	// from the provided ring for `length` bytes.
	io_uring_prep_recv(sqe, fd, nullptr, length, static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitRecvMultishot(int fd, std::uint16_t bgid, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid()) return false;
	// Without a ring under that id there is no buffer to select, and the operation would fail
	// every completion with -ENOBUFS. Naming the mistake here is better than a stream of errors.
	if (!impl->providedRing.has_value() || impl->providedRing->bgid != bgid) {
		impl->error = -ENOBUFS;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_recv_multishot(sqe, fd, nullptr, 0, static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) bgid; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSendmsg(int fd, const void* messageHeader, unsigned flags,
	std::uint64_t userData) {
	if (!isValid() || messageHeader == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_sendmsg(sqe, fd, static_cast<const msghdr*>(messageHeader),
		static_cast<int>(flags));
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitSendZc(int fd, std::span<const std::byte> buffer, unsigned flags,
	unsigned zcFlags, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_send_zc(sqe, fd, buffer.data(), buffer.size(), static_cast<int>(flags), zcFlags);
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) buffer; (void) flags; (void) zcFlags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSendmsgZc(int fd, const void* messageHeader, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || messageHeader == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_sendmsg_zc(sqe, fd, static_cast<const msghdr*>(messageHeader),
		static_cast<int>(flags));
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) messageHeader; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitRecvBundles(int fd, std::uint16_t bgid, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_BUNDLE)
	if (!isValid()) return false;
	if (!impl->providedRing.has_value() || impl->providedRing->bgid != bgid) {
		impl->error = -ENOBUFS;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_recv(sqe, fd, nullptr, 0, static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->ioprio |= IORING_RECVSEND_BUNDLE;
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) bgid; (void) flags; (void) userData;
	return false;
#endif
}

bool IoUring::submitSendBundles(int fd, std::uint16_t bgid, unsigned flags,
	std::uint64_t userData) {
#if defined(EUPH_URING_BUNDLE)
	if (!isValid()) return false;
	if (!impl->providedRing.has_value() || impl->providedRing->bgid != bgid) {
		impl->error = -ENOBUFS;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_send(sqe, fd, nullptr, 0, static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->ioprio |= IORING_RECVSEND_BUNDLE;
	sqe->user_data = userData;
	return true;
#else
	(void) fd; (void) bgid; (void) flags; (void) userData;
	return false;
#endif
}

unsigned IoUring::bundledBufferCount(const Elv::Io::AsyncCompletion& completion) const {
	if (completion.result <= 0 || impl == nullptr || !impl->providedRing.has_value()) return 0;
	const unsigned bufferSize = impl->providedRing->bufferSize;
	if (bufferSize == 0) return 0;
	// Buffers are filled in order and all but the last are full, so rounding up the byte count by
	// the buffer size is the number of ids the completion consumed.
	return (static_cast<unsigned>(completion.result) + bufferSize - 1) / bufferSize;
}

bool IoUring::submitPollAdd(int fd, Elv::Io::EventMask interest, std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_poll_add(sqe, fd, toPollMask(interest));
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitTimeout(Elv::Io::EventDuration timeout, std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	impl->timeouts.push_back(toTimespec(timeout));
	io_uring_prep_timeout(sqe, &impl->timeouts.back(), 1, 0);
	sqe->user_data = userData;
	return true;
}

bool IoUring::linkLastQueued(bool hard) {
	if (!isValid() || impl->lastSqe == nullptr) return false;
	// Only the SQE is touched: a chain is built by queueing two requests and calling this between
	// them, and nothing is submitted here.
	impl->lastSqe->flags |= hard ? IOSQE_IO_HARDLINK : IOSQE_IO_LINK;
	return true;
}

bool IoUring::submitCancel(std::uint64_t targetUserData, std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_cancel64(sqe, targetUserData, 0);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitMsgRing(int targetRing, unsigned payload, std::uint64_t data,
	std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || targetRing < 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	// The target sees `payload` as its result and `data` as its user_data; `off` carries the latter.
	io_uring_prep_msg_ring(sqe, targetRing, payload, data, 0);
	sqe->user_data = userData;
	return true;
#else
	(void) targetRing; (void) payload; (void) data; (void) userData;
	return false;
#endif
}

bool IoUring::submitMsgRingFile(int targetRing, unsigned sourceFile, unsigned targetFile,
	std::uint64_t data, std::uint64_t userData) {
#if defined(EUPH_URING_MULTISHOT_AND_ZC)
	if (!isValid() || targetRing < 0) return false;
	if (impl->files == 0 || sourceFile >= impl->files) {
		impl->error = -EINVAL;
		return false;
	}
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_msg_ring_fd(sqe, targetRing, static_cast<int>(sourceFile),
		static_cast<int>(targetFile), data, 0);
	sqe->user_data = userData;
	return true;
#else
	(void) targetRing; (void) sourceFile; (void) targetFile; (void) data; (void) userData;
	return false;
#endif
}

bool IoUring::submitFutexWait(const std::uint32_t* word, std::uint32_t expected,
	FutexDomain domain, std::uint64_t userData) {
#if defined(EUPH_URING_EXTENDED)
	if (!isValid() || word == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_futex_wait(sqe, word, expected, futexAllBits, toFutexFlags(domain), 0);
	sqe->user_data = userData;
	return true;
#else
	(void) word; (void) expected; (void) domain; (void) userData;
	return false;
#endif
}

bool IoUring::submitFutexWake(const std::uint32_t* word, unsigned waiters, FutexDomain domain,
	std::uint64_t userData) {
#if defined(EUPH_URING_EXTENDED)
	if (!isValid() || word == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_futex_wake(sqe, word, waiters, futexAllBits, toFutexFlags(domain), 0);
	sqe->user_data = userData;
	return true;
#else
	(void) word; (void) waiters; (void) domain; (void) userData;
	return false;
#endif
}

bool IoUring::submitFutexWaitv(const void* waits, unsigned count, std::uint64_t userData) {
#if defined(EUPH_URING_EXTENDED)
	if (!isValid() || waits == nullptr || count == 0) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_futex_waitv(sqe, static_cast<const struct futex_waitv*>(waits), count, 0);
	sqe->user_data = userData;
	return true;
#else
	(void) waits; (void) count; (void) userData;
	return false;
#endif
}

bool IoUring::submitWaitid(int idType, int id, void* info, int options,
	std::uint64_t userData) {
#if defined(EUPH_URING_EXTENDED)
	if (!isValid() || info == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	impl->lastSqe = sqe;
	io_uring_prep_waitid(sqe, static_cast<idtype_t>(idType), static_cast<id_t>(id),
		static_cast<siginfo_t*>(info), options, 0);
	sqe->user_data = userData;
	return true;
#else
	(void) idType; (void) id; (void) info; (void) options; (void) userData;
	return false;
#endif
}

int IoUring::submit() {
	if (!isValid()) return -ENOSYS;
	const int submitted = io_uring_submit(&impl->ring);
	// The SQE slots belong to the kernel again, so a link flag applied from here on would land on
	// somebody else's request; the tracker starts over instead of pointing into a reused slot.
	impl->lastSqe = nullptr;
	if (submitted < 0) impl->error = submitted;
	return submitted;
}

int IoUring::wait(std::span<Elv::Io::AsyncCompletion> completions,
	std::optional<Elv::Io::EventDuration> timeout) {
	if (!isValid()) return -ENOSYS;
	if (completions.empty()) return 0;

	const int submitted = io_uring_submit(&impl->ring);
	if (submitted < 0) {
		impl->error = submitted;
		return submitted;
	}
	impl->lastSqe = nullptr;

	io_uring_cqe* cqe = nullptr;
	int result = 0;
	if (!timeout.has_value()) {
		result = io_uring_wait_cqe(&impl->ring, &cqe);
	} else if (*timeout <= Elv::Io::EventDuration::zero()) {
		result = io_uring_peek_cqe(&impl->ring, &cqe);
	} else {
		__kernel_timespec spec = toTimespec(*timeout);
		result = io_uring_wait_cqe_timeout(&impl->ring, &cqe, &spec);
	}
	if (result == -ETIME || result == -EAGAIN) return 0;
	if (result < 0) {
		impl->error = result;
		return result;
	}

	std::size_t written = 0;
	while (cqe != nullptr && written < completions.size()) {
		fillCompletion(cqe, completions[written]);
		noteCompletion(completions[written]);
		io_uring_cqe_seen(&impl->ring, cqe);
		++written;
		if (written >= completions.size()) break;
		result = io_uring_peek_cqe(&impl->ring, &cqe);
		if (result < 0) break;
	}
	return static_cast<int>(written);
}

bool IoUring::tryPop(Elv::Io::AsyncCompletion& completion) {
	if (!isValid()) return false;
	io_uring_cqe* cqe = nullptr;
	const int result = io_uring_peek_cqe(&impl->ring, &cqe);
	if (result < 0 || cqe == nullptr) return false;
	fillCompletion(cqe, completion);
	noteCompletion(completion);
	io_uring_cqe_seen(&impl->ring, cqe);
	return true;
}

void IoUring::noteCompletion(const Elv::Io::AsyncCompletion& completion) {
	if (impl == nullptr || !impl->providedRing.has_value()) return;
	Impl::ProvidedRing& provided = *impl->providedRing;
	// Only incremental rings report partial buffers, and only they need a cursor: the kernel
	// keeps the buffer and fills it in pieces, without ever saying at which offset.
	if (!provided.incremental || completion.result <= 0) return;
	if (completion.bufferId >= provided.entries) return;
	provided.used[completion.bufferId] += static_cast<unsigned>(completion.result);
}

bool IoUring::runtimeAvailable() {
	io_uring ring {};
	const int result = io_uring_queue_init(8, &ring, 0);
	if (result < 0) return false;
	io_uring_queue_exit(&ring);
	return true;
}

#else

struct IoUring::Impl {
	int error = -ENOSYS;
};

IoUring::IoUring(unsigned, unsigned) : impl(std::make_unique<Impl>()) {}
IoUring::IoUring(const IoUringOptions&) : impl(std::make_unique<Impl>()) {}
IoUring::~IoUring() = default;
bool IoUring::isValid() const { return false; }
int IoUring::lastError() const { return impl != nullptr ? impl->error : -ENOSYS; }
unsigned IoUring::queueDepth() const { return 0; }
unsigned IoUring::setupFlags() const { return 0; }
bool IoUring::sqPollEnabled() const { return false; }
bool IoUring::registerFiles(std::span<const int>) { return false; }
bool IoUring::unregisterFiles() { return false; }
unsigned IoUring::fileCount() const { return 0; }
bool IoUring::submitAcceptDirect(int, void*, unsigned*, unsigned, std::uint64_t) { return false; }
bool IoUring::submitAcceptMultishotDirect(int, void*, unsigned*, std::uint64_t) { return false; }
bool IoUring::submitCloseDirect(unsigned, std::uint64_t) { return false; }
bool IoUring::submitRecvFixedFile(unsigned, std::span<std::byte>, unsigned,
	std::uint64_t) { return false; }
bool IoUring::submitSendFixedFile(unsigned, std::span<const std::byte>, unsigned,
	std::uint64_t) { return false; }
bool IoUring::linkLastQueued(bool) { return false; }
bool IoUring::submitCancel(std::uint64_t, std::uint64_t) { return false; }
bool IoUring::submitMsgRing(int, unsigned, std::uint64_t, std::uint64_t) { return false; }
bool IoUring::submitMsgRingFile(int, unsigned, unsigned, std::uint64_t, std::uint64_t) {
	return false;
}
bool IoUring::submitFutexWait(const std::uint32_t*, std::uint32_t, FutexDomain,
	std::uint64_t) { return false; }
bool IoUring::submitFutexWake(const std::uint32_t*, unsigned, FutexDomain,
	std::uint64_t) { return false; }
bool IoUring::submitFutexWaitv(const void*, unsigned, std::uint64_t) { return false; }
bool IoUring::submitWaitid(int, int, void*, int, std::uint64_t) { return false; }
bool IoUring::submitSocketDirect(int, int, int, unsigned, unsigned, std::uint64_t) {
	return false;
}
bool IoUring::submitSocketDirectAlloc(int, int, int, unsigned, std::uint64_t) { return false; }
bool IoUring::submitFilesUpdate(std::span<int>, unsigned, std::uint64_t) { return false; }
bool IoUring::submitFixedFdInstall(unsigned, bool, std::uint64_t) { return false; }
int IoUring::ringFd() const { return -1; }
bool IoUring::submitOpenDirect(int, const char*, int, unsigned, unsigned, std::uint64_t) {
	return false;
}
bool IoUring::submitReadFixedFile(unsigned, std::span<std::byte>, std::uint64_t,
	std::uint64_t) { return false; }
bool IoUring::submitWriteFixedFile(unsigned, std::span<const std::byte>, std::uint64_t,
	std::uint64_t) { return false; }
bool IoUring::submitStatx(int, const char*, int, unsigned, void*, std::uint64_t) { return false; }
bool IoUring::registerEventFd(int, bool) { return false; }
bool IoUring::unregisterEventFd() { return false; }
int IoUring::eventFd() const { return -1; }
void IoUring::noteCompletion(const Elv::Io::AsyncCompletion&) {}
bool IoUring::submitRecvBundles(int, std::uint16_t, unsigned, std::uint64_t) { return false; }
bool IoUring::submitSendBundles(int, std::uint16_t, unsigned, std::uint64_t) { return false; }
unsigned IoUring::bundledBufferCount(const Elv::Io::AsyncCompletion&) const { return 0; }
bool IoUring::submitNop(std::uint64_t) { return false; }
bool IoUring::submitRead(int, std::span<std::byte>, std::uint64_t, std::uint64_t) { return false; }
bool IoUring::submitWrite(int, std::span<const std::byte>, std::uint64_t, std::uint64_t) { return false; }
bool IoUring::registerProvidedBufferRing(unsigned, unsigned, std::uint16_t, bool) { return false; }
bool IoUring::unregisterProvidedBufferRing() { return false; }
unsigned IoUring::providedBufferCount() const { return 0; }
unsigned IoUring::providedBufferSize() const { return 0; }
std::span<std::byte> IoUring::providedBuffer(std::uint16_t) const { return {}; }
bool IoUring::providedBufferIncremental() const { return false; }
unsigned IoUring::providedBufferUsed(std::uint16_t) const { return 0; }
bool IoUring::returnProvidedBuffer(std::uint16_t) { return false; }
bool IoUring::submitRecvmsg(int, void*, unsigned, std::uint16_t, std::uint64_t) { return false; }
bool IoUring::submitRecvBufferSelect(int, unsigned, unsigned, std::uint16_t, std::uint64_t) {
	return false;
}
bool IoUring::submitSendmsg(int, const void*, unsigned, std::uint64_t) { return false; }
bool IoUring::submitPollAdd(int, Elv::Io::EventMask, std::uint64_t) { return false; }
bool IoUring::submitAccept(int, void*, unsigned*, std::uint64_t) { return false; }
bool IoUring::submitAcceptMultishot(int, void*, unsigned*, std::uint64_t) { return false; }
bool IoUring::submitRecvMultishot(int, std::uint16_t, unsigned, std::uint64_t) { return false; }
bool IoUring::submitSendZc(int, std::span<const std::byte>, unsigned, unsigned,
	std::uint64_t) { return false; }
bool IoUring::submitSendmsgZc(int, const void*, unsigned, std::uint64_t) { return false; }
bool IoUring::submitConnect(int, const void*, unsigned, std::uint64_t) { return false; }
bool IoUring::registerBuffers(std::span<const std::span<std::byte>>) { return false; }
bool IoUring::unregisterBuffers() { return false; }
bool IoUring::submitReadFixed(int, std::span<std::byte>, std::uint64_t, unsigned,
	std::uint64_t) { return false; }
bool IoUring::submitWriteFixed(int, std::span<const std::byte>, std::uint64_t, unsigned,
	std::uint64_t) { return false; }
bool IoUring::submitTimeout(Elv::Io::EventDuration, std::uint64_t) { return false; }
int IoUring::submit() { return -ENOSYS; }
int IoUring::wait(std::span<Elv::Io::AsyncCompletion>,
	std::optional<Elv::Io::EventDuration>) { return -ENOSYS; }
bool IoUring::tryPop(Elv::Io::AsyncCompletion&) { return false; }
bool IoUring::runtimeAvailable() { return false; }

#endif

} // namespace Platform
} // namespace Euph

