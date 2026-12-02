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
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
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
	// lower half carries the multishot marker. Both are part of the answer, not diagnostics.
	completion.bufferId = (cqe->flags & IORING_CQE_F_BUFFER) != 0
		? static_cast<std::uint16_t>(cqe->flags >> IORING_CQE_BUFFER_SHIFT) : 0;
	completion.more = (cqe->flags & IORING_CQE_F_MORE) != 0;
}

} // namespace

/** @brief Page alignment the kernel requires for the provided-buffer ring metadata. */
constexpr std::size_t providedRingAlignment = 4096;

struct IoUring::Impl {
	io_uring ring {};
	bool initialized = false;
	int error = 0;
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
		io_uring_buf_ring* ring = nullptr;
		void* metadata = nullptr;		   ///< Aligned allocation backing `ring`.
		std::unique_ptr<std::byte[]> data; ///< `entries * bufferSize` bytes of buffers.
	};
	std::optional<ProvidedRing> providedRing;
};

IoUring::IoUring(unsigned entries, unsigned flags) : impl(std::make_unique<Impl>()) {
	const int result = io_uring_queue_init(entries, &impl->ring, flags);
	if (result < 0) {
		impl->error = result;
		return;
	}
	impl->initialized = true;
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
	if (impl->initialized) io_uring_queue_exit(&impl->ring);
}

bool IoUring::isValid() const { return impl != nullptr && impl->initialized; }

int IoUring::lastError() const { return impl != nullptr ? impl->error : -ENOSYS; }

unsigned IoUring::queueDepth() const {
	return impl != nullptr && impl->initialized ? impl->ring.sq.ring_entries : 0;
}

bool IoUring::submitNop(std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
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
	io_uring_prep_accept(sqe, fd, static_cast<sockaddr*>(address),
		reinterpret_cast<socklen_t*>(addressLength), 0);
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitConnect(int fd, const void* address, unsigned addressLength,
	std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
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

bool IoUring::submitReadFixed(int fd, std::span<std::byte> buffer, std::uint64_t offset,
	unsigned bufferIndex, std::uint64_t userData) {
	if (!isValid() || buffer.size() > std::numeric_limits<unsigned>::max()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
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
	io_uring_prep_write_fixed(sqe, fd, buffer.data(), static_cast<unsigned>(buffer.size()),
		offset, static_cast<int>(bufferIndex));
	sqe->user_data = userData;
	return true;
}

bool IoUring::registerProvidedBufferRing(unsigned entries, unsigned bufferSize,
	std::uint16_t bgid) {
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
	const int result = io_uring_register_buf_ring(&impl->ring, &registration, 0);
	if (result < 0) {
		::operator delete(metadata, std::align_val_t(providedRingAlignment));
		impl->error = result;
		return false;
	}

	Impl::ProvidedRing provided;
	provided.bgid = bgid;
	provided.entries = entries;
	provided.bufferSize = bufferSize;
	provided.ring = ring;
	provided.metadata = metadata;
	provided.data = std::move(data);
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

bool IoUring::returnProvidedBuffer(std::uint16_t bufferId) {
	if (impl == nullptr || !impl->providedRing.has_value()) return false;
	Impl::ProvidedRing& provided = *impl->providedRing;
	if (bufferId >= provided.entries) return false;
	// Re-publishing is a ring operation, not a submission: the kernel reads the ring directly,
	// so `advance` is what makes the buffer visible to it again.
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
	// `recv` with a null buffer plus IOSQE_BUFFER_SELECT: the kernel substitutes the chosen buffer
	// from the provided ring for `length` bytes.
	io_uring_prep_recv(sqe, fd, nullptr, length, static_cast<int>(flags));
	sqe->flags |= IOSQE_BUFFER_SELECT;
	sqe->buf_group = bgid;
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitSendmsg(int fd, const void* messageHeader, unsigned flags,
	std::uint64_t userData) {
	if (!isValid() || messageHeader == nullptr) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
	io_uring_prep_sendmsg(sqe, fd, static_cast<const msghdr*>(messageHeader),
		static_cast<int>(flags));
	sqe->user_data = userData;
	return true;
}

bool IoUring::submitPollAdd(int fd, Elv::Io::EventMask interest, std::uint64_t userData) {
	if (!isValid()) return false;
	io_uring_sqe* sqe = io_uring_get_sqe(&impl->ring);
	if (sqe == nullptr) {
		impl->error = -EBUSY;
		return false;
	}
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
	impl->timeouts.push_back(toTimespec(timeout));
	io_uring_prep_timeout(sqe, &impl->timeouts.back(), 1, 0);
	sqe->user_data = userData;
	return true;
}

int IoUring::submit() {
	if (!isValid()) return -ENOSYS;
	const int submitted = io_uring_submit(&impl->ring);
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
	io_uring_cqe_seen(&impl->ring, cqe);
	return true;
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
IoUring::~IoUring() = default;
bool IoUring::isValid() const { return false; }
int IoUring::lastError() const { return impl != nullptr ? impl->error : -ENOSYS; }
unsigned IoUring::queueDepth() const { return 0; }
bool IoUring::submitNop(std::uint64_t) { return false; }
bool IoUring::submitRead(int, std::span<std::byte>, std::uint64_t, std::uint64_t) { return false; }
bool IoUring::submitWrite(int, std::span<const std::byte>, std::uint64_t, std::uint64_t) { return false; }
bool IoUring::registerProvidedBufferRing(unsigned, unsigned, std::uint16_t) { return false; }
bool IoUring::unregisterProvidedBufferRing() { return false; }
unsigned IoUring::providedBufferCount() const { return 0; }
unsigned IoUring::providedBufferSize() const { return 0; }
std::span<std::byte> IoUring::providedBuffer(std::uint16_t) const { return {}; }
bool IoUring::returnProvidedBuffer(std::uint16_t) { return false; }
bool IoUring::submitRecvmsg(int, void*, unsigned, std::uint16_t, std::uint64_t) { return false; }
bool IoUring::submitRecvBufferSelect(int, unsigned, unsigned, std::uint16_t, std::uint64_t) {
	return false;
}
bool IoUring::submitSendmsg(int, const void*, unsigned, std::uint64_t) { return false; }
bool IoUring::submitPollAdd(int, Elv::Io::EventMask, std::uint64_t) { return false; }
bool IoUring::submitAccept(int, void*, unsigned*, std::uint64_t) { return false; }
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

