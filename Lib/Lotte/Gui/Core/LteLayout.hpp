#ifndef LTELAYOUT_HPP
#define LTELAYOUT_HPP
/**
 * @file LteLayout.hpp
 * @brief The edge vocabulary shared by a widget and the containers that lay it out.
 *
 * `DockStyle` and `Anchor` used to live inside their container headers, which made them impossible
 * to name on a `Widget` without including the container that happened to own them first. They are
 * one small standalone header now: a widget carries the properties, and a `LayoutPanel` (or one of
 * the older single-purpose containers) reads them.
 */
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief The edge a child is docked to. */
enum class DockStyle : std::uint8_t {
	NoDock, /**< Absolute: the container does not position it. */
	Top,    /**< Full remaining width, from the top. */
	Bottom, /**< Full remaining width, from the bottom. */
	Left,   /**< Full remaining height, from the left. */
	Right,  /**< Full remaining height, from the right. */
	Fill    /**< Whatever is left after every edge child. */
};

/** @brief One edge a child may stay tied to. */
enum class Anchor : std::uint8_t {
	Left = 1u << 0,  /**< Preserve the left margin. */
	Top = 1u << 1,   /**< Preserve the top margin. */
	Right = 1u << 2, /**< Preserve the right margin. */
	Bottom = 1u << 3 /**< Preserve the bottom margin. */
};

/** @brief Bitmask of @ref Anchor values. */
using AnchorStyles = std::uint8_t;

/** @brief Combines two anchors into a mask. */
constexpr AnchorStyles operator|(Anchor left, Anchor right) noexcept
{
	return static_cast<AnchorStyles>(left) | static_cast<AnchorStyles>(right);
}

/** @brief Adds one anchor to a mask. */
constexpr AnchorStyles operator|(AnchorStyles left, Anchor right) noexcept
{
	return left | static_cast<AnchorStyles>(right);
}

/** @brief Tests one anchor bit. */
inline constexpr bool hasAnchor(AnchorStyles styles, Anchor anchor) noexcept
{
	return (styles & static_cast<AnchorStyles>(anchor)) != 0;
}

} // namespace Gui
} // namespace Lotte

#endif // LTELAYOUT_HPP
