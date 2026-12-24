#include "Lotte/Gui/Controls/LteMenuMergeCoordinator.hpp"
#include <algorithm>

namespace Lotte {
namespace Gui {

void MenuMergeCoordinator::setBase(Menu* base)
{
	baseMenu = base;
	baseItems.clear();
	if (baseMenu != nullptr) {
		baseItems = baseMenu->items();
	}
}

void MenuMergeCoordinator::captureBase()
{
	baseItems.clear();
	if (baseMenu != nullptr) {
		baseItems = baseMenu->items();
	}
}

void MenuMergeCoordinator::addSource(const Menu* source)
{
	if (source == nullptr || source == baseMenu) {
		return;
	}
	if (std::find(sourceMenus.begin(), sourceMenus.end(), source) != sourceMenus.end()) {
		return;
	}
	sourceMenus.push_back(source);
}

void MenuMergeCoordinator::removeSource(const Menu* source)
{
	sourceMenus.erase(std::remove(sourceMenus.begin(), sourceMenus.end(), source),
					  sourceMenus.end());
}

void MenuMergeCoordinator::clearSources() noexcept
{
	sourceMenus.clear();
}

void MenuMergeCoordinator::rebuild()
{
	if (baseMenu == nullptr) {
		return;
	}
	// Rebuilding from the captured rows, not from the current (already merged) ones, is the whole
	// point: an `Add` source must not grow the base again on every rebuild.
	baseMenu->setItems(baseItems);
	for (const Menu* source : sourceMenus) {
		if (source != nullptr && source != baseMenu) {
			baseMenu->merge(*source);
		}
	}
}

} // namespace Gui
} // namespace Lotte
