/**
 * @file GuiFormHostTests.cpp
 * @brief `UiDispatcher`, `MessageFilterChain` and `FormHost`'s modal loop.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteFormHost.hpp>
#include <Lotte/Gui/Core/LteLayoutPanel.hpp>
#include <Lotte/Gui/Core/LteMessageFilter.hpp>
#include <Lotte/Gui/Core/LteUiDispatcher.hpp>
#include <glm/glm.hpp>
#include <atomic>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Builds a key press. */
KeyEvent key(KeyCode code)
{
	KeyEvent event;
	event.code = code;
	return event;
}

} // namespace

TEST_CASE("The UI dispatcher runs posted work in order and survives a throwing task",
	"[gui][dispatch]")
{
	UiDispatcher dispatcher;
	CHECK(dispatcher.pending() == 0);
	CHECK(dispatcher.drain() == 0);
	CHECK(dispatcher.ownerThread() == std::thread::id {});
	CHECK(dispatcher.isOwnerThread());

	std::vector<int> order;
	dispatcher.post([&order] { order.push_back(1); });
	dispatcher.post([&order, &dispatcher] {
		order.push_back(2);
		dispatcher.post([&order] { order.push_back(3); });
	});
	CHECK(dispatcher.pending() == 2);
	// The task posted while draining runs in the same drain, after the queued ones.
	CHECK(dispatcher.drain() == 3);
	CHECK(order == std::vector<int> { 1, 2, 3 });
	CHECK(dispatcher.pending() == 0);

	// A throwing task reaches the error handler and the drain carries on.
	std::vector<std::string> errors;
	dispatcher.setErrorHandler([&errors](std::exception_ptr error) {
		try {
			std::rethrow_exception(error);
		} catch (const std::runtime_error& caught) {
			errors.push_back(caught.what());
		}
	});
	bool afterThrow = false;
	dispatcher.post([] { throw std::runtime_error("boom"); });
	dispatcher.post([&afterThrow] { afterThrow = true; });
	CHECK(dispatcher.drain() == 2);
	CHECK(afterThrow);
	REQUIRE(errors.size() == 1);
	CHECK(errors[0] == "boom");

	// On the owner thread invoke runs inline and its exception reaches the caller directly.
	bool inlineRan = false;
	dispatcher.invoke([&inlineRan] { inlineRan = true; });
	CHECK(inlineRan);
	CHECK_THROWS_AS(dispatcher.invoke([] { throw std::runtime_error("inline"); }), std::runtime_error);
	dispatcher.setErrorHandler({});
}

TEST_CASE("invoke waits for the UI thread and carries the task's exception back",
	"[gui][dispatch]")
{
	UiDispatcher dispatcher;
	dispatcher.setOwnerThread(std::this_thread::get_id());
	std::atomic<bool> workerWasOwner { true };
	std::atomic<bool> ran { false };
	std::atomic<bool> rethrew { false };
	std::atomic<bool> done { false };
	std::thread worker([&] {
		workerWasOwner = dispatcher.isOwnerThread();
		dispatcher.invoke([&ran] { ran = true; });
		try {
			dispatcher.invoke([] { throw std::runtime_error("worker boom"); });
		} catch (const std::runtime_error& error) {
			rethrew = std::string_view(error.what()) == "worker boom";
		}
		done = true;
	});
	// The UI thread drains until the worker has been served (bounded so a bug cannot hang).
	for (int spin = 0; spin < 2'000'000 && !done; ++spin) {
		dispatcher.drain();
		std::this_thread::yield();
	}
	worker.join();
	CHECK(done);
	CHECK_FALSE(workerWasOwner);
	CHECK(ran);
	CHECK(rethrew);
}

TEST_CASE("Message filters run in order and a true consumes", "[gui][filter]")
{
	CHECK(std::string(messageKindName(MessageKind::PointerButton)) == "pointer-button");
	CHECK(std::string(messageKindName(MessageKind::DragOver)) == "drag-over");
	CHECK(std::string(messageKindName(MessageKind::Count)).empty());
	MessageKind kind = MessageKind::Close;
	CHECK(parseMessageKind("text-editing", kind));
	CHECK(kind == MessageKind::TextEditing);
	CHECK_FALSE(parseMessageKind("nothing", kind));
	CHECK(kind == MessageKind::Key);

	MessageFilterChain chain;
	std::vector<int> seen;
	const std::size_t first = chain.add([&seen](const HostMessage& message) {
		seen.push_back(1);
		return message.kind == MessageKind::Close;
	});
	const std::size_t ignored = chain.add({});
	CHECK(first == 1);
	CHECK(ignored == 0);
	const std::size_t second = chain.add([&seen](const HostMessage&) {
		seen.push_back(2);
		return false;
	});
	CHECK(second == 2);
	CHECK(chain.size() == 2);

	HostMessage keyMessage;
	keyMessage.kind = MessageKind::Key;
	keyMessage.key.code = KeyCode::Tab;
	keyMessage.text = "typed";
	keyMessage.position = glm::fvec2(3.0f, 4.0f);
	CHECK_FALSE(chain.filter(keyMessage));
	CHECK(seen == std::vector<int> { 1, 2 });

	// A consuming filter stops the chain before the later ones run.
	seen.clear();
	HostMessage closeMessage;
	closeMessage.kind = MessageKind::Close;
	CHECK(chain.filter(closeMessage));
	CHECK(seen == std::vector<int> { 1 });

	// Removing by id takes the filter out; removing twice is false.
	seen.clear();
	CHECK(chain.remove(first));
	CHECK_FALSE(chain.remove(first));
	CHECK(chain.size() == 1);
	CHECK_FALSE(chain.filter(keyMessage));
	CHECK(seen == std::vector<int> { 2 });

	// A filter that adds another during a call cannot change the running pass; the new filter
	// takes effect on the next message.
	std::size_t added = 0;
	chain.add([&chain, &added](const HostMessage&) {
		if (added == 0) {
			added = chain.add([](const HostMessage&) { return true; });
		}
		return false;
	});
	CHECK_FALSE(chain.filter(keyMessage));
	CHECK(added != 0);
	CHECK(chain.filter(keyMessage));

	chain.clear();
	CHECK(chain.size() == 0);
}

TEST_CASE("Modals own their subtree and block keys routed elsewhere", "[gui][modal]")
{
	auto page = std::make_shared<LayoutPanel>();
	page->setFlag(true, WidgetStateFlag::Enabled);
	page->setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto first = std::make_shared<TextInput>();
	auto second = std::make_shared<TextInput>();
	page->addChild(first);
	page->addChild(second);
	FocusRouter router;
	router.setRoots({ page.get() });

	FormHost host;
	CHECK_FALSE(host.hasModal());
	CHECK(host.topModal() == nullptr);
	CHECK(host.modalDepth() == 0);
	CHECK_FALSE(host.modalOwns(*first));
	CHECK_FALSE(host.isModal(*first));

	// With no modal the router routes as always.
	CHECK(router.setFocus(first.get()));
	CHECK(host.routeKey(key(KeyCode::Tab), router));
	CHECK(router.focused() == second.get());

	// A filter consumes the key before the router sees it.
	const std::size_t tabFilter = host.messageFilters().add([](const HostMessage& message) {
		return message.kind == MessageKind::Key && message.key.code == KeyCode::Tab;
	});
	CHECK(host.routeKey(key(KeyCode::Tab), router));
	CHECK(router.focused() == second.get());
	CHECK(host.messageFilters().remove(tabFilter));

	// A modal owns itself and its children; the page behind it does not receive keys.
	auto modalPanel = std::make_shared<LayoutPanel>();
	modalPanel->setFlag(true, WidgetStateFlag::Enabled);
	auto inner = std::make_shared<TextInput>();
	modalPanel->addChild(inner);
	page->addChild(modalPanel);
	CHECK(host.pushModal(*modalPanel));
	CHECK_FALSE(host.pushModal(*modalPanel));
	CHECK(host.hasModal());
	CHECK(host.modalDepth() == 1);
	CHECK(host.topModal() == modalPanel.get());
	CHECK(host.isModal(*modalPanel));
	CHECK(host.modalOwns(*modalPanel));
	CHECK(host.modalOwns(*inner));
	CHECK_FALSE(host.modalOwns(*second));
	CHECK(router.focused() == second.get());
	CHECK_FALSE(host.routeKey(key(KeyCode::Tab), router));
	CHECK(router.focused() == second.get());

	// Once the focus is inside the modal, consumed keys flow again.
	CHECK(router.setFocus(inner.get()));
	CHECK(host.routeKey(key(KeyCode::Enter), router));
	CHECK(router.focused() == inner.get());
	CHECK(host.routeKey(key(KeyCode::Tab), router));

	// Popping restores access; clearModals drops the whole stack.
	CHECK(host.popModal(*modalPanel));
	CHECK_FALSE(host.popModal(*modalPanel));
	CHECK_FALSE(host.hasModal());
	CHECK(host.pushModal(*modalPanel));
	host.clearModals();
	CHECK_FALSE(host.hasModal());
}

TEST_CASE("runModal pumps until the dialog closes and returns its result", "[gui][modal]")
{
	UiDispatcher dispatcher;
	FormHost host(&dispatcher);
	CHECK(host.dispatcher() == &dispatcher);

	Dialog dialog;
	dialog.setPosition(glm::fvec2(0.0f), glm::fvec2(240.0f, 160.0f));
	dialog.addButton("OK", Dialog::Accepted);
	dialog.addButton("Cancel", Dialog::Rejected);

	// A pumped button click closes the dialog and returns its result.
	int pumpCalls = 0;
	const int accepted = host.runModal(dialog, [&] {
		++pumpCalls;
		CHECK(host.hasModal());
		CHECK(host.modalDepth() == 1);
		CHECK(host.topModal() == &dialog);
		CHECK(host.modalOwns(dialog));
		CHECK(dialog.isOpen());
		dialog.button(0)->activate();
		return true;
	});
	CHECK(accepted == Dialog::Accepted);
	CHECK(pumpCalls == 1);
	CHECK_FALSE(host.hasModal());
	CHECK_FALSE(dialog.isOpen());

	// A dispatcher task closes the dialog during the loop's drain.
	const int rejected = host.runModal(dialog, [&] {
		if (pumpCalls == 1) {
			dispatcher.post([&dialog] { dialog.button(1)->activate(); });
		}
		++pumpCalls;
		return true;
	});
	CHECK(rejected == Dialog::Rejected);
	CHECK_FALSE(host.hasModal());
	CHECK(pumpCalls == 2);

	// A pump that cannot continue aborts the loop and closes the dialog.
	bool aborted = false;
	host.runModal(dialog, [&aborted] {
		aborted = true;
		return false;
	});
	CHECK(aborted);
	CHECK_FALSE(dialog.isOpen());
	CHECK_FALSE(host.hasModal());

	// A re-entrant runModal on a dialog that is already on the stack returns at once.
	CHECK(host.pushModal(dialog));
	CHECK(host.runModal(dialog, [] { return true; }) == dialog.lastResult());
	CHECK(host.modalDepth() == 1);
	CHECK(host.popModal(dialog));

	// Nested modals: the inner dialog runs its own loop inside the outer pump and the stack
	// unwinds one level at a time.
	Dialog inner;
	inner.addButton("Yes", Dialog::Accepted);
	int innerResult = -1;
	const int outerResult = host.runModal(dialog, [&] {
		if (innerResult == -1) {
			innerResult = host.runModal(inner, [&] {
				inner.button(0)->activate();
				return true;
			});
			CHECK(host.modalDepth() == 1);
			CHECK(host.topModal() == &dialog);
			dialog.button(0)->activate();
		}
		return true;
	});
	CHECK(innerResult == Dialog::Accepted);
	CHECK(outerResult == Dialog::Accepted);
	CHECK_FALSE(host.hasModal());
}
