#ifndef LTEMESSAGEFILTER_HPP
#define LTEMESSAGEFILTER_HPP
/**
 * @file LteMessageFilter.hpp
 * @brief Pre-dispatch message filters: a host hook that sees input before the form does.
 *
 * A shortcut manager, a tab-key override, a debug overlay that swallows clicks: they all need the
 * same thing - one look at an input message before it is routed, and the right to consume it. A
 * message filter is that callback. `MessageFilterChain` keeps them in registration order, runs
 * each until one answers true (the message is consumed and never reaches the form), and hands
 * back an id so a filter can be removed when its owner goes away.
 *
 * The message itself is a neutral `HostMessage`: an event kind plus the payload a host reads
 * off its window (the keyboard event, UTF-8 text and pre-edit cursor, pointer position and
 * button, wheel notches, drag effect masks). It is a value, so a filter may keep a copy; the text
 * is owned. The chain is meant for the UI thread, like every other part of the form host.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The kind of input a @ref HostMessage carries. */
enum class MessageKind : std::uint8_t {
	Key,           /**< A key press or release. */
	Text,          /**< Committed UTF-8 text. */
	TextEditing,   /**< An IME pre-edit update. */
	PointerMove,   /**< Pointer motion. */
	PointerButton, /**< A pointer button press or release. */
	Wheel,         /**< A wheel notch. */
	DragEnter,     /**< A drag entered the window. */
	DragOver,      /**< A drag moved. */
	DragLeave,     /**< A drag left. */
	Drop,          /**< A drag was dropped. */
	Close,         /**< The window asked to close. */
	Count          /**< Number of kinds; not a kind. */
};

/// @brief Stable name of a kind, or an empty string for an invalid value.
MH_LOTTE_API const char* messageKindName(MessageKind kind) noexcept;
/// @brief Parses a kind name; false and @ref MessageKind::Key when unknown.
MH_LOTTE_API bool parseMessageKind(std::string_view name, MessageKind& kind) noexcept;

/** @brief One input message as a value: the kind and the payload fields that kind uses. */
struct HostMessage {
	/** @brief What kind of message this is. */
	MessageKind kind = MessageKind::Key;
	/** @brief Key press/release, valid for @ref MessageKind::Key. */
	KeyEvent key;
	/** @brief UTF-8 text, valid for @ref MessageKind::Text and @ref MessageKind::TextEditing. */
	std::string text;
	/** @brief Pre-edit cursor in bytes for @ref MessageKind::TextEditing, or `-1`. */
	int cursor = -1;
	/** @brief Pointer position in client pixels, valid for the pointer and drag kinds. */
	glm::fvec2 position { 0.0f };
	/** @brief Button index for @ref MessageKind::PointerButton. */
	std::uint8_t button = 0;
	/** @brief Button state byte for @ref MessageKind::PointerButton. */
	std::uint8_t state = 0;
	/** @brief Click count for @ref MessageKind::PointerButton. */
	std::uint8_t clicks = 0;
	/** @brief Wheel notches for @ref MessageKind::Wheel. */
	float wheel = 0.0f;
	/** @brief Modifiers held for the pointer and wheel kinds. */
	KeyModifiers modifiers = 0;
	/** @brief Effects the drag source allows, for the drag kinds. */
	DropEffects dragAllowed = 0;
	/** @brief Effect the drag source proposes, for the drag kinds. */
	DropEffects dragProposed = 0;
};

/** @brief A filter callback: return true to consume the message and stop the chain. */
using MessageFilter = std::function<bool(const HostMessage&)>;
/** @brief Observer called after filtering with the final consumed verdict. */
using MessageHook = std::function<void(const HostMessage&, bool consumed)>;

/** @brief Ordered chain of @ref MessageFilter callbacks with id-based removal. */
class MH_LOTTE_API MessageFilterChain {
public:
	/**
	 * @brief Appends @p filter and returns its id.
	 * @return The id to pass to @ref remove, or `0` when @p filter is empty.
	 */
	std::size_t add(MessageFilter filter);
	/**
	 * @brief Removes the filter registered under @p id.
	 * @return True when a filter was removed.
	 */
	bool remove(std::size_t id);
	/** @brief Removes every filter. */
	void clear();
	/** @brief Number of installed filters. */
	std::size_t size() const noexcept { return entries.size(); }
	/**
	 * @brief Runs the filters in registration order.
	 * @return True when one of them consumed @p message.
	 *
	 * The chain is snapshotted first, so a filter that adds or removes another filter during the
	 * call cannot invalidate the iteration; the change takes effect on the next message.
	 */
	bool filter(const HostMessage& message) const;
	/**
	 * @brief Installs a global observer called for every message after filtering.
	 * @return Id for @ref removeGlobalHook, or `0` when @p hook is empty.
	 */
	std::size_t addGlobalHook(MessageHook hook);
	/** @brief Removes a hook; false when the id is unknown. */
	bool removeGlobalHook(std::size_t id);
	/** @brief Number of installed global hooks. */
	std::size_t globalHookCount() const noexcept { return hooks.size(); }

private:
	/** @brief One registered filter. */
	struct Entry {
		/** @brief Id returned by @ref add. */
		std::size_t id = 0;
		/** @brief The callback. */
		MessageFilter filter;
	};

	/** @brief One global hook entry. */
	struct HookEntry {
		std::size_t id = 0;
		MessageHook hook;
	};
	/** @brief Registered filters in order. */
	std::vector<Entry> entries;
	/** @brief Registered global hooks in order. */
	std::vector<HookEntry> hooks;
	/** @brief Next id to hand out; starts at 1 so 0 can mean "none". */
	std::size_t nextId = 1;
	/** @brief Next hook id. */
	std::size_t nextHookId = 1;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEMESSAGEFILTER_HPP
