#ifndef BSPLIB_HPP
#define BSPLIB_HPP
/**
 * @file BspLib.hpp
 * @brief Declares the BspLib API in the Bsp plugin.
 *
 * This header is part of the public declaration surface for the BSP plugin. It exposes the
 * export macro (`MH_BSP_API`) the plugin's headers use; the library itself is `libLotteBsp` and
 * lives under `Plugins/Bsp/` (see `Plugins/Bsp/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_BSP_EXPORT)
#define MH_BSP_API MH33_API_EXPORT
#else
/** @brief Documents the MH_BSP_API constant or macro. */
#define MH_BSP_API MH33_API_IMPORT
#endif

#endif // BSPLIB_HPP
