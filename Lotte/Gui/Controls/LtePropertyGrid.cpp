#include <Lotte/Gui/Controls/LtePropertyGrid.hpp>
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

void PropertyGrid::refresh()
{
	rowProperties.clear();
	rowTextsCache.clear();
	if (propertyModel != nullptr) {
		rowProperties = propertyModel->orderedIndices();
		rowTextsCache.reserve(rowProperties.size());
		for (const std::size_t index : rowProperties) {
			const PropertyDescriptor& descriptor = propertyModel->properties()[index];
			std::string text = descriptor.caption.empty() ? descriptor.name : descriptor.caption;
			if (const std::optional<PropertyValue> value = propertyModel->value(index))
				text += ": " + propertyValueToString(*value);
			rowTextsCache.push_back(std::move(text));
		}
	}
	if (rowCount() > 0 && currentIndex() >= rowCount())
		setCurrentIndex(rowCount() - 1);
	if (rowCount() == 0 && currentIndex() != -1)
		setCurrentIndex(-1);
	clampView();
}

int PropertyGrid::propertyAtRow(int row) const noexcept
{
	if (row < 0 || row >= int(rowProperties.size()))
		return -1;
	return int(rowProperties[std::size_t(row)]);
}

int PropertyGrid::rowCount() const
{
	return int(rowProperties.size());
}

const std::string& PropertyGrid::rowText(int index) const
{
	static const std::string empty;
	if (edit.activeFor(index))
		return edit.buffer;
	if (index < 0 || index >= int(rowTextsCache.size()))
		return empty;
	return rowTextsCache[std::size_t(index)];
}

bool PropertyGrid::beginEdit()
{
	if (propertyModel == nullptr)
		return false;
	const int row = currentIndex();
	if (row < 0 || row >= rowCount())
		return false;
	const std::size_t property = rowProperties[std::size_t(row)];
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
	if (propertyModel == nullptr || row < 0 || row >= rowCount()) {
		cancelEdit();
		return false;
	}
	const std::size_t property = rowProperties[std::size_t(row)];
	if (!propertyModel->setText(property, edit.buffer)) {
		editError = "invalid value";
		return false;
	}
	edit.cancel();
	editError.clear();
	refresh();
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
	const std::size_t property = rowProperties[std::size_t(row)];
	const PropertyDescriptor& descriptor = propertyModel->properties()[property];
	if ((event.code == KeyCode::Space || event.code == KeyCode::Enter)
		&& descriptor.type == PropertyType::Bool) {
		if (descriptor.readOnly)
			return true;
		const std::optional<PropertyValue> current = propertyModel->value(property);
		const auto* boolean = current ? std::get_if<bool>(&*current) : nullptr;
		if (boolean != nullptr && propertyModel->setValue(property, !*boolean)) {
			editError.clear();
			refresh();
			propertyChanged(property);
		}
		return true;
	}
	if (event.code == KeyCode::Enter)
		return beginEdit() || descriptor.readOnly;
	return ListBox::keyPress(event);
}

AccessibleStates PropertyGrid::accessibleItemStates(int index) const
{
	AccessibleStates states = ListBox::accessibleItemStates(index);
	if (propertyModel != nullptr && index >= 0 && index < int(rowProperties.size())) {
		const PropertyDescriptor& descriptor =
			propertyModel->properties()[rowProperties[std::size_t(index)]];
		if (!descriptor.readOnly)
			states |= AccessibleStateFlag::Editable;
	}
	return states;
}

} // namespace Gui
} // namespace Lotte
