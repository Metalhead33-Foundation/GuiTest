#ifndef LTEPROPERTYMODEL_HPP
#define LTEPROPERTYMODEL_HPP
/**
 * @file LtePropertyModel.hpp
 * @brief Explicit property descriptors and a display-ordered property model.
 *
 * A property is declared once with a name, caption, category, type and getter/setter callbacks;
 * there is no reflection. `PropertyModel` validates type, read-only and duplicate rules, orders
 * descriptors by `(category, caption, name)` for inspectors and returns a `PropertyChange` on
 * every successful write. Transactions and undo are a later layer on top of this model.
 */
#include <Lotte/LotteLib.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Type of a property value. */
enum class PropertyType : std::uint8_t { Bool, Int, Float, String };

/// @brief Stable lower-case name of a property type.
[[nodiscard]] MH_LOTTE_API std::string_view propertyTypeName(PropertyType type) noexcept;
/// @brief One property value: `bool`, `int64_t`, `double` or `std::string`.
using PropertyValue = std::variant<bool, std::int64_t, double, std::string>;
/// @brief Type tag of @p value.
[[nodiscard]] MH_LOTTE_API PropertyType propertyTypeOf(const PropertyValue& value) noexcept;
/// @brief Formats @p value (`true`/`false`, decimal, `%.9g`, raw string).
[[nodiscard]] MH_LOTTE_API std::string propertyValueToString(const PropertyValue& value);
/// @brief Parses @p text as @p type; false when it does not fit.
[[nodiscard]] MH_LOTTE_API std::optional<PropertyValue> parsePropertyValue(PropertyType type,
std::string_view text);

/** @brief One property's metadata plus its getter/setter callbacks. */
struct PropertyDescriptor {
std::string name;        ///< Property identity.
std::string caption;     ///< Display caption; the name when empty.
std::string category;    ///< Inspector group; empty is a valid category.
std::string description; ///< Help text.
PropertyType type = PropertyType::String; ///< Value type.
bool readOnly = false;   ///< True when the setter is absent or writes are forbidden.
std::function<PropertyValue()> getter;              ///< Reads the current value.
std::function<bool(const PropertyValue&)> setter;   ///< Writes a value; false when rejected.
};

/** @brief Result of one successful property write. */
struct PropertyChange {
std::size_t index = 0; ///< Index into @ref PropertyModel::properties.
std::string name;      ///< Property name.
PropertyValue oldValue; ///< Value before the write.
PropertyValue newValue; ///< Value after the write.
};

/** @brief Declared properties with validated reads and writes. */
class MH_LOTTE_API PropertyModel {
public:
/// @brief Adds one property; false for an empty/duplicate name or a missing getter.
bool addProperty(PropertyDescriptor descriptor);
/// @brief Declared properties in declaration order.
[[nodiscard]] const std::vector<PropertyDescriptor>& properties() const noexcept
{
return descriptors_;
}
/// @brief Number of properties.
[[nodiscard]] std::size_t size() const noexcept { return descriptors_.size(); }
/// @brief Property with @p name, or null.
[[nodiscard]] const PropertyDescriptor* property(std::string_view name) const noexcept;
/// @brief Indices sorted by `(category, caption, name)`; captions fall back to names.
[[nodiscard]] std::vector<std::size_t> orderedIndices() const;
/// @brief Sorted distinct categories.
[[nodiscard]] std::vector<std::string> categories() const;
/// @brief Reads property @p index; null when out of range or the getter is empty.
[[nodiscard]] std::optional<PropertyValue> value(std::size_t index) const;
/// @brief Writes a typed value; false for range, read-only, type mismatch or setter refusal.
bool setValue(std::size_t index, const PropertyValue& value, PropertyChange* change = nullptr);
/// @brief Parses @p text as the property's type and calls @ref setValue.
	bool setText(std::size_t index, std::string_view text);

private:
	std::vector<PropertyDescriptor> descriptors_;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEPROPERTYMODEL_HPP
