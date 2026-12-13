/**
 * @file GuiBindingTests.cpp
 * @brief BindingList and CurrencyManager: change notification and cursor clamping.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Models/LteBinding.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <memory>

namespace {
using namespace Lotte::Gui;
}

TEST_CASE("A binding list reports structural and item changes", "[gui][binding][list]")
{
	BindingList list({ "a", "b" });
	int changed = 0;
	int inserted = 0;
	int removed = 0;
	int itemChanged = 0;
	list.changed.connect([&changed] { ++changed; });
	list.inserted.connect([&inserted](int) { ++inserted; });
	list.removed.connect([&removed](int) { ++removed; });
	list.itemChanged.connect([&itemChanged](int) { ++itemChanged; });

	list.append("c");
	CHECK(list.count() == 3);
	CHECK(list.item(2) == "c");
	CHECK(inserted == 1);
	CHECK(changed == 1);
	CHECK(list.setItem(0, "A"));
	CHECK(list.item(0) == "A");
	CHECK(itemChanged == 1);
	CHECK(list.removeAt(1));
	CHECK(list.count() == 2);
	CHECK(list.item(1) == "c");
	CHECK(removed == 1);
	CHECK(changed == 3);
	list.setItems({ "x" });
	CHECK(list.count() == 1);
	CHECK(changed == 4);
}

TEST_CASE("A currency manager clamps its cursor when the list changes", "[gui][binding][currency]")
{
	auto list = std::make_shared<BindingList>(std::vector<std::string> { "a", "b", "c" });
	CurrencyManager currency;
	int positions = 0;
	int listChanges = 0;
	currency.positionChanged.connect([&positions](CurrencyManager*, int) { ++positions; });
	currency.listChanged.connect([&listChanges] { ++listChanges; });
	currency.setList(list);
	CHECK(currency.position() == 0);
	CHECK(currency.currentItem() == "a");
	CHECK(currency.moveNext());
	CHECK(currency.currentItem() == "b");
	CHECK(currency.moveNext());
	CHECK(currency.currentItem() == "c");
	CHECK_FALSE(currency.moveNext());
	CHECK(currency.movePrevious());
	CHECK(currency.position() == 1);

	// Removing the current last row pulls the cursor back to a real row.
	list->removeAt(2);
	CHECK(listChanges == 1);
	CHECK(currency.position() == 1);
	CHECK(currency.currentItem() == "b");
	list->setItems({});
	CHECK(currency.position() == -1);
	CHECK(currency.currentItem().empty());
}

TEST_CASE("A list box two-way binds its current row", "[gui][binding][twoway][list]")
{
	auto value = std::make_shared<BindingValue<int>>(2);
	ListBox list;
	list.setItems({ "zero", "one", "two", "three" });
	list.bindCurrentIndex(value);
	CHECK(list.currentIndex() == 2);
	CHECK(value->value() == 2);

	value->set(1);
	CHECK(list.currentIndex() == 1);
	list.setCurrentIndex(3);
	CHECK(value->value() == 3);
	CHECK(value->value() == 3);   // no feedback loop, and no duplicate signal requirement
}

TEST_CASE("A text field two-way binds its buffer", "[gui][binding][twoway][text]")
{
	auto value = std::make_shared<BindingValue<std::string>>("from source");
	TextInput input;
	input.bindText(value);
	CHECK(input.text() == "from source");

	value->set("from value");
	CHECK(input.text() == "from value");
	input.setText("from widget");
	CHECK(value->value() == "from widget");

	// Clearing the binding leaves both sides independent.
	input.bindText(nullptr);
	value->set("after detach");
	CHECK(input.text() == "from widget");
}

TEST_CASE("A combo box two-way binds its committed row", "[gui][binding][twoway][combo]")
{
	auto value = std::make_shared<BindingValue<int>>(1);
	ComboBox combo({ "zero", "one", "two" });
	combo.bindCurrentIndex(value);
	CHECK(combo.currentIndex() == 1);

	value->set(2);
	CHECK(combo.currentIndex() == 2);
	combo.setCurrentIndex(0);
	CHECK(value->value() == 0);
}

TEST_CASE("A generic two-way binding can attach an exact widget signal", "[gui][binding][twoway]")
{
	auto value = std::make_shared<BindingValue<int>>(4);
	int widgetValue = 0;
	Elv::Util::Signal<int> widgetSignal;
	TwoWayBinding<int> binding(value, [&widgetValue] { return widgetValue; },
		[&widgetValue](const int& next) { widgetValue = next; });
	CHECK(widgetValue == 4);
	binding.attach(widgetSignal);

	widgetValue = 7;
	widgetSignal.emit(7);
	CHECK(value->value() == 7);
	value->set(9);
	CHECK(widgetValue == 9);
}
