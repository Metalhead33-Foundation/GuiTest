#include <Lotte/Gui/Core/LteMessageFilter.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref MessageKind enumerators.
constexpr const char* KindNames[] = {
	"key", "text", "text-editing", "pointer-move", "pointer-button", "wheel",
	"drag-enter", "drag-over", "drag-leave", "drop", "close"
};

} // namespace

const char* messageKindName(MessageKind kind) noexcept
{
	const auto index = static_cast<std::size_t>(kind);
	if (index >= static_cast<std::size_t>(MessageKind::Count)) {
		return "";
	}
	return KindNames[index];
}

bool parseMessageKind(std::string_view name, MessageKind& kind) noexcept
{
	for (std::size_t index = 0; index < static_cast<std::size_t>(MessageKind::Count); ++index) {
		if (name == KindNames[index]) {
			kind = static_cast<MessageKind>(index);
			return true;
		}
	}
	kind = MessageKind::Key;
	return false;
}

std::size_t MessageFilterChain::add(MessageFilter filter)
{
	if (!filter) {
		return 0;
	}
	const std::size_t id = nextId++;
	entries.push_back(Entry { id, std::move(filter) });
	return id;
}

bool MessageFilterChain::remove(std::size_t id)
{
	const auto found = std::find_if(entries.begin(), entries.end(),
		[id](const Entry& entry) { return entry.id == id; });
	if (found == entries.end()) {
		return false;
	}
	entries.erase(found);
	return true;
}

void MessageFilterChain::clear()
{
	entries.clear();
}

bool MessageFilterChain::filter(const HostMessage& message) const
{
	// A snapshot keeps the iteration valid when a filter registers or removes one while running;
	// the mutation lands for the next message rather than mid-chain.
	const std::vector<Entry> snapshot = entries;
	const std::vector<HookEntry> hookSnapshot = hooks;
	bool consumed = false;
	for (const Entry& entry : snapshot) {
		if (entry.filter && entry.filter(message)) {
			consumed = true;
			break;
		}
	}
	for (const HookEntry& entry : hookSnapshot) {
		if (entry.hook) {
			entry.hook(message, consumed);
		}
	}
	return consumed;
}

std::size_t MessageFilterChain::addGlobalHook(MessageHook hook)
{
	if (!hook) {
		return 0;
	}
	const std::size_t id = nextHookId++;
	hooks.push_back(HookEntry { id, std::move(hook) });
	return id;
}

bool MessageFilterChain::removeGlobalHook(std::size_t id)
{
	const auto found = std::find_if(hooks.begin(), hooks.end(),
		[id](const HookEntry& entry) { return entry.id == id; });
	if (found == hooks.end()) {
		return false;
	}
	hooks.erase(found);
	return true;
}

} // namespace Gui
} // namespace Lotte
