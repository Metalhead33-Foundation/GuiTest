/**
 * @file SpirvGraphJson.cpp
 * @brief Reads and writes the `lotte-spirv-graph/1` document.
 *
 * Every vocabulary value goes through the registry's name tables, so the format
 * and the model cannot drift: an unknown kind is a parse error here, and a new kind
 * needs one registry row and nothing in this file.
 */
#include "SpirvGraphJson.hpp"
#include <SpirvAsm/Graph/Graph.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <exception>
#include <vector>

namespace Sandbox::SpirvGraphJson {
namespace {

/** @brief The format tag in every document; a bump means an incompatible change. */
constexpr const char* kFormat = "lotte-spirv-graph/1";

using nlohmann::json;

/** @brief Writes one node, in the field order the schema documents. */
json nodeToJson(const Spirv::Graph::Node& node)
{
	json document;
	document["id"] = node.id;
	document["kind"] = Spirv::Graph::nodeKindName(node.kind);
	document["parameters"] = node.parameters;
	if (!node.groupName.empty()) {
		document["groupName"] = node.groupName;
	}
	return document;
}

/** @brief Writes one link. */
json linkToJson(const Spirv::Graph::Link& link)
{
	json document;
	document["fromNode"] = link.fromNode;
	document["fromPort"] = link.fromPort;
	document["toNode"] = link.toNode;
	document["toPort"] = link.toPort;
	return document;
}

/** @brief Writes one dynamic port of a composite node group. */
json dynamicPortToJson(const Spirv::Graph::DynamicPort& port)
{
	json document;
	document["name"] = port.name;
	document["type"] = Spirv::Graph::portTypeName(port.type);
	return document;
}

/** @brief Writes one composite node group definition. */
json groupToJson(const Spirv::Graph::CompositeNodeDef& group)
{
	json document;
	document["name"] = group.name;
	document["inputs"] = json::array();
	document["outputs"] = json::array();
	document["nodes"] = json::array();
	document["links"] = json::array();
	for (const Spirv::Graph::DynamicPort& port : group.inputs) {
		document["inputs"].push_back(dynamicPortToJson(port));
	}
	for (const Spirv::Graph::DynamicPort& port : group.outputs) {
		document["outputs"].push_back(dynamicPortToJson(port));
	}
	for (const Spirv::Graph::Node& node : group.nodes) {
		document["nodes"].push_back(nodeToJson(node));
	}
	for (const Spirv::Graph::Link& link : group.links) {
		document["links"].push_back(linkToJson(link));
	}
	return document;
}

bool parseNode(const json& entry, Spirv::Graph::Node& out, std::string* error)
{
	out.id = entry.at("id").get<std::uint32_t>();
	const std::string kindStr = entry.at("kind").get<std::string>();
	const auto kind = Spirv::Graph::parseNodeKind(kindStr);
	if (!kind.has_value()) {
		if (error != nullptr) {
			*error = "unknown node kind: " + kindStr;
		}
		return false;
	}
	out.kind = *kind;
	out.parameters = entry.value("parameters", std::vector<float>{});
	out.groupName = entry.value("groupName", std::string{});
	return true;
}

Spirv::Graph::Link parseLink(const json& entry)
{
	Spirv::Graph::Link link;
	link.fromNode = entry.at("fromNode").get<std::uint32_t>();
	link.fromPort = entry.at("fromPort").get<std::uint8_t>();
	link.toNode = entry.at("toNode").get<std::uint32_t>();
	link.toPort = entry.at("toPort").get<std::uint8_t>();
	return link;
}

bool parseDynamicPort(const json& entry, Spirv::Graph::DynamicPort& out, std::string* error)
{
	out.name = entry.at("name").get<std::string>();
	const std::string typeStr = entry.at("type").get<std::string>();
	const auto type = Spirv::Graph::parsePortType(typeStr);
	if (!type.has_value()) {
		if (error != nullptr) {
			*error = "unknown port type: " + typeStr;
		}
		return false;
	}
	out.type = *type;
	return true;
}

}

std::string toJson(const Spirv::Graph::Graph& graph)
{
	json document;
	document["format"] = kFormat;
	document["nodes"] = json::array();
	document["links"] = json::array();
	for (const Spirv::Graph::Node& node : graph.nodes) {
		document["nodes"].push_back(nodeToJson(node));
	}
	for (const Spirv::Graph::Link& link : graph.links) {
		document["links"].push_back(linkToJson(link));
	}
	if (!graph.groups.empty()) {
		document["groups"] = json::array();
		for (const Spirv::Graph::CompositeNodeDef& group : graph.groups) {
			document["groups"].push_back(groupToJson(group));
		}
	}
	return document.dump(2) + "\n";
}

std::optional<Spirv::Graph::Graph> fromJson(std::string_view text, std::string* error)
{
	try {
		const json document = json::parse(text.begin(), text.end());

		// The tag is checked before anything else: a document from a future layout
		// must be rejected, not half-read.
		if (document.at("format").get<std::string>() != kFormat) {
			if (error != nullptr) {
				*error = "format tag is not " + std::string(kFormat);
			}
			return std::nullopt;
		}

		Spirv::Graph::Graph graph;
		if (const auto groupsIt = document.find("groups"); groupsIt != document.end()) {
			for (const json& entry : *groupsIt) {
				Spirv::Graph::CompositeNodeDef group;
				group.name = entry.at("name").get<std::string>();
				if (const auto inIt = entry.find("inputs"); inIt != entry.end()) {
					for (const json& portEntry : *inIt) {
						Spirv::Graph::DynamicPort port;
						if (!parseDynamicPort(portEntry, port, error)) {
							return std::nullopt;
						}
						group.inputs.push_back(std::move(port));
					}
				}
				if (const auto outIt = entry.find("outputs"); outIt != entry.end()) {
					for (const json& portEntry : *outIt) {
						Spirv::Graph::DynamicPort port;
						if (!parseDynamicPort(portEntry, port, error)) {
							return std::nullopt;
						}
						group.outputs.push_back(std::move(port));
					}
				}
				if (const auto nodesIt = entry.find("nodes"); nodesIt != entry.end()) {
					for (const json& nodeEntry : *nodesIt) {
						Spirv::Graph::Node node;
						if (!parseNode(nodeEntry, node, error)) {
							return std::nullopt;
						}
						group.nodes.push_back(std::move(node));
					}
				}
				if (const auto linksIt = entry.find("links"); linksIt != entry.end()) {
					for (const json& linkEntry : *linksIt) {
						group.links.push_back(parseLink(linkEntry));
					}
				}
				graph.groups.push_back(std::move(group));
			}
		}
		for (const json& entry : document.at("nodes")) {
			Spirv::Graph::Node node;
			if (!parseNode(entry, node, error)) {
				return std::nullopt;
			}
			graph.nodes.push_back(std::move(node));
		}
		for (const json& entry : document.at("links")) {
			graph.links.push_back(parseLink(entry));
		}
		return graph;
	} catch (const std::exception& failure) {
		if (error != nullptr) {
			*error = failure.what();
		}
		return std::nullopt;
	}
}

}
