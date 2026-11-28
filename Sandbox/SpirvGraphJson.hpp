#ifndef SANDBOX_SPIRVGRAPHJSON_HPP
#define SANDBOX_SPIRVGRAPHJSON_HPP
/**
 * @file SpirvGraphJson.hpp
 * @brief The one JSON reader/writer for `Spirv::Graph::Graph` (Sandbox policy).
 *
 * The library cannot parse anything (`AGENTS.md`: "JSON is an application concern,
 * not a library one"), so the format lives here, in the Sandbox, next to
 * `ThemeJson.cpp` and `LocalizationYaml.cpp`. UnitTests compiles this file the same
 * way it compiles those two, so the round-trip test exercises the real codec.
 *
 * The schema is documented in `docs/graphics/SPIRV_ASM.md` §4; keep the two in step.
 */
#include <optional>
#include <string>
#include <string_view>

namespace Spirv::Graph {
struct Graph;
}

namespace Sandbox::SpirvGraphJson {

/**
 * @brief Serializes a graph to the documented JSON text.
 * @param graph The graph to write; not validated here - the caller decides.
 * @return Pretty-printed JSON, ending in a newline.
 */
std::string toJson(const Spirv::Graph::Graph& graph);

/**
 * @brief Parses the documented JSON text back into a graph.
 * @param text The document to read.
 * @param error Set to a human-readable reason when parsing fails; may be null.
 * @return The graph, or `std::nullopt` when the document is not a valid graph.
 *
 * Strict on purpose: an unknown node kind, an unknown port type, a missing field or
 * a format tag that is not `lotte-spirv-graph/1` is an error, not a default. The
 * document is *not* validated structurally - `Spirv::Graph::validateGraph` does
 * that, so a round trip and a hand-built graph are checked by the same code.
 */
std::optional<Spirv::Graph::Graph> fromJson(std::string_view text,
		std::string* error = nullptr);

}
#endif // SANDBOX_SPIRVGRAPHJSON_HPP
