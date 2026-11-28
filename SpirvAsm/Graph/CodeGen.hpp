#ifndef SPIRV_GRAPH_CODEGEN_HPP
#define SPIRV_GRAPH_CODEGEN_HPP
/**
 * @file CodeGen.hpp
 * @brief The graph-to-SPIR-V boundary: an interface and a stub, on purpose.
 *
 * **Milestone (v) is not implemented and not designed here.** This header exists so
 * the shape of the call is fixed - what goes in, what comes out, how failure is
 * reported - while every real decision stays open:
 *
 *  - **Type inference and coercion.** `Float` into `Vec4` is a splat, `Vec3` into
 *    `Vec4` is a widening - or both are errors. Undecided.
 *  - **Descriptor allocation.** Whether a `Texture2D` port gets a fixed slot, a
 *    declared slot the host fills, or a binding allocated at link time. Undecided;
 *    `CodeGenOptions` carries provisional fields so the answer can be threaded
 *    through without changing the signature.
 *  - **Constant folding and dead-code elimination.** Nothing is folded today; a
 *    generator would at least have to drop unreachable nodes.
 *  - **Control flow.** The model has none (§`Graph.hpp`), so a generator only has to
 *    emit straight-line code - which is exactly the constraint that makes the whole
 *    idea tractable.
 *  - **What "Output" means per stage.** A fragment graph writes a colour; a vertex
 *    graph would write a position, which needs a different sink kind or a parameter
 *    on this one. Undecided.
 *
 * Until those are decided, `generate()` validates its input and reports that
 * generation is not implemented - a stub that cannot silently produce garbage.
 */
#include "Graph.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace Spirv::Graph {

/** @brief Provisional generation settings; every field is a placeholder. */
struct CodeGenOptions {
	/** @brief The stage to emit. Only `Stage::Fragment` has a sink kind today. */
	Stage stage = Stage::Fragment;
	/** @brief TODO: first descriptor set the generator may use. */
	std::uint32_t firstDescriptorSet = 0;
	/** @brief TODO: first binding index the generator may use. */
	std::uint32_t firstBinding = 0;
};

/** @brief The outcome of a generation attempt: words, or a diagnostic. */
struct CodeGenResult {
	bool ok = false;              ///< True only if @ref words holds a complete module.
	std::vector<std::uint32_t> words; ///< The module, when @ref ok.
	std::string diagnostic;       ///< Why it failed; empty on success.
};

/**
 * @brief Lowers a graph to a SPIR-V module - **not implemented yet**.
 * @param graph The graph to lower; validated before anything else.
 * @param options Provisional settings (see the TODOs on @ref CodeGenOptions).
 * @return A diagnostic-only failure today; see the file comment for the milestones.
 */
[[nodiscard]] CodeGenResult generate(const Graph& graph, const CodeGenOptions& options = {});

}
#endif // SPIRV_GRAPH_CODEGEN_HPP
