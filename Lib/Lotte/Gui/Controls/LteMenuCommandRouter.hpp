#ifndef LTEMENUCOMMANDROUTER_HPP
#define LTEMENUCOMMANDROUTER_HPP
/**
 * @file LteMenuCommandRouter.hpp
 * @brief Maps a menu row's stable command string to an application handler.
 *
 * A menu reports `triggered(Menu*, index)`, which is an index into rows that a merge can move. The
 * command router is the stable indirection: the row carries `MenuItem::command`, the router binds
 * that string once, and every menu attached to it dispatches by name. Merged rows therefore keep
 * their command without the application knowing which menu or index they ended up in.
 *
 * The router does not own menus; it holds connections to their `triggered` signals and disconnects
 * them on destruction.
 *
 * @section lte_commandrouter_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the commit signal | `Menu::triggered` (`Elv::Util::Signal`) | a menu callback registry |
 * | stable identity | `MenuItem::command` | a parallel command id table |
 * | lifetime-safe subscriptions | `Elv::Util::ScopedConnection` | weak-pointer bookkeeping |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Dispatches menu rows by their `MenuItem::command` string. */
class MH_LOTTE_API MenuCommandRouter
{
public:
	/** @brief Handler invoked for a bound command. */
	using Handler = std::function<void(Menu&, int)>;

	/** @brief Binds @p command; an existing binding is replaced. */
	void bind(std::string command, Handler handler);
	/** @brief Removes @p command's binding; false when it was not bound. */
	bool unbind(const std::string& command);
	/** @brief Removes every binding. */
	void clearBindings();
	/** @brief True when @p command has a handler. */
	bool isBound(const std::string& command) const;

	/** @brief Subscribes to @p menu's `triggered` signal. */
	void attach(Menu& menu);
	/** @brief Disconnects a menu previously attached. */
	void detach(const Menu& menu);
	/** @brief Disconnects every attached menu. */
	void detachAll();

	/**
	 * @brief Dispatches one row's command.
	 * @return True when the row had a command and a handler ran.
	 */
	bool dispatch(Menu& menu, int index) const;

private:
	/** @brief Command handlers by string. */
	std::unordered_map<std::string, Handler> handlers;
	/** @brief Menus and their lifetime-safe connections. */
	struct Attachment {
		Menu* menu = nullptr;
		Elv::Util::ScopedConnection<Menu*, int> connection;
	};
	std::vector<Attachment> attachments;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEMENUCOMMANDROUTER_HPP
