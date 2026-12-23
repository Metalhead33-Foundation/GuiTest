#ifndef SEPHALIB_HPP
#define SEPHALIB_HPP
/**
 * @file SephaLib.hpp
 * @brief Declares the SephaLib API in the Sepha module.
 *
 * This header is part of the public declaration surface for Sepha.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>

#if defined(MH_SEPHA_EXPORT)
#define MH_SEPHA_API MH33_API_EXPORT
#else
/** @brief Documents the MH_SEPHA_API constant or macro. */
#define MH_SEPHA_API MH33_API_IMPORT
#endif

#endif // SEPHALIB_HPP
