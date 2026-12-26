#ifndef LTECOMPASSSTRIP_HPP
#define LTECOMPASSSTRIP_HPP
/**
 * @file LteCompassStrip.hpp
 * @brief Scrolling horizontal bearing ribbon with cardinal ticks and world-projected POI markers.
 *
 * Reuses @ref Lotte::Gui::computeRelativeBearingRadians() so compass markers match the same
 * bearing math as Tier 3 world-space HUD projection.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Point-of-interest marker rendered on a @ref Lotte::Gui::CompassStrip. */
struct CompassMarker {
	/** @brief Logical marker identifier. */
	std::string id;
	/** @brief Optional short label drawn near the marker. */
	std::string label;
	/** @brief World-space position used when @ref useExplicitBearing is false. */
	glm::fvec3 worldPosition { 0.0f };
	/** @brief Uses @ref explicitBearingRadians directly instead of projecting @ref worldPosition. */
	bool useExplicitBearing = false;
	/** @brief Absolute world yaw in radians (`0` = North `-Z`, `+pi/2` = East `+X`). */
	float explicitBearingRadians = 0.0f;
	/** @brief Optional marker icon. */
	GuiTextureBinding icon {};
	/** @brief Normalized UV rectangle within @ref icon. */
	TextureCoordDuo iconUv {};
	/** @brief Marker colour tint. */
	glm::fvec4 colour { 1.0f, 0.85f, 0.35f, 1.0f };
	/** @brief Maximum visible distance in world units (`0` = unlimited). */
	float maxDistance = 0.0f;
	/** @brief When true, off-strip markers clamp to the left/right edges. */
	bool clampToEdge = true;
};

/** @brief Visual style for @ref Lotte::Gui::CompassStrip. */
struct CompassStripStyle {
	/** @brief Strip background fill. */
	glm::fvec4 background { 0.06f, 0.08f, 0.11f, 0.72f };
	/** @brief Strip border colour. */
	glm::fvec4 border { 0.55f, 0.58f, 0.65f, 0.65f };
	/** @brief Degree tick colour. */
	glm::fvec4 tickColour { 0.78f, 0.80f, 0.84f, 0.75f };
	/** @brief Cardinal label colour (`N`, `NE`, `E`, ...). */
	glm::fvec4 cardinalTextColour { 0.96f, 0.94f, 0.86f, 0.95f };
	/** @brief Marker icon/square size in pixels. */
	float markerSize = 12.0f;
	/** @brief Minor tick height in pixels. */
	float tickHeight = 6.0f;
	/** @brief Major cardinal tick height in pixels. */
	float majorTickHeight = 11.0f;
};

/** @brief Horizontal bearing compass ribbon showing cardinal headings and POI markers. */
class MH_LOTTE_API CompassStrip : public Widget {
public:
	CompassStrip() { setFlag(true, WidgetStateFlag::Enabled); }

	/** @brief Sets camera heading yaw in radians (`0` = North `-Z`, `+pi/2` = East `+X`). */
	void setHeadingRadians(float yawRadians) noexcept;
	/** @brief Current heading yaw in radians. */
	float headingRadians() const noexcept { return headingRadians_; }
	/** @brief Updates camera world pose and derives heading automatically. */
	void setCameraPose(glm::fvec3 position, glm::fvec3 forward,
			   glm::fvec3 worldUp = glm::fvec3(0.0f, 1.0f, 0.0f)) noexcept;
	/** @brief Sets the angular span visible across the strip width (defaults to `pi`). */
	void setFieldOfViewRadians(float fovRadians) noexcept;
	float fieldOfViewRadians() const noexcept { return fovRadians_; }

	void setMarkers(std::vector<CompassMarker> markers) { markers_ = std::move(markers); }
	void addMarker(CompassMarker marker) { markers_.push_back(std::move(marker)); }
	void clearMarkers() noexcept { markers_.clear(); }
	const std::vector<CompassMarker>& markers() const noexcept { return markers_; }

	const CompassStripStyle& compassStripStyle() const noexcept { return style_; }
	void setCompassStripStyle(const CompassStripStyle& value) noexcept { style_ = value; }
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }

	/** @brief Signed relative bearing in `[-pi, +pi]` (`0` = centered ahead). */
	float relativeBearingForMarker(const CompassMarker& marker) const noexcept;
	/** @brief Screen pixel X for @p marker, or `std::nullopt` when culled. */
	std::optional<float> markerScreenX(const CompassMarker& marker) const noexcept;

	bool selectable() const noexcept override { return false; }
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	glm::fvec3 cameraPos_ { 0.0f };
	glm::fvec3 cameraForward_ { 0.0f, 0.0f, -1.0f };
	glm::fvec3 worldUp_ { 0.0f, 1.0f, 0.0f };
	float headingRadians_ = 0.0f;
	float fovRadians_ = 3.141592653589793f;
	std::vector<CompassMarker> markers_;
	CompassStripStyle style_;
	TextPainter textPainter_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTECOMPASSSTRIP_HPP
