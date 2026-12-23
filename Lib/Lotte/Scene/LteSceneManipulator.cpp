#include <Lotte/Scene/LteSceneManipulator.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Lotte {
namespace Scene {

void SceneTransformManipulator::begin(SceneNode& target)
{
	target_ = &target;
	startLocal_ = target.localMatrix();
}

void SceneTransformManipulator::apply(const SceneManipulatorDelta& delta)
{
	if (target_ == nullptr)
		return;
	if (auto* transform = dynamic_cast<SceneTransform*>(target_)) {
		transform->setPosition(transform->position() + delta.translation);
		transform->setRotation(glm::normalize(delta.rotation * transform->rotation()));
		transform->setScale(transform->scale() * delta.scale);
		return;
	}
	const glm::dmat4 deltaMatrix = glm::translate(glm::dmat4(1.0), delta.translation)
		* glm::mat4_cast(delta.rotation) * glm::scale(glm::dmat4(1.0), delta.scale);
	target_->setLocalMatrix(target_->localMatrix() * deltaMatrix);
}

void SceneTransformManipulator::end()
{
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
