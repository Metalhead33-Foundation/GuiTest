#ifndef LTEGUIROOTNODE_HPP
#define LTEGUIROOTNODE_HPP
/**
 * @file LteGuiRootNode.hpp
 * @brief Owning root of a GUI render tree.
 *
 * Salvaged from `GUI/MhGuiRootNode.{hpp,cpp}` on the `GuiTest-legacy2` tree. The
 * legacy root owned a `std::unordered_set<shared_ptr<Renderable>>` but offered no
 * way to add, remove or inspect children, so it could never actually be used. This
 * version keeps shared ownership but makes the tree usable:
 *
 * - children are stored in a **vector**, in insertion order. The z-index sort is
 *   stable, so equal-z siblings still paint in the order they were added; the old
 *   `unordered_set` made that order implementation-defined. `bringToFront()` and
 *   friends reorder that vector, which is how an explicit z-order is expressed
 *   without rewriting a sibling's z-index.
 * - `addChild()` ignores null and duplicate pointers, sets the child's
 *   `parentNode()` and `removeChild()` accepts either a `shared_ptr` or a raw
 *   pointer and clears it again.
 * The root is a `Widget`: it has a rectangle (`setPosition()`), so the generic `Widget::layout()`
 * applies a root child's dock/anchor properties, and it takes part in `layoutTree()` like any other
 * container. It draws nothing and consumes no input; its `parent()` is null. `parentNode()` still
 * answers "the root" for a child that was added directly.
 *
 * `render()` is still a no-op: the root only establishes the tree. The caller creates the flat
 * `RenderList` with `updateRenderList()` and invokes `render()` on each entry. A future GUI loop can
 * wrap that in one call.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <cstddef>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Root widget of a GUI tree; owns its children through `shared_ptr`. */
class MH_LOTTE_API RootNode : public Widget {
public:
	/** @brief Shared ownership type used for children. */
	using ChildPtr = std::shared_ptr<Renderable>;

	/** @brief Creates an empty root at z-index zero. */
	RootNode();

	/**
	 * @brief Adds a child if it is non-null and not already present.
	 * @param child Child to add; ownership is shared with the caller.
	 */
	void addChild(ChildPtr child);
	/**
	 * @brief Removes a child by pointer identity.
	 * @param child Child to remove.
	 * @return True when a child was removed.
	 */
	bool removeChild(const Renderable* child);
	/**
	 * @brief Removes a child by pointer identity.
	 * @param child Child to remove.
	 * @return True when a child was removed.
	 */
	bool removeChild(const ChildPtr& child) { return removeChild(child.get()); }
	/** @brief Removes every child. */
	void clearChildren();

	/** @brief The index of @p child in paint order, or `-1`. */
	int indexOf(const Renderable* child) const;
	/** @brief Moves the child at @p from to @p to; both indices must be in range. */
	bool moveChild(int from, int to);
	/** @brief Moves @p child after every sibling (painted last among equal-z siblings). */
	bool bringToFront(const Renderable* child);
	/** @brief Moves @p child before every sibling (painted first among equal-z siblings). */
	bool sendToBack(const Renderable* child);
	/** @brief Moves @p child one step towards the front. */
	bool raiseChild(const Renderable* child);
	/** @brief Moves @p child one step towards the back. */
	bool lowerChild(const Renderable* child);

	/** @brief Children in insertion order. */
	const std::vector<ChildPtr>& children() const noexcept { return children_; }
	/** @brief Number of direct children. */
	std::size_t childCount() const noexcept { return children_.size(); }

	/// @name Renderable
	///@{
	/** @brief The root has no geometry of its own. */
	void render(GuiRenderer& renderer) override;
	/** @brief The root consumes no pointer input; the scene routes to its children. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief The root has no timed behaviour. */
	void timedUpdate(float deltaSeconds) override;
	/** @brief Invokes @p iterator for every direct child, in insertion order. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Invokes @p iterator for every direct child, in insertion order. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

private:
	/** @brief Owned direct children, in insertion order. */
	std::vector<ChildPtr> children_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEGUIROOTNODE_HPP
