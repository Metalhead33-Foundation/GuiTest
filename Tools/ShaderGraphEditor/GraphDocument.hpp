#ifndef SHADER_GRAPH_EDITOR_DOCUMENT_HPP
#define SHADER_GRAPH_EDITOR_DOCUMENT_HPP
/**
 * @file GraphDocument.hpp
 * @brief Editable shader node-graph document, JSON I/O, layout and SPIR-V export.
 *
 * Uses `Sandbox::SpirvGraphJson` (`lotte-spirv-graph/1`) as the canonical schema
 * and stores optional 2D canvas positions under the top-level `"editorLayout"` key
 * so files remain 100% compatible with the engine's strict JSON loader.
 */
#include <SpirvAsm/Graph/CodeGen.hpp>
#include <SpirvAsm/Graph/Graph.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <QPointF>
#include <QString>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ShaderGraphEditor {

/** @brief Result of validating, assembling and optionally cross-compiling a graph. */
struct CompileReport {
	std::vector<Spirv::Graph::GraphProblem> issues;
	Spirv::Graph::CodeGenResult codegen;
	std::string spirvValMessage;
	std::string glslPreview;
	bool spirvValid = false;

	[[nodiscard]] bool ok() const noexcept
	{
		return issues.empty() && codegen.ok && spirvValid;
	}
};

/** @brief Holds one editable `Spirv::Graph::Graph` plus per-node canvas coordinates. */
class GraphDocument {
public:
	GraphDocument();

	[[nodiscard]] Spirv::Graph::Graph& graph() noexcept { return graph_; }
	[[nodiscard]] const Spirv::Graph::Graph& graph() const noexcept { return graph_; }

	[[nodiscard]] const QString& filePath() const noexcept { return filePath_; }
	void setFilePath(const QString& path) { filePath_ = path; }

	[[nodiscard]] bool dirty() const noexcept { return dirty_; }
	void setDirty(bool d) noexcept { dirty_ = d; }

	[[nodiscard]] QPointF nodePosition(std::uint32_t nodeId) const;
	void setNodePosition(std::uint32_t nodeId, QPointF pos);
	void removeNodePosition(std::uint32_t nodeId);

	[[nodiscard]] std::uint32_t allocateNodeId() const noexcept;
	std::uint32_t addNode(Spirv::Graph::NodeKind kind, QPointF pos,
			std::vector<float> params = {}, std::string groupName = {});
	bool removeNode(std::uint32_t nodeId);
	bool addLink(std::uint32_t fromNode, std::uint8_t fromPort,
			std::uint32_t toNode, std::uint8_t toPort);
	bool removeLink(std::uint32_t fromNode, std::uint8_t fromPort,
			std::uint32_t toNode, std::uint8_t toPort);
	void clearLinksForNode(std::uint32_t nodeId);

	[[nodiscard]] Spirv::Graph::Node* findNode(std::uint32_t nodeId) noexcept;
	[[nodiscard]] const Spirv::Graph::Node* findNode(std::uint32_t nodeId) const noexcept;

	/** @brief Arranges nodes left-to-right in topological columns. */
	void autoLayout();

	/** @brief Replaces the document with a named starter template. */
	bool loadTemplate(const std::string& templateName, std::string* error = nullptr);

	/** @brief Loads a `lotte-spirv-graph/1` JSON file (plus optional `"editorLayout"`). */
	bool loadFromJsonFile(const QString& path, std::string* error = nullptr);

	/** @brief Saves the document to a `lotte-spirv-graph/1` JSON file with `"editorLayout"`. */
	bool saveToJsonFile(const QString& path, std::string* error = nullptr);

	/** @brief Validates, generates SPIR-V, runs `spirv-val`, and cross-compiles GLSL preview. */
	[[nodiscard]] CompileReport compile(Spirv::Graph::Stage stage = Spirv::Graph::Stage::Fragment) const;

	/** @brief Writes compiled SPIR-V words as a little-endian `.spv` file via `Elv::Io::DataStream`. */
	static bool exportSpvFile(const QString& path, const std::vector<std::uint32_t>& words,
			std::string* error = nullptr);

private:
	Spirv::Graph::Graph graph_;
	std::unordered_map<std::uint32_t, QPointF> positions_;
	QString filePath_;
	bool dirty_ = false;
};

} // namespace ShaderGraphEditor

#endif // SHADER_GRAPH_EDITOR_DOCUMENT_HPP
