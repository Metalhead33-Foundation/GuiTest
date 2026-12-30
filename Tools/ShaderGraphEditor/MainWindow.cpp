/**
 * @file MainWindow.cpp
 * @brief Main window implementation for the Blender-inspired Qt6 shader node-graph editor.
 */
#include "MainWindow.hpp"
#include "NodeCanvasView.hpp"
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <sstream>

namespace ShaderGraphEditor {
namespace {

constexpr int kRoleItemType = Qt::UserRole;
constexpr int kRoleNodeKind = Qt::UserRole + 1;
constexpr int kRoleGroupName = Qt::UserRole + 2;

QString categoryFor(Spirv::Graph::NodeKind kind)
{
	using K = Spirv::Graph::NodeKind;
	switch (kind) {
	case K::Output:
	case K::SurfaceOutput:
	case K::ForwardOutput:
	case K::VertexOutput:
		return "Output";
	case K::Geometry:
	case K::TexCoord:
	case K::Time:
	case K::ScreenPosition:
	case K::FrameLighting:
	case K::VertexInput:
	case K::VertexTransform:
		return "Input";
	case K::Constant:
	case K::ConstantFloat:
	case K::ConstantVec2:
	case K::ConstantVec3:
	case K::UniformParam:
		return "Parameter";
	case K::TextureInput:
	case K::TextureCubeInput:
	case K::Texture2DArrayInput:
	case K::TextureSample:
	case K::TextureSampleLod:
	case K::SampleCubeLod:
	case K::SampleTexture2DArrayLod:
	case K::StorageBufferInput:
	case K::StorageBufferLoadVec4:
	case K::StorageBufferLoadUint:
		return "Resource";
	case K::GroupInput:
	case K::GroupOutput:
	case K::GroupInstance:
	case K::RepeatLoop:
		return "Group / Flow";
	case K::SrgbToLinear:
	case K::LinearToSrgb:
	case K::Luminance:
		return "Color";
	case K::NormalMap:
	case K::UvTransform:
	case K::Fresnel:
	case K::CheckerTexture:
	case K::ValueNoise2D:
		return "Surface";
	case K::DdxVec3:
	case K::DdyVec3:
	case K::DdxVec2:
	case K::DdyVec2:
	case K::DdxFloat:
	case K::DdyFloat:
		return "Derivative";
	default:
		return "Math / Vector";
	}
}

void applyDarkTheme(QWidget* root)
{
	root->setStyleSheet(R"(
		QMainWindow, QDockWidget, QWidget {
			background-color: #242424;
			color: #e2e2e2;
		}
		QDockWidget::title {
			background: #303030;
			padding: 4px 8px;
			font-weight: bold;
		}
		QMenuBar, QMenu {
			background-color: #2a2a2a;
			color: #e2e2e2;
		}
		QMenu::item:selected, QMenuBar::item:selected {
			background-color: #4772b3;
		}
		QTreeWidget, QPlainTextEdit, QLineEdit, QDoubleSpinBox {
			background-color: #1c1c1c;
			color: #e2e2e2;
			border: 1px solid #3c3c3c;
		}
		QTabWidget::pane {
			border: 1px solid #3c3c3c;
		}
		QTabBar::tab {
			background: #2f2f2f;
			color: #dcdcdc;
			padding: 5px 12px;
		}
		QTabBar::tab:selected {
			background: #4772b3;
		}
		QStatusBar {
			background: #1f1f1f;
			color: #c8c8c8;
		}
	)");
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
	: QMainWindow(parent)
	, canvas_(new NodeCanvasView(&document_, this))
	, statusSummary_(new QLabel(this))
{
	resize(1360, 860);
	applyDarkTheme(this);
	setCentralWidget(canvas_);

	buildMenus();
	buildDocks();
	statusBar()->addPermanentWidget(statusSummary_);

	connect(canvas_, &NodeCanvasView::selectionChangedNode, this, &MainWindow::onNodeSelected);
	connect(canvas_, &NodeCanvasView::graphModified, this, &MainWindow::onGraphModified);

	populatePalette();
	canvas_->rebuildScene();
	canvas_->frameAll();
	updateWindowTitle();
	(void)recompile();
}

void MainWindow::buildMenus()
{
	QMenu* fileMenu = menuBar()->addMenu("&File");
	QAction* newAct = fileMenu->addAction("&New Empty", this, [this]() { (void)loadTemplate("empty"); });
	newAct->setShortcut(QKeySequence::New);
	QAction* openAct = fileMenu->addAction("&Open JSON...", this, &MainWindow::onOpen);
	openAct->setShortcut(QKeySequence::Open);
	QAction* saveAct = fileMenu->addAction("&Save JSON", this, &MainWindow::onSave);
	saveAct->setShortcut(QKeySequence::Save);
	QAction* saveAsAct = fileMenu->addAction("Save JSON &As...", this, &MainWindow::onSaveAs);
	saveAsAct->setShortcut(QKeySequence::SaveAs);
	fileMenu->addSeparator();
	fileMenu->addAction("&Export SPIR-V (.spv)...", this, &MainWindow::onExportSpv);
	fileMenu->addSeparator();
	fileMenu->addAction("&Quit", QKeySequence::Quit, this, &QWidget::close);

	QMenu* editMenu = menuBar()->addMenu("&Edit");
	editMenu->addAction("&Auto Layout", QKeySequence("Ctrl+L"), this, &MainWindow::runAutoLayout);
	editMenu->addAction("&Frame All", QKeySequence("Home"), this, [this]() { canvas_->frameAll(); });
	editMenu->addAction("&Compile / Validate", QKeySequence("F5"), this, [this]() { (void)recompile(); });

	QMenu* tplMenu = menuBar()->addMenu("&Templates");
	tplMenu->addAction("Empty Colour", this, [this]() { (void)loadTemplate("empty"); });
	tplMenu->addAction("G-Buffer (4-MRT SurfaceOutput)", this, [this]() { (void)loadTemplate("gbuffer"); });
	tplMenu->addAction("Core-PBR (Forward 5-MRT)", this, [this]() { (void)loadTemplate("lambert_core"); });
	tplMenu->addAction("Core-PBR Full (IBL + Clustered + Area)", this,
			[this]() { (void)loadTemplate("lambert_core_full"); });

	QMenu* helpMenu = menuBar()->addMenu("&Help");
	helpMenu->addAction("&About", this, [this]() {
		QMessageBox::about(this, "ShaderGraphEditor",
				"Blender-inspired Qt6 node-graph editor for Lotte's SpirvAsm "
				"shader graphs (lotte-spirv-graph/1 JSON).\n\n"
				"Wheel: zoom | Middle/Right-drag: pan | Drag sockets: connect | Delete: remove.");
	});
}

void MainWindow::buildDocks()
{
	// Left: Node Palette.
	auto* paletteDock = new QDockWidget("Node Palette", this);
	auto* paletteHost = new QWidget(paletteDock);
	auto* paletteLayout = new QVBoxLayout(paletteHost);
	paletteLayout->setContentsMargins(4, 4, 4, 4);
	paletteFilter_ = new QLineEdit(paletteHost);
	paletteFilter_->setPlaceholderText("Search nodes or groups...");
	paletteTree_ = new QTreeWidget(paletteHost);
	paletteTree_->setHeaderHidden(true);
	paletteLayout->addWidget(paletteFilter_);
	paletteLayout->addWidget(paletteTree_);
	paletteDock->setWidget(paletteHost);
	addDockWidget(Qt::LeftDockWidgetArea, paletteDock);

	connect(paletteFilter_, &QLineEdit::textChanged, this, &MainWindow::onFilterPalette);
	connect(paletteTree_, &QTreeWidget::itemDoubleClicked, this, &MainWindow::onAddPaletteItem);

	// Right: Inspector.
	auto* inspectorDock = new QDockWidget("Inspector", this);
	inspectorHost_ = new QWidget(inspectorDock);
	inspectorForm_ = new QFormLayout(inspectorHost_);
	inspectorDock->setWidget(inspectorHost_);
	addDockWidget(Qt::RightDockWidgetArea, inspectorDock);

	// Bottom: Diagnostics & GLSL Preview.
	auto* outputDock = new QDockWidget("Validation & Preview", this);
	auto* tabs = new QTabWidget(outputDock);
	diagnosticsView_ = new QPlainTextEdit(tabs);
	diagnosticsView_->setReadOnly(true);
	glslView_ = new QPlainTextEdit(tabs);
	glslView_->setReadOnly(true);
	QFont mono("Monospace");
	mono.setStyleHint(QFont::TypeWriter);
	diagnosticsView_->setFont(mono);
	glslView_->setFont(mono);
	tabs->addTab(diagnosticsView_, "Validation & Reflection");
	tabs->addTab(glslView_, "GLSL Preview");
	outputDock->setWidget(tabs);
	addDockWidget(Qt::BottomDockWidgetArea, outputDock);
	outputDock->resize(800, 210);
}

void MainWindow::populatePalette()
{
	paletteTree_->clear();
	std::unordered_map<std::string, QTreeWidgetItem*> cats;
	const auto getCat = [&](const QString& name) {
		const std::string key = name.toStdString();
		if (const auto it = cats.find(key); it != cats.end()) {
			return it->second;
		}
		auto* item = new QTreeWidgetItem(paletteTree_, QStringList{name});
		item->setExpanded(true);
		cats[key] = item;
		return item;
	};

	for (const auto& info : Spirv::Graph::nodeTypes()) {
		if (info.kind == Spirv::Graph::NodeKind::GroupInstance) {
			continue;
		}
		auto* parent = getCat(categoryFor(info.kind));
		auto* leaf = new QTreeWidgetItem(parent,
				QStringList{QString::fromUtf8(Spirv::Graph::nodeKindName(info.kind))});
		leaf->setData(0, kRoleItemType, 1);
		leaf->setData(0, kRoleNodeKind, static_cast<int>(info.kind));
	}

	QTreeWidgetItem* groupRoot = getCat("Composite Groups");
	for (const auto& g : document_.graph().groups) {
		auto* leaf = new QTreeWidgetItem(groupRoot, QStringList{QString::fromStdString(g.name)});
		leaf->setData(0, kRoleItemType, 2);
		leaf->setData(0, kRoleGroupName, QString::fromStdString(g.name));
	}
	paletteTree_->sortItems(0, Qt::AscendingOrder);
}

void MainWindow::onFilterPalette(const QString& text)
{
	const QString needle = text.trimmed();
	for (int i = 0; i < paletteTree_->topLevelItemCount(); ++i) {
		QTreeWidgetItem* cat = paletteTree_->topLevelItem(i);
		bool anyVisible = false;
		for (int j = 0; j < cat->childCount(); ++j) {
			QTreeWidgetItem* child = cat->child(j);
			const bool match = needle.isEmpty()
					|| child->text(0).contains(needle, Qt::CaseInsensitive);
			child->setHidden(!match);
			anyVisible = anyVisible || match;
		}
		cat->setHidden(!anyVisible);
		if (!needle.isEmpty() && anyVisible) {
			cat->setExpanded(true);
		}
	}
}

void MainWindow::onAddPaletteItem(QTreeWidgetItem* item, int)
{
	if (item == nullptr) {
		return;
	}
	const int itemType = item->data(0, kRoleItemType).toInt();
	if (itemType == 0) {
		return;
	}
	const QPointF center = canvas_->mapToScene(canvas_->viewport()->rect().center());
	if (itemType == 1) {
		const auto kind = static_cast<Spirv::Graph::NodeKind>(item->data(0, kRoleNodeKind).toInt());
		document_.addNode(kind, center);
	} else if (itemType == 2) {
		const std::string gname = item->data(0, kRoleGroupName).toString().toStdString();
		document_.addNode(Spirv::Graph::NodeKind::GroupInstance, center, {}, gname);
	}
	canvas_->rebuildScene();
	onGraphModified();
}

void MainWindow::clearInspector()
{
	while (inspectorForm_->rowCount() > 0) {
		inspectorForm_->removeRow(0);
	}
}

void MainWindow::onNodeSelected(std::uint32_t nodeId, bool hasSelection)
{
	clearInspector();
	selectedNodeId_ = hasSelection ? nodeId : 0u;
	if (!hasSelection) {
		inspectorForm_->addRow(new QLabel("Select a single node to edit its parameters."));
		return;
	}
	Spirv::Graph::Node* node = document_.findNode(nodeId);
	if (node == nullptr) {
		return;
	}
	inspectorForm_->addRow("ID:", new QLabel(QString::number(node->id)));
	inspectorForm_->addRow("Kind:", new QLabel(QString::fromUtf8(Spirv::Graph::nodeKindName(node->kind))));
	if (node->kind == Spirv::Graph::NodeKind::GroupInstance
			|| node->kind == Spirv::Graph::NodeKind::RepeatLoop) {
		auto* gEdit = new QLineEdit(QString::fromStdString(node->groupName));
		connect(gEdit, &QLineEdit::editingFinished, this, [this, nodeId, gEdit]() {
			if (auto* n = document_.findNode(nodeId)) {
				n->groupName = gEdit->text().toStdString();
				document_.setDirty(true);
				canvas_->rebuildScene();
				onGraphModified();
			}
		});
		inspectorForm_->addRow("Group:", gEdit);
	}
	for (std::size_t i = 0; i < node->parameters.size(); ++i) {
		auto* spin = new QDoubleSpinBox();
		spin->setRange(-1.0e6, 1.0e6);
		spin->setDecimals(4);
		spin->setSingleStep(0.05);
		spin->setValue(static_cast<double>(node->parameters[i]));
		connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
				this, [this, nodeId, i](double val) {
					if (auto* n = document_.findNode(nodeId); n != nullptr && i < n->parameters.size()) {
						n->parameters[i] = static_cast<float>(val);
						document_.setDirty(true);
						onGraphModified();
					}
				});
		inspectorForm_->addRow(QString("Param %1:").arg(i), spin);
	}
}

void MainWindow::onGraphModified()
{
	updateWindowTitle();
	(void)recompile();
}

void MainWindow::updateWindowTitle()
{
	const QString name = document_.filePath().isEmpty()
			? QString("Untitled")
			: document_.filePath();
	setWindowTitle(QString("ShaderGraphEditor - %1%2")
			.arg(name, document_.dirty() ? " *" : ""));
}

bool MainWindow::openFile(const QString& path)
{
	std::string err;
	if (!document_.loadFromJsonFile(path, &err)) {
		QMessageBox::warning(this, "Open failed", QString::fromStdString(err));
		return false;
	}
	populatePalette();
	canvas_->rebuildScene();
	canvas_->frameAll();
	updateWindowTitle();
	(void)recompile();
	return true;
}

bool MainWindow::saveFile(const QString& path)
{
	std::string err;
	if (!document_.saveToJsonFile(path, &err)) {
		QMessageBox::warning(this, "Save failed", QString::fromStdString(err));
		return false;
	}
	updateWindowTitle();
	return true;
}

bool MainWindow::loadTemplate(const std::string& name)
{
	std::string err;
	if (!document_.loadTemplate(name, &err)) {
		QMessageBox::warning(this, "Template failed", QString::fromStdString(err));
		return false;
	}
	populatePalette();
	canvas_->rebuildScene();
	canvas_->frameAll();
	updateWindowTitle();
	(void)recompile();
	return true;
}

void MainWindow::runAutoLayout()
{
	document_.autoLayout();
	canvas_->rebuildScene();
	canvas_->frameAll();
	updateWindowTitle();
}

CompileReport MainWindow::recompile()
{
	const CompileReport report = document_.compile(Spirv::Graph::Stage::Fragment);
	lastSpirvWords_ = report.codegen.words;

	std::ostringstream oss;
	oss << "Nodes: " << document_.graph().nodes.size()
		<< " | Links: " << document_.graph().links.size()
		<< " | Groups: " << document_.graph().groups.size() << "\n";

	if (!report.issues.empty()) {
		oss << "Validation errors (" << report.issues.size() << "):\n";
		for (const auto& problem : report.issues) {
			oss << "  - node " << problem.nodeId << ": "
				<< Spirv::Graph::graphIssueName(problem.issue);
			if (problem.linkIndex != Spirv::Graph::kNoLink) {
				oss << " (link " << problem.linkIndex << ")";
			}
			oss << "\n";
		}
		statusSummary_->setText("Invalid graph");
	} else if (!report.codegen.ok) {
		oss << "CodeGen failed: " << report.codegen.diagnostic << "\n";
		statusSummary_->setText("CodeGen error");
	} else if (!report.spirvValid) {
		oss << "spirv-val failed:\n" << report.spirvValMessage << "\n";
		statusSummary_->setText("SPIR-V invalid");
	} else {
		const auto& lay = report.codegen.layout;
		oss << "OK | SPIR-V words: " << report.codegen.words.size()
			<< " (" << (report.codegen.words.size() * 4u) << " bytes)"
			<< " | Topology hash: 0x" << std::hex << lay.topologyHash << std::dec << "\n";
		oss << "Outputs: " << lay.outputAttachmentCount
			<< " | Textures: " << lay.textures.size()
			<< " | SSBOs: " << lay.storageBuffers.size()
			<< " | Material UBO bytes: " << lay.materialUniformBytes << "\n";
		for (const auto& t : lay.textures) {
			oss << "  tex param=" << t.paramIndex
				<< " type=" << Spirv::Graph::portTypeName(t.resourceType)
				<< " set=" << t.set << " binding=" << t.textureBinding << "\n";
		}
		for (const auto& s : lay.storageBuffers) {
			oss << "  ssbo param=" << s.paramIndex
				<< " set=" << s.set << " binding=" << s.binding
				<< " stride=" << s.elementStride << "\n";
		}
		statusSummary_->setText(QString("OK | %1 words | %2 tex | %3 ssbo")
				.arg(report.codegen.words.size())
				.arg(lay.textures.size())
				.arg(lay.storageBuffers.size()));
	}
	diagnosticsView_->setPlainText(QString::fromStdString(oss.str()));
	glslView_->setPlainText(QString::fromStdString(report.glslPreview));
	return report;
}

void MainWindow::onOpen()
{
	const QString path = QFileDialog::getOpenFileName(
			this, "Open Shader Graph JSON", QString(), "Shader Graph JSON (*.json);;All Files (*)");
	if (!path.isEmpty()) {
		(void)openFile(path);
	}
}

void MainWindow::onSave()
{
	if (document_.filePath().isEmpty()) {
		onSaveAs();
		return;
	}
	(void)saveFile(document_.filePath());
}

void MainWindow::onSaveAs()
{
	const QString path = QFileDialog::getSaveFileName(
			this, "Save Shader Graph JSON", "material.json", "Shader Graph JSON (*.json)");
	if (!path.isEmpty()) {
		(void)saveFile(path);
	}
}

void MainWindow::onExportSpv()
{
	const CompileReport report = recompile();
	if (!report.ok()) {
		QMessageBox::warning(this, "Export failed",
				"Graph must validate and compile to valid SPIR-V before export.");
		return;
	}
	const QString path = QFileDialog::getSaveFileName(
			this, "Export SPIR-V Binary", "material.spv", "SPIR-V Binary (*.spv)");
	if (path.isEmpty()) {
		return;
	}
	std::string err;
	if (!GraphDocument::exportSpvFile(path, report.codegen.words, &err)) {
		QMessageBox::warning(this, "Export failed", QString::fromStdString(err));
	}
}

} // namespace ShaderGraphEditor
