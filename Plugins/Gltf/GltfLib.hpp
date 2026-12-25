#ifndef GLTFLIB_HPP
#define GLTFLIB_HPP
/**
 * @file GltfLib.hpp
 * @brief Declares the GltfLib API in the Gltf plugin.
 *
 * This header is part of the public declaration surface for the glTF plugin. It exposes the
 * export macro (`MH_GLTF_API`) the plugin's headers use; the library itself is
 * `libLotteGltf` and lives under `Plugins/Gltf/` (see `Plugins/Gltf/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_GLTF_EXPORT)
#define MH_GLTF_API MH33_API_EXPORT
#else
/** @brief Documents the MH_GLTF_API constant or macro. */
#define MH_GLTF_API MH33_API_IMPORT
#endif

#endif // GLTFLIB_HPP
