#ifndef LTEHUDLAYOUT_HPP
#define LTEHUDLAYOUT_HPP
/**
 * @file LteHudLayout.hpp
 * @brief Full-viewport edge anchoring and overscan safe-area layout for live HUD elements.
 *
 * Fixed-composition menus author against a centered virtual canvas (`GuiViewport::toPixels()`).
 * Live HUD elements — compasses, health bars, minimaps, action bars, and full-width chrome such
 * as a `MenuBar` — instead anchor to the real viewport edges inside an optional overscan safe
 * zone. This header keeps both models orthogonal so one live scene can combine them cleanly.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <glm/glm.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief Anchor position or stretch mode relative to a viewport (or safe-area) rectangle. */
enum class ViewportAnchor : std::uint8_t {
	TopLeft,      /**< Pinned to the top-left corner. */
	TopCenter,    /**< Centered horizontally along the top edge. */
	TopRight,     /**< Pinned to the top-right corner. */
	CenterLeft,   /**< Centered vertically along the left edge. */
	Center,       /**< Centered on both axes. */
	CenterRight,  /**< Centered vertically along the right edge. */
	BottomLeft,   /**< Pinned to the bottom-left corner. */
	BottomCenter, /**< Centered horizontally along the bottom edge. */
	BottomRight,  /**< Pinned to the bottom-right corner. */
	TopStretch,   /**< Stretches across the full width at the top edge with fixed height. */
	BottomStretch,/**< Stretches across the full width at the bottom edge with fixed height. */
	LeftStretch,  /**< Stretches across the full height at the left edge with fixed width. */
	RightStretch, /**< Stretches across the full height at the right edge with fixed width. */
	Fill          /**< Fills the entire target rectangle minus margins. */
};

/** @brief Overscan or bezel safe-area insets applied before resolving HUD anchors. */
struct MH_LOTTE_API SafeAreaInsets {
	/** @brief Left inset (fraction of width when @ref normalized is true, else pixels). */
	float left = 0.0f;
	/** @brief Top inset (fraction of height when @ref normalized is true, else pixels). */
	float top = 0.0f;
	/** @brief Right inset (fraction of width when @ref normalized is true, else pixels). */
	float right = 0.0f;
	/** @brief Bottom inset (fraction of height when @ref normalized is true, else pixels). */
	float bottom = 0.0f;
	/** @brief True when insets are normalized fractions in `[0, 0.45]`; false for pixels. */
	bool normalized = true;

	/** @brief Builds symmetric normalized insets (e.g. `0.05f` for a 5% TV overscan zone). */
	static constexpr SafeAreaInsets uniformFraction(float fraction) noexcept
	{
		return SafeAreaInsets{ fraction, fraction, fraction, fraction, true };
	}

	/** @brief Builds symmetric pixel insets. */
	static constexpr SafeAreaInsets uniformPixels(float pixels) noexcept
	{
		return SafeAreaInsets{ pixels, pixels, pixels, pixels, false };
	}

	/**
	 * @brief Insets @p viewport by this safe area, guaranteeing non-negative width and height.
	 * @param viewport Outer viewport rectangle in pixels.
	 * @return Inner safe-area rectangle in pixels.
	 */
	[[nodiscard]] Gfx::PixelRect apply(const Gfx::PixelRect& viewport) const noexcept;
};

/** @brief Declarative placement of a single HUD element relative to the viewport edges. */
struct HudPlacement {
	/** @brief Anchor corner, edge center, or stretch rule. */
	ViewportAnchor anchor = ViewportAnchor::TopLeft;
	/** @brief Element size; ignored on axes stretched by @ref anchor. */
	glm::fvec2 size = glm::fvec2(0.0f);
	/**
	 * @brief Inward offset for point anchors (and perpendicular shift for edge-stretch anchors).
	 *
	 * Positive `x` shifts right from left/center anchors and inward left from right anchors;
	 * positive `y` shifts down from top/center anchors and inward up from bottom anchors.
	 */
	glm::fvec2 offset = glm::fvec2(0.0f);
	/** @brief Stretch margins `(left, top, right, bottom)` applied on stretched axes and `Fill`. */
	glm::fvec4 margins = glm::fvec4(0.0f);
	/** @brief Multiplies @ref size, @ref offset, and @ref margins by the viewport UI scale. */
	bool scaleWithViewport = true;
	/** @brief When true, anchors inside @ref Lotte::Gui::SafeAreaInsets; false uses full bounds. */
	bool respectSafeArea = true;
};

/**
 * @brief Resolves a @ref Lotte::Gui::HudPlacement into a pixel rectangle.
 * @param viewportBounds Outer viewport bounds in pixels.
 * @param uiScale Scale multiplier applied when @ref HudPlacement::scaleWithViewport is true.
 * @param placement Anchor, size, offset, margins, and flags.
 * @param safeArea Optional overscan safe-area insets.
 * @return Resolved rectangle in top-left pixel coordinates with non-negative size.
 */
MH_LOTTE_API Gfx::PixelRect resolveHudRect(const Gfx::PixelRect& viewportBounds,
					   float uiScale,
					   const HudPlacement& placement,
					   const SafeAreaInsets& safeArea = {}) noexcept;

/**
 * @brief Convenience overload resolving a @ref Lotte::Gui::HudPlacement against a @ref Lotte::Gui::GuiViewport.
 * @param viewport Active viewport providing framebuffer resolution and UI scale.
 * @param placement Anchor, size, offset, margins, and flags.
 * @param safeArea Optional overscan safe-area insets.
 * @return Resolved rectangle in top-left pixel coordinates with non-negative size.
 */
MH_LOTTE_API Gfx::PixelRect resolveHudRect(const GuiViewport& viewport,
					   const HudPlacement& placement,
					   const SafeAreaInsets& safeArea = {}) noexcept;

} // namespace Gui
} // namespace Lotte

#endif // LTEHUDLAYOUT_HPP
