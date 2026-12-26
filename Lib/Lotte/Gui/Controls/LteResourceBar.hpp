#ifndef LTERESOURCEBAR_HPP
#define LTERESOURCEBAR_HPP
/**
 * @file LteResourceBar.hpp
 * @brief Game resource gauge with trailing damage/heal delta drain, segments, skew, and radial mode.
 *
 * Reuses @ref Lotte::Gui::TrailingDeltaValue (`LteTween.hpp`) for smooth delayed lag bars.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteTween.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Geometric layout mode for a @ref Lotte::Gui::ResourceBar. */
enum class ResourceBarShape : std::uint8_t {
	Horizontal, /**< Left-to-right rectangular bar. */
	Vertical,   /**< Bottom-to-top rectangular meter. */
	Angled,     /**< Skewed parallelogram bar using `GuiRenderer::pushTransform()`. */
	RadialArc   /**< Circular ring/arc gauge rendered via `SdfArc`. */
};

/** @brief Visual palette and geometry settings for @ref Lotte::Gui::ResourceBar. */
struct ResourceBarStyle {
	/** @brief Unfilled track colour. */
	glm::fvec4 trackColour { 0.10f, 0.11f, 0.14f, 0.90f };
	/** @brief Primary fill colour (top colour when gradient is enabled). */
	glm::fvec4 fillColour { 0.78f, 0.18f, 0.18f, 1.0f };
	/** @brief Optional bottom fill colour for vertical gradient fills. */
	std::optional<glm::fvec4> fillBottomColour;
	/** @brief Trailing drain colour shown when value drops (damage lag). */
	glm::fvec4 damageTrailColour { 0.96f, 0.76f, 0.28f, 0.90f };
	/** @brief Trailing catch-up colour shown when value rises (heal preview). */
	glm::fvec4 healTrailColour { 0.42f, 0.92f, 0.56f, 0.85f };
	/** @brief Outer border colour. */
	glm::fvec4 borderColour { 0.52f, 0.50f, 0.45f, 1.0f };
	/** @brief Segment notch divider colour. */
	glm::fvec4 notchColour { 0.05f, 0.05f, 0.07f, 0.85f };
	/** @brief Overlay label/value text colour. */
	glm::fvec4 textColour { 0.98f, 0.96f, 0.92f, 1.0f };
	/** @brief Border thickness in pixels. */
	float borderWidth = 1.5f;
	/** @brief Corner radius for rectangular/angled shapes. */
	float cornerRadius = 3.0f;
	/** @brief Horizontal shear angle in radians for @ref ResourceBarShape::Angled. */
	float skewRadians = -0.25f;
	/** @brief Number of segmented notches (`0` disables notches). */
	std::uint32_t segments = 0;
	/** @brief Divider notch thickness in pixels. */
	float notchWidth = 1.5f;
	/** @brief Start angle for @ref ResourceBarShape::RadialArc (`-pi/2` = top). */
	float arcStartRadians = -1.5707963267948966f;
	/** @brief Full angular sweep for @ref ResourceBarShape::RadialArc. */
	float arcSweepRadians = 6.283185307179586f;
	/** @brief Inner radius ratio `[0, 0.95]` relative to outer radius for `RadialArc`. */
	float arcInnerRatio = 0.68f;
	/** @brief Draws overlay text when a @ref TextPainter is installed. */
	bool showOverlayText = false;
};

/** @brief Health/stamina/magicka/shield/force bar with trailing delta lag and multiple shapes. */
class MH_LOTTE_API ResourceBar : public Widget {
public:
	explicit ResourceBar(ResourceBarShape shape = ResourceBarShape::Horizontal);

	/// @name Range and value
	///@{
	void setRange(float minValue, float maxValue);
	float minimum() const noexcept { return min_; }
	float maximum() const noexcept { return max_; }
	/** @brief Updates the target value (clamped). Pass @p immediate = true to snap the trail. */
	void setValue(float newValue, bool immediate = false);
	float value() const noexcept { return value_; }
	float trailingValue() const noexcept { return trail_.trailing; }
	float fraction() const noexcept;
	float trailingFraction() const noexcept;
	void setTrailTiming(float holdSeconds, float drainRatePerSecond) noexcept;
	/** @brief Advances the trailing delta animation by @p deltaSeconds. */
	void advance(float deltaSeconds) { timedUpdate(deltaSeconds); }
	///@}

	/// @name Appearance
	///@{
	ResourceBarShape shape() const noexcept { return shape_; }
	void setShape(ResourceBarShape value) noexcept { shape_ = value; }
	const ResourceBarStyle& resourceBarStyle() const noexcept { return style_; }
	void setResourceBarStyle(const ResourceBarStyle& value) noexcept { style_ = value; }
	void setOverlayText(std::string text) { overlayText_ = std::move(text); }
	void setTextFormatter(std::function<std::string(float value, float max)> formatter);
	void setTextPainter(TextPainter painter) { textPainter_ = std::move(painter); }
	void setTheme(const Theme* theme) noexcept { themedTheme_ = theme; }
	///@}

	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::ProgressBar; }
	AccessibleInfo accessibleInfo() const override;

	bool selectable() const noexcept override { return false; }
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

protected:
	void timedUpdate(float deltaSeconds) override;

private:
	float normalize(float v) const noexcept;
	std::string resolvedText() const;

	ResourceBarShape shape_ = ResourceBarShape::Horizontal;
	float min_ = 0.0f;
	float max_ = 100.0f;
	float value_ = 100.0f;
	TrailingDeltaValue trail_;
	ResourceBarStyle style_;
	std::string overlayText_;
	std::function<std::string(float, float)> formatter_;
	TextPainter textPainter_;
	const Theme* themedTheme_ = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTERESOURCEBAR_HPP
