#ifndef ELVASYNCCOMPLETION_HPP
#define ELVASYNCCOMPLETION_HPP
/**
 * @file ElvAsyncCompletion.hpp
 * @brief Backend-neutral completion record for io_uring and IOCP wrappers.
 *
 * Completion-based engines return the caller's user data, a result code and
 * platform flags. The common fields here cover both io_uring's `cqe->res/flags`
 * and IOCP's transferred-byte/overlapped results without exposing either
 * platform header.
 *
 * Four fields exist because io_uring's completion protocol makes them part of the answer rather
 * than a detail: a receive that used `IOSQE_BUFFER_SELECT` reports *which* buffer it filled via
 * `bufferId`; a multishot operation reports that more completions are coming via `more`; a
 * zero-copy send posts a second, `notification` completion that is not a result at all; and a
 * multishot receive tells the caller both that data is still queued (`socketNotEmpty`) and that
 * the buffer it just reported has not been released yet (`bufferMore`). IOCP leaves all four at
 * their defaults, which is why they are extra fields rather than a second record.
 */
#include <cstdint>

namespace Elv {
namespace Io {

/**
 * @struct AsyncCompletion
 * @brief One completed asynchronous operation.
 */
struct AsyncCompletion {
	std::uint64_t userData = 0;       ///< Caller token from the submission.
	int result = 0;                   ///< Bytes/0 on success, negative error otherwise.
	std::uint32_t flags = 0;          ///< Backend-specific completion flags.
	std::uint32_t bytesTransferred = 0; ///< IOCP byte count, or io_uring's positive result.
	std::uint16_t bufferId = 0;  ///< io_uring provided-buffer id that was filled, else 0.
	bool more = false;             ///< True when the operation will post further completions.
	bool notification = false;      ///< True for a zero-copy notification result, not a transfer.
	bool socketNotEmpty = false;    ///< True when a multishot receive left data queued behind it.
	bool bufferMore = false;        ///< True when the reported buffer is still owned by the kernel.
};

} // namespace Io
} // namespace Elv

#endif // ELVASYNCCOMPLETION_HPP
