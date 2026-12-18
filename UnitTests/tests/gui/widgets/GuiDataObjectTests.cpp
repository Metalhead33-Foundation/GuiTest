/**
 * @file GuiDataObjectTests.cpp
 * @brief `DataObject`, drop-effect negotiation and the multi-format clipboard through `TextInput`.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

} // namespace

TEST_CASE("A data object keeps formats in order and picks the best offered one", "[gui][data]")
{
	DataObject object;
	CHECK(object.empty());
	CHECK(object.formats().empty());
	CHECK(object.bytes(DataFormats::Text) == nullptr);
	CHECK_FALSE(object.hasFormat(DataFormats::Text));
	CHECK_FALSE(object.bestFormat({ DataFormats::Text }).has_value());
	CHECK_FALSE(object.bestFormat({}).has_value());

	object.setText("hello");
	CHECK_FALSE(object.empty());
	CHECK(object.hasFormat(DataFormats::Text));
	CHECK(object.formats() == std::vector<std::string> { std::string(DataFormats::Text) });
	std::string text;
	CHECK(object.text(DataFormats::Text, &text));
	CHECK(text == "hello");
	REQUIRE(object.bytes(DataFormats::Text) != nullptr);
	CHECK(object.bytes(DataFormats::Text)->size() == 5);

	object.addText(DataFormats::Mml, "<b>hello</b>");
	object.addBytes(DataFormats::ImagePng, { std::byte { 1 }, std::byte { 2 }, std::byte { 3 } });
	CHECK(object.formats() == std::vector<std::string> { std::string(DataFormats::Text),
		std::string(DataFormats::Mml), std::string(DataFormats::ImagePng) });

	// Replacing an existing format keeps its slot in the offered order.
	object.addText(DataFormats::Text, "world");
	CHECK(object.formats().size() == 3);
	CHECK(object.formats()[0] == DataFormats::Text);
	CHECK(object.text(DataFormats::Text, &text));
	CHECK(text == "world");

	// The caller's preference order decides, not the object's insertion order.
	CHECK(object.bestFormat({ DataFormats::Mml, DataFormats::Text }) == DataFormats::Mml);
	CHECK(object.bestFormat({ DataFormats::ImagePng, DataFormats::Mml }) == DataFormats::ImagePng);
	CHECK(object.bestFormat({ DataFormats::Text }) == DataFormats::Text);
	CHECK_FALSE(object.bestFormat({ "application/x-unknown" }).has_value());
	// An empty preference list falls back to the first offered format.
	CHECK(object.bestFormat({}) == DataFormats::Text);

	std::string missing;
	CHECK_FALSE(object.text(std::string(DataFormats::Mml) + "-x", &missing));
	CHECK(object.text(DataFormats::Mml, &text));
	CHECK(text == "<b>hello</b>");
}

TEST_CASE("Drop effects parse and choose deterministically", "[gui][data]")
{
	CHECK(std::string(dropEffectName(DropEffect::None)) == "none");
	CHECK(std::string(dropEffectName(DropEffect::Copy)) == "copy");
	CHECK(std::string(dropEffectName(DropEffect::Move)) == "move");
	CHECK(std::string(dropEffectName(DropEffect::Link)) == "link");

	DropEffect parsed = DropEffect::None;
	CHECK(parseDropEffect("copy", parsed));
	CHECK(parsed == DropEffect::Copy);
	CHECK(parseDropEffect("move", parsed));
	CHECK(parsed == DropEffect::Move);
	CHECK(parseDropEffect("link", parsed));
	CHECK(parsed == DropEffect::Link);
	CHECK_FALSE(parseDropEffect("paste", parsed));
	CHECK(parsed == DropEffect::None);

	const DropEffects all = static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)
		| DropEffect::Link;
	CHECK(hasDropEffect(all, DropEffect::Copy));
	CHECK(hasDropEffect(all, DropEffect::Link));
	CHECK_FALSE(hasDropEffect(static_cast<DropEffects>(DropEffect::Copy), DropEffect::Move));

	// Only what both sides allow survives.
	CHECK(chooseDropEffect(all, static_cast<DropEffects>(DropEffect::Move), 0)
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(chooseDropEffect(static_cast<DropEffects>(DropEffect::Copy),
		static_cast<DropEffects>(DropEffect::Move), 0) == 0);
	// A proposal that survives wins, even when it is not the highest priority.
	CHECK(chooseDropEffect(all, all, static_cast<DropEffects>(DropEffect::Link))
		== static_cast<DropEffects>(DropEffect::Link));
	CHECK(chooseDropEffect(all, all, static_cast<DropEffects>(DropEffect::Move | DropEffect::Link))
		== static_cast<DropEffects>(DropEffect::Move));
	// A proposal that does not survive falls back to Copy > Move > Link.
	CHECK(chooseDropEffect(all, static_cast<DropEffects>(DropEffect::Move | DropEffect::Link),
		static_cast<DropEffects>(DropEffect::Copy)) == static_cast<DropEffects>(DropEffect::Move));
	CHECK(chooseDropEffect(all, all, 0) == static_cast<DropEffects>(DropEffect::Copy));
}

TEST_CASE("TextInput copies and pastes through a multi-format clipboard", "[gui][data]")
{
	TextInput field;
	DataObject clipboard;
	Clipboard service;
	service.read = [&clipboard] { return clipboard; };
	service.write = [&clipboard](const DataObject& object) { clipboard = object; };
	field.setClipboard(service);
	CHECK(field.clipboard().canRead());
	CHECK(field.clipboard().canWrite());

	field.setText("hello world");
	field.setSelection(6, 5);
	field.copySelection();
	CHECK(clipboard.hasFormat(DataFormats::Text));
	std::string copied;
	REQUIRE(clipboard.text(DataFormats::Text, &copied));
	CHECK(copied == "world");

	// A multi-format clipboard passes its plain text to the field and ignores the rest.
	clipboard = DataObject {};
	clipboard.addText(DataFormats::Mml, "<m>rich</m>");
	clipboard.addText(DataFormats::Text, "plain");
	clipboard.addBytes(DataFormats::ImagePng, { std::byte { 9 } });
	field.setSelection(6, 5);
	field.pasteFromClipboard();
	CHECK(field.text() == "hello plain");
	CHECK(field.caret() == 11);

	// A clipboard that offers no plain-text format leaves the field alone.
	clipboard = DataObject {};
	clipboard.addText(DataFormats::Mml, "<m>only</m>");
	field.selectAll();
	field.pasteFromClipboard();
	CHECK(field.text() == "hello plain");

	// Cut writes before deleting.
	clipboard = DataObject {};
	field.setText("abc");
	field.selectAll();
	field.cutSelection();
	REQUIRE(clipboard.text(DataFormats::Text, &copied));
	CHECK(copied == "abc");
	CHECK(field.text().empty());

	// The legacy text pair is wrapped in a Text data object, in both directions.
	std::string legacyClipboard = "pasted";
	field.setClipboard([&legacyClipboard] { return legacyClipboard; },
		[&legacyClipboard](std::string_view text) { legacyClipboard.assign(text); });
	field.setText("xy");
	field.selectAll();
	field.copySelection();
	CHECK(legacyClipboard == "xy");
	field.setText("zz");
	field.selectAll();
	legacyClipboard = "pasted";
	field.pasteFromClipboard();
	CHECK(field.text() == "pasted");

	// An empty service accepts nothing: copy, cut and paste are all no-ops.
	field.setClipboard(Clipboard {});
	field.setText("keep");
	field.selectAll();
	field.copySelection();
	field.cutSelection();
	field.pasteFromClipboard();
	CHECK(field.text() == "keep");
}
