#ifndef LTEPROPERTYGRID_HPP
#define LTEPROPERTYGRID_HPP
/**
 * @file LtePropertyGrid.hpp
 * @brief Inspector widget over a `PropertyModel`: category rows, caption/value paint and editing.
 *
 * The grid is a `ListBox`: selection, scrolling, geometry and accessibility come from the list.
 * Rows are properties in `(category, caption, name)` order, optionally preceded by category
 * header rows (`setShowCategories`). Space/Enter toggles booleans, Enter edits text values;
 * with an attached `PropertyTransaction` every write is undoable. The custom painter draws
 * header bands and splits a property row into caption (left) and value (right).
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

class PropertyTransaction;

/** @brief List-based property inspector bound to a non-owning `PropertyModel`. */
class MH_LOTTE_API PropertyGrid : public ListBox {
public:
	/// @brief Creates an empty grid.
	PropertyGrid();
	/// @brief Binds @p model (may be null) and rebuilds the rows.
	void setModel(PropertyModel* model);
	/// @brief The bound model, or null.
	[[nodiscard]] PropertyModel* model() const noexcept { return propertyModel; }
	/// @brief Installs a transaction used for edits/toggles; null writes the model directly.
	void setTransaction(PropertyTransaction* value) noexcept { transaction = value; }
	/// @brief The attached transaction, or null.
	[[nodiscard]] PropertyTransaction* attachedTransaction() const noexcept { return transaction; }
	/// @brief Shows category header rows before each category group; default off.
	void setShowCategories(bool value);
	/// @brief True when category header rows are shown.
	[[nodiscard]] bool showCategories() const noexcept { return categoriesShown; }
	/// @brief Rebuilds row order and row texts from the model.
	void refresh();
	/// @brief Model property index behind @p row, or `-1` (also for category headers).
	[[nodiscard]] int propertyAtRow(int row) const noexcept;
	/// @brief True when @p row is a category header.
	[[nodiscard]] bool isCategoryRow(int row) const noexcept;
	/// @brief Opens an editor on the current row; false for read-only/header/out-of-range rows.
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
	void paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
						 const glm::fvec2& bottomRight, bool selected, bool hovered,
						 const Lotte::Text::TextAttributes& attributes) override;
	AccessibleStates accessibleItemStates(int index) const override;
	AccessibleRole accessibleItemRole() const noexcept override;

private:
	struct Row {
		bool header = false;
		std::size_t property = 0;
		std::string text;
	};
	PropertyModel* propertyModel = nullptr;
	PropertyTransaction* transaction = nullptr;
	bool categoriesShown = false;
	std::vector<Row> rows;
	LabelEditState edit;
	std::string editError;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEPROPERTYGRID_HPP
