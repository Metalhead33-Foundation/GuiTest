#include <Lotte/Gui/Controls/LteAutoComplete.hpp>
#include <algorithm>
#include <array>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref AutoCompleteMode enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(AutoCompleteMode::Count)> ModeNames = {
	"none", "suggest", "append", "suggest-append"
};

/// @brief Names in the same order as the @ref AutoCompleteSource enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(AutoCompleteSource::Count)> SourceNames = {
	"none", "custom-source", "list-items", "file-system", "history"
};

/// @brief ASCII-only lower-case fold; the range the project uses without a Unicode table.
char foldAscii(char character) noexcept
{
	return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

} // namespace

const char* autoCompleteModeName(AutoCompleteMode mode) noexcept
{
	const auto index = static_cast<std::size_t>(mode);
	return index < ModeNames.size() ? ModeNames[index] : "";
}

bool parseAutoCompleteMode(std::string_view name, AutoCompleteMode& mode) noexcept
{
	for (std::size_t index = 0; index < ModeNames.size(); ++index) {
		if (name == ModeNames[index]) {
			mode = static_cast<AutoCompleteMode>(index);
			return true;
		}
	}
	mode = AutoCompleteMode::None;
	return false;
}

const char* autoCompleteSourceName(AutoCompleteSource source) noexcept
{
	const auto index = static_cast<std::size_t>(source);
	return index < SourceNames.size() ? SourceNames[index] : "";
}

bool parseAutoCompleteSource(std::string_view name, AutoCompleteSource& source) noexcept
{
	for (std::size_t index = 0; index < SourceNames.size(); ++index) {
		if (name == SourceNames[index]) {
			source = static_cast<AutoCompleteSource>(index);
			return true;
		}
	}
	source = AutoCompleteSource::None;
	return false;
}

bool completionHasPrefix(std::string_view candidate, std::string_view prefix, bool caseSensitive) noexcept
{
	if (candidate.size() < prefix.size()) {
		return false;
	}
	if (caseSensitive) {
		return candidate.compare(0, prefix.size(), prefix) == 0;
	}
	for (std::size_t index = 0; index < prefix.size(); ++index) {
		if (foldAscii(candidate[index]) != foldAscii(prefix[index])) {
			return false;
		}
	}
	return true;
}

AutoComplete::AutoComplete(TextInput& field)
{
	attach(field);
}

AutoComplete::~AutoComplete()
{
	detach();
}

void AutoComplete::attach(TextInput& field)
{
	detach();
	target = &field;
	textLink = Elv::Util::ScopedConnection<TextInput*, const std::string&>(
		target->textChanged.connect([this](TextInput*, const std::string&) { onTextChanged(); }));
	target->setKeyHook([this](const KeyEvent& event) { return onKey(event); });
}

void AutoComplete::detach()
{
	textLink.disconnect();
	if (target != nullptr) {
		target->setKeyHook({});
	}
	target = nullptr;
	appendedLength = 0;
	appendedBase = 0;
	skipNextAppend = false;
	closePopup();
}

void AutoComplete::setMode(AutoCompleteMode value)
{
	if (mode_ == value) {
		return;
	}
	mode_ = value;
	if (value == AutoCompleteMode::None) {
		// Completion is off: the list and any suffix it inserted go with it.
		closePopup();
		if (target != nullptr && appendedLength > 0) {
			suppress = true;
			const std::size_t base = appendedBase;
			target->setText(target->text().substr(0, base));
			target->setCaret(base);
			suppress = false;
			appendedLength = 0;
			appendedBase = 0;
		}
		return;
	}
	refresh();
}

void AutoComplete::setSource(AutoCompleteSource value)
{
	if (source_ == value) {
		return;
	}
	source_ = value;
	refresh();
}

void AutoComplete::setItems(std::vector<std::string> items)
{
	itemList = std::move(items);
	refresh();
}

void AutoComplete::setModel(std::shared_ptr<AbstractItemModel> model, int column)
{
	itemModel = std::move(model);
	itemColumn = std::max(column, 0);
	refresh();
}

void AutoComplete::setProvider(CompletionProvider value)
{
	provider = std::move(value);
	refresh();
}

std::string AutoComplete::prefix() const
{
	if (target == nullptr) {
		return {};
	}
	std::size_t end = target->caret();
	if (appendedLength > 0 && end >= appendedLength) {
		// While a suffix is selected the caret sits at its end; the typed prefix is before it.
		end -= appendedLength;
	}
	return target->text().substr(0, end);
}

void AutoComplete::recordHistory(std::string value)
{
	if (value.empty())
		return;
	historyEntries.erase(std::remove(historyEntries.begin(), historyEntries.end(), value),
		historyEntries.end());
	historyEntries.insert(historyEntries.begin(), std::move(value));
	if (historyEntries.size() > historyLimitValue)
		historyEntries.resize(historyLimitValue);
}

void AutoComplete::setHistoryLimit(std::size_t limit)
{
	historyLimitValue = limit;
	if (historyEntries.size() > historyLimitValue)
		historyEntries.resize(historyLimitValue);
}

void AutoComplete::setFileSystemSource(std::string root, std::vector<std::string> extensions)
{
	fileRoot = std::move(root);
	fileExtensions = std::move(extensions);
}

void AutoComplete::setDirectoryLister(DirectoryLister lister)
{
	directoryLister = std::move(lister);
}

std::vector<std::string> AutoComplete::sourceCandidates(std::string_view prefix) const
{
	if (source_ == AutoCompleteSource::History)
		return historyEntries;
	if (source_ == AutoCompleteSource::FileSystem) {
		if (!directoryLister)
			return {};
		const std::size_t slash = prefix.find_last_of("/\\");
		std::string directory = fileRoot;
		if (slash != std::string_view::npos)
			directory += prefix.substr(0, slash + 1);
		std::vector<std::string> candidates = directoryLister(directory);
		if (!fileExtensions.empty()) {
			std::vector<std::string> filtered;
			for (std::string& candidate : candidates) {
				for (const std::string& extension : fileExtensions) {
					if (candidate.size() >= extension.size()
						&& candidate.compare(candidate.size() - extension.size(), extension.size(), extension) == 0) {
						filtered.push_back(std::move(candidate));
						break;
					}
				}
			}
			candidates = std::move(filtered);
		}
		return candidates;
	}
	std::vector<std::string> raw;
	if (source_ != AutoCompleteSource::CustomSource) {
		return raw;
	}
	if (provider) {
		return provider(prefix);
	}
	if (itemModel) {
		const int rows = itemModel->rowCount();
		raw.reserve(std::size_t(std::max(rows, 0)));
		for (int row = 0; row < rows; ++row) {
			const ItemIndex index = itemModel->index(row, itemColumn);
			const ItemData value = itemModel->data(index, ItemRole::Display);
			raw.push_back(value.text());
		}
		return raw;
	}
	return itemList;
}

std::vector<std::string> AutoComplete::candidates(std::string_view prefix) const
{
	std::vector<std::string> out;
	if (prefix.empty() || mode_ == AutoCompleteMode::None || source_ == AutoCompleteSource::None
		|| source_ == AutoCompleteSource::ListItems) {
		return out;
	}
	const std::vector<std::string> raw = sourceCandidates(prefix);
	for (const std::string& candidate : raw) {
		if (!completionHasPrefix(candidate, prefix, caseSensitive)) {
			continue;
		}
		// The candidate wins its order slot the first time it appears; a host list that repeats a
		// completion must not show the same suggestion twice.
		if (std::find(out.begin(), out.end(), candidate) == out.end()) {
			out.push_back(candidate);
		}
	}
	return out;
}

bool AutoComplete::hasSuggest() const noexcept
{
	return mode_ == AutoCompleteMode::Suggest || mode_ == AutoCompleteMode::SuggestAppend;
}

bool AutoComplete::hasAppend() const noexcept
{
	return mode_ == AutoCompleteMode::Append || mode_ == AutoCompleteMode::SuggestAppend;
}

void AutoComplete::setPopupHost(PopupHost* value)
{
	if (host == value) {
		return;
	}
	if (host != nullptr && list != nullptr && popupOpen) {
		host->closeContent(list.get());
	}
	host = value;
	popupOpen = false;
	dismissLink.disconnect();
	levelLink.disconnect();
	if (host != nullptr) {
		dismissLink = Elv::Util::ScopedConnection<>(
			host->dismissed.connect([this] { popupOpen = false; }));
		levelLink = Elv::Util::ScopedConnection<Widget*>(
			host->levelClosed.connect([this](Widget* closed) {
				if (list != nullptr && closed == list.get()) {
					popupOpen = false;
				}
			}));
	}
}

bool AutoComplete::isPopupOpen() const noexcept
{
	return popupOpen && host != nullptr && list != nullptr && host->content() == list.get();
}

void AutoComplete::closePopup()
{
	if (host != nullptr && list != nullptr && popupOpen) {
		host->closeContent(list.get());
	}
	popupOpen = false;
}

void AutoComplete::ensureList()
{
	if (list != nullptr) {
		return;
	}
	list = std::make_shared<ListBox>();
	list->setSelectionMode(SelectionMode::One);
	// A press-release on a row commits it, the same gesture a drop-down uses.
	list->activated.connect([this](int index) { acceptIndex(index); });
}

void AutoComplete::updatePopup(const std::vector<std::string>& matches)
{
	if (!hasSuggest() || host == nullptr || target == nullptr || matches.empty()) {
		closePopup();
		return;
	}
	ensureList();
	list->setItems(matches);
	list->setCurrentIndex(0, false);
	const Gfx::PixelRect rect = popupRect();
	list->setPosition(glm::fvec2(rect.x, rect.y), glm::fvec2(rect.x + rect.width, rect.y + rect.height));
	if (!isPopupOpen()) {
		host->open(list);
		popupOpen = true;
	}
}

Gfx::PixelRect AutoComplete::popupRect() const
{
	Gfx::PixelRect rect;
	if (target == nullptr) {
		return rect;
	}
	const glm::fvec2 minimum = glm::min(target->topLeft(), target->bottomRight());
	const glm::fvec2 maximum = glm::max(target->topLeft(), target->bottomRight());
	const int count = list != nullptr ? int(list->itemCount()) : 0;
	const int rows = std::max(1, std::min(maxVisibleSuggestions, count));
	const float rowHeight = list != nullptr ? std::max(1.0f, list->listBoxStyle().itemHeight) : 26.0f;
	const float width = maximum.x - minimum.x;
	glm::fvec4 border(0.0f);
	float contentPadding = 0.0f;
	if (list != nullptr) {
		border = list->frameBordersAt(glm::fvec2(width, float(rows) * rowHeight));
		contentPadding = std::max(list->listBoxStyle().contentPadding.y, 0.0f);
	}
	float height = float(rows) * rowHeight + border.y + border.w + 2.0f * contentPadding;
	rect.x = minimum.x;
	rect.y = maximum.y;
	rect.width = width;
	rect.height = height;
	// Placement: below when it fits, above when only that side has room, clamped when neither does
	// - the same rule a combo box's drop-down follows.
	if (host != nullptr) {
		const glm::fvec2* bounds = host->bounds();
		const bool fitsBelow = maximum.y + height <= bounds[1].y;
		const bool fitsAbove = minimum.y - height >= bounds[0].y;
		if (!fitsBelow && fitsAbove) {
			rect.y = minimum.y - height;
		} else if (!fitsBelow) {
			height = std::max(rowHeight, bounds[1].y - maximum.y);
			rect.height = height;
		}
		if (bounds[1].x > 0.0f && rect.x + width > bounds[1].x) {
			rect.x = std::max(bounds[0].x, bounds[1].x - width);
		}
	}
	return rect;
}

void AutoComplete::onTextChanged()
{
	if (target == nullptr || suppress) {
		return;
	}
	if (mode_ == AutoCompleteMode::None) {
		appendedLength = 0;
		appendedBase = 0;
		closePopup();
		return;
	}
	if (skipNextAppend) {
		// The user's Backspace/Delete consumed an appended suffix; do not put it straight back.
		skipNextAppend = false;
		appendedLength = 0;
		appendedBase = 0;
		closePopup();
		return;
	}
	// A fresh edit replaced the selection, so whatever was appended is gone.
	appendedLength = 0;
	appendedBase = 0;
	const std::string typed = target->text().substr(0, target->caret());
	if (typed.empty()) {
		closePopup();
		return;
	}
	const std::vector<std::string> matches = candidates(typed);
	const bool appendHere = hasAppend() && !target->hasSelection()
		&& target->caret() == target->text().size();
	if (appendHere) {
		for (const std::string& candidate : matches) {
			if (candidate.size() <= typed.size()) {
				continue;
			}
			const std::string suffix = candidate.substr(typed.size());
			const std::size_t beforeSize = target->text().size();
			suppress = true;
			// Insert rather than setText: the suffix is an edit, so undo takes it back as one
			// step, and the input filter still gets its say about the candidate's characters.
			target->insertText(suffix);
			const std::size_t afterSize = target->text().size();
			if (afterSize > beforeSize) {
				target->setSelection(typed.size(), afterSize - typed.size());
				appendedLength = afterSize - typed.size();
				appendedBase = typed.size();
			}
			suppress = false;
			if (appendedLength > 0) {
				break;
			}
		}
	}
	if (hasSuggest()) {
		updatePopup(matches);
	} else {
		closePopup();
	}
}

bool AutoComplete::onKey(const KeyEvent& event)
{
	if (target == nullptr || !event.pressed) {
		return false;
	}
	const bool popup = isPopupOpen();
	const bool control = hasModifier(event.modifiers, KeyModifier::Control);
	if (control && (event.character == U'z' || event.character == U'Z' || event.character == U'y'
			|| event.character == U'Y')) {
		if (appendedLength > 0) {
			// Undo/redo while a suffix is selected: the field's history takes the suffix back and
			// the controller must not put it straight back on the resulting text change.
			skipNextAppend = true;
			appendedLength = 0;
			appendedBase = 0;
			closePopup();
		}
		return false;
	}
	if (event.code == KeyCode::Escape) {
		if (popup || appendedLength > 0) {
			// Escape belongs to the completion while it is showing; only an idle field drops focus.
			cancelAppend();
			return true;
		}
		return false;
	}
	if (event.code == KeyCode::Up || event.code == KeyCode::Down) {
		if (!popup) {
			return false;
		}
		if (list != nullptr) {
			const int count = int(list->itemCount());
			if (count > 0) {
				const int current = std::max(list->currentIndex(), 0);
				const int delta = event.code == KeyCode::Down ? 1 : -1;
				list->setCurrentIndex(std::clamp(current + delta, 0, count - 1), true);
			}
		}
		return true;
	}
	if (event.code == KeyCode::Enter) {
		if (popup) {
			accept();
			return true;
		}
		if (appendedLength > 0) {
			// Keep the completion and let the field see Enter, so a form still gets returnPressed
			// and editingFinished.
			collapseSuffix();
		}
		return false;
	}
	if (event.code == KeyCode::Tab) {
		if (popup) {
			accept();
		} else if (appendedLength > 0) {
			collapseSuffix();
		}
		// Focus traversal is the router's key, never the completion's.
		return false;
	}
	if (event.code == KeyCode::Backspace || event.code == KeyCode::Delete) {
		if (appendedLength > 0) {
			// The field deletes the selected suffix; the next text change must not put it back.
			skipNextAppend = true;
			appendedLength = 0;
			appendedBase = 0;
			closePopup();
		}
		return false;
	}
	if (event.code == KeyCode::Left || event.code == KeyCode::Right || event.code == KeyCode::Home
		|| event.code == KeyCode::End) {
		if (appendedLength > 0) {
			// Stepping through the text accepts the completion: the suffix stays as ordinary
			// text and the field collapses the selection the way it always does.
			appendedLength = 0;
			appendedBase = 0;
			closePopup();
		}
		return false;
	}
	return false;
}

bool AutoComplete::accept()
{
	if (target == nullptr) {
		return false;
	}
	if (isPopupOpen() && list != nullptr && acceptIndex(list->currentIndex())) {
		return true;
	}
	if (appendedLength > 0) {
		collapseSuffix();
		accepted(this, target->text());
		return true;
	}
	return false;
}

bool AutoComplete::acceptIndex(int index)
{
	if (target == nullptr || list == nullptr) {
		return false;
	}
	if (index < 0 || index >= int(list->itemCount())) {
		return false;
	}
	const std::string chosen = list->itemText(index);
	if (chosen.empty()) {
		return false;
	}
	suppress = true;
	target->setText(chosen);
	target->setCaret(chosen.size());
	suppress = false;
	appendedLength = 0;
	appendedBase = 0;
	closePopup();
	accepted(this, target->text());
	return true;
}

void AutoComplete::collapseSuffix()
{
	if (target == nullptr || appendedLength == 0) {
		return;
	}
	suppress = true;
	target->setSelection(target->text().size(), 0);
	suppress = false;
	appendedLength = 0;
	appendedBase = 0;
}

void AutoComplete::cancelAppend()
{
	closePopup();
	if (target == nullptr || appendedLength == 0) {
		return;
	}
	suppress = true;
	const std::size_t base = appendedBase;
	target->setText(target->text().substr(0, base));
	target->setCaret(base);
	suppress = false;
	appendedLength = 0;
	appendedBase = 0;
}

void AutoComplete::refresh()
{
	if (target == nullptr) {
		return;
	}
	if (appendedLength > 0) {
		// Recompute from the typed prefix, not from the completed buffer.
		suppress = true;
		const std::size_t base = appendedBase;
		target->setText(target->text().substr(0, base));
		target->setCaret(base);
		suppress = false;
		appendedLength = 0;
		appendedBase = 0;
	}
	onTextChanged();
}

std::vector<std::string> AutoComplete::complete(std::string_view prefix) const
{
	return candidates(prefix);
}

} // namespace Gui
} // namespace Lotte
