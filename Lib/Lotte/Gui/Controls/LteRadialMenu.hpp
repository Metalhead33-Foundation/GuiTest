#ifndef LTERADIALMENU_HPP
#define LTERADIALMENU_HPP
/**
 * @file LteRadialMenu.hpp
 * @brief Pie/radial selector wheel for mouse-angle, gamepad-stick, and keyboard quick selection.
 *
 * Renders N angular slices via analytical `SdfArc` wedges with hover expansion, optional icons,
 * center deadzone cancellation, and center caption preview.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One selectable wedge inside a @ref Lotte::Gui::RadialMenu. */
struct RadialMenuItem {
	/** @brief Logical item identifier. */
	std::string id;
	/** @brief Display caption shown in the wheel center while hovered. */
	std::string label;
	/** @brief Optional icon drawn at the wedge midpoint. */
	GuiTextureBinding icon {};
	/** @brief Normalized UV rectangle within @ref icon. */
	TextureCoordDuo iconUv {};
	/** @brief Accent tint used for the hovered wedge border/highlight. */
	glm::fvec4 accentColour { 0.90f, 0.76f, 0.36f, 1.0f };
	/** @brief Disabled items stay visible but cannot be confirmed. */
	bool enabled = true;
};

/** @brief Geometry and palette settings for @ref Lotte::Gui::RadialMenu. */
struct RadialMenuStyle {
	/** @brief Inner radius of each wedge in pixels. */
	float innerRadius = 44.0f;
	/** @brief Outer radius of unhovered wedges in pixels. */
	float outerRadius = 128.0f;
	/** @brief Extra radial expansion applied to the hovered wedge. */
	float hoverExpand = 12.0f;
	/** @brief Angular gap between neighboring wedges in radians. */
	float gapRadians = 0.04f;
	/** @brief Angle of slice 0's center in screen radians (`-pi/2` = top). */
	float startAngleRadians = -1.5707963267948966f;
	/** @brief Fraction of @ref outerRadius treated as a no-selection center deadzone. */
	float deadzoneRatio = 0.25f;
	/** @brief Unhovered slice fill. */
	glm::fvec4 sliceColour { 0.14f, 0.16f, 0.22f, 0.88f };
	/** @brief Hovered slice fill. */
	glm::fvec4 sliceHoverColour { 0.28f, 0.34f, 0.46f, 0.95f };
	/** @brief Disabled slice fill. */
	glm::fvec4 sliceDisabledColour { 0.10f, 0.10f, 0.12f, 0.65f };
	/** @brief Wedge border colour. */
	glm::fvec4 borderColour { 0.50f, 0.54f, 0.62f, 0.90f };
	/** @brief Center hub fill. */
	glm::fvec4 centerColour { 0.08f, 0.09f, 0.12f, 0.92f };
	/** @brief Center caption text colour. */
	glm::fvec4 textColour { 0.96f, 0.94f, 0.88f, 1.0f };
};

/** @brief Radial quick-selection wheel supporting mouse angle, gamepad stick, and keyboard input. */
class MH_LOTTE_API RadialMenu : public Widget {
public:
	RadialMenu();

	/** @brief Replaces the wheel's items and resets hover state. */
	void setItems(std::vector<RadialMenuItem> items);
	const std::vector<RadialMenuItem>& items() const noexcept { return items_; }

	const RadialMenuStyle& radialMenuStyle() const noexcept { return style_; }
	void setRadialMenuStyle(const RadialMenuStyle& value) noexcept;
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }

	/** @brief When true (default), confirming a slice closes the wheel. */
	bool closeOnSelect() const noexcept { return closeOnSelect_; }
	void setCloseOnSelect(bool value) noexcept { closeOnSelect_ = value; }

	/** @brief Opens the wheel centered at @p center in screen pixels. */
	void openAt(glm::fvec2 center);
	/** @brief Closes the wheel and clears the hovered index. */
	void close();
	/** @brief True while the wheel is open and visible. */
	bool isOpen() const noexcept { return open_ && !hidden(); }
	glm::fvec2 center() const noexcept { return center_; }

	/** @brief Currently hovered slice index, or `-1` when none / in deadzone. */
	int hoveredIndex() const noexcept { return hoveredIndex_; }
	/** @brief Computes the slice index at screen pixel @p point, or `-1` inside deadzone. */
	int sliceAtPoint(const glm::fvec2& point) const noexcept;
	/** @brief Updates hovered slice from a normalized gamepad stick vector (`+y` down). */
	int setStickDirection(glm::fvec2 stick, float deadzone = 0.25f);
	/** @brief Steps selection forward or backward across enabled slices. */
	bool stepSelection(int delta);
	/** @brief Confirms the currently hovered slice if valid and enabled. */
	bool confirmSelection();
	/** @brief Closes the wheel and emits @ref cancelled. */
	void cancel();

	bool selectable() const noexcept override { return true; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted when @ref hoveredIndex() changes. */
	Elv::Util::Signal<int> hoverChanged;
	/** @brief Emitted when a slice is confirmed. */
	Elv::Util::Signal<std::size_t, const RadialMenuItem&> itemSelected;
	/** @brief Emitted when the wheel is cancelled. */
	Elv::Util::Signal<> cancelled;

protected:
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	void setHovered(int index);
	int sliceAtAngle(float angleRadians) const noexcept;

	std::vector<RadialMenuItem> items_;
	RadialMenuStyle style_;
	TextPainter textPainter_;
	glm::fvec2 center_ { 0.0f };
	int hoveredIndex_ = -1;
	bool open_ = false;
	bool closeOnSelect_ = true;
};

} // namespace Gui
} // namespace Lotte

#endif // LTERADIALMENU_HPP
