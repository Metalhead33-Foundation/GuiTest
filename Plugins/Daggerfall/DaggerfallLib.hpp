#ifndef DAGGERFALLLIB_HPP
#define DAGGERFALLLIB_HPP
/**
 * @file DaggerfallLib.hpp
 * @brief Declares the DaggerfallLib export macro in the Daggerfall 2D cell-grid plugin.
 *
 * This header is part of the public declaration surface for the Daggerfall plugin
 * (`Plugins/Daggerfall`). It exposes the export macro (`MH_DAGGERFALL_API`); the shared library
 * itself is `libLotteDaggerfall` (see `Plugins/Daggerfall/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_DAGGERFALL_EXPORT)
#define MH_DAGGERFALL_API MH33_API_EXPORT
#else
/** @brief Exports or imports public symbols of `libLotteDaggerfall`. */
#define MH_DAGGERFALL_API MH33_API_IMPORT
#endif

#endif // DAGGERFALLLIB_HPP
