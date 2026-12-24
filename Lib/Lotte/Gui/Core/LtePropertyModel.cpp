#include <Lotte/Gui/Core/LtePropertyModel.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <algorithm>
#include <cctype>

namespace Lotte {
namespace Gui {

std::string_view propertyTypeName(PropertyType type) noexcept
{
	switch (type) {
	case PropertyType::Bool: return "bool";
	case PropertyType::Int: return "int";
	case PropertyType::Float: return "float";
	case PropertyType::String: return "string";
	}
	return "string";
}

PropertyType propertyTypeOf(const PropertyValue& value) noexcept
{
	if (std::holds_alternative<bool>(value))
		return PropertyType::Bool;
	if (std::holds_alternative<std::int64_t>(value))
		return PropertyType::Int;
	if (std::holds_alternative<double>(value))
		return PropertyType::Float;
	return PropertyType::String;
}

std::string propertyValueToString(const PropertyValue& value)
{
	if (const auto* boolean = std::get_if<bool>(&value))
		return *boolean ? "true" : "false";
	if (const auto* integer = std::get_if<std::int64_t>(&value))
		return std::to_string(*integer);
	if (const auto* floating = std::get_if<double>(&value))
		return Elv::Util::settingValueToString(Elv::Util::SettingValue { *floating });
	return std::get<std::string>(value);
}

std::optional<PropertyValue> parsePropertyValue(PropertyType type, std::string_view text)
{
	Elv::Util::SettingType settingType = Elv::Util::SettingType::String;
	switch (type) {
	case PropertyType::Bool: settingType = Elv::Util::SettingType::Bool; break;
	case PropertyType::Int: settingType = Elv::Util::SettingType::Int; break;
	case PropertyType::Float: settingType = Elv::Util::SettingType::Float; break;
	case PropertyType::String: settingType = Elv::Util::SettingType::String; break;
	}
	const std::optional<Elv::Util::SettingValue> parsed =
		Elv::Util::parseSettingValue(settingType, text);
	if (!parsed)
		return std::nullopt;
	return std::visit([](const auto& item) -> PropertyValue { return item; }, *parsed);
}

bool PropertyModel::addProperty(PropertyDescriptor descriptor)
{
	if (descriptor.name.empty() || !descriptor.getter || property(descriptor.name) != nullptr)
		return false;
	if (descriptor.caption.empty())
		descriptor.caption = descriptor.name;
	if (!descriptor.setter)
		descriptor.readOnly = true;
	descriptors_.push_back(std::move(descriptor));
	return true;
}

const PropertyDescriptor* PropertyModel::property(std::string_view name) const noexcept
{
	for (const PropertyDescriptor& descriptor : descriptors_)
		if (descriptor.name == name)
			return &descriptor;
	return nullptr;
}

std::vector<std::size_t> PropertyModel::orderedIndices() const
{
	std::vector<std::size_t> indices(descriptors_.size());
	for (std::size_t index = 0; index < indices.size(); ++index)
		indices[index] = index;
	std::sort(indices.begin(), indices.end(), [this](std::size_t left, std::size_t right) {
		const PropertyDescriptor& a = descriptors_[left];
		const PropertyDescriptor& b = descriptors_[right];
		if (a.category != b.category)
			return a.category < b.category;
		if (a.caption != b.caption)
			return a.caption < b.caption;
		return a.name < b.name;
	});
	return indices;
}

std::vector<std::string> PropertyModel::categories() const
{
	std::vector<std::string> result;
	for (const PropertyDescriptor& descriptor : descriptors_)
		if (std::find(result.begin(), result.end(), descriptor.category) == result.end())
			result.push_back(descriptor.category);
	std::sort(result.begin(), result.end());
	return result;
}

std::optional<PropertyValue> PropertyModel::value(std::size_t index) const
{
	if (index >= descriptors_.size() || !descriptors_[index].getter)
		return std::nullopt;
	return descriptors_[index].getter();
}

bool PropertyModel::setValue(std::size_t index, const PropertyValue& value, PropertyChange* change)
{
	if (index >= descriptors_.size())
		return false;
	const PropertyDescriptor& descriptor = descriptors_[index];
	if (descriptor.readOnly || !descriptor.setter || propertyTypeOf(value) != descriptor.type)
		return false;
	const std::optional<PropertyValue> oldValue = this->value(index);
	if (!descriptor.setter(value))
		return false;
	if (change != nullptr) {
		change->index = index;
		change->name = descriptor.name;
		change->oldValue = oldValue ? *oldValue : value;
		change->newValue = value;
	}
	return true;
}

bool PropertyModel::setText(std::size_t index, std::string_view text)
{
	if (index >= descriptors_.size())
		return false;
	const std::optional<PropertyValue> parsed = parsePropertyValue(descriptors_[index].type, text);
	if (!parsed)
		return false;
	return setValue(index, *parsed);
}

} // namespace Gui
} // namespace Lotte
