/**
 * @file GuiDragDropTests.cpp
 * @brief `DragDropManager`: hover lifecycle, deterministic effects, drops and refusal.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteDragDrop.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief A widget that records the drag hooks and answers with the configured masks. */
class DropWidget : public Widget {
public:
	DropEffects enterEffects = static_cast<DropEffects>(DropEffect::Copy);
	DropEffects overEffects = static_cast<DropEffects>(DropEffect::Copy);
	DropEffects dropResult = static_cast<DropEffects>(DropEffect::Copy);
	int enterCalls = 0;
	int overCalls = 0;
	int leaveCalls = 0;
	int dropCalls = 0;
	glm::fvec2 lastPoint { 0.0f };

	DropEffects dragEnter(const DataObject&, const glm::fvec2& point) override
	{
		++enterCalls;
		lastPoint = point;
		return enterEffects;
	}
	DropEffects dragOver(const DataObject&, const glm::fvec2& point) override
	{
		++overCalls;
		lastPoint = point;
		return overEffects;
	}
	void dragLeave() override { ++leaveCalls; }
	DropEffects drop(const DataObject&, const glm::fvec2& point) override
	{
		++dropCalls;
		lastPoint = point;
		return dropResult;
	}

	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	void render(GuiRenderer&) override {}
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

protected:
	void timedUpdate(float) override {}
};

/** @brief A payload holding @p text as plain text. */
DataObject payload(std::string_view text)
{
	DataObject object;
	object.setText(text);
	return object;
}

} // namespace

TEST_CASE("A drag session enters, hovers and leaves targets deterministically", "[gui][dragdrop]")
{
	DragDropManager manager;
	DropWidget source;
	DropWidget first;
	DropWidget second;
	first.enterEffects = static_cast<DropEffects>(DropEffect::Move);
	first.overEffects = static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move);

	CHECK_FALSE(manager.beginDrag(source, payload("x"), 0));
	CHECK_FALSE(manager.isDragging());
	CHECK(manager.drop(&first, glm::fvec2(0.0f)) == 0);

	CHECK(manager.beginDrag(source, payload("x"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	CHECK(manager.isDragging());
	CHECK(manager.dragSource() == &source);
	CHECK(manager.allowedEffects()
		== static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move));
	CHECK(manager.hotspot() == glm::fvec2(0.0f));
	manager.setHotspot(glm::fvec2(2.0f, 3.0f));
	CHECK(manager.hotspot() == glm::fvec2(2.0f, 3.0f));
	std::string text;
	REQUIRE(manager.data().text(DataFormats::Text, &text));
	CHECK(text == "x");

	// A second session cannot start over the first one.
	CHECK_FALSE(manager.beginDrag(source, payload("y"),
		static_cast<DropEffects>(DropEffect::Copy)));
	CHECK(manager.data().text(DataFormats::Text, &text));
	CHECK(text == "x");

	std::vector<std::pair<Widget*, DropEffects>> hovers;
	manager.hoverChanged.connect([&hovers](Widget* target, DropEffects effect) {
		hovers.emplace_back(target, effect);
	});

	// Entering a target: the source allows Copy|Move, the target accepts Move -> Move.
	CHECK(manager.dragMove(&first, glm::fvec2(5.0f, 6.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(first.enterCalls == 1);
	CHECK(first.overCalls == 0);
	CHECK(first.lastPoint == glm::fvec2(5.0f, 6.0f));
	CHECK(manager.hoverTarget() == &first);
	CHECK(manager.hoverEffect() == static_cast<DropEffects>(DropEffect::Move));
	REQUIRE(hovers.size() == 1);
	CHECK(hovers[0].first == &first);
	CHECK(hovers[0].second == static_cast<DropEffects>(DropEffect::Move));

	// The same target gets dragOver, not another enter; the new mask raises the effect to Copy.
	CHECK(manager.dragMove(&first, glm::fvec2(7.0f, 8.0f))
		== static_cast<DropEffects>(DropEffect::Copy));
	CHECK(first.enterCalls == 1);
	CHECK(first.overCalls == 1);
	CHECK(first.lastPoint == glm::fvec2(7.0f, 8.0f));
	REQUIRE(hovers.size() == 2);
	CHECK(hovers[1].second == static_cast<DropEffects>(DropEffect::Copy));

	// Moving to another target leaves the first exactly once.
	second.enterEffects = static_cast<DropEffects>(DropEffect::Link);
	CHECK(manager.dragMove(&second, glm::fvec2(0.0f)) == 0);
	CHECK(first.leaveCalls == 1);
	CHECK(second.enterCalls == 1);
	CHECK(manager.hoverTarget() == &second);
	CHECK(manager.hoverEffect() == 0);
	REQUIRE(hovers.size() == 3);
	CHECK(hovers[2].first == &second);
	CHECK(hovers[2].second == 0);

	// A proposed effect that survives picks that effect instead of the priority order.
	manager.setProposedEffect(static_cast<DropEffects>(DropEffect::Move));
	CHECK(manager.dragMove(&first, glm::fvec2(0.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(second.leaveCalls == 1);
	CHECK(first.enterCalls == 2);

	// Leaving the widget tree: no target, no effect.
	CHECK(manager.dragMove(nullptr, glm::fvec2(0.0f)) == 0);
	CHECK(first.leaveCalls == 2);
	CHECK(manager.hoverTarget() == nullptr);
	CHECK(manager.hoverEffect() == 0);
	const std::size_t hoverEvents = hovers.size();
	CHECK(manager.dragMove(nullptr, glm::fvec2(0.0f)) == 0);
	CHECK(hovers.size() == hoverEvents);

	int cancelled = 0;
	manager.cancelled.connect([&cancelled] { ++cancelled; });
	manager.cancel();
	CHECK(cancelled == 1);
	CHECK_FALSE(manager.isDragging());
	// After the session ended, moving or dropping does nothing.
	CHECK(manager.dragMove(&first, glm::fvec2(0.0f)) == 0);
	CHECK(manager.drop(&first, glm::fvec2(0.0f)) == 0);
	CHECK(cancelled == 1);
	CHECK(hovers.size() == hoverEvents);
}

TEST_CASE("A drop reports the performed effect and a refusal cancels", "[gui][dragdrop]")
{
	DragDropManager manager;
	DropWidget source;
	DropWidget target;

	int droppedCount = 0;
	Widget* droppedTarget = nullptr;
	DropEffects droppedEffect = 0;
	std::string droppedText;
	manager.dropped.connect([&](Widget* widget, const DataObject& data, DropEffects effect) {
		++droppedCount;
		droppedTarget = widget;
		droppedEffect = effect;
		data.text(DataFormats::Text, &droppedText);
	});
	int cancelledCount = 0;
	manager.cancelled.connect([&cancelledCount] { ++cancelledCount; });

	// Idle drop: nothing happens and nothing is emitted.
	CHECK(manager.drop(&target, glm::fvec2(0.0f)) == 0);
	CHECK(cancelledCount == 0);
	CHECK(target.dropCalls == 0);

	// The target accepts only Move; the source allows Copy|Move -> hover Move.
	CHECK(manager.beginDrag(source, payload("dragged"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	target.enterEffects = static_cast<DropEffects>(DropEffect::Move);
	target.dropResult = static_cast<DropEffects>(DropEffect::Move);
	CHECK(manager.drop(&target, glm::fvec2(4.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(target.enterCalls == 1);
	CHECK(target.dropCalls == 1);
	CHECK(target.lastPoint == glm::fvec2(4.0f));
	// A successful drop replaces the hover: no dragLeave, no cancel.
	CHECK(target.leaveCalls == 0);
	CHECK(cancelledCount == 0);
	CHECK(droppedCount == 1);
	CHECK(droppedTarget == &target);
	CHECK(droppedEffect == static_cast<DropEffects>(DropEffect::Move));
	CHECK(droppedText == "dragged");
	CHECK_FALSE(manager.isDragging());
	CHECK(manager.hoverTarget() == nullptr);

	// A target that performs nothing refuses: dragLeave and cancelled, no dropped.
	CHECK(manager.beginDrag(source, payload("second"),
		static_cast<DropEffects>(DropEffect::Copy)));
	target.enterEffects = static_cast<DropEffects>(DropEffect::Copy);
	target.overEffects = static_cast<DropEffects>(DropEffect::Copy);
	target.dropResult = 0;
	CHECK(manager.drop(&target, glm::fvec2(0.0f)) == 0);
	CHECK(target.dropCalls == 2);
	CHECK(target.leaveCalls == 1);
	CHECK(cancelledCount == 1);
	CHECK(droppedCount == 1);
	CHECK_FALSE(manager.isDragging());

	// The performed effect is clamped to the hover effect: claiming Copy while only Move was
	// negotiated performs nothing, and claiming both performs the negotiated one.
	CHECK(manager.beginDrag(source, payload("third"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	target.enterEffects = static_cast<DropEffects>(DropEffect::Move);
	target.overEffects = static_cast<DropEffects>(DropEffect::Move);
	target.dropResult = static_cast<DropEffects>(DropEffect::Copy);
	CHECK(manager.drop(&target, glm::fvec2(0.0f)) == 0);
	CHECK(cancelledCount == 2);
	CHECK(droppedCount == 1);

	CHECK(manager.beginDrag(source, payload("fourth"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	target.enterEffects = static_cast<DropEffects>(DropEffect::Move);
	target.overEffects = static_cast<DropEffects>(DropEffect::Move);
	target.dropResult = static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move);
	CHECK(manager.drop(&target, glm::fvec2(0.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(droppedCount == 2);
	CHECK(droppedEffect == static_cast<DropEffects>(DropEffect::Move));
	CHECK(droppedText == "fourth");

	// A target that refuses at hover (enter returns zero) ends the drop as a cancellation.
	CHECK(manager.beginDrag(source, payload("fifth"),
		static_cast<DropEffects>(DropEffect::Copy)));
	target.enterEffects = 0;
	target.overEffects = 0;
	CHECK(manager.drop(&target, glm::fvec2(0.0f)) == 0);
	CHECK(cancelledCount == 3);
	CHECK(droppedCount == 2);
}

TEST_CASE("TextInput accepts a plain-text drop and refuses when read-only", "[gui][dragdrop]")
{
	DragDropManager manager;
	DropWidget source;
	TextInput field;
	field.setText("hello world");
	field.setSelection(6, 5);

	CHECK(manager.beginDrag(source, payload("there"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	// Text is accepted as Copy or Move; with no proposal Copy wins the intersection.
	CHECK(manager.dragMove(&field, glm::fvec2(0.0f))
		== static_cast<DropEffects>(DropEffect::Copy));
	CHECK(manager.hoverTarget() == &field);
	CHECK(manager.dragMove(nullptr, glm::fvec2(0.0f)) == 0);
	manager.cancel();

	// With a proposal of Move the drop reports Move; the insert is a normal, undoable edit.
	CHECK(manager.beginDrag(source, payload("there"),
		static_cast<DropEffects>(DropEffect::Copy | DropEffect::Move)));
	manager.setProposedEffect(static_cast<DropEffects>(DropEffect::Move));
	CHECK(manager.dragMove(&field, glm::fvec2(0.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(manager.drop(&field, glm::fvec2(0.0f))
		== static_cast<DropEffects>(DropEffect::Move));
	CHECK(field.text() == "hello there");
	CHECK(field.caret() == 11);
	field.undo();
	CHECK(field.text() == "hello world");

	// A payload with no plain-text entry is refused at hover and at drop.
	DataObject rich;
	rich.addText(DataFormats::Mml, "<b>rich</b>");
	CHECK(manager.beginDrag(source, rich, static_cast<DropEffects>(DropEffect::Copy)));
	CHECK(manager.dragMove(&field, glm::fvec2(0.0f)) == 0);
	CHECK(manager.drop(&field, glm::fvec2(0.0f)) == 0);
	CHECK(field.text() == "hello world");

	// A read-only field refuses the drag outright.
	field.setReadOnly(true);
	CHECK(manager.beginDrag(source, payload("nope"), static_cast<DropEffects>(DropEffect::Copy)));
	CHECK(manager.dragMove(&field, glm::fvec2(0.0f)) == 0);
	CHECK(manager.drop(&field, glm::fvec2(0.0f)) == 0);
	CHECK(field.text() == "hello world");
}
