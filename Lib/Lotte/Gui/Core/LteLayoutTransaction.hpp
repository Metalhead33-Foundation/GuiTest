#ifndef LTELAYOUTTRANSACTION_HPP
#define LTELAYOUTTRANSACTION_HPP
/**
 * @file LteLayoutTransaction.hpp
 * @brief A tree-scoped layout transaction: suspend once, resume once, lay out once.
 *
 * A form that is being built or resized changes many properties in a row, and each change is a
 * reason to lay out again. Recomputing after every one of them is work nobody reads the result of;
 * a transaction says "the tree is in flux" once and lets a single pass settle it at the end.
 *
 * @section lte_layout_transaction_mechanism How it suspends
 *
 * Two mechanisms already exist and this class composes them rather than inventing a third:
 *
 * - `Widget::suspendLayout()` / `Widget::resumeLayout(false)` - every widget in the subtree is
 *   suspended on entry and resumed on the outermost exit, so any `layout()` call that checks
 *   `layoutSuspended()` (the base class and every container here do) becomes a no-op;
 * - `layoutTree()` skips a root that has a live transaction - checked *before* any widget is asked,
 *   so an override that forgets the suspension check cannot sneak a pass in either.
 *
 * @section lte_layout_transaction_nesting Nesting
 *
 * Transactions nest on the same root: an inner transaction joins the outer one (no second suspend,
 * no resume) and only the destruction of the outermost one resumes the tree and runs
 * `layoutTree(root)` exactly once. A transaction on a root also covers `layoutTree()` calls made
 * for any descendant of that root, because the check walks the parent chain.
 *
 * @note Single-threaded, like the widget tree it belongs to. The transaction must end before the
 *       root it refers to is destroyed.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>

namespace Lotte {
namespace Gui {

/**
 * @brief RAII scope that suspends layout on a subtree and lays it out once on exit.
 */
class MH_LOTTE_API LayoutTransaction {
public:
	/**
	 * @brief Begins or joins a transaction on @p root.
	 * @param root Root of the subtree whose layout is suspended; must outlive this object.
	 */
	explicit LayoutTransaction(Renderable& root);
	/**
	 * @brief Ends this transaction; the outermost one resumes the tree and lays it out once.
	 */
	~LayoutTransaction();

	LayoutTransaction(const LayoutTransaction&) = delete;
	LayoutTransaction& operator=(const LayoutTransaction&) = delete;
	LayoutTransaction(LayoutTransaction&&) = delete;
	LayoutTransaction& operator=(LayoutTransaction&&) = delete;

	/**
	 * @brief Whether @p root, or any of its ancestors, has a live transaction.
	 * @param root Node to test; may be null.
	 * @return True while a `layoutTree()` pass over @p root must not run.
	 */
	static bool suspended(const Renderable* root) noexcept;

	/**
	 * @brief Nesting depth of the transactions started on exactly @p root.
	 * @param root Root that was passed to a constructor; may be null.
	 * @return `0` when no transaction is live on @p root.
	 */
	static int depth(const Renderable* root) noexcept;

private:
	/** @brief The root this transaction was opened on. */
	Renderable* root_ = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELAYOUTTRANSACTION_HPP
