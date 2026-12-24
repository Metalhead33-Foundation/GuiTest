#include <Lotte/Gui/Core/LtePropertyTransaction.hpp>

namespace Lotte {
namespace Gui {

PropertyTransaction::PropertyTransaction(PropertyModel& model) : model_(&model)
{
}

bool PropertyTransaction::setValue(std::size_t index, const PropertyValue& value)
{
	if (model_ == nullptr)
		return false;
	PropertyChange change;
	if (!model_->setValue(index, value, &change))
		return false;
	if (!replaying) {
		if (cursor < history.size())
			history.resize(cursor);
		history.push_back(std::move(change));
		cursor = history.size();
	}
	return true;
}

bool PropertyTransaction::setText(std::size_t index, std::string_view text)
{
	if (model_ == nullptr || index >= model_->properties().size())
		return false;
	const PropertyDescriptor& descriptor = model_->properties()[index];
	const std::optional<PropertyValue> parsed = parsePropertyValue(descriptor.type, text);
	if (!parsed)
		return false;
	return setValue(index, *parsed);
}

std::size_t PropertyTransaction::begin()
{
	groups.push_back(cursor);
	return groups.size();
}

bool PropertyTransaction::commit()
{
	if (groups.empty())
		return false;
	groups.pop_back();
	return true;
}

bool PropertyTransaction::rollback()
{
	if (groups.empty() || model_ == nullptr)
		return false;
	const std::size_t target = groups.back();
	groups.pop_back();
	if (cursor <= target)
		return true;
	replaying = true;
	for (std::size_t index = cursor; index > target; --index) {
		const PropertyChange& change = history[index - 1];
		model_->setValue(change.index, change.oldValue);
	}
	replaying = false;
	cursor = target;
	history.resize(cursor);
	return true;
}

bool PropertyTransaction::undo()
{
	if (model_ == nullptr || cursor == 0)
		return false;
	const PropertyChange& change = history[cursor - 1];
	replaying = true;
	const bool applied = model_->setValue(change.index, change.oldValue);
	replaying = false;
	if (!applied)
		return false;
	--cursor;
	return true;
}

bool PropertyTransaction::redo()
{
	if (model_ == nullptr || cursor >= history.size())
		return false;
	const PropertyChange& change = history[cursor];
	replaying = true;
	const bool applied = model_->setValue(change.index, change.newValue);
	replaying = false;
	if (!applied)
		return false;
	++cursor;
	return true;
}

void PropertyTransaction::clearHistory()
{
	history.clear();
	cursor = 0;
	groups.clear();
}

} // namespace Gui
} // namespace Lotte
