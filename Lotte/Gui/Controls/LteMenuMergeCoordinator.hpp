#ifndef LTEMENUMERGECOORDINATOR_HPP
#define LTEMENUMERGECOORDINATOR_HPP
/**
 * @file LteMenuMergeCoordinator.hpp
 * @brief The scene-owned policy that re-merges source menus into a base menu.
 *
 * `Menu::merge()` is the row operation; a coordinator answers the other half - which menu is the base,
 * which menus feed it, and when the result is rebuilt. It snapshots the base items first, so every
 * rebuild starts from the same base rather than stacking `Add` rows on top of the previous merge.
 *
 * The coordinator does **not** own the menus: a scene, a bar or a context-menu owner keeps them alive
 * for the coordinator's lifetime. That is deliberate, because a merge can share submenus and a
 * coordinator that deleted a source would delete rows a caller still draws.
 *
 * @section lte_mergecoord_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the row operation | `Menu::merge` / `MenuItem::mergeAction` | a second merge algorithm |
 * | the pristine base | `MenuItem` copies from `Menu::items()` | a serializer |
 * | source lifetime | `Menu*` handles owned by the caller | a menu registry with ownership |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Rebuilds a base menu from captured rows plus any number of source menus. */
class MH_LOTTE_API MenuMergeCoordinator
{
public:
	/** @brief Creates an unbound coordinator. */
	MenuMergeCoordinator() = default;

	/// @name Binding
	///@{
	/** @brief Binds @p base and captures its rows as the pristine state. */
	void setBase(Menu* base);
	/** @brief The base menu, or null. */
	Menu* base() const noexcept { return baseMenu; }
	/** @brief Recaptures the base rows after the caller changed them deliberately. */
	void captureBase();
	/** @brief Adds @p source if it is non-null, not the base and not already registered. */
	void addSource(const Menu* source);
	/** @brief Removes @p source. */
	void removeSource(const Menu* source);
	/** @brief Removes every source. */
	void clearSources() noexcept;
	/** @brief The source menus, in merge order. */
	const std::vector<const Menu*>& sources() const noexcept { return sourceMenus; }
	///@}

	/// @name Rebuild
	///@{
	/** @brief Restores the base rows and merges every source into them, in registration order. */
	void rebuild();
	///@}

private:
	/** @brief The menu being rebuilt, or null. */
	Menu* baseMenu = nullptr;
	/** @brief The rows captured from @ref baseMenu. */
	std::vector<MenuItem> baseItems;
	/** @brief Source menus, in merge order. */
	std::vector<const Menu*> sourceMenus;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEMENUMERGECOORDINATOR_HPP
