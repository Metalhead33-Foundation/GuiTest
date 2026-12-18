#include <Lotte/Gui/Controls/LteWidgetAnimation.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

void WidgetAnimationGraph::addState(WidgetAnimationState state)
{
	states.insert_or_assign(state.name, std::move(state));
}

void WidgetAnimationGraph::addTransition(std::string from, std::string to,
	std::function<bool()> when, bool onFinish)
{
	transitions.push_back(Transition { std::move(from), std::move(to), std::move(when), onFinish });
}

void WidgetAnimationGraph::clear()
{
	states.clear();
	transitions.clear();
	currentName.clear();
	clock = 0.0f;
	running = false;
}

bool WidgetAnimationGraph::hasState(std::string_view name) const
{
	return states.find(std::string(name)) != states.end();
}

bool WidgetAnimationGraph::setState(std::string_view name)
{
	const auto found = states.find(std::string(name));
	if (found == states.end()) {
		return false;
	}
	currentName = found->first;
	clock = 0.0f;
	enter(found->second);
	stateChanged.emit(currentName);
	return true;
}

void WidgetAnimationGraph::play()
{
	if (!currentName.empty() && hasState(currentName)) {
		running = true;
	}
}

void WidgetAnimationGraph::stop() noexcept
{
	running = false;
	clock = 0.0f;
}

void WidgetAnimationGraph::advance(float deltaSeconds)
{
	if (!running || deltaSeconds <= 0.0f || currentName.empty()) {
		return;
	}
	const auto found = states.find(currentName);
	if (found == states.end()) {
		return;
	}
	const WidgetAnimationState& state = found->second;
	clock += deltaSeconds;
	if (state.seconds > 0.0f && clock >= state.seconds) {
		stateFinished.emit(currentName);
		if (transition(true)) {
			return;
		}
		clock = 0.0f;
		if (!state.loop) {
			running = false;
			return;
		}
	}
	// A host predicate can change without the clock crossing a threshold.
	transition(false);
}

bool WidgetAnimationGraph::transition(bool onFinish)
{
	for (const Transition& candidate : transitions) {
		if (candidate.from != currentName || candidate.onFinish != onFinish || !candidate.when) {
			continue;
		}
		if (candidate.when()) {
			return setState(candidate.to);
		}
	}
	return false;
}

void WidgetAnimationGraph::enter(const WidgetAnimationState& state)
{
	for (const WidgetAnimationLabelTrack& track : state.labels) {
		if (std::shared_ptr<Label> label = track.label.lock()) {
			if (const std::shared_ptr<LabelAnimationGraph>& graph = label->animationGraph()) {
				graph->setState(track.clip);
				graph->play();
			}
		}
	}
	for (const std::function<void()>& callback : state.enter) {
		if (callback) callback();
	}
}

} // namespace Gui
} // namespace Lotte
