#ifndef LTEPROPERTYTRANSACTION_HPP
#define LTEPROPERTYTRANSACTION_HPP
/**
 * @file LtePropertyTransaction.hpp
 * @brief Undo/redo grouping over `PropertyModel` writes.
 *
 * Every successful write through `PropertyTransaction` records a `PropertyChange` on the undo
 * stack and truncates the redo stack. `begin`/`commit` group an operation for callers (nested
 * groups are counted); `rollback` restores every recorded change since the innermost `begin` in
 * reverse order. Undo and redo write back through the model without recording.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LtePropertyModel.hpp>
#include <cstddef>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Undoable writer over one `PropertyModel`. */
class MH_LOTTE_API PropertyTransaction {
public:
	/// @brief Creates a transaction over @p model (borrowed, not owned).
	explicit PropertyTransaction(PropertyModel& model);
	/// @brief Typed write; records one undo entry when the model accepts it.
	bool setValue(std::size_t index, const PropertyValue& value);
	/// @brief Text write parsed as the property's type; records one undo entry.
bool setText(std::size_t index, std::string_view text);
/// @brief Opens (or nests) a transaction group; returns the new depth.
std::size_t begin();
/// @brief Closes the innermost group; false when none is open.
bool commit();
/// @brief Restores changes made since the innermost `begin`, in reverse order.
bool rollback();
/// @brief Undoes the most recent recorded change; false when nothing is undoable.
bool undo();
/// @brief Redoes the most recently undone change; false when nothing is redoable.
bool redo();
/// @brief Number of open groups.
[[nodiscard]] std::size_t groupDepth() const noexcept { return groups.size(); }
/// @brief Number of undoable changes.
[[nodiscard]] std::size_t undoCount() const noexcept { return cursor; }
/// @brief Number of redoable changes.
[[nodiscard]] std::size_t redoCount() const noexcept { return history.size() - cursor; }
/// @brief True when `undo` has work.
[[nodiscard]] bool canUndo() const noexcept { return cursor > 0; }
/// @brief True when `redo` has work.
[[nodiscard]] bool canRedo() const noexcept { return cursor < history.size(); }
/// @brief Clears history and closes all groups.
void clearHistory();
/// @brief The model this transaction writes to.
[[nodiscard]] PropertyModel& model() noexcept { return *model_; }
private:
PropertyModel* model_ = nullptr;
std::vector<PropertyChange> history;
std::size_t cursor = 0;
std::vector<std::size_t> groups;
bool replaying = false;
};

} // namespace Gui
} // namespace Lotte
#endif // LTEPROPERTYTRANSACTION_HPP
