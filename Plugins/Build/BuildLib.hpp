#ifndef BUILDLIB_HPP
#define BUILDLIB_HPP
/**
 * @file BuildLib.hpp
 * @brief Declares the BuildLib export macro in the Build 2.5D sector/portal plugin.
 *
 * This header is part of the public declaration surface for the Build plugin (`Plugins/Build`).
 * It exposes the export macro (`MH_BUILD_API`); the shared library itself is `libLotteBuild`
 * (see `Plugins/Build/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_BUILD_EXPORT)
#define MH_BUILD_API MH33_API_EXPORT
#else
/** @brief Exports or imports public symbols of `libLotteBuild`. */
#define MH_BUILD_API MH33_API_IMPORT
#endif

#endif // BUILDLIB_HPP
