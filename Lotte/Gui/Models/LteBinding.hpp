#ifndef LTEBINDING_HPP
#define LTEBINDING_HPP
/**
 * @file LteBinding.hpp
 * @brief A change-notifying string list, a currency manager and a scalar two-way binding.
 *
 * The first half is the small piece a WinForms `CurrencyManager` needs: an observable list, a
 * current position, and signals when either changes. The second half is the explicit scalar binding
 * (`BindingValue<T>` + `TwoWayBinding<T>`) a widget property uses when it should write back.
 * Neither replaces the item-model stack: a model owns rows/roles, this owns one value or a cursor.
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
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief A single observable value, the scalar sibling of @ref BindingList.
 *
 * A binding source is deliberately not a property bag: it stores one value and emits one signal.
 * The value is copied, so a string source is safe to observe from a widget that outlives the text
 * argument the caller passed to @ref set().
 * @tparam T Value type; it must be equality-comparable and copyable.
 */
template <typename T>
class BindingValue
{
public:
	/** @brief Creates a value. */
	explicit BindingValue(T initial = T()) : stored(std::move(initial)) {}
	BindingValue(const BindingValue&) = delete;
	BindingValue& operator=(const BindingValue&) = delete;

	/** @brief The current value. */
	const T& value() const noexcept { return stored; }
	/** @brief The current value, as an explicit read. */
	T get() const { return stored; }
	/** @brief Replaces the value and emits @ref changed only when it really changed. */
	void set(T value)
	{
		if (stored == value) {
			return;
		}
		stored = std::move(value);
		changed.emit(stored);
	}

	/** @brief Emitted with the new value after @ref set() changed it. */
	Elv::Util::Signal<T> changed;

private:
	/** @brief The current value. */
	T stored;
};

/**
 * @brief A two-way connection between a @ref BindingValue and a widget property.
 *
 * `read` is called when the widget reports a change; `write` is called when the source changes.
 * The `updating` guard is what stops the two directions from echoing each other: a setter that
 * emits its own change signal synchronously is ignored for the duration of the source update.
 * `attach()` adds the widget-side signal for the common exact-type case; a widget whose signal
 * carries extra arguments (a `TextInput*`, for example) calls @ref push() from its own lambda.
 */
template <typename T>
class TwoWayBinding
{
public:
	/** @brief Reads the widget property. */
	using Getter = std::function<T()>;
	/** @brief Writes the widget property. */
	using Setter = std::function<void(const T&)>;

	/** @brief Creates a binding and immediately pushes the source value into the widget. */
	TwoWayBinding(std::shared_ptr<BindingValue<T>> value, Getter read, Setter write)
		: source(std::move(value)), getter(std::move(read)), setter(std::move(write))
	{
		if (source) {
			sourceLink = Elv::Util::ScopedConnection<T>(
				source->changed.connect([this](T value) { applySource(value); }));
			syncFromSource();
		}
	}
	TwoWayBinding(const TwoWayBinding&) = delete;
	TwoWayBinding& operator=(const TwoWayBinding&) = delete;

	/** @brief Connects a widget signal with exactly the bound value type. */
	void attach(Elv::Util::Signal<T>& widgetSignal)
	{
		widgetLink = Elv::Util::ScopedConnection<T>(
			widgetSignal.connect([this](T value) { applyWidget(std::move(value)); }));
	}
	/** @brief Pushes the source value into the widget. */
	void syncFromSource()
	{
		if (source) {
			applySource(source->value());
		}
	}
	/** @brief Pushes the widget value into the source. */
	void push()
	{
		if (!source || updating) {
			return;
		}
		updating = true;
		source->set(getter());
		updating = false;
	}

private:
	/** @brief Writes the source value without echoing back into the source. */
	void applySource(const T& value)
	{
		if (updating || !setter) {
			return;
		}
		updating = true;
		setter(value);
		updating = false;
	}

	/** @brief Writes a widget value into the source without echoing back into the widget. */
	void applyWidget(T value)
	{
		if (updating || !source) {
			return;
		}
		updating = true;
		source->set(std::move(value));
		updating = false;
	}

	/** @brief The observable source. */
	std::shared_ptr<BindingValue<T>> source;
	/** @brief Widget-side read. */
	Getter getter;
	/** @brief Widget-side write. */
	Setter setter;
	/** @brief True while one direction is being applied. */
	bool updating = false;
	/** @brief Disconnects the source. */
	Elv::Util::ScopedConnection<T> sourceLink;
	/** @brief Disconnects the widget signal, when @ref attach() was used. */
	Elv::Util::ScopedConnection<T> widgetLink;
};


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
