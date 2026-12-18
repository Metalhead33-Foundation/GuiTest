#include "Lotte/Gui/Core/LteLayoutPass.hpp"
#include <Lotte/Gui/Core/LteLayoutTransaction.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>

namespace Lotte {
namespace Gui {

void layoutTree(Renderable& root)
{
	// A live transaction owns the pass: nothing is asked to lay out until the outermost
	// transaction leaves, which then runs this function once (see LteLayoutTransaction.hpp).
	if (LayoutTransaction::suspended(&root)) {
		return;
	}
	if (auto* widget = dynamic_cast<Widget*>(&root)) {
		widget->layout();
	}
	root.iterateOverChildren([](Renderable& child) { layoutTree(child); });
}

} // namespace Gui
} // namespace Lotte
