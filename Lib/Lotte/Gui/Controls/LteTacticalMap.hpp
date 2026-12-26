#ifndef LTETACTICALMAP_HPP
#define LTETACTICALMAP_HPP
/**
 * @file LteTacticalMap.hpp
 * @brief Zoomable, pannable 2D tactical/world map canvas with layers, FoV cones, and waypoints.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One positioned marker (with optional FoV cone) rendered on a @ref Lotte::Gui::TacticalMapCanvas. */
struct TacticalMapMarker {
	/** @brief Logical marker identifier. */
	std::string id;
	/** @brief Optional display label drawn near the marker. */
	std::string label;
	/** @brief Position in 2D world coordinates. */
	glm::fvec2 worldPosition { 0.0f };
	/** @brief Marker fill/tint colour. */
	glm::fvec4 colour { 0.90f, 0.28f, 0.25f, 1.0f };
	/** @brief Marker radius in screen pixels. */
	float radius = 6.0f;
	/** @brief Layer index used for visibility filtering and draw ordering. */
	int layer = 0;
	/** @brief Draws a radial FoV wedge when true. */
	bool hasFovCone = false;
	/** @brief Facing angle in screen radians (`0` = right, `-pi/2` = up). */
	float headingRadians = 0.0f;
	/** @brief FoV cone angular width in radians. */
	float fovRadians = 1.04719755f;
	/** @brief FoV cone reach in world units. */
	float fovRangeWorld = 25.0f;
	/** @brief FoV cone fill colour. */
	glm::fvec4 fovColour { 0.35f, 0.80f, 0.45f, 0.22f };
	/** @brief Optional marker icon. */
	GuiTextureBinding icon {};
	/** @brief Normalized UV rectangle within @ref icon. */
	TextureCoordDuo iconUv {};
};

/** @brief Visual and interaction style for @ref Lotte::Gui::TacticalMapCanvas. */
struct TacticalMapStyle {
	/** @brief Canvas background fill. */
	glm::fvec4 background { 0.06f, 0.09f, 0.08f, 0.95f };
	/** @brief Coordinate grid line colour. */
	glm::fvec4 gridColour { 0.20f, 0.34f, 0.26f, 0.45f };
	/** @brief Canvas border colour. */
	glm::fvec4 borderColour { 0.42f, 0.56f, 0.46f, 0.90f };
	/** @brief Marker label text colour. */
	glm::fvec4 labelColour { 0.90f, 0.96f, 0.90f, 0.95f };
	/** @brief World-unit spacing between grid lines (`0` disables grid). */
	float gridSpacingWorld = 10.0f;
	/** @brief Pointer travel before left-drag pans instead of clicking a waypoint. */
	float dragPanThreshold = 4.0f;
};

/** @brief Interactive zoomable/pannable 2D tactical map canvas. */
class MH_LOTTE_API TacticalMapCanvas : public Widget {
public:
	TacticalMapCanvas() { setFlag(true, WidgetStateFlag::Enabled); }

	/// @name View transform
	///@{
	void setCenterWorld(glm::fvec2 worldPos);
	glm::fvec2 centerWorld() const noexcept { return centerWorld_; }
	void setZoom(float pixelsPerWorldUnit);
	float zoom() const noexcept { return zoom_; }
	void setZoomRange(float minZoom, float maxZoom) noexcept;
	void panByScreenDelta(glm::fvec2 screenDelta);
	void zoomAtScreenPoint(float factor, glm::fvec2 screenPoint);
	glm::fvec2 worldToScreen(glm::fvec2 worldPos) const noexcept;
	glm::fvec2 screenToWorld(glm::fvec2 screenPos) const noexcept;
	///@}

	/// @name Backdrop and markers
	///@{
	void setMapTexture(GuiTextureBinding binding, glm::fvec2 worldMin, glm::fvec2 worldMax) noexcept;
	void clearMapTexture() noexcept { mapTexture_ = {}; }
	void setMarkers(std::vector<TacticalMapMarker> markers) { markers_ = std::move(markers); }
	void addMarker(TacticalMapMarker marker) { markers_.push_back(std::move(marker)); }
	void clearMarkers() noexcept { markers_.clear(); }
	const std::vector<TacticalMapMarker>& markers() const noexcept { return markers_; }
	void setLayerVisible(int layer, bool visible);
	bool isLayerVisible(int layer) const noexcept;
	///@}

	const TacticalMapStyle& tacticalMapStyle() const noexcept { return style_; }
	void setTacticalMapStyle(const TacticalMapStyle& value) noexcept { style_ = value; }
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

	/** @brief Emitted when clicking empty map space (world coordinates). */
	Elv::Util::Signal<glm::fvec2> waypointClicked;
	/** @brief Emitted when clicking a visible marker. */
	Elv::Util::Signal<const TacticalMapMarker&> markerClicked;
	/** @brief Emitted when center or zoom changes. */
	Elv::Util::Signal<glm::fvec2, float> viewChanged;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	glm::fvec2 centerWorld_ { 0.0f };
	float zoom_ = 4.0f;
	float minZoom_ = 0.25f;
	float maxZoom_ = 64.0f;

	GuiTextureBinding mapTexture_ {};
	glm::fvec2 mapWorldMin_ { -100.0f };
	glm::fvec2 mapWorldMax_ { 100.0f };
	std::vector<TacticalMapMarker> markers_;
	std::unordered_map<int, bool> layerVisibility_;
	TacticalMapStyle style_;
	TextPainter textPainter_;

	bool pressing_ = false;
	bool dragging_ = false;
	glm::fvec2 pressPos_ { 0.0f };
	glm::fvec2 lastPos_ { 0.0f };
};

} // namespace Gui
} // namespace Lotte

#endif // LTETACTICALMAP_HPP
