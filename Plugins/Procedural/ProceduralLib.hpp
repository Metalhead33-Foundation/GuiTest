#ifndef PROCEDURALLIB_HPP
#define PROCEDURALLIB_HPP
/**
 * @file ProceduralLib.hpp
 * @brief Declares the ProceduralLib API in the Procedural plugin.
 *
 * This header is part of the public declaration surface for the procedural-material plugin. It
 * exposes the export macro (`MH_PROCEDURAL_API`) the plugin's headers use; the library itself is
 * `libLotteProcedural` and lives under `Plugins/Procedural/` (see `Plugins/Procedural/README.md`).
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_PROCEDURAL_EXPORT)
#define MH_PROCEDURAL_API MH33_API_EXPORT
#else
/** @brief Documents the MH_PROCEDURAL_API constant or macro. */
#define MH_PROCEDURAL_API MH33_API_IMPORT
#endif

#endif // PROCEDURALLIB_HPP
