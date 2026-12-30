/**
 * @file NodeCanvasView.cpp
 * @brief Blender-inspired dark node-graph canvas implementation.
 */
#include "NodeCanvasView.hpp"
#include <SpirvAsm/Graph/NodeRegistry.hpp>
#include <QGraphicsEllipseItem>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace ShaderGraphEditor {
namespace {

constexpr qreal kNodeWidth = 210.0;
constexpr qreal kHeaderHeight = 26.0;
constexpr qreal kPortRowHeight = 22.0;
constexpr qreal kSocketRadius = 6.0;

QColor portColor(Spirv::Graph::PortType type)
{
	switch (type) {
	case Spirv::Graph::PortType::Float: return QColor(161, 161, 161);
	case Spirv::Graph::PortType::Vec2: return QColor(99, 199, 217);
	case Spirv::Graph::PortType::Vec3: return QColor(99, 99, 199);
	case Spirv::Graph::PortType::Vec4: return QColor(160, 120, 210);
	case Spirv::Graph::PortType::Colour: return QColor(199, 199, 41);
	case Spirv::Graph::PortType::Mat4: return QColor(199, 99, 199);
	case Spirv::Graph::PortType::Texture2D:
	case Spirv::Graph::PortType::TextureCube:
	case Spirv::Graph::PortType::Texture2DArray: return QColor(230, 140, 48);
	case Spirv::Graph::PortType::Sampler: return QColor(200, 165, 95);
	case Spirv::Graph::PortType::StorageBuffer: return QColor(85, 199, 110);
	}
	return QColor(180, 180, 180);
}

QColor headerColor(const Spirv::Graph::Node& node)
{
	using K = Spirv::Graph::NodeKind;
	switch (node.kind) {
	case K::Output:
	case K::SurfaceOutput:
	case K::ForwardOutput:
	case K::VertexOutput:
		return QColor(135, 38, 44);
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
		return QColor(156, 86, 26);
	case K::GroupInstance:
	case K::RepeatLoop:
		return QColor(42, 112, 74);
	case K::Geometry:
	case K::TexCoord:
	case K::Time:
	case K::ScreenPosition:
	case K::FrameLighting:
	case K::VertexInput:
	case K::VertexTransform:
		return QColor(115, 38, 72);
	default:
		return QColor(52, 88, 128);
	}
}

struct PortSpec {
	QString name;
	Spirv::Graph::PortType type;
};

void gatherPorts(const Spirv::Graph::Graph& g, const Spirv::Graph::Node& node,
		std::vector<PortSpec>& inputs, std::vector<PortSpec>& outputs)
{
	inputs.clear();
	outputs.clear();
	if (node.kind == Spirv::Graph::NodeKind::GroupInstance
			|| node.kind == Spirv::Graph::NodeKind::RepeatLoop) {
		if (const auto* def = Spirv::Graph::findGroup(g, node.groupName)) {
			for (const auto& p : def->inputs) {
				inputs.push_back({QString::fromStdString(p.name), p.type});
			}
			for (const auto& p : def->outputs) {
				outputs.push_back({QString::fromStdString(p.name), p.type});
			}
			return;
		}
	}
	if (const auto* info = Spirv::Graph::nodeType(node.kind)) {
		for (const auto& p : info->inputs) {
			inputs.push_back({QString::fromUtf8(p.name), p.type});
		}
		for (const auto& p : info->outputs) {
			outputs.push_back({QString::fromUtf8(p.name), p.type});
		}
	}
}

QPainterPath bezierPath(QPointF a, QPointF b)
{
	const qreal dx = std::max(50.0, std::abs(b.x() - a.x()) * 0.5);
	QPainterPath p(a);
	p.cubicTo(QPointF(a.x() + dx, a.y()), QPointF(b.x() - dx, b.y()), b);
	return p;
}

} // namespace

class PortSocketItem : public QGraphicsEllipseItem {
public:
	PortSocketItem(NodeCanvasView* view, std::uint32_t nodeId, std::uint8_t portIndex,
			bool isOutput, Spirv::Graph::PortType type, QGraphicsItem* parent)
		: QGraphicsEllipseItem(-kSocketRadius, -kSocketRadius,
				kSocketRadius * 2.0, kSocketRadius * 2.0, parent)
		, view_(view)
		, nodeId_(nodeId)
		, portIndex_(portIndex)
		, isOutput_(isOutput)
		, type_(type)
	{
		setBrush(portColor(type));
		setPen(QPen(QColor(22, 22, 22), 1.5));
		setAcceptHoverEvents(true);
		setZValue(3.0);
	}

	std::uint32_t nodeId() const noexcept { return nodeId_; }
	std::uint8_t portIndex() const noexcept { return portIndex_; }
	bool isOutput() const noexcept { return isOutput_; }
	Spirv::Graph::PortType portType() const noexcept { return type_; }
	QPointF centerScenePos() const { return mapToScene(QPointF(0.0, 0.0)); }

protected:
	void mousePressEvent(QGraphicsSceneMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton) {
			view_->beginWireDrag(this);
			event->accept();
			return;
		}
		QGraphicsEllipseItem::mousePressEvent(event);
	}

	void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override
	{
		view_->updateWireDrag(event->scenePos());
		event->accept();
	}

	void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton) {
			PortSocketItem* target = nullptr;
			for (QGraphicsItem* item : scene()->items(event->scenePos())) {
				if (auto* sock = dynamic_cast<PortSocketItem*>(item)) {
					target = sock;
					break;
				}
			}
			view_->finishWireDrag(target);
			event->accept();
			return;
		}
		QGraphicsEllipseItem::mouseReleaseEvent(event);
	}

private:
	NodeCanvasView* view_;
	std::uint32_t nodeId_;
	std::uint8_t portIndex_;
	bool isOutput_;
	Spirv::Graph::PortType type_;
};

class NodeCardItem : public QGraphicsItem {
public:
	NodeCardItem(NodeCanvasView* view, const Spirv::Graph::Graph& g,
			const Spirv::Graph::Node& node)
		: view_(view)
		, nodeId_(node.id)
		, headerColor_(headerColor(node))
	{
		title_ = (node.kind == Spirv::Graph::NodeKind::GroupInstance
				|| node.kind == Spirv::Graph::NodeKind::RepeatLoop)
				&& !node.groupName.empty()
				? QString::fromStdString(node.groupName)
				: QString::fromUtf8(Spirv::Graph::nodeKindName(node.kind));
		if (title_.size() > 28) {
			title_ = title_.right(26).prepend("..");
		}

		std::vector<PortSpec> ins;
		std::vector<PortSpec> outs;
		gatherPorts(g, node, ins, outs);
		const std::size_t rows = std::max<std::size_t>(1u, std::max(ins.size(), outs.size()));
		height_ = kHeaderHeight + 10.0 + static_cast<qreal>(rows) * kPortRowHeight;

		setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
		setZValue(1.0);

		for (std::size_t i = 0; i < ins.size(); ++i) {
			const qreal y = kHeaderHeight + 16.0 + static_cast<qreal>(i) * kPortRowHeight;
			auto* sock = new PortSocketItem(view_, nodeId_, static_cast<std::uint8_t>(i),
					false, ins[i].type, this);
			sock->setPos(0.0, y);
			inputSockets_.push_back(sock);

			auto* label = new QGraphicsSimpleTextItem(ins[i].name, this);
			label->setBrush(QColor(220, 220, 220));
			label->setPos(11.0, y - 8.0);
		}
		for (std::size_t i = 0; i < outs.size(); ++i) {
			const qreal y = kHeaderHeight + 16.0 + static_cast<qreal>(i) * kPortRowHeight;
			auto* sock = new PortSocketItem(view_, nodeId_, static_cast<std::uint8_t>(i),
					true, outs[i].type, this);
			sock->setPos(kNodeWidth, y);
			outputSockets_.push_back(sock);

			auto* label = new QGraphicsSimpleTextItem(outs[i].name, this);
			label->setBrush(QColor(220, 220, 220));
			const qreal lw = label->boundingRect().width();
			label->setPos(kNodeWidth - 11.0 - lw, y - 8.0);
		}
	}

	std::uint32_t nodeId() const noexcept { return nodeId_; }

	PortSocketItem* inputSocket(std::uint8_t idx) const
	{
		return idx < inputSockets_.size() ? inputSockets_[idx] : nullptr;
	}

	PortSocketItem* outputSocket(std::uint8_t idx) const
	{
		return idx < outputSockets_.size() ? outputSockets_[idx] : nullptr;
	}

	QRectF boundingRect() const override
	{
		return QRectF(-8.0, -2.0, kNodeWidth + 16.0, height_ + 4.0);
	}

	void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
	{
		painter->setRenderHint(QPainter::Antialiasing, true);
		const QRectF bodyRect(0.0, 0.0, kNodeWidth, height_);
		painter->setBrush(QColor(46, 46, 46, 240));
		painter->setPen(isSelected()
				? QPen(QColor(235, 145, 50), 2.2)
				: QPen(QColor(22, 22, 22), 1.4));
		painter->drawRoundedRect(bodyRect, 7.0, 7.0);

		QPainterPath hdrPath;
		hdrPath.addRoundedRect(QRectF(0.0, 0.0, kNodeWidth, kHeaderHeight), 7.0, 7.0);
		hdrPath.addRect(QRectF(0.0, kHeaderHeight - 7.0, kNodeWidth, 7.0));
		painter->setBrush(headerColor_);
		painter->setPen(Qt::NoPen);
		painter->drawPath(hdrPath.simplified());

		painter->setPen(QColor(242, 242, 242));
		QFont f = painter->font();
		f.setBold(true);
		painter->setFont(f);
		painter->drawText(QRectF(10.0, 0.0, kNodeWidth - 46.0, kHeaderHeight),
				Qt::AlignVCenter | Qt::AlignLeft, title_);

		painter->setPen(QColor(210, 210, 210, 170));
		f.setBold(false);
		f.setPointSizeF(std::max(7.0, f.pointSizeF() - 1.0));
		painter->setFont(f);
		painter->drawText(QRectF(kNodeWidth - 42.0, 0.0, 34.0, kHeaderHeight),
				Qt::AlignVCenter | Qt::AlignRight, QString("#%1").arg(nodeId_));
	}

protected:
	QVariant itemChange(GraphicsItemChange change, const QVariant& value) override
	{
		if (change == ItemPositionHasChanged && view_ != nullptr) {
			view_->onNodeMoved(nodeId_, value.toPointF());
		}
		return QGraphicsItem::itemChange(change, value);
	}

private:
	NodeCanvasView* view_;
	std::uint32_t nodeId_;
	QColor headerColor_;
	QString title_;
	qreal height_ = 64.0;
	std::vector<PortSocketItem*> inputSockets_;
	std::vector<PortSocketItem*> outputSockets_;
};

NodeCanvasView::NodeCanvasView(GraphDocument* document, QWidget* parent)
	: QGraphicsView(parent)
	, document_(document)
	, scene_(new QGraphicsScene(this))
{
	setScene(scene_);
	setRenderHint(QPainter::Antialiasing, true);
	setDragMode(QGraphicsView::RubberBandDrag);
	setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
	setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
	setSceneRect(-4000.0, -4000.0, 8000.0, 8000.0);

	connect(scene_, &QGraphicsScene::selectionChanged, this, [this]() {
		const auto id = selectedNodeId();
		emit selectionChangedNode(id.value_or(0u), id.has_value());
	});
}

void NodeCanvasView::rebuildScene()
{
	cancelWireDrag();
	scene_->clear();
	nodeItems_.clear();
	wireItems_.clear();
	if (document_ == nullptr) {
		return;
	}
	const auto& g = document_->graph();
	for (const auto& node : g.nodes) {
		auto* card = new NodeCardItem(this, g, node);
		card->setPos(document_->nodePosition(node.id));
		scene_->addItem(card);
		nodeItems_[node.id] = card;
	}
	refreshWires();
}

void NodeCanvasView::frameAll()
{
	if (nodeItems_.empty()) {
		centerOn(0.0, 0.0);
		return;
	}
	QRectF bounds;
	for (const auto& [id, item] : nodeItems_) {
		bounds = bounds.united(item->sceneBoundingRect());
	}
	fitInView(bounds.adjusted(-60.0, -60.0, 60.0, 60.0), Qt::KeepAspectRatio);
}

std::optional<std::uint32_t> NodeCanvasView::selectedNodeId() const
{
	const auto items = scene_->selectedItems();
	if (items.size() != 1) {
		return std::nullopt;
	}
	if (const auto* card = dynamic_cast<const NodeCardItem*>(items.front())) {
		return card->nodeId();
	}
	return std::nullopt;
}

void NodeCanvasView::onNodeMoved(std::uint32_t nodeId, QPointF scenePos)
{
	if (document_ != nullptr) {
		document_->setNodePosition(nodeId, scenePos);
	}
	refreshWires();
}

void NodeCanvasView::beginWireDrag(PortSocketItem* socket)
{
	cancelWireDrag();
	dragSource_ = socket;
	dragPreviewWire_ = scene_->addPath(QPainterPath(), QPen(QColor(235, 190, 90), 2.2, Qt::DashLine));
	dragPreviewWire_->setZValue(2.0);
}

void NodeCanvasView::updateWireDrag(QPointF scenePos)
{
	if (dragSource_ == nullptr || dragPreviewWire_ == nullptr) {
		return;
	}
	const QPointF p0 = dragSource_->centerScenePos();
	dragPreviewWire_->setPath(dragSource_->isOutput()
			? bezierPath(p0, scenePos)
			: bezierPath(scenePos, p0));
}

void NodeCanvasView::finishWireDrag(PortSocketItem* target)
{
	if (dragSource_ != nullptr && target != nullptr && target != dragSource_
			&& dragSource_->isOutput() != target->isOutput() && document_ != nullptr) {
		PortSocketItem* outSock = dragSource_->isOutput() ? dragSource_ : target;
		PortSocketItem* inSock = dragSource_->isOutput() ? target : dragSource_;
		if (document_->addLink(outSock->nodeId(), outSock->portIndex(),
					inSock->nodeId(), inSock->portIndex())) {
			refreshWires();
			emit graphModified();
		}
	}
	cancelWireDrag();
}

void NodeCanvasView::cancelWireDrag()
{
	if (dragPreviewWire_ != nullptr) {
		scene_->removeItem(dragPreviewWire_);
		delete dragPreviewWire_;
		dragPreviewWire_ = nullptr;
	}
	dragSource_ = nullptr;
}

void NodeCanvasView::refreshWires()
{
	for (auto* item : wireItems_) {
		scene_->removeItem(item);
		delete item;
	}
	wireItems_.clear();
	if (document_ == nullptr) {
		return;
	}
	for (const auto& link : document_->graph().links) {
		const auto fromIt = nodeItems_.find(link.fromNode);
		const auto toIt = nodeItems_.find(link.toNode);
		if (fromIt == nodeItems_.end() || toIt == nodeItems_.end()) {
			continue;
		}
		PortSocketItem* fromSock = fromIt->second->outputSocket(link.fromPort);
		PortSocketItem* toSock = toIt->second->inputSocket(link.toPort);
		if (fromSock == nullptr || toSock == nullptr) {
			continue;
		}
		QPen pen(portColor(fromSock->portType()), 2.2);
		pen.setCapStyle(Qt::RoundCap);
		auto* wire = scene_->addPath(
				bezierPath(fromSock->centerScenePos(), toSock->centerScenePos()), pen);
		wire->setZValue(0.0);
		wireItems_.push_back(wire);
	}
}

void NodeCanvasView::drawBackground(QPainter* painter, const QRectF& rect)
{
	painter->fillRect(rect, QColor(30, 30, 30));
	const int minor = 24;
	const int major = 120;
	const qreal left = std::floor(rect.left() / minor) * minor;
	const qreal top = std::floor(rect.top() / minor) * minor;

	painter->setPen(QPen(QColor(42, 42, 42), 1.0));
	for (qreal x = left; x < rect.right(); x += minor) {
		painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
	}
	for (qreal y = top; y < rect.bottom(); y += minor) {
		painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
	}

	const qreal mLeft = std::floor(rect.left() / major) * major;
	const qreal mTop = std::floor(rect.top() / major) * major;
	painter->setPen(QPen(QColor(54, 54, 54), 1.2));
	for (qreal x = mLeft; x < rect.right(); x += major) {
		painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
	}
	for (qreal y = mTop; y < rect.bottom(); y += major) {
		painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
	}
}

void NodeCanvasView::wheelEvent(QWheelEvent* event)
{
	const qreal factor = event->angleDelta().y() > 0 ? 1.15 : (1.0 / 1.15);
	const qreal current = transform().m11();
	if ((current > 0.15 || factor > 1.0) && (current < 3.5 || factor < 1.0)) {
		scale(factor, factor);
	}
	event->accept();
}

void NodeCanvasView::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::MiddleButton
			|| (event->button() == Qt::RightButton && itemAt(event->pos()) == nullptr)) {
		panning_ = true;
		lastPanPos_ = event->pos();
		setCursor(Qt::ClosedHandCursor);
		event->accept();
		return;
	}
	QGraphicsView::mousePressEvent(event);
}

void NodeCanvasView::mouseMoveEvent(QMouseEvent* event)
{
	if (panning_) {
		const QPoint delta = event->pos() - lastPanPos_;
		lastPanPos_ = event->pos();
		horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
		verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
		event->accept();
		return;
	}
	QGraphicsView::mouseMoveEvent(event);
}

void NodeCanvasView::mouseReleaseEvent(QMouseEvent* event)
{
	if (panning_ && (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton)) {
		panning_ = false;
		unsetCursor();
		event->accept();
		return;
	}
	QGraphicsView::mouseReleaseEvent(event);
}

void NodeCanvasView::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
		std::vector<std::uint32_t> toDelete;
		for (QGraphicsItem* item : scene_->selectedItems()) {
			if (auto* card = dynamic_cast<NodeCardItem*>(item)) {
				toDelete.push_back(card->nodeId());
			}
		}
		if (!toDelete.empty() && document_ != nullptr) {
			for (std::uint32_t id : toDelete) {
				document_->removeNode(id);
			}
			rebuildScene();
			emit graphModified();
			event->accept();
			return;
		}
	} else if (event->key() == Qt::Key_Home || event->key() == Qt::Key_F) {
		frameAll();
		event->accept();
		return;
	}
	QGraphicsView::keyPressEvent(event);
}

} // namespace ShaderGraphEditor
