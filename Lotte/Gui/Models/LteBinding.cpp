#include "Lotte/Gui/Models/LteBinding.hpp"
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

const std::string& BindingList::item(int index) const noexcept
{
	static const std::string empty;
	return index >= 0 && index < count() ? rowTexts[std::size_t(index)] : empty;
}

void BindingList::setItems(std::vector<std::string> rows)
{
	rowTexts = std::move(rows);
	changed.emit();
}

void BindingList::insert(int index, std::string value)
{
	const int at = std::clamp(index, 0, count());
	rowTexts.insert(rowTexts.begin() + at, std::move(value));
	inserted.emit(at);
	changed.emit();
}

bool BindingList::removeAt(int index)
{
	if (index < 0 || index >= count()) {
		return false;
	}
	rowTexts.erase(rowTexts.begin() + index);
	removed.emit(index);
	changed.emit();
	return true;
}

bool BindingList::setItem(int index, std::string value)
{
	if (index < 0 || index >= count()) {
		return false;
	}
	rowTexts[std::size_t(index)] = std::move(value);
	itemChanged.emit(index);
	changed.emit();
	return true;
}

void CurrencyManager::setList(std::shared_ptr<BindingList> list)
{
	listLink.disconnect();
	observed = std::move(list);
	current = observed && observed->count() > 0 ? 0 : -1;
	if (observed) {
		listLink = Elv::Util::ScopedConnection<>(
			observed->changed.connect([this] {
				listChanged.emit();
				clampPosition();
			}));
	}
	positionChanged.emit(this, current);
}

void CurrencyManager::setPosition(int index)
{
	const int next = observed && observed->count() > 0
		? std::clamp(index, 0, observed->count() - 1) : -1;
	if (next == current) {
		return;
	}
	current = next;
	positionChanged.emit(this, current);
}

bool CurrencyManager::moveNext()
{
	if (!observed || current + 1 >= observed->count()) {
		return false;
	}
	const int before = current;
	setPosition(current + 1);
	return current != before;
}

bool CurrencyManager::movePrevious()
{
	if (!observed || current <= 0) {
		return false;
	}
	const int before = current;
	setPosition(current - 1);
	return current != before;
}

const std::string& CurrencyManager::currentItem() const noexcept
{
	static const std::string empty;
	return observed && current >= 0 ? observed->item(current) : empty;
}

void CurrencyManager::clampPosition()
{
	const int next = observed && observed->count() > 0
		? std::clamp(current < 0 ? 0 : current, 0, observed->count() - 1) : -1;
	if (next == current) {
		return;
	}
	current = next;
	positionChanged.emit(this, current);
}

} // namespace Gui
} // namespace Lotte
