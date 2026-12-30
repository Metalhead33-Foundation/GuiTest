/**
 * @file CodeGen.cpp
 * @brief Graph flattening, topology hashing and pure-SSA Vulkan 1.0 SPIR-V emitter.
 */
#include "CodeGen.hpp"
#include "NodeRegistry.hpp"
#include "../ModuleWriter.hpp"
#include <spirv/1.0/GLSL.std.450.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Spirv::Graph {
namespace {

constexpr std::uint32_t kMaxGroupDepth = 32;
constexpr float kMinRoughness = 0.045f;

// --- Stage input locations matching Lib/Lotte/Shaders/lambert.vert.hlsl ---
enum class StageAttr : std::uint32_t {
	Normal = 0,         // vec3
	Colour = 1,         // vec4
	WorldPosition = 2,  // vec3
	Uv0 = 3,            // vec2
	Tangent = 4,        // vec4
	Uv1 = 5,            // vec2
	ObjectPosition = 6, // vec3
};

/** @brief Reference to one node output port inside a flattened graph. */
struct SourceRef {
	std::uint32_t nodeId = 0;
	std::uint8_t port = 0;
};

/** @brief Formats a GraphProblem concisely. */
std::string formatProblem(const GraphProblem& problem)
{
	char line[160];
	std::snprintf(line, sizeof(line), "graph is invalid: %s (node %u, link %u)",
			graphIssueName(problem.issue), problem.nodeId, problem.linkIndex);
	return line;
}

bool isSinkKind(NodeKind kind)
{
	return kind == NodeKind::Output || kind == NodeKind::SurfaceOutput ||
			kind == NodeKind::VertexOutput || kind == NodeKind::ForwardOutput;
}

float paramOr(const Node& node, std::size_t index, float fallback)
{
	return index < node.parameters.size() ? node.parameters[index] : fallback;
}

std::uint32_t paramIndexOf(const Node& node)
{
	if (node.parameters.empty()) {
		return 0u;
	}
	const float raw = node.parameters[0];
	return raw > 0.0f ? static_cast<std::uint32_t>(std::lround(raw)) : 0u;
}

/** @brief Finds the incoming link driving `(nodeId, inputPort)`, or nullptr. */
const Link* findIncomingLink(const std::vector<Link>& links, std::uint32_t nodeId,
		std::uint8_t inputPort)
{
	for (const Link& link : links) {
		if (link.toNode == nodeId && link.toPort == inputPort) {
			return &link;
		}
	}
	return nullptr;
}

/** @brief Key for `(nodeId, port)` maps. */
std::uint64_t portKey(std::uint32_t nodeId, std::uint8_t port)
{
	return (static_cast<std::uint64_t>(nodeId) << 8u) | static_cast<std::uint64_t>(port);
}

/** @brief Recursive inline expansion state for `flattenGraph()`. */
struct Flattener {
	const Graph& root;
	std::uint32_t nextId = 1;
	std::vector<Node> nodes;
	std::vector<Link> links;
	std::set<std::string> loopBodyGroups;
	bool keepGroupPorts = false;
	std::string error;

	bool expandScope(const std::vector<Node>& scopeNodes, const std::vector<Link>& scopeLinks,
			const std::unordered_map<std::uint8_t, SourceRef>& outerInputs,
			std::uint32_t depth,
			std::unordered_map<std::uint8_t, SourceRef>& outGroupOutputs)
	{
		if (depth > kMaxGroupDepth) {
			error = "composite group nesting depth exceeded limit";
			return false;
		}

		// Local node lookup for resolving GroupInput/GroupInstance wires.
		std::unordered_map<std::uint32_t, const Node*> byId;
		for (const Node& n : scopeNodes) {
			byId[n.id] = &n;
		}

		// Map every local node's output port `(localId, outPort)` to a flat SourceRef.
		std::unordered_map<std::uint64_t, SourceRef> resolvedOutputs;
		std::unordered_map<std::uint32_t, std::uint32_t> flatIdByLocal;

		// Topologically order the scope nodes so GroupInstance inputs are resolved first.
		std::unordered_map<std::uint32_t, std::size_t> indegree;
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> outgoing;
		for (const Node& n : scopeNodes) {
			indegree[n.id] = 0;
		}
		for (const Link& l : scopeLinks) {
			outgoing[l.fromNode].push_back(l.toNode);
			++indegree[l.toNode];
		}

		std::vector<std::uint32_t> order;
		order.reserve(scopeNodes.size());
		std::vector<std::uint32_t> queue;
		for (const Node& n : scopeNodes) {
			if (indegree[n.id] == 0) {
				queue.push_back(n.id);
			}
		}
		while (!queue.empty()) {
			const std::uint32_t cur = queue.back();
			queue.pop_back();
			order.push_back(cur);
			for (const std::uint32_t dst : outgoing[cur]) {
				if (--indegree[dst] == 0) {
					queue.push_back(dst);
				}
			}
		}
		if (order.size() != scopeNodes.size()) {
			error = "cycle detected while flattening graph";
			return false;
		}

		for (const std::uint32_t localId : order) {
			const Node& node = *byId.at(localId);

			if (node.kind == NodeKind::GroupInput) {
				if (depth == 0 && !keepGroupPorts) {
					error = "GroupInput is only valid inside a CompositeNodeDef";
					return false;
				}
				if (depth > 0) {
					for (const auto& [inPort, ref] : outerInputs) {
						resolvedOutputs[portKey(localId, inPort)] = ref;
					}
					continue;
				}
				Node flatNode;
				flatNode.id = nextId++;
				flatNode.kind = node.kind;
				flatNode.parameters = node.parameters;
				flatIdByLocal[localId] = flatNode.id;
				nodes.push_back(std::move(flatNode));
				// Dynamic outputs: map up to 64 ports so incoming links inside loop bodies resolve.
				for (std::uint8_t p = 0; p < 64u; ++p) {
					resolvedOutputs[portKey(localId, p)] =
							SourceRef{flatIdByLocal[localId], p};
				}
				continue;
			}

			if (node.kind == NodeKind::GroupOutput) {
				if (depth == 0 && !keepGroupPorts) {
					error = "GroupOutput is only valid inside a CompositeNodeDef";
					return false;
				}
				if (depth > 0) {
					for (const Link& l : scopeLinks) {
						if (l.toNode != localId) {
							continue;
						}
						const auto it = resolvedOutputs.find(portKey(l.fromNode, l.fromPort));
						if (it != resolvedOutputs.end()) {
							outGroupOutputs[l.toPort] = it->second;
						}
					}
					continue;
				}
				Node flatNode;
				flatNode.id = nextId++;
				flatNode.kind = node.kind;
				flatNode.parameters = node.parameters;
				flatIdByLocal[localId] = flatNode.id;
				nodes.push_back(std::move(flatNode));
				for (const Link& l : scopeLinks) {
					if (l.toNode != localId) {
						continue;
					}
					const auto it = resolvedOutputs.find(portKey(l.fromNode, l.fromPort));
					if (it != resolvedOutputs.end()) {
						links.push_back(Link{it->second.nodeId, it->second.port,
								flatIdByLocal[localId], l.toPort});
					}
				}
				continue;
			}

			if (node.kind == NodeKind::RepeatLoop) {
				const CompositeNodeDef* bodyGroup = findGroup(root, node.groupName);
				if (bodyGroup == nullptr) {
					error = "unknown loop body composite group: " + node.groupName;
					return false;
				}
				loopBodyGroups.insert(node.groupName);
				Node flatNode;
				flatNode.id = nextId++;
				flatNode.kind = node.kind;
				flatNode.parameters = node.parameters;
				flatNode.groupName = node.groupName;
				flatIdByLocal[localId] = flatNode.id;
				nodes.push_back(std::move(flatNode));
				resolvedOutputs[portKey(localId, 0)] = SourceRef{flatIdByLocal[localId], 0};
				for (const Link& l : scopeLinks) {
					if (l.toNode != localId) {
						continue;
					}
					const auto it = resolvedOutputs.find(portKey(l.fromNode, l.fromPort));
					if (it != resolvedOutputs.end()) {
						links.push_back(Link{it->second.nodeId, it->second.port,
								flatIdByLocal[localId], l.toPort});
					}
				}
				continue;
			}

			if (node.kind == NodeKind::GroupInstance) {
				const CompositeNodeDef* group = findGroup(root, node.groupName);
				if (group == nullptr) {
					error = "unknown composite group: " + node.groupName;
					return false;
				}
				std::unordered_map<std::uint8_t, SourceRef> calleeInputs;
				for (const Link& l : scopeLinks) {
					if (l.toNode != localId) {
						continue;
					}
					const auto it = resolvedOutputs.find(portKey(l.fromNode, l.fromPort));
					if (it != resolvedOutputs.end()) {
						calleeInputs[l.toPort] = it->second;
					}
				}
				std::unordered_map<std::uint8_t, SourceRef> calleeOutputs;
				if (!expandScope(group->nodes, group->links, calleeInputs, depth + 1,
							calleeOutputs)) {
					return false;
				}
				for (const auto& [outPort, ref] : calleeOutputs) {
					resolvedOutputs[portKey(localId, outPort)] = ref;
				}
				continue;
			}

			// Concrete built-in node: emit into flat graph with a fresh ID.
			Node flatNode;
			flatNode.id = nextId++;
			flatNode.kind = node.kind;
			flatNode.parameters = node.parameters;
			flatIdByLocal[localId] = flatNode.id;
			nodes.push_back(std::move(flatNode));

			const NodeType* type = nodeType(node.kind);
			if (type != nullptr) {
				for (std::size_t p = 0; p < type->outputs.size(); ++p) {
					resolvedOutputs[portKey(localId, static_cast<std::uint8_t>(p))] =
							SourceRef{flatIdByLocal[localId], static_cast<std::uint8_t>(p)};
				}
			}

			// Connect incoming links using already-resolved sources.
			for (const Link& l : scopeLinks) {
				if (l.toNode != localId) {
					continue;
				}
				const auto it = resolvedOutputs.find(portKey(l.fromNode, l.fromPort));
				if (it != resolvedOutputs.end()) {
					links.push_back(Link{it->second.nodeId, it->second.port,
							flatIdByLocal[localId], l.toPort});
				}
			}
		}

		return true;
	}
};

// --- FNV-1a 64-bit hashing helpers ---
constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

void hashU32(std::uint64_t& h, std::uint32_t v)
{
	h ^= static_cast<std::uint64_t>(v);
	h *= kFnvPrime;
}

void hashFloat(std::uint64_t& h, float f)
{
	// Normalize -0.0f to +0.0f so equivalent constants hash identically.
	const float normalized = (f == 0.0f) ? 0.0f : f;
	hashU32(h, std::bit_cast<std::uint32_t>(normalized));
}

// --- Ordered section buffer for SPIR-V 1.0 emission ---
struct SpirvSection {
	std::vector<Word> words;

	void op(spv::Op opcode, std::initializer_list<Word> operands = {})
	{
		const Word count = static_cast<Word>(operands.size() + 1);
		words.push_back((count << 16u) | Spirv::word(opcode));
		words.insert(words.end(), operands.begin(), operands.end());
	}

	void opSpan(spv::Op opcode, std::span<const Word> operands)
	{
		const Word count = static_cast<Word>(operands.size() + 1);
		words.push_back((count << 16u) | Spirv::word(opcode));
		words.insert(words.end(), operands.begin(), operands.end());
	}

	void opLiteralString(spv::Op opcode, std::string_view text)
	{
		std::vector<Word> ops;
		const std::size_t bytes = text.size() + 1;
		const std::size_t wordCount = (bytes + 3) / 4;
		ops.resize(wordCount, 0u);
		for (std::size_t i = 0; i < text.size(); ++i) {
			ops[i / 4] |= static_cast<Word>(static_cast<unsigned char>(text[i]))
					<< ((i % 4) * 8u);
		}
		opSpan(opcode, ops);
	}

	void opWithName(spv::Op opcode, std::initializer_list<Word> prefix, Word id,
			std::string_view text, std::initializer_list<Word> suffix = {})
	{
		std::vector<Word> ops(prefix.begin(), prefix.end());
		ops.push_back(id);
		const std::size_t base = ops.size();
		const std::size_t bytes = text.size() + 1;
		ops.resize(base + (bytes + 3) / 4, 0u);
		for (std::size_t i = 0; i < text.size(); ++i) {
			ops[base + (i / 4)] |= static_cast<Word>(static_cast<unsigned char>(text[i]))
					<< ((i % 4) * 8u);
		}
		ops.insert(ops.end(), suffix.begin(), suffix.end());
		opSpan(opcode, ops);
	}

	void opMemberName(Word structId, Word member, std::string_view text)
	{
		std::vector<Word> ops{structId, member};
		const std::size_t base = ops.size();
		const std::size_t bytes = text.size() + 1;
		ops.resize(base + (bytes + 3) / 4, 0u);
		for (std::size_t i = 0; i < text.size(); ++i) {
			ops[base + (i / 4)] |= static_cast<Word>(static_cast<unsigned char>(text[i]))
					<< ((i % 4) * 8u);
		}
		opSpan(spv::Op::OpMemberName, ops);
	}
};

/** @brief Emits a complete Vulkan 1.0 fragment SPIR-V module from a flattened DAG. */
struct SpirvBuilder {
	const Graph& flat;
	const CodeGenOptions& options;
	GeneratedLayout layout;

	Word nextId = 1;
	SpirvSection capabilities;
	SpirvSection extInstImports;
	SpirvSection memoryModel;
	SpirvSection entryPoints;
	SpirvSection executionModes;
	SpirvSection names;
	SpirvSection decorations;
	SpirvSection typesConstsVars;
	SpirvSection body;

	// Core type ids.
	Word voidTy = 0;
	Word boolTy = 0;
	Word floatTy = 0;
	Word uintTy = 0;
	Word vec2Ty = 0;
	Word vec3Ty = 0;
	Word vec4Ty = 0;
	Word mat4Ty = 0;
	Word bvec2Ty = 0;
	Word bvec3Ty = 0;
	Word bvec4Ty = 0;
	Word image2DTy = 0;
	Word imageCubeTy = 0;
	Word image2DArrayTy = 0;
	Word samplerTy = 0;
	Word sampledImage2DTy = 0;
	Word sampledImageCubeTy = 0;
	Word sampledImage2DArrayTy = 0;
	Word ssboVec4Ty = 0;
	Word ssboUintTy = 0;
	Word glslStd450 = 0;
	bool usesGlslStd450 = false;
	Word currentBlockLabel = 0;

	// Caches.
	std::map<std::pair<Word, Word>, Word> ptrTypes;
	std::unordered_map<std::uint32_t, Word> floatConsts;
	std::unordered_map<std::uint32_t, Word> uintConsts;
	std::map<std::tuple<std::uint32_t, std::uint32_t>, Word> vec2Consts;
	std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, Word> vec3Consts;
	std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>, Word>
			vec4Consts;

	// Interfaces and resources.
	std::map<StageAttr, Word> stageInputVars;
	std::map<std::uint32_t, Word> vertexInputVars;
	Word vertexIndexVar = 0;
	Word fragCoordVar = 0;
	std::vector<Word> interfaceVars;
	std::map<std::uint32_t, std::pair<Word, Word>> textureVars; // paramIndex -> (image, sampler)
	std::map<std::uint32_t, PortType> textureTypes;             // paramIndex -> Texture2D/Cube/Array
	std::map<std::uint32_t, std::pair<Word, bool>> ssboVars;    // paramIndex -> (varId, isUint)
	std::map<std::uint32_t, std::uint32_t> uniformSlots;        // paramIndex -> slot index
	Word frameUboVar = 0;
	Word materialUboVar = 0;
	Word vertexFrameUboVar = 0;
	Word vertexObjectUboVar = 0;
	Word forwardFrameUboVar = 0;

	// Node output value map `(nodeId, outPort) -> SSA value id`.
	std::unordered_map<std::uint64_t, Word> valueIds;
	// Active links list (swapped while emitting a RepeatLoop body).
	const std::vector<Link>* activeLinks = nullptr;
	// Resource handle propagation `(nodeId, outPort) -> logical paramIndex`.
	std::unordered_map<std::uint64_t, std::uint32_t> resourceParamByPort;
	// Output ports actually consumed by at least one link in the active scope.
	std::unordered_set<std::uint64_t> usedOutputs;

	std::string error;

	SpirvBuilder(const Graph& g, const CodeGenOptions& opt) : flat(g), options(opt) {}

	Word alloc() { return nextId++; }

	void ensureBaseTypes()
	{
		voidTy = alloc();
		boolTy = alloc();
		floatTy = alloc();
		uintTy = alloc();
		vec2Ty = alloc();
		vec3Ty = alloc();
		vec4Ty = alloc();
		mat4Ty = alloc();
		bvec2Ty = alloc();
		bvec3Ty = alloc();
		bvec4Ty = alloc();
		typesConstsVars.op(spv::Op::OpTypeVoid, {voidTy});
		typesConstsVars.op(spv::Op::OpTypeBool, {boolTy});
		typesConstsVars.op(spv::Op::OpTypeFloat, {floatTy, 32u});
		typesConstsVars.op(spv::Op::OpTypeInt, {uintTy, 32u, 0u});
		typesConstsVars.op(spv::Op::OpTypeVector, {vec2Ty, floatTy, 2u});
		typesConstsVars.op(spv::Op::OpTypeVector, {vec3Ty, floatTy, 3u});
		typesConstsVars.op(spv::Op::OpTypeVector, {vec4Ty, floatTy, 4u});
		typesConstsVars.op(spv::Op::OpTypeMatrix, {mat4Ty, vec4Ty, 4u});
		typesConstsVars.op(spv::Op::OpTypeVector, {bvec2Ty, boolTy, 2u});
		typesConstsVars.op(spv::Op::OpTypeVector, {bvec3Ty, boolTy, 3u});
		typesConstsVars.op(spv::Op::OpTypeVector, {bvec4Ty, boolTy, 4u});
	}

	Word ensureGlslStd450()
	{
		if (!usesGlslStd450) {
			usesGlslStd450 = true;
			glslStd450 = alloc();
			extInstImports.opWithName(spv::Op::OpExtInstImport, {}, glslStd450, "GLSL.std.450");
		}
		return glslStd450;
	}

	Word ptrType(spv::StorageClass sc, Word pointee)
	{
		const auto key = std::make_pair(Spirv::word(sc), pointee);
		if (const auto it = ptrTypes.find(key); it != ptrTypes.end()) {
			return it->second;
		}
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpTypePointer, {id, Spirv::word(sc), pointee});
		ptrTypes[key] = id;
		return id;
	}

	Word constFloat(float v)
	{
		const float norm = (v == 0.0f) ? 0.0f : v;
		const std::uint32_t bits = std::bit_cast<std::uint32_t>(norm);
		if (const auto it = floatConsts.find(bits); it != floatConsts.end()) {
			return it->second;
		}
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstant, {floatTy, id, bits});
		floatConsts[bits] = id;
		return id;
	}

	Word constUint(std::uint32_t v)
	{
		if (const auto it = uintConsts.find(v); it != uintConsts.end()) {
			return it->second;
		}
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstant, {uintTy, id, v});
		uintConsts[v] = id;
		return id;
	}

	Word constVec2(float x, float y)
	{
		const auto key = std::make_tuple(std::bit_cast<std::uint32_t>(x == 0.0f ? 0.0f : x),
				std::bit_cast<std::uint32_t>(y == 0.0f ? 0.0f : y));
		if (const auto it = vec2Consts.find(key); it != vec2Consts.end()) {
			return it->second;
		}
		const Word cx = constFloat(x);
		const Word cy = constFloat(y);
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstantComposite, {vec2Ty, id, cx, cy});
		vec2Consts[key] = id;
		return id;
	}

	Word constVec3(float x, float y, float z)
	{
		const auto key = std::make_tuple(std::bit_cast<std::uint32_t>(x == 0.0f ? 0.0f : x),
				std::bit_cast<std::uint32_t>(y == 0.0f ? 0.0f : y),
				std::bit_cast<std::uint32_t>(z == 0.0f ? 0.0f : z));
		if (const auto it = vec3Consts.find(key); it != vec3Consts.end()) {
			return it->second;
		}
		const Word cx = constFloat(x);
		const Word cy = constFloat(y);
		const Word cz = constFloat(z);
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstantComposite, {vec3Ty, id, cx, cy, cz});
		vec3Consts[key] = id;
		return id;
	}

	Word constVec4(float x, float y, float z, float w)
	{
		const auto key = std::make_tuple(std::bit_cast<std::uint32_t>(x == 0.0f ? 0.0f : x),
				std::bit_cast<std::uint32_t>(y == 0.0f ? 0.0f : y),
				std::bit_cast<std::uint32_t>(z == 0.0f ? 0.0f : z),
				std::bit_cast<std::uint32_t>(w == 0.0f ? 0.0f : w));
		if (const auto it = vec4Consts.find(key); it != vec4Consts.end()) {
			return it->second;
		}
		const Word cx = constFloat(x);
		const Word cy = constFloat(y);
		const Word cz = constFloat(z);
		const Word cw = constFloat(w);
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstantComposite, {vec4Ty, id, cx, cy, cz, cw});
		vec4Consts[key] = id;
		return id;
	}

	Word attrType(StageAttr attr) const
	{
		switch (attr) {
		case StageAttr::Uv0:
		case StageAttr::Uv1:
			return vec2Ty;
		case StageAttr::Normal:
		case StageAttr::WorldPosition:
		case StageAttr::ObjectPosition:
			return vec3Ty;
		case StageAttr::Colour:
		case StageAttr::Tangent:
			return vec4Ty;
		}
		return vec4Ty;
	}

	const char* attrName(StageAttr attr) const
	{
		switch (attr) {
		case StageAttr::Normal:
			return "inNormal";
		case StageAttr::Colour:
			return "inColour";
		case StageAttr::WorldPosition:
			return "inWorldPos";
		case StageAttr::Uv0:
			return "inUv0";
		case StageAttr::Tangent:
			return "inTangent";
		case StageAttr::Uv1:
			return "inUv1";
		case StageAttr::ObjectPosition:
			return "inObjectPos";
		}
		return "inAttr";
	}

	Word loadStageAttr(StageAttr attr)
	{
		Word varId = 0;
		const Word ty = attrType(attr);
		if (const auto it = stageInputVars.find(attr); it != stageInputVars.end()) {
			varId = it->second;
		} else {
			varId = alloc();
			const Word pTy = ptrType(spv::StorageClass::Input, ty);
			typesConstsVars.op(spv::Op::OpVariable, {pTy, varId, Spirv::word(spv::StorageClass::Input)});
			decorations.op(spv::Op::OpDecorate,
					{varId, Spirv::word(spv::Decoration::Location), Spirv::word(attr)});
			names.opWithName(spv::Op::OpName, {}, varId, attrName(attr));
			stageInputVars[attr] = varId;
			interfaceVars.push_back(varId);
		}
		const Word res = alloc();
		body.op(spv::Op::OpLoad, {ty, res, varId});
		return res;
	}

	Word makeOutputVar(std::uint32_t location, std::string_view name)
	{
		const Word varId = alloc();
		const Word pTy = ptrType(spv::StorageClass::Output, vec4Ty);
		typesConstsVars.op(spv::Op::OpVariable,
				{pTy, varId, Spirv::word(spv::StorageClass::Output)});
		decorations.op(spv::Op::OpDecorate,
				{varId, Spirv::word(spv::Decoration::Location), location});
		names.opWithName(spv::Op::OpName, {}, varId, name);
		interfaceVars.push_back(varId);
		return varId;
	}

	void ensureSamplerType()
	{
		if (samplerTy == 0) {
			samplerTy = alloc();
			typesConstsVars.op(spv::Op::OpTypeSampler, {samplerTy});
		}
	}

	void ensureTextureTypes()
	{
		if (image2DTy != 0) {
			return;
		}
		ensureSamplerType();
		image2DTy = alloc();
		sampledImage2DTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeImage,
				{image2DTy, floatTy, Spirv::word(spv::Dim::Dim2D), 0u, 0u, 0u, 1u,
						Spirv::word(spv::ImageFormat::Unknown)});
		typesConstsVars.op(spv::Op::OpTypeSampledImage, {sampledImage2DTy, image2DTy});
	}

	void ensureCubeTextureTypes()
	{
		if (imageCubeTy != 0) {
			return;
		}
		ensureSamplerType();
		imageCubeTy = alloc();
		sampledImageCubeTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeImage,
				{imageCubeTy, floatTy, Spirv::word(spv::Dim::Cube), 0u, 0u, 0u, 1u,
						Spirv::word(spv::ImageFormat::Unknown)});
		typesConstsVars.op(spv::Op::OpTypeSampledImage, {sampledImageCubeTy, imageCubeTy});
	}

	void ensureArray2DTextureTypes()
	{
		if (image2DArrayTy != 0) {
			return;
		}
		ensureSamplerType();
		image2DArrayTy = alloc();
		sampledImage2DArrayTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeImage,
				{image2DArrayTy, floatTy, Spirv::word(spv::Dim::Dim2D), 0u, 1u, 0u, 1u,
						Spirv::word(spv::ImageFormat::Unknown)});
		typesConstsVars.op(spv::Op::OpTypeSampledImage, {sampledImage2DArrayTy, image2DArrayTy});
	}

	Word ensureSsboStructType(bool isUint)
	{
		Word& cached = isUint ? ssboUintTy : ssboVec4Ty;
		if (cached != 0) {
			return cached;
		}
		const Word elemTy = isUint ? uintTy : vec4Ty;
		const Word stride = isUint ? 4u : 16u;
		const Word arrTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeRuntimeArray, {arrTy, elemTy});
		decorations.op(spv::Op::OpDecorate,
				{arrTy, Spirv::word(spv::Decoration::ArrayStride), stride});

		cached = alloc();
		typesConstsVars.op(spv::Op::OpTypeStruct, {cached, arrTy});
		// Pure Vulkan 1.0 read-only storage buffer: Uniform storage class + BufferBlock.
		decorations.op(spv::Op::OpDecorate,
				{cached, Spirv::word(spv::Decoration::BufferBlock)});
		decorations.op(spv::Op::OpMemberDecorate,
				{cached, 0u, Spirv::word(spv::Decoration::Offset), 0u});
		decorations.op(spv::Op::OpMemberDecorate,
				{cached, 0u, Spirv::word(spv::Decoration::NonWritable)});
		names.opWithName(spv::Op::OpName, {}, cached,
				isUint ? "GraphUintBuffer" : "GraphVec4Buffer");
		names.opMemberName(cached, 0u, "data");
		return cached;
	}

	bool declareResources()
	{
		// Gather unique reachable textures, SSBOs, UniformParam and Time across top-level + loop bodies.
		std::map<std::uint32_t, PortType> texParams;
		std::map<std::uint32_t, bool> ssboParams;
		std::map<std::uint32_t, std::vector<float>> uniformDefaults;
		bool needsTime = false;

		const auto scanNodes = [&](const std::vector<Node>& scopeNodes) -> bool {
			for (const Node& node : scopeNodes) {
				if (node.kind == NodeKind::TextureInput ||
						node.kind == NodeKind::TextureCubeInput ||
						node.kind == NodeKind::Texture2DArrayInput) {
					const std::uint32_t p = paramIndexOf(node);
					const PortType ty = node.kind == NodeKind::TextureCubeInput
							? PortType::TextureCube
							: (node.kind == NodeKind::Texture2DArrayInput
									? PortType::Texture2DArray
									: PortType::Texture2D);
					if (const auto it = texParams.find(p); it != texParams.end() && it->second != ty) {
						error = "conflicting texture types share parameter index " + std::to_string(p);
						return false;
					}
					texParams[p] = ty;
				} else if (node.kind == NodeKind::StorageBufferInput) {
					const std::uint32_t p = paramIndexOf(node);
					const bool isUint = paramOr(node, 1, 0.0f) > 0.5f;
					if (const auto it = ssboParams.find(p);
							it != ssboParams.end() && it->second != isUint) {
						error = "conflicting storage buffer element types share parameter index " +
								std::to_string(p);
						return false;
					}
					ssboParams[p] = isUint;
				} else if (node.kind == NodeKind::UniformParam) {
					const std::uint32_t p = paramIndexOf(node);
					if (uniformDefaults.find(p) == uniformDefaults.end()) {
						uniformDefaults[p] = {
							paramOr(node, 1, 0.0f),
							paramOr(node, 2, 0.0f),
							paramOr(node, 3, 0.0f),
							paramOr(node, 4, 0.0f),
						};
					}
				} else if (node.kind == NodeKind::Time) {
					needsTime = true;
				}
			}
			return true;
		};

		if (!scanNodes(flat.nodes)) {
			return false;
		}
		for (const CompositeNodeDef& group : flat.groups) {
			if (!scanNodes(group.nodes)) {
				return false;
			}
		}

		// Tight sequential texture/sampler slot allocation.
		if (!texParams.empty()) {
			ensureSamplerType();
			const Word pSmp = ptrType(spv::StorageClass::UniformConstant, samplerTy);
			std::uint32_t slot = options.firstTextureSlot;
			for (const auto& [p, ty] : texParams) {
				Word imgTy = 0;
				if (ty == PortType::TextureCube) {
					ensureCubeTextureTypes();
					imgTy = imageCubeTy;
				} else if (ty == PortType::Texture2DArray) {
					ensureArray2DTextureTypes();
					imgTy = image2DArrayTy;
				} else {
					ensureTextureTypes();
					imgTy = image2DTy;
				}
				const Word pImg = ptrType(spv::StorageClass::UniformConstant, imgTy);
				const Word imgVar = alloc();
				const Word smpVar = alloc();
				typesConstsVars.op(spv::Op::OpVariable,
						{pImg, imgVar, Spirv::word(spv::StorageClass::UniformConstant)});
				typesConstsVars.op(spv::Op::OpVariable,
						{pSmp, smpVar, Spirv::word(spv::StorageClass::UniformConstant)});

				decorations.op(spv::Op::OpDecorate,
						{imgVar, Spirv::word(spv::Decoration::DescriptorSet),
								options.textureDescriptorSet});
				decorations.op(spv::Op::OpDecorate,
						{imgVar, Spirv::word(spv::Decoration::Binding), slot});
				decorations.op(spv::Op::OpDecorate,
						{smpVar, Spirv::word(spv::Decoration::DescriptorSet),
								options.samplerDescriptorSet});
				decorations.op(spv::Op::OpDecorate,
						{smpVar, Spirv::word(spv::Decoration::Binding), slot});

				char imgName[48];
				char smpName[48];
				std::snprintf(imgName, sizeof(imgName), "tex_%u", p);
				std::snprintf(smpName, sizeof(smpName), "smp_%u", p);
				names.opWithName(spv::Op::OpName, {}, imgVar, imgName);
				names.opWithName(spv::Op::OpName, {}, smpVar, smpName);

				textureVars[p] = {imgVar, smpVar};
				textureTypes[p] = ty;
				layout.textures.push_back(GeneratedTextureBinding{
						p, options.textureDescriptorSet, slot, options.samplerDescriptorSet, slot,
						ty});
				++slot;
			}
		}

		// Tight sequential read-only storage buffer slot allocation.
		if (!ssboParams.empty()) {
			std::uint32_t slot = options.firstStorageBufferSlot;
			for (const auto& [p, isUint] : ssboParams) {
				const Word structTy = ensureSsboStructType(isUint);
				const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
				const Word bufVar = alloc();
				typesConstsVars.op(spv::Op::OpVariable,
						{pStruct, bufVar, Spirv::word(spv::StorageClass::Uniform)});
				decorations.op(spv::Op::OpDecorate,
						{bufVar, Spirv::word(spv::Decoration::DescriptorSet),
								options.storageBufferDescriptorSet});
				decorations.op(spv::Op::OpDecorate,
						{bufVar, Spirv::word(spv::Decoration::Binding), slot});
				char bufName[48];
				std::snprintf(bufName, sizeof(bufName), "ssbo_%u", p);
				names.opWithName(spv::Op::OpName, {}, bufVar, bufName);

				ssboVars[p] = {bufVar, isUint};
				layout.storageBuffers.push_back(GeneratedStorageBufferBinding{
						p, options.storageBufferDescriptorSet, slot, isUint ? 4u : 16u, isUint});
				++slot;
			}
		}

		// Conditional GraphFrameUniforms for Time.
		if (needsTime) {
			layout.usesFrameUniforms = true;
			const Word structTy = alloc();
			typesConstsVars.op(spv::Op::OpTypeStruct, {structTy, vec4Ty});
			decorations.op(spv::Op::OpDecorate, {structTy, Spirv::word(spv::Decoration::Block)});
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, 0u, Spirv::word(spv::Decoration::Offset), 0u});
			names.opWithName(spv::Op::OpName, {}, structTy, "GraphFrameUniforms");
			names.opMemberName(structTy, 0u, "timeAndReserved");

			const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
			frameUboVar = alloc();
			typesConstsVars.op(spv::Op::OpVariable,
					{pStruct, frameUboVar, Spirv::word(spv::StorageClass::Uniform)});
			decorations.op(spv::Op::OpDecorate,
					{frameUboVar, Spirv::word(spv::Decoration::DescriptorSet),
							options.uniformDescriptorSet});
			decorations.op(spv::Op::OpDecorate,
					{frameUboVar, Spirv::word(spv::Decoration::Binding),
							options.frameUniformBinding});
			names.opWithName(spv::Op::OpName, {}, frameUboVar, "frameUniforms");
		}

		// Conditional deduplicated GraphMaterialUniforms for UniformParam.
		if (!uniformDefaults.empty()) {
			const Word countConst = constUint(static_cast<std::uint32_t>(uniformDefaults.size()));
			const Word arrTy = alloc();
			typesConstsVars.op(spv::Op::OpTypeArray, {arrTy, vec4Ty, countConst});
			decorations.op(spv::Op::OpDecorate,
					{arrTy, Spirv::word(spv::Decoration::ArrayStride), 16u});

			const Word structTy = alloc();
			typesConstsVars.op(spv::Op::OpTypeStruct, {structTy, arrTy});
			decorations.op(spv::Op::OpDecorate, {structTy, Spirv::word(spv::Decoration::Block)});
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, 0u, Spirv::word(spv::Decoration::Offset), 0u});
			names.opWithName(spv::Op::OpName, {}, structTy, "GraphMaterialUniforms");
			names.opMemberName(structTy, 0u, "params");

			const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
			materialUboVar = alloc();
			typesConstsVars.op(spv::Op::OpVariable,
					{pStruct, materialUboVar, Spirv::word(spv::StorageClass::Uniform)});
			decorations.op(spv::Op::OpDecorate,
					{materialUboVar, Spirv::word(spv::Decoration::DescriptorSet),
							options.uniformDescriptorSet});
			decorations.op(spv::Op::OpDecorate,
					{materialUboVar, Spirv::word(spv::Decoration::Binding),
							options.materialUniformBinding});
			names.opWithName(spv::Op::OpName, {}, materialUboVar, "materialUniforms");

			std::uint32_t slot = 0;
			for (const auto& [p, def] : uniformDefaults) {
				uniformSlots[p] = slot;
				layout.uniforms.push_back(GeneratedUniformBinding{p, slot * 16u, def});
				++slot;
			}
			layout.materialUniformBytes = slot * 16u;
		}
		return true;
	}

	// --- Emission helpers ---
	Word extInst(Word resultTy, GLSLstd450 instr, std::initializer_list<Word> args)
	{
		const Word set = ensureGlslStd450();
		const Word id = alloc();
		std::vector<Word> ops{resultTy, id, set, static_cast<Word>(instr)};
		ops.insert(ops.end(), args.begin(), args.end());
		body.opSpan(spv::Op::OpExtInst, ops);
		return id;
	}

	Word binOp(spv::Op opcode, Word resultTy, Word a, Word b)
	{
		const Word id = alloc();
		body.op(opcode, {resultTy, id, a, b});
		return id;
	}

	Word unaryOp(spv::Op opcode, Word resultTy, Word a)
	{
		const Word id = alloc();
		body.op(opcode, {resultTy, id, a});
		return id;
	}

	Word extract(Word resultTy, Word vec, Word component)
	{
		const Word id = alloc();
		body.op(spv::Op::OpCompositeExtract, {resultTy, id, vec, component});
		return id;
	}

	Word construct(Word resultTy, std::initializer_list<Word> components)
	{
		const Word id = alloc();
		std::vector<Word> ops{resultTy, id};
		ops.insert(ops.end(), components.begin(), components.end());
		body.opSpan(spv::Op::OpCompositeConstruct, ops);
		return id;
	}

	Word splat3(Word s) { return construct(vec3Ty, {s, s, s}); }
	Word splat4(Word s) { return construct(vec4Ty, {s, s, s, s}); }

	Word selectFloat(Word cond, Word a, Word b)
	{
		const Word id = alloc();
		body.op(spv::Op::OpSelect, {floatTy, id, cond, a, b});
		return id;
	}

	Word srgbChannelToLinear(Word c)
	{
		const Word safe = extInst(floatTy, GLSLstd450FMax, {c, constFloat(0.0f)});
		const Word isLow = binOp(spv::Op::OpFOrdLessThanEqual, boolTy, safe, constFloat(0.04045f));
		const Word lowVal = binOp(spv::Op::OpFDiv, floatTy, safe, constFloat(12.92f));
		const Word shifted = binOp(spv::Op::OpFDiv, floatTy,
				binOp(spv::Op::OpFAdd, floatTy, safe, constFloat(0.055f)), constFloat(1.055f));
		const Word highVal = extInst(floatTy, GLSLstd450Pow, {shifted, constFloat(2.4f)});
		return selectFloat(isLow, lowVal, highVal);
	}

	Word linearChannelToSrgb(Word c)
	{
		const Word safe = extInst(floatTy, GLSLstd450FMax, {c, constFloat(0.0f)});
		const Word isLow =
				binOp(spv::Op::OpFOrdLessThanEqual, boolTy, safe, constFloat(0.0031308f));
		const Word lowVal = binOp(spv::Op::OpFMul, floatTy, safe, constFloat(12.92f));
		const Word root =
				extInst(floatTy, GLSLstd450Pow, {safe, constFloat(1.0f / 2.4f)});
		const Word highVal = binOp(spv::Op::OpFSub, floatTy,
				binOp(spv::Op::OpFMul, floatTy, root, constFloat(1.055f)), constFloat(0.055f));
		return selectFloat(isLow, lowVal, highVal);
	}

	Word normalizeOr(Word v, Word fallback)
	{
		const Word lenSq = binOp(spv::Op::OpDot, floatTy, v, v);
		const Word valid = binOp(spv::Op::OpFOrdGreaterThan, boolTy, lenSq, constFloat(1e-8f));
		const Word safeLenSq = extInst(floatTy, GLSLstd450FMax, {lenSq, constFloat(1e-8f)});
		const Word invLen = binOp(spv::Op::OpFDiv, floatTy, constFloat(1.0f),
				extInst(floatTy, GLSLstd450Sqrt, {safeLenSq}));
		const Word normV = binOp(spv::Op::OpVectorTimesScalar, vec3Ty, v, invLen);
		const Word bvec = construct(bvec3Ty, {valid, valid, valid});
		const Word id = alloc();
		body.op(spv::Op::OpSelect, {vec3Ty, id, bvec, normV, fallback});
		return id;
	}

	const Link* activeIncoming(std::uint32_t nodeId, std::uint8_t port) const
	{
		return findIncomingLink(activeLinks != nullptr ? *activeLinks : flat.links, nodeId, port);
	}

	std::optional<std::uint32_t> resourceParamOfInput(std::uint32_t nodeId, std::uint8_t port) const
	{
		const Link* l = activeIncoming(nodeId, port);
		if (l == nullptr) {
			return std::nullopt;
		}
		const auto it = resourceParamByPort.find(portKey(l->fromNode, l->fromPort));
		if (it == resourceParamByPort.end()) {
			return std::nullopt;
		}
		return it->second;
	}

	std::optional<Word> inputIfLinked(std::uint32_t nodeId, std::uint8_t port) const
	{
		const Link* l = activeIncoming(nodeId, port);
		if (l == nullptr) {
			return std::nullopt;
		}
		const auto it = valueIds.find(portKey(l->fromNode, l->fromPort));
		if (it == valueIds.end()) {
			return std::nullopt;
		}
		return it->second;
	}

	Word inputOr(std::uint32_t nodeId, std::uint8_t port, Word fallback) const
	{
		const auto v = inputIfLinked(nodeId, port);
		return v.has_value() ? *v : fallback;
	}

	void setOut(std::uint32_t nodeId, std::uint8_t port, Word id)
	{
		valueIds[portKey(nodeId, port)] = id;
	}

	Word loadVertexAttr(std::uint32_t location, Word ty, const char* name)
	{
		Word varId = 0;
		if (const auto it = vertexInputVars.find(location); it != vertexInputVars.end()) {
			varId = it->second;
		} else {
			varId = alloc();
			const Word pTy = ptrType(spv::StorageClass::Input, ty);
			typesConstsVars.op(spv::Op::OpVariable,
					{pTy, varId, Spirv::word(spv::StorageClass::Input)});
			decorations.op(spv::Op::OpDecorate,
					{varId, Spirv::word(spv::Decoration::Location), location});
			names.opWithName(spv::Op::OpName, {}, varId, name);
			vertexInputVars[location] = varId;
			interfaceVars.push_back(varId);
		}
		const Word res = alloc();
		body.op(spv::Op::OpLoad, {ty, res, varId});
		return res;
	}

	Word loadVertexIndexAsFloat()
	{
		if (vertexIndexVar == 0) {
			vertexIndexVar = alloc();
			const Word pTy = ptrType(spv::StorageClass::Input, uintTy);
			typesConstsVars.op(spv::Op::OpVariable,
					{pTy, vertexIndexVar, Spirv::word(spv::StorageClass::Input)});
			decorations.op(spv::Op::OpDecorate,
					{vertexIndexVar, Spirv::word(spv::Decoration::BuiltIn),
							Spirv::word(spv::BuiltIn::VertexIndex)});
			names.opWithName(spv::Op::OpName, {}, vertexIndexVar, "gl_VertexIndex");
			interfaceVars.push_back(vertexIndexVar);
		}
		const Word loaded = unaryOp(spv::Op::OpLoad, uintTy, vertexIndexVar);
		return unaryOp(spv::Op::OpConvertUToF, floatTy, loaded);
	}

	Word identityMat4()
	{
		const Word c0 = constVec4(1.0f, 0.0f, 0.0f, 0.0f);
		const Word c1 = constVec4(0.0f, 1.0f, 0.0f, 0.0f);
		const Word c2 = constVec4(0.0f, 0.0f, 1.0f, 0.0f);
		const Word c3 = constVec4(0.0f, 0.0f, 0.0f, 1.0f);
		const Word id = alloc();
		typesConstsVars.op(spv::Op::OpConstantComposite, {mat4Ty, id, c0, c1, c2, c3});
		return id;
	}

	void ensureVertexFrameUbo()
	{
		if (vertexFrameUboVar != 0) {
			return;
		}
		layout.usesVertexFrameUniforms = true;
		const Word structTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeStruct, {structTy, mat4Ty});
		decorations.op(spv::Op::OpDecorate, {structTy, Spirv::word(spv::Decoration::Block)});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::Offset), 0u});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::ColMajor)});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::MatrixStride), 16u});
		names.opWithName(spv::Op::OpName, {}, structTy, "VertexFrameUniforms");
		names.opMemberName(structTy, 0u, "viewProjection");

		const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
		vertexFrameUboVar = alloc();
		typesConstsVars.op(spv::Op::OpVariable,
				{pStruct, vertexFrameUboVar, Spirv::word(spv::StorageClass::Uniform)});
		decorations.op(spv::Op::OpDecorate,
				{vertexFrameUboVar, Spirv::word(spv::Decoration::DescriptorSet),
						options.uniformDescriptorSet});
		decorations.op(spv::Op::OpDecorate,
				{vertexFrameUboVar, Spirv::word(spv::Decoration::Binding),
						options.vertexFrameUniformBinding});
		names.opWithName(spv::Op::OpName, {}, vertexFrameUboVar, "vertexFrameUniforms");
	}

	void ensureVertexObjectUbo()
	{
		if (vertexObjectUboVar != 0) {
			return;
		}
		layout.usesVertexObjectUniforms = true;
		const Word structTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeStruct, {structTy, mat4Ty, vec4Ty});
		decorations.op(spv::Op::OpDecorate, {structTy, Spirv::word(spv::Decoration::Block)});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::Offset), 0u});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::ColMajor)});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 0u, Spirv::word(spv::Decoration::MatrixStride), 16u});
		decorations.op(spv::Op::OpMemberDecorate,
				{structTy, 1u, Spirv::word(spv::Decoration::Offset), 64u});
		names.opWithName(spv::Op::OpName, {}, structTy, "VertexObjectUniforms");
		names.opMemberName(structTy, 0u, "objectModel");
		names.opMemberName(structTy, 1u, "objectTint");

		const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
		vertexObjectUboVar = alloc();
		typesConstsVars.op(spv::Op::OpVariable,
				{pStruct, vertexObjectUboVar, Spirv::word(spv::StorageClass::Uniform)});
		decorations.op(spv::Op::OpDecorate,
				{vertexObjectUboVar, Spirv::word(spv::Decoration::DescriptorSet),
						options.uniformDescriptorSet});
		decorations.op(spv::Op::OpDecorate,
				{vertexObjectUboVar, Spirv::word(spv::Decoration::Binding),
						options.vertexObjectUniformBinding});
		names.opWithName(spv::Op::OpName, {}, vertexObjectUboVar, "vertexObjectUniforms");
	}

	Word loadFragCoord()
	{
		if (fragCoordVar == 0) {
			fragCoordVar = alloc();
			const Word pTy = ptrType(spv::StorageClass::Input, vec4Ty);
			typesConstsVars.op(spv::Op::OpVariable,
					{pTy, fragCoordVar, Spirv::word(spv::StorageClass::Input)});
			decorations.op(spv::Op::OpDecorate,
					{fragCoordVar, Spirv::word(spv::Decoration::BuiltIn),
							Spirv::word(spv::BuiltIn::FragCoord)});
			names.opWithName(spv::Op::OpName, {}, fragCoordVar, "gl_FragCoord");
			interfaceVars.push_back(fragCoordVar);
		}
		return unaryOp(spv::Op::OpLoad, vec4Ty, fragCoordVar);
	}

	void ensureForwardFrameUbo()
	{
		if (forwardFrameUboVar != 0) {
			return;
		}
		layout.usesForwardFrameUniforms = true;
		const Word structTy = alloc();
		// Matches Lotte::Gfx::FrameUniforms (LteForwardPass.hpp) contiguously through shadowAtlas (offset 944).
		const Word padArrTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeArray, {padArrTy, vec4Ty, constUint(24u)});
		decorations.op(spv::Op::OpDecorate,
				{padArrTy, Spirv::word(spv::Decoration::ArrayStride), 16u});

		std::vector<Word> members = {
			structTy,
			mat4Ty,   // 0: viewProjection (0)
			mat4Ty,   // 1: lightViewProjection (64)
			mat4Ty,   // 2: lightViewProjection1 (128)
			mat4Ty,   // 3: lightViewProjection2 (192)
			vec4Ty,   // 4: lightDirection (256)
			vec4Ty,   // 5: lightColour (272)
			vec4Ty,   // 6: ambient (288)
			vec4Ty,   // 7: cameraPosition (304)
			vec4Ty,   // 8: shadowParameters (320)
			vec4Ty,   // 9: shadowCascadeSplits (336)
			mat4Ty,   // 10: spotViewProjection (352)
			vec4Ty,   // 11: spotShadowParameters (416)
			vec4Ty,   // 12: fogParameters (432)
			vec4Ty,   // 13: environmentParameters (448)
			padArrTy, // 14: pointViewProjection[6] (464..847)
			vec4Ty,   // 15: pointShadowParameters (848)
			vec4Ty,   // 16: alphaTestParameters (864)
			vec4Ty,   // 17: worldOrigin (880)
			vec4Ty,   // 18: probeBoundsMin (896)
			vec4Ty,   // 19: probeBoundsMax (912)
			vec4Ty,   // 20: probeCounts (928)
			vec4Ty,   // 21: shadowAtlas (944)
		};
		typesConstsVars.opSpan(spv::Op::OpTypeStruct, members);
		decorations.op(spv::Op::OpDecorate, {structTy, Spirv::word(spv::Decoration::Block)});

		const auto decorateMat = [&](Word m, Word offset) {
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, m, Spirv::word(spv::Decoration::Offset), offset});
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, m, Spirv::word(spv::Decoration::ColMajor)});
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, m, Spirv::word(spv::Decoration::MatrixStride), 16u});
		};
		const auto decorateVec = [&](Word m, Word offset) {
			decorations.op(spv::Op::OpMemberDecorate,
					{structTy, m, Spirv::word(spv::Decoration::Offset), offset});
		};
		decorateMat(0u, 0u);
		decorateMat(1u, 64u);
		decorateMat(2u, 128u);
		decorateMat(3u, 192u);
		decorateVec(4u, 256u);
		decorateVec(5u, 272u);
		decorateVec(6u, 288u);
		decorateVec(7u, 304u);
		decorateVec(8u, 320u);
		decorateVec(9u, 336u);
		decorateMat(10u, 352u);
		decorateVec(11u, 416u);
		decorateVec(12u, 432u);
		decorateVec(13u, 448u);
		decorateVec(14u, 464u);
		decorateVec(15u, 848u);
		decorateVec(16u, 864u);
		decorateVec(17u, 880u);
		decorateVec(18u, 896u);
		decorateVec(19u, 912u);
		decorateVec(20u, 928u);
		decorateVec(21u, 944u);

		names.opWithName(spv::Op::OpName, {}, structTy, "ForwardFrameUniforms");
		names.opMemberName(structTy, 0u, "viewProjection");
		names.opMemberName(structTy, 1u, "lightViewProjection");
		names.opMemberName(structTy, 2u, "lightViewProjection1");
		names.opMemberName(structTy, 3u, "lightViewProjection2");
		names.opMemberName(structTy, 4u, "lightDirection");
		names.opMemberName(structTy, 5u, "lightColour");
		names.opMemberName(structTy, 6u, "ambient");
		names.opMemberName(structTy, 7u, "cameraPosition");
		names.opMemberName(structTy, 8u, "shadowParameters");
		names.opMemberName(structTy, 9u, "shadowCascadeSplits");
		names.opMemberName(structTy, 10u, "spotViewProjection");
		names.opMemberName(structTy, 11u, "spotShadowParameters");
		names.opMemberName(structTy, 12u, "fogParameters");
		names.opMemberName(structTy, 13u, "environmentParameters");
		names.opMemberName(structTy, 14u, "pointViewProjectionPad");
		names.opMemberName(structTy, 15u, "pointShadowParameters");
		names.opMemberName(structTy, 16u, "alphaTestParameters");
		names.opMemberName(structTy, 17u, "worldOrigin");
		names.opMemberName(structTy, 18u, "probeBoundsMin");
		names.opMemberName(structTy, 19u, "probeBoundsMax");
		names.opMemberName(structTy, 20u, "probeCounts");
		names.opMemberName(structTy, 21u, "shadowAtlas");

		const Word pStruct = ptrType(spv::StorageClass::Uniform, structTy);
		forwardFrameUboVar = alloc();
		typesConstsVars.op(spv::Op::OpVariable,
				{pStruct, forwardFrameUboVar, Spirv::word(spv::StorageClass::Uniform)});
		decorations.op(spv::Op::OpDecorate,
				{forwardFrameUboVar, Spirv::word(spv::Decoration::DescriptorSet),
						options.uniformDescriptorSet});
		decorations.op(spv::Op::OpDecorate,
				{forwardFrameUboVar, Spirv::word(spv::Decoration::Binding),
						options.vertexFrameUniformBinding});
		names.opWithName(spv::Op::OpName, {}, forwardFrameUboVar, "forwardFrameUniforms");
	}

	bool emitNode(const Node& node)
	{
		const Word id = node.id;
		switch (node.kind) {
		case NodeKind::Output:
		case NodeKind::SurfaceOutput:
		case NodeKind::VertexOutput:
		case NodeKind::ForwardOutput:
			return true; // Handled after all producers.

		case NodeKind::Constant:
			setOut(id, 0,
					constVec4(paramOr(node, 0, 0.0f), paramOr(node, 1, 0.0f),
							paramOr(node, 2, 0.0f), paramOr(node, 3, 1.0f)));
			return true;
		case NodeKind::ConstantFloat:
			setOut(id, 0, constFloat(paramOr(node, 0, 0.0f)));
			return true;
		case NodeKind::ConstantVec2:
			setOut(id, 0, constVec2(paramOr(node, 0, 0.0f), paramOr(node, 1, 0.0f)));
			return true;
		case NodeKind::ConstantVec3:
			setOut(id, 0,
					constVec3(paramOr(node, 0, 0.0f), paramOr(node, 1, 0.0f),
							paramOr(node, 2, 0.0f)));
			return true;
		case NodeKind::Time: {
			const Word pVec4 = ptrType(spv::StorageClass::Uniform, vec4Ty);
			const Word ptr = alloc();
			body.op(spv::Op::OpAccessChain, {pVec4, ptr, frameUboVar, constUint(0u)});
			const Word v = unaryOp(spv::Op::OpLoad, vec4Ty, ptr);
			setOut(id, 0, extract(floatTy, v, 0u));
			return true;
		}
		case NodeKind::TexCoord:
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				setOut(id, 0, loadStageAttr(StageAttr::Uv0));
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				setOut(id, 1, loadStageAttr(StageAttr::Uv1));
			}
			return true;
		case NodeKind::Geometry:
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				setOut(id, 0, loadStageAttr(StageAttr::WorldPosition));
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				setOut(id, 1, loadStageAttr(StageAttr::Normal));
			}
			if (usedOutputs.count(portKey(id, 2)) != 0) {
				setOut(id, 2, loadStageAttr(StageAttr::Tangent));
			}
			if (usedOutputs.count(portKey(id, 3)) != 0) {
				setOut(id, 3, loadStageAttr(StageAttr::Colour));
			}
			if (usedOutputs.count(portKey(id, 4)) != 0) {
				setOut(id, 4, loadStageAttr(StageAttr::ObjectPosition));
			}
			return true;
		case NodeKind::UniformParam: {
			const std::uint32_t p = paramIndexOf(node);
			const std::uint32_t slot = uniformSlots.at(p);
			const Word pVec4 = ptrType(spv::StorageClass::Uniform, vec4Ty);
			const Word ptr = alloc();
			body.op(spv::Op::OpAccessChain,
					{pVec4, ptr, materialUboVar, constUint(0u), constUint(slot)});
			const Word v = unaryOp(spv::Op::OpLoad, vec4Ty, ptr);
			setOut(id, 0, v);
			setOut(id, 1, extract(floatTy, v, 0u));
			return true;
		}
		case NodeKind::TextureInput:
		case NodeKind::TextureCubeInput:
		case NodeKind::Texture2DArrayInput:
		case NodeKind::StorageBufferInput:
			resourceParamByPort[portKey(id, 0)] = paramIndexOf(node);
			return true; // Paired at sample / load sites and forwarded across loops.

		case NodeKind::GroupInput:
		case NodeKind::GroupOutput:
			return true; // Wired by RepeatLoop emitter.

		case NodeKind::TextureSample: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "TextureSample texture input must come from a TextureInput node";
				return false;
			}
			const auto [imgVar, smpVar] = textureVars.at(*pOpt);
			const Word img = unaryOp(spv::Op::OpLoad, image2DTy, imgVar);
			const Word smp = unaryOp(spv::Op::OpLoad, samplerTy, smpVar);
			const Word combined = binOp(spv::Op::OpSampledImage, sampledImage2DTy, img, smp);
			if (options.stage == Stage::Vertex) {
				const Word uv = inputOr(id, 1, constVec2(0.0f, 0.0f));
				const Word res = alloc();
				body.op(spv::Op::OpImageSampleExplicitLod,
						{vec4Ty, res, combined, uv,
								Spirv::word(spv::ImageOperandsMask::Lod), constFloat(0.0f)});
				setOut(id, 0, res);
			} else {
				const Word uv = inputOr(id, 1, loadStageAttr(StageAttr::Uv0));
				setOut(id, 0, binOp(spv::Op::OpImageSampleImplicitLod, vec4Ty, combined, uv));
			}
			return true;
		}

		case NodeKind::TextureSampleLod: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "TextureSampleLod texture input must come from a TextureInput node";
				return false;
			}
			const auto [imgVar, smpVar] = textureVars.at(*pOpt);
			const Word img = unaryOp(spv::Op::OpLoad, image2DTy, imgVar);
			const Word smp = unaryOp(spv::Op::OpLoad, samplerTy, smpVar);
			const Word combined = binOp(spv::Op::OpSampledImage, sampledImage2DTy, img, smp);
			const Word uv = options.stage == Stage::Vertex
					? inputOr(id, 1, constVec2(0.0f, 0.0f))
					: inputOr(id, 1, loadStageAttr(StageAttr::Uv0));
			const Word lod = inputOr(id, 2, constFloat(0.0f));
			const Word res = alloc();
			body.op(spv::Op::OpImageSampleExplicitLod,
					{vec4Ty, res, combined, uv,
							Spirv::word(spv::ImageOperandsMask::Lod), lod});
			setOut(id, 0, res);
			return true;
		}

		case NodeKind::SampleCubeLod: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "SampleCubeLod texture input must come from a TextureCubeInput node";
				return false;
			}
			const auto [imgVar, smpVar] = textureVars.at(*pOpt);
			const Word img = unaryOp(spv::Op::OpLoad, imageCubeTy, imgVar);
			const Word smp = unaryOp(spv::Op::OpLoad, samplerTy, smpVar);
			const Word combined = binOp(spv::Op::OpSampledImage, sampledImageCubeTy, img, smp);
			const Word dir = inputOr(id, 1, constVec3(0.0f, 1.0f, 0.0f));
			const Word lod = inputOr(id, 2, constFloat(0.0f));
			const Word res = alloc();
			body.op(spv::Op::OpImageSampleExplicitLod,
					{vec4Ty, res, combined, dir,
							Spirv::word(spv::ImageOperandsMask::Lod), lod});
			setOut(id, 0, res);
			return true;
		}

		case NodeKind::SampleTexture2DArrayLod: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "SampleTexture2DArrayLod texture input must come from a Texture2DArrayInput node";
				return false;
			}
			const auto [imgVar, smpVar] = textureVars.at(*pOpt);
			const Word img = unaryOp(spv::Op::OpLoad, image2DArrayTy, imgVar);
			const Word smp = unaryOp(spv::Op::OpLoad, samplerTy, smpVar);
			const Word combined = binOp(spv::Op::OpSampledImage, sampledImage2DArrayTy, img, smp);
			const Word uv = inputOr(id, 1, constVec2(0.0f, 0.0f));
			const Word layer = inputOr(id, 2, constFloat(0.0f));
			const Word lod = inputOr(id, 3, constFloat(0.0f));
			const Word coord = construct(vec3Ty,
					{extract(floatTy, uv, 0), extract(floatTy, uv, 1), layer});
			const Word res = alloc();
			body.op(spv::Op::OpImageSampleExplicitLod,
					{vec4Ty, res, combined, coord,
							Spirv::word(spv::ImageOperandsMask::Lod), lod});
			setOut(id, 0, res);
			return true;
		}

		case NodeKind::StorageBufferLoadVec4: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "StorageBufferLoadVec4 input must come from a StorageBufferInput node";
				return false;
			}
			const auto [bufVar, isUint] = ssboVars.at(*pOpt);
			if (isUint) {
				error = "StorageBufferLoadVec4 cannot load from a uint[] storage buffer";
				return false;
			}
			const Word safeIdx = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 1, constFloat(0.0f)), constFloat(0.0f)});
			const Word idxU = unaryOp(spv::Op::OpConvertFToU, uintTy, safeIdx);
			const Word pVec4 = ptrType(spv::StorageClass::Uniform, vec4Ty);
			const Word ptr = alloc();
			body.op(spv::Op::OpAccessChain, {pVec4, ptr, bufVar, constUint(0u), idxU});
			setOut(id, 0, unaryOp(spv::Op::OpLoad, vec4Ty, ptr));
			return true;
		}

		case NodeKind::StorageBufferLoadUint: {
			const auto pOpt = resourceParamOfInput(id, 0);
			if (!pOpt.has_value()) {
				error = "StorageBufferLoadUint input must come from a StorageBufferInput node";
				return false;
			}
			const auto [bufVar, isUint] = ssboVars.at(*pOpt);
			if (!isUint) {
				error = "StorageBufferLoadUint cannot load from a vec4[] storage buffer";
				return false;
			}
			const Word safeIdx = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 1, constFloat(0.0f)), constFloat(0.0f)});
			const Word idxU = unaryOp(spv::Op::OpConvertFToU, uintTy, safeIdx);
			const Word pUint = ptrType(spv::StorageClass::Uniform, uintTy);
			const Word ptr = alloc();
			body.op(spv::Op::OpAccessChain, {pUint, ptr, bufVar, constUint(0u), idxU});
			const Word loaded = unaryOp(spv::Op::OpLoad, uintTy, ptr);
			setOut(id, 0, unaryOp(spv::Op::OpConvertUToF, floatTy, loaded));
			return true;
		}

		case NodeKind::RepeatLoop: {
			const CompositeNodeDef* bodyGroup = findGroup(flat, node.groupName);
			if (bodyGroup == nullptr) {
				error = "flattened RepeatLoop references missing body group: " + node.groupName;
				return false;
			}
			const float maxRaw = paramOr(node, 0, 64.0f);
			const std::uint32_t maxIter = maxRaw > 0.0f
					? static_cast<std::uint32_t>(std::lround(maxRaw))
					: 64u;
			const Word safeCountF = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 0, constFloat(0.0f)), constFloat(0.0f)});
			const Word countRawU = unaryOp(spv::Op::OpConvertFToU, uintTy, safeCountF);
			const Word maxConst = constUint(maxIter);
			const Word isOver = binOp(spv::Op::OpUGreaterThan, boolTy, countRawU, maxConst);
			const Word countU = alloc();
			body.op(spv::Op::OpSelect, {uintTy, countU, isOver, maxConst, countRawU});
			const Word initState = inputOr(id, 1, constVec4(0.0f, 0.0f, 0.0f, 0.0f));

			// Capture invariant inputs (ports >= 2) from the enclosing scope before switching state.
			std::vector<std::optional<Word>> invValues(bodyGroup->inputs.size());
			std::vector<std::optional<std::uint32_t>> invResources(bodyGroup->inputs.size());
			for (std::size_t p = 2; p < bodyGroup->inputs.size(); ++p) {
				const auto up = static_cast<std::uint8_t>(p);
				invValues[p] = inputIfLinked(id, up);
				invResources[p] = resourceParamOfInput(id, up);
			}

			const Word preheaderLabel = currentBlockLabel;
			const Word headerLabel = alloc();
			const Word bodyLabel = alloc();
			const Word continueLabel = alloc();
			const Word mergeLabel = alloc();
			const Word iPhi = alloc();
			const Word statePhi = alloc();
			const Word iFloat = alloc();

			// Emit the loop body into a temporary section so nextState is known for header OpPhi.
			SpirvSection outerBody = std::move(body);
			body = SpirvSection{};
			const auto savedValues = std::move(valueIds);
			const auto savedResources = std::move(resourceParamByPort);
			const auto savedUsed = std::move(usedOutputs);
			const auto savedLinks = activeLinks;
			const Word savedBlockLabel = currentBlockLabel;

			valueIds.clear();
			resourceParamByPort.clear();
			usedOutputs.clear();
			activeLinks = &bodyGroup->links;
			currentBlockLabel = bodyLabel;

			for (const Link& l : bodyGroup->links) {
				usedOutputs.insert(portKey(l.fromNode, l.fromPort));
			}

			// Seed GroupInput outputs inside the loop body.
			for (const Node& bn : bodyGroup->nodes) {
				if (bn.kind == NodeKind::GroupInput) {
					body.op(spv::Op::OpConvertUToF, {floatTy, iFloat, iPhi});
					setOut(bn.id, 0, iFloat);
					setOut(bn.id, 1, statePhi);
					for (std::size_t p = 2; p < bodyGroup->inputs.size(); ++p) {
						const auto up = static_cast<std::uint8_t>(p);
						if (invValues[p].has_value()) {
							setOut(bn.id, up, *invValues[p]);
						}
						if (invResources[p].has_value()) {
							resourceParamByPort[portKey(bn.id, up)] = *invResources[p];
						}
					}
				}
			}

			Word nextState = statePhi;
			bool bodyOk = true;
			for (const Node& bn : bodyGroup->nodes) {
				if (bn.kind == NodeKind::GroupInput || bn.kind == NodeKind::GroupOutput) {
					continue;
				}
				if (!emitNode(bn)) {
					bodyOk = false;
					break;
				}
			}
			if (bodyOk) {
				for (const Node& bn : bodyGroup->nodes) {
					if (bn.kind == NodeKind::GroupOutput) {
						nextState = inputOr(bn.id, 0, statePhi);
						break;
					}
				}
			}

			const Word bodyEndLabel = currentBlockLabel;
			SpirvSection loopBodySec = std::move(body);
			body = std::move(outerBody);
			valueIds = savedValues;
			resourceParamByPort = savedResources;
			usedOutputs = savedUsed;
			activeLinks = savedLinks;
			currentBlockLabel = savedBlockLabel;
			if (!bodyOk) {
				return false;
			}
			(void)bodyEndLabel;

			// Emit structured Vulkan 1.0 loop CFG with OpLoopMerge and header OpPhi.
			const Word iNext = alloc();
			body.op(spv::Op::OpBranch, {headerLabel});
			body.op(spv::Op::OpLabel, {headerLabel});
			body.op(spv::Op::OpPhi, {uintTy, iPhi, constUint(0u), preheaderLabel, iNext, continueLabel});
			body.op(spv::Op::OpPhi, {vec4Ty, statePhi, initState, preheaderLabel, nextState, continueLabel});
			const Word cond = binOp(spv::Op::OpULessThan, boolTy, iPhi, countU);
			body.op(spv::Op::OpLoopMerge,
					{mergeLabel, continueLabel, Spirv::word(spv::LoopControlMask::MaskNone)});
			body.op(spv::Op::OpBranchConditional, {cond, bodyLabel, mergeLabel});

			body.op(spv::Op::OpLabel, {bodyLabel});
			body.words.insert(body.words.end(), loopBodySec.words.begin(), loopBodySec.words.end());
			body.op(spv::Op::OpBranch, {continueLabel});

			body.op(spv::Op::OpLabel, {continueLabel});
			body.op(spv::Op::OpIAdd, {uintTy, iNext, iPhi, constUint(1u)});
			body.op(spv::Op::OpBranch, {headerLabel});

			body.op(spv::Op::OpLabel, {mergeLabel});
			currentBlockLabel = mergeLabel;
			setOut(id, 0, statePhi);
			return true;
		}

		// --- Additional math & derivatives ---
		case NodeKind::FloatMod: {
			const Word a = inputOr(id, 0, constFloat(0.0f));
			const Word b = inputOr(id, 1, constFloat(1.0f));
			const Word absB = extInst(floatTy, GLSLstd450FAbs, {b});
			const Word safeAbsB = extInst(floatTy, GLSLstd450FMax, {absB, constFloat(1e-6f)});
			const Word isNeg = binOp(spv::Op::OpFOrdLessThan, boolTy, b, constFloat(0.0f));
			const Word safeB = selectFloat(isNeg, unaryOp(spv::Op::OpFNegate, floatTy, safeAbsB), safeAbsB);
			const Word q = extInst(floatTy, GLSLstd450Floor, {binOp(spv::Op::OpFDiv, floatTy, a, safeB)});
			setOut(id, 0, binOp(spv::Op::OpFSub, floatTy, a, binOp(spv::Op::OpFMul, floatTy, safeB, q)));
			return true;
		}
		case NodeKind::FloatAtan2:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450Atan2,
							{inputOr(id, 0, constFloat(0.0f)), inputOr(id, 1, constFloat(1.0f))}));
			return true;
		case NodeKind::Vec3Refract:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450Refract,
							{inputOr(id, 0, constVec3(0.0f, -1.0f, 0.0f)),
									inputOr(id, 1, constVec3(0.0f, 1.0f, 0.0f)),
									inputOr(id, 2, constFloat(1.0f / 1.5f))}));
			return true;
		case NodeKind::DdxFloat:
			setOut(id, 0, unaryOp(spv::Op::OpDPdx, floatTy, inputOr(id, 0, constFloat(0.0f))));
			return true;
		case NodeKind::DdyFloat:
			setOut(id, 0, unaryOp(spv::Op::OpDPdy, floatTy, inputOr(id, 0, constFloat(0.0f))));
			return true;
		case NodeKind::FloatAcos: {
			const Word clamped = extInst(floatTy, GLSLstd450FClamp,
					{inputOr(id, 0, constFloat(1.0f)), constFloat(-1.0f), constFloat(1.0f)});
			setOut(id, 0, extInst(floatTy, GLSLstd450Acos, {clamped}));
			return true;
		}
		case NodeKind::FloatTan:
			setOut(id, 0, extInst(floatTy, GLSLstd450Tan, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatAsin: {
			const Word clamped = extInst(floatTy, GLSLstd450FClamp,
					{inputOr(id, 0, constFloat(0.0f)), constFloat(-1.0f), constFloat(1.0f)});
			setOut(id, 0, extInst(floatTy, GLSLstd450Asin, {clamped}));
			return true;
		}
		case NodeKind::FloatAtan:
			setOut(id, 0, extInst(floatTy, GLSLstd450Atan, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatCeil:
			setOut(id, 0, extInst(floatTy, GLSLstd450Ceil, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatRound:
			setOut(id, 0, extInst(floatTy, GLSLstd450RoundEven, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatSign:
			setOut(id, 0, extInst(floatTy, GLSLstd450FSign, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::Vec3Distance:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450Distance,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Project: {
			const Word a = inputOr(id, 0, constVec3(0, 0, 0));
			const Word b = inputOr(id, 1, constVec3(1, 0, 0));
			const Word denom = extInst(floatTy, GLSLstd450FMax,
					{binOp(spv::Op::OpDot, floatTy, b, b), constFloat(1e-12f)});
			const Word scale = binOp(spv::Op::OpFDiv, floatTy,
					binOp(spv::Op::OpDot, floatTy, a, b), denom);
			setOut(id, 0, binOp(spv::Op::OpVectorTimesScalar, vec3Ty, b, scale));
			return true;
		}
		case NodeKind::Vec3Floor:
			setOut(id, 0, extInst(vec3Ty, GLSLstd450Floor, {inputOr(id, 0, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Fract:
			setOut(id, 0, extInst(vec3Ty, GLSLstd450Fract, {inputOr(id, 0, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Abs:
			setOut(id, 0, extInst(vec3Ty, GLSLstd450FAbs, {inputOr(id, 0, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Min:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450FMin,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Max:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450FMax,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Clamp:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450FClamp,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(0, 0, 0)),
									inputOr(id, 2, constVec3(1, 1, 1))}));
			return true;
		case NodeKind::Vec3Smoothstep:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450SmoothStep,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(1, 1, 1)),
									inputOr(id, 2, constVec3(0, 0, 0))}));
			return true;

		// --- Transcendental / fast math ---
		case NodeKind::FloatExp:
			setOut(id, 0, extInst(floatTy, GLSLstd450Exp, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatExp2:
			setOut(id, 0, extInst(floatTy, GLSLstd450Exp2, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatLog: {
			const Word safe = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 0, constFloat(1.0f)), constFloat(1e-6f)});
			setOut(id, 0, extInst(floatTy, GLSLstd450Log, {safe}));
			return true;
		}
		case NodeKind::FloatRsqrt: {
			const Word safe = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 0, constFloat(1.0f)), constFloat(1e-12f)});
			setOut(id, 0, extInst(floatTy, GLSLstd450InverseSqrt, {safe}));
			return true;
		}

		// --- Branchless SSA selection and comparison ---
		case NodeKind::FloatLessThan: {
			const Word cond = binOp(spv::Op::OpFOrdLessThan, boolTy,
					inputOr(id, 0, constFloat(0.0f)), inputOr(id, 1, constFloat(0.0f)));
			setOut(id, 0, selectFloat(cond, constFloat(1.0f), constFloat(0.0f)));
			return true;
		}
		case NodeKind::FloatSelect: {
			const Word cond = binOp(spv::Op::OpFOrdGreaterThan, boolTy,
					inputOr(id, 0, constFloat(0.0f)), constFloat(0.5f));
			setOut(id, 0,
					selectFloat(cond, inputOr(id, 1, constFloat(0.0f)),
							inputOr(id, 2, constFloat(0.0f))));
			return true;
		}
		case NodeKind::Vec3Select: {
			const Word cond = binOp(spv::Op::OpFOrdGreaterThan, boolTy,
					inputOr(id, 0, constFloat(0.0f)), constFloat(0.5f));
			const Word bv = construct(bvec3Ty, {cond, cond, cond});
			const Word res = alloc();
			body.op(spv::Op::OpSelect,
					{vec3Ty, res, bv, inputOr(id, 1, constVec3(0, 0, 0)),
							inputOr(id, 2, constVec3(0, 0, 0))});
			setOut(id, 0, res);
			return true;
		}
		case NodeKind::Vec4Select: {
			const Word cond = binOp(spv::Op::OpFOrdGreaterThan, boolTy,
					inputOr(id, 0, constFloat(0.0f)), constFloat(0.5f));
			const Word bv = construct(bvec4Ty, {cond, cond, cond, cond});
			const Word res = alloc();
			body.op(spv::Op::OpSelect,
					{vec4Ty, res, bv, inputOr(id, 1, constVec4(0, 0, 0, 0)),
							inputOr(id, 2, constVec4(0, 0, 0, 0))});
			setOut(id, 0, res);
			return true;
		}

		// --- Fragment hardware inputs and derivatives ---
		case NodeKind::ScreenPosition: {
			const Word fc = loadFragCoord();
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				setOut(id, 0,
						construct(vec2Ty, {extract(floatTy, fc, 0), extract(floatTy, fc, 1)}));
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				setOut(id, 1, extract(floatTy, fc, 2));
			}
			return true;
		}
		case NodeKind::DdxVec3:
			setOut(id, 0, unaryOp(spv::Op::OpDPdx, vec3Ty, inputOr(id, 0, constVec3(0, 0, 0))));
			return true;
		case NodeKind::DdyVec3:
			setOut(id, 0, unaryOp(spv::Op::OpDPdy, vec3Ty, inputOr(id, 0, constVec3(0, 0, 0))));
			return true;
		case NodeKind::DdxVec2:
			setOut(id, 0, unaryOp(spv::Op::OpDPdx, vec2Ty, inputOr(id, 0, constVec2(0, 0))));
			return true;
		case NodeKind::DdyVec2:
			setOut(id, 0, unaryOp(spv::Op::OpDPdy, vec2Ty, inputOr(id, 0, constVec2(0, 0))));
			return true;

		// --- Lotte forward FrameUniforms (`b0`) ---
		case NodeKind::FrameLighting: {
			const auto loadVec4 = [&](Word member) {
				ensureForwardFrameUbo();
				const Word pVec4 = ptrType(spv::StorageClass::Uniform, vec4Ty);
				const Word ptr = alloc();
				body.op(spv::Op::OpAccessChain, {pVec4, ptr, forwardFrameUboVar, constUint(member)});
				return unaryOp(spv::Op::OpLoad, vec4Ty, ptr);
			};
			const auto loadMat4 = [&](Word member) {
				ensureForwardFrameUbo();
				const Word pMat4 = ptrType(spv::StorageClass::Uniform, mat4Ty);
				const Word ptr = alloc();
				body.op(spv::Op::OpAccessChain, {pMat4, ptr, forwardFrameUboVar, constUint(member)});
				return unaryOp(spv::Op::OpLoad, mat4Ty, ptr);
			};
			const auto xyz = [&](Word v) {
				return construct(vec3Ty,
						{extract(floatTy, v, 0), extract(floatTy, v, 1), extract(floatTy, v, 2)});
			};
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				setOut(id, 0, xyz(loadVec4(4u))); // lightDirection.xyz
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				setOut(id, 1, xyz(loadVec4(5u))); // lightColour.rgb
			}
			if (usedOutputs.count(portKey(id, 2)) != 0 ||
					usedOutputs.count(portKey(id, 3)) != 0) {
				const Word amb = loadVec4(6u);
				if (usedOutputs.count(portKey(id, 2)) != 0) {
					setOut(id, 2, xyz(amb)); // ambient.rgb
				}
				if (usedOutputs.count(portKey(id, 3)) != 0) {
					setOut(id, 3, extract(floatTy, amb, 3)); // ambient.a
				}
			}
			if (usedOutputs.count(portKey(id, 4)) != 0) {
				setOut(id, 4, xyz(loadVec4(7u))); // cameraPosition.xyz
			}
			if (usedOutputs.count(portKey(id, 5)) != 0 ||
					usedOutputs.count(portKey(id, 6)) != 0) {
				const Word fog = loadVec4(12u);
				if (usedOutputs.count(portKey(id, 5)) != 0) {
					setOut(id, 5, xyz(fog)); // fogParameters.rgb
				}
				if (usedOutputs.count(portKey(id, 6)) != 0) {
					setOut(id, 6, extract(floatTy, fog, 3)); // fogParameters.a
				}
			}
			if (usedOutputs.count(portKey(id, 7)) != 0) {
				setOut(id, 7, loadMat4(1u)); // lightViewProjection
			}
			if (usedOutputs.count(portKey(id, 8)) != 0) {
				setOut(id, 8, loadVec4(8u)); // shadowParameters
			}
			if (usedOutputs.count(portKey(id, 9)) != 0) {
				setOut(id, 9, loadVec4(13u)); // environmentParameters
			}
			if (usedOutputs.count(portKey(id, 10)) != 0) {
				setOut(id, 10, loadVec4(9u)); // shadowCascadeSplits
			}
			if (usedOutputs.count(portKey(id, 11)) != 0) {
				setOut(id, 11, loadMat4(2u)); // lightViewProjection1
			}
			if (usedOutputs.count(portKey(id, 12)) != 0) {
				setOut(id, 12, loadMat4(3u)); // lightViewProjection2
			}
			if (usedOutputs.count(portKey(id, 13)) != 0) {
				setOut(id, 13, loadMat4(10u)); // spotViewProjection
			}
			if (usedOutputs.count(portKey(id, 14)) != 0) {
				setOut(id, 14, loadVec4(11u)); // spotShadowParameters
			}
			if (usedOutputs.count(portKey(id, 15)) != 0) {
				setOut(id, 15, loadVec4(21u)); // shadowAtlas
			}
			return true;
		}

		// --- Vertex-stage inputs, transforms and matrix math ---
		case NodeKind::VertexInput:
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				setOut(id, 0, loadVertexAttr(0u, vec3Ty, "inPosition"));
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				setOut(id, 1, loadVertexAttr(1u, vec3Ty, "inNormal"));
			}
			if (usedOutputs.count(portKey(id, 2)) != 0) {
				setOut(id, 2, loadVertexAttr(2u, vec4Ty, "inTangent"));
			}
			if (usedOutputs.count(portKey(id, 3)) != 0) {
				setOut(id, 3, loadVertexAttr(3u, vec4Ty, "inColour"));
			}
			if (usedOutputs.count(portKey(id, 4)) != 0) {
				setOut(id, 4, loadVertexAttr(4u, vec2Ty, "inUv0"));
			}
			if (usedOutputs.count(portKey(id, 5)) != 0) {
				setOut(id, 5, loadVertexAttr(5u, vec2Ty, "inUv1"));
			}
			if (usedOutputs.count(portKey(id, 6)) != 0) {
				setOut(id, 6, loadVertexIndexAsFloat());
			}
			return true;
		case NodeKind::VertexTransform:
			if (usedOutputs.count(portKey(id, 0)) != 0) {
				ensureVertexFrameUbo();
				const Word pMat4 = ptrType(spv::StorageClass::Uniform, mat4Ty);
				const Word ptr = alloc();
				body.op(spv::Op::OpAccessChain, {pMat4, ptr, vertexFrameUboVar, constUint(0u)});
				setOut(id, 0, unaryOp(spv::Op::OpLoad, mat4Ty, ptr));
			}
			if (usedOutputs.count(portKey(id, 1)) != 0) {
				ensureVertexObjectUbo();
				const Word pMat4 = ptrType(spv::StorageClass::Uniform, mat4Ty);
				const Word ptr = alloc();
				body.op(spv::Op::OpAccessChain, {pMat4, ptr, vertexObjectUboVar, constUint(0u)});
				setOut(id, 1, unaryOp(spv::Op::OpLoad, mat4Ty, ptr));
			}
			if (usedOutputs.count(portKey(id, 2)) != 0) {
				ensureVertexObjectUbo();
				const Word pVec4 = ptrType(spv::StorageClass::Uniform, vec4Ty);
				const Word ptr = alloc();
				body.op(spv::Op::OpAccessChain, {pVec4, ptr, vertexObjectUboVar, constUint(1u)});
				setOut(id, 2, unaryOp(spv::Op::OpLoad, vec4Ty, ptr));
			}
			return true;
		case NodeKind::Mat4MulVec4: {
			const Word m = inputOr(id, 0, identityMat4());
			const Word v = inputOr(id, 1, constVec4(0.0f, 0.0f, 0.0f, 1.0f));
			setOut(id, 0, binOp(spv::Op::OpMatrixTimesVector, vec4Ty, m, v));
			return true;
		}
		case NodeKind::Mat4MulPoint: {
			const Word m = inputOr(id, 0, identityMat4());
			const Word p = inputOr(id, 1, constVec3(0.0f, 0.0f, 0.0f));
			const Word p4 = construct(vec4Ty,
					{extract(floatTy, p, 0), extract(floatTy, p, 1), extract(floatTy, p, 2),
							constFloat(1.0f)});
			const Word r4 = binOp(spv::Op::OpMatrixTimesVector, vec4Ty, m, p4);
			setOut(id, 0,
					construct(vec3Ty,
							{extract(floatTy, r4, 0), extract(floatTy, r4, 1),
									extract(floatTy, r4, 2)}));
			return true;
		}
		case NodeKind::Mat4MulDirection: {
			const Word m = inputOr(id, 0, identityMat4());
			const Word d = inputOr(id, 1, constVec3(0.0f, 1.0f, 0.0f));
			const Word d4 = construct(vec4Ty,
					{extract(floatTy, d, 0), extract(floatTy, d, 1), extract(floatTy, d, 2),
							constFloat(0.0f)});
			const Word r4 = binOp(spv::Op::OpMatrixTimesVector, vec4Ty, m, d4);
			setOut(id, 0,
					construct(vec3Ty,
							{extract(floatTy, r4, 0), extract(floatTy, r4, 1),
									extract(floatTy, r4, 2)}));
			return true;
		}

		// --- Vec4 math ---
		case NodeKind::Add:
			setOut(id, 0,
					binOp(spv::Op::OpFAdd, vec4Ty, inputOr(id, 0, constVec4(0, 0, 0, 0)),
							inputOr(id, 1, constVec4(0, 0, 0, 0))));
			return true;
		case NodeKind::Subtract:
			setOut(id, 0,
					binOp(spv::Op::OpFSub, vec4Ty, inputOr(id, 0, constVec4(0, 0, 0, 0)),
							inputOr(id, 1, constVec4(0, 0, 0, 0))));
			return true;
		case NodeKind::Multiply:
			setOut(id, 0,
					binOp(spv::Op::OpFMul, vec4Ty, inputOr(id, 0, constVec4(1, 1, 1, 1)),
							inputOr(id, 1, constVec4(1, 1, 1, 1))));
			return true;
		case NodeKind::Divide:
			setOut(id, 0,
					binOp(spv::Op::OpFDiv, vec4Ty, inputOr(id, 0, constVec4(1, 1, 1, 1)),
							inputOr(id, 1, constVec4(1, 1, 1, 1))));
			return true;
		case NodeKind::Mix:
			setOut(id, 0,
					extInst(vec4Ty, GLSLstd450FMix,
							{inputOr(id, 0, constVec4(0, 0, 0, 0)),
									inputOr(id, 1, constVec4(1, 1, 1, 1)),
									splat4(inputOr(id, 2, constFloat(0.5f)))}));
			return true;
		case NodeKind::Clamp:
			setOut(id, 0,
					extInst(vec4Ty, GLSLstd450FClamp,
							{inputOr(id, 0, constVec4(0, 0, 0, 0)),
									splat4(inputOr(id, 1, constFloat(0.0f))),
									splat4(inputOr(id, 2, constFloat(1.0f)))}));
			return true;

		// --- Float math ---
		case NodeKind::FloatAdd:
			setOut(id, 0,
					binOp(spv::Op::OpFAdd, floatTy, inputOr(id, 0, constFloat(0.0f)),
							inputOr(id, 1, constFloat(0.0f))));
			return true;
		case NodeKind::FloatSubtract:
			setOut(id, 0,
					binOp(spv::Op::OpFSub, floatTy, inputOr(id, 0, constFloat(0.0f)),
							inputOr(id, 1, constFloat(0.0f))));
			return true;
		case NodeKind::FloatMultiply:
			setOut(id, 0,
					binOp(spv::Op::OpFMul, floatTy, inputOr(id, 0, constFloat(1.0f)),
							inputOr(id, 1, constFloat(1.0f))));
			return true;
		case NodeKind::FloatDivide:
			setOut(id, 0,
					binOp(spv::Op::OpFDiv, floatTy, inputOr(id, 0, constFloat(0.0f)),
							inputOr(id, 1, constFloat(1.0f))));
			return true;
		case NodeKind::FloatMin:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450FMin,
							{inputOr(id, 0, constFloat(0.0f)),
									inputOr(id, 1, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatMax:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450FMax,
							{inputOr(id, 0, constFloat(0.0f)),
									inputOr(id, 1, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatClamp:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450FClamp,
							{inputOr(id, 0, constFloat(0.0f)),
									inputOr(id, 1, constFloat(0.0f)),
									inputOr(id, 2, constFloat(1.0f))}));
			return true;
		case NodeKind::FloatMix:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450FMix,
							{inputOr(id, 0, constFloat(0.0f)),
									inputOr(id, 1, constFloat(1.0f)),
									inputOr(id, 2, constFloat(0.5f))}));
			return true;
		case NodeKind::FloatSmoothstep:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450SmoothStep,
							{inputOr(id, 0, constFloat(0.0f)),
									inputOr(id, 1, constFloat(1.0f)),
									inputOr(id, 2, constFloat(0.5f))}));
			return true;
		case NodeKind::FloatPower: {
			const Word safe = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 0, constFloat(1.0f)), constFloat(0.0f)});
			setOut(id, 0,
					extInst(floatTy, GLSLstd450Pow, {safe, inputOr(id, 1, constFloat(1.0f))}));
			return true;
		}
		case NodeKind::FloatSqrt: {
			const Word safe = extInst(floatTy, GLSLstd450FMax,
					{inputOr(id, 0, constFloat(0.0f)), constFloat(0.0f)});
			setOut(id, 0, extInst(floatTy, GLSLstd450Sqrt, {safe}));
			return true;
		}
		case NodeKind::FloatAbs:
			setOut(id, 0, extInst(floatTy, GLSLstd450FAbs, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatFloor:
			setOut(id, 0, extInst(floatTy, GLSLstd450Floor, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatFract:
			setOut(id, 0, extInst(floatTy, GLSLstd450Fract, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatSin:
			setOut(id, 0, extInst(floatTy, GLSLstd450Sin, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatCos:
			setOut(id, 0, extInst(floatTy, GLSLstd450Cos, {inputOr(id, 0, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatStep:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450Step,
							{inputOr(id, 0, constFloat(0.5f)),
									inputOr(id, 1, constFloat(0.0f))}));
			return true;
		case NodeKind::FloatNegate:
			setOut(id, 0, unaryOp(spv::Op::OpFNegate, floatTy, inputOr(id, 0, constFloat(0.0f))));
			return true;
		case NodeKind::FloatOneMinus:
			setOut(id, 0,
					binOp(spv::Op::OpFSub, floatTy, constFloat(1.0f),
							inputOr(id, 0, constFloat(0.0f))));
			return true;

		// --- Vec3 math ---
		case NodeKind::Vec3Add:
			setOut(id, 0,
					binOp(spv::Op::OpFAdd, vec3Ty, inputOr(id, 0, constVec3(0, 0, 0)),
							inputOr(id, 1, constVec3(0, 0, 0))));
			return true;
		case NodeKind::Vec3Subtract:
			setOut(id, 0,
					binOp(spv::Op::OpFSub, vec3Ty, inputOr(id, 0, constVec3(0, 0, 0)),
							inputOr(id, 1, constVec3(0, 0, 0))));
			return true;
		case NodeKind::Vec3Multiply:
			setOut(id, 0,
					binOp(spv::Op::OpFMul, vec3Ty, inputOr(id, 0, constVec3(1, 1, 1)),
							inputOr(id, 1, constVec3(1, 1, 1))));
			return true;
		case NodeKind::Vec3Scale:
			setOut(id, 0,
					binOp(spv::Op::OpVectorTimesScalar, vec3Ty,
							inputOr(id, 0, constVec3(0, 0, 0)),
							inputOr(id, 1, constFloat(1.0f))));
			return true;
		case NodeKind::Vec3Mix:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450FMix,
							{inputOr(id, 0, constVec3(0, 0, 0)),
									inputOr(id, 1, constVec3(1, 1, 1)),
									splat3(inputOr(id, 2, constFloat(0.5f)))}));
			return true;
		case NodeKind::Vec3Dot:
			setOut(id, 0,
					binOp(spv::Op::OpDot, floatTy, inputOr(id, 0, constVec3(0, 0, 0)),
							inputOr(id, 1, constVec3(0, 0, 0))));
			return true;
		case NodeKind::Vec3Cross:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450Cross,
							{inputOr(id, 0, constVec3(1, 0, 0)),
									inputOr(id, 1, constVec3(0, 1, 0))}));
			return true;
		case NodeKind::Vec3Normalize:
			setOut(id, 0,
					normalizeOr(inputOr(id, 0, constVec3(0, 1, 0)), constVec3(0, 1, 0)));
			return true;
		case NodeKind::Vec3Length:
			setOut(id, 0,
					extInst(floatTy, GLSLstd450Length, {inputOr(id, 0, constVec3(0, 0, 0))}));
			return true;
		case NodeKind::Vec3Reflect:
			setOut(id, 0,
					extInst(vec3Ty, GLSLstd450Reflect,
							{inputOr(id, 0, constVec3(0, -1, 0)),
									inputOr(id, 1, constVec3(0, 1, 0))}));
			return true;

		// --- Pack / unpack ---
		case NodeKind::CombineVec2:
			setOut(id, 0,
					construct(vec2Ty,
							{inputOr(id, 0, constFloat(0)), inputOr(id, 1, constFloat(0))}));
			return true;
		case NodeKind::SeparateVec2: {
			const Word v = inputOr(id, 0, constVec2(0, 0));
			setOut(id, 0, extract(floatTy, v, 0));
			setOut(id, 1, extract(floatTy, v, 1));
			return true;
		}
		case NodeKind::CombineVec3:
			setOut(id, 0,
					construct(vec3Ty,
							{inputOr(id, 0, constFloat(0)), inputOr(id, 1, constFloat(0)),
									inputOr(id, 2, constFloat(0))}));
			return true;
		case NodeKind::SeparateVec3: {
			const Word v = inputOr(id, 0, constVec3(0, 0, 0));
			setOut(id, 0, extract(floatTy, v, 0));
			setOut(id, 1, extract(floatTy, v, 1));
			setOut(id, 2, extract(floatTy, v, 2));
			return true;
		}
		case NodeKind::CombineVec4:
		case NodeKind::CombineColour:
			setOut(id, 0,
					construct(vec4Ty,
							{inputOr(id, 0, constFloat(0)), inputOr(id, 1, constFloat(0)),
									inputOr(id, 2, constFloat(0)),
									inputOr(id, 3, constFloat(1))}));
			return true;
		case NodeKind::SeparateVec4:
		case NodeKind::SeparateColour: {
			const Word v = inputOr(id, 0, constVec4(0, 0, 0, 1));
			setOut(id, 0, extract(floatTy, v, 0));
			setOut(id, 1, extract(floatTy, v, 1));
			setOut(id, 2, extract(floatTy, v, 2));
			setOut(id, 3, extract(floatTy, v, 3));
			return true;
		}

		// --- Colour transforms ---
		case NodeKind::SrgbToLinear: {
			const Word c = inputOr(id, 0, constVec4(0, 0, 0, 1));
			setOut(id, 0,
					construct(vec4Ty,
							{srgbChannelToLinear(extract(floatTy, c, 0)),
									srgbChannelToLinear(extract(floatTy, c, 1)),
									srgbChannelToLinear(extract(floatTy, c, 2)),
									extract(floatTy, c, 3)}));
			return true;
		}
		case NodeKind::LinearToSrgb: {
			const Word c = inputOr(id, 0, constVec4(0, 0, 0, 1));
			setOut(id, 0,
					construct(vec4Ty,
							{linearChannelToSrgb(extract(floatTy, c, 0)),
									linearChannelToSrgb(extract(floatTy, c, 1)),
									linearChannelToSrgb(extract(floatTy, c, 2)),
									extract(floatTy, c, 3)}));
			return true;
		}
		case NodeKind::Luminance: {
			const Word c = inputOr(id, 0, constVec4(0, 0, 0, 1));
			const Word rgb = construct(vec3Ty,
					{extract(floatTy, c, 0), extract(floatTy, c, 1), extract(floatTy, c, 2)});
			setOut(id, 0, binOp(spv::Op::OpDot, floatTy, rgb, constVec3(0.2126f, 0.7152f, 0.0722f)));
			return true;
		}

		// --- Surface & procedural helpers ---
		case NodeKind::NormalMap: {
			const Word sample = inputOr(id, 0, constVec3(0.5f, 0.5f, 1.0f));
			const Word geomN =
					normalizeOr(inputOr(id, 1, loadStageAttr(StageAttr::Normal)), constVec3(0, 1, 0));
			const Word tangent = inputOr(id, 2, loadStageAttr(StageAttr::Tangent));
			const Word strength = inputOr(id, 3, constFloat(1.0f));

			const Word tXyz = construct(vec3Ty,
					{extract(floatTy, tangent, 0), extract(floatTy, tangent, 1),
							extract(floatTy, tangent, 2)});
			const Word tW = extract(floatTy, tangent, 3);
			const Word nDotT = binOp(spv::Op::OpDot, floatTy, geomN, tXyz);
			const Word ortho = binOp(spv::Op::OpFSub, vec3Ty, tXyz,
					binOp(spv::Op::OpVectorTimesScalar, vec3Ty, geomN, nDotT));
			const Word vertSign = selectFloat(
					binOp(spv::Op::OpFOrdLessThan, boolTy, tW, constFloat(0.0f)),
					constFloat(-1.0f), constFloat(1.0f));

			Word chosenT = ortho;
			Word handedness = vertSign;
			if (options.stage == Stage::Fragment) {
				const Word orthoLenSq = binOp(spv::Op::OpDot, floatTy, ortho, ortho);
				const Word hasVertT =
						binOp(spv::Op::OpFOrdGreaterThanEqual, boolTy, orthoLenSq, constFloat(1e-8f));

				// Screen-space derivative tangent fallback matching `lambert_core.frag.hlsl`.
				const Word worldPos = loadStageAttr(StageAttr::WorldPosition);
				const Word uv0 = loadStageAttr(StageAttr::Uv0);
				const Word dp1 = unaryOp(spv::Op::OpDPdx, vec3Ty, worldPos);
				const Word dp2 = unaryOp(spv::Op::OpDPdy, vec3Ty, worldPos);
				const Word duv1 = unaryOp(spv::Op::OpDPdx, vec2Ty, uv0);
				const Word duv2 = unaryOp(spv::Op::OpDPdy, vec2Ty, uv0);
				const Word dp2perp = extInst(vec3Ty, GLSLstd450Cross, {dp2, geomN});
				const Word dp1perp = extInst(vec3Ty, GLSLstd450Cross, {geomN, dp1});
				const Word uvT = binOp(spv::Op::OpFAdd, vec3Ty,
						binOp(spv::Op::OpVectorTimesScalar, vec3Ty, dp2perp, extract(floatTy, duv1, 0)),
						binOp(spv::Op::OpVectorTimesScalar, vec3Ty, dp1perp, extract(floatTy, duv2, 0)));
				const Word uvB = binOp(spv::Op::OpFAdd, vec3Ty,
						binOp(spv::Op::OpVectorTimesScalar, vec3Ty, dp2perp, extract(floatTy, duv1, 1)),
						binOp(spv::Op::OpVectorTimesScalar, vec3Ty, dp1perp, extract(floatTy, duv2, 1)));
				const Word uvMax = extInst(floatTy, GLSLstd450FMax,
						{binOp(spv::Op::OpDot, floatTy, uvT, uvT),
								binOp(spv::Op::OpDot, floatTy, uvB, uvB)});
				const Word hasUvT =
						binOp(spv::Op::OpFOrdGreaterThan, boolTy, uvMax, constFloat(1e-12f));
				const Word safeUvMax = extInst(floatTy, GLSLstd450FMax, {uvMax, constFloat(1e-12f)});
				const Word uvFbT = binOp(spv::Op::OpVectorTimesScalar, vec3Ty, uvT,
						extInst(floatTy, GLSLstd450InverseSqrt, {safeUvMax}));
				const Word uvFbSign = selectFloat(
						binOp(spv::Op::OpFOrdGreaterThanEqual, boolTy,
								binOp(spv::Op::OpDot, floatTy,
										extInst(vec3Ty, GLSLstd450Cross, {geomN, uvFbT}), uvB),
								constFloat(0.0f)),
						constFloat(1.0f), constFloat(-1.0f));

				const Word absNy = extInst(floatTy, GLSLstd450FAbs, {extract(floatTy, geomN, 1)});
				const Word useYHelper =
						binOp(spv::Op::OpFOrdLessThan, boolTy, absNy, constFloat(0.999f));
				const Word helperBv = construct(bvec3Ty, {useYHelper, useYHelper, useYHelper});
				const Word helper = alloc();
				body.op(spv::Op::OpSelect,
						{vec3Ty, helper, helperBv, constVec3(0, 1, 0), constVec3(1, 0, 0)});
				const Word basisFbT = normalizeOr(
						extInst(vec3Ty, GLSLstd450Cross, {helper, geomN}), constVec3(1, 0, 0));

				const Word hasUvBv = construct(bvec3Ty, {hasUvT, hasUvT, hasUvT});
				const Word fbT = alloc();
				body.op(spv::Op::OpSelect, {vec3Ty, fbT, hasUvBv, uvFbT, basisFbT});
				const Word fbSign = selectFloat(hasUvT, uvFbSign, constFloat(1.0f));

				const Word hasVertBv = construct(bvec3Ty, {hasVertT, hasVertT, hasVertT});
				const Word selT = alloc();
				body.op(spv::Op::OpSelect, {vec3Ty, selT, hasVertBv, ortho, fbT});
				chosenT = selT;
				handedness = selectFloat(hasVertT, vertSign, fbSign);
			}

			const Word t = normalizeOr(chosenT, constVec3(1, 0, 0));
			const Word b = binOp(spv::Op::OpVectorTimesScalar, vec3Ty,
					extInst(vec3Ty, GLSLstd450Cross, {geomN, t}), handedness);

			const Word unpackedRaw = binOp(spv::Op::OpFSub, vec3Ty,
					binOp(spv::Op::OpVectorTimesScalar, vec3Ty, sample, constFloat(2.0f)),
					constVec3(1, 1, 1));
			const Word unpackedLenSq = binOp(spv::Op::OpDot, floatTy, unpackedRaw, unpackedRaw);
			const Word unpackedOk =
					binOp(spv::Op::OpFOrdGreaterThanEqual, boolTy, unpackedLenSq, constFloat(1e-8f));
			const Word unpackedBv = construct(bvec3Ty, {unpackedOk, unpackedOk, unpackedOk});
			const Word unpacked = alloc();
			body.op(spv::Op::OpSelect,
					{vec3Ty, unpacked, unpackedBv, unpackedRaw, constVec3(0, 0, 1)});

			const Word sx = binOp(spv::Op::OpFMul, floatTy, extract(floatTy, unpacked, 0), strength);
			const Word sy = binOp(spv::Op::OpFMul, floatTy, extract(floatTy, unpacked, 1), strength);
			const Word sz = extract(floatTy, unpacked, 2);
			const Word mapped = binOp(spv::Op::OpFAdd, vec3Ty,
					binOp(spv::Op::OpFAdd, vec3Ty,
							binOp(spv::Op::OpVectorTimesScalar, vec3Ty, t, sx),
							binOp(spv::Op::OpVectorTimesScalar, vec3Ty, b, sy)),
					binOp(spv::Op::OpVectorTimesScalar, vec3Ty, geomN, sz));
			setOut(id, 0, normalizeOr(mapped, geomN));
			return true;
		}
		case NodeKind::UvTransform: {
			const Word uv = inputOr(id, 0, loadStageAttr(StageAttr::Uv0));
			const Word scale = inputOr(id, 1, constVec2(1, 1));
			const Word offset = inputOr(id, 2, constVec2(0, 0));
			const Word rot = inputOr(id, 3, constFloat(0.0f));
			const Word scaled = binOp(spv::Op::OpFMul, vec2Ty, uv, scale);
			const Word c = extInst(floatTy, GLSLstd450Cos, {rot});
			const Word s = extInst(floatTy, GLSLstd450Sin, {rot});
			const Word u = extract(floatTy, scaled, 0);
			const Word v = extract(floatTy, scaled, 1);
			const Word ru = binOp(spv::Op::OpFSub, floatTy,
					binOp(spv::Op::OpFMul, floatTy, u, c), binOp(spv::Op::OpFMul, floatTy, v, s));
			const Word rv = binOp(spv::Op::OpFAdd, floatTy,
					binOp(spv::Op::OpFMul, floatTy, u, s), binOp(spv::Op::OpFMul, floatTy, v, c));
			setOut(id, 0, binOp(spv::Op::OpFAdd, vec2Ty, construct(vec2Ty, {ru, rv}), offset));
			return true;
		}
		case NodeKind::Fresnel: {
			const Word n =
					normalizeOr(inputOr(id, 0, loadStageAttr(StageAttr::Normal)), constVec3(0, 1, 0));
			const Word v = normalizeOr(inputOr(id, 1, constVec3(0, 0, 1)), constVec3(0, 0, 1));
			const Word ior = inputOr(id, 2, constFloat(1.5f));
			const Word r0Num = binOp(spv::Op::OpFSub, floatTy, constFloat(1.0f), ior);
			const Word r0Den = binOp(spv::Op::OpFAdd, floatTy, constFloat(1.0f), ior);
			const Word r0Base = binOp(spv::Op::OpFDiv, floatTy, r0Num, r0Den);
			const Word f0 = binOp(spv::Op::OpFMul, floatTy, r0Base, r0Base);
			const Word ndv = extInst(floatTy, GLSLstd450FClamp,
					{binOp(spv::Op::OpDot, floatTy, n, v), constFloat(0.0f), constFloat(1.0f)});
			const Word om = binOp(spv::Op::OpFSub, floatTy, constFloat(1.0f), ndv);
			const Word om5 = extInst(floatTy, GLSLstd450Pow, {om, constFloat(5.0f)});
			const Word fres = binOp(spv::Op::OpFAdd, floatTy, f0,
					binOp(spv::Op::OpFMul, floatTy,
							binOp(spv::Op::OpFSub, floatTy, constFloat(1.0f), f0), om5));
			setOut(id, 0, fres);
			return true;
		}
		case NodeKind::CheckerTexture: {
			const Word uv = inputOr(id, 0, loadStageAttr(StageAttr::Uv0));
			const Word scale = inputOr(id, 1, constFloat(8.0f));
			const Word colA = inputOr(id, 2, constVec4(0.8f, 0.8f, 0.8f, 1.0f));
			const Word colB = inputOr(id, 3, constVec4(0.2f, 0.2f, 0.2f, 1.0f));
			const Word scaled = binOp(spv::Op::OpVectorTimesScalar, vec2Ty, uv, scale);
			const Word fx = extInst(floatTy, GLSLstd450Floor, {extract(floatTy, scaled, 0)});
			const Word fy = extInst(floatTy, GLSLstd450Floor, {extract(floatTy, scaled, 1)});
			const Word sum = binOp(spv::Op::OpFAdd, floatTy, fx, fy);
			const Word parity = binOp(spv::Op::OpFMul, floatTy,
					extInst(floatTy, GLSLstd450Fract,
							{binOp(spv::Op::OpFMul, floatTy, sum, constFloat(0.5f))}),
					constFloat(2.0f));
			const Word factor = extInst(floatTy, GLSLstd450Step, {constFloat(0.5f), parity});
			const Word colour = extInst(vec4Ty, GLSLstd450FMix, {colA, colB, splat4(factor)});
			setOut(id, 0, colour);
			setOut(id, 1, factor);
			return true;
		}
		case NodeKind::ValueNoise2D: {
			const Word uv = inputOr(id, 0, loadStageAttr(StageAttr::Uv0));
			const Word scale = inputOr(id, 1, constFloat(8.0f));
			const Word p = binOp(spv::Op::OpVectorTimesScalar, vec2Ty, uv, scale);
			const Word ip = extInst(vec2Ty, GLSLstd450Floor, {p});
			const Word fp = extInst(vec2Ty, GLSLstd450Fract, {p});
			// Smoothstep Hermite curve f*f*(3 - 2*f)
			const Word threeMinusTwoF = binOp(spv::Op::OpFSub, vec2Ty, constVec2(3.0f, 3.0f),
					binOp(spv::Op::OpVectorTimesScalar, vec2Ty, fp, constFloat(2.0f)));
			const Word u = binOp(spv::Op::OpFMul, vec2Ty,
					binOp(spv::Op::OpFMul, vec2Ty, fp, fp), threeMinusTwoF);
			const auto hash21 = [&](Word x, Word y) {
				const Word d = binOp(spv::Op::OpDot, floatTy, construct(vec2Ty, {x, y}),
						constVec2(127.1f, 311.7f));
				return extInst(floatTy, GLSLstd450Fract,
						{binOp(spv::Op::OpFMul, floatTy, extInst(floatTy, GLSLstd450Sin, {d}),
								constFloat(43758.5453f))});
			};
			const Word ix = extract(floatTy, ip, 0);
			const Word iy = extract(floatTy, ip, 1);
			const Word ix1 = binOp(spv::Op::OpFAdd, floatTy, ix, constFloat(1.0f));
			const Word iy1 = binOp(spv::Op::OpFAdd, floatTy, iy, constFloat(1.0f));
			const Word a = hash21(ix, iy);
			const Word b = hash21(ix1, iy);
			const Word c = hash21(ix, iy1);
			const Word d = hash21(ix1, iy1);
			const Word ux = extract(floatTy, u, 0);
			const Word uy = extract(floatTy, u, 1);
			const Word ab = extInst(floatTy, GLSLstd450FMix, {a, b, ux});
			const Word cd = extInst(floatTy, GLSLstd450FMix, {c, d, ux});
			setOut(id, 0, extInst(floatTy, GLSLstd450FMix, {ab, cd, uy}));
			return true;
		}

		case NodeKind::GroupInstance:
			error = "unflattened composite group node reached code generation";
			return false;
		}

		error = "unsupported node kind in code generation";
		return false;
	}

	bool emitSink(const Node& sink)
	{
		if (sink.kind == NodeKind::VertexOutput) {
			const Word posVar = alloc();
			const Word pPos = ptrType(spv::StorageClass::Output, vec4Ty);
			typesConstsVars.op(spv::Op::OpVariable,
					{pPos, posVar, Spirv::word(spv::StorageClass::Output)});
			decorations.op(spv::Op::OpDecorate,
					{posVar, Spirv::word(spv::Decoration::BuiltIn),
							Spirv::word(spv::BuiltIn::Position)});
			names.opWithName(spv::Op::OpName, {}, posVar, "gl_Position");
			interfaceVars.push_back(posVar);
			body.op(spv::Op::OpStore,
					{posVar, inputOr(sink.id, 0, constVec4(0.0f, 0.0f, 0.0f, 1.0f))});

			struct VertexVarying {
				std::uint8_t port;
				std::uint32_t location;
				Word ty;
				const char* name;
			};
			const VertexVarying varyings[] = {
				{1, 0u, vec3Ty, "outNormal"},
				{2, 1u, vec4Ty, "outColour"},
				{3, 2u, vec3Ty, "outWorldPos"},
				{4, 3u, vec2Ty, "outUv0"},
				{5, 4u, vec4Ty, "outTangent"},
				{6, 5u, vec2Ty, "outUv1"},
				{7, 6u, vec3Ty, "outObjectPos"},
			};
			for (const VertexVarying& v : varyings) {
				const std::optional<Word> value = inputIfLinked(sink.id, v.port);
				if (!value.has_value()) {
					continue;
				}
				const Word varId = alloc();
				const Word pTy = ptrType(spv::StorageClass::Output, v.ty);
				typesConstsVars.op(spv::Op::OpVariable,
						{pTy, varId, Spirv::word(spv::StorageClass::Output)});
				decorations.op(spv::Op::OpDecorate,
						{varId, Spirv::word(spv::Decoration::Location), v.location});
				names.opWithName(spv::Op::OpName, {}, varId, v.name);
				interfaceVars.push_back(varId);
				layout.stageOutputLocations.push_back(v.location);
				body.op(spv::Op::OpStore, {varId, *value});
			}
			layout.outputAttachmentCount = 0u;
			layout.usesEarlyFragmentTests = false;
			return true;
		}

		if (sink.kind == NodeKind::Output) {
			const Word outColour = makeOutputVar(0u, "outColour");
			const Word val = inputOr(sink.id, 0, constVec4(0.0f, 0.0f, 0.0f, 1.0f));
			body.op(spv::Op::OpStore, {outColour, val});
			layout.outputAttachmentCount = 1u;
			layout.stageOutputLocations = {0u};
			layout.usesEarlyFragmentTests = true;
			return true;
		}

		if (sink.kind == NodeKind::ForwardOutput) {
			// 5-MRT forward output matching Lib/Lotte/Shaders/lambert_core.frag.hlsl::makeOutput.
			const Word outColour = makeOutputVar(0u, "outColour");
			const Word outNormal = makeOutputVar(1u, "outNormal");
			const Word outAmbient = makeOutputVar(2u, "outAmbient");
			const Word outSurfaceData = makeOutputVar(3u, "outSurfaceData");
			const Word outVolumeData = makeOutputVar(4u, "outVolumeData");

			const Word radiance = inputOr(sink.id, 0, constVec3(0.0f, 0.0f, 0.0f));
			const Word opacityRaw = inputOr(sink.id, 1, constFloat(1.0f));
			const Word normalRaw = inputIfLinked(sink.id, 2).has_value()
					? *inputIfLinked(sink.id, 2)
					: loadStageAttr(StageAttr::Normal);
			const Word roughnessRaw = inputOr(sink.id, 3, constFloat(0.5f));
			const Word ambientRaw = inputOr(sink.id, 4, constVec3(0.0f, 0.0f, 0.0f));
			const Word ambientShareRaw = inputOr(sink.id, 5, constFloat(0.0f));
			const Word iorRaw = inputOr(sink.id, 6, constFloat(1.5f));
			const std::optional<Word> cutoffOpt = inputIfLinked(sink.id, 7);

			if (cutoffOpt.has_value()) {
				layout.usesEarlyFragmentTests = false;
				const Word cmp = binOp(spv::Op::OpFOrdLessThan, boolTy, opacityRaw, *cutoffOpt);
				const Word killBlock = alloc();
				const Word mergeBlock = alloc();
				body.op(spv::Op::OpSelectionMerge,
						{mergeBlock, Spirv::word(spv::SelectionControlMask::MaskNone)});
				body.op(spv::Op::OpBranchConditional, {cmp, killBlock, mergeBlock});
				body.op(spv::Op::OpLabel, {killBlock});
				body.op(spv::Op::OpKill);
				body.op(spv::Op::OpLabel, {mergeBlock});
				currentBlockLabel = mergeBlock;
			} else {
				layout.usesEarlyFragmentTests = true;
			}

			const Word opacity = extInst(floatTy, GLSLstd450FClamp,
					{opacityRaw, constFloat(0.0f), constFloat(1.0f)});
			body.op(spv::Op::OpStore,
					{outColour,
							construct(vec4Ty,
									{extract(floatTy, radiance, 0), extract(floatTy, radiance, 1),
											extract(floatTy, radiance, 2), opacity})});

			const Word n = normalizeOr(normalRaw, constVec3(0.0f, 1.0f, 0.0f));
			const Word nEnc = binOp(spv::Op::OpFAdd, vec3Ty,
					binOp(spv::Op::OpVectorTimesScalar, vec3Ty, n, constFloat(0.5f)),
					constVec3(0.5f, 0.5f, 0.5f));
			const Word rough = extInst(floatTy, GLSLstd450FClamp,
					{roughnessRaw, constFloat(kMinRoughness), constFloat(1.0f)});
			body.op(spv::Op::OpStore,
					{outNormal,
							construct(vec4Ty,
									{extract(floatTy, nEnc, 0), extract(floatTy, nEnc, 1),
											extract(floatTy, nEnc, 2), rough})});

			const Word ar = extInst(floatTy, GLSLstd450FMax,
					{extract(floatTy, ambientRaw, 0), constFloat(0.0f)});
			const Word ag = extInst(floatTy, GLSLstd450FMax,
					{extract(floatTy, ambientRaw, 1), constFloat(0.0f)});
			const Word ab = extInst(floatTy, GLSLstd450FMax,
					{extract(floatTy, ambientRaw, 2), constFloat(0.0f)});
			const Word share = extInst(floatTy, GLSLstd450FClamp,
					{ambientShareRaw, constFloat(0.0f), constFloat(1.0f)});
			body.op(spv::Op::OpStore, {outAmbient, construct(vec4Ty, {ar, ag, ab, share})});

			const Word safeIor = extInst(floatTy, GLSLstd450FMax, {iorRaw, constFloat(1.0f)});
			body.op(spv::Op::OpStore,
					{outSurfaceData,
							construct(vec4Ty,
									{constFloat(0.0f), safeIor, constFloat(0.0f),
											constFloat(0.0f)})});
			body.op(spv::Op::OpStore, {outVolumeData, constVec4(1.0f, 1.0f, 1.0f, 0.0f)});

			layout.outputAttachmentCount = 5u;
			layout.stageOutputLocations = {0u, 1u, 2u, 3u, 4u};
			return true;
		}

		// SurfaceOutput: Lotte 4-MRT G-buffer matching Lib/Lotte/Shaders/gbuffer.frag.hlsl.
		const Word outAlbedoMetal = makeOutputVar(0u, "outAlbedoMetal");
		const Word outNormalRough = makeOutputVar(1u, "outNormalRoughness");
		const Word outEmissiveAo = makeOutputVar(2u, "outEmissiveAo");
		const Word outMeta = makeOutputVar(3u, "outMeta");

		const Word base = inputOr(sink.id, 0, constVec4(1.0f, 1.0f, 1.0f, 1.0f));
		const Word metallicRaw = inputOr(sink.id, 1, constFloat(0.0f));
		const Word roughnessRaw = inputOr(sink.id, 2, constFloat(0.5f));
		const Word normalRaw = inputIfLinked(sink.id, 3).has_value()
				? *inputIfLinked(sink.id, 3)
				: loadStageAttr(StageAttr::Normal);
		const Word emissiveRaw = inputOr(sink.id, 4, constVec4(0.0f, 0.0f, 0.0f, 0.0f));
		const Word occlusionRaw = inputOr(sink.id, 5, constFloat(1.0f));
		const Word alphaRaw = inputIfLinked(sink.id, 6).has_value()
				? *inputIfLinked(sink.id, 6)
				: extract(floatTy, base, 3);
		const std::optional<Word> cutoffOpt = inputIfLinked(sink.id, 7);

		// Emit structured OpKill ONLY when alphaCutoff is actually wired.
		if (cutoffOpt.has_value()) {
			layout.usesEarlyFragmentTests = false;
			const Word cmp = binOp(spv::Op::OpFOrdLessThan, boolTy, alphaRaw, *cutoffOpt);
			const Word killBlock = alloc();
			const Word mergeBlock = alloc();
			body.op(spv::Op::OpSelectionMerge,
					{mergeBlock, Spirv::word(spv::SelectionControlMask::MaskNone)});
			body.op(spv::Op::OpBranchConditional, {cmp, killBlock, mergeBlock});
			body.op(spv::Op::OpLabel, {killBlock});
			body.op(spv::Op::OpKill);
			body.op(spv::Op::OpLabel, {mergeBlock});
			currentBlockLabel = mergeBlock;
		} else {
			layout.usesEarlyFragmentTests = true;
		}

		// Location 0: vec4(saturate(baseColour.rgb), saturate(metallic))
		const Word r = extInst(floatTy, GLSLstd450FClamp,
				{extract(floatTy, base, 0), constFloat(0.0f), constFloat(1.0f)});
		const Word g = extInst(floatTy, GLSLstd450FClamp,
				{extract(floatTy, base, 1), constFloat(0.0f), constFloat(1.0f)});
		const Word b = extInst(floatTy, GLSLstd450FClamp,
				{extract(floatTy, base, 2), constFloat(0.0f), constFloat(1.0f)});
		const Word m = extInst(floatTy, GLSLstd450FClamp,
				{metallicRaw, constFloat(0.0f), constFloat(1.0f)});
		body.op(spv::Op::OpStore, {outAlbedoMetal, construct(vec4Ty, {r, g, b, m})});

		// Location 1: vec4(normalizeOr(normal) * 0.5 + 0.5, clamp(roughness, 0.045, 1.0))
		const Word n = normalizeOr(normalRaw, constVec3(0.0f, 1.0f, 0.0f));
		const Word nEnc = binOp(spv::Op::OpFAdd, vec3Ty,
				binOp(spv::Op::OpVectorTimesScalar, vec3Ty, n, constFloat(0.5f)),
				constVec3(0.5f, 0.5f, 0.5f));
		const Word rough = extInst(floatTy, GLSLstd450FClamp,
				{roughnessRaw, constFloat(kMinRoughness), constFloat(1.0f)});
		body.op(spv::Op::OpStore,
				{outNormalRough,
						construct(vec4Ty,
								{extract(floatTy, nEnc, 0), extract(floatTy, nEnc, 1),
										extract(floatTy, nEnc, 2), rough})});

		// Location 2: vec4(max(emissive.rgb, 0.0), saturate(occlusion))
		const Word er = extInst(floatTy, GLSLstd450FMax,
				{extract(floatTy, emissiveRaw, 0), constFloat(0.0f)});
		const Word eg = extInst(floatTy, GLSLstd450FMax,
				{extract(floatTy, emissiveRaw, 1), constFloat(0.0f)});
		const Word eb = extInst(floatTy, GLSLstd450FMax,
				{extract(floatTy, emissiveRaw, 2), constFloat(0.0f)});
		const Word occ = extInst(floatTy, GLSLstd450FClamp,
				{occlusionRaw, constFloat(0.0f), constFloat(1.0f)});
		body.op(spv::Op::OpStore, {outEmissiveAo, construct(vec4Ty, {er, eg, eb, occ})});

		// Location 3: vec4(uv0.xy, 0.0, 0.0)
		const Word uv0 = loadStageAttr(StageAttr::Uv0);
		body.op(spv::Op::OpStore,
				{outMeta,
						construct(vec4Ty,
								{extract(floatTy, uv0, 0), extract(floatTy, uv0, 1),
										constFloat(0.0f), constFloat(0.0f)})});

		layout.outputAttachmentCount = 4u;
		layout.stageOutputLocations = {0u, 1u, 2u, 3u};
		return true;
	}

	std::vector<Word> build(bool& okOut)
	{
		okOut = false;
		layout.stage = options.stage;
		layout.uniformDescriptorSet = options.uniformDescriptorSet;
		layout.frameUniformBinding = options.frameUniformBinding;
		layout.materialUniformBinding = options.materialUniformBinding;
		layout.vertexFrameUniformBinding = options.vertexFrameUniformBinding;
		layout.vertexObjectUniformBinding = options.vertexObjectUniformBinding;

		ensureBaseTypes();
		const Word entryBlock = alloc();
		currentBlockLabel = entryBlock;
		activeLinks = &flat.links;
		for (const Link& l : flat.links) {
			usedOutputs.insert(portKey(l.fromNode, l.fromPort));
		}
		if (!declareResources()) {
			return {};
		}

		const Node* sink = nullptr;
		for (const Node& node : flat.nodes) {
			if (isSinkKind(node.kind)) {
				sink = &node;
				continue;
			}
			if (!emitNode(node)) {
				return {};
			}
		}
		if (sink == nullptr) {
			error = "flattened graph has no sink node";
			return {};
		}
		if (!emitSink(*sink)) {
			return {};
		}

		// Record sorted emitted stage input locations (fragment or vertex).
		if (options.stage == Stage::Vertex) {
			for (const auto& [loc, varId] : vertexInputVars) {
				(void)varId;
				layout.stageInputLocations.push_back(loc);
			}
		} else {
			for (const auto& [attr, varId] : stageInputVars) {
				(void)varId;
				layout.stageInputLocations.push_back(static_cast<std::uint32_t>(attr));
			}
		}

		// Wrap function header and return.
		const Word fnTy = alloc();
		typesConstsVars.op(spv::Op::OpTypeFunction, {fnTy, voidTy});
		const Word mainFn = alloc();
		names.opWithName(spv::Op::OpName, {}, mainFn, "main");

		SpirvSection functions;
		functions.op(spv::Op::OpFunction,
				{voidTy, mainFn, Spirv::word(spv::FunctionControlMask::MaskNone), fnTy});
		functions.op(spv::Op::OpLabel, {entryBlock});
		functions.words.insert(functions.words.end(), body.words.begin(), body.words.end());
		functions.op(spv::Op::OpReturn);
		functions.op(spv::Op::OpFunctionEnd);

		// Header sections.
		capabilities.op(spv::Op::OpCapability, {Spirv::word(spv::Capability::Shader)});
		memoryModel.op(spv::Op::OpMemoryModel,
				{Spirv::word(spv::AddressingModel::Logical),
						Spirv::word(spv::MemoryModel::GLSL450)});

		std::vector<Word> epOps;
		epOps.push_back(Spirv::word(options.stage == Stage::Vertex
				? spv::ExecutionModel::Vertex
				: spv::ExecutionModel::Fragment));
		epOps.push_back(mainFn);
		const std::string_view epName = "main";
		const std::size_t base = epOps.size();
		epOps.resize(base + (epName.size() + 1 + 3) / 4, 0u);
		for (std::size_t i = 0; i < epName.size(); ++i) {
			epOps[base + (i / 4)] |= static_cast<Word>(static_cast<unsigned char>(epName[i]))
					<< ((i % 4) * 8u);
		}
		epOps.insert(epOps.end(), interfaceVars.begin(), interfaceVars.end());
		entryPoints.opSpan(spv::Op::OpEntryPoint, epOps);

		if (options.stage == Stage::Fragment) {
			executionModes.op(spv::Op::OpExecutionMode,
					{mainFn, Spirv::word(spv::ExecutionMode::OriginUpperLeft)});
			if (layout.usesEarlyFragmentTests) {
				executionModes.op(spv::Op::OpExecutionMode,
						{mainFn, Spirv::word(spv::ExecutionMode::EarlyFragmentTests)});
			}
		}

		// Assemble final module with five-word SPIR-V 1.0 header.
		std::vector<Word> out;
		out.push_back(0x07230203u); // Magic
		out.push_back(0x00010000u); // SPIR-V 1.0
		out.push_back(0x00000000u); // Generator
		out.push_back(nextId);      // Bound
		out.push_back(0x00000000u); // Schema

		const auto append = [&out](const SpirvSection& s) {
			out.insert(out.end(), s.words.begin(), s.words.end());
		};
		append(capabilities);
		append(extInstImports);
		append(memoryModel);
		append(entryPoints);
		append(executionModes);
		append(names);
		append(decorations);
		append(typesConstsVars);
		append(functions);

		okOut = true;
		return out;
	}
};

std::uint64_t hashFlat(const Graph& flat, const CodeGenOptions& options)
{
	std::uint64_t h = kFnvOffset;
	hashU32(h, static_cast<std::uint32_t>(options.stage));
	hashU32(h, options.textureDescriptorSet);
	hashU32(h, options.samplerDescriptorSet);
	hashU32(h, options.uniformDescriptorSet);
	hashU32(h, options.firstTextureSlot);
	hashU32(h, options.storageBufferDescriptorSet);
	hashU32(h, options.firstStorageBufferSlot);
	hashU32(h, options.frameUniformBinding);
	hashU32(h, options.materialUniformBinding);
	hashU32(h, options.vertexFrameUniformBinding);
	hashU32(h, options.vertexObjectUniformBinding);

	const auto hashScope = [&](const std::vector<Node>& nodes, const std::vector<Link>& links) {
		hashU32(h, static_cast<std::uint32_t>(nodes.size()));
		for (const Node& node : nodes) {
			hashU32(h, node.id);
			hashU32(h, static_cast<std::uint32_t>(node.kind));
			if (node.kind == NodeKind::RepeatLoop || node.kind == NodeKind::GroupInstance) {
				hashU32(h, static_cast<std::uint32_t>(node.groupName.size()));
				for (const char c : node.groupName) {
					hashU32(h, static_cast<std::uint32_t>(static_cast<unsigned char>(c)));
				}
			}
			if (node.kind == NodeKind::UniformParam) {
				// Defaults intentionally excluded so material instances share compiled binaries.
				hashU32(h, paramIndexOf(node));
			} else {
				hashU32(h, static_cast<std::uint32_t>(node.parameters.size()));
				for (const float f : node.parameters) {
					hashFloat(h, f);
				}
			}
		}
		std::vector<Link> sortedLinks = links;
		std::sort(sortedLinks.begin(), sortedLinks.end(), [](const Link& a, const Link& b) {
			return std::tie(a.toNode, a.toPort, a.fromNode, a.fromPort) <
					std::tie(b.toNode, b.toPort, b.fromNode, b.fromPort);
		});
		hashU32(h, static_cast<std::uint32_t>(sortedLinks.size()));
		for (const Link& link : sortedLinks) {
			hashU32(h, link.fromNode);
			hashU32(h, link.fromPort);
			hashU32(h, link.toNode);
			hashU32(h, link.toPort);
		}
	};

	hashScope(flat.nodes, flat.links);
	hashU32(h, static_cast<std::uint32_t>(flat.groups.size()));
	for (const CompositeNodeDef& group : flat.groups) {
		hashU32(h, static_cast<std::uint32_t>(group.name.size()));
		for (const char c : group.name) {
			hashU32(h, static_cast<std::uint32_t>(static_cast<unsigned char>(c)));
		}
		hashScope(group.nodes, group.links);
	}
	return h;
}

} // namespace

bool flattenGraph(const Graph& graph, Graph& outFlat, std::string* error)
{
	outFlat = Graph{};

	const std::vector<GraphProblem> problems = validateGraph(graph);
	if (!problems.empty()) {
		if (error != nullptr) {
			*error = formatProblem(problems.front());
		}
		return false;
	}

	Flattener flattener{graph, 1, {}, {}, {}, false, {}};
	std::unordered_map<std::uint8_t, SourceRef> dummyInputs;
	std::unordered_map<std::uint8_t, SourceRef> dummyOutputs;
	if (!flattener.expandScope(graph.nodes, graph.links, dummyInputs, 0, dummyOutputs)) {
		if (error != nullptr) {
			*error = flattener.error;
		}
		return false;
	}

	// Locate unique sink.
	std::vector<std::uint32_t> sinks;
	for (const Node& node : flattener.nodes) {
		if (isSinkKind(node.kind)) {
			sinks.push_back(node.id);
		}
	}
	if (sinks.empty()) {
		if (error != nullptr) {
			*error = "graph has no Output or SurfaceOutput sink";
		}
		return false;
	}
	if (sinks.size() > 1) {
		if (error != nullptr) {
			*error = "graph has multiple sink nodes";
		}
		return false;
	}

	// Reverse-DFS from sink to prune dead/unreachable nodes.
	std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> incoming;
	for (const Link& l : flattener.links) {
		incoming[l.toNode].push_back(l.fromNode);
	}
	std::unordered_set<std::uint32_t> reachable;
	std::vector<std::uint32_t> stack{sinks.front()};
	while (!stack.empty()) {
		const std::uint32_t cur = stack.back();
		stack.pop_back();
		if (!reachable.insert(cur).second) {
			continue;
		}
		if (const auto it = incoming.find(cur); it != incoming.end()) {
			for (const std::uint32_t src : it->second) {
				stack.push_back(src);
			}
		}
	}

	// Emit reachable nodes in stable topological order (already ordered by expandScope).
	std::unordered_map<std::uint32_t, std::uint32_t> remap;
	std::uint32_t compactId = 1;
	for (const Node& node : flattener.nodes) {
		if (reachable.count(node.id) == 0) {
			continue;
		}
		Node compact = node;
		compact.id = compactId++;
		remap[node.id] = compact.id;
		outFlat.nodes.push_back(std::move(compact));
	}
	for (const Link& l : flattener.links) {
		if (reachable.count(l.fromNode) == 0 || reachable.count(l.toNode) == 0) {
			continue;
		}
		outFlat.links.push_back(Link{remap.at(l.fromNode), l.fromPort, remap.at(l.toNode), l.toPort});
	}

	// Flatten and prune every RepeatLoop body group transitively reachable from the sink.
	std::vector<std::string> pendingBodies;
	std::set<std::string> processedBodies;
	for (const Node& node : outFlat.nodes) {
		if (node.kind == NodeKind::RepeatLoop) {
			pendingBodies.push_back(node.groupName);
		}
	}
	while (!pendingBodies.empty()) {
		const std::string bodyName = std::move(pendingBodies.back());
		pendingBodies.pop_back();
		if (!processedBodies.insert(bodyName).second) {
			continue;
		}
		const CompositeNodeDef* srcGroup = findGroup(graph, bodyName);
		if (srcGroup == nullptr) {
			if (error != nullptr) {
				*error = "unknown loop body composite group: " + bodyName;
			}
			return false;
		}
		Flattener bodyFlattener{graph, 1, {}, {}, {}, true, {}};
		std::unordered_map<std::uint8_t, SourceRef> dummyIn;
		std::unordered_map<std::uint8_t, SourceRef> dummyOut;
		if (!bodyFlattener.expandScope(srcGroup->nodes, srcGroup->links, dummyIn, 0, dummyOut)) {
			if (error != nullptr) {
				*error = bodyFlattener.error;
			}
			return false;
		}
		// Prune dead nodes inside the loop body starting from GroupOutput (and keep GroupInput).
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> bIn;
		for (const Link& l : bodyFlattener.links) {
			bIn[l.toNode].push_back(l.fromNode);
		}
		std::unordered_set<std::uint32_t> bReach;
		std::vector<std::uint32_t> bStack;
		for (const Node& bn : bodyFlattener.nodes) {
			if (bn.kind == NodeKind::GroupOutput) {
				bStack.push_back(bn.id);
			}
		}
		while (!bStack.empty()) {
			const std::uint32_t cur = bStack.back();
			bStack.pop_back();
			if (!bReach.insert(cur).second) {
				continue;
			}
			if (const auto it = bIn.find(cur); it != bIn.end()) {
				for (const std::uint32_t src : it->second) {
					bStack.push_back(src);
				}
			}
		}
		for (const Node& bn : bodyFlattener.nodes) {
			if (bn.kind == NodeKind::GroupInput) {
				bReach.insert(bn.id);
			}
		}
		CompositeNodeDef flatGroup;
		flatGroup.name = srcGroup->name;
		flatGroup.inputs = srcGroup->inputs;
		flatGroup.outputs = srcGroup->outputs;
		std::unordered_map<std::uint32_t, std::uint32_t> bRemap;
		std::uint32_t bNext = 1;
		for (const Node& bn : bodyFlattener.nodes) {
			if (bReach.count(bn.id) == 0) {
				continue;
			}
			Node compact = bn;
			compact.id = bNext++;
			bRemap[bn.id] = compact.id;
			flatGroup.nodes.push_back(std::move(compact));
		}
		for (const Link& l : bodyFlattener.links) {
			if (bReach.count(l.fromNode) == 0 || bReach.count(l.toNode) == 0) {
				continue;
			}
			flatGroup.links.push_back(
					Link{bRemap.at(l.fromNode), l.fromPort, bRemap.at(l.toNode), l.toPort});
		}
		for (const std::string& nested : bodyFlattener.loopBodyGroups) {
			if (processedBodies.count(nested) == 0) {
				pendingBodies.push_back(nested);
			}
		}
		outFlat.groups.push_back(std::move(flatGroup));
	}
	std::sort(outFlat.groups.begin(), outFlat.groups.end(),
			[](const CompositeNodeDef& a, const CompositeNodeDef& b) {
				return a.name < b.name;
			});
	return true;
}

std::uint64_t computeTopologyHash(const Graph& graph, const CodeGenOptions& options)
{
	Graph flat;
	if (!flattenGraph(graph, flat, nullptr)) {
		return hashFlat(graph, options);
	}
	return hashFlat(flat, options);
}

CodeGenResult generate(const Graph& graph, const CodeGenOptions& options)
{
	CodeGenResult result;

	Graph flat;
	if (!flattenGraph(graph, flat, &result.diagnostic)) {
		return result;
	}

	// Validate node compatibility with target stage before emission.
	const auto checkStage = [&](const std::vector<Node>& scopeNodes) -> bool {
		for (const Node& node : scopeNodes) {
			if (options.stage == Stage::Fragment) {
				if (node.kind == NodeKind::VertexOutput || node.kind == NodeKind::VertexInput ||
						node.kind == NodeKind::VertexTransform) {
					result.diagnostic =
							std::string("vertex-stage node is invalid in Stage::Fragment: ") +
							nodeKindName(node.kind);
					return false;
				}
			} else {
				if (node.kind == NodeKind::Output || node.kind == NodeKind::SurfaceOutput ||
						node.kind == NodeKind::ForwardOutput || node.kind == NodeKind::TexCoord ||
						node.kind == NodeKind::Geometry || node.kind == NodeKind::ScreenPosition ||
						node.kind == NodeKind::DdxVec3 || node.kind == NodeKind::DdyVec3 ||
						node.kind == NodeKind::DdxVec2 || node.kind == NodeKind::DdyVec2 ||
						node.kind == NodeKind::DdxFloat || node.kind == NodeKind::DdyFloat ||
						node.kind == NodeKind::FrameLighting) {
					result.diagnostic =
							std::string("fragment-stage node is invalid in Stage::Vertex: ") +
							nodeKindName(node.kind);
					return false;
				}
			}
		}
		return true;
	};
	if (!checkStage(flat.nodes)) {
		return result;
	}
	for (const CompositeNodeDef& group : flat.groups) {
		if (!checkStage(group.nodes)) {
			return result;
		}
	}

	SpirvBuilder builder(flat, options);
	bool ok = false;
	std::vector<Word> words = builder.build(ok);
	if (!ok) {
		result.diagnostic = builder.error.empty() ? "SPIR-V generation failed" : builder.error;
		return result;
	}

	builder.layout.topologyHash = hashFlat(flat, options);
	result.ok = true;
	result.words = std::move(words);
	result.layout = std::move(builder.layout);
	return result;
}

} // namespace Spirv::Graph
