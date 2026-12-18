#ifndef LTEDATAOBJECT_HPP
#define LTEDATAOBJECT_HPP
/**
 * @file LteDataObject.hpp
 * @brief The clipboard and drag-and-drop data model: one payload in one or more formats.
 *
 * A clipboard transfer is not a string. Copying from a model may offer the same selection as plain
 * text, as MML rich text and as an image; pasting expects whichever of those the receiver can
 * read, in the receiver's own order of preference. `DataObject` is that negotiation as a value:
 *
 * - an ordered list of `(format, bytes)` entries, formats being MIME-style strings so a host can
 *   introduce its own without a new enum (the well-known ones live in `DataFormats`);
 * - `DataObject::bestFormat` turns "what I accept, best first" plus what the object offers into
 *   the one format to read - or `std::nullopt` when the two do not overlap;
 * - `Clipboard` is the host service pair (read an object, write an object) a widget calls
 *   instead of opening a platform clipboard, the same callback shape the text field has always
 *   used.
 *
 * The drag-and-drop effect vocabulary lives here too, because it is the other half of the same
 * negotiation: which of Copy, Move and Link the transfer may perform. `chooseDropEffect` is the
 * deterministic rule that picks one from what the source allows, what the target accepts and what
 * the user proposed; `DragDropManager` (`LteDragDrop.hpp`) drives a session with it.
 *
 * @section lte_data_object_binary Bytes are bytes
 *
 * Text entries are UTF-8 bytes; anything else (an encoded image, a file list, a serialized widget)
 * is a byte vector. The text helpers are convenience views over the same storage, so an object
 * never carries two representations of one format.
 */
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Well-known MIME-style format identifiers for a @ref Lotte::Gui::DataObject. */
namespace DataFormats {
/** @brief Plain UTF-8 text - what a text field copies and pastes. */
inline constexpr std::string_view Text = "text/plain;charset=utf-8";
/** @brief Rich text in the project's markup language. */
inline constexpr std::string_view Mml = "text/mml";
/** @brief An encoded PNG image. */
inline constexpr std::string_view ImagePng = "image/png";
/** @brief A newline-separated list of UTF-8 file paths. */
inline constexpr std::string_view FileList = "application/x-file-list";
} // namespace DataFormats

/** @brief One effect a drag-and-drop transfer can perform, as a bit. */
enum class DropEffect : std::uint8_t {
	None = 0,       /**< No effect; also the empty mask. */
	Copy = 1u << 0, /**< The data is copied to the target. */
	Move = 1u << 1, /**< The data is moved to the target. */
	Link = 1u << 2  /**< A link to the data is created. */
};

/** @brief Bitmask of @ref DropEffect values. */
using DropEffects = std::uint8_t;

/** @brief Combines two effects. */
inline constexpr DropEffects operator|(DropEffect left, DropEffect right) noexcept
{
	return static_cast<DropEffects>(static_cast<DropEffects>(left)
		| static_cast<DropEffects>(right));
}
/** @brief Combines a mask with an effect. */
inline constexpr DropEffects operator|(DropEffects left, DropEffect right) noexcept
{
	return static_cast<DropEffects>(left | static_cast<DropEffects>(right));
}
/** @brief Intersects a mask with an effect. */
inline constexpr DropEffects operator&(DropEffects left, DropEffect right) noexcept
{
	return static_cast<DropEffects>(left & static_cast<DropEffects>(right));
}
/** @brief True when @p effects contains @p effect. */
inline constexpr bool hasDropEffect(DropEffects effects, DropEffect effect) noexcept
{
	return (effects & static_cast<DropEffects>(effect)) != 0;
}

/// @brief Stable name of one effect (`"copy"`, `"move"`, `"link"`), or `"none"` for an empty mask.
MH_LOTTE_API const char* dropEffectName(DropEffect effect) noexcept;
/// @brief Parses one effect name; false and @ref DropEffect::None when unknown.
MH_LOTTE_API bool parseDropEffect(std::string_view name, DropEffect& effect) noexcept;
/**
 * @brief Picks the effect a transfer performs.
 * @param allowed Effects the drag source allows.
 * @param targetAllowed Effects the target accepts at the pointer.
 * @param proposed Effect the source suggests (modifier keys); zero when none.
 * @return An intersection of the two masks: the proposed effect when it survives, otherwise
 *         Copy > Move > Link in that priority; zero when nothing overlaps.
 */
MH_LOTTE_API DropEffects chooseDropEffect(DropEffects allowed, DropEffects targetAllowed,
	DropEffects proposed) noexcept;

/**
 * @brief One clipboard or drag-and-drop payload, offered in one or more formats.
 */
class MH_LOTTE_API DataObject {
public:
	/** @brief One format and its bytes. */
	struct Entry {
		/** @brief MIME-style format identifier. */
		std::string format;
		/** @brief Payload bytes. */
		std::vector<std::byte> data;
	};

	///@name Building
	///@{
	/** @brief Replaces the object with a single @ref DataFormats::Text entry. */
	void setText(std::string_view text);
	/** @brief Adds or replaces (in place) a UTF-8 text entry for @p format. */
	void addText(std::string_view format, std::string_view text);
	/** @brief Adds or replaces (in place) a binary entry for @p format. */
	void addBytes(std::string_view format, std::vector<std::byte> bytes);
	///@}

	///@name Reading
	///@{
	/** @brief True when no format is offered. */
	bool empty() const noexcept { return items.empty(); }
	/** @brief True when @p format is offered. */
	bool hasFormat(std::string_view format) const noexcept;
	/** @brief The offered format identifiers, in insertion order. */
	std::vector<std::string> formats() const;
	/** @brief The entries, in insertion order. */
	const std::vector<Entry>& entries() const noexcept { return items; }
	/** @brief The bytes for @p format, or null when it is not offered. */
	const std::vector<std::byte>* bytes(std::string_view format) const noexcept;
	/** @brief Copies the bytes for @p format into @p out as text; false when it is missing. */
	bool text(std::string_view format, std::string* out) const;
	/**
	 * @brief The first format in @p accepted that this object offers.
	 * @param accepted Preference list, best first; empty means "the first offered format".
	 * @return The chosen format, or `std::nullopt` when nothing overlaps.
	 */
	std::optional<std::string> bestFormat(std::span<const std::string_view> accepted) const;
	/** @brief Convenience overload for an initializer list of format preferences. */
	std::optional<std::string> bestFormat(std::initializer_list<std::string_view> accepted) const
	{
		return bestFormat(std::span<const std::string_view>(accepted.begin(), accepted.size()));
	}
	///@}

private:
	/** @brief Insertion-ordered entries; formats are unique. */
	std::vector<Entry> items;
};

/**
 * @brief The host clipboard service: read an object, write an object.
 *
 * Both callbacks are optional; a missing writer refuses Copy/Cut and a missing reader refuses
 * Paste, exactly as the text-only pair always did. The platform adapter behind them (X11
 * CLIPBOARD with multiple targets, Win32 clipboard formats, Cocoa pasteboard) is a host concern.
 */
struct Clipboard {
	/** @brief Returns what the clipboard currently offers; may be empty. */
	std::function<DataObject()> read;
	/** @brief Stores @p object on the clipboard. */
	std::function<void(const DataObject&)> write;

	/** @brief True when at least one direction is installed. */
	explicit operator bool() const noexcept
	{
		return static_cast<bool>(read) || static_cast<bool>(write);
	}
	/** @brief True when a reader is installed. */
	bool canRead() const noexcept { return static_cast<bool>(read); }
	/** @brief True when a writer is installed. */
	bool canWrite() const noexcept { return static_cast<bool>(write); }
};

/** @brief Platform-neutral clipboard storage: read/write whole @ref DataObject values. */
class MH_LOTTE_API ClipboardBackend {
public:
	virtual ~ClipboardBackend() = default;
	/// @brief Reads the current clipboard contents; may be empty.
	virtual DataObject read() = 0;
	/// @brief Replaces the clipboard contents.
	virtual void write(const DataObject& object) = 0;
};

/** @brief In-memory clipboard backend for tests and headless hosts. */
class MH_LOTTE_API MemoryClipboardBackend final : public ClipboardBackend {
public:
	DataObject read() override { ++readCount; return stored; }
	void write(const DataObject& object) override { stored = object; ++writeCount; }
	/// @brief Last written object.
	[[nodiscard]] const DataObject& contents() const noexcept { return stored; }
	[[nodiscard]] int reads() const noexcept { return readCount; }
	[[nodiscard]] int writes() const noexcept { return writeCount; }
private:
	DataObject stored;
	int readCount = 0;
	int writeCount = 0;
};

/// @brief Wraps @p backend in the callback pair widgets consume.
[[nodiscard]] MH_LOTTE_API Clipboard clipboardFor(ClipboardBackend& backend);

} // namespace Gui
} // namespace Lotte

#endif // LTEDATAOBJECT_HPP
