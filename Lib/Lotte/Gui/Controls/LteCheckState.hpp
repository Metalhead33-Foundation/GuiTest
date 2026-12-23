#ifndef LTECHECKSTATE_HPP
#define LTECHECKSTATE_HPP
/**
 * @file LteCheckState.hpp
 * @brief The three-state check vocabulary shared by check rows and trees.
 */
#include <Lotte/LotteLib.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief A row's check state. */
enum class CheckState : std::uint8_t {
	Unchecked,    /**< No mark. */
	Checked,      /**< A tick. */
	Indeterminate /**< A dash: some descendants are checked. */
};

/** @brief Stable lower-case name, for diagnostics and test messages. */
inline constexpr const char* checkStateName(CheckState state) noexcept
{
	switch (state) {
	case CheckState::Unchecked: return "unchecked";
	case CheckState::Checked: return "checked";
	case CheckState::Indeterminate: return "indeterminate";
	}
	return "unchecked";
}

} // namespace Gui
} // namespace Lotte

#endif // LTECHECKSTATE_HPP
