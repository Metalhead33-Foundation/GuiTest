/**
 * @file SpirvGraphTests.cpp
 * @brief Milestones (iv)-(v) of `docs/graphics/SPIRV_ASM.md`: model, JSON, composite
 *        groups, flattening, dead-node pruning and Vulkan 1.0 SPIR-V code generation.
 */
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteGraphMaterial.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <SpirvAsm/Graph/BuiltinGroups.hpp>
#include <SpirvAsm/Graph/CodeGen.hpp>
#include <SpirvAsm/Graph/Graph.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <SpirvGraphJson.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_cross.hpp>
#include <algorithm>
#include <span>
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
		Spirv::Graph::PortType::TextureCube, Spirv::Graph::PortType::Texture2DArray,
		Spirv::Graph::PortType::StorageBuffer,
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

namespace {

class GraphRecordingDevice final : public Kld::Device {
public:
	GraphRecordingDevice()
	{
		capabilities_.version = Kld::KaldiHalVersion1_0;
		capabilities_.clipSpaceYAxis = Kld::ClipSpaceYAxis::Down;
	}
	const Kld::HalCapabilities& capabilities() const override { return capabilities_; }
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> ops) override
	{
		recorded.insert(recorded.end(), ops.begin(), ops.end());
		return Kld::HalOk;
	}
	std::vector<Kld::GfxOp> recorded;

private:
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

Graph lambertVertexGraph(bool withDisplacement = false)
{
	Graph graph;
	graph.nodes = {
		makeNode(1, NodeKind::VertexOutput),
		makeNode(2, NodeKind::VertexInput),
		makeNode(3, NodeKind::VertexTransform),
		makeNode(4, NodeKind::Mat4MulPoint),
		makeNode(5, NodeKind::Mat4MulPoint),
		makeNode(6, NodeKind::Mat4MulDirection),
		makeNode(7, NodeKind::Mat4MulDirection),
		makeNode(8, NodeKind::SeparateVec4),
		makeNode(9, NodeKind::CombineVec3),
		makeNode(10, NodeKind::CombineVec4),
		makeNode(11, NodeKind::Multiply),
		makeNode(12, NodeKind::Mat4MulVec4),
		makeNode(13, NodeKind::CombineVec4),
		makeNode(14, NodeKind::SeparateVec3),
	};
	graph.links = {
		// model * position -> worldPos
		Link{3, 1, 4, 0},
		Link{2, 0, 4, 1},
		// viewProjection * vec4(worldPos, 1.0) -> clipPosition
		Link{4, 0, 14, 0},
		Link{14, 0, 13, 0},
		Link{14, 1, 13, 1},
		Link{14, 2, 13, 2},
		Link{3, 0, 12, 0},
		Link{13, 0, 12, 1},
		Link{12, 0, 1, 0}, // clipPosition
		Link{4, 0, 1, 3},  // worldPosition
		// model * normal -> outNormal
		Link{3, 1, 6, 0},
		Link{2, 1, 6, 1},
		Link{6, 0, 1, 1},
		// colour * tint -> outColour
		Link{2, 3, 11, 0},
		Link{3, 2, 11, 1},
		Link{11, 0, 1, 2},
		// uv0, uv1, objectPosition
		Link{2, 4, 1, 4},
		Link{2, 5, 1, 6},
		Link{2, 0, 1, 7},
		// tangent
		Link{2, 2, 8, 0},
		Link{8, 0, 9, 0},
		Link{8, 1, 9, 1},
		Link{8, 2, 9, 2},
		Link{3, 1, 7, 0},
		Link{9, 0, 7, 1},
		Link{2, 2, 10, 0}, // keep type happy via SeparateVec3 below
	};
	// Replace dummy tangent link with proper transformed xyz + original w.
	graph.links.pop_back();
	graph.nodes.push_back(makeNode(15, NodeKind::SeparateVec3));
	graph.links.push_back(Link{7, 0, 15, 0});
	graph.links.push_back(Link{15, 0, 10, 0});
	graph.links.push_back(Link{15, 1, 10, 1});
	graph.links.push_back(Link{15, 2, 10, 2});
	graph.links.push_back(Link{8, 3, 10, 3});
	graph.links.push_back(Link{10, 0, 1, 5}); // tangent

	if (withDisplacement) {
		graph.nodes.push_back(makeNode(16, NodeKind::TextureInput, {0.0f}));
		graph.nodes.push_back(makeNode(17, NodeKind::TextureSample));
		graph.nodes.push_back(makeNode(18, NodeKind::SeparateColour));
		graph.nodes.push_back(makeNode(19, NodeKind::Vec3Scale));
		graph.nodes.push_back(makeNode(20, NodeKind::Vec3Add));
		// Sample displacement texture at uv0 and offset position along normal.
		graph.links.push_back(Link{16, 0, 17, 0});
		graph.links.push_back(Link{2, 4, 17, 1});
		graph.links.push_back(Link{17, 0, 18, 0});
		graph.links.push_back(Link{2, 1, 19, 0});
		graph.links.push_back(Link{18, 0, 19, 1});
		graph.links.push_back(Link{2, 0, 20, 0});
		graph.links.push_back(Link{19, 0, 20, 1});
		// Rewire Mat4MulPoint (node 4) to consume displaced position.
		for (Link& l : graph.links) {
			if (l.toNode == 4 && l.toPort == 1) {
				l.fromNode = 20;
				l.fromPort = 0;
			}
		}
	}
	return graph;
}

Lotte::Gfx::MeshData makeCanonicalTriangle()
{
	using Lotte::Gfx::VertexChannel;
	const Lotte::Gfx::VertexLayout layout = Lotte::Gfx::VertexLayoutBuilder{}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
	Lotte::Gfx::MeshData mesh{layout};
	const float pos[3][3]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
	const float norm[3]{0, 0, 1};
	const float tan[4]{1, 0, 0, 1};
	const float col[4]{1, 1, 1, 1};
	const float uv[2]{0, 0};
	for (int i = 0; i < 3; ++i) {
		const std::uint32_t idx = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Position, pos[i]));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Normal, norm));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Tangent, tan));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::Colour0, col));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::TexCoord0, uv));
		REQUIRE(mesh.setVertexChannel(idx, VertexChannel::TexCoord1, uv));
	}
	mesh.openSubmesh();
	const std::uint32_t indices[3]{0, 1, 2};
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

} // namespace

TEST_CASE("Stage::Vertex graphs lower to valid Vulkan 1.0 SPIR-V", "[spirv][graph][vertex]")
{
	Spirv::Graph::CodeGenOptions opts;
	opts.stage = Spirv::Graph::Stage::Vertex;

	SECTION("MVP and lambert.vert-compatible varyings")
	{
		const Graph vg = lambertVertexGraph(false);
		REQUIRE(Spirv::Graph::validateGraph(vg).empty());

		const auto result = Spirv::Graph::generate(vg, opts);
		INFO("diagnostic: " << result.diagnostic);
		REQUIRE(result.ok);
		INFO("spirv-val:\n" << validateSpirv(result.words));
		CHECK(validateSpirv(result.words).empty());

		CHECK(result.layout.stage == Spirv::Graph::Stage::Vertex);
		CHECK(result.layout.outputAttachmentCount == 0);
		CHECK_FALSE(result.layout.usesEarlyFragmentTests);
		CHECK(result.layout.usesVertexFrameUniforms);
		CHECK(result.layout.usesVertexObjectUniforms);
		CHECK(result.layout.stageInputLocations == std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5});
		CHECK(result.layout.stageOutputLocations == std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5, 6});

		spirv_cross::Compiler compiler(result.words);
		const auto resources = compiler.get_shader_resources();
		CHECK(resources.stage_inputs.size() == 6);
		CHECK(resources.stage_outputs.size() == 7);
		CHECK(resources.uniform_buffers.size() == 2);

		const std::string glsl = GL::spirvToGlsl(result.words);
		CAPTURE(glsl);
		CHECK(glsl.find("gl_Position") != std::string::npos);
	}
	SECTION("texture displacement uses explicit LOD")
	{
		const Graph vg = lambertVertexGraph(true);
		REQUIRE(Spirv::Graph::validateGraph(vg).empty());

		const auto result = Spirv::Graph::generate(vg, opts);
		INFO("diagnostic: " << result.diagnostic);
		REQUIRE(result.ok);
		INFO("spirv-val:\n" << validateSpirv(result.words));
		CHECK(validateSpirv(result.words).empty());
		CHECK(result.layout.textures.size() == 1);

		const std::string glsl = GL::spirvToGlsl(result.words);
		CAPTURE(glsl);
		CHECK(glsl.find("textureLod") != std::string::npos);
	}
	SECTION("stage mismatches are rejected cleanly")
	{
		CHECK_FALSE(Spirv::Graph::generate(lambertVertexGraph(false)).ok);
		CHECK_FALSE(Spirv::Graph::generate(threeNodeGraph(), opts).ok);
		CHECK_FALSE(Spirv::Graph::generate(pbrSurfaceGraph(false), opts).ok);

		Graph badFragTexCoord;
		badFragTexCoord.nodes = {makeNode(1, NodeKind::VertexOutput), makeNode(2, NodeKind::TexCoord)};
		badFragTexCoord.links = {Link{2, 0, 1, 4}}; // live link so dead-node pruning keeps it
		CHECK_FALSE(Spirv::Graph::generate(badFragTexCoord, opts).ok);

		Graph badFragGeometry;
		badFragGeometry.nodes = {makeNode(1, NodeKind::VertexOutput), makeNode(2, NodeKind::Geometry)};
		badFragGeometry.links = {Link{2, 1, 1, 1}}; // live link so dead-node pruning keeps it
		CHECK_FALSE(Spirv::Graph::generate(badFragGeometry, opts).ok);
	}
}

TEST_CASE("Lotte GraphMaterialCache, bindings and DeferredPass integration",
		"[spirv][graph][lotte]")
{
	using namespace Lotte::Gfx;

	Graph pbrA = pbrSurfaceGraph(false);
	// Add unreachable texture + uniform to prove tight binding synthesis strips them.
	pbrA.nodes.push_back(makeNode(90, NodeKind::TextureInput, {42.0f}));
	pbrA.nodes.push_back(makeNode(91, NodeKind::UniformParam, {9.0f, 1.0f, 2.0f, 3.0f, 4.0f}));

	Graph pbrB = pbrA;
	for (Node& n : pbrB.nodes) {
		if (n.id == 14) {
			n.parameters = {0.0f, 0.8f, 0.2f, 0.7f, 0.3f};
		}
	}

	GraphMaterialCache cache;
	const auto compiledA = cache.compile(pbrA);
	INFO("diagA: " << compiledA->diagnostic);
	REQUIRE(compiledA->ok());
	const auto compiledB = cache.compile(pbrB);
	REQUIRE(compiledB->ok());
	CHECK(compiledA == compiledB);
	CHECK(compiledA->topologyHash == compiledB->topologyHash);
	CHECK(cache.compileCount() == 1);
	CHECK(cache.size() == 1);

	// Tight binding layout: 2 live textures/samplers, UBOs b0, b1, b2, b4.
	const Kld::PipelineBindingLayout* binding = compiledA->bindings.layout();
	REQUIRE(binding != nullptr);
	CHECK(binding->sampledTextureCount == 2);
	CHECK(binding->samplerCount == 2);
	CHECK(binding->uniformBufferCount == 4);

	GraphMaterialInstance instance;
	instance.compiled = compiledA;
	instance.uniformOverrides[0u] = glm::fvec4(0.95f, 0.15f, 0.8f, 0.4f);
	instance.timeSeconds = 2.5f;
	const auto packed = instance.packMaterialUniforms();
	REQUIRE(packed.size() == 1);
	CHECK(packed[0].x == 0.95f);
	CHECK(packed[0].y == 0.15f);

	GraphRecordingDevice device;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands, &device);
	MaterialPipelineCache pipeCache;

	const Kld::HandleId pipeA = cache.acquirePipeline(
		factory, pipeCache, *compiledA, instance.renderState, Kld::FrontFace::CounterClockwise);
	const Kld::HandleId pipeB = cache.acquirePipeline(
		factory, pipeCache, *compiledB, instance.renderState, Kld::FrontFace::CounterClockwise);
	CHECK(pipeA == pipeB);
	CHECK(pipeCache.size() == 1);

	DeferredPass deferred = DeferredPass::create(factory, 16u, 16u);
	REQUIRE(deferred.isValid());
	const Lotte::Gfx::MeshData meshData = makeCanonicalTriangle();
	const UploadedMesh uploaded = uploadMesh(commands, meshData);
	Camera camera;
	camera.setPerspective(1.0f, 1.0f, 0.1f, 100.0f);

	SECTION("fragment-only graph material paired with lambert.vert")
	{
		DeferredDraw draw;
		draw.mesh = uploaded.view(meshData);
		draw.range = MeshDrawRange{0u, uploaded.indexCount(), 0u, 1u};
		draw.graphMaterial = &instance;
		draw.pipelineCache = &pipeCache;
		deferred.recordGeometry({&draw, 1}, camera);
		factory.submit();

		bool sawPipe = false;
		bool sawMatUbo = false;
		bool sawTimeUbo = false;
		bool sawObjUbo = false;
		bool sawDraw = false;
		std::size_t texBinds = 0;
		std::size_t smpBinds = 0;
		for (const auto& op : device.recorded) {
			if (op.opcode == Kld::Opcode::BindPipeline && op.opt.opBindPipeline.id == pipeA) {
				sawPipe = true;
			} else if (op.opcode == Kld::Opcode::BindTexture) {
				++texBinds;
			} else if (op.opcode == Kld::Opcode::BindSampler) {
				++smpBinds;
			} else if (op.opcode == Kld::Opcode::BindUniformBuffer) {
				if (op.opt.opBindUniformBuffer.slot == 1u) sawMatUbo = true;
				if (op.opt.opBindUniformBuffer.slot == 2u) sawTimeUbo = true;
				if (op.opt.opBindUniformBuffer.slot == 4u) sawObjUbo = true;
			} else if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
				sawDraw = true;
			}
		}
		CHECK(sawPipe);
		CHECK(texBinds == 2);
		CHECK(smpBinds == 3); // 1 pass default sampler + 2 live graph samplers
		CHECK(sawMatUbo);
		CHECK(sawTimeUbo);
		CHECK(sawObjUbo);
		CHECK(sawDraw);
	}
	SECTION("pure node-graph vertex and fragment pair")
	{
		const Graph vg = lambertVertexGraph(false);
		const auto compiledPair = cache.compile(pbrA, &vg);
		INFO("pair diag: " << compiledPair->diagnostic);
		REQUIRE(compiledPair->ok());
		REQUIRE(compiledPair->vertexLayout.has_value());
		CHECK(compiledPair->bindings.layout()->uniformBufferCount == 4);

		GraphMaterialInstance pairInst;
		pairInst.compiled = compiledPair;
		pairInst.timeSeconds = 1.0f;

		DeferredDraw draw;
		draw.mesh = uploaded.view(meshData);
		draw.range = MeshDrawRange{0u, uploaded.indexCount(), 0u, 1u};
		draw.graphMaterial = &pairInst;
		draw.pipelineCache = &pipeCache;
		deferred.recordGeometry({&draw, 1}, camera);
		factory.submit();

		bool sawDraw = false;
		bool sawMatUbo = false;
		for (const auto& op : device.recorded) {
			if (op.opcode == Kld::Opcode::BindUniformBuffer &&
					op.opt.opBindUniformBuffer.slot == 1u) {
				sawMatUbo = true;
			}
			if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
				sawDraw = true;
			}
		}
		CHECK(sawMatUbo);
		CHECK(sawDraw);
	}
}

TEST_CASE("Builtin composite groups validate, round-trip JSON, flatten and compile",
		"[spirv][graph][builtins]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	const auto groups = Builtins::allBuiltinGroups();
	REQUIRE(groups.size() == 51);

	Graph holder;
	Builtins::installBuiltinGroups(holder);
	holder.nodes = {makeNode(1, NodeKind::Output)};
	REQUIRE(Spirv::Graph::validateGraph(holder).empty());

	// Idempotent install.
	const std::size_t before = holder.groups.size();
	Builtins::installBuiltinGroups(holder);
	CHECK(holder.groups.size() == before);

	// Full JSON round-trip of all 14 builtin groups.
	const std::string json = Sandbox::SpirvGraphJson::toJson(holder);
	std::string error;
	const auto parsed = Sandbox::SpirvGraphJson::fromJson(json, &error);
	INFO("parse failed: " << error);
	REQUIRE(parsed.has_value());
	CHECK(*parsed == holder);

	SECTION("standalone helper groups compile to valid Vulkan 1.0 SPIR-V")
	{
		Graph helper;
		Builtins::installBuiltinGroups(helper);
		helper.nodes = {
			makeNode(1, NodeKind::Output),
			makeNode(2, NodeKind::Geometry),
			makeNode(3, NodeKind::ScreenPosition),
			makeNode(4, NodeKind::ConstantFloat, {0.5f}),
			makeNode(5, NodeKind::ConstantFloat, {3.0f}),
			makeNode(6, NodeKind::GroupInstance, {}, "Lotte.Pbr.BlendDetailNormalRnm"),
			makeNode(7, NodeKind::GroupInstance, {}, "Lotte.Pbr.HorizonFade"),
			makeNode(8, NodeKind::GroupInstance, {}, "Lotte.Pbr.SpecularOcclusion"),
			makeNode(9, NodeKind::GroupInstance, {}, "Lotte.Noise.InterleavedGradient"),
			makeNode(10, NodeKind::GroupInstance, {}, "Lotte.Forward.DistanceFog"),
			makeNode(11, NodeKind::ConstantVec3, {0.2f, 0.3f, 0.4f}),
			makeNode(12, NodeKind::ConstantFloat, {0.05f}),
			makeNode(13, NodeKind::ConstantFloat, {10.0f}),
			makeNode(14, NodeKind::SeparateVec3),
			makeNode(15, NodeKind::CombineColour),
		};
		helper.links = {
			Link{2, 1, 6, 0}, Link{2, 1, 6, 1}, Link{4, 0, 6, 2}, // BlendDetailNormalRnm
			Link{6, 0, 7, 0}, Link{2, 1, 7, 1},                   // HorizonFade
			Link{7, 0, 8, 0}, Link{4, 0, 8, 1}, Link{4, 0, 8, 2}, // SpecularOcclusion
			Link{3, 0, 9, 0}, Link{5, 0, 9, 1},                   // InterleavedGradient
			Link{6, 0, 10, 0}, Link{11, 0, 10, 1}, Link{12, 0, 10, 2}, Link{13, 0, 10, 3},
			Link{10, 0, 14, 0},
			Link{14, 0, 15, 0}, Link{14, 1, 15, 1}, Link{14, 2, 15, 2},
			Link{9, 0, 15, 3},
			Link{15, 0, 1, 0},
		};
		const auto res = Spirv::Graph::generate(helper);
		INFO("diagnostic: " << res.diagnostic);
		REQUIRE(res.ok);
		INFO("spirv-val:\n" << validateSpirv(res.words));
		CHECK(validateSpirv(res.words).empty());
		CHECK(GL::spirvToGlsl(res.words).find("gl_FragCoord") != std::string::npos);
	}

	SECTION("ScreenPosition and derivatives work in Fragment and are rejected in Vertex")
	{
		Graph deriv;
		deriv.nodes = {
			makeNode(1, NodeKind::Output),
			makeNode(2, NodeKind::Geometry),
			makeNode(3, NodeKind::DdxVec3),
			makeNode(4, NodeKind::DdyVec3),
			makeNode(5, NodeKind::Vec3Add),
			makeNode(6, NodeKind::SeparateVec3),
			makeNode(7, NodeKind::CombineColour),
			makeNode(8, NodeKind::ScreenPosition),
		};
		deriv.links = {
			Link{2, 0, 3, 0}, Link{2, 0, 4, 0},
			Link{3, 0, 5, 0}, Link{4, 0, 5, 1},
			Link{5, 0, 6, 0},
			Link{6, 0, 7, 0}, Link{6, 1, 7, 1}, Link{6, 2, 7, 2},
			Link{8, 1, 7, 3},
			Link{7, 0, 1, 0},
		};
		const auto res = Spirv::Graph::generate(deriv);
		INFO("diagnostic: " << res.diagnostic);
		REQUIRE(res.ok);
		INFO("spirv-val:\n" << validateSpirv(res.words));
		CHECK(validateSpirv(res.words).empty());
		const std::string glsl = GL::spirvToGlsl(res.words);
		CHECK(glsl.find("dFdx") != std::string::npos);
		CHECK(glsl.find("dFdy") != std::string::npos);

		Spirv::Graph::CodeGenOptions vOpts;
		vOpts.stage = Spirv::Graph::Stage::Vertex;
		Graph badV;
		badV.nodes = {makeNode(1, NodeKind::VertexOutput), makeNode(2, NodeKind::Geometry),
			makeNode(3, NodeKind::DdxVec3), makeNode(4, NodeKind::ScreenPosition)};
		badV.links = {Link{2, 0, 3, 0}, Link{3, 0, 1, 1}};
		CHECK_FALSE(Spirv::Graph::generate(badV, vOpts).ok);
	}
}

TEST_CASE("lambert_core-equivalent node graph compiles across feature variants",
		"[spirv][graph][builtins]")
{
	namespace Builtins = Spirv::Graph::Builtins;

	Builtins::LambertCoreOptions fullOpts;
	const Graph fullOpaque = Builtins::buildLambertCoreGraph(fullOpts);
	REQUIRE(Spirv::Graph::validateGraph(fullOpaque).empty());

	const auto fullRes = Spirv::Graph::generate(fullOpaque);
	INFO("full diagnostic: " << fullRes.diagnostic);
	REQUIRE(fullRes.ok);
	INFO("full spirv-val:\n" << validateSpirv(fullRes.words));
	CHECK(validateSpirv(fullRes.words).empty());
	CHECK(fullRes.layout.outputAttachmentCount == 5);
	CHECK(fullRes.layout.usesEarlyFragmentTests);
	CHECK(fullRes.layout.usesForwardFrameUniforms);
	CHECK(fullRes.layout.textures.size() == 6);
	const std::string fullGlsl = GL::spirvToGlsl(fullRes.words);
	CAPTURE(fullGlsl);
	CHECK(fullGlsl.find("discard") == std::string::npos);

	// Compiles cleanly through Lotte::Gfx::GraphMaterialCache with tight binding layout.
	Lotte::Gfx::GraphMaterialCache cache;
	const auto compiled = cache.compile(fullOpaque);
	INFO("cache diag: " << compiled->diagnostic);
	REQUIRE(compiled->ok());
	CHECK(compiled->bindings.layout()->sampledTextureCount == 6);
	CHECK(compiled->bindings.layout()->samplerCount == 6);

	// Alpha-masked variant emits structured OpKill and omits EarlyFragmentTests.
	Builtins::LambertCoreOptions maskOpts = fullOpts;
	maskOpts.alphaMasked = true;
	const auto maskRes = Spirv::Graph::generate(Builtins::buildLambertCoreGraph(maskOpts));
	INFO("mask diagnostic: " << maskRes.diagnostic);
	REQUIRE(maskRes.ok);
	INFO("mask spirv-val:\n" << validateSpirv(maskRes.words));
	CHECK(validateSpirv(maskRes.words).empty());
	CHECK_FALSE(maskRes.layout.usesEarlyFragmentTests);
	CHECK(GL::spirvToGlsl(maskRes.words).find("discard") != std::string::npos);

	// Minimal variant strips disabled textures and emits strictly fewer SPIR-V words.
	Builtins::LambertCoreOptions minOpts;
	minOpts.useShadows = false;
	minOpts.useNormalMap = false;
	minOpts.useOcclusion = false;
	minOpts.useEmissive = false;
	minOpts.useFog = false;
	const auto minRes = Spirv::Graph::generate(Builtins::buildLambertCoreGraph(minOpts));
	INFO("min diagnostic: " << minRes.diagnostic);
	REQUIRE(minRes.ok);
	INFO("min spirv-val:\n" << validateSpirv(minRes.words));
	CHECK(validateSpirv(minRes.words).empty());
	CHECK(minRes.layout.textures.size() == 2);
	CHECK(minRes.words.size() < fullRes.words.size());
	CHECK_FALSE(GL::spirvToGlsl(minRes.words).empty());
}

TEST_CASE("IBL cubemap and Texture2DArray sampling validate, cross-compile and reflect",
		"[spirv][graph][ibl]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	Graph graph;
	Builtins::installBuiltinGroups(graph);
	graph.nodes = {
		makeNode(1, NodeKind::Output),
		makeNode(2, NodeKind::TextureCubeInput, {10.0f}),
		makeNode(3, NodeKind::Texture2DArrayInput, {11.0f}),
		makeNode(4, NodeKind::Texture2DArrayInput, {12.0f}),
		makeNode(5, NodeKind::TextureInput, {13.0f}),
		makeNode(6, NodeKind::FrameLighting),
		makeNode(7, NodeKind::Geometry),
		makeNode(8, NodeKind::ConstantVec3, {0.5f, 0.4f, 0.3f}),
		makeNode(9, NodeKind::ConstantFloat, {0.1f}),
		makeNode(10, NodeKind::ConstantFloat, {0.4f}),
		makeNode(11, NodeKind::ConstantVec3, {0.04f, 0.04f, 0.04f}),
		makeNode(12, NodeKind::ConstantVec3, {0.0f, 0.0f, 1.0f}),
		makeNode(13, NodeKind::GroupInstance, {}, "Lotte.Ibl.EvaluatePrefiltered"),
		makeNode(14, NodeKind::SeparateVec3),
		makeNode(15, NodeKind::CombineColour),
	};
	graph.links = {
		Link{2, 0, 13, 0}, Link{3, 0, 13, 1}, Link{4, 0, 13, 2}, Link{5, 0, 13, 3},
		Link{6, 9, 13, 4}, Link{8, 0, 13, 5}, Link{9, 0, 13, 6}, Link{10, 0, 13, 7},
		Link{11, 0, 13, 8}, Link{7, 1, 13, 9}, Link{7, 1, 13, 10}, Link{12, 0, 13, 11},
		Link{13, 0, 14, 0},
		Link{14, 0, 15, 0}, Link{14, 1, 15, 1}, Link{14, 2, 15, 2}, Link{13, 1, 15, 3},
		Link{15, 0, 1, 0},
	};
	REQUIRE(Spirv::Graph::validateGraph(graph).empty());
	const auto res = Spirv::Graph::generate(graph);
	INFO("diagnostic: " << res.diagnostic);
	REQUIRE(res.ok);
	INFO("spirv-val:\n" << validateSpirv(res.words));
	CHECK(validateSpirv(res.words).empty());
	REQUIRE(res.layout.textures.size() == 4);
	CHECK(res.layout.textures[0].resourceType == PortType::TextureCube);
	CHECK(res.layout.textures[1].resourceType == PortType::Texture2DArray);
	CHECK(res.layout.textures[2].resourceType == PortType::Texture2DArray);
	CHECK(res.layout.textures[3].resourceType == PortType::Texture2D);

	const std::string glsl = GL::spirvToGlsl(res.words);
	CHECK(glsl.find("samplerCube") != std::string::npos);
	CHECK(glsl.find("sampler2DArray") != std::string::npos);

	Lotte::Gfx::GraphMaterialCache cache;
	const auto compiled = cache.compile(graph);
	INFO("cache diag: " << compiled->diagnostic);
	REQUIRE(compiled->ok());
	REQUIRE(compiled->bindings.sampledTextures.size() == 4);
	CHECK(compiled->bindings.sampledTextures[0].type == Kld::TextureBindingType::TextureCube);
	CHECK(compiled->bindings.sampledTextures[1].type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(compiled->bindings.sampledTextures[2].type == Kld::TextureBindingType::ArrayTexture2D);
	CHECK(compiled->bindings.sampledTextures[3].type == Kld::TextureBindingType::Texture2D);
}

TEST_CASE("StorageBuffer and RepeatLoop validate, nest and emit Vulkan 1.0 SPIR-V",
		"[spirv][graph][loop]")
{
	SECTION("validation catches unknown loop body, bad signature and group cycle")
	{
		Graph badUnknown;
		badUnknown.nodes = {makeNode(1, NodeKind::Output),
			makeNode(2, NodeKind::RepeatLoop, {8.0f}, "MissingBody")};
		badUnknown.links = {Link{2, 0, 1, 0}};
		const auto p1 = Spirv::Graph::validateGraph(badUnknown);
		REQUIRE_FALSE(p1.empty());
		CHECK(p1.front().issue == GraphIssue::UnknownGroup);

		Graph badSig;
		CompositeNodeDef wrong;
		wrong.name = "WrongSig";
		wrong.inputs = {{"onlyFloat", PortType::Float}};
		wrong.outputs = {{"out", PortType::Float}};
		wrong.nodes = {makeNode(1, NodeKind::GroupInput), makeNode(2, NodeKind::GroupOutput)};
		wrong.links = {Link{1, 0, 2, 0}};
		badSig.groups = {wrong};
		badSig.nodes = {makeNode(1, NodeKind::Output),
			makeNode(2, NodeKind::RepeatLoop, {4.0f}, "WrongSig")};
		const auto p2 = Spirv::Graph::validateGraph(badSig);
		REQUIRE_FALSE(p2.empty());
		CHECK(p2.front().issue == GraphIssue::TypeMismatch);

		Graph cycle;
		CompositeNodeDef a;
		a.name = "LoopA";
		a.inputs = {{"i", PortType::Float}, {"s", PortType::Vec4}};
		a.outputs = {{"s", PortType::Vec4}};
		a.nodes = {makeNode(1, NodeKind::GroupInput),
			makeNode(2, NodeKind::RepeatLoop, {2.0f}, "LoopA"),
			makeNode(3, NodeKind::GroupOutput)};
		a.links = {Link{1, 0, 2, 0}, Link{1, 1, 2, 1}, Link{2, 0, 3, 0}};
		cycle.groups = {a};
		cycle.nodes = {makeNode(1, NodeKind::Output)};
		const auto p3 = Spirv::Graph::validateGraph(cycle);
		CHECK(std::any_of(p3.begin(), p3.end(),
				[](const auto& p) { return p.issue == GraphIssue::GroupCycle; }));
	}

	SECTION("nested RepeatLoop reading StorageBuffer compiles and validates")
	{
		Graph g;
		CompositeNodeDef inner;
		inner.name = "InnerStep";
		inner.inputs = {
			{"i", PortType::Float},
			{"state", PortType::Vec4},
			{"buf", PortType::StorageBuffer},
		};
		inner.outputs = {{"next", PortType::Vec4}};
		inner.nodes = {
			makeNode(1, NodeKind::GroupInput),
			makeNode(2, NodeKind::StorageBufferLoadVec4),
			makeNode(3, NodeKind::Add),
			makeNode(4, NodeKind::GroupOutput),
		};
		inner.links = {
			Link{1, 2, 2, 0}, Link{1, 0, 2, 1},
			Link{1, 1, 3, 0}, Link{2, 0, 3, 1},
			Link{3, 0, 4, 0},
		};

		CompositeNodeDef outer;
		outer.name = "OuterStep";
		outer.inputs = {
			{"j", PortType::Float},
			{"state", PortType::Vec4},
			{"buf", PortType::StorageBuffer},
			{"innerCount", PortType::Float},
		};
		outer.outputs = {{"next", PortType::Vec4}};
		outer.nodes = {
			makeNode(1, NodeKind::GroupInput),
			makeNode(2, NodeKind::RepeatLoop, {4.0f}, "InnerStep"),
			makeNode(3, NodeKind::GroupOutput),
		};
		outer.links = {
			Link{1, 3, 2, 0}, Link{1, 1, 2, 1}, Link{1, 2, 2, 2},
			Link{2, 0, 3, 0},
		};

		g.groups = {inner, outer};
		g.nodes = {
			makeNode(1, NodeKind::Output),
			makeNode(2, NodeKind::ConstantFloat, {2.0f}),
			makeNode(3, NodeKind::Constant, {0.0f, 0.0f, 0.0f, 1.0f}),
			makeNode(4, NodeKind::StorageBufferInput, {0.0f, 0.0f}),
			makeNode(5, NodeKind::ConstantFloat, {3.0f}),
			makeNode(6, NodeKind::RepeatLoop, {8.0f}, "OuterStep"),
		};
		g.links = {
			Link{2, 0, 6, 0}, Link{3, 0, 6, 1}, Link{4, 0, 6, 2}, Link{5, 0, 6, 3},
			Link{6, 0, 1, 0},
		};
		REQUIRE(Spirv::Graph::validateGraph(g).empty());
		const auto res = Spirv::Graph::generate(g);
		INFO("diagnostic: " << res.diagnostic);
		REQUIRE(res.ok);
		INFO("spirv-val:\n" << validateSpirv(res.words));
		CHECK(validateSpirv(res.words).empty());
		REQUIRE(res.layout.storageBuffers.size() == 1);
		CHECK(res.layout.storageBuffers[0].elementStride == 16);
		CHECK_FALSE(res.layout.storageBuffers[0].isUint);

		const std::string glsl = GL::spirvToGlsl(res.words);
		CAPTURE(glsl);
		CHECK(glsl.find("readonly buffer") != std::string::npos);
		CHECK((glsl.find("while") != std::string::npos || glsl.find("for") != std::string::npos));
	}
}

TEST_CASE("Full lambert_core graph with IBL and clustered punctual lights compiles",
		"[spirv][graph][builtins][ibl][loop]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	Builtins::LambertCoreOptions opts;
	opts.useIbl = true;
	opts.useClusteredLights = true;
	const Graph graph = Builtins::buildLambertCoreGraph(opts);
	const auto problems = Spirv::Graph::validateGraph(graph);
	REQUIRE(problems.empty());

	const auto res = Spirv::Graph::generate(graph);
	INFO("diagnostic: " << res.diagnostic);
	REQUIRE(res.ok);
	INFO("spirv-val:\n" << validateSpirv(res.words));
	CHECK(validateSpirv(res.words).empty());
	CHECK(res.layout.outputAttachmentCount == 5);
	CHECK(res.layout.textures.size() == 10);
	CHECK(res.layout.storageBuffers.size() == 3);

	const std::string glsl = GL::spirvToGlsl(res.words);
	CHECK(glsl.find("samplerCube") != std::string::npos);
	CHECK(glsl.find("sampler2DArray") != std::string::npos);
	CHECK(glsl.find("readonly buffer") != std::string::npos);

	Lotte::Gfx::GraphMaterialCache cache;
	const auto compiled = cache.compile(graph);
	INFO("cache diag: " << compiled->diagnostic);
	REQUIRE(compiled->ok());
	CHECK(compiled->bindings.layout()->sampledTextureCount == 10);
	CHECK(compiled->bindings.layout()->storageBufferCount == 3);
}

TEST_CASE("Standard shader node groups and new math/derivative nodes compile",
		"[spirv][graph][builtins][standard]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	Graph g;
	Builtins::installBuiltinGroups(g);
	g.nodes = {
		makeNode(1, NodeKind::Output),
		makeNode(2, NodeKind::TexCoord),
		makeNode(3, NodeKind::Geometry),
		makeNode(4, NodeKind::ConstantFloat, {0.25f}),
		makeNode(5, NodeKind::ConstantFloat, {0.5f}),
		makeNode(6, NodeKind::ConstantFloat, {1.0f}),
		makeNode(7, NodeKind::ConstantFloat, {0.0f}),
		makeNode(8, NodeKind::Constant, {0.8f, 0.2f, 0.1f, 1.0f}),
		makeNode(9, NodeKind::Constant, {0.1f, 0.6f, 0.9f, 1.0f}),
		makeNode(10, NodeKind::GroupInstance, {}, "Shader.Math.MapRange"),
		makeNode(11, NodeKind::GroupInstance, {}, "Shader.Color.Invert"),
		makeNode(12, NodeKind::GroupInstance, {}, "Shader.Color.BrightContrast"),
		makeNode(13, NodeKind::GroupInstance, {}, "Shader.Color.Gamma"),
		makeNode(14, NodeKind::GroupInstance, {}, "Shader.Color.HueSaturationValue"),
		makeNode(15, NodeKind::GroupInstance, {}, "Shader.Color.Ramp3"),
		makeNode(16, NodeKind::GroupInstance, {}, "Shader.Input.LayerWeight"),
		makeNode(17, NodeKind::GroupInstance, {}, "Shader.Texture.Gradient"),
		makeNode(18, NodeKind::GroupInstance, {}, "Shader.Texture.Wave"),
		makeNode(19, NodeKind::GroupInstance, {}, "Shader.Texture.Brick"),
		makeNode(20, NodeKind::GroupInstance, {}, "Shader.Vector.Bump"),
		makeNode(21, NodeKind::GroupInstance, {}, "Shader.Vector.RotateZ"),
		makeNode(22, NodeKind::GroupInstance, {}, "Lotte.Pbr.RefractionDirection"),
		makeNode(23, NodeKind::FloatAtan2),
		makeNode(24, NodeKind::FloatMod),
		makeNode(25, NodeKind::SeparateVec2),
		makeNode(26, NodeKind::Add),
		makeNode(27, NodeKind::Mix),
		makeNode(28, NodeKind::DdxFloat),
		makeNode(29, NodeKind::DdyFloat),
	};
	g.links = {
		Link{2, 0, 25, 0},
		Link{25, 0, 23, 0}, Link{25, 1, 23, 1}, // FloatAtan2
		Link{23, 0, 24, 0}, Link{6, 0, 24, 1},   // FloatMod
		Link{24, 0, 10, 0}, Link{7, 0, 10, 1}, Link{6, 0, 10, 2},
		Link{7, 0, 10, 3}, Link{6, 0, 10, 4}, Link{6, 0, 10, 5}, // MapRange
		Link{8, 0, 11, 0}, Link{10, 0, 11, 1},                   // InvertColor
		Link{11, 0, 12, 0}, Link{4, 0, 12, 1}, Link{4, 0, 12, 2}, // BrightContrast
		Link{12, 0, 13, 0}, Link{5, 0, 13, 1},                    // Gamma
		Link{13, 0, 14, 0}, Link{4, 0, 14, 1}, Link{6, 0, 14, 2},
		Link{6, 0, 14, 3}, Link{5, 0, 14, 4},                     // HSV
		Link{2, 0, 17, 0},                                        // Gradient
		Link{2, 0, 18, 0}, Link{6, 0, 18, 1}, Link{4, 0, 18, 2}, Link{7, 0, 18, 3}, // Wave
		Link{17, 0, 15, 0}, Link{5, 0, 15, 1}, Link{8, 0, 15, 2},
		Link{14, 0, 15, 3}, Link{9, 0, 15, 4},                    // ColorRamp3
		Link{2, 0, 19, 0}, Link{6, 0, 19, 1}, Link{4, 0, 19, 2},
		Link{15, 0, 19, 3}, Link{9, 0, 19, 4},                    // Brick
		Link{18, 0, 28, 0}, Link{28, 0, 29, 0},                   // DdxFloat / DdyFloat
		Link{18, 0, 20, 0}, Link{3, 0, 20, 1}, Link{3, 1, 20, 2},
		Link{5, 0, 20, 3}, Link{4, 0, 20, 4},                     // Bump
		Link{20, 0, 21, 0}, Link{29, 0, 21, 1},                   // VectorRotateZ
		Link{21, 0, 22, 0}, Link{3, 1, 22, 1}, Link{6, 0, 22, 2}, // RefractionDirection
		Link{5, 0, 16, 0}, Link{22, 0, 16, 1}, Link{3, 1, 16, 2}, // LayerWeight
		Link{19, 0, 26, 0}, Link{14, 0, 26, 1},
		Link{26, 0, 27, 0}, Link{8, 0, 27, 1}, Link{16, 0, 27, 2},
		Link{27, 0, 1, 0},
	};
	REQUIRE(Spirv::Graph::validateGraph(g).empty());
	const auto res = Spirv::Graph::generate(g);
	INFO("diagnostic: " << res.diagnostic);
	REQUIRE(res.ok);
	INFO("spirv-val:\n" << validateSpirv(res.words));
	CHECK(validateSpirv(res.words).empty());
	const std::string glsl = GL::spirvToGlsl(res.words);
	CHECK(glsl.find("refract") != std::string::npos);
	CHECK(glsl.find("dFdx") != std::string::npos);
	CHECK(glsl.find("dFdy") != std::string::npos);
}

TEST_CASE("Assembled Core-PBR node graph matches [shading] constants and beats lambert_core_opaque",
		"[shading][spirv][graph]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	using namespace Lotte::Gfx;

	const auto containsNear = [](const std::string& glsl, double value, double tol = 1e-4) {
		std::size_t i = 0;
		while (i < glsl.size()) {
			const char c = glsl[i];
			if ((c >= '0' && c <= '9') || c == '.') {
				char* end = nullptr;
				const double parsed = std::strtod(glsl.c_str() + i, &end);
				if (end != glsl.c_str() + i) {
					if (std::abs(parsed - value) <= tol) {
						return true;
					}
					i = static_cast<std::size_t>(end - glsl.c_str());
					continue;
				}
			}
			++i;
		}
		return false;
	};

	// Cascaded shadow + normal + AO Core-PBR archetype.
	Builtins::LambertCoreOptions opts;
	opts.useShadows = true;
	opts.useCascadedShadows = true;
	opts.useNormalMap = true;
	opts.useOcclusion = true;
	opts.useEmissive = false;
	opts.useFog = false;
	opts.useIbl = false;
	opts.useClusteredLights = false;
	const Graph coreGraph = Builtins::buildLambertCoreGraph(opts);
	REQUIRE(Spirv::Graph::validateGraph(coreGraph).empty());
	const auto coreRes = Spirv::Graph::generate(coreGraph);
	INFO("diagnostic: " << coreRes.diagnostic);
	REQUIRE(coreRes.ok);
	INFO("spirv-val:\n" << validateSpirv(coreRes.words));
	CHECK(validateSpirv(coreRes.words).empty());

	const std::string glsl = GL::spirvToGlsl(coreRes.words);
	CHECK(containsNear(glsl, Lotte::Material::kPiInverse, 1e-4));
	CHECK(containsNear(glsl, Lotte::Material::kDielectricF0, 1e-4));
	CHECK(containsNear(glsl, Lotte::Material::kMinRoughness, 1e-4));
	// Safe normalization is emitted via guarded `dot(...)` + `sqrt`/`inversesqrt` (NaN-safe).
	CHECK((glsl.find("normalize(") != std::string::npos
		|| (glsl.find("dot(") != std::string::npos && glsl.find("sqrt(") != std::string::npos)));
	CHECK(glsl.find("sqrt(") != std::string::npos);
	CHECK(glsl.find("shadowParameters") != std::string::npos);
	CHECK(glsl.find("lightViewProjection") != std::string::npos);
	CHECK(glsl.find("shadowAtlas") != std::string::npos);
	CHECK(glsl.find("dFdx(") != std::string::npos);

	// Minimal opaque Core-PBR archetype must be strictly smaller and bind fewer textures than
	// the monolithic embedded `lambert_core_opaque.frag`.
	Builtins::LambertCoreOptions minOpts;
	minOpts.useShadows = true;
	minOpts.useCascadedShadows = true;
	minOpts.useNormalMap = true;
	minOpts.useOcclusion = false;
	minOpts.useEmissive = false;
	minOpts.useFog = false;
	minOpts.useIbl = false;
	minOpts.useClusteredLights = false;
	const auto minRes = Spirv::Graph::generate(Builtins::buildLambertCoreGraph(minOpts));
	REQUIRE(minRes.ok);
	CHECK(validateSpirv(minRes.words).empty());

	const EmbeddedShader& baseline = embeddedShader("lambert_core_opaque.frag");
	CHECK(minRes.words.size() < baseline.wordCount);
	CHECK(minRes.layout.textures.size() == 4u); // shadow + base + mr + normal
	CHECK(minRes.layout.textures.size() < 27u);
}

TEST_CASE("G-buffer builder, instanced layout and ForwardPass::recordGraphBatch work cleanly",
		"[spirv][graph][lotte][forward]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	using namespace Lotte::Gfx;

	// Minimal 4-MRT SurfaceOutput G-buffer graph.
	Builtins::GbufferGraphOptions gbOpts;
	gbOpts.useOcclusion = false;
	gbOpts.useEmissive = false;
	const Graph gbGraph = Builtins::buildGbufferSurfaceGraph(gbOpts);
	REQUIRE(Spirv::Graph::validateGraph(gbGraph).empty());
	const auto gbRes = Spirv::Graph::generate(gbGraph);
	REQUIRE(gbRes.ok);
	CHECK(validateSpirv(gbRes.words).empty());
	CHECK(gbRes.layout.outputAttachmentCount == 4u);
	CHECK(gbRes.layout.textures.size() == 3u); // base + mr + normal

	// Instanced compile keeps vertex SSBO slot 1 disjoint from fragment SSBO slots (2..4).
	Builtins::LambertCoreOptions instOpts;
	instOpts.useShadows = true;
	instOpts.useCascadedShadows = true;
	instOpts.useOcclusion = false;
	instOpts.useEmissive = false;
	instOpts.useFog = false;
	instOpts.useIbl = false;
	instOpts.useClusteredLights = true;
	GraphMaterialCache cache;
	const auto instCompiled = cache.compile(
		Builtins::buildLambertCoreGraph(instOpts), nullptr, nullptr, nullptr, true);
	INFO("inst diag: " << instCompiled->diagnostic);
	REQUIRE(instCompiled->ok());
	const auto* instLayout = instCompiled->bindings.layout();
	REQUIRE(instLayout != nullptr);
	CHECK(instLayout->storageBufferCount == 4u); // slot 1 (vertex) + slots 2,3,4 (fragment)
	bool sawVertexSlot1 = false;
	for (std::uint32_t i = 0; i < instLayout->storageBufferCount; ++i) {
		if (instLayout->storageBuffers[i].slot == 1u) {
			sawVertexSlot1 = true;
			CHECK(instLayout->storageBuffers[i].stages == Kld::ShaderStage::Vertex);
		} else {
			CHECK(instLayout->storageBuffers[i].slot >= 2u);
			CHECK(instLayout->storageBuffers[i].stages == Kld::ShaderStage::Fragment);
		}
	}
	CHECK(sawVertexSlot1);

	// ForwardPass::recordGraphBatch emits tight BindTexture/BindStorageBuffer/BindUniformBuffer ops.
	GraphRecordingDevice device;
	Lotte::CommandBuffer commands;
	ResourceFactory factory(commands, &device);
	RenderTargetDescription rtDesc;
	rtDesc.width = 64;
	rtDesc.height = 64;
	rtDesc.colorFormat = Kld::TextureFormat::RGBA16F;
	rtDesc.depth = true;
	rtDesc.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	RenderTarget target = RenderTarget::create(factory, rtDesc);

	const EmbeddedShader& vert = embeddedShader("lambert.vert");
	const EmbeddedShader& frag = embeddedShader("lambert_core_opaque.frag");
	const MeshData meshData = makeCanonicalTriangle();
	const auto attrs = meshData.vertexLayout().attributes();
	Pipeline fwdPipe(
		{ ShaderBinary(vert.stage, vert.wordSpan()),
		  ShaderBinary(frag.stage, frag.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
		meshData.vertexLayout().stride());
	ForwardPass pass = ForwardPass::create(factory, fwdPipe);
	MaterialPipelineCache pipeCache;

	Builtins::LambertCoreOptions minOpts;
	minOpts.useShadows = true;
	minOpts.useCascadedShadows = false;
	minOpts.useNormalMap = false;
	minOpts.useOcclusion = false;
	minOpts.useEmissive = false;
	minOpts.useFog = false;
	minOpts.useIbl = false;
	minOpts.useClusteredLights = false;
	const auto minCompiled = cache.compile(Builtins::buildLambertCoreGraph(minOpts));
	REQUIRE(minCompiled->ok());

	GraphMaterialInstance inst;
	inst.compiled = minCompiled;
	inst.uniformOverrides[0u] = glm::fvec4(0.0f, 0.5f, 1.0f, 0.5f);
	inst.uniformOverrides[1u] = glm::fvec4(1.0f, 0.8f, 0.6f, 1.0f);

	const UploadedMesh uploaded = uploadMesh(commands, meshData);

	ForwardPass::GraphBatchDraw draw;
	draw.mesh = uploaded.view(meshData);
	draw.range = MeshDrawRange{ 0u, uploaded.indexCount(), 0u, 1u };
	draw.pipelineCache = &pipeCache;
	draw.graphMaterial = &inst;

	device.recorded.clear();
	const std::array<Kld::HandleId, 3> shadows{ 0, 0, 0 };
	pass.recordGraphBatch(target, FrameUniforms{}, std::span(&draw, 1), shadows);
	factory.submit();

	std::size_t bindTexCount = 0;
	std::size_t drawCount = 0;
	for (const Kld::GfxOp& op : device.recorded) {
		if (op.opcode == Kld::Opcode::BindTexture) {
			++bindTexCount;
		} else if (op.opcode == Kld::Opcode::DrawIndexedTriangles) {
			++drawCount;
		}
	}
	CHECK(bindTexCount == 3u); // shadow + base + mr only
	CHECK(drawCount == 1u);
}

TEST_CASE("Specialized IBL modes and RectAreaLight emit minimal bindings and valid SPIR-V",
		"[spirv][graph][builtins][ibl]")
{
	namespace Builtins = Spirv::Graph::Builtins;

	// Prefiltered IBL emits only irradiance array (11), prefiltered array (12), BRDF LUT (13).
	Builtins::LambertCoreOptions prefOpts;
	prefOpts.useShadows = false;
	prefOpts.useNormalMap = false;
	prefOpts.useOcclusion = false;
	prefOpts.useEmissive = false;
	prefOpts.useFog = false;
	prefOpts.iblMode = Builtins::IblMode::Prefiltered;
	prefOpts.useAreaLight = true;
	const Graph prefGraph = Builtins::buildLambertCoreGraph(prefOpts);
	REQUIRE(Spirv::Graph::validateGraph(prefGraph).empty());
	const auto prefRes = Spirv::Graph::generate(prefGraph);
	INFO("pref diag: " << prefRes.diagnostic);
	REQUIRE(prefRes.ok);
	INFO("pref spirv-val:\n" << validateSpirv(prefRes.words));
	CHECK(validateSpirv(prefRes.words).empty());
	bool sawCube = false;
	bool sawIrr = false;
	bool sawPref = false;
	bool sawLut = false;
	for (const auto& t : prefRes.layout.textures) {
		if (t.paramIndex == 10u) sawCube = true;
		if (t.paramIndex == 11u) sawIrr = true;
		if (t.paramIndex == 12u) sawPref = true;
		if (t.paramIndex == 13u) sawLut = true;
	}
	CHECK_FALSE(sawCube);
	CHECK(sawIrr);
	CHECK(sawPref);
	CHECK(sawLut);
	const std::string prefGlsl = GL::spirvToGlsl(prefRes.words);
	CHECK(prefGlsl.find("acos(") != std::string::npos);

	// RawCube IBL emits only envCube (10), zero Texture2DArray bindings.
	Builtins::LambertCoreOptions rawOpts;
	rawOpts.useShadows = false;
	rawOpts.useNormalMap = false;
	rawOpts.useOcclusion = false;
	rawOpts.useEmissive = false;
	rawOpts.useFog = false;
	rawOpts.iblMode = Builtins::IblMode::RawCube;
	const auto rawRes = Spirv::Graph::generate(Builtins::buildLambertCoreGraph(rawOpts));
	REQUIRE(rawRes.ok);
	CHECK(validateSpirv(rawRes.words).empty());
	bool rawSawCube = false;
	bool rawSawArray = false;
	for (const auto& t : rawRes.layout.textures) {
		if (t.paramIndex == 10u) rawSawCube = true;
		if (t.resourceType == PortType::Texture2DArray) rawSawArray = true;
	}
	CHECK(rawSawCube);
	CHECK_FALSE(rawSawArray);
}

TEST_CASE("Extended math/vector primitives, 16 procedural/colour/shading groups and editorLayout JSON work",
		"[spirv][graph][builtins][json]")
{
	namespace Builtins = Spirv::Graph::Builtins;
	Graph g;
	Builtins::installBuiltinGroups(g);
	g.nodes = {
		makeNode(1, NodeKind::Output),
		makeNode(2, NodeKind::TexCoord),
		makeNode(3, NodeKind::Geometry),
		makeNode(4, NodeKind::ConstantFloat, {0.3f}),
		makeNode(5, NodeKind::ConstantFloat, {0.7f}),
		makeNode(6, NodeKind::ConstantFloat, {2.0f}),
		makeNode(7, NodeKind::ConstantFloat, {550.0f}),
		makeNode(8, NodeKind::ConstantFloat, {6500.0f}),
		makeNode(9, NodeKind::Constant, {0.8f, 0.3f, 0.2f, 1.0f}),
		makeNode(10, NodeKind::Constant, {0.2f, 0.6f, 0.9f, 1.0f}),
		// Scalar primitives
		makeNode(11, NodeKind::FloatTan),
		makeNode(12, NodeKind::FloatAsin),
		makeNode(13, NodeKind::FloatAtan),
		makeNode(14, NodeKind::FloatCeil),
		makeNode(15, NodeKind::FloatRound),
		makeNode(16, NodeKind::FloatSign),
		// Vec3 primitives
		makeNode(17, NodeKind::Vec3Distance),
		makeNode(18, NodeKind::Vec3Project),
		makeNode(19, NodeKind::Vec3Floor),
		makeNode(20, NodeKind::Vec3Fract),
		makeNode(21, NodeKind::Vec3Abs),
		makeNode(22, NodeKind::Vec3Min),
		makeNode(23, NodeKind::Vec3Max),
		makeNode(24, NodeKind::Vec3Clamp),
		makeNode(25, NodeKind::Vec3Smoothstep),
		// 16 new builtin composite groups
		makeNode(30, NodeKind::GroupInstance, {}, "Shader.Texture.WhiteNoise2D"),
		makeNode(31, NodeKind::GroupInstance, {}, "Shader.Texture.WhiteNoise3D"),
		makeNode(32, NodeKind::GroupInstance, {}, "Shader.Texture.FbmNoise2D"),
		makeNode(33, NodeKind::GroupInstance, {}, "Shader.Texture.Voronoi2D"),
		makeNode(34, NodeKind::GroupInstance, {}, "Shader.Texture.MagicTexture"),
		makeNode(35, NodeKind::GroupInstance, {}, "Shader.Texture.RadialGradient"),
		makeNode(36, NodeKind::GroupInstance, {}, "Shader.Color.BlendMultiply"),
		makeNode(37, NodeKind::GroupInstance, {}, "Shader.Color.BlendScreen"),
		makeNode(38, NodeKind::GroupInstance, {}, "Shader.Color.BlendOverlay"),
		makeNode(39, NodeKind::GroupInstance, {}, "Shader.Color.Blackbody"),
		makeNode(40, NodeKind::GroupInstance, {}, "Shader.Color.Wavelength"),
		makeNode(41, NodeKind::GroupInstance, {}, "Shader.Math.Squeeze"),
		makeNode(42, NodeKind::GroupInstance, {}, "Shader.Math.SmoothMapRange"),
		makeNode(43, NodeKind::GroupInstance, {}, "Shader.Vector.Mapping3D"),
		makeNode(44, NodeKind::GroupInstance, {}, "Shader.Vector.RotateAxisAngle"),
		makeNode(45, NodeKind::GroupInstance, {}, "Shader.Shading.ToonDiffuse"),
		makeNode(50, NodeKind::CombineVec4),
		makeNode(51, NodeKind::FloatAdd),
		makeNode(52, NodeKind::FloatAdd),
		makeNode(53, NodeKind::FloatAdd),
		makeNode(54, NodeKind::FloatAdd),
		makeNode(55, NodeKind::FloatAdd),
		makeNode(56, NodeKind::FloatAdd),
		makeNode(57, NodeKind::Vec3Add),
		makeNode(58, NodeKind::Vec3Add),
		makeNode(59, NodeKind::Vec3Add),
		makeNode(60, NodeKind::Vec3Add),
		makeNode(61, NodeKind::Vec3Add),
		makeNode(62, NodeKind::Vec3Add),
		makeNode(63, NodeKind::Vec3Add),
		makeNode(64, NodeKind::SeparateVec3),
		makeNode(65, NodeKind::SeparateVec4),
		makeNode(66, NodeKind::CombineVec3),
	};
	g.links = {
		Link{4, 0, 11, 0}, Link{11, 0, 12, 0}, Link{12, 0, 13, 0},
		Link{13, 0, 14, 0}, Link{14, 0, 15, 0}, Link{15, 0, 16, 0},
		Link{3, 0, 17, 0}, Link{3, 1, 17, 1},
		Link{3, 0, 18, 0}, Link{3, 1, 18, 1},
		Link{18, 0, 19, 0}, Link{19, 0, 20, 0}, Link{20, 0, 21, 0},
		Link{21, 0, 22, 0}, Link{3, 1, 22, 1},
		Link{22, 0, 23, 0}, Link{3, 0, 23, 1},
		Link{23, 0, 24, 0}, Link{19, 0, 24, 1}, Link{23, 0, 24, 2},
		Link{19, 0, 25, 0}, Link{23, 0, 25, 1}, Link{24, 0, 25, 2},
		Link{2, 0, 30, 0},
		Link{25, 0, 31, 0},
		Link{2, 0, 32, 0}, Link{6, 0, 32, 1}, Link{5, 0, 32, 2}, Link{6, 0, 32, 3},
		Link{2, 0, 33, 0}, Link{6, 0, 33, 1}, Link{5, 0, 33, 2},
		Link{2, 0, 34, 0}, Link{6, 0, 34, 1}, Link{4, 0, 34, 2},
		Link{2, 0, 35, 0},
		Link{9, 0, 36, 0}, Link{10, 0, 36, 1}, Link{32, 0, 36, 2},
		Link{36, 0, 37, 0}, Link{10, 0, 37, 1}, Link{33, 0, 37, 2},
		Link{37, 0, 38, 0}, Link{9, 0, 38, 1}, Link{35, 0, 38, 2},
		Link{8, 0, 39, 0},
		Link{7, 0, 40, 0},
		Link{16, 0, 41, 0}, Link{6, 0, 41, 1}, Link{4, 0, 41, 2},
		Link{41, 0, 42, 0}, Link{4, 0, 42, 1}, Link{5, 0, 42, 2}, Link{4, 0, 42, 3}, Link{6, 0, 42, 4},
		Link{3, 0, 43, 0}, Link{39, 0, 43, 1}, Link{40, 0, 43, 2}, Link{30, 1, 43, 3},
		Link{43, 0, 44, 0}, Link{3, 1, 44, 1}, Link{42, 0, 44, 2},
		Link{44, 0, 45, 0}, Link{3, 1, 45, 1}, Link{5, 0, 45, 2}, Link{4, 0, 45, 3},
		// Combine everything into the sink so dead-node pruning keeps every node live.
		Link{17, 0, 51, 0}, Link{30, 0, 51, 1},
		Link{51, 0, 52, 0}, Link{31, 0, 52, 1},
		Link{52, 0, 53, 0}, Link{34, 1, 53, 1},
		Link{53, 0, 54, 0}, Link{45, 0, 54, 1},
		Link{54, 0, 55, 0}, Link{35, 1, 55, 1},
		Link{55, 0, 56, 0}, Link{35, 2, 56, 1},
		Link{31, 1, 57, 0}, Link{33, 1, 57, 1},
		Link{57, 0, 58, 0}, Link{34, 0, 58, 1},
		Link{58, 0, 59, 0}, Link{39, 0, 59, 1},
		Link{59, 0, 60, 0}, Link{40, 0, 60, 1},
		Link{60, 0, 61, 0}, Link{44, 0, 61, 1},
		Link{61, 0, 62, 0}, Link{25, 0, 62, 1},
		Link{62, 0, 63, 0}, Link{38, 0, 65, 0},
		Link{65, 0, 66, 0}, Link{65, 1, 66, 1}, Link{65, 2, 66, 2},
		Link{66, 0, 63, 1},
		Link{63, 0, 64, 0},
		Link{64, 0, 50, 0}, Link{64, 1, 50, 1}, Link{64, 2, 50, 2}, Link{56, 0, 50, 3},
		Link{50, 0, 1, 0},
	};
	REQUIRE(Spirv::Graph::validateGraph(g).empty());
	const auto res = Spirv::Graph::generate(g);
	INFO("diag: " << res.diagnostic);
	REQUIRE(res.ok);
	INFO("spirv-val:\n" << validateSpirv(res.words));
	CHECK(validateSpirv(res.words).empty());
	const std::string glsl = GL::spirvToGlsl(res.words);
	CHECK(glsl.find("tan(") != std::string::npos);
	CHECK(glsl.find("asin(") != std::string::npos);
	CHECK(glsl.find("atan(") != std::string::npos);
	CHECK(glsl.find("ceil(") != std::string::npos);
	CHECK(glsl.find("sign(") != std::string::npos);
	CHECK(glsl.find("distance(") != std::string::npos);

	// Verify `Sandbox::SpirvGraphJson::fromJson` safely ignores optional `"editorLayout"`.
	std::string jsonText = Sandbox::SpirvGraphJson::toJson(g);
	const std::size_t closeBrace = jsonText.rfind('}');
	REQUIRE(closeBrace != std::string::npos);
	jsonText.insert(closeBrace, ",\"editorLayout\":{\"1\":[300.0,0.0],\"2\":[0.0,0.0]}\n");
	std::string parseErr;
	const auto roundTrip = Sandbox::SpirvGraphJson::fromJson(jsonText, &parseErr);
	INFO("parseErr: " << parseErr);
	REQUIRE(roundTrip.has_value());
	CHECK(roundTrip->nodes.size() == g.nodes.size());
	CHECK(roundTrip->links.size() == g.links.size());
}
