#ifndef SPIRV_GRAPH_NODEREGISTRY_HPP
#define SPIRV_GRAPH_NODEREGISTRY_HPP
/**
 * @file NodeRegistry.hpp
 * @brief The catalogue of node kinds, its name tables, and graph validation.
 *
 * Two rules from the tree apply here unchanged:
 *
 *  - **One name table per vocabulary.** `nodeKindName`/`parseNodeKind` and
 *    `portTypeName`/`parsePortType` are the only places a `NodeKind` becomes a
 *    string and back, so a JSON file cannot invent a kind and a rename is one line.
 *  - **A loader parses into plain structs.** The registry knows nothing about JSON;
 *    `Sandbox/SpirvGraphJson.cpp` is the only place a document is read.
 *
 * Validation is separate from parsing on purpose: a hand-built graph and a parsed
 * one are checked by the same function, which is how the round-trip test proves
 * the format carries everything the model needs.
 */
#include "Graph.hpp"
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace Spirv::Graph {

/** @brief An index that is not a link index (`GraphProblem::linkIndex`). */
inline constexpr std::uint32_t kNoLink = 0xFFFFFFFFu;

/** @brief What `validateGraph()` can find wrong with a graph. */
enum class GraphIssue : std::uint8_t {
	DuplicateNodeId,    ///< Two nodes share an id.
	UnknownNode,        ///< A link names a node that is not in the graph.
	PortOutOfRange,     ///< A link names a port the node kind (or group) does not have.
	TypeMismatch,       ///< A link joins two ports of incompatible `PortType`.
	CycleDetected,      ///< A directed cycle exists among links inside a graph or group.
	UnknownGroup,       ///< A `GroupInstance` references a `CompositeNodeDef` that does not exist.
	GroupCycle,         ///< Composite groups call each other recursively.
	DuplicateGroupName, ///< Two `CompositeNodeDef` entries share the same name.
};

/**
 * @brief One problem found by `validateGraph()`.
 *
 * Structured rather than textual so the caller decides how to present it (the UI
 * shows a key, a test compares values, a log line formats it).
 */
struct GraphProblem {
	GraphIssue issue;        ///< What is wrong.
	std::uint32_t nodeId;    ///< The node concerned, or 0 when a link names none.
	std::uint32_t linkIndex; ///< The link concerned, or `kNoLink` for node problems.
};

/** @brief Every node kind the registry knows, in declaration order. */
[[nodiscard]] std::span<const NodeType> nodeTypes();

/**
 * @brief Looks up one node kind's static description.
 * @param kind The kind to describe.
 * @return The description, or nullptr if @p kind is not in the table.
 */
[[nodiscard]] const NodeType* nodeType(NodeKind kind);

/** @brief The stable name of a node kind (`"Output"`, `"TextureSample"`, ...). */
[[nodiscard]] const char* nodeKindName(NodeKind kind);

/**
 * @brief Parses a node kind name.
 * @param name The text to parse, matched exactly and case-sensitively.
 * @return The kind, or `std::nullopt` if the name is not in the table.
 */
[[nodiscard]] std::optional<NodeKind> parseNodeKind(std::string_view name);

/** @brief The stable name of a port type (`"Colour"`, `"Texture2D"`, ...). */
[[nodiscard]] const char* portTypeName(PortType type);

/**
 * @brief Parses a port type name.
 * @param name The text to parse, matched exactly and case-sensitively.
 * @return The type, or `std::nullopt` if the name is not in the table.
 */
[[nodiscard]] std::optional<PortType> parsePortType(std::string_view name);

/** @brief The stable name of a validation issue (used by tests and logs). */
[[nodiscard]] const char* graphIssueName(GraphIssue issue);

/**
 * @brief Finds a composite node group by name.
 * @param graph The owning root graph.
 * @param name Group name to search for (exact, case-sensitive).
 * @return Pointer to the definition, or nullptr when absent.
 */
[[nodiscard]] const CompositeNodeDef* findGroup(const Graph& graph, std::string_view name);

/**
 * @brief Checks a graph's internal consistency, including composite node groups.
 * @param graph The graph to check, whether hand-built or parsed.
 * @return Every problem found, in the order they were detected; empty means valid.
 *
 * Checks id uniqueness, duplicate group names, recursive group cycles, link DAG
 * cycles, that links name existing nodes, that port indices exist on the named
 * kinds (resolving dynamic ports for `GroupInput`, `GroupOutput` and
 * `GroupInstance`), and that connected port types are compatible.
 */
[[nodiscard]] std::vector<GraphProblem> validateGraph(const Graph& graph);

}
#endif // SPIRV_GRAPH_NODEREGISTRY_HPP
