#include <Lotte/Gui/Controls/LteLabelAnimation.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

void LabelAnimationGraph::addState(std::string name, std::vector<TextureCoordDuo> frames,
								   float secondsPerFrame, bool loop)
{
	LabelAnimationState state;
	state.name = name;
	state.frames = std::move(frames);
	state.secondsPerFrame = std::max(secondsPerFrame, 0.001f);
	state.loop = loop;
	states.insert_or_assign(std::move(name), std::move(state));
}

void LabelAnimationGraph::addTransition(std::string from, std::string to,
										std::function<bool()> when, bool onFinish)
{
	transitions.push_back(Transition { std::move(from), std::move(to), std::move(when), onFinish });
}

void LabelAnimationGraph::clear()
{
	states.clear();
	transitions.clear();
	currentName.clear();
	currentFrameIndex = 0;
	clock = 0.0f;
	running = false;
}

bool LabelAnimationGraph::hasState(std::string_view name) const
{
	return states.find(std::string(name)) != states.end();
}

bool LabelAnimationGraph::setState(std::string_view name)
{
	const auto found = states.find(std::string(name));
	if (found == states.end()) {
		return false;
	}
	currentName = found->first;
	currentFrameIndex = 0;
	clock = 0.0f;
	stateChanged.emit(currentName);
	return true;
}

void LabelAnimationGraph::play()
{
	if (!currentName.empty() && hasState(currentName)) {
		running = true;
	}
}

void LabelAnimationGraph::stop() noexcept
{
	const bool frameChangedNow = currentFrameIndex != 0;
	running = false;
	currentFrameIndex = 0;
	clock = 0.0f;
	if (frameChangedNow) {
		frameChanged.emit(0);
	}
}

void LabelAnimationGraph::advance(float deltaSeconds)
{
	if (!running || deltaSeconds <= 0.0f || currentName.empty()) {
		return;
	}
	const auto found = states.find(currentName);
	if (found == states.end() || found->second.frames.empty()) {
		return;
	}
	LabelAnimationState& state = found->second;
	clock += deltaSeconds;
	while (clock >= state.secondsPerFrame) {
		clock -= state.secondsPerFrame;
		if (currentFrameIndex + 1 < int(state.frames.size())) {
			++currentFrameIndex;
			frameChanged.emit(currentFrameIndex);
			if (transition(false)) {
				return;
			}
		} else if (state.loop) {
			currentFrameIndex = 0;
			frameChanged.emit(currentFrameIndex);
			if (transition(false)) {
				return;
			}
		} else {
			clock = 0.0f;
			stateFinished.emit(currentName);
			if (!transition(true)) {
				running = false;
			}
			return;
		}
	}
	// A transition can be driven by a host condition that changes without a frame step.
	transition(false);
}

bool LabelAnimationGraph::transition(bool onFinish)
{
	for (const Transition& candidate : transitions) {
		if (candidate.from != currentName || candidate.onFinish != onFinish || !candidate.when) {
			continue;
		}
		if (!candidate.when()) {
			continue;
		}
		return setState(candidate.to);
	}
	return false;
}

int LabelAnimationGraph::frame() const noexcept
{
	if (currentName.empty()) {
		return -1;
	}
	const auto found = states.find(currentName);
	return found == states.end() || found->second.frames.empty() ? -1 : currentFrameIndex;
}

const TextureCoordDuo* LabelAnimationGraph::currentFrame() const
{
	if (currentName.empty()) {
		return nullptr;
	}
	const auto found = states.find(currentName);
	if (found == states.end() || found->second.frames.empty()) {
		return nullptr;
	}
	return &found->second.frames[std::size_t(currentFrameIndex)];
}

} // namespace Gui
} // namespace Lotte
