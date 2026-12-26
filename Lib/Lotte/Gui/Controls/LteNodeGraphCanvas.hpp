#ifndef LTENODEGRAPHCANVAS_HPP
#define LTENODEGRAPHCANVAS_HPP
/**
 * @file LteNodeGraphCanvas.hpp
 * @brief Pan/zoom node constellation canvas for skill trees, perk graphs, and dialogue graphs.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One node inside a @ref Lotte::Gui::NodeGraphCanvas. */
struct GraphNode {
	std::string id;
	std::string label;
	glm::fvec2 position { 0.0f };
	float radius = 18.0f;
	bool unlocked = false;
	bool available = true;
	glm::fvec4 colour { 0.45f, 0.65f, 0.95f, 1.0f };
	glm::fvec4 unlockedColour { 0.95f, 0.82f, 0.35f, 1.0f };
	glm::fvec4 glowColour { 0.70f, 0.85f, 1.0f, 0.45f };
	GuiTextureBinding icon {};
	TextureCoordDuo iconUv {};
};

/** @brief Connecting edge between two nodes inside a @ref Lotte::Gui::NodeGraphCanvas. */
struct GraphEdge {
	std::string fromId;
	std::string toId;
	bool active = false;
	glm::fvec4 colour { 0.35f, 0.48f, 0.70f, 0.75f };
	glm::fvec4 activeColour { 0.95f, 0.82f, 0.38f, 0.95f };
	float thickness = 2.0f;
};

/** @brief Visual and interaction style for @ref Lotte::Gui::NodeGraphCanvas. */
struct NodeGraphStyle {
	glm::fvec4 background { 0.04f, 0.05f, 0.09f, 0.95f };
	glm::fvec4 borderColour { 0.38f, 0.46f, 0.64f, 0.85f };
	glm::fvec4 selectedRingColour { 1.0f, 0.94f, 0.70f, 1.0f };
	glm::fvec4 labelColour { 0.92f, 0.94f, 0.98f, 0.95f };
	float glowScale = 1.55f;
	bool additiveGlow = true;
	float dragPanThreshold = 4.0f;
};

/** @brief Interactive pan/zoom constellation graph with additive glow halos and directional nav. */
class MH_LOTTE_API NodeGraphCanvas : public Widget {
public:
	NodeGraphCanvas() { setFlag(true, WidgetStateFlag::Enabled); }

	/// @name Graph data
	///@{
	void setNodes(std::vector<GraphNode> nodes) { nodes_ = std::move(nodes); }
	void addNode(GraphNode node) { nodes_.push_back(std::move(node)); }
	const std::vector<GraphNode>& nodes() const noexcept { return nodes_; }
	void setEdges(std::vector<GraphEdge> edges) { edges_ = std::move(edges); }
	void addEdge(GraphEdge edge) { edges_.push_back(std::move(edge)); }
	const std::vector<GraphEdge>& edges() const noexcept { return edges_; }
	const GraphNode* findNode(std::string_view id) const noexcept;
	///@}

	/// @name Camera
	///@{
	void setCameraCenter(glm::fvec2 center);
	glm::fvec2 cameraCenter() const noexcept { return cameraCenter_; }
	void setZoom(float zoom);
	float zoom() const noexcept { return zoom_; }
	void setZoomRange(float minZoom, float maxZoom) noexcept;
	glm::fvec2 worldToScreen(glm::fvec2 worldPos) const noexcept;
	glm::fvec2 screenToWorld(glm::fvec2 screenPos) const noexcept;
	///@}

	/// @name Selection and navigation
	///@{
	void selectNode(std::string_view id);
	const std::string& selectedNodeId() const noexcept { return selectedNodeId_; }
	std::optional<std::string> hitTestNode(glm::fvec2 screenPoint) const;
	bool navigateDirection(FocusDirection direction);
	///@}

	const NodeGraphStyle& nodeGraphStyle() const noexcept { return style_; }
	void setNodeGraphStyle(const NodeGraphStyle& value) noexcept { style_ = value; }
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }

	bool selectable() const noexcept override { return true; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool onWheel(float notches, const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted when a node becomes selected. */
	Elv::Util::Signal<const std::string&> nodeSelected;
	/** @brief Emitted when the selected node is activated (second click, double click, or Enter/Space). */
	Elv::Util::Signal<const std::string&> nodeActivated;
	/** @brief Emitted when camera center or zoom changes. */
	Elv::Util::Signal<glm::fvec2, float> viewChanged;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	bool areConnected(std::string_view a, std::string_view b) const noexcept;

	std::vector<GraphNode> nodes_;
	std::vector<GraphEdge> edges_;
	glm::fvec2 cameraCenter_ { 0.0f };
	float zoom_ = 1.0f;
	float minZoom_ = 0.25f;
	float maxZoom_ = 4.0f;
	std::string selectedNodeId_;
	NodeGraphStyle style_;
	TextPainter textPainter_;

	bool pressing_ = false;
	bool dragging_ = false;
	glm::fvec2 pressPos_ { 0.0f };
	glm::fvec2 lastPos_ { 0.0f };
};

} // namespace Gui
} // namespace Lotte

#endif // LTENODEGRAPHCANVAS_HPP
