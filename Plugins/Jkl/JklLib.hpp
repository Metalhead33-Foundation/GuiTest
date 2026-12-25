#ifndef JKLLIB_HPP
#define JKLLIB_HPP
/**
 * @file JklLib.hpp
 * @brief Declares the JklLib export macro in the Jkl sector/portal plugin.
 *
 * This header is part of the public declaration surface for the Jkl plugin (`Plugins/Jkl`). It
 * exposes the export macro (`MH_JKL_API`) the plugin's headers use; the shared library itself is
 * `libLotteJkl` (see `Plugins/Jkl/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_JKL_EXPORT)
#define MH_JKL_API MH33_API_EXPORT
#else
/** @brief Exports or imports public symbols of `libLotteJkl`. */
#define MH_JKL_API MH33_API_IMPORT
#endif

#endif // JKLLIB_HPP
