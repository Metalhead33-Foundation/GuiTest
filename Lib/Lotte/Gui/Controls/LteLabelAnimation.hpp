#ifndef LTELABELANIMATION_HPP
#define LTELABELANIMATION_HPP
/**
 * @file LteLabelAnimation.hpp
 * @brief A small branching frame graph for texture labels.
 *
 * A flat frame table covers a looping image; a branching one needs **states** and **transitions**.
 * This graph is deliberately data plus predicates: a state has frames, a per-frame duration and a
 * loop flag; a transition names two states and a predicate. Predicates are checked after a frame
 * step, so a host can branch on an input, a timer or any other host-owned condition without a
 * second animation system.
 *
 * @section lte_label_animation_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | atlas frames | `TextureCoordDuo` | a new frame descriptor |
 * | change notification | `Elv::Util::Signal` | an observer list |
 * | state lookup | `std::unordered_map<std::string, State>` | a linear scan per frame |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/**
 * @brief One named clip in a @ref Lotte::Gui::LabelAnimationGraph.
 *
 * The graph stores a copy of the state, so the caller may reuse its vectors after adding it.
 */
struct LabelAnimationState {
	/** @brief Stable state name. */
	std::string name;
	/** @brief Atlas regions in display order. */
	std::vector<TextureCoordDuo> frames;
	/** @brief Seconds each frame stays on screen. */
	float secondsPerFrame = 0.1f;
	/** @brief True to wrap after the last frame. */
	bool loop = true;
};

/**
 * @brief A branching state machine over a texture label's frame tables.
 *
 * `setState()` selects a state without starting the clock; `play()` starts it. A normal transition
 * predicate is evaluated after every advanced frame. A transition marked `onFinish` is evaluated
 * when a non-looping state reaches its last frame. The first matching transition in insertion order
 * wins, and selecting a state resets its clock and frame.
 */
class MH_LOTTE_API LabelAnimationGraph {
public:
	/** @brief One directed transition. */
	struct Transition {
		/** @brief Source state. */
		std::string from;
		/** @brief Target state. */
		std::string to;
		/** @brief Host condition; an empty predicate never fires. */
		std::function<bool()> when;
		/** @brief True to evaluate only when @ref from finishes a non-looping clip. */
		bool onFinish = false;
	};

	/** @brief Creates an empty graph. */
	LabelAnimationGraph() = default;

	/** @brief Adds or replaces a state. */
	void addState(std::string name, std::vector<TextureCoordDuo> frames,
				  float secondsPerFrame = 0.1f, bool loop = true);
	/** @brief Adds a transition to the end of the evaluation order. */
	void addTransition(std::string from, std::string to, std::function<bool()> when,
					   bool onFinish = false);
	/** @brief Removes every state and transition, stopping playback. */
	void clear();
	/** @brief True when @p name exists. */
	bool hasState(std::string_view name) const;
	/** @brief The current state name, or empty before the first selection. */
	const std::string& currentState() const noexcept { return currentName; }
	/** @brief Selects @p name, resets its frame and clock; false for an unknown state. */
	bool setState(std::string_view name);
	/** @brief Starts or resumes the clock. */
	void play();
	/** @brief Pauses the clock at the current frame. */
	void pause() noexcept { running = false; }
	/** @brief Stops and rewinds the current state's frame. */
	void stop() noexcept;
	/** @brief True while the clock advances. */
	bool playing() const noexcept { return running; }
	/** @brief Advances the clock by @p deltaSeconds. */
	void advance(float deltaSeconds);
	/** @brief The current frame index, or `-1` without an active state. */
	int frame() const noexcept;
	/** @brief The current atlas region, or null without an active frame. */
	const TextureCoordDuo* currentFrame() const;

	/** @brief Emitted with the new state name after @ref setState() or a transition. */
	Elv::Util::Signal<std::string> stateChanged;
	/** @brief Emitted with the new frame index. */
	Elv::Util::Signal<int> frameChanged;
	/** @brief Emitted with the state name when a non-looping clip reaches its end. */
	Elv::Util::Signal<std::string> stateFinished;

private:
	/** @brief The state table. */
	std::unordered_map<std::string, LabelAnimationState> states;
	/** @brief Transitions in evaluation order. */
	std::vector<Transition> transitions;
	/** @brief Current state name, or empty. */
	std::string currentName;
	/** @brief Current frame index. */
	int currentFrameIndex = 0;
	/** @brief Time spent in the current frame. */
	float clock = 0.0f;
	/** @brief True while the clock advances. */
	bool running = false;

	/** @brief Applies the first matching transition of the requested kind. */
	bool transition(bool onFinish);
};

} // namespace Gui
} // namespace Lotte

#endif // LTELABELANIMATION_HPP
