/**
 * @file SpirvGraphTests.cpp
 * @brief Milestones (iv)-(v) of `docs/graphics/SPIRV_ASM.md`: model, JSON, composite
 *        groups, flattening, dead-node pruning and Vulkan 1.0 SPIR-V code generation.
 */
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <SpirvAsm/Graph/CodeGen.hpp>
#include <SpirvAsm/Graph/Graph.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <SpirvGraphJson.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_cross.hpp>
#include <algorithm>
#include <string>
#include <vector>

using Spirv::Graph::CompositeNodeDef;
using Spirv::Graph::DynamicPort;
using Spirv::Graph::Graph;
using Spirv::Graph::GraphIssue;
using Spirv::Graph::Link;
using Spirv::Graph::Node;
using Spirv::Graph::NodeKind;
using Spirv::Graph::PortType;

namespace {

/**
 * @brief The graph the milestone names: a constant, a multiply and an output.
 *
 * `Constant (vec4)` -> `Multiply.a`, `Multiply.result` -> `Output.colour`. Three
 * nodes, two links, one of each interesting thing: a parameter list, a typed port
 * pair and a sink.
 */
Node makeNode(std::uint32_t id, NodeKind kind, std::vector<float> params = {},
		std::string groupName = {})
{
	return Node{id, kind, std::move(params), std::move(groupName)};
}

Graph threeNodeGraph()
{
	Graph graph;
	graph.nodes.push_back(makeNode(1, NodeKind::Output));
	graph.nodes.push_back(makeNode(2, NodeKind::Multiply));
	graph.nodes.push_back(makeNode(3, NodeKind::Constant, {1.0f, 0.5f, 0.25f, 1.0f}));
	graph.links.push_back(Link{3, 0, 2, 0}); // Constant.value -> Multiply.a
	graph.links.push_back(Link{2, 0, 1, 0}); // Multiply.result -> Output.colour
	return graph;
}

std::string validateSpirv(const std::vector<std::uint32_t>& words)
{
	spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
	std::string diagnostics;
	validator.SetMessageConsumer([&diagnostics](spv_message_level_t, const char*,
										 const spv_position_t& position, const char* message) {
		diagnostics.append(std::to_string(position.index));
		diagnostics.append(": ");
		diagnostics.append(message != nullptr ? message : "");
		diagnostics.push_back('\n');
	});
	validator.Validate(words);
	return diagnostics;
}

Graph nestedGroupGraph()
{
	Graph graph;

	CompositeNodeDef inner;
	inner.name = "InnerBoost";
	inner.inputs = {{"colour", PortType::Colour}, {"gain", PortType::Float}};
	inner.outputs = {{"boosted", PortType::Colour}};
	inner.nodes = {
		makeNode(1, NodeKind::GroupInput),
		makeNode(2, NodeKind::SeparateColour),
		makeNode(3, NodeKind::FloatMultiply),
		makeNode(4, NodeKind::CombineColour),
		makeNode(5, NodeKind::GroupOutput),
	};
	inner.links = {
		Link{1, 0, 2, 0}, // colour -> SeparateColour
		Link{2, 0, 3, 0}, // r -> FloatMultiply.a
		Link{1, 1, 3, 1}, // gain -> FloatMultiply.b
		Link{3, 0, 4, 0}, // boosted r -> CombineColour.r
		Link{2, 1, 4, 1},
		Link{2, 2, 4, 2},
		Link{2, 3, 4, 3},
		Link{4, 0, 5, 0}, // CombineColour -> GroupOutput
	};

	CompositeNodeDef outer;
	outer.name = "OuterTint";
	outer.inputs = {{"base", PortType::Colour}, {"tint", PortType::Colour}, {"gain", PortType::Float}};
	outer.outputs = {{"result", PortType::Colour}};
	outer.nodes = {
		makeNode(1, NodeKind::GroupInput),
		makeNode(2, NodeKind::GroupInstance, {}, "InnerBoost"),
		makeNode(3, NodeKind::Multiply),
		makeNode(4, NodeKind::GroupOutput),
	};
	outer.links = {
		Link{1, 0, 2, 0}, // base -> InnerBoost.colour
		Link{1, 2, 2, 1}, // gain -> InnerBoost.gain
		Link{2, 0, 3, 0}, // InnerBoost -> Multiply.a
		Link{1, 1, 3, 1}, // tint -> Multiply.b
		Link{3, 0, 4, 0}, // Multiply -> GroupOutput
	};

	graph.groups = {inner, outer};

	graph.nodes = {
		makeNode(1, NodeKind::Output),
		makeNode(2, NodeKind::Constant, {0.5f, 0.25f, 0.75f, 1.0f}),
		makeNode(3, NodeKind::UniformParam, {0.0f, 1.0f, 0.8f, 0.6f, 1.0f}),
		makeNode(5, NodeKind::ConstantFloat, {1.5f}),
		makeNode(4, NodeKind::GroupInstance, {}, "OuterTint"),
	};
	graph.links = {
		Link{2, 0, 4, 0}, // Constant -> OuterTint.base
		Link{3, 0, 4, 1}, // UniformParam -> OuterTint.tint
		Link{5, 0, 4, 2}, // ConstantFloat -> OuterTint.gain
		Link{4, 0, 1, 0}, // OuterTint -> Output
	};
	return graph;
}

Graph pbrSurfaceGraph(bool withAlphaCutoff)
{
	Graph graph;
	graph.nodes = {
		makeNode(1, NodeKind::SurfaceOutput),
		makeNode(2, NodeKind::TexCoord),
		makeNode(3, NodeKind::Geometry),
		makeNode(4, NodeKind::UvTransform),
		makeNode(5, NodeKind::ConstantVec2, {2.0f, 2.0f}),
		makeNode(6, NodeKind::TextureInput, {1.0f}), // base colour map
		makeNode(7, NodeKind::TextureSample),
		makeNode(8, NodeKind::SrgbToLinear),
		makeNode(9, NodeKind::TextureInput, {3.0f}), // normal map
		makeNode(10, NodeKind::TextureSample),
		makeNode(11, NodeKind::SeparateColour),
		makeNode(12, NodeKind::CombineVec3),
		makeNode(13, NodeKind::NormalMap),
		makeNode(14, NodeKind::UniformParam, {0.0f, 0.2f, 0.45f, 1.0f, 0.5f}), // x=metal, y=rough, z=nScale, w=cutoff
		makeNode(15, NodeKind::SeparateVec4),
		makeNode(16, NodeKind::Time),
		makeNode(17, NodeKind::FloatSin),
		makeNode(18, NodeKind::ValueNoise2D),
		makeNode(19, NodeKind::CheckerTexture),
		makeNode(20, NodeKind::Fresnel),
		makeNode(21, NodeKind::FloatMix),
		makeNode(22, NodeKind::FloatClamp),
	};
	graph.links = {
		Link{2, 0, 4, 0},  // uv0 -> UvTransform.uv
		Link{5, 0, 4, 1},  // scale -> UvTransform.scale
		Link{16, 0, 17, 0},
		Link{17, 0, 4, 3}, // sin(time) -> UvTransform.rotation
		Link{6, 0, 7, 0},  // base tex -> sample
		Link{4, 0, 7, 1},  // transformed uv -> sample
		Link{7, 0, 8, 0},  // sample -> SrgbToLinear
		Link{8, 0, 1, 0},  // baseColour -> SurfaceOutput.baseColour

		Link{9, 0, 10, 0},  // normal tex -> sample
		Link{2, 0, 10, 1},  // uv0 -> sample
		Link{10, 0, 11, 0}, // sample -> SeparateColour
		Link{11, 0, 12, 0},
		Link{11, 1, 12, 1},
		Link{11, 2, 12, 2},
		Link{12, 0, 13, 0}, // normal sample vec3 -> NormalMap.sample
		Link{3, 1, 13, 1},  // geom normal -> NormalMap.normal
		Link{3, 2, 13, 2},  // geom tangent -> NormalMap.tangent
		Link{14, 0, 15, 0}, // UniformParam -> SeparateVec4
		Link{15, 2, 13, 3}, // z (normalScale) -> NormalMap.strength
		Link{13, 0, 1, 3},  // NormalMap -> SurfaceOutput.normal

		Link{15, 0, 1, 1},  // metallic -> SurfaceOutput.metallic
		Link{2, 0, 18, 0},  // uv0 -> ValueNoise2D
		Link{15, 1, 21, 0}, // base roughness -> FloatMix.a
		Link{18, 0, 21, 1}, // noise -> FloatMix.b
		Link{3, 1, 20, 0},  // normal -> Fresnel
		Link{20, 0, 21, 2}, // fresnel -> FloatMix.factor
		Link{21, 0, 22, 0},
		Link{22, 0, 1, 2},  // roughness -> SurfaceOutput.roughness

		Link{2, 0, 19, 0},  // uv0 -> CheckerTexture
		Link{19, 0, 1, 4},  // emissive -> SurfaceOutput.emissive
		Link{18, 0, 1, 5},  // occlusion -> SurfaceOutput.occlusion
	};
	if (withAlphaCutoff) {
		graph.links.push_back(Link{11, 3, 1, 6}); // alpha
		graph.links.push_back(Link{15, 3, 1, 7}); // alphaCutoff
	}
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
		graph.nodes.push_back(makeNode(3, NodeKind::Time));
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
		graph.nodes.push_back(makeNode(4, NodeKind::Time)); // outputs Float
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

TEST_CASE("Validation reports cycles and composite group errors", "[spirv][graph][validate]")
{
	SECTION("link cycle inside graph")
	{
		Graph graph;
		graph.nodes = {
			makeNode(1, NodeKind::Add),
			makeNode(2, NodeKind::Add),
			makeNode(3, NodeKind::Output),
		};
		graph.links = {
			Link{1, 0, 2, 0},
			Link{2, 0, 1, 0},
			Link{2, 0, 3, 0},
		};
		const auto problems = Spirv::Graph::validateGraph(graph);
		CHECK(std::any_of(problems.begin(), problems.end(), [](const auto& p) {
			return p.issue == GraphIssue::CycleDetected;
		}));
	}
	SECTION("unknown group")
	{
		Graph graph;
		graph.nodes = {makeNode(1, NodeKind::GroupInstance, {}, "DoesNotExist"),
			makeNode(2, NodeKind::Output)};
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == GraphIssue::UnknownGroup);
		CHECK(problems.front().nodeId == 1);
	}
	SECTION("recursive group cycle")
	{
		Graph graph;
		CompositeNodeDef a;
		a.name = "A";
		a.nodes = {makeNode(1, NodeKind::GroupInstance, {}, "B")};
		CompositeNodeDef b;
		b.name = "B";
		b.nodes = {makeNode(1, NodeKind::GroupInstance, {}, "A")};
		graph.groups = {a, b};
		const auto problems = Spirv::Graph::validateGraph(graph);
		CHECK(std::any_of(problems.begin(), problems.end(), [](const auto& p) {
			return p.issue == GraphIssue::GroupCycle;
		}));
	}
	SECTION("duplicate group name")
	{
		Graph graph;
		CompositeNodeDef a;
		a.name = "Dup";
		graph.groups = {a, a};
		const auto problems = Spirv::Graph::validateGraph(graph);
		REQUIRE(problems.size() == 1);
		CHECK(problems.front().issue == GraphIssue::DuplicateGroupName);
	}
}

TEST_CASE("Milestone (v): three-node graph lowers to valid Vulkan 1.0 SPIR-V",
		"[spirv][graph][codegen][milestone-v]")
{
	const Spirv::Graph::CodeGenResult result = Spirv::Graph::generate(threeNodeGraph());
	INFO("diagnostic: " << result.diagnostic);
	REQUIRE(result.ok);
	REQUIRE(result.words.size() > 5);
	CHECK(result.words[0] == 0x07230203u);
	CHECK(result.words[1] == 0x00010000u);

	const std::string val = validateSpirv(result.words);
	INFO("spirv-val:\n" << val);
	CHECK(val.empty());

	CHECK(result.layout.outputAttachmentCount == 1);
	CHECK(result.layout.usesEarlyFragmentTests);
	CHECK(result.layout.textures.empty());
	CHECK(result.layout.uniforms.empty());
	CHECK_FALSE(result.layout.usesFrameUniforms);
	CHECK(result.layout.materialUniformBytes == 0);
	CHECK(result.layout.topologyHash != 0);

	spirv_cross::Compiler compiler(result.words);
	const auto resources = compiler.get_shader_resources();
	CHECK(resources.stage_outputs.size() == 1);
	CHECK(resources.separate_images.empty());
	CHECK(resources.separate_samplers.empty());
	CHECK(resources.uniform_buffers.empty());

	const std::string glsl = GL::spirvToGlsl(result.words);
	CAPTURE(glsl);
	CHECK(glsl.find("out vec4") != std::string::npos);

	// Invalid / unsupported inputs are rejected cleanly.
	Graph broken = threeNodeGraph();
	broken.links.push_back(Link{99, 0, 1, 0});
	const Spirv::Graph::CodeGenResult rejected = Spirv::Graph::generate(broken);
	CHECK_FALSE(rejected.ok);
	CHECK(rejected.diagnostic.find("UnknownNode") != std::string::npos);

	Graph noSink;
	noSink.nodes.push_back(makeNode(1, NodeKind::Constant, {1, 0, 0, 1}));
	CHECK_FALSE(Spirv::Graph::generate(noSink).ok);

	Spirv::Graph::CodeGenOptions vertexOpts;
	vertexOpts.stage = Spirv::Graph::Stage::Vertex;
	CHECK_FALSE(Spirv::Graph::generate(threeNodeGraph(), vertexOpts).ok);
}

TEST_CASE("Milestone (v): dead-node pruning and tight texture slot allocation",
		"[spirv][graph][codegen][milestone-v]")
{
	Graph graph;
	graph.nodes = {
		makeNode(1, NodeKind::Output),
		makeNode(2, NodeKind::TexCoord),
		makeNode(3, NodeKind::TextureInput, {5.0f}),  // live
		makeNode(4, NodeKind::TextureInput, {2.0f}),  // live
		makeNode(5, NodeKind::TextureInput, {9.0f}),  // dead (unreachable)
		makeNode(6, NodeKind::UniformParam, {7.0f, 1.0f, 2.0f, 3.0f, 4.0f}), // dead
		makeNode(7, NodeKind::TextureSample),
		makeNode(8, NodeKind::TextureSample),
		makeNode(9, NodeKind::Multiply),
	};
	graph.links = {
		Link{3, 0, 7, 0},
		Link{2, 0, 7, 1},
		Link{4, 0, 8, 0},
		Link{2, 0, 8, 1},
		Link{7, 0, 9, 0},
		Link{8, 0, 9, 1},
		Link{9, 0, 1, 0},
	};

	const auto result = Spirv::Graph::generate(graph);
	INFO("diagnostic: " << result.diagnostic);
	REQUIRE(result.ok);
	INFO("spirv-val:\n" << validateSpirv(result.words));
	CHECK(validateSpirv(result.words).empty());

	// Sorted by paramIndex, tightly assigned to bindings 0 and 1.
	REQUIRE(result.layout.textures.size() == 2);
	CHECK(result.layout.textures[0].paramIndex == 2);
	CHECK(result.layout.textures[0].textureBinding == 0);
	CHECK(result.layout.textures[0].samplerBinding == 0);
	CHECK(result.layout.textures[1].paramIndex == 5);
	CHECK(result.layout.textures[1].textureBinding == 1);
	CHECK(result.layout.textures[1].samplerBinding == 1);
	CHECK(result.layout.uniforms.empty());
	CHECK(result.layout.materialUniformBytes == 0);
	CHECK(result.layout.stageInputLocations == std::vector<std::uint32_t>{3});

	spirv_cross::Compiler compiler(result.words);
	const auto resources = compiler.get_shader_resources();
	CHECK(resources.separate_images.size() == 2);
	CHECK(resources.separate_samplers.size() == 2);
	CHECK(resources.uniform_buffers.empty());

	const std::string glsl = GL::spirvToGlsl(result.words);
	CAPTURE(glsl);
	CHECK(glsl.find("layout(binding = 0) uniform sampler2D tex_2;") != std::string::npos);
	CHECK(glsl.find("layout(binding = 1) uniform sampler2D tex_5;") != std::string::npos);
	CHECK(glsl.find("inUv1") == std::string::npos);
}

TEST_CASE("Milestone (v): topologyHash ignores UniformParam defaults",
		"[spirv][graph][codegen][milestone-v]")
{
	Graph a = pbrSurfaceGraph(false);
	Graph b = pbrSurfaceGraph(false);
	// Change UniformParam default values on node 14 (index 0 stays 0.0f).
	for (Node& n : b.nodes) {
		if (n.id == 14) {
			n.parameters = {0.0f, 0.9f, 0.1f, 0.25f, 0.8f};
		}
	}
	CHECK(Spirv::Graph::computeTopologyHash(a) == Spirv::Graph::computeTopologyHash(b));

	Spirv::Graph::CodeGenOptions shifted;
	shifted.firstTextureSlot = 2;
	CHECK(Spirv::Graph::computeTopologyHash(a) != Spirv::Graph::computeTopologyHash(a, shifted));
	CHECK(Spirv::Graph::computeTopologyHash(a) !=
			Spirv::Graph::computeTopologyHash(pbrSurfaceGraph(true)));
}

TEST_CASE("Milestone (v): SurfaceOutput 4-MRT PBR graph with and without alphaCutoff",
		"[spirv][graph][codegen][milestone-v]")
{
	SECTION("opaque keeps EarlyFragmentTests")
	{
		const auto result = Spirv::Graph::generate(pbrSurfaceGraph(false));
		INFO("diagnostic: " << result.diagnostic);
		REQUIRE(result.ok);
		INFO("spirv-val:\n" << validateSpirv(result.words));
		CHECK(validateSpirv(result.words).empty());

		CHECK(result.layout.outputAttachmentCount == 4);
		CHECK(result.layout.usesEarlyFragmentTests);
		CHECK(result.layout.usesFrameUniforms);
		CHECK(result.layout.textures.size() == 2);
		CHECK(result.layout.uniforms.size() == 1);
		CHECK(result.layout.materialUniformBytes == 16);

		spirv_cross::Compiler compiler(result.words);
		const auto resources = compiler.get_shader_resources();
		CHECK(resources.stage_outputs.size() == 4);
		CHECK(resources.uniform_buffers.size() == 2);

		const std::string glsl = GL::spirvToGlsl(result.words);
		CAPTURE(glsl);
		CHECK(glsl.find("discard") == std::string::npos);
	}
	SECTION("alpha cutoff emits structured OpKill and omits EarlyFragmentTests")
	{
		const auto result = Spirv::Graph::generate(pbrSurfaceGraph(true));
		INFO("diagnostic: " << result.diagnostic);
		REQUIRE(result.ok);
		INFO("spirv-val:\n" << validateSpirv(result.words));
		CHECK(validateSpirv(result.words).empty());

		CHECK(result.layout.outputAttachmentCount == 4);
		CHECK_FALSE(result.layout.usesEarlyFragmentTests);

		const std::string glsl = GL::spirvToGlsl(result.words);
		CAPTURE(glsl);
		CHECK(glsl.find("discard") != std::string::npos);
	}
}

TEST_CASE("Milestone (v): nested composite node groups round-trip, flatten and compile",
		"[spirv][graph][codegen][milestone-v]")
{
	const Graph original = nestedGroupGraph();
	REQUIRE(Spirv::Graph::validateGraph(original).empty());

	const std::string json = Sandbox::SpirvGraphJson::toJson(original);
	CAPTURE(json);
	CHECK(json.find("\"groups\"") != std::string::npos);
	CHECK(json.find("\"groupName\": \"InnerBoost\"") != std::string::npos);

	std::string error;
	const auto parsed = Sandbox::SpirvGraphJson::fromJson(json, &error);
	INFO("parse failed: " << error);
	REQUIRE(parsed.has_value());
	CHECK(*parsed == original);
	CHECK(Sandbox::SpirvGraphJson::toJson(*parsed) == json);

	Graph flat;
	std::string flatErr;
	REQUIRE(Spirv::Graph::flattenGraph(*parsed, flat, &flatErr));
	INFO("flatten error: " << flatErr);
	CHECK(flat.groups.empty());
	CHECK(std::none_of(flat.nodes.begin(), flat.nodes.end(), [](const Node& n) {
		return n.kind == NodeKind::GroupInput || n.kind == NodeKind::GroupOutput ||
				n.kind == NodeKind::GroupInstance;
	}));

	const auto result = Spirv::Graph::generate(*parsed);
	INFO("diagnostic: " << result.diagnostic);
	REQUIRE(result.ok);
	INFO("spirv-val:\n" << validateSpirv(result.words));
	CHECK(validateSpirv(result.words).empty());
	CHECK(result.layout.uniforms.size() == 1);
	CHECK(result.layout.materialUniformBytes == 16);

	const std::string glsl = GL::spirvToGlsl(result.words);
	CAPTURE(glsl);
	CHECK(glsl.find("out vec4") != std::string::npos);
}
