#include <Lotte/Gui/Controls/LtePropertyGrid.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LtePropertyTransaction.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

PropertyGrid::PropertyGrid() = default;

void PropertyGrid::setModel(PropertyModel* model)
{
	propertyModel = model;
	cancelEdit();
	refresh();
}

void PropertyGrid::setShowCategories(bool value)
{
	if (categoriesShown == value)
		return;
	categoriesShown = value;
	cancelEdit();
	refresh();
}

void PropertyGrid::refresh()
{
	rows.clear();
	if (propertyModel != nullptr) {
		std::string lastCategory;
		bool first = true;
		for (const std::size_t index : propertyModel->orderedIndices()) {
			const PropertyDescriptor& descriptor = propertyModel->properties()[index];
			if (categoriesShown && (first || descriptor.category != lastCategory)) {
				lastCategory = descriptor.category;
				Row header;
				header.header = true;
				header.text = descriptor.category.empty() ? "General" : descriptor.category;
				rows.push_back(std::move(header));
			}
			first = false;
			Row row;
			row.property = index;
			row.text = descriptor.caption.empty() ? descriptor.name : descriptor.caption;
			if (const std::optional<PropertyValue> value = propertyModel->value(index))
				row.text += ": " + propertyValueToString(*value);
			rows.push_back(std::move(row));
		}
	}
	const int previousRow = currentIndex();
	if (rowCount() == 0) {
		if (currentIndex() != -1)
			setCurrentIndex(-1);
	} else if (previousRow >= rowCount()) {
		setCurrentIndex(rowCount() - 1);
	}
	clampView();
}

int PropertyGrid::propertyAtRow(int row) const noexcept
{
	if (row < 0 || row >= int(rows.size()) || rows[std::size_t(row)].header)
		return -1;
	return int(rows[std::size_t(row)].property);
}

bool PropertyGrid::isCategoryRow(int row) const noexcept
{
	return row >= 0 && row < int(rows.size()) && rows[std::size_t(row)].header;
}

int PropertyGrid::rowCount() const
{
	return int(rows.size());
}

const std::string& PropertyGrid::rowText(int index) const
{
	static const std::string empty;
	if (index < 0 || index >= int(rows.size()))
		return empty;
	if (edit.activeFor(index))
		return edit.buffer;
	return rows[std::size_t(index)].text;
}

bool PropertyGrid::beginEdit()
{
	if (propertyModel == nullptr)
		return false;
	const int row = currentIndex();
	if (row < 0 || row >= rowCount() || rows[std::size_t(row)].header)
		return false;
	const std::size_t property = rows[std::size_t(row)].property;
	const PropertyDescriptor& descriptor = propertyModel->properties()[property];
	if (descriptor.readOnly)
		return false;
	const std::optional<PropertyValue> value = propertyModel->value(property);
	editError.clear();
	return edit.begin(row, value ? propertyValueToString(*value) : std::string());
}

bool PropertyGrid::commitEdit()
{
	if (!edit.editing)
		return false;
	const int row = edit.row;
	if (propertyModel == nullptr || row < 0 || row >= rowCount() || rows[std::size_t(row)].header) {
		cancelEdit();
		return false;
	}
	const std::size_t property = rows[std::size_t(row)].property;
	const std::string text = edit.buffer;
	const bool accepted = transaction != nullptr
		? transaction->setText(property, text)
		: propertyModel->setText(property, text);
	if (!accepted) {
		editError = "invalid value";
		return false;
	}
	edit.cancel();
	editError.clear();
	refresh();
	for (int index = 0; index < rowCount(); ++index)
		if (!rows[std::size_t(index)].header && rows[std::size_t(index)].property == property) {
			setCurrentIndex(index);
			break;
		}
	propertyChanged(property);
	return true;
}

void PropertyGrid::cancelEdit()
{
	edit.cancel();
	editError.clear();
}

bool PropertyGrid::keyPress(const KeyEvent& event)
{
	if (!event.pressed || !getFlag(WidgetStateFlag::Enabled))
		return ListBox::keyPress(event);
	if (edit.editing) {
		switch (edit.key(event)) {
		case LabelEditState::Result::Commit:
			return commitEdit();
		case LabelEditState::Result::Cancel:
			cancelEdit();
			return true;
		default:
			return true;
		}
	}
	if (propertyModel == nullptr)
		return ListBox::keyPress(event);
	const int row = currentIndex();
	if (row < 0 || row >= rowCount())
		return ListBox::keyPress(event);
	if (rows[std::size_t(row)].header)
		return true;
	const std::size_t property = rows[std::size_t(row)].property;
	const PropertyDescriptor& descriptor = propertyModel->properties()[property];
	if ((event.code == KeyCode::Space || event.code == KeyCode::Enter)
		&& descriptor.type == PropertyType::Bool) {
		if (descriptor.readOnly)
			return true;
		const std::optional<PropertyValue> current = propertyModel->value(property);
		const auto* boolean = current ? std::get_if<bool>(&*current) : nullptr;
		if (boolean != nullptr) {
			const PropertyValue next = !*boolean;
			const bool accepted = transaction != nullptr
				? transaction->setValue(property, next)
				: propertyModel->setValue(property, next);
			if (accepted) {
				editError.clear();
				refresh();
				propertyChanged(property);
			}
		}
		return true;
	}
	if (event.code == KeyCode::Enter)
		return beginEdit() || descriptor.readOnly;
	return ListBox::keyPress(event);
}

void PropertyGrid::paintRowContent(GuiRenderer& renderer, int index, const glm::fvec2& topLeft,
		const glm::fvec2& bottomRight, bool selected, bool hovered,
		const Lotte::Text::TextAttributes& attributes)
{
	(void)selected;
	if (index < 0 || index >= rowCount())
		return;
	const Row& row = rows[std::size_t(index)];
	const TextPainter& painter = rowPainter();
	const float padding = std::max(listBoxStyle().textPadding, 0.0f);
	if (row.header) {
		ColouredQuad band;
		band.topLeft = topLeft;
		band.bottomRight = bottomRight;
		band.colour = glm::fvec4(0.16f, 0.19f, 0.26f, 1.0f);
		renderer.render(band);
		if (!painter)
			return;
		TextBlock block;
		block.text = row.text;
		block.attributes = attributes;
		block.attributes.underline = true;
		block.topLeft = topLeft + glm::fvec2(padding, 0.0f);
		block.bottomRight = bottomRight;
		painter(block, renderer);
		return;
	}
	if (!painter)
		return;
	const bool editingRow = edit.activeFor(index);
	std::string caption = row.text;
	std::string value;
	const std::size_t colon = row.text.find(": ");
	if (colon != std::string::npos) {
		caption = row.text.substr(0, colon);
		value = row.text.substr(colon + 2);
	}
	TextBlock left;
	left.text = editingRow ? edit.buffer : caption;
	left.attributes = attributes;
	if (editingRow)
		left.attributes.underline = true;
	if (hovered)
		left.attributes.colour = listBoxStyle().itemTextHover;
	left.topLeft = topLeft + glm::fvec2(padding, 0.0f);
	left.bottomRight = bottomRight;
	left.align = LabelAlign::Left;
	painter(left, renderer);
	if (!editingRow && !value.empty()) {
		TextBlock right;
		right.text = value;
		right.attributes = attributes;
		right.topLeft = topLeft;
		right.bottomRight = bottomRight - glm::fvec2(padding, 0.0f);
		right.align = LabelAlign::Right;
		painter(right, renderer);
	}
}

AccessibleStates PropertyGrid::accessibleItemStates(int index) const
{
	AccessibleStates states = ListBox::accessibleItemStates(index);
	if (propertyModel != nullptr && index >= 0 && index < rowCount() && !rows[std::size_t(index)].header) {
		const PropertyDescriptor& descriptor = propertyModel->properties()[rows[std::size_t(index)].property];
		if (!descriptor.readOnly)
			states |= AccessibleStateFlag::Editable;
	}
	return states;
}

AccessibleRole PropertyGrid::accessibleItemRole() const noexcept
{
	return AccessibleRole::ListItem;
}

} // namespace Gui
} // namespace Lotte
