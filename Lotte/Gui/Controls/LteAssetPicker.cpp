#include <Lotte/Gui/Controls/LteAssetPicker.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

std::string lowerAscii(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (const char character : text)
		result.push_back(character >= 'A' && character <= 'Z' ? char(character - 'A' + 'a') : character);
	return result;
}

} // namespace

AssetPicker::AssetPicker() = default;

void AssetPicker::setEntries(std::vector<AssetEntry> entries)
{
	allEntries = std::move(entries);
	refresh();
}

void AssetPicker::setFilter(std::string text)
{
	filterText = std::move(text);
	refresh();
}

void AssetPicker::refresh()
{
	visible.clear();
	rowTexts.clear();
	const std::string needle = lowerAscii(filterText);
	for (const AssetEntry& entry : allEntries) {
		if (!needle.empty()) {
			const std::string haystack = lowerAscii(entry.name + " " + entry.id + " " + entry.type);
			if (haystack.find(needle) == std::string::npos)
				continue;
		}
		visible.push_back(entry);
		std::string text = entry.name.empty() ? entry.id : entry.name;
		if (!entry.type.empty())
			text += " [" + entry.type + "]";
		rowTexts.push_back(std::move(text));
	}
	if (rowCount() == 0) {
		if (currentIndex() != -1)
			setCurrentIndex(-1);
	} else if (currentIndex() >= rowCount()) {
		setCurrentIndex(rowCount() - 1);
	}
	clampView();
}

int AssetPicker::rowCount() const
{
	return int(visible.size());
}

const std::string& AssetPicker::rowText(int index) const
{
	static const std::string empty;
	if (index < 0 || index >= int(rowTexts.size()))
		return empty;
	return rowTexts[std::size_t(index)];
}

const AssetEntry* AssetPicker::currentAsset() const noexcept
{
	const int row = currentIndex();
	if (row < 0 || row >= int(visible.size()))
		return nullptr;
	return &visible[std::size_t(row)];
}

bool AssetPicker::chooseCurrent()
{
	const AssetEntry* entry = currentAsset();
	if (entry == nullptr)
		return false;
	assetChosen(*entry);
	return true;
}

bool AssetPicker::keyPress(const KeyEvent& event)
{
	if (event.pressed && event.code == KeyCode::Enter && currentAsset() != nullptr)
		return chooseCurrent();
	return ListBox::keyPress(event);
}

} // namespace Gui
} // namespace Lotte
