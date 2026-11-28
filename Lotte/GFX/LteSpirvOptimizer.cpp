/**
 * @file LteSpirvOptimizer.cpp
 * @brief Implements the `spirv-opt` step declared in LteSpirvOptimizer.hpp.
 *
 * Without `LTE_WITH_SPIRV_TOOLS` this file compiles to a pass-through that reports
 * itself as disabled, so a host without the library keeps building and keeps
 * working; it simply stores Naga's module unoptimized.
 */
#include "LteSpirvOptimizer.hpp"
#include <utility>

#ifdef LTE_WITH_SPIRV_TOOLS
#include <spirv-tools/libspirv.h>
#include <spirv-tools/libspirv.hpp>
#include <spirv-tools/optimizer.hpp>
#endif

namespace Lotte {
namespace Gfx {

bool spirvOptimizerAvailable() noexcept
{
#ifdef LTE_WITH_SPIRV_TOOLS
	return true;
#else
	return false;
#endif
}

std::string spirvOptimizerTag()
{
#ifndef LTE_WITH_SPIRV_TOOLS
	return "spirv-opt disabled";
#else
	// The library's own version string, not a build-time constant: it is what the
	// passes that ran were, and it is what a cache entry must be invalidated against.
	std::string tag("spirv-opt ");
	const char* version = spvSoftwareVersionString();
	tag.append(version != nullptr ? version : "unknown");
	tag.append(" -O");
	return tag;
#endif
}

SpirvOptimization optimizeSpirv(std::span<const std::uint32_t> words)
{
	SpirvOptimization result;
	result.words.assign(words.begin(), words.end());
	if (words.empty()) {
		result.diagnostics = "empty module";
		return result;
	}
#ifndef LTE_WITH_SPIRV_TOOLS
	result.diagnostics = "built without spirv-tools";
	return result;
#else
	// The bridge emits Vulkan 1.0; validating against any other environment here
	// would reject a module that is correct for the target.
	spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_0);
	optimizer.SetMessageConsumer([&result](spv_message_level_t level, const char*,
										   const spv_position_t& position, const char* message) {
		if (level > SPV_MSG_ERROR) {
			return; // Warnings and notes are not worth carrying into a report.
		}
		if (!result.diagnostics.empty()) {
			result.diagnostics.push_back('\n');
		}
		result.diagnostics.append(std::to_string(position.line));
		result.diagnostics.append(":");
		result.diagnostics.append(std::to_string(position.column));
		result.diagnostics.append(": ");
		result.diagnostics.append(message != nullptr ? message : "unknown error");
	});
	// `-O`: the performance pipeline. The size pipeline (`-Os`) trades instructions
	// for bytes, which is the wrong goal for a GPU that re-runs the shader.
	optimizer.RegisterPerformancePasses();
	std::vector<std::uint32_t> optimized;
	if (!optimizer.Run(words.data(), words.size(), &optimized) || optimized.empty()) {
		if (result.diagnostics.empty()) {
			result.diagnostics = "spirv-opt refused the module";
		}
		return result;
	}
	result.words = std::move(optimized);
	result.optimized = true;
	return result;
#endif
}

} // namespace Gfx
} // namespace Lotte
