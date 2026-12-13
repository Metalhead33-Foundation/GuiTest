/**
 * @file SpirvGraphTests.cpp
 * @brief Milestone (iv) of `docs/graphics/SPIRV_ASM.md`: the node model and its JSON.
 *
 * What is checked here is deliberately narrow, because the milestone is narrow: the
 * registry answers for every kind, validation reports the four things it promises,
 * a hand-built three-node graph survives `graph -> JSON -> graph` unchanged, and the
 * code generator refuses instead of pretending. Nothing in this file asserts what a
 * generated shader would look like - that design is still open.
 */
#include <catch2/catch_test_macros.hpp>
#include <SpirvAsm/Graph/CodeGen.hpp>
#include <SpirvAsm/Graph/Graph.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <SpirvGraphJson.hpp>
#include <string>
#include <vector>

using Spirv::Graph::Graph;
using Spirv::Graph::Link;
using Spirv::Graph::Node;
using Spirv::Graph::NodeKind;

namespace {

/**
 * @brief The graph the milestone names: a constant, a multiply and an output.
 *
 * `Constant (vec4)` -> `Multiply.a`, `Multiply.result` -> `Output.colour`. Three
 * nodes, two links, one of each interesting thing: a parameter list, a typed port
 * pair and a sink.
 */
Graph threeNodeGraph()
{
	Graph graph;
	graph.nodes.push_back(Node{1, NodeKind::Output, {}});
	graph.nodes.push_back(Node{2, NodeKind::Multiply, {}});
	graph.nodes.push_back(Node{3, NodeKind::Constant, {1.0f, 0.5f, 0.25f, 1.0f}});
	graph.links.push_back(Link{3, 0, 2, 0}); // Constant.value -> Multiply.a
	graph.links.push_back(Link{2, 0, 1, 0}); // Multiply.result -> Output.colour
	return graph;
}

}

TEST_CASE("Every node kind has a name, a parser and a registry row", "[spirv][graph][registry]")
{
	for (const Spirv::Graph::NodeType& type : Spirv::Graph::nodeTypes()) {
		const std::string name = Spirv::Graph::nodeKindName(type.kind);
		CAPTURE(name);
		CHECK_FALSE(name.empty());

		const auto parsed = Spirv::Graph::parseNodeKind(name);
		REQUIRE(parsed.has_value());
		CHECK(*parsed == type.kind);
		CHECK(Spirv::Graph::nodeType(type.kind) == &type);

		// The label is a localisation key, never a caption: keys are dotted and
		// lower-case, which is what the documentation promises the UI can look up.
		CHECK(type.labelKey.starts_with("spirv_graph.node."));
	}
	CHECK_FALSE(Spirv::Graph::parseNodeKind("NotAKind").has_value());
}

TEST_CASE("Every port type has a name and a parser", "[spirv][graph][registry]")
{
	const Spirv::Graph::PortType types[] = {
		Spirv::Graph::PortType::Float, Spirv::Graph::PortType::Vec2,
		Spirv::Graph::PortType::Vec3, Spirv::Graph::PortType::Vec4,
		Spirv::Graph::PortType::Colour, Spirv::Graph::PortType::Mat4,
		Spirv::Graph::PortType::Texture2D, Spirv::Graph::PortType::Sampler,
	};
	for (const Spirv::Graph::PortType type : types) {
		const std::string name = Spirv::Graph::portTypeName(type);
		CAPTURE(name);
		CHECK_FALSE(name.empty());
		const auto parsed = Spirv::Graph::parsePortType(name);
		REQUIRE(parsed.has_value());
		CHECK(*parsed == type);
	}
	CHECK_FALSE(Spirv::Graph::parsePortType("NotAType").has_value());
}

TEST_CASE("A well-formed graph validates", "[spirv][graph][validate]")
{
	CHECK(Spirv::Graph::validateGraph(threeNodeGraph()).empty());
}

TEST_CASE("Validation reports duplicate ids, unknown nodes, bad ports and type mismatches",
"[spirv][graph][validate]")
{
	SECTION("duplicate id")
	{
		Graph graph = threeNodeGraph();
		graph.nodes.push_back(Node{3, NodeKind::Time, {}});
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == Spirv::Graph::GraphIssue::DuplicateNodeId);
		CHECK(problems.front().nodeId == 3);
	}
	SECTION("link names a node that is not there")
	{
		Graph graph = threeNodeGraph();
		graph.links.push_back(Link{99, 0, 1, 0});
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == Spirv::Graph::GraphIssue::UnknownNode);
		CHECK(problems.front().nodeId == 99);
		CHECK(problems.front().linkIndex == 2);
	}
	SECTION("port index the kind does not have")
	{
		Graph graph = threeNodeGraph();
		graph.links.push_back(Link{3, 0, 1, 7}); // Output has one input, not eight
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == Spirv::Graph::GraphIssue::PortOutOfRange);
	}
	SECTION("Float into Vec4")
	{
		Graph graph = threeNodeGraph();
		graph.nodes.push_back(Node{4, NodeKind::Time, {}}); // outputs Float
		graph.links.push_back(Link{4, 0, 2, 1});           // Multiply.b wants Vec4
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == Spirv::Graph::GraphIssue::TypeMismatch);
		CHECK(std::string(Spirv::Graph::graphIssueName(problems.front().issue)) ==
				std::string("TypeMismatch"));
	}
}

TEST_CASE("Milestone (iv): a three-node graph survives graph -> JSON -> graph",
"[spirv][graph][milestone-iv]")
{
	const Graph original = threeNodeGraph();
	const std::string document = Sandbox::SpirvGraphJson::toJson(original);

	// The document names the format and every node kind through the registry table.
	CAPTURE(document);
	CHECK(document.find("\"format\": \"lotte-spirv-graph/1\"") != std::string::npos);
	CHECK(document.find("\"kind\": \"Multiply\"") != std::string::npos);

	std::string error;
	const auto parsed = Sandbox::SpirvGraphJson::fromJson(document, &error);
	INFO("parse failed: " << error);
	REQUIRE(parsed.has_value());
	CHECK(*parsed == original);
	CHECK(Spirv::Graph::validateGraph(*parsed).empty());

	// Serializing the parsed copy reproduces the document byte for byte.
	CHECK(Sandbox::SpirvGraphJson::toJson(*parsed) == document);
}

TEST_CASE("The JSON reader is strict about what it accepts", "[spirv][graph][json]")
{
	std::string error;
	CHECK_FALSE(Sandbox::SpirvGraphJson::fromJson("{}", &error).has_value());
	CHECK_FALSE(error.empty());

	error.clear();
	CHECK_FALSE(Sandbox::SpirvGraphJson::fromJson(
"{\"format\":\"lotte-spirv-graph/1\",\"nodes\":[{\"id\":1,"
"\"kind\":\"Bogus\"}],\"links\":[]}",
&error)
						.has_value());
	CHECK(error.find("Bogus") != std::string::npos);
}

TEST_CASE("Code generation refuses instead of pretending", "[spirv][graph][codegen]")
{
	const Spirv::Graph::CodeGenResult result = Spirv::Graph::generate(threeNodeGraph());
	CHECK_FALSE(result.ok);
	CHECK(result.words.empty());
	CHECK(result.diagnostic.find("not implemented") != std::string::npos);

	// An invalid graph is reported as invalid before anything else is attempted.
	Graph broken = threeNodeGraph();
	broken.links.push_back(Link{99, 0, 1, 0});
	const Spirv::Graph::CodeGenResult rejected = Spirv::Graph::generate(broken);
	CHECK_FALSE(rejected.ok);
	CHECK(rejected.diagnostic.find("UnknownNode") != std::string::npos);
}
