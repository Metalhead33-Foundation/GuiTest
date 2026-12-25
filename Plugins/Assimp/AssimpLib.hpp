#ifndef ASSIMPLIB_HPP
#define ASSIMPLIB_HPP
/**
 * @file AssimpLib.hpp
 * @brief Declares the AssimpLib API in the Assimp plugin.
 *
 * This header is part of the public declaration surface for the Assimp plugin. It exposes the
 * export macro (`MH_ASSIMP_API`) the plugin's headers use; the library itself is
 * `libLotteAssimp` and lives under `Plugins/Assimp/` (see `Plugins/Assimp/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_ASSIMP_EXPORT)
#define MH_ASSIMP_API MH33_API_EXPORT
#else
/** @brief Documents the MH_ASSIMP_API constant or macro. */
#define MH_ASSIMP_API MH33_API_IMPORT
#endif

#endif // ASSIMPLIB_HPP
