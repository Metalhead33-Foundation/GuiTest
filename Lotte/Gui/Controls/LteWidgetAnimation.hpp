#ifndef LTEWIDGETANIMATION_HPP
#define LTEWIDGETANIMATION_HPP
/**
 * @file LteWidgetAnimation.hpp
 * @brief A state graph that drives several labels and arbitrary callbacks together.
 *
 * `LabelAnimationGraph` owns one label's frames. A scene-level sequence - a character made of
 * several labels, a HUD that highlights three widgets at once - needs one clock and one state for
 * all of them. This graph supplies that: each state names a clip per label (installed on that
 * label's own `LabelAnimationGraph`) and can run callbacks; transitions are predicates, exactly the
 * vocabulary the label-local graph already uses.
 *
 * A graph does not own the widgets. A `LabelTrack` holds a weak pointer, so a destroyed label is
 * simply skipped; the callbacks are the escape hatch for a target that is not a label.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One label driven by a widget animation state. */
struct WidgetAnimationLabelTrack {
	/** @brief The label; a weak pointer keeps the graph from owning the widget. */
	std::weak_ptr<Label> label;
	/** @brief The state to select on the label's own animation graph. */
	std::string clip;
};

/**
 * @brief A named state of the multi-widget graph.
 *
 * `seconds` is the minimum time before an `onFinish` transition is considered; zero means
 * "predicate-driven only". `loop` resets the clock when a non-looping state reaches its duration
 * instead of stopping the graph.
 */
struct WidgetAnimationState {
	/** @brief State name. */
	std::string name;
	/** @brief Labels and clips entered with this state. */
	std::vector<WidgetAnimationLabelTrack> labels;
	/** @brief Callbacks run on state entry. */
	std::vector<std::function<void()>> enter;
	/** @brief Minimum time in the state, in seconds; zero means predicate-driven. */
	float seconds = 0.0f;
	/** @brief True to restart the clock instead of stopping after @ref seconds. */
	bool loop = false;
};

/** @brief A graph that coordinates several labels and callbacks. */
class MH_LOTTE_API WidgetAnimationGraph {
public:
	/** @brief One directed transition. */
	struct Transition {
		std::string from;
		std::string to;
		std::function<bool()> when;
		bool onFinish = false;
	};

	/** @brief Creates an empty graph. */
	WidgetAnimationGraph() = default;

	/** @brief Adds or replaces a state. */
	void addState(WidgetAnimationState state);
	/** @brief Adds a transition to the end of the evaluation order. */
	void addTransition(std::string from, std::string to, std::function<bool()> when,
					   bool onFinish = false);
	/** @brief Removes every state and transition, stopping playback. */
	void clear();

	/** @brief True when @p name exists. */
	bool hasState(std::string_view name) const;
	/** @brief The current state name, or empty before the first selection. */
	const std::string& currentState() const noexcept { return currentName; }
	/** @brief Selects @p name, resets the clock and enters its tracks; false for an unknown state. */
	bool setState(std::string_view name);
	/** @brief Starts or resumes the clock. */
	void play();
	/** @brief Pauses the clock. */
	void pause() noexcept { running = false; }
	/** @brief Stops and clears the clock; the current state stays selected. */
	void stop() noexcept;
	/** @brief True while the clock advances. */
	bool playing() const noexcept { return running; }
	/** @brief Seconds spent in the current state. */
	float elapsed() const noexcept { return clock; }
	/** @brief Advances the graph and evaluates transitions. */
	void advance(float deltaSeconds);

	/** @brief Emitted after a state was entered. */
	Elv::Util::Signal<std::string> stateChanged;
	/** @brief Emitted when a timed state reached its duration. */
	Elv::Util::Signal<std::string> stateFinished;

private:
	/** @brief Applies the first matching transition of the requested kind. */
	bool transition(bool onFinish);
	/** @brief Enters @p state's labels and callbacks. */
	void enter(const WidgetAnimationState& state);

	/** @brief States by name. */
	std::unordered_map<std::string, WidgetAnimationState> states;
	/** @brief Transitions in insertion order. */
	std::vector<Transition> transitions;
	/** @brief Current state name. */
	std::string currentName;
	/** @brief Time spent in the current state. */
	float clock = 0.0f;
	/** @brief True while the clock advances. */
	bool running = false;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEWIDGETANIMATION_HPP
