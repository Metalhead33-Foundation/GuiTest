#include "Lotte/Gui/Controls/LteMenuCommandRouter.hpp"
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

void MenuCommandRouter::bind(std::string command, Handler handler)
{
	if (command.empty() || !handler) {
		return;
	}
	handlers[std::move(command)] = std::move(handler);
}

bool MenuCommandRouter::unbind(const std::string& command)
{
	return handlers.erase(command) > 0;
}

void MenuCommandRouter::clearBindings()
{
	handlers.clear();
}

bool MenuCommandRouter::isBound(const std::string& command) const
{
	return handlers.find(command) != handlers.end();
}

void MenuCommandRouter::attach(Menu& menu)
{
	const auto existing = std::find_if(attachments.begin(), attachments.end(),
		[&menu](const Attachment& attachment) { return attachment.menu == &menu; });
	if (existing != attachments.end()) {
		return;
	}
	Attachment attachment;
	attachment.menu = &menu;
	attachment.connection = Elv::Util::ScopedConnection<Menu*, int>(
		menu.triggered.connect([this](Menu* source, int index) {
			if (source != nullptr) {
				dispatch(*source, index);
			}
		}));
	attachments.push_back(std::move(attachment));
}

void MenuCommandRouter::detach(const Menu& menu)
{
	attachments.erase(std::remove_if(attachments.begin(), attachments.end(),
		[&menu](const Attachment& attachment) { return attachment.menu == &menu; }),
		attachments.end());
}

void MenuCommandRouter::detachAll()
{
	attachments.clear();
}

bool MenuCommandRouter::dispatch(Menu& menu, int index) const
{
	const MenuItem* item = menu.item(index);
	if (item == nullptr || item->command.empty()) {
		return false;
	}
	const auto handler = handlers.find(item->command);
	if (handler == handlers.end()) {
		return false;
	}
	handler->second(menu, index);
	return true;
}

} // namespace Gui
} // namespace Lotte
