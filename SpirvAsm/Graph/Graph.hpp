#ifndef SPIRV_GRAPH_GRAPH_HPP
#define SPIRV_GRAPH_GRAPH_HPP
/**
 * @file Graph.hpp
 * @brief The node-graph data model: ports, nodes, links and the graph itself.
 *
 * Milestone (iv) of `docs/graphics/SPIRV_ASM.md`: the **data structures only**.
 * There is no generator here and none is implied - a `Graph` is a description of
 * what a shader should compute, in a shape a GUI editor can draw and a serializer
 * can write out. Generating SPIR-V from it is milestone (v), deliberately left
 * undesigned (see `CodeGen.hpp`).
 *
 * Deliberate omissions, all open questions for the design phase:
 *
 *  - **No control flow.** The graph is straight-line data flow; branches, loops and
 *    functions are not representable yet. When they arrive they must stay
 *    structured (no phi nodes), per the experiment's brief.
 *  - **No mutable variables.** Every node is a pure function of its inputs; the
 *    only state is a `Time`-style input the host supplies.
 *  - **No descriptor model.** A `Texture2D` port says what data flows, not which
 *    set/binding carries it. Binding allocation is the generator's job, and the
 *    decision (fixed slots versus declared slots) is still open.
 *  - **No localisation.** `NodeType::labelKey` is a *key* the UI looks up; a caption
 *    never lives in C++ (`docs/PROCEDURAL.md` §1).
 */
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Spirv::Graph {

/** @brief The shader stage a graph is meant to become. */
enum class Stage : std::uint8_t {
	Fragment, ///< Writes colour attachments - the only stage the sink kind models today.
	Vertex,   ///< Would write a clip-space position - not modelled yet (see `CodeGen.hpp`).
};

/** @brief What travels along a link, in the vocabulary of a shader author. */
enum class PortType : std::uint8_t {
	Float,   ///< One scalar component.
	Vec2,    ///< Two components - a UV, a position.
	Vec3,    ///< Three components.
	Vec4,    ///< Four components - a colour, a homogeneous position.
	Colour,  ///< Four components with intent - interchangeable with `Vec4` (`NodeRegistry.cpp`).
	Mat4,    ///< A 4x4 matrix - a transform.
	Texture2D, ///< A sampled 2D texture (the image, not the sampler).
	Sampler,   ///< A sampler state.
};

/** @brief The node kinds the registry knows today; new kinds are a registry row. */
enum class NodeKind : std::uint8_t {
	Output,        ///< The stage's result - the sink of the graph.
	Constant,      ///< A literal `vec4`, held in `Node::parameters`.
	Time,          ///< Seconds since start-up, supplied by the host per frame.
	Add,           ///< Component-wise addition of two `vec4`s.
	Multiply,      ///< Component-wise multiplication of two `vec4`s.
	TextureSample, ///< Fetch `texture` at `uv`.
};

/** @brief One port of one node kind: a stable name and a payload type. */
struct PortDeclaration {
	std::string_view name; ///< Stable identifier used by serialization and the UI.
	PortType type;         ///< The payload that may be connected here.
};

/**
 * @brief Static description of one node kind.
 *
 * Instances live in the registry's static table; a `Node` stores only the kind and
 * its parameters, so adding a kind never changes the serialized format.
 */
struct NodeType {
	NodeKind kind;   ///< The kind this row describes.
	std::string_view labelKey; ///< Localisation key for the UI caption - never a caption.
	std::span<const PortDeclaration> inputs;  ///< Input ports, indexed by `Link::toPort`.
	std::span<const PortDeclaration> outputs; ///< Output ports, indexed by `Link::fromPort`.
};

/** @brief One instance of a node kind. */
struct Node {
	std::uint32_t id = 0;          ///< Unique within the graph; links reference it.
	NodeKind kind = NodeKind::Constant; ///< What it computes.
	/** @brief Literal operands; a `Constant` holds its RGBA here, others are empty. */
	std::vector<float> parameters;

	/** @brief Register-wise equality - what the JSON round-trip test compares. */
	bool operator==(const Node&) const = default;
};

/** @brief A connection from one node's output port to another node's input port. */
struct Link {
	std::uint32_t fromNode = 0; ///< Source node id.
	std::uint8_t fromPort = 0;  ///< Source output port index.
	std::uint32_t toNode = 0;   ///< Destination node id.
	std::uint8_t toPort = 0;    ///< Destination input port index.

	/** @brief Register-wise equality. */
	bool operator==(const Link&) const = default;
};

/** @brief A complete shader description: nodes plus the links between them. */
struct Graph {
	std::vector<Node> nodes; ///< Every node, in stable id order as authored.
	std::vector<Link> links; ///< Every connection; order is not significant.

	/** @brief Register-wise equality - what a serialization round-trip must preserve. */
	bool operator==(const Graph&) const = default;
};

}
#endif // SPIRV_GRAPH_GRAPH_HPP
