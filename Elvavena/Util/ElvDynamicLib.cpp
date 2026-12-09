/**
 * @file ElvDynamicLib.cpp
 * @brief Implementation of cross-platform dynamic library loading helpers.
 */

#include "ElvDynamicLib.hpp"

namespace Elv {
namespace Util {

/**
 * @brief Loads a dynamic library from a C-string path.
 * @param path Filesystem path to the dynamic library module.
 */
DynamicLibrary::DynamicLibrary(const char* path)
#ifdef _WIN32
	: module(LoadLibraryA(path), freeLibWin)
#elif defined(__unix)
	: module(dlopen(path, RTLD_LAZY | RTLD_GLOBAL), dlclose)
#endif
{
}

/**
 * @brief Loads a dynamic library from a string path.
 * @param path Filesystem path to the dynamic library module.
 */
DynamicLibrary::DynamicLibrary(const std::string& path)
#ifdef _WIN32
	: module(LoadLibraryA(path.c_str()), freeLibWin)
#elif defined(__unix)
	: module(dlopen(path.c_str(), RTLD_LAZY | RTLD_GLOBAL), dlclose)
#endif
{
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
	return GetProcAddress(reinterpret_cast<HMODULE>(module.get()), sname);
#elif defined(__unix)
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
