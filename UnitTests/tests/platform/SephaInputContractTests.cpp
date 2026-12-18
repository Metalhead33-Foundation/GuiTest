/**
 * @file SephaInputContractTests.cpp
 * @brief Input contracts: composition cursor, language tag, drag-and-drop payloads and scripts.
 */
#include <catch2/catch_test_macros.hpp>
#include <Sepha/Platform/SphNullWindow.hpp>
#include <Sepha/SphInputScript.hpp>
#include <Sepha/SphWindow.hpp>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

/** @brief A null window with a small descriptor. */
Sph::NullWindow makeWindow()
{
	Sph::WindowDescriptor descriptor;
	descriptor.size = Sph::Extent { 320, 240 };
	return Sph::NullWindow(descriptor);
}

} // namespace

TEST_CASE("The input script replays composition cursor, drag events and language changes",
	"[sepha][input]")
{
	Sph::NullWindow window = makeWindow();
	const Sph::InputScript script = Sph::InputScript::parse(
		"textediting \"pre\" 2\n"
		"dragenter 10 20 copy+move move\n"
		"dragover 11 21 move\n"
		"dragleave\n"
		"drop 12 22 copy+move copy\n"
		"language \"hu-HU\"\n");
	script.play(window);

	Sph::Event event;
	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::TextEditing);
	CHECK(std::string_view(event.textEditing.text, event.textEditing.length) == "pre");
	CHECK(event.textEditing.cursor == 2);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::DragEnter);
	CHECK(event.drag.x == 10);
	CHECK(event.drag.y == 20);
	CHECK(event.drag.allowed == (Sph::DragDropEffect::Copy | Sph::DragDropEffect::Move));
	CHECK(event.drag.proposed == static_cast<Sph::DragDropEffects>(Sph::DragDropEffect::Move));

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::DragOver);
	CHECK(event.drag.x == 11);
	CHECK(event.drag.allowed == static_cast<Sph::DragDropEffects>(Sph::DragDropEffect::Move));
	CHECK(event.drag.proposed == 0);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::DragLeave);

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Drop);
	CHECK(event.drag.x == 12);
	CHECK(event.drag.y == 22);
	CHECK(event.drag.allowed == (Sph::DragDropEffect::Copy | Sph::DragDropEffect::Move));
	CHECK(event.drag.proposed == static_cast<Sph::DragDropEffects>(Sph::DragDropEffect::Copy));

	REQUIRE(window.pollEvent(event));
	CHECK(event.kind == Sph::EventKind::Window);
	CHECK(event.window.kind == Sph::WindowEventKind::InputLanguageChanged);
	CHECK(std::string_view(event.window.language.language, event.window.language.length)
		== "hu-HU");
	CHECK_FALSE(window.pollEvent(event));
}

TEST_CASE("Invalid drag or language script lines name their line", "[sepha][input]")
{
	try {
		Sph::InputScript::parse("dragover 0 0 copy\nbogus\n");
		FAIL("the parser accepted an unknown command");
	} catch (const std::invalid_argument& error) {
		CHECK(std::string_view(error.what()).find("line 2") != std::string_view::npos);
	}
	try {
		Sph::InputScript::parse("dragenter 0 0 sidestep\n");
		FAIL("the parser accepted an unknown drag effect");
	} catch (const std::invalid_argument& error) {
		CHECK(std::string_view(error.what()).find("line 1") != std::string_view::npos);
	}
	try {
		Sph::InputScript::parse("language \"0123456789abcdefgh\"\n");
		FAIL("the parser accepted nobody's language tag");
		(void)Sph::maxLanguageBytes;
	} catch (const std::invalid_argument& error) {
		CHECK(std::string_view(error.what()).find("line 1") != std::string_view::npos);
	}
}

TEST_CASE("The null window records the composition cursor and input language", "[sepha][input]")
{
	Sph::NullWindow window = makeWindow();
	CHECK(window.inputLanguage() == "en-US");
	CHECK(window.textInputCursor().x == 0);
	CHECK(window.textInputCursor().y == 0);
	CHECK(window.textInputCursor().height == 0);

	Sph::TextInputCursor cursor;
	cursor.x = 4;
	cursor.y = 5;
	cursor.height = 18;
	window.setTextInputCursor(cursor);
	CHECK(window.textInputCursor().x == 4);
	CHECK(window.textInputCursor().y == 5);
	CHECK(window.textInputCursor().height == 18);

	window.setInputLanguage("zh-Hans-CN");
	CHECK(window.inputLanguage() == "zh-Hans-CN");

	CHECK(std::string(Sph::dragDropEffectName(Sph::DragDropEffect::Copy)) == "copy");
	CHECK(std::string(Sph::dragDropEffectName(Sph::DragDropEffect::Move)) == "move");
	CHECK(std::string(Sph::dragDropEffectName(Sph::DragDropEffect::Link)) == "link");
	CHECK(std::string(Sph::dragDropEffectName(Sph::DragDropEffect::None)) == "none");
	Sph::DragDropEffect effect = Sph::DragDropEffect::None;
	CHECK(Sph::parseDragDropEffect("link", effect));
	CHECK(effect == Sph::DragDropEffect::Link);
	CHECK_FALSE(Sph::parseDragDropEffect("bounce", effect));
	CHECK(effect == Sph::DragDropEffect::None);
	const Sph::DragDropEffects mask = Sph::DragDropEffect::Copy | Sph::DragDropEffect::Link;
	CHECK(Sph::hasDragDropEffect(mask, Sph::DragDropEffect::Copy));
	CHECK_FALSE(Sph::hasDragDropEffect(mask, Sph::DragDropEffect::Move));
}

TEST_CASE("The null window records owner and modal flags", "[sepha][modality]")
{
	Sph::NullWindow owner = makeWindow();
	Sph::NullWindow dialog = makeWindow();
	CHECK(dialog.owner() == nullptr);
	CHECK_FALSE(dialog.isModal());

	dialog.setOwner(&owner);
	CHECK(dialog.owner() == &owner);
	dialog.setModal(true);
	CHECK(dialog.isModal());
	dialog.setModal(false);
	CHECK_FALSE(dialog.isModal());
	dialog.setOwner(nullptr);
	CHECK(dialog.owner() == nullptr);

	// The base contract defaults are the honest "cannot tell" answers for a backend that ignores
	// the optional hints; the null window is the one that records them.
	Sph::Window* base = &dialog;
	CHECK(base->owner() == nullptr);
	CHECK_FALSE(base->isModal());
}
