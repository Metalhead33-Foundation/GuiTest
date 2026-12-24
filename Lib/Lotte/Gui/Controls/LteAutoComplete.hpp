#ifndef LTEAUTOCOMPLETE_HPP
#define LTEAUTOCOMPLETE_HPP
/**
 * @file LteAutoComplete.hpp
 * @brief Completion for a text field: candidate sources, a drop-down list and inline append.
 *
 * Completion is two features wearing one name, and they share only the candidate rule:
 *
 * - **suggest** shows the matching candidates in a list under the field and lets the user pick
 *   one with the keyboard or the pointer;
 * - **append** writes the remainder of the first matching candidate into the buffer and selects
 *   it, so typing replaces it through the field's ordinary selection rules.
 *
 * `AutoComplete` is the controller that owns that policy. It is not a widget: the list is a
 * `ListBox` shown through the scene's `PopupHost` (the same composition a drop-down uses), and the
 * field stays a plain `TextInput`. The controller installs itself as the field's key hook so it
 * can take Up/Down/Enter/Escape/Tab while a suggestion is showing or an appended suffix is
 * selected; everything else reaches the field untouched.
 *
 * @section lte_autocomplete_suffix The appended suffix is text
 *
 * In an append mode the suffix is real buffer text, selected from the end of the typed prefix to
 * the caret, exactly the way a desktop field completes in place: typing replaces the selection,
 * Right/End collapse it and keep the completion, Left collapses it at the suffix start, Escape
 * removes it, Backspace/Delete consume it without re-appending until the next edit, and undo
 * removes the appended step first. `TextInput::text()` therefore includes the selected suffix
 * while it is showing - the typed prefix is @ref Lotte::Gui::AutoComplete::prefix.
 *
 * @section lte_autocomplete_sources Sources
 *
 * `CustomSource` reads the string list, the item model column or the host callback installed on
 * the controller; a callback answers `(prefix) -> candidates` for a host that has its own index.
 * `ListItems` is the combo box's own item list and is driven by `ComboBox::setAutoCompleteMode`
 * (the combo header is not an editable field, so its completion is type-ahead selection).
 * OS-bound sources (file system, URL history, recently used) are deliberately not modelled yet: a
 * host adapter can supply them through the callback.
 *
 * @section lte_autocomplete_matching Matching
 *
 * A candidate matches when it starts with the prefix, comparing ASCII case-insensitively by
 * default (`setCaseSensitive`). Source order is preserved and duplicates are removed. The prefix is
 * the text before the caret; an empty prefix offers no candidates, and a selection turns inline
 * append off while suggestions still follow the prefix.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief How a completion is presented while the user types. */
enum class AutoCompleteMode : std::uint8_t {
	None,          /**< No completion. */
	Suggest,       /**< Show the matching candidates in a list. */
	Append,        /**< Append the first candidate's remainder, selected in place. */
	SuggestAppend, /**< Both the list and the inline append. */
	Count          /**< Number of modes; not a valid mode. */
};

/// @brief Stable name of a mode (`"none"`, `"suggest"`, `"append"`, `"suggest-append"`).
MH_LOTTE_API const char* autoCompleteModeName(AutoCompleteMode mode) noexcept;
/// @brief Parses a mode name; false and @ref AutoCompleteMode::None when unknown.
MH_LOTTE_API bool parseAutoCompleteMode(std::string_view name, AutoCompleteMode& mode) noexcept;

/** @brief Where a combo box's or a field's candidates come from. */
enum class AutoCompleteSource : std::uint8_t {
	None,         /**< No candidates. */
	CustomSource, /**< The string list, model column or callback installed on the controller. */
	ListItems,    /**< The attached combo box's own items (type-ahead). */
	FileSystem,   /**< Files under a configured root and directory lister. */
	History,      /**< Recently accepted values recorded by @ref AutoComplete::recordHistory. */
	Count         /**< Number of sources; not a valid source. */
};

/// @brief Stable name of a source (`"none"`, `"custom-source"`, `"list-items"`).
MH_LOTTE_API const char* autoCompleteSourceName(AutoCompleteSource source) noexcept;
/// @brief Parses a source name; false and @ref AutoCompleteSource::None when unknown.
MH_LOTTE_API bool parseAutoCompleteSource(std::string_view name, AutoCompleteSource& source) noexcept;

/** @brief Candidate callback: prefix in, candidates in the order to offer them. */
using CompletionProvider = std::function<std::vector<std::string>(std::string_view)>;

/**
 * @brief True when @p candidate starts with @p prefix.
 * @param candidate The full candidate string.
 * @param prefix The typed prefix to test against.
 * @param caseSensitive False folds ASCII letters only (the range the project uses everywhere).
 */
MH_LOTTE_API bool completionHasPrefix(std::string_view candidate, std::string_view prefix,
	bool caseSensitive) noexcept;

/**
 * @brief Completion controller for one @ref Lotte::Gui::TextInput.
 */
class MH_LOTTE_API AutoComplete {
public:
	/** @brief Creates a controller attached to @p field. */
	explicit AutoComplete(TextInput& field);
	/** @brief Closes its popup and detaches its hook from the field. */
	~AutoComplete();
	AutoComplete(const AutoComplete&) = delete;
	AutoComplete& operator=(const AutoComplete&) = delete;

	///@name Attachment
	///@{
	/** @brief Attaches to @p field, detaching from any previous field first. */
	void attach(TextInput& field);
	/** @brief Detaches from the field, closing the popup and dropping any appended suffix. */
	void detach();
	/** @brief The attached field, or null. */
	TextInput* field() const noexcept { return target; }
	///@}

	///@name Mode and source
	///@{
	/** @brief Sets the presentation; @ref AutoCompleteMode::None closes the popup and cancels append. */
	void setMode(AutoCompleteMode value);
	/** @brief The presentation in force. */
	AutoCompleteMode mode() const noexcept { return mode_; }
	/**
	 * @brief Selects the candidate source.
	 *
	 * `CustomSource` uses whichever of the callback, model and string list is installed, in that
	 * priority. `ListItems` yields nothing for a text field - it is the combo box's type-ahead
	 * source, configured through `ComboBox::setAutoCompleteMode()`.
	 */
	void setSource(AutoCompleteSource value);
	/** @brief The candidate source in force. */
	AutoCompleteSource source() const noexcept { return source_; }
	/** @brief Replaces the candidate strings. */
	void setItems(std::vector<std::string> items);
	/** @brief The candidate strings. */
	const std::vector<std::string>& items() const noexcept { return itemList; }
	///@}

	///@name History and file-system sources
	///@{
	/** @brief Records an accepted value in front of the history, de-duplicated and trimmed to the limit. */
	void recordHistory(std::string value);
	/** @brief Recorded history, newest first. */
	[[nodiscard]] const std::vector<std::string>& history() const noexcept { return historyEntries; }
	/** @brief Replaces the history size cap and trims the list. */
	void setHistoryLimit(std::size_t limit);
	[[nodiscard]] std::size_t historyLimit() const noexcept { return historyLimitValue; }
	/** @brief Sets the root directory and optional extension filter for @ref AutoCompleteSource::FileSystem. */
	void setFileSystemSource(std::string root, std::vector<std::string> extensions = {});
	/// @brief Lists candidates for a directory path (ending with `/`); injectable for tests.
	using DirectoryLister = std::function<std::vector<std::string>(std::string_view)>;
	/** @brief Installs the directory lister used by @ref AutoCompleteSource::FileSystem. */
	void setDirectoryLister(DirectoryLister lister);

	/** @brief Uses a model column as the candidate source; null clears the model source. */
	void setModel(std::shared_ptr<AbstractItemModel> model, int column = 0);
	/** @brief The installed model, or null. */
	const std::shared_ptr<AbstractItemModel>& model() const noexcept { return itemModel; }
	/** @brief The display column read from @ref model. */
	int modelColumn() const noexcept { return itemColumn; }
	/** @brief Installs a candidate callback; empty removes it. */
	void setProvider(CompletionProvider value);
	/**
	 * @brief The candidates that complete @p prefix, in source order, duplicates removed.
	 *
	 * Empty when the mode is `None`, the source is `None`/`ListItems`, or @p prefix is empty.
	 */
	std::vector<std::string> candidates(std::string_view prefix) const;
	/** @brief The text before the caret - what completion operates on. */
	std::string prefix() const;
	/** @brief Case-sensitive matching; false by default. */
	void setCaseSensitive(bool value) noexcept { caseSensitive = value; }
	/** @brief Whether matching compares case. */
	bool isCaseSensitive() const noexcept { return caseSensitive; }
	///@}

	///@name Popup
	///@{
	/** @brief Installs the scene surface the suggestion list opens on; null keeps it closed. */
	void setPopupHost(PopupHost* host);
	/** @brief The host in force, or null. */
	PopupHost* popupHost() const noexcept { return host; }
	/** @brief True while the suggestion list is on screen. */
	bool isPopupOpen() const noexcept;
	/** @brief Closes the suggestion list, leaving the buffer and any appended suffix alone. */
	void closePopup();
	/** @brief The suggestion list the popup shows (owned; null until the first suggestion). */
	ListBox* suggestionList() const noexcept { return list.get(); }
	/** @brief The rectangle the suggestion list occupies, in window pixels. */
	Gfx::PixelRect popupRect() const;
	/** @brief Row cap of the suggestion list; default 8. */
	void setMaxVisibleSuggestions(int value) noexcept
	{
		maxVisibleSuggestions = value > 0 ? value : 1;
	}
	/** @brief Row cap in force. */
	int maxVisibleSuggestionCount() const noexcept { return maxVisibleSuggestions; }
	///@}

	///@name Actions
	///@{
	/** @brief True while an appended suffix is selected at the caret. */
	bool hasAppendedSuffix() const noexcept { return appendedLength > 0; }
	/** @brief Length of the appended suffix in bytes; zero when none is showing. */
	std::size_t appendedSuffixLength() const noexcept { return appendedLength; }
	/**
	 * @brief Accepts the current suggestion.
	 * @return True when there was something to accept.
	 *
	 * With the list open the selected row's text replaces the buffer and the list closes; with
	 * only an appended suffix showing, the selection collapses to its end and the completion stays
	 * as ordinary text. Emits @ref accepted either way.
	 */
	bool accept();
	/** @brief Removes the appended suffix and closes the suggestion list. */
	void cancelAppend();
	/** @brief Recomputes candidates and the appended suffix for the field's current text. */
	void refresh();
	/// @brief Candidates offered for @p prefix from the installed source (filtered).
	[[nodiscard]] MH_LOTTE_API std::vector<std::string> complete(std::string_view prefix) const;
	///@}

	/** @brief Emitted when a suggestion was accepted: the controller and the resulting text. */
	Elv::Util::Signal<AutoComplete*, const std::string&> accepted;

private:
	/** @brief True when the mode shows a suggestion list. */
	bool hasSuggest() const noexcept;
	/** @brief True when the mode appends a suffix inline. */
	bool hasAppend() const noexcept;
	/** @brief The unfiltered candidates from the installed source. */
	std::vector<std::string> sourceCandidates(std::string_view prefix) const;
	/** @brief Handles a text change from the field. */
	void onTextChanged();
	/** @brief Handles one key before the field; true when consumed. */
	bool onKey(const KeyEvent& event);
	/** @brief Accepts the candidate at @p index in the suggestion list. */
	bool acceptIndex(int index);
	/** @brief Collapses an appended suffix's selection to the caret, keeping the text. */
	void collapseSuffix();
	/** @brief Shows or refreshes the suggestion list for @p matches, or closes it when empty. */
	void updatePopup(const std::vector<std::string>& matches);
	/** @brief Creates the suggestion list on first use. */
	void ensureList();

	/** @brief The field this controller completes, or null. */
	TextInput* target = nullptr;
	/** @brief Presentation in force. */
	AutoCompleteMode mode_ = AutoCompleteMode::None;
	/** @brief Candidate source in force. */
	AutoCompleteSource source_ = AutoCompleteSource::CustomSource;
	/** @brief Candidate strings for @ref AutoCompleteSource::CustomSource. */
	std::vector<std::string> itemList;
	/** @brief Model candidate source, or null. */
	std::shared_ptr<AbstractItemModel> itemModel;
	/** @brief Display column read from @ref itemModel. */
	int itemColumn = 0;
	/** @brief Host candidate callback, empty when not installed. */
	CompletionProvider provider;
	/** @brief History entries, newest first. */
	std::vector<std::string> historyEntries;
	/** @brief History size limit. */
	std::size_t historyLimitValue = 20;
	/** @brief Root prepended to file-system completion paths. */
	std::string fileRoot;
	/** @brief Accepted extensions (must end with `.ext`); empty accepts all files. */
	std::vector<std::string> fileExtensions;
	/** @brief Directory lister for the file-system source. */
	DirectoryLister directoryLister;
	/** @brief Case-sensitive matching switch. */
	bool caseSensitive = false;
	/** @brief The scene surface the suggestion list opens on, or null. */
	PopupHost* host = nullptr;
	/** @brief The suggestion list, created lazily. */
	std::shared_ptr<ListBox> list;
	/** @brief True while @ref list was opened by this controller. */
	bool popupOpen = false;
	/** @brief Byte length of the appended suffix currently in the buffer. */
	std::size_t appendedLength = 0;
	/** @brief Byte length of the typed prefix the appended suffix follows. */
	std::size_t appendedBase = 0;
	/** @brief True while the controller itself is writing to the field. */
	bool suppress = false;
	/** @brief True when the next text change is a deletion of the appended suffix. */
	bool skipNextAppend = false;
	/** @brief Row cap of the suggestion list. */
	int maxVisibleSuggestions = 8;
	/** @brief Forwards field text changes to @ref onTextChanged. */
	Elv::Util::ScopedConnection<TextInput*, const std::string&> textLink;
	/** @brief Resets @ref popupOpen when the host dismisses the list. */
	Elv::Util::ScopedConnection<> dismissLink;
	/** @brief Resets @ref popupOpen when the host removes the list level. */
	Elv::Util::ScopedConnection<Widget*> levelLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEAUTOCOMPLETE_HPP
