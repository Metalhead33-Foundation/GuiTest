#ifndef SPHINPUTSCRIPT_HPP
#define SPHINPUTSCRIPT_HPP
/**
 * @file SphInputScript.hpp
 * @brief A text script that drives a window: keys, text, pointer, resize, waits and close.
 *
 * A backend can be tested by a unit test that synthesizes server events, but a *host* - a demo, a
 * tutorial, a recorded session, a regression harness - wants to say "press the physical W key,
 * type this, click there, resize, close" without writing C++ against five platforms. That is what
 * this file is: one grammar, one parser, and one replay loop that only needs an `Sph::Window`.
 *
 * @code
 * # a comment; blank lines are ignored
 * resize 640 480
 * key w down            # the physical W position, whatever the layout types there
 * key w up
 * text "hello, world"   # committed text, as an editor would receive it
 * move 100 120
 * click left
 * wheel 0 1
 * touch down 0 100 120 0.5
 * gamepad button a down
 * gamepad axis lx -0.5
 * gesture pinch 100 120 1.5
 * wait 16
 * close
 * @endcode
 *
 * @section sph_input_script_honesty What the script does and does not prove
 *
 * A replayed script goes through `Sph::Window::injectEvent`, which is *post-translation*: it proves
 * what a host does with an event and that the whole stack above the window agrees, and it costs
 * no display. It does not prove that a backend translates a real server event - that is what the
 * backend tests with real input are for. Keeping the two apart is why a script can run on a build
 * machine at all.
 *
 * @section sph_input_script_errors Errors are the line's
 *
 * Parsing is strict: an unknown command, a missing argument, an unterminated string or a key name
 * this layer does not know all throw `std::invalid_argument` naming the line number. A demo that
 * silently skipped half its instructions would be worse than one that refused to start.
 */
#include <Sepha/SephaLib.hpp>
#include <Sepha/SphWindow.hpp>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Sph {

/** @brief One thing a script asks for, in the order it asks for it. */
struct InputStep {
	/** @brief What this step does; it selects the payload below. */
	enum class Kind : std::uint8_t {
		Event,      /**< Inject @ref event through @ref Window::injectEvent. */
		Wait,       /**< Block for @ref milliseconds through @ref Window::waitForEvents. */
		Resize,     /**< Ask the window for @ref size. */
		MoveWindow, /**< Ask the window for @ref position. */
		Close       /**< Request the application-side close. */
	};

	/** @brief Which payload is meaningful. */
	Kind kind = Kind::Wait;
	/** @brief The event to inject, valid for @ref Kind::Event. */
	Event event;
	/** @brief How long to wait in milliseconds, valid for @ref Kind::Wait. */
	int milliseconds = 0;
	/** @brief Client size to request, valid for @ref Kind::Resize. */
	Extent size {};
	/** @brief Screen position to request, valid for @ref Kind::MoveWindow. */
	Position position {};
};

/**
 * @brief A parsed script, ready to replay.
 *
 * Parsing is separate from replay so a test can assert on the steps without a window, and so a
 * host can parse once (at load) and replay many times.
 */
class MH_SEPHA_API InputScript
{
public:
	/**
	 * @brief Parses @p text.
	 * @param text The script; see the grammar in this file's documentation.
	 * @return The steps, in order.
	 * @throws std::invalid_argument When a line cannot be understood; the message names the line.
	 */
	static InputScript parse(std::string_view text);

	/** @brief The steps this script asks for. */
	const std::vector<InputStep>& steps() const noexcept { return steps_; }

	/**
	 * @brief Replays the script into @p window.
	 * @param window Window to drive; every step goes through its public interface.
	 */
	void play(Window& window) const;

private:
	/** @brief The parsed steps, in script order. */
	std::vector<InputStep> steps_;
};

}
#endif // SPHINPUTSCRIPT_HPP
