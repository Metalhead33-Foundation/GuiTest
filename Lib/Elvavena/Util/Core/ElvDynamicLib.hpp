#ifndef DYNAMICLIB_HPP
#define DYNAMICLIB_HPP
/**
 * @file ElvDynamicLib.hpp
 * @brief Declares the ElvDynamicLib API in the Elvavena/Util module.
 *
 * This header is part of the public declaration surface for Elvavena/Util.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#ifdef _WIN32
#include <windows.h>
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
#include <dlfcn.h>
#else
#error "Unsupported operating system type!"
#endif
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <string>
#include <type_traits>
/** @brief Documents the funcptr) declaration. */
typedef void(*funcptr)();
namespace Elv {
namespace Util {

/** @defgroup Utilities General Utilities
 *  @brief Cross-platform utility helpers in Elvavena.
 */

/**
 * @class DynamicLibrary
 * @brief A cross-platform class for loading and managing dynamic libraries.
 * @ingroup Utilities
 *
 * This class provides a simple interface for loading dynamic libraries on both Windows and Unix-like systems.
 * It utilizes smart pointer management to ensure the library is properly unloaded when no longer needed.
 */
class MH_UTIL_API DynamicLibrary
{
public:
	/**
	 * @brief Windows-specific function to free a loaded library.
	 * @param lib Handle to the library to be freed (cast to void*).
	 * @note This function is only defined on Windows platforms (_WIN32).
	 */
#ifdef _WIN32
	static inline void freeLibWin(void* lib) {
		FreeLibrary(static_cast<HMODULE>(lib));
	}

	/**
	 * @typedef LibType
	 * @brief Unique pointer type for managing the loaded library, utilizing freeLibWin as the custom deleter.
	 */
	typedef std::unique_ptr<void,decltype(&freeLibWin)> LibType;
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
	/**
	 * @typedef LibType
	 * @brief Unique pointer type for managing the loaded library, utilizing dlclose as the custom deleter.
	 */
	typedef std::unique_ptr<void,decltype(&dlclose)> LibType;
#endif

private:
	/**
	 * @var module
	 * @brief The loaded library, managed by the LibType unique pointer.
	 */
	LibType module;

	/**
	 * @brief Copy constructor (deleted).
	 * @param cpy DynamicLibrary instance to copy from.
	 * @note Copying is not allowed to prevent unintended library unloading.
	 */
	DynamicLibrary(const DynamicLibrary& cpy) = delete;

	/**
	 * @brief Copy assignment operator (deleted).
	 * @param cpy DynamicLibrary instance to assign from.
	 * @note Copy assignment is not allowed to prevent unintended library unloading.
	 */
	DynamicLibrary& operator=(const DynamicLibrary& cpy) = delete;

public:
	/**
	 * @brief Constructs a DynamicLibrary instance from a library path (C-style string).
	 * @param path Path to the dynamic library. A bare file name (no directory separator) is
	 *        looked up in the executable's directory first, see @ref resolveModulePath.
	 * @param localScope When true on POSIX, opens with `RTLD_LOCAL` instead of `RTLD_GLOBAL`
	 *        so probing a candidate library does not pollute global symbol resolution.
	 */
	DynamicLibrary(const char* path, bool localScope = false);

	/**
	 * @brief Constructs a DynamicLibrary instance from a library path (std::string).
	 * @param path Path to the dynamic library. A bare file name (no directory separator) is
	 *        looked up in the executable's directory first, see @ref resolveModulePath.
	 * @param localScope When true on POSIX, opens with `RTLD_LOCAL` instead of `RTLD_GLOBAL`
	 *        so probing a candidate library does not pollute global symbol resolution.
	 */
	DynamicLibrary(const std::string& path, bool localScope = false);

	/**
	 * @brief Move constructor.
	 * @param mov DynamicLibrary instance to move from.
	 */
	DynamicLibrary(DynamicLibrary&& mov);

	/**
	 * @brief Move assignment operator.
	 * @param mov DynamicLibrary instance to assign from.
	 * @return Reference to the assigned DynamicLibrary instance.
	 */
	DynamicLibrary& operator=(DynamicLibrary&& mov);

	/**
	 * @brief Destructor, ensuring the library is properly unloaded.
	 */
	~DynamicLibrary();

	/** @brief Returns true when the underlying dynamic library handle opened successfully. */
	[[nodiscard]] bool isLoaded() const noexcept { return module != nullptr; }

	/**
	 * @brief Links to a symbol within the loaded library (C-style string).
	 * @param sname Name of the symbol to link.
	 * @return Pointer to the linked symbol, or nullptr if linking fails.
	 */
	void* link(const char* sname);

	/**
	 * @brief Links to a symbol within the loaded library (std::string).
	 * @param sname Name of the symbol to link.
	 * @return Pointer to the linked symbol, or nullptr if linking fails.
	 */
	void* link(const std::string& sname);


	/**
	 * @brief Retrieves a function pointer to a symbol within the loaded library.
	 * @param name Name of the symbol to link.
	 * @return Function pointer to the linked symbol, or nullptr if linking fails.
	 * @note Casting is performed under the assumption that sizeof(void*) == sizeof(funcptr), as per POSIX dlsym documentation.
	 * @warning This function assumes the symbol is a function; use with caution for non-function symbols.
	 */
	funcptr sym_func(const char * name)
	{
		static_assert(sizeof(void*) == sizeof(funcptr));
		return (funcptr)this->link(name);
	}
	/**
	 * @brief Template function for retrieving a symbol (function or pointer) within the loaded library.
	 * @tparam T Type of the symbol to link (function, function pointer, or pointer).
	 * @param name Name of the symbol to link.
	 * @return Linked symbol of type T, or nullptr if linking fails.
	 * @note Performs necessary casting based on the template type parameter T.
	 * @warning Be cautious when using this function, as incorrect type specifications can lead to undefined behavior.
	 */
	template<typename T> auto sym(const char * name)
	{
		static_assert(std::is_function_v<T> || std::is_pointer_v<T>);
		if constexpr (std::is_function_v<T>) return reinterpret_cast<T*>(sym_func(name));
		else if constexpr (std::is_function_v<std::remove_pointer_t<T>>) return reinterpret_cast<T>(sym_func(name));
		else return reinterpret_cast<T>(link(name));
	}
	/**
	 * @brief Template function for retrieving a symbol (function or pointer) within the loaded library, with auto-deduced type.
	 * @tparam T Type of the symbol to link (automatically deduced from the provided template parameter).
	 * @param name Name of the symbol to link.
	 * @return Linked symbol of the deduced type, or nullptr if linking fails.
	 * @note Simply calls sym<T> with the auto-deduced type.
	 */
	template<auto T> auto sym(const char * name)
	{
		return sym<decltype(T)>(name);
	}
};

/**
 * @brief Pins an already-loaded module so it can never be unmapped.
 *
 * A module is pinned by asking the loader to keep its pages for the life of the process, without
 * loading anything that is not loaded already. The need is concrete and was a crash: a graphics
 * driver registers per-display teardown hooks through the windowing library (`XESetCloseDisplay`
 * is the X11 one), so a `dlclose` of the driver followed by `XCloseDisplay` calls a function
 * pointer into unmapped memory. Pinning the driver makes every teardown order safe, including the
 * ones this tree does not control - a host is free to `dlclose` a backend before it destroys its
 * window.
 *
 * @param name Module name as the loader knows it (`libGL.so.1`, `libEGL.so.1`, ...).
 * @return True when a loaded module of that name was found and pinned.
 * @note Nothing is loaded: a name that is not already resident returns @c false. On Windows the
 *       equivalent is `GetModuleHandleEx` with `GET_MODULE_HANDLE_EX_FLAG_PIN`; on a platform with
 *       neither, this returns @c false and the caller carries on unpinned.
 */
MH_UTIL_API bool retainLoadedModule(const char* name) noexcept;

/**
 * @brief The directory that holds the running executable, without a trailing separator.
 *
 * Linux reads `/proc/self/exe`; macOS calls `_NSGetExecutablePath`; FreeBSD queries
 * `KERN_PROC_PATHNAME`; Windows asks `GetModuleFileNameA`. A platform without any of those
 * answers returns an empty string, and @ref resolveModulePath then leaves every name alone.
 * The value is computed once per process.
 */
MH_UTIL_API const std::string& executableDirectory();

/**
 * @brief Prefers a module that sits next to the executable over the loader's search path.
 *
 * This is the shipped-game layout of Unreal (1998) and Unreal Tournament (1999): the engine's
 * shared objects - Kaldi backends, WasmJIT code generators, plugins - live in the game's own
 * directory. Windows' `LoadLibrary` already searches the application directory first; this
 * gives `dlopen` the same rule, so a backend named by its bare soname (`libKaldiVK.so`) is the
 * game's copy, never a stray one from `LD_LIBRARY_PATH` or a system prefix.
 *
 * @param name Module name or path as the caller wrote it.
 * @param directory Directory to try first; normally @ref executableDirectory.
 * @return `directory/name` when @p name has no directory separator and that file exists;
 *         @p name unchanged otherwise (an explicit path, or a module that is not shipped
 *         beside the executable and is left to the loader's own search).
 */
MH_UTIL_API std::string resolveModulePath(const std::string& name, const std::string& directory);

}
}
#endif // DYNAMICLIB_HPP
