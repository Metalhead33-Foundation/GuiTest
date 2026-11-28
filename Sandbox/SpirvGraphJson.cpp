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
		for (const json& entry : document.at("nodes")) {
			Spirv::Graph::Node node;
			node.id = entry.at("id").get<std::uint32_t>();
			const auto kind = Spirv::Graph::parseNodeKind(entry.at("kind").get<std::string>());
			if (!kind.has_value()) {
				if (error != nullptr) {
					*error = "unknown node kind: " + entry.at("kind").get<std::string>();
				}
				return std::nullopt;
			}
			node.kind = *kind;
			node.parameters = entry.value("parameters", std::vector<float>{});
			graph.nodes.push_back(node);
		}
		for (const json& entry : document.at("links")) {
			Spirv::Graph::Link link;
			link.fromNode = entry.at("fromNode").get<std::uint32_t>();
			link.fromPort = entry.at("fromPort").get<std::uint8_t>();
			link.toNode = entry.at("toNode").get<std::uint32_t>();
			link.toPort = entry.at("toPort").get<std::uint8_t>();
			graph.links.push_back(link);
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
