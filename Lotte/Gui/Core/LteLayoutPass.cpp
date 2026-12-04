#include "Lotte/Gui/Core/LteLayoutPass.hpp"
#include <Lotte/Gui/Core/LteWidget.hpp>

namespace Lotte {
namespace Gui {

void layoutTree(Renderable& root)
{
	if (auto* widget = dynamic_cast<Widget*>(&root)) {
		widget->layout();
	}
	root.iterateOverChildren([](Renderable& child) { layoutTree(child); });
}

} // namespace Gui
} // namespace Lotte
