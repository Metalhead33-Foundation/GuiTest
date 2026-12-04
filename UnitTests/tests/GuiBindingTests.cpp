/**
 * @file GuiBindingTests.cpp
 * @brief BindingList and CurrencyManager: change notification and cursor clamping.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/LteBinding.hpp>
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
