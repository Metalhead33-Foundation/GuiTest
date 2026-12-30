#ifndef SHADER_GRAPH_EDITOR_CANVAS_VIEW_HPP
#define SHADER_GRAPH_EDITOR_CANVAS_VIEW_HPP
/**
 * @file NodeCanvasView.hpp
 * @brief Blender-inspired dark node-graph canvas built on `QGraphicsView`.
 *
 * Supports grid rendering, wheel zoom, middle/right-drag panning, draggable
 * category-colored node cards, typed port sockets, interactive cubic Bézier
 * wire dragging/replacement, and Delete-key node/wire removal.
 */
#include "GraphDocument.hpp"
#include <QGraphicsPathItem>
#include <QGraphicsView>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace ShaderGraphEditor {

class NodeCardItem;
class PortSocketItem;

/** @brief Interactive dark node-graph canvas view synchronized with a @ref GraphDocument. */
class NodeCanvasView : public QGraphicsView {
	Q_OBJECT
public:
	explicit NodeCanvasView(GraphDocument* document, QWidget* parent = nullptr);

	/** @brief Rebuilds all scene items from the bound @ref GraphDocument. */
	void rebuildScene();
	/** @brief Frames all nodes inside the viewport. */
	void frameAll();
	/** @brief Returns the currently selected node id, if exactly one node is selected. */
	[[nodiscard]] std::optional<std::uint32_t> selectedNodeId() const;

	void onNodeMoved(std::uint32_t nodeId, QPointF scenePos);
	void beginWireDrag(PortSocketItem* socket);
	void updateWireDrag(QPointF scenePos);
	void finishWireDrag(PortSocketItem* target);
	void cancelWireDrag();

signals:
	void selectionChangedNode(std::uint32_t nodeId, bool hasSelection);
	void graphModified();

protected:
	void drawBackground(QPainter* painter, const QRectF& rect) override;
	void wheelEvent(QWheelEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;

private:
	void refreshWires();

	GraphDocument* document_ = nullptr;
	QGraphicsScene* scene_ = nullptr;
	std::unordered_map<std::uint32_t, NodeCardItem*> nodeItems_;
	std::vector<QGraphicsPathItem*> wireItems_;

	bool panning_ = false;
	QPoint lastPanPos_;

	PortSocketItem* dragSource_ = nullptr;
	QGraphicsPathItem* dragPreviewWire_ = nullptr;
};

} // namespace ShaderGraphEditor

#endif // SHADER_GRAPH_EDITOR_CANVAS_VIEW_HPP
