#ifndef LTETHEME_HPP
#define LTETHEME_HPP
/**
 * @file LteTheme.hpp
 * @brief Abstract theme contract for windows, panels, controls and text styling.
 *
 * There was no theme abstraction in `GuiTest-legacy2`; widgets talked to a texture
 * and a UV table directly. This header introduces the interface only. It exists so
 * concrete widgets can ask a theme for a skin and metrics without depending on a
 * particular atlas layout, and so future theme files can be swapped at runtime.
 *
 * The contract is intentionally descriptor-based:
 *
 * - `ThemeSkin` identifies a texture region, a tint and optional nine-slice
 *   margins. A window background, a window corner, a button face and a check mark
 *   are all just skins; the widget decides how to compose them.
 * - `ThemeSlice` plus `ThemeSkin::sourceSize` describe the source rectangle
 *   needed for nine-slice scaling, which is how fixed-size window corners survive
 *   a resized window.
 * - `ThemeMetrics` carries padding, spacing, minimum size, border width and
 *   corner radius. Layout algorithms and widgets can consume these without knowing
 *   whether the theme is bitmap-based, vector-based or procedural.
 * - `Theme::textStyle` gives the rich-text attributes a label/heading should use.
 *
 * No concrete theme is supplied yet. A missing skin is represented by
 * `std::nullopt`, which lets a widget fall back to its own default or to a
 * parent theme.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief A themeable GUI part. `Count` is not a valid part. */
enum class ThemeElement : std::uint8_t {
	WindowBackground,       /**< Client-area background of a window. */
	WindowBorder,           /**< Window frame / edge. */
	WindowCornerTopLeft,    /**< Top-left window corner ornament. */
	WindowCornerTopRight,   /**< Top-right window corner ornament. */
	WindowCornerBottomLeft, /**< Bottom-left window corner ornament. */
	WindowCornerBottomRight, /**< Bottom-right window corner ornament. */
	Panel,                  /**< Generic inset/raised panel. */
	Button,                 /**< Generic button fallback. */
	PushButton,             /**< Push button. */
	ToolButton,             /**< Toolbar button. */
	CheckBox,               /**< Check box glyph and frame. */
	TickBox,                /**< Tick box glyph and frame. */
	RadioButton,            /**< Radio-button glyph and frame. */
	TextBox,                /**< Editable text field frame. */
	SpinBox,                /**< Numeric spin box. */
	ComboBox,               /**< Drop-down combo box frame. */
	ComboBoxArrow,          /**< The drop-down triangle of a combo box. */
	SliderTrack,            /**< Slider groove (the gold-ring recipe). */
	SliderThumb,            /**< Slider handle. */
	SliderTrackPlain,       /**< The same groove without the gold ring. */
	SliderTrackWedge,       /**< Volume-fader slab: stone body with a low groove. */
	SliderFill,             /**< Filled portion of a slider, revealed from the minimum end. */
	SliderTrackVertical,    /**< Vertical slider groove (the gold-ring recipe). */
	SliderTrackVerticalPlain, /**< Vertical groove without the ring. */
	SliderDetentHorizontal, /**< Stone tooth for a horizontal slider. */
	SliderDetentVertical,   /**< Stone tooth for a vertical slider. */
	Dial,                   /**< Rotary dial. */
	DialTick,               /**< Tick sprite around a dial. */
	DialNeedle,             /**< Needle sprite of a dial. */
	ProgressTrack,          /**< Progress-bar groove. */
	ProgressFill,           /**< Progress-bar filled portion. */
	ScrollTrack,            /**< Scroll-bar groove. */
	ScrollThumb,            /**< Scroll-bar handle. */
	ScrollArea,             /**< Scroll-area viewport/background. */
	TabBar,                 /**< Tab strip. */
	TabPage,                /**< Tab page/container. */
	TabWidget,              /**< Full tab control (bar + pages). */
	TableView,              /**< Table body. */
	TableHeader,            /**< Table column header. */
	WindowTitleBar,         /**< Window title bar. */
	ToolTip,                /**< Tooltip background/frame. */
	MenuBar,                /**< The horizontal strip a menu bar is drawn as. */
	Menu,                   /**< A pop-up menu's body/frame. */
	MenuItem,               /**< One row of a menu (also a title on a menu bar). */
	Count                   /**< Number of elements; not a valid part. */
};

/** @brief Semantic text role a theme can style independently. */
enum class ThemeTextRole : std::uint8_t {
	Body,        /**< Normal paragraph text. */
	Label,       /**< Control label. */
	Heading,     /**< Section or window heading. */
	WindowTitle, /**< Window title bar text. */
	Placeholder, /**< Empty input-field hint. */
	ToolTip,     /**< Tooltip text. */
	Count        /**< Number of roles; not a valid role. */
};

/** @brief Semantic UI audio cue role a theme can map to a sound identifier. */
enum class ThemeSoundRole : std::uint8_t {
	Hover,       /**< Pointer entered an enabled control. */
	Click,       /**< Standard button or choice click. */
	Confirm,     /**< Dialog accept or list item activation. */
	Cancel,      /**< Dialog cancel / back action. */
	Toggle,      /**< Checkable button, checkbox or radio toggle. */
	SliderTick,  /**< Slider, dial or scrollbar value change. */
	TabSwitch,   /**< Tab selection changed. */
	WindowOpen,  /**< Window or modal opened. */
	WindowClose, /**< Window close requested. */
	Error,       /**< Validation error raised. */
	ItemPickup,  /**< Inventory/slot item picked up. */
	ItemDrop,    /**< Inventory/slot item dropped or equipped. */
	Count        /**< Number of sound roles; not a valid role. */
};

/**
 * @brief Nine-slice source margins, in source pixels.
 *
 * The margins name the fixed left/top/right/bottom bands of the source rectangle;
 * the middle band stretches. All-zero means "draw as a simple quad".
 */
struct ThemeSlice {
	/** @brief Fixed left band width. */
	float left = 0.0f;
	/** @brief Fixed top band height. */
	float top = 0.0f;
	/** @brief Fixed right band width. */
	float right = 0.0f;
	/** @brief Fixed bottom band height. */
	float bottom = 0.0f;
};

/** @brief Atlas-region mirror/tile transform resolved from a manifest part. */
struct ThemePartTransform {
	/** @brief Mirror the source horizontally. */
	bool flipHorizontal = false;
	/** @brief Mirror the source vertically. */
	bool flipVertical = false;
	/** @brief Tile the stretchable horizontal regions instead of stretching them. */
	bool tileHorizontal = false;
	/** @brief Tile the stretchable vertical regions instead of stretching them. */
	bool tileVertical = false;
	/** @brief Source stores left+middle only; right band mirrors left. */
	bool sliceMirrorHorizontal = false;
	/** @brief Source stores top+middle only; bottom band mirrors top. */
	bool sliceMirrorVertical = false;
};

/** @brief Composition role of one layer inside a multi-layer @ref Lotte::Gui::ThemeSkin. */
enum class ThemeSkinLayerKind : std::uint8_t {
	NineSlice,       /**< Nine-sliced textured frame or fill. */
	TiledFill,       /**< Repeating tiled texture fill at native source size. */
	CornerOrnaments, /**< Single corner sprite stamped/mirrored at all four corners. */
	TintFill         /**< Solid coloured overlay (e.g. additive sheen or hover glow). */
};

/** @brief One ordered draw layer inside a composable @ref Lotte::Gui::ThemeSkin. */
struct ThemeSkinLayer {
	/** @brief How this layer draws its geometry. */
	ThemeSkinLayerKind kind = ThemeSkinLayerKind::NineSlice;
	/** @brief Blend mode applied while rendering this layer. */
	GuiBlendMode blendMode = GuiBlendMode::Alpha;
	/** @brief Texture and sampler for textured layer kinds. */
	GuiTextureBinding binding {};
	/** @brief Top-left and bottom-right UV of the source region. */
	glm::fvec2 uv[2] = { glm::fvec2(0.0f), glm::fvec2(1.0f) };
	/** @brief Tint or solid fill colour multiplied into the draw tint. */
	glm::fvec4 tint = glm::fvec4(1.0f);
	/** @brief Nine-slice source margins for @ref ThemeSkinLayerKind::NineSlice. */
	ThemeSlice slice {};
	/** @brief Full source-region size in pixels. */
	glm::fvec2 sourceSize = glm::fvec2(0.0f);
	/** @brief Destination inset `(left, top, right, bottom)` in pixels; negative expands outward. */
	glm::fvec4 inset = glm::fvec4(0.0f);
	/** @brief Optional ornament pixel size for @ref ThemeSkinLayerKind::CornerOrnaments. */
	glm::fvec2 ornamentSize = glm::fvec2(0.0f);
	/** @brief Mirror the sampled source horizontally. */
	bool flipHorizontal = false;
	/** @brief Mirror the sampled source vertically. */
	bool flipVertical = false;
	/** @brief Repeat edges/middle along X instead of stretching them. */
	bool tileHorizontal = false;
	/** @brief Repeat edges/middle along Y instead of stretching them. */
	bool tileVertical = false;
	/** @brief Source is horizontally compact: right band mirrors left. */
	bool sliceMirrorHorizontal = false;
	/** @brief Source is vertically compact: bottom band mirrors top. */
	bool sliceMirrorVertical = false;
};

/** @brief One texture region a widget can draw, optionally nine-sliced. */
struct ThemeSkin {
	/** @brief Blend mode applied while drawing the base skin quad(s). */
	GuiBlendMode blendMode = GuiBlendMode::Alpha;
	/** @brief Optional ordered layers composed on top of (or instead of) the base skin. */
	std::vector<ThemeSkinLayer> layers;
	/** @brief Texture and sampler containing the region. */
	GuiTextureBinding binding {};
	/** @brief Top-left and bottom-right UV of the source region. */
	glm::fvec2 uv[2] = { glm::fvec2(0.0f), glm::fvec2(1.0f) };
	/** @brief Tint multiplied into the sampled texels. */
	glm::fvec4 tint = glm::fvec4(1.0f);
	/** @brief Nine-slice source margins; all-zero means a plain quad. */
	ThemeSlice slice {};
	/** @brief Full source-region size in pixels; zero disables nine-slice math. */
	glm::fvec2 sourceSize = glm::fvec2(0.0f);
	/** @brief Mirror the sampled source horizontally. */
	bool flipHorizontal = false;
	/** @brief Mirror the sampled source vertically. */
	bool flipVertical = false;
	/** @brief Repeat edges/middle along X instead of stretching them. */
	bool tileHorizontal = false;
	/** @brief Repeat edges/middle along Y instead of stretching them. */
	bool tileVertical = false;
	/** @brief Source is horizontally compact: right band mirrors left. */
	bool sliceMirrorHorizontal = false;
	/** @brief Source is vertically compact: bottom band mirrors top. */
	bool sliceMirrorVertical = false;

	/**
	 * @brief The four border widths this skin occupies at a destination size, in pixels.
	 * @param destination Size the skin is drawn at; used only to clamp the bands.
	 * @return `(left, top, right, bottom)`; all zero when the skin has no nine-slice geometry.
	 *
	 * The bands are the *authored* slice, in pixels: a nine-slice draws its corners 1:1, which is
	 * the whole reason it exists. Stretching the bands with the destination - the behaviour a single
	 * stretched quad implies - would turn a 10-pixel rim into a quarter of a tall list. Clamping
	 * only matters for a destination smaller than the two bands together.
	 */
	[[nodiscard]] glm::fvec4 borderWidths(const glm::fvec2& destination) const noexcept
	{
		if (sourceSize.x <= 0.0f || sourceSize.y <= 0.0f) {
			return glm::fvec4(0.0f);
		}
		const glm::fvec4 bands(slice.left, slice.top, slice.right, slice.bottom);
		return glm::fvec4(glm::min(bands.x, destination.x), glm::min(bands.y, destination.y),
						  glm::min(bands.z, destination.x), glm::min(bands.w, destination.y));
	}

	/**
	 * @brief The area a widget may put content in when it is drawn as this skin.
	 * @param topLeft Destination top-left corner in pixels.
	 * @param bottomRight Destination bottom-right corner in pixels.
	 * @param innerTopLeft Receives the content area's top-left corner.
	 * @param innerBottomRight Receives the content area's bottom-right corner.
	 */
	void contentRect(const glm::fvec2& topLeft, const glm::fvec2& bottomRight,
					 glm::fvec2& innerTopLeft, glm::fvec2& innerBottomRight) const noexcept
	{
		const glm::fvec2 minimum = glm::min(topLeft, bottomRight);
		const glm::fvec2 maximum = glm::max(topLeft, bottomRight);
		const glm::fvec2 extent = maximum - minimum;
		glm::fvec4 border = borderWidths(extent);
		// The same guarantee `clampedBorders()` gives the draw path: bands never exceed the axis
		// they share, so a content rectangle cannot start past its own far edge.
		const float horizontal = border.x + border.z;
		if (horizontal > extent.x && horizontal > 0.0f) {
			const float shrink = extent.x / horizontal;
			border.x *= shrink;
			border.z *= shrink;
		}
		const float vertical = border.y + border.w;
		if (vertical > extent.y && vertical > 0.0f) {
			const float shrink = extent.y / vertical;
			border.y *= shrink;
			border.w *= shrink;
		}
		innerTopLeft = minimum + glm::fvec2(border.x, border.y);
		innerBottomRight = glm::max(maximum - glm::fvec2(border.z, border.w), innerTopLeft);
	}
};

/** @brief Layout and decoration hints associated with a theme element. */
struct ThemeMetrics {
	/** @brief Inner padding around content, in pixels. */
	glm::fvec2 padding = glm::fvec2(0.0f);
	/** @brief Gap between sibling elements, in pixels. */
	glm::fvec2 spacing = glm::fvec2(0.0f);
	/** @brief Minimum element size, in pixels. */
	glm::fvec2 minimumSize = glm::fvec2(0.0f);
	/** @brief Border/stroke width, in pixels. */
	float borderWidth = 0.0f;
	/** @brief Corner radius for procedural drawing, in pixels. */
	float cornerRadius = 0.0f;
};

/**
 * @brief Interface a concrete GUI theme implements.
 *
 * Implementations are expected to be immutable after construction: widgets may
 * query a theme every frame and may cache the returned descriptors. State is passed
 * as the widget's @ref WidgetState bitmask, so a theme can either ignore it or
 * distinguish hovered, pressed and disabled combinations.
 */
class Theme {
public:
	/** @brief Releases the theme through the interface. */
	virtual ~Theme() = default;

	/** @brief Stable display/debug name of the theme. */
	virtual std::string_view name() const = 0;

	/**
	 * @brief Returns the skin for one element/state combination.
	 * @param element Part to draw.
	 * @param state Widget-state bitmask; see @ref WidgetState.
	 * @return Skin, or `std::nullopt` when this theme has no opinion.
	 */
	virtual std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const = 0;

	/**
	 * @brief Returns the skin for an element with an optional style-class variant.
	 * @param element Part to draw.
	 * @param styleClass Optional variant name (e.g. `"primary"`, `"holo"`).
	 * @param state Widget-state bitmask.
	 */
	virtual std::optional<ThemeSkin> skin(ThemeElement element, std::string_view styleClass,
										  WidgetState state) const
	{
		(void)styleClass;
		return skin(element, state);
	}

	/**
	 * @brief Returns the text styling for one semantic role/state combination.
	 * @param role Text role.
	 * @param state Widget-state bitmask.
	 */
	virtual Text::TextAttributes textStyle(ThemeTextRole role, WidgetState state) const = 0;

	/**
	 * @brief Returns the caption styling an element declares, if it declares one.
	 * @param element Element whose text styling is requested.
	 * @param state Widget-state bitmask.
	 * @return Attributes to draw a caption with, or `std::nullopt` when the theme has
	 *         no opinion about this element's text.
	 *
	 * The default answers `std::nullopt`, which keeps every theme that only knows
	 * semantic roles valid; a theme file that styles `button.text` overrides it. A
	 * widget that draws its own caption asks this first and falls back to
	 * @ref textStyle() with @ref ThemeTextRole::Label.
	 */
	virtual std::optional<Text::TextAttributes> elementTextStyle(ThemeElement element,
																WidgetState state) const
	{
		(void)element;
		(void)state;
		return std::nullopt;
	}

	/**
	 * @brief Returns element caption styling with an optional style-class variant.
	 */
	virtual std::optional<Text::TextAttributes> elementTextStyle(ThemeElement element,
																std::string_view styleClass,
																WidgetState state) const
	{
		(void)styleClass;
		return elementTextStyle(element, state);
	}

	/**
	 * @brief Returns spacing/size hints for one element.
	 * @param element Part whose metrics are requested.
	 */
	virtual ThemeMetrics metrics(ThemeElement element) const = 0;

	/**
	 * @brief Returns spacing/size hints with an optional style-class variant.
	 */
	virtual ThemeMetrics metrics(ThemeElement element, std::string_view styleClass) const
	{
		(void)styleClass;
		return metrics(element);
	}

	/**
	 * @brief Returns the authored sound cue identifier for @p role, or empty when unset.
	 * @param role Semantic UI sound role.
	 */
	virtual std::string_view soundCue(ThemeSoundRole role) const
	{
		(void)role;
		return {};
	}
};

} // namespace Gui
} // namespace Lotte

#endif // LTETHEME_HPP

