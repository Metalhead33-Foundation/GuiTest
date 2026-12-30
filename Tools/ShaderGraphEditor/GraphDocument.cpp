/**
 * @file GraphDocument.cpp
 * @brief Document model, JSON persistence, topological layout and SPIR-V export.
 */
#include "GraphDocument.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <SpirvAsm/Graph/BuiltinGroups.hpp>
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <SpirvGraphJson.hpp>
#include <nlohmann/json.hpp>
#include <spirv-tools/libspirv.hpp>
#include <QFile>
#include <QSaveFile>
#include <algorithm>
#include <queue>
#include <unordered_set>

namespace ShaderGraphEditor {
namespace {

using nlohmann::json;

bool hasSink(const Spirv::Graph::Graph& g)
{
	for (const auto& n : g.nodes) {
		if (n.kind == Spirv::Graph::NodeKind::Output
				|| n.kind == Spirv::Graph::NodeKind::SurfaceOutput
				|| n.kind == Spirv::Graph::NodeKind::ForwardOutput
				|| n.kind == Spirv::Graph::NodeKind::VertexOutput) {
			return true;
		}
	}
	return false;
}

} // namespace

GraphDocument::GraphDocument()
{
	(void)loadTemplate("empty");
}

QPointF GraphDocument::nodePosition(std::uint32_t nodeId) const
{
	if (const auto it = positions_.find(nodeId); it != positions_.end()) {
		return it->second;
	}
	return QPointF(0.0, 0.0);
}

void GraphDocument::setNodePosition(std::uint32_t nodeId, QPointF pos)
{
	positions_[nodeId] = pos;
	dirty_ = true;
}

void GraphDocument::removeNodePosition(std::uint32_t nodeId)
{
	positions_.erase(nodeId);
}

std::uint32_t GraphDocument::allocateNodeId() const noexcept
{
	std::uint32_t maxId = 0;
	for (const auto& n : graph_.nodes) {
		maxId = std::max(maxId, n.id);
	}
	return maxId + 1u;
}

std::uint32_t GraphDocument::addNode(Spirv::Graph::NodeKind kind, QPointF pos,
		std::vector<float> params, std::string groupName)
{
	const std::uint32_t id = allocateNodeId();
	if (params.empty()) {
		switch (kind) {
		case Spirv::Graph::NodeKind::Constant:
			params = {1.0f, 1.0f, 1.0f, 1.0f};
			break;
		case Spirv::Graph::NodeKind::ConstantFloat:
			params = {1.0f};
			break;
		case Spirv::Graph::NodeKind::ConstantVec2:
			params = {0.0f, 0.0f};
			break;
		case Spirv::Graph::NodeKind::ConstantVec3:
			params = {0.0f, 0.0f, 0.0f};
			break;
		case Spirv::Graph::NodeKind::UniformParam:
			params = {0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
			break;
		case Spirv::Graph::NodeKind::TextureInput:
		case Spirv::Graph::NodeKind::TextureCubeInput:
		case Spirv::Graph::NodeKind::Texture2DArrayInput:
			params = {0.0f};
			break;
		case Spirv::Graph::NodeKind::StorageBufferInput:
			params = {0.0f, 0.0f};
			break;
		case Spirv::Graph::NodeKind::RepeatLoop:
			params = {32.0f};
			break;
		default:
			break;
		}
	}
	graph_.nodes.push_back(Spirv::Graph::Node{id, kind, std::move(params), std::move(groupName)});
	positions_[id] = pos;
	dirty_ = true;
	return id;
}

bool GraphDocument::removeNode(std::uint32_t nodeId)
{
	const auto it = std::find_if(graph_.nodes.begin(), graph_.nodes.end(),
			[nodeId](const auto& n) { return n.id == nodeId; });
	if (it == graph_.nodes.end()) {
		return false;
	}
	graph_.nodes.erase(it);
	clearLinksForNode(nodeId);
	positions_.erase(nodeId);
	dirty_ = true;
	return true;
}

bool GraphDocument::addLink(std::uint32_t fromNode, std::uint8_t fromPort,
		std::uint32_t toNode, std::uint8_t toPort)
{
	if (fromNode == toNode) {
		return false;
	}
	if (findNode(fromNode) == nullptr || findNode(toNode) == nullptr) {
		return false;
	}
	// Each input port accepts a single incoming wire; replace any previous link on `(toNode, toPort)`.
	graph_.links.erase(
			std::remove_if(graph_.links.begin(), graph_.links.end(),
					[toNode, toPort](const auto& l) {
						return l.toNode == toNode && l.toPort == toPort;
					}),
			graph_.links.end());
	graph_.links.push_back(Spirv::Graph::Link{fromNode, fromPort, toNode, toPort});
	dirty_ = true;
	return true;
}

bool GraphDocument::removeLink(std::uint32_t fromNode, std::uint8_t fromPort,
		std::uint32_t toNode, std::uint8_t toPort)
{
	const auto oldSize = graph_.links.size();
	graph_.links.erase(
			std::remove_if(graph_.links.begin(), graph_.links.end(),
					[&](const auto& l) {
						return l.fromNode == fromNode && l.fromPort == fromPort
								&& l.toNode == toNode && l.toPort == toPort;
					}),
			graph_.links.end());
	if (graph_.links.size() != oldSize) {
		dirty_ = true;
		return true;
	}
	return false;
}

void GraphDocument::clearLinksForNode(std::uint32_t nodeId)
{
	graph_.links.erase(
			std::remove_if(graph_.links.begin(), graph_.links.end(),
					[nodeId](const auto& l) {
						return l.fromNode == nodeId || l.toNode == nodeId;
					}),
			graph_.links.end());
	dirty_ = true;
}

Spirv::Graph::Node* GraphDocument::findNode(std::uint32_t nodeId) noexcept
{
	for (auto& n : graph_.nodes) {
		if (n.id == nodeId) {
			return &n;
		}
	}
	return nullptr;
}

const Spirv::Graph::Node* GraphDocument::findNode(std::uint32_t nodeId) const noexcept
{
	for (const auto& n : graph_.nodes) {
		if (n.id == nodeId) {
			return &n;
		}
	}
	return nullptr;
}

void GraphDocument::autoLayout()
{
	std::unordered_map<std::uint32_t, std::size_t> indegree;
	std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> outgoing;
	std::unordered_map<std::uint32_t, int> layer;
	for (const auto& n : graph_.nodes) {
		indegree[n.id] = 0;
		layer[n.id] = 0;
	}
	for (const auto& l : graph_.links) {
		if (indegree.count(l.toNode) != 0 && indegree.count(l.fromNode) != 0) {
			outgoing[l.fromNode].push_back(l.toNode);
			++indegree[l.toNode];
		}
	}
	std::queue<std::uint32_t> q;
	for (const auto& n : graph_.nodes) {
		if (indegree[n.id] == 0) {
			q.push(n.id);
		}
	}
	while (!q.empty()) {
		const std::uint32_t u = q.front();
		q.pop();
		for (const std::uint32_t v : outgoing[u]) {
			layer[v] = std::max(layer[v], layer[u] + 1);
			if (--indegree[v] == 0) {
				q.push(v);
			}
		}
	}
	std::unordered_map<int, std::vector<std::uint32_t>> columns;
	int maxLayer = 0;
	for (const auto& n : graph_.nodes) {
		columns[layer[n.id]].push_back(n.id);
		maxLayer = std::max(maxLayer, layer[n.id]);
	}
	constexpr double kColSpacing = 280.0;
	constexpr double kRowSpacing = 175.0;
	positions_.clear();
	for (int col = 0; col <= maxLayer; ++col) {
		auto& ids = columns[col];
		std::sort(ids.begin(), ids.end());
		const double totalH = static_cast<double>(ids.size()) * kRowSpacing;
		for (std::size_t row = 0; row < ids.size(); ++row) {
			positions_[ids[row]] = QPointF(
					static_cast<double>(col) * kColSpacing,
					static_cast<double>(row) * kRowSpacing - totalH * 0.5);
		}
	}
	dirty_ = true;
}

bool GraphDocument::loadTemplate(const std::string& templateName, std::string* error)
{
	namespace Builtins = Spirv::Graph::Builtins;
	filePath_.clear();
	positions_.clear();
	if (templateName == "empty") {
		graph_ = Spirv::Graph::Graph{};
		Builtins::installBuiltinGroups(graph_);
		const std::uint32_t c = addNode(Spirv::Graph::NodeKind::Constant, QPointF(0, 0),
				{0.25f, 0.55f, 0.85f, 1.0f});
		const std::uint32_t out = addNode(Spirv::Graph::NodeKind::Output, QPointF(300, 0));
		addLink(c, 0, out, 0);
		dirty_ = false;
		return true;
	}
	if (templateName == "gbuffer") {
		graph_ = Builtins::buildGbufferSurfaceGraph();
		autoLayout();
		dirty_ = false;
		return true;
	}
	if (templateName == "lambert_core") {
		Builtins::LambertCoreOptions opts;
		opts.useShadows = true;
		opts.useCascadedShadows = true;
		opts.useNormalMap = true;
		opts.useOcclusion = true;
		opts.useEmissive = false;
		opts.useFog = false;
		opts.iblMode = Builtins::IblMode::None;
		graph_ = Builtins::buildLambertCoreGraph(opts);
		autoLayout();
		dirty_ = false;
		return true;
	}
	if (templateName == "lambert_core_full") {
		Builtins::LambertCoreOptions opts;
		opts.useShadows = true;
		opts.useCascadedShadows = true;
		opts.useNormalMap = true;
		opts.useOcclusion = true;
		opts.useEmissive = true;
		opts.useFog = true;
		opts.iblMode = Builtins::IblMode::Prefiltered;
		opts.useClusteredLights = true;
		opts.useAreaLight = true;
		graph_ = Builtins::buildLambertCoreGraph(opts);
		autoLayout();
		dirty_ = false;
		return true;
	}
	if (error != nullptr) {
		*error = "unknown template: " + templateName;
	}
	return false;
}

bool GraphDocument::loadFromJsonFile(const QString& path, std::string* error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		if (error != nullptr) {
			*error = "failed to open file: " + path.toStdString();
		}
		return false;
	}
	const QByteArray bytes = file.readAll();
	const std::string text(bytes.constData(), static_cast<std::size_t>(bytes.size()));
	std::optional<Spirv::Graph::Graph> parsed = Sandbox::SpirvGraphJson::fromJson(text, error);
	if (!parsed.has_value()) {
		return false;
	}
	graph_ = std::move(*parsed);
	Spirv::Graph::Builtins::installBuiltinGroups(graph_);
	positions_.clear();
	try {
		const json doc = json::parse(text);
		if (const auto it = doc.find("editorLayout"); it != doc.end() && it->is_object()) {
			for (auto entry = it->begin(); entry != it->end(); ++entry) {
				if (entry.value().is_array() && entry.value().size() == 2) {
					const auto id = static_cast<std::uint32_t>(std::stoul(entry.key()));
					positions_[id] = QPointF(entry.value()[0].get<double>(),
							entry.value()[1].get<double>());
				}
			}
		}
	} catch (...) {
		// Optional layout metadata is non-fatal.
	}
	if (positions_.size() < graph_.nodes.size()) {
		autoLayout();
	}
	filePath_ = path;
	dirty_ = false;
	return true;
}

bool GraphDocument::saveToJsonFile(const QString& path, std::string* error)
{
	try {
		const std::string base = Sandbox::SpirvGraphJson::toJson(graph_);
		json doc = json::parse(base);
		json layout = json::object();
		for (const auto& n : graph_.nodes) {
			const QPointF p = nodePosition(n.id);
			layout[std::to_string(n.id)] = json::array({p.x(), p.y()});
		}
		doc["editorLayout"] = std::move(layout);
		const std::string out = doc.dump(2) + "\n";

		QSaveFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			if (error != nullptr) {
				*error = "failed to open file for writing: " + path.toStdString();
			}
			return false;
		}
		file.write(out.data(), static_cast<qint64>(out.size()));
		if (!file.commit()) {
			if (error != nullptr) {
				*error = "failed to commit file: " + path.toStdString();
			}
			return false;
		}
		filePath_ = path;
		dirty_ = false;
		return true;
	} catch (const std::exception& ex) {
		if (error != nullptr) {
			*error = ex.what();
		}
		return false;
	}
}

CompileReport GraphDocument::compile(Spirv::Graph::Stage stage) const
{
	CompileReport report;
	report.issues = Spirv::Graph::validateGraph(graph_);
	if (!report.issues.empty() || !hasSink(graph_)) {
		return report;
	}
	Spirv::Graph::CodeGenOptions opts;
	opts.stage = stage;
	report.codegen = Spirv::Graph::generate(graph_, opts);
	if (!report.codegen.ok) {
		return report;
	}
	spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
	tools.SetMessageConsumer([&](spv_message_level_t, const char*, const spv_position_t&, const char* msg) {
		if (!report.spirvValMessage.empty()) {
			report.spirvValMessage.push_back('\n');
		}
		report.spirvValMessage += msg;
	});
	report.spirvValid = tools.Validate(report.codegen.words);
	if (report.spirvValid) {
		try {
			report.glslPreview = GL::spirvToGlsl(report.codegen.words);
		} catch (const std::exception& ex) {
			report.glslPreview = std::string("// GLSL cross-compile failed: ") + ex.what();
		}
	}
	return report;
}

bool GraphDocument::exportSpvFile(const QString& path, const std::vector<std::uint32_t>& words,
		std::string* error)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> stream(dev);
	for (const std::uint32_t w : words) {
		stream << w;
	}
	const auto& buf = dev.getBuffer();
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		if (error != nullptr) {
			*error = "failed to open .spv file for writing: " + path.toStdString();
		}
		return false;
	}
	file.write(reinterpret_cast<const char*>(buf.data()), static_cast<qint64>(buf.size()));
	if (!file.commit()) {
		if (error != nullptr) {
			*error = "failed to commit .spv file: " + path.toStdString();
		}
		return false;
	}
	return true;
}

} // namespace ShaderGraphEditor
