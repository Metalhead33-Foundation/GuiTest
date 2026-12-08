/**
 * @file SphWindowFactory.cpp
 * @brief Selects the native window backend, or reports that this build has none.
 */
#include "SphWindowFactory.hpp"
#include <Sepha/Platform/SphNullWindow.hpp>

namespace Sph {
namespace {

/**
 * @brief Backend this build selected, or empty when it selected none.
 *
 * Each native implementation sets it in the branch that owns it; the branches are `#if defined`
 * on the macro its `.pro` block defines, so a host without the headers compiles them out instead
 * of failing to link.
 */
constexpr std::string_view selectedBackend {};

}

std::string_view nativeBackendName() noexcept
{
	return selectedBackend;
}

bool nativeBackendAvailable() noexcept
{
	return !selectedBackend.empty();
}

std::unique_ptr<Window> createNativeWindow(const WindowDescriptor& descriptor)
{
	// One branch per platform implementation, added together with its `Platform/Sph*Window.cpp`
	// and its `.pro` block. Nothing has landed yet - `Platform/SphNullWindow.cpp` is the only
	// implementation in the tree - so there is nothing to select and the honest answer is "no".
	(void)descriptor;
	return nullptr;
}

std::unique_ptr<Window> createNullWindow(const WindowDescriptor& descriptor)
{
	return std::make_unique<NullWindow>(descriptor);
}

std::unique_ptr<Window> createWindow(const WindowDescriptor& descriptor)
{
	if (std::unique_ptr<Window> native = createNativeWindow(descriptor)) {
		return native;
	}
	return createNullWindow(descriptor);
}

}
