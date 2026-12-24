#ifndef LTEASSETPICKER_HPP
#define LTEASSETPICKER_HPP
/**
 * @file LteAssetPicker.hpp
 * @brief Filterable asset list built on `ListBox` for editor/tool pickers.
 *
 * Entries carry an id, display name, type and preview path; `setFilter` keeps entries whose name,
 * id or type contains the filter text (ASCII case-insensitive). Enter/Activate emits
 * `assetChosen` and `currentAsset()` exposes the selected entry.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One selectable asset entry. */
struct AssetEntry {
	std::string id;          ///< Stable asset id.
	std::string name;        ///< Display name.
	std::string type;        ///< Asset type (`mesh`, `material`, `texture`, ...).
	std::string previewPath; ///< Optional preview image path.
};

/** @brief List-based asset picker with substring filtering and a chosen signal. */
class MH_LOTTE_API AssetPicker : public ListBox {
public:
	/// @brief Creates an empty picker.
	AssetPicker();
	/// @brief Replaces the entries and re-applies the filter.
	void setEntries(std::vector<AssetEntry> entries);
	/// @brief All entries in insertion order.
	[[nodiscard]] const std::vector<AssetEntry>& entries() const noexcept { return allEntries; }
	/// @brief Visible entries after filtering.
	[[nodiscard]] const std::vector<AssetEntry>& visibleEntries() const noexcept { return visible; }
	/// @brief Sets the filter text and rebuilds the visible list.
	void setFilter(std::string text);
	/// @brief The filter text.
	[[nodiscard]] const std::string& filter() const noexcept { return filterText; }
	/// @brief Rebuilds the visible list and clamps the selection.
	void refresh();
	/// @brief Entry at the current row, or null.
	[[nodiscard]] const AssetEntry* currentAsset() const noexcept;
	/// @brief Emits `assetChosen` for the current entry; false when none is selected.
	bool chooseCurrent();
	/// @brief Enter/Activate chooses; everything else is the list's.
bool keyPress(const KeyEvent& event) override;
/// @brief Emitted with the chosen entry.
Elv::Util::Signal<const AssetEntry&> assetChosen;

protected:
int rowCount() const override;
const std::string& rowText(int index) const override;

private:
std::vector<AssetEntry> allEntries;
std::vector<AssetEntry> visible;
std::vector<std::string> rowTexts;
std::string filterText;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEASSETPICKER_HPP
