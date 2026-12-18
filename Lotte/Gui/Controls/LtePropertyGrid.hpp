#ifndef LTEPROPERTYGRID_HPP
#define LTEPROPERTYGRID_HPP
/**
 * @file LtePropertyGrid.hpp
 * @brief Inspector widget over a `PropertyModel`: one row per property, inline text/bool edit.
 *
 * The grid is a `ListBox`: selection, scrolling, geometry and accessibility come from the list and
 * only the row source is replaced. Rows are the model's `(category, caption, name)` order; each
 * row reads `caption: value`. Space toggles a boolean, Enter starts a text edit (or toggles a
 * boolean); while editing, printable keys/Backspace edit, Enter commits through the model
 * (invalid text keeps the editor open with `lastEditError` set) and Escape cancels.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Core/LteLabelEdit.hpp>
#include <Lotte/Gui/Core/LtePropertyModel.hpp>
#include <cstddef>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief List-based property inspector bound to a non-owning @ref PropertyModel. */
class MH_LOTTE_API PropertyGrid : public ListBox {
public:
/// @brief Creates an empty grid.
PropertyGrid();
/// @brief Binds @p model (may be null) and rebuilds the rows.
void setModel(PropertyModel* model);
/// @brief The bound model, or null.
[[nodiscard]] PropertyModel* model() const noexcept { return propertyModel; }
/// @brief Rebuilds row order and row texts from the model.
void refresh();
/// @brief Model property index behind @p row, or `-1`.
[[nodiscard]] int propertyAtRow(int row) const noexcept;
/// @brief Opens an editor on the current row; false for read-only/out-of-range rows.
bool beginEdit();
/// @brief Commits the edit buffer; false (keeping the editor open) when the model rejects it.
bool commitEdit();
/// @brief Drops the edit buffer.
void cancelEdit();
/// @brief True while an editor is open.
[[nodiscard]] bool isEditing() const noexcept { return edit.editing; }
/// @brief The text being edited.
[[nodiscard]] const std::string& editText() const noexcept { return edit.buffer; }
/// @brief Last commit error; empty after a successful commit or cancel.
[[nodiscard]] const std::string& lastEditError() const noexcept { return editError; }
/// @brief Emitted with the model property index after a committed edit/toggle.
Elv::Util::Signal<std::size_t> propertyChanged;
/// @brief Space toggles booleans; Enter edits; typing/Backspace/Enter/Escape edit labels.
bool keyPress(const KeyEvent& event) override;

protected:
int rowCount() const override;
const std::string& rowText(int index) const override;
AccessibleStates accessibleItemStates(int index) const override;

private:
PropertyModel* propertyModel = nullptr;
std::vector<std::size_t> rowProperties;
std::vector<std::string> rowTextsCache;
LabelEditState edit;
std::string editError;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEPROPERTYGRID_HPP
