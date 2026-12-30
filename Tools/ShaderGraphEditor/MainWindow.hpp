#ifndef SHADER_GRAPH_EDITOR_MAIN_WINDOW_HPP
#define SHADER_GRAPH_EDITOR_MAIN_WINDOW_HPP
/**
 * @file MainWindow.hpp
 * @brief Main window of the Blender-inspired Qt6 shader node-graph editor.
 *
 * Hosts the node canvas (`NodeCanvasView`), searchable Node Palette dock
 * (all `NodeKind`s + all builtin composite groups + document groups),
 * right Inspector dock (node id, kind, `groupName`, editable float parameters),
 * and bottom live Validation / SPIR-V Reflection / GLSL Preview dock.
 */
#include "GraphDocument.hpp"
#include <QMainWindow>
#include <cstdint>
#include <vector>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QTreeWidget;
class QTreeWidgetItem;
class QFormLayout;

namespace ShaderGraphEditor {

class NodeCanvasView;

/** @brief Top-level Qt6 main window for editing `lotte-spirv-graph/1` shader graphs. */
class MainWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit MainWindow(QWidget* parent = nullptr);

	/** @brief Opens a `lotte-spirv-graph/1` JSON file in the editor. */
	bool openFile(const QString& path);
	/** @brief Saves the current graph to @p path (including `"editorLayout"`). */
	bool saveFile(const QString& path);
	/** @brief Loads a starter template (`empty`, `gbuffer`, `lambert_core`, `lambert_core_full`). */
	bool loadTemplate(const std::string& name);
	/** @brief Runs validation, SPIR-V generation, `spirv-val`, and refreshes the preview dock. */
	[[nodiscard]] CompileReport recompile();
	/** @brief Arranges nodes topologically and updates the canvas. */
	void runAutoLayout();

private slots:
	void onOpen();
	void onSave();
	void onSaveAs();
	void onExportSpv();
	void onAddPaletteItem(QTreeWidgetItem* item, int column);
	void onFilterPalette(const QString& text);
	void onNodeSelected(std::uint32_t nodeId, bool hasSelection);
	void onGraphModified();

private:
	void buildMenus();
	void buildDocks();
	void populatePalette();
	void updateWindowTitle();
	void clearInspector();

	GraphDocument document_;
	NodeCanvasView* canvas_ = nullptr;
	QLineEdit* paletteFilter_ = nullptr;
	QTreeWidget* paletteTree_ = nullptr;
	QWidget* inspectorHost_ = nullptr;
	QFormLayout* inspectorForm_ = nullptr;
	QPlainTextEdit* diagnosticsView_ = nullptr;
	QPlainTextEdit* glslView_ = nullptr;
	QLabel* statusSummary_ = nullptr;
	std::vector<std::uint32_t> lastSpirvWords_;
	std::uint32_t selectedNodeId_ = 0;
};

} // namespace ShaderGraphEditor

#endif // SHADER_GRAPH_EDITOR_MAIN_WINDOW_HPP
