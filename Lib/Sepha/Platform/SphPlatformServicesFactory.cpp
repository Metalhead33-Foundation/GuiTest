/**
 * @file SphPlatformServicesFactory.cpp
 * @brief Picks the platform's `PlatformServices` implementation from the build defines.
 */
#include <Sepha/Platform/SphPlatformServices.hpp>
#if defined(MH_SEPHA_HAS_WIN32)
#include <Sepha/Platform/SphWin32PlatformServices.hpp>
#elif defined(MH_SEPHA_HAS_COCOA)
#include <Sepha/Platform/SphCocoaPlatformServices.hpp>
#elif defined(MH_SEPHA_HAS_ANDROID)
#include <Sepha/Platform/SphAndroidPlatformServices.hpp>
#elif defined(MH_SEPHA_HAS_X11) || defined(MH_SEPHA_HAS_XCB)
#include <Sepha/Platform/SphLinuxPlatformServices.hpp>
#endif

namespace Sph {

std::unique_ptr<PlatformServices> createPlatformServices()
{
#if defined(MH_SEPHA_HAS_WIN32)
	return std::make_unique<Win32PlatformServices>();
#elif defined(MH_SEPHA_HAS_COCOA)
	return std::make_unique<CocoaPlatformServices>();
#elif defined(MH_SEPHA_HAS_ANDROID)
	return std::make_unique<AndroidPlatformServices>();
#elif defined(MH_SEPHA_HAS_X11) || defined(MH_SEPHA_HAS_XCB)
	return std::make_unique<LinuxPlatformServices>();
#else
	return std::make_unique<NullPlatformServices>();
#endif
}

} // namespace Sph
