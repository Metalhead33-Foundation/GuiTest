/**
 * @file NodeRegistry.cpp
 * @brief The node catalogue, its name tables and `validateGraph()`.
 */
#include "NodeRegistry.hpp"
#include <algorithm>

namespace Spirv::Graph {
namespace {

// The catalogue. A new node kind is a row here plus an enumerator in Graph.hpp -
// nothing else in the tree has to change, which is what keeps the graph open-ended.

constexpr PortDeclaration kOutputInputs[] = {
	{"colour", PortType::Colour},
};
constexpr PortDeclaration kConstantOutputs[] = {
	{"value", PortType::Vec4},
};
constexpr PortDeclaration kTimeOutputs[] = {
	{"seconds", PortType::Float},
};
constexpr PortDeclaration kAddInputs[] = {
	{"a", PortType::Vec4},
	{"b", PortType::Vec4},
};
constexpr PortDeclaration kAddOutputs[] = {
	{"result", PortType::Vec4},
};
constexpr PortDeclaration kMultiplyInputs[] = {
	{"a", PortType::Vec4},
	{"b", PortType::Vec4},
};
constexpr PortDeclaration kMultiplyOutputs[] = {
	{"result", PortType::Vec4},
};
constexpr PortDeclaration kTextureSampleInputs[] = {
	{"texture", PortType::Texture2D},
	{"uv", PortType::Vec2},
};
constexpr PortDeclaration kTextureSampleOutputs[] = {
	{"colour", PortType::Vec4},
};

constexpr NodeType kNodeTypes[] = {
	// `labelKey` values are localisation keys, not captions: the UI looks them up.
	{NodeKind::Output, "spirv_graph.node.output", kOutputInputs, {}},
	{NodeKind::Constant, "spirv_graph.node.constant", {}, kConstantOutputs},
	{NodeKind::Time, "spirv_graph.node.time", {}, kTimeOutputs},
	{NodeKind::Add, "spirv_graph.node.add", kAddInputs, kAddOutputs},
	{NodeKind::Multiply, "spirv_graph.node.multiply", kMultiplyInputs, kMultiplyOutputs},
	{NodeKind::TextureSample, "spirv_graph.node.texture_sample", kTextureSampleInputs,
			kTextureSampleOutputs},
};

/** @brief One row of a kind/name table. */
struct KindName {
	NodeKind kind;
	const char* name;
};

/** @brief One row of a type/name table. */
struct TypeName {
	PortType type;
	const char* name;
};

constexpr KindName kKindNames[] = {
	{NodeKind::Output, "Output"},
	{NodeKind::Constant, "Constant"},
	{NodeKind::Time, "Time"},
	{NodeKind::Add, "Add"},
	{NodeKind::Multiply, "Multiply"},
	{NodeKind::TextureSample, "TextureSample"},
};

constexpr TypeName kTypeNames[] = {
	{PortType::Float, "Float"},
	{PortType::Vec2, "Vec2"},
	{PortType::Vec3, "Vec3"},
	{PortType::Vec4, "Vec4"},
	{PortType::Colour, "Colour"},
	{PortType::Mat4, "Mat4"},
	{PortType::Texture2D, "Texture2D"},
	{PortType::Sampler, "Sampler"},
};

/** @brief One row of an issue/name table. */
struct IssueName {
	GraphIssue issue;
	const char* name;
};

constexpr IssueName kIssueNames[] = {
	{GraphIssue::DuplicateNodeId, "DuplicateNodeId"},
	{GraphIssue::UnknownNode, "UnknownNode"},
	{GraphIssue::PortOutOfRange, "PortOutOfRange"},
	{GraphIssue::TypeMismatch, "TypeMismatch"},
};

/** @brief Finds a node by id, or nullptr. */
const Node* findNode(const Graph& graph, std::uint32_t id)
{
	const auto it = std::find_if(graph.nodes.begin(), graph.nodes.end(),
			[id](const Node& node) { return node.id == id; });
	return it == graph.nodes.end() ? nullptr : &*it;
}

/**
 * @brief Whether a value of one port type may feed the other.
 *
 * `Colour` is a `Vec4` with intent: the distinction exists for the editor (a
 * colour picker, not four number boxes), not for the type system, so the two are
 * interchangeable in either direction. Everything else must match exactly - least
 * of all `Float` and `Vec4`, whose coercion would change the meaning of a graph.
 */
bool compatible(PortType from, PortType to)
{
if (from == to) {
return true;
}
const auto fourComponents = [](PortType type) {
return type == PortType::Colour || type == PortType::Vec4;
};
return fourComponents(from) && fourComponents(to);
}

/** @brief The type of one port, or a nullopt when the port does not exist. */
std::optional<PortType> portTypeOf(const Node& node, bool output, std::uint8_t index)
{
	const NodeType* type = nodeType(node.kind);
	if (type == nullptr) {
		return std::nullopt;
	}
	const std::span<const PortDeclaration> ports = output ? type->outputs : type->inputs;
	if (index >= ports.size()) {
		return std::nullopt;
	}
	return ports[index].type;
}

}

std::span<const NodeType> nodeTypes()
{
	return kNodeTypes;
}

const NodeType* nodeType(NodeKind kind)
{
	const auto it = std::find_if(std::begin(kNodeTypes), std::end(kNodeTypes),
			[kind](const NodeType& type) { return type.kind == kind; });
	return it == std::end(kNodeTypes) ? nullptr : &*it;
}

const char* nodeKindName(NodeKind kind)
{
	const auto it = std::find_if(std::begin(kKindNames), std::end(kKindNames),
			[kind](const KindName& row) { return row.kind == kind; });
	return it == std::end(kKindNames) ? "Unknown" : it->name;
}

std::optional<NodeKind> parseNodeKind(std::string_view name)
{
	const auto it = std::find_if(std::begin(kKindNames), std::end(kKindNames),
			[name](const KindName& row) { return name == row.name; });
	if (it == std::end(kKindNames)) {
		return std::nullopt;
	}
	return it->kind;
}

const char* portTypeName(PortType type)
{
	const auto it = std::find_if(std::begin(kTypeNames), std::end(kTypeNames),
			[type](const TypeName& row) { return row.type == type; });
	return it == std::end(kTypeNames) ? "Unknown" : it->name;
}

std::optional<PortType> parsePortType(std::string_view name)
{
	const auto it = std::find_if(std::begin(kTypeNames), std::end(kTypeNames),
			[name](const TypeName& row) { return name == row.name; });
	if (it == std::end(kTypeNames)) {
		return std::nullopt;
	}
	return it->type;
}

const char* graphIssueName(GraphIssue issue)
{
	const auto it = std::find_if(std::begin(kIssueNames), std::end(kIssueNames),
			[issue](const IssueName& row) { return row.issue == issue; });
	return it == std::end(kIssueNames) ? "Unknown" : it->name;
}

std::vector<GraphProblem> validateGraph(const Graph& graph)
{
	std::vector<GraphProblem> problems;

	// 1. Ids must be unique: a link that names a duplicated id is ambiguous.
	for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
		for (std::size_t j = i + 1; j < graph.nodes.size(); ++j) {
			if (graph.nodes[i].id == graph.nodes[j].id) {
				problems.push_back(
						{GraphIssue::DuplicateNodeId, graph.nodes[i].id, kNoLink});
			}
		}
	}

	// 2. Every link must name two existing nodes ...
	for (std::size_t index = 0; index < graph.links.size(); ++index) {
		const Link& link = graph.links[index];
		const Node* from = findNode(graph, link.fromNode);
		const Node* to = findNode(graph, link.toNode);
		if (from == nullptr || to == nullptr) {
			problems.push_back({GraphIssue::UnknownNode,
					from == nullptr ? link.fromNode : link.toNode,
					static_cast<std::uint32_t>(index)});
			continue;
		}
		// ... with ports those kinds actually have ...
		const std::optional<PortType> source = portTypeOf(*from, true, link.fromPort);
		const std::optional<PortType> target = portTypeOf(*to, false, link.toPort);
		if (!source.has_value() || !target.has_value()) {
			problems.push_back({GraphIssue::PortOutOfRange, to->id,
					static_cast<std::uint32_t>(index)});
			continue;
		}
		// ... whose payload types agree.
		if (!compatible(*source, *target)) {
			problems.push_back({GraphIssue::TypeMismatch, to->id,
					static_cast<std::uint32_t>(index)});
		}
	}
	return problems;
}

}
