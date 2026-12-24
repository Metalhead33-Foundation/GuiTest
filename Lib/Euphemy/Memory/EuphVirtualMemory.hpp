#ifndef EUPHVIRTUALMEMORY_HPP
#define EUPHVIRTUALMEMORY_HPP
/**
 * @file EuphVirtualMemory.hpp
 * @brief Anonymous virtual memory: reserve, commit, guard, discard and release.
 *
 * This header is the tree's one owner of the raw operating-system mapping
 * primitive. It holds no policy: a caller decides what to reserve, when to
 * commit, where a guard page belongs and when the address space goes back. Two
 * engines already want exactly that — a garbage-collected heap that maps whole
 * regions, a linear memory that reserves its declared maximum and commits pages
 * as it grows, and a native stack that maps once and guards its first page —
 * and each of them had grown its own copy of the same platform code.
 *
 * @section euph_virtual_memory_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | a file-backed mapping | `Euph::Io::MemoryMapped` (`Io/EuphMemoryMapped.hpp`) | a second file mapper |
 * | a process-wide PMR arena | `MemoryManager` (`EuphMemory.hpp`) | a second allocator |
 * | anonymous address space with caller-chosen commit and guard | this header | a per-caller `mmap`/`VirtualAlloc` wrapper |
 *
 * Those three answer different questions: `MemoryMapped` maps a *file*
 * (`MAP_SHARED` over a descriptor), `MemoryManager` hands out *objects* from
 * arenas, and this header hands out *address space*. Allowing a fourth local
 * wrapper in a consumer is what `docs/REUSE.md` §3 case 3 permits only when the
 * general type cannot express the use; here it can, so the consumer calls this.
 *
 * @section euph_virtual_memory_platform Platform vocabulary
 *
 * Everything is `std::size_t` bytes and `void*` addresses, and every failure is
 * a `nullptr` or a `false` — never an `errno`, never an exception. The Windows
 * path uses `VirtualAlloc`/`VirtualFree`/`VirtualProtect`; the POSIX path uses
 * `mmap`/`mprotect`/`madvise`/`munmap`. `AnonymousMappingKind::Stack` adds the
 * kernel's `MAP_STACK` hint where the host defines it.
 */
#include <Euphemy/Config/EuphLib.hpp>

#include <cstddef>
#include <cstdint>

namespace Euph {
namespace Memory {

/**
 * @brief What an anonymous mapping is for.
 */
enum class AnonymousMappingKind : uint8_t {
	Data = 0, ///< Region, heap or linear-memory storage: a plain anonymous mapping.
	Stack = 1 ///< A native stack: adds the `MAP_STACK` hint where the host defines it.
};

/**
 * @brief Returns the host's page granularity for anonymous mappings.
 * @return The page size in bytes, or 0 when the host cannot report it.
 */
[[nodiscard]] MH_EUPH_API std::size_t anonymousPageSize() noexcept;

/**
 * @brief Reserves address space with no access at all.
 *
 * A reservation holds no resident memory and cannot be read or written until
 * @ref commitAnonymous covers part of it. The base pointer never moves.
 *
 * @param bytes Size of the reservation; the host rounds it up.
 * @return Base of the reservation, or nullptr when the host refuses it.
 */
[[nodiscard]] MH_EUPH_API void* reserveAnonymous(std::size_t bytes) noexcept;

/**
 * @brief Commits an already-reserved range read/write.
 *
 * Committed pages arrive zero-filled, which is what a newly grown linear-memory
 * page and a freshly allocated heap block both require.
 *
 * @param base First byte to commit; it must lie inside a live reservation.
 * @param bytes Length of the range; the host rounds it up to a page.
 * @return true when the range is readable and writable afterwards.
 */
[[nodiscard]] MH_EUPH_API bool commitAnonymous(void* base, std::size_t bytes) noexcept;

/**
 * @brief Removes all access from a committed range, making it a guard page.
 * @param base First byte to guard.
 * @param bytes Length of the range; the host rounds it up to a page.
 * @return true when the range is inaccessible afterwards.
 */
[[nodiscard]] MH_EUPH_API bool guardAnonymous(void* base, std::size_t bytes) noexcept;

/**
 * @brief Asks the host to drop the contents of a committed range.
 *
 * The address range stays valid: this is "return the pages, keep the address",
 * which is what a memory-discard operation may do instead of writing zeroes. A
 * `false` answer means the caller owns the zero-fill. On Windows there is no
 * equivalent short of decommitting, so the answer is always `false` there.
 *
 * @param base First byte to discard.
 * @param bytes Length of the range.
 * @return true when the pages were released and will read back as zero.
 */
[[nodiscard]] MH_EUPH_API bool discardAnonymous(void* base, std::size_t bytes) noexcept;

/**
 * @brief Releases a reservation or a mapping obtained from this header.
 * @param base Base returned by @ref reserveAnonymous or @ref mapAnonymous.
 * @param bytes Size the mapping was created with (ignored where the host
 *        releases by base alone, but kept for symmetry and POSIX `munmap`).
 */
MH_EUPH_API void releaseAnonymous(void* base, std::size_t bytes) noexcept;

/**
 * @brief Reserves and commits `bytes` read/write in one step.
 * @param bytes Size of the mapping.
 * @param kind What the mapping is for; `Stack` asks for the kernel hint.
 * @return Base of the mapping, or nullptr when the host refuses it.
 */
[[nodiscard]] MH_EUPH_API void* mapAnonymous(
		std::size_t bytes,
		AnonymousMappingKind kind = AnonymousMappingKind::Data) noexcept;

} // namespace Memory
} // namespace Euph

#endif // EUPHVIRTUALMEMORY_HPP
