#ifndef LTEBINDING_HPP
#define LTEBINDING_HPP
/**
 * @file LteBinding.hpp
 * @brief A change-notifying string list and a currency manager.
 *
 * This is deliberately **not** a Qt-style item model and not two-way binding. It is the small piece
 * a WinForms `CurrencyManager` needs: an observable list, a current position, and signals when
 * either changes. A host that edits the list through @ref Lotte::Gui::BindingList keeps a cursor honest; a
 * host that needs model/proxy semantics waits for the deferred `QAbstractItemModel`-shaped stack.
 *
 * @section lte_binding_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | change notification | `Elv::Util::Signal` | a second observer interface |
 * | lifetime-safe list links | `Elv::Util::ScopedConnection` | weak-pointer bookkeeping |
 * | the row storage | `std::vector<std::string>` | a generic property bag |
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/ElvSignal.hpp>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief A string list that tells its observers when it changes. */
class MH_LOTTE_API BindingList
{
public:
	/** @brief Creates an empty list. */
	BindingList() = default;
	/** @brief Creates a list with initial rows. */
	explicit BindingList(std::vector<std::string> rows) : rowTexts(std::move(rows)) {}

	/** @brief Number of rows. */
	int count() const noexcept { return int(rowTexts.size()); }
	/** @brief One row, or an empty string. */
	const std::string& item(int index) const noexcept;
	/** @brief Every row. */
	const std::vector<std::string>& items() const noexcept { return rowTexts; }

	/** @brief Replaces every row and emits @ref changed. */
	void setItems(std::vector<std::string> rows);
	/** @brief Inserts a row and emits @ref inserted and @ref changed. */
	void insert(int index, std::string value);
	/** @brief Removes a row and emits @ref removed and @ref changed. */
	bool removeAt(int index);
	/** @brief Replaces one row and emits @ref itemChanged and @ref changed. */
	bool setItem(int index, std::string value);
	/** @brief Appends a row. */
	void append(std::string value) { insert(count(), std::move(value)); }

	/** @brief Emitted after any structural or content change. */
	Elv::Util::Signal<> changed;
	/** @brief Emitted with the row whose value changed. */
	Elv::Util::Signal<int> itemChanged;
	/** @brief Emitted with the inserted row index. */
	Elv::Util::Signal<int> inserted;
	/** @brief Emitted with the removed row index. */
	Elv::Util::Signal<int> removed;

private:
	/** @brief Stored rows. */
	std::vector<std::string> rowTexts;
};

/** @brief A cursor over a @ref BindingList, with clamping after list changes. */
class MH_LOTTE_API CurrencyManager
{
public:
	/** @brief Creates a manager with no list and position `-1`. */
	CurrencyManager() = default;
	/** @brief Releases the list link. */
	~CurrencyManager() = default;

	/** @brief Replaces the observed list; null clears the cursor. */
	void setList(std::shared_ptr<BindingList> list);
	/** @brief The observed list, or null. */
	const std::shared_ptr<BindingList>& list() const noexcept { return observed; }
	/** @brief Current row, or `-1` for an empty list. */
	int position() const noexcept { return current; }
	/** @brief Moves the cursor, clamped to the list's rows. */
	void setPosition(int index);
	/** @brief Moves one row forward; true when the position changed. */
	bool moveNext();
	/** @brief Moves one row backward; true when the position changed. */
	bool movePrevious();
	/** @brief The current row, or an empty string. */
	const std::string& currentItem() const noexcept;

	/** @brief Emitted when the position changed. */
	Elv::Util::Signal<CurrencyManager*, int> positionChanged;
	/** @brief Emitted after the list reported a change. */
	Elv::Util::Signal<> listChanged;

private:
	/** @brief Re-clamps after the list changed and emits when the cursor moved. */
	void clampPosition();

	/** @brief The observed list. */
	std::shared_ptr<BindingList> observed;
	/** @brief Current row, or `-1`. */
	int current = -1;
	/** @brief Disconnects the list's changed signal. */
	Elv::Util::ScopedConnection<> listLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEBINDING_HPP
