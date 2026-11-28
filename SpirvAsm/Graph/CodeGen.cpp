/**
 * @file CodeGen.cpp
 * @brief The graph-to-SPIR-V stub: validate, then refuse with a reason.
 *
 * When milestone (v) starts, this file grows one lowering function per `NodeKind`
 * and the `TODO` markers below name the questions that have to be answered first.
 */
#include "CodeGen.hpp"
#include "NodeRegistry.hpp"
#include <cstdio>

namespace Spirv::Graph {

CodeGenResult generate(const Graph& graph, const CodeGenOptions& options)
{
	(void)options; // TODO(milestone-v): descriptor allocation is still undecided.
	CodeGenResult result;

	const std::vector<GraphProblem> problems = validateGraph(graph);
	if (!problems.empty()) {
		char line[128];
		std::snprintf(line, sizeof(line), "graph is invalid: %s (node %u, link %u)",
				graphIssueName(problems.front().issue), problems.front().nodeId,
				problems.front().linkIndex);
		result.diagnostic = line;
		return result;
	}

	// TODO(milestone-v): infer the intermediate types, emit one instruction sequence per
	// node into a ModuleWriter, fold constants, then hand the words to `spirv-val`.
	result.ok = false;
	result.diagnostic =
			"graph code generation is not implemented yet (docs/graphics/SPIRV_ASM.md \u00a75)";
	return result;
}

}
