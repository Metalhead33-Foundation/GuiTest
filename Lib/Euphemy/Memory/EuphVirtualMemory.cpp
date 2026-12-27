#include "EuphVirtualMemory.hpp"

/**
 * @file EuphVirtualMemory.cpp
 * @brief The platform half of `EuphVirtualMemory.hpp`: the only place in the
 *        tree that names `mmap`, `mprotect`, `madvise` or `VirtualAlloc`.
 */

#if defined(_WIN32) || defined(_WIN64)
#define EUPH_VMEM_WINDOWS 1
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

namespace Euph {
namespace Memory {

std::size_t anonymousPageSize() noexcept
{
#if defined(EUPH_VMEM_WINDOWS)
	SYSTEM_INFO info{};
	::GetSystemInfo(&info);
	return static_cast<std::size_t>(info.dwPageSize);
#else
	const long raw = ::sysconf(_SC_PAGESIZE);
	return raw > 0 ? static_cast<std::size_t>(raw) : 0;
#endif
}

void* reserveAnonymous(std::size_t bytes) noexcept
{
	if (bytes == 0)
		return nullptr;
#if defined(EUPH_VMEM_WINDOWS)
	return ::VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
#else
	void* base = ::mmap(nullptr, bytes, PROT_NONE,
			MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return base == MAP_FAILED ? nullptr : base;
#endif
}

bool commitAnonymous(void* base, std::size_t bytes) noexcept
{
	if (base == nullptr || bytes == 0)
		return false;
#if defined(EUPH_VMEM_WINDOWS)
	return ::VirtualAlloc(base, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
	// The pages were reserved PROT_NONE, so the commit is a permission change;
	// the kernel hands back zero-filled pages, exactly as for a fresh mapping.
	return ::mprotect(base, bytes, PROT_READ | PROT_WRITE) == 0;
#endif
}

bool guardAnonymous(void* base, std::size_t bytes) noexcept
{
	if (base == nullptr || bytes == 0)
		return false;
#if defined(EUPH_VMEM_WINDOWS)
	DWORD previous = 0;
	return ::VirtualProtect(base, bytes, PAGE_NOACCESS, &previous) != 0;
#else
	return ::mprotect(base, bytes, PROT_NONE) == 0;
#endif
}

bool discardAnonymous(void* base, std::size_t bytes) noexcept
{
	if (base == nullptr || bytes == 0)
		return false;
#if defined(EUPH_VMEM_WINDOWS)
	// Windows has no "drop the contents, keep the address" short of a
	// decommit that would also revoke the commit the caller paid for. The
	// caller zero-fills instead, which is what the specification allows.
	(void)base;
	(void)bytes;
	return false;
#else
	return ::madvise(base, bytes, MADV_DONTNEED) == 0;
#endif
}

void releaseAnonymous(void* base, std::size_t bytes) noexcept
{
	if (base == nullptr)
		return;
#if defined(EUPH_VMEM_WINDOWS)
	(void)bytes; // MEM_RELEASE takes the base alone and the original size.
	::VirtualFree(base, 0, MEM_RELEASE);
#else
	if (bytes != 0)
		::munmap(base, bytes);
#endif
}

void* mapAnonymous(std::size_t bytes, AnonymousMappingKind kind) noexcept
{
	if (bytes == 0)
		return nullptr;
#if defined(EUPH_VMEM_WINDOWS)
	(void)kind; // No stack hint exists on Windows.
	return ::VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE,
			PAGE_READWRITE);
#else
	int flags = MAP_PRIVATE | MAP_ANONYMOUS;
	if (kind == AnonymousMappingKind::Stack) {
#ifdef MAP_STACK
		flags |= MAP_STACK;
#endif
	}
	void* base = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, flags, -1, 0);
	return base == MAP_FAILED ? nullptr : base;
#endif
}

} // namespace Memory
} // namespace Euph
