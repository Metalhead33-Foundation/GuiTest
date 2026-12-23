#include <Lotte/Gui/Core/LteLayoutTransaction.hpp>
#include <Lotte/Gui/Core/LteLayoutPass.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <algorithm>
#include <vector>

namespace Lotte {
namespace Gui {

namespace {

/// @brief One root with a live transaction and its nesting depth.
struct Entry {
	/** @brief Transaction root the depth belongs to. */
	const Renderable* root = nullptr;
	/** @brief Number of live transactions on @ref root. */
	int depth = 0;
};

/// @brief The live transactions; single-threaded like the widget tree they guard.
std::vector<Entry>& registry()
{
	static std::vector<Entry> entries;
	return entries;
}

/// @brief Finds the entry for @p root, or null.
Entry* findEntry(const Renderable* root) noexcept
{
	for (Entry& entry : registry()) {
		if (entry.root == root) {
			return &entry;
		}
	}
	return nullptr;
}

/// @brief Visits every `Widget` in a subtree, root first.
template <typename Visit>
void forEachWidget(Renderable& node, Visit&& visit)
{
	if (auto* widget = dynamic_cast<Widget*>(&node)) {
		visit(*widget);
	}
	node.iterateOverChildren(
		[&visit](Renderable& child) { forEachWidget(child, visit); });
}

} // namespace

LayoutTransaction::LayoutTransaction(Renderable& root) : root_(&root)
{
	Entry* entry = findEntry(root_);
	if (entry != nullptr) {
		++entry->depth;
		return;
	}
	registry().push_back(Entry { root_, 1 });
	forEachWidget(*root_, [](Widget& widget) { widget.suspendLayout(); });
}

LayoutTransaction::~LayoutTransaction()
{
	if (root_ == nullptr) {
		return;
	}
	Entry* entry = findEntry(root_);
	if (entry == nullptr) {
		return;
	}
	--entry->depth;
	if (entry->depth > 0) {
		return;
	}
	const Renderable* finished = root_;
	registry().erase(std::remove_if(registry().begin(), registry().end(),
						 [finished](const Entry& candidate) { return candidate.root == finished; }),
		registry().end());
	// Resume with `layoutNow = false`: the single pass below lays out the whole tree once, instead
	// of every widget laying out on its own resume and the pass then doing it again.
	forEachWidget(*root_, [](Widget& widget) { widget.resumeLayout(false); });
	layoutTree(*root_);
}

bool LayoutTransaction::suspended(const Renderable* root) noexcept
{
	for (const Renderable* node = root; node != nullptr;) {
		if (findEntry(node) != nullptr) {
			return true;
		}
		// Containers record ownership on `Widget::parent()`; the render tree also tracks a
		// `Renderable::parentNode()`. Walking both covers a panel's child and a root's child alike.
		const Renderable* next = nullptr;
		if (const auto* widget = dynamic_cast<const Widget*>(node)) {
			next = widget->parent();
		}
		if (next == nullptr) {
			next = node->parentNode();
		}
		node = next;
	}
	return false;
}

int LayoutTransaction::depth(const Renderable* root) noexcept
{
	const Entry* entry = findEntry(root);
	return entry != nullptr ? entry->depth : 0;
}

} // namespace Gui
} // namespace Lotte
