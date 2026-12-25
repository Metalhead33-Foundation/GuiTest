#include <Lotte/Scene/LteSceneManipulator.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Scene {

namespace {

/// @brief Quantises one value to a multiple of @p step; a non-positive step leaves it alone.
double snapValue(double value, double step) noexcept
{
	if (!(step > 0.0))
		return value;
	return std::round(value / step) * step;
}

/// @brief Quantises a rotation by its axis-angle magnitude; zero collapses to identity.
glm::dquat snapRotation(const glm::dquat& rotation, double step) noexcept
{
	if (!(step > 0.0))
		return rotation;
	const double length = glm::length(rotation);
	if (length < 1e-12)
		return glm::dquat(1.0, 0.0, 0.0, 0.0);
	const glm::dquat unit = rotation / length;
	const glm::dvec3 imaginary { unit.x, unit.y, unit.z };
	const double angle = 2.0 * std::acos(std::clamp(unit.w, -1.0, 1.0));
	const double snapped = snapValue(angle, step);
	if (snapped <= 0.0)
		return glm::dquat(1.0, 0.0, 0.0, 0.0);
	const glm::dvec3 axis = glm::length(imaginary) > 1e-12
		? glm::normalize(imaginary)
		: glm::dvec3(0.0, 1.0, 0.0);
	return glm::angleAxis(snapped, axis);
}

} // namespace

SceneManipulatorDelta SceneTransformManipulator::constrain(const SceneManipulatorDelta& delta,
		const SceneManipulatorConstraints& constraints) noexcept
{
	SceneManipulatorDelta out = delta;
	if (!constraints.allowX)
		out.translation.x = 0.0;
	if (!constraints.allowY)
		out.translation.y = 0.0;
	if (!constraints.allowZ)
		out.translation.z = 0.0;
	if (constraints.snapTranslation > 0.0) {
		out.translation.x = snapValue(out.translation.x, constraints.snapTranslation);
		out.translation.y = snapValue(out.translation.y, constraints.snapTranslation);
		out.translation.z = snapValue(out.translation.z, constraints.snapTranslation);
	}
	out.rotation = snapRotation(delta.rotation, constraints.snapRotation);
	if (constraints.snapScale > 0.0) {
		out.scale.x = snapValue(out.scale.x, constraints.snapScale);
		out.scale.y = snapValue(out.scale.y, constraints.snapScale);
		out.scale.z = snapValue(out.scale.z, constraints.snapScale);
	}
	return out;
}

void SceneManipulatorHistory::push(SceneTransformEdit edit)
{
	if (edit.node == nullptr)
		return;
	undo_.push_back(std::move(edit));
	// A new edit forks the timeline: the redo branch is gone.
	redo_.clear();
}

bool SceneManipulatorHistory::undo()
{
	if (undo_.empty())
		return false;
	SceneTransformEdit edit = std::move(undo_.back());
	undo_.pop_back();
	edit.node->setLocalMatrix(edit.before);
	redo_.push_back(std::move(edit));
	return true;
}

bool SceneManipulatorHistory::redo()
{
	if (redo_.empty())
		return false;
	SceneTransformEdit edit = std::move(redo_.back());
	redo_.pop_back();
	edit.node->setLocalMatrix(edit.after);
	undo_.push_back(std::move(edit));
	return true;
}

void SceneTransformManipulator::begin(SceneNode& target)
{
	target_ = &target;
	startLocal_ = target.localMatrix();
}

void SceneTransformManipulator::apply(const SceneManipulatorDelta& rawDelta)
{
	if (target_ == nullptr)
		return;
	const SceneManipulatorDelta delta = constrain(rawDelta, constraints_);
	if (auto* transform = dynamic_cast<SceneTransform*>(target_)) {
		transform->setPosition(transform->position() + delta.translation);
		transform->setRotation(glm::normalize(delta.rotation * transform->rotation()));
		glm::dvec3 scale = transform->scale() * delta.scale;
		if (constraints_.minScale > 0.0)
			scale = glm::max(scale, glm::dvec3(constraints_.minScale));
		if (constraints_.maxScale > 0.0)
			scale = glm::min(scale, glm::dvec3(constraints_.maxScale));
		transform->setScale(scale);
		return;
	}
	const glm::dmat4 deltaMatrix = glm::translate(glm::dmat4(1.0), delta.translation)
		* glm::mat4_cast(delta.rotation) * glm::scale(glm::dmat4(1.0), delta.scale);
	target_->setLocalMatrix(target_->localMatrix() * deltaMatrix);
}

void SceneTransformManipulator::end()
{
	if (target_ != nullptr && history_ != nullptr) {
		const glm::dmat4 after = target_->localMatrix();
		if (after != startLocal_) {
			SceneTransformEdit edit;
			edit.node = target_;
			edit.before = startLocal_;
			edit.after = after;
			history_->push(std::move(edit));
		}
	}
	target_ = nullptr;
}

void SceneTransformManipulator::cancel()
{
	if (target_ != nullptr)
		target_->setLocalMatrix(startLocal_);
	target_ = nullptr;
}

} // namespace Scene
} // namespace Lotte
