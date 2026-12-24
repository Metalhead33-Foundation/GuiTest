#ifndef LTEGUIATLASPART_HPP
#define LTEGUIATLASPART_HPP
/**
 * @file LteGuiAtlasParts.hpp
 * @brief The enum-keyed vocabulary of a generated GUI atlas.
 *
 * Split out of `LteGuiAtlas.hpp` so the theme schema can name a part without pulling
 * in the SDF/material/canvas stack the builder needs. A part is an enum, and this
 * header is the one place that maps it to a stable name - which is what lets a theme
 * file say `"part": "button_hover"` while the C++ side never juggles a string map.
 */
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Lotte {
namespace Procedural {

/** @brief One addressable rectangle of a generated atlas. */
enum class GuiAtlasPart : std::uint8_t {
	Panel,            /**< Generic stone panel face. */
	ButtonIdle,       /**< Button in its normal state. */
	ButtonHover,      /**< Button under the pointer. */
	ButtonPressed,    /**< Button held down. */
	ButtonDisabled,   /**< Button with the `Enabled` bit clear. */
	Slot,             /**< Sunken inventory slot. */
	TitlePlate,       /**< Stepped title bar with a recessed caption field. */
	CheckboxEmpty,    /**< Unchecked box. */
	CheckboxChecked,  /**< Checked box with a gold tick and glow. */
	SliderTrack,      /**< Horizontal slider groove, the gold-ring recipe. */
	SliderThumb,      /**< Gem thumb for the slider. */
	SliderTrackPlain, /**< The same groove without the gold ring. */
	SliderWedgeTrack, /**< Volume-fader slab with a low recessed groove. */
	SliderWedgeFill,  /**< Gold wedge, revealed from the left as a level rises. */
	Parchment,        /**< Torn parchment sheet. */
	Bar,              /**< Inset text/log bar. */
	RadioEmpty,       /**< Unselected radio glyph. */
	RadioChecked,     /**< Selected radio glyph with a lit gem core. */
	ArrowUp,          /**< Scroll/spin button pointing up. */
	ArrowDown,        /**< Scroll/spin button pointing down. */
	TriDown,          /**< Dropdown triangle of a combo box, pointing down. */
	TriUp,            /**< Dropdown triangle of a combo box, pointing up. */
	ScrollTrack,      /**< Vertical scroll-bar groove. */
	ScrollThumb,      /**< Vertical scroll-bar handle. */
	TabActive,        /**< Selected tab face. */
	TabInactive,      /**< Unselected tab face. */
	FrameText,        /**< Wide frame with a recessed field (portrait, text area). */
	SlotGroup,        /**< Panel with a nameplate and a grid of wells. */
	BorderStrip,      /**< Nine-sliceable window edge. */
	GemTile,          /**< Decorated icon tile with a gem. */
	SliderTrackVertical, /**< Vertical slider groove, the gold-ring recipe. */
	SliderTrackVerticalPlain, /**< The same vertical groove without the gold ring. */
	SliderDetentHorizontal, /**< Stone tooth for a horizontal slider. */
	SliderDetentVertical, /**< Stone tooth for a vertical slider. */
	DialFace,         /**< Stone rotary face, embossed and shadowed. */
	DialTick,         /**< Stone/gold tick sprite for a dial. */
	DialNeedle,       /**< Tapered gold needle sprite for a dial. */
	WindowCorner,     /**< Window-corner ornament, exported for the corner ThemeElements. */
	Count             /**< Number of parts; not a valid part. */
};

/** @brief Number of @ref GuiAtlasPart values that name a rectangle. */
inline constexpr std::size_t GuiAtlasPartCount = static_cast<std::size_t>(GuiAtlasPart::Count);

/**
 * @brief Stable file/JSON name of a part.
 * @param part Part to name.
 * @return A lower-case identifier (`"button_idle"`, ...); never null.
 */
MH_LOTTE_API const char* guiAtlasPartName(GuiAtlasPart part) noexcept;

/**
 * @brief Resolves a part from its stable name.
 * @param name Identifier as returned by @ref guiAtlasPartName.
 * @param part Receives the part on success; untouched otherwise.
 * @return True when @p name named a part.
 */
MH_LOTTE_API bool parseGuiAtlasPart(std::string_view name, GuiAtlasPart& part) noexcept;

/**
 * @brief Nine-slice source margins of one atlas part, in pixels.
 *
 * Manifest metadata for tooling and hand-authored sheets; a theme skin's own
 * `ThemeSkinDefinition::slice` remains the authoritative per-element override.
 */
struct GuiAtlasSlice {
	/** @brief Fixed left band width. */
	std::uint32_t left = 0;
	/** @brief Fixed top band height. */
	std::uint32_t top = 0;
	/** @brief Fixed right band width. */
	std::uint32_t right = 0;
	/** @brief Fixed bottom band height. */
	std::uint32_t bottom = 0;

	/** @brief True when all four bands are zero (plain quad). */
	bool isEmpty() const noexcept { return left == 0 && top == 0 && right == 0 && bottom == 0; }

	/**
	 * @brief Checks that the bands fit a rectangle without inverting its middle.
	 * @param width Source rectangle width in pixels.
	 * @param height Source rectangle height in pixels.
	 */
	[[nodiscard]] bool fits(std::uint32_t width, std::uint32_t height) const noexcept
	{
		return left <= width && right <= width && static_cast<std::uint64_t>(left) + right <= width
			&& top <= height && bottom <= height
			&& static_cast<std::uint64_t>(top) + bottom <= height;
	}
};

/** @brief Where one part landed in the atlas, in pixels. */
struct GuiAtlasRect {
	/** @brief Which part this rectangle holds. */
	GuiAtlasPart part = GuiAtlasPart::Panel;
	/** @brief Left edge in the atlas. */
	std::uint32_t x = 0;
	/** @brief Top edge in the atlas. */
	std::uint32_t y = 0;
	/** @brief Width including the transparent margin. */
	std::uint32_t width = 0;
	/** @brief Height including the transparent margin. */
	std::uint32_t height = 0;
	/** @brief Manifest nine-slice hint; zero means a plain quad. */
	GuiAtlasSlice slice;
	/** @brief True when this part exists only as an unused/exportable asset. */
	bool exportOnly = false;
	/** @brief Mirror the source horizontally when sampling this entry. */
	bool flipHorizontal = false;
	/** @brief Mirror the source vertically when sampling this entry. */
	bool flipVertical = false;
	/** @brief Repeat the non-corner horizontal slices instead of stretching. */
	bool tileHorizontal = false;
	/** @brief Repeat the non-corner vertical slices instead of stretching. */
	bool tileVertical = false;
	/** @brief Source stores only left band + middle; right band mirrors the left. */
	bool sliceMirrorHorizontal = false;
	/** @brief Source stores only top band + middle; bottom band mirrors the top. */
	bool sliceMirrorVertical = false;
	/** @brief True when the rectangle covers at least one pixel. */
	bool isValid() const noexcept { return width > 0 && height > 0; }
};

} // namespace Procedural
} // namespace Lotte

#endif // LTEGUIATLASPART_HPP