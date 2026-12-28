/**
 * @file ElvDynamicLib.cpp
 * @brief Implementation of cross-platform dynamic library loading helpers.
 */

#include "ElvDynamicLib.hpp"
#if defined(__unix__) || defined(__unix) || defined(__APPLE__)
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif
#include <array>
#include <vector>

namespace Elv {
namespace Util {

namespace {

/// @brief The name the loader is handed: Windows already searches the application directory.
std::string loaderName(const std::string& path)
{
#ifdef _WIN32
	return path;
#else
	return resolveModulePath(path, executableDirectory());
#endif
}

} // namespace

/**
 * @brief Loads a dynamic library from a C-string path.
 * @param path Filesystem path to the dynamic library module.
 * @param localScope When true on POSIX, opens with `RTLD_LOCAL` instead of `RTLD_GLOBAL`.
 */
DynamicLibrary::DynamicLibrary(const char* path, bool localScope)
	: DynamicLibrary(std::string(path != nullptr ? path : ""), localScope)
{
}

/**
 * @brief Loads a dynamic library from a string path.
 * @param path Filesystem path to the dynamic library module.
 * @param localScope When true on POSIX, opens with `RTLD_LOCAL` instead of `RTLD_GLOBAL`.
 */
DynamicLibrary::DynamicLibrary(const std::string& path, bool localScope)
#ifdef _WIN32
	: module(LoadLibraryA(loaderName(path).c_str()), freeLibWin)
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
	: module(dlopen(loaderName(path).c_str(),
					RTLD_LAZY | (localScope ? RTLD_LOCAL : RTLD_GLOBAL)), dlclose)
#endif
{
	(void)localScope;
}

const std::string& executableDirectory()
{
	static const std::string directory = [] {
		std::string path;
#ifdef _WIN32
		std::array<char, 4096> buffer {};
		const DWORD length = GetModuleFileNameA(nullptr, buffer.data(), DWORD(buffer.size()));
		if (length > 0 && length < buffer.size())
			path.assign(buffer.data(), length);
#elif defined(__linux__)
		std::array<char, 4096> buffer {};
		const ssize_t length = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
		if (length > 0)
			path.assign(buffer.data(), std::size_t(length));
#elif defined(__APPLE__)
		std::uint32_t size = 0;
		(void)_NSGetExecutablePath(nullptr, &size);
		if (size > 0) {
			std::vector<char> buffer(size + 1, '\0');
			if (_NSGetExecutablePath(buffer.data(), &size) == 0)
				path.assign(buffer.data());
		}
#elif defined(__FreeBSD__)
		int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 };
		std::size_t size = 0;
		if (::sysctl(mib, 4, nullptr, &size, nullptr, 0) == 0 && size > 1) {
			std::vector<char> buffer(size, '\0');
			if (::sysctl(mib, 4, buffer.data(), &size, nullptr, 0) == 0)
				path.assign(buffer.data());
		}
#endif
		const std::size_t slash = path.find_last_of("/\\");
		return slash == std::string::npos ? std::string() : path.substr(0, slash);
	}();
	return directory;
}

std::string resolveModulePath(const std::string& name, const std::string& directory)
{
	if (name.empty() || directory.empty() || name.find_first_of("/\\") != std::string::npos)
		return name;
	const std::string candidate = directory + "/" + name;
#ifdef _WIN32
	const bool exists = GetFileAttributesA(candidate.c_str()) != INVALID_FILE_ATTRIBUTES;
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
	const bool exists = ::access(candidate.c_str(), F_OK) == 0;
#else
	const bool exists = false;
#endif
	return exists ? candidate : name;
}

/**
 * @brief Move-constructs a dynamic library wrapper.
 * @param mov Source instance.
 */
DynamicLibrary::DynamicLibrary(DynamicLibrary&& mov)
	: module(std::move(mov.module))
{
}

/**
 * @brief Move-assigns a dynamic library wrapper.
 * @param mov Source instance.
 * @return Reference to `*this`.
 */
DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& mov)
{
	this->module = std::move(mov.module);
	return *this;
}

/** @brief Destructor. */
DynamicLibrary::~DynamicLibrary()
{
}

/**
 * @brief Resolves a symbol by name.
 * @param sname Symbol name.
 * @return Raw symbol address or `nullptr` on failure.
 */
void* DynamicLibrary::link(const char* sname)
{
#ifdef _WIN32
	return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(module.get()), sname));
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
	return dlsym(module.get(), sname);
#endif
}

/**
 * @brief Resolves a symbol by name.
 * @param sname Symbol name.
 * @return Raw symbol address or `nullptr` on failure.
 */
void* DynamicLibrary::link(const std::string& sname)
{
	return link(sname.c_str());
}

bool retainLoadedModule(const char* name) noexcept
{
	if (name == nullptr || *name == '\0') {
		return false;
	}
#ifdef _WIN32
	// THE Windows equivalent of "never unmap this": PIN makes the module permanent for the
	// process, and GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT keeps the call from taking a
	// reference it would have to release.
	HMODULE module = nullptr;
	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN
				       | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			       name, &module) == 0) {
		return false;
	}
	return module != nullptr;
#elif defined(RTLD_NODELETE) && defined(RTLD_NOLOAD)
	// NOLOAD means "resolve only what is already there"; NODELETE then promotes that module to one
	// the loader will never unmap, whichever way somebody else later dlcloses it. The handle is
	// deliberately never closed: keeping it open is the point, and the process is the owner.
	void* module = dlopen(name, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
	return module != nullptr;
#else
	// A loader with neither flag cannot promise this; the caller learns so and carries on.
	(void)name;
	return false;
#endif
}

} // namespace Util
} // namespace Elv
