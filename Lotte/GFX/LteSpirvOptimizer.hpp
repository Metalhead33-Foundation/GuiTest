#ifndef LTESPIRVOPTIMIZER_HPP
#define LTESPIRVOPTIMIZER_HPP
/**
 * @file LteSpirvOptimizer.hpp
 * @brief Runs `spirv-opt` on the module Lotte just compiled, before it is cached.
 *
 * Naga writes a correct module, not a small one: it keeps every local it was given,
 * folds nothing across blocks and leaves the code in the shape WGSL was written in.
 * `spirv-opt -O` (the performance pass pipeline of SPIRV-Tools) removes that, and
 * every backend wins from it - Vulkan consumes the result directly, the GL family
 * translates a shorter module to GLSL, and Direct3D translates it to HLSL.
 *
 * @section ltespirvoptimizer_where Where it runs
 *
 * Exactly once per stage, inside `Lotte::Gfx::compileShaderProgram()` and *before* the shader
 * cache is consulted for a store: a cached entry is therefore already optimized, and
 * a warm start never runs the optimizer either. The optimizer's identity is part of
 * `shaderToolchainTag()`, so upgrading SPIRV-Tools invalidates the entries it wrote.
 *
 * @section ltespirvoptimizer_failure Failure policy
 *
 * Optimization is an improvement, never a requirement. A module spirv-opt refuses
 * (a pass bug, a capability it does not model) is used exactly as Naga produced it
 * and the diagnostics are reported to the caller; the compile itself never fails
 * because of this step.
 *
 * @note The target environment is pinned to `SPV_ENV_VULKAN_1_0`, matching what the
 * bridge emits; running the GL environment's rules here would reject valid modules.
 */
#include <Lotte/LotteLib.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Result of one optimization run. */
struct SpirvOptimization {
	/** @brief Module to use: the optimized one, or the input when it did not run. */
	std::vector<std::uint32_t> words;
	/** @brief True when `spirv-opt` produced the words above. */
	bool optimized = false;
	/** @brief Why it did not run, or the messages `spirv-opt` emitted. */
	std::string diagnostics;
};

/**
 * @brief Reports whether this build links SPIRV-Tools.
 * @return True when @ref optimizeSpirv does real work.
 */
MH_LOTTE_API bool spirvOptimizerAvailable() noexcept;

/**
 * @brief Identity of the optimizer, for the shader cache key.
 * @return For example `"spirv-opt v2026.4.1 -O"`, or `"spirv-opt disabled"`.
 */
MH_LOTTE_API std::string spirvOptimizerTag();

/**
 * @brief Optimizes one Vulkan SPIR-V 1.0 module with the `-O` pass pipeline.
 * @param words Complete module, magic number included.
 * @return The module to use, whether it was optimized, and any diagnostics.
 */
MH_LOTTE_API SpirvOptimization optimizeSpirv(std::span<const std::uint32_t> words);

} // namespace Gfx
} // namespace Lotte

#endif // LTESPIRVOPTIMIZER_HPP
