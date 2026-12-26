#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>

namespace Lotte {
namespace Scene {
namespace {

std::atomic<SceneNodeId> nextNodeId { 1 };

SceneNodeId allocateNodeId() noexcept
{
	return nextNodeId.fetch_add(1, std::memory_order_relaxed);
}

bool sameMatrix(const glm::dmat4& left, const glm::dmat4& right) noexcept
{
	return std::memcmp(&left, &right, sizeof(glm::dmat4)) == 0;
}

glm::dmat4 composeTrs(const glm::dvec3& position, const glm::dquat& rotation,
		const glm::dvec3& scale) noexcept
{
	return glm::translate(glm::dmat4(1.0), position)
		* glm::mat4_cast(rotation)
		* glm::scale(glm::dmat4(1.0), scale);
}

Elv::Util::Aabb transformBounds(const Elv::Util::Aabb& local, const glm::dmat4& world) noexcept
{
	Elv::Util::Aabb result;
	if (local.isEmpty())
		return result;
	for (const glm::vec3& corner : local.corners()) {
		const glm::dvec4 transformed = world
			* glm::dvec4(double(corner.x), double(corner.y), double(corner.z), 1.0);
		if (transformed.w == 0.0)
			continue;
		const glm::dvec3 xyz = glm::dvec3(transformed) / transformed.w;
		result.expandToInclude(glm::vec3(float(xyz.x), float(xyz.y), float(xyz.z)));
	}
	return result;
}

Elv::Util::Aabb meshBounds(const Gfx::MeshData& mesh) noexcept
{
	Elv::Util::Aabb bounds;
	const std::uint32_t count = mesh.vertexCount();
	std::array<float, 4> position {};
	for (std::uint32_t vertex = 0; vertex < count; ++vertex) {
		position.fill(0.0f);
		const std::size_t written = mesh.vertexChannel(vertex, Gfx::VertexChannel::Position,
			position);
		if (written >= 3u)
			bounds.expandToInclude(glm::vec3(position[0], position[1], position[2]));
	}
	return bounds;
}

} // namespace

SceneNode::SceneNode()
	: id_(allocateNodeId())
{
}

SceneNode::SceneNode(std::string name)
	: id_(allocateNodeId())
	, name_(std::move(name))
{
}

SceneNode::~SceneNode() = default;

void SceneNode::setReferenceFrame(SceneReferenceFrame frame) noexcept
{
	if (frame_ == frame)
		return;
	frame_ = frame;
	markTransformDirty();
}

void SceneNode::setLocalMatrix(const glm::dmat4& matrix)
{
	localMatrix_ = matrix;
	markTransformDirty();
}

void SceneNode::setWorldMatrix(const glm::dmat4& world)
{
	worldMatrix_ = world;
	worldDirty_ = false;
	if (parent_ != nullptr && frame_ == SceneReferenceFrame::Relative) {
		const glm::dmat4 parentWorld = parent_->worldMatrix();
		localMatrix_ = glm::inverse(parentWorld) * world;
	} else {
		localMatrix_ = world;
	}
	markBoundsDirty();
}

Elv::Util::Aabb SceneNode::localBounds() const noexcept
{
	return computeLocalBounds();
}

Elv::Util::Aabb SceneNode::computeLocalBounds() const noexcept
{
	return {};
}

const Elv::Util::Aabb& SceneNode::worldBounds() const noexcept
{
	if (worldDirty_)
		refreshWorldTransform();
	if (boundsDirty_ || worldDirty_)
		refreshWorldBounds();
	return worldBounds_;
}

void SceneNode::refreshWorldTransform() const noexcept
{
	if (parent_ != nullptr)
		parent_->refreshWorldTransform();
	const glm::dmat4 parentWorld = parent_ != nullptr
		? parent_->worldMatrix() : glm::dmat4(1.0);
	const_cast<SceneNode*>(this)->updateWorldMatrix(parentWorld);
}

void SceneNode::refreshWorldBounds() const noexcept
{
	worldBounds_ = transformBounds(localBounds(), worldMatrix_);
	boundsDirty_ = false;
}

void SceneNode::markBoundsDirty() noexcept
{
	boundsDirty_ = true;
	for (SceneNode* node = parent_; node != nullptr; node = node->parent_)
		node->boundsDirty_ = true;
}

void SceneNode::markTransformDirty() noexcept
{
	worldDirty_ = true;
	markBoundsDirty();
}

void SceneNode::updateWorldMatrix(const glm::dmat4& parentWorld) noexcept
{
	const glm::dmat4 next = frame_ == SceneReferenceFrame::Absolute
		? localMatrix_ : parentWorld * localMatrix_;
	const bool changed = !sameMatrix(worldMatrix_, next);
	worldMatrix_ = next;
	worldDirty_ = false;
	if (changed)
		markBoundsDirty();
}

void SceneNode::setParent(SceneNode* parent) noexcept
{
	parent_ = parent;
}

SceneGroup::SceneGroup() = default;

SceneGroup::SceneGroup(std::string name)
	: SceneNode(std::move(name))
{
}

bool SceneGroup::addChild(std::shared_ptr<SceneNode> child)
{
	return insertChild(children_.size(), std::move(child));
}

bool SceneGroup::insertChild(std::size_t index, std::shared_ptr<SceneNode> child)
{
	if (!child || child.get() == this || child->parent() != nullptr || index > children_.size())
		return false;
	child->setParent(this);
	child->markTransformDirty();
	children_.insert(children_.begin() + static_cast<std::ptrdiff_t>(index), std::move(child));
	markBoundsDirty();
	return true;
}

bool SceneGroup::removeChild(const SceneNode* child)
{
	if (child == nullptr)
		return false;
	const auto found = std::find_if(children_.begin(), children_.end(),
		[child](const std::shared_ptr<SceneNode>& entry) { return entry.get() == child; });
	if (found == children_.end())
		return false;
	const std::shared_ptr<SceneNode> removed = *found;
	children_.erase(found);
	removed->setParent(nullptr);
	removed->markTransformDirty();
	markBoundsDirty();
	return true;
}

void SceneGroup::clearChildren()
{
	for (std::shared_ptr<SceneNode>& child : children_) {
		child->setParent(nullptr);
		child->markTransformDirty();
	}
	children_.clear();
	markBoundsDirty();
}

void SceneGroup::traverse(SceneVisitor& visitor)
{
	for (const std::shared_ptr<SceneNode>& child : children_) {
		if (child)
			child->accept(visitor);
	}
}

Elv::Util::Aabb SceneGroup::computeLocalBounds() const noexcept
{
	Elv::Util::Aabb bounds;
	for (const std::shared_ptr<SceneNode>& child : children_) {
		if (child)
			bounds.unionWith(transformBounds(child->localBounds(), child->localMatrix()));
	}
	return bounds;
}

void SceneGroup::refreshWorldBounds() const noexcept
{
	Elv::Util::Aabb bounds;
	for (const std::shared_ptr<SceneNode>& child : children_) {
		if (!child)
			continue;
		child->updateWorldMatrix(worldMatrix_);
		bounds.unionWith(child->worldBounds());
	}
	worldBounds_ = bounds;
	boundsDirty_ = false;
}

SceneTransform::SceneTransform() = default;

SceneTransform::SceneTransform(std::string name)
	: SceneGroup(std::move(name))
{
}

void SceneTransform::setPosition(const glm::dvec3& position)
{
	position_ = position;
	rebuildLocalMatrix();
}

void SceneTransform::setRotation(const glm::dquat& rotation)
{
	rotation_ = rotation;
	rebuildLocalMatrix();
}

void SceneTransform::setScale(const glm::dvec3& scale)
{
	scale_ = scale;
	rebuildLocalMatrix();
}

void SceneTransform::setTransform(const glm::dvec3& position, const glm::dquat& rotation,
		const glm::dvec3& scale)
{
	position_ = position;
	rotation_ = rotation;
	scale_ = scale;
	rebuildLocalMatrix();
}

void SceneTransform::setLocalMatrix(const glm::dmat4& matrix)
{
	// The TRS fields are what the manipulator and its undo history read back (`position()`,
	// `rotation()`, `scale()`), so a matrix handed in is decomposed instead of being stored
	// beside stale components: translation from the fourth column, scale from the base column
	// lengths and the rotation from the normalised basis. A negative determinant folds into the
	// rotation, so a mirrored transform needs `SceneMatrixTransform`.
	const glm::dvec3 axisX(matrix[0]);
	const glm::dvec3 axisY(matrix[1]);
	const glm::dvec3 axisZ(matrix[2]);
	const double scaleX = glm::length(axisX);
	const double scaleY = glm::length(axisY);
	const double scaleZ = glm::length(axisZ);
	position_ = glm::dvec3(matrix[3]);
	scale_ = glm::dvec3(scaleX > 1e-12 ? scaleX : 1.0, scaleY > 1e-12 ? scaleY : 1.0,
		scaleZ > 1e-12 ? scaleZ : 1.0);
	const glm::dmat3 basis(scaleX > 1e-12 ? axisX / scaleX : glm::dvec3(1.0, 0.0, 0.0),
		scaleY > 1e-12 ? axisY / scaleY : glm::dvec3(0.0, 1.0, 0.0),
		scaleZ > 1e-12 ? axisZ / scaleZ : glm::dvec3(0.0, 0.0, 1.0));
	rotation_ = glm::normalize(glm::quat_cast(basis));
	rebuildLocalMatrix();
}

void SceneTransform::rebuildLocalMatrix() noexcept
{
	localMatrix_ = composeTrs(position_, rotation_, scale_);
	markTransformDirty();
}

SceneMatrixTransform::SceneMatrixTransform() = default;

SceneMatrixTransform::SceneMatrixTransform(std::string name)
	: SceneGroup(std::move(name))
{
}

SceneMatrixTransform::SceneMatrixTransform(const glm::dmat4& matrix, std::string name)
	: SceneGroup(std::move(name))
{
	localMatrix_ = matrix;
	markTransformDirty();
}

SceneSwitch::SceneSwitch() = default;

SceneSwitch::SceneSwitch(std::string name)
	: SceneGroup(std::move(name))
{
}

bool SceneSwitch::addChild(std::shared_ptr<SceneNode> child, SceneMask childMask)
{
	if (!SceneGroup::addChild(child))
		return false;
	childMasks_.push_back(childMask);
	return true;
}

bool SceneSwitch::removeChild(const SceneNode* child)
{
	if (child == nullptr)
		return false;
	for (std::size_t index = 0; index < children_.size(); ++index) {
		if (children_[index].get() == child) {
			const bool removed = SceneGroup::removeChild(child);
			if (removed && index < childMasks_.size())
				childMasks_.erase(childMasks_.begin() + static_cast<std::ptrdiff_t>(index));
			return removed;
		}
	}
	return false;
}

void SceneSwitch::clearChildren()
{
	SceneGroup::clearChildren();
	childMasks_.clear();
}

void SceneSwitch::setChildMask(std::size_t index, SceneMask mask)
{
	if (index < childMasks_.size())
		childMasks_[index] = mask;
}

SceneMask SceneSwitch::childMask(std::size_t index) const noexcept
{
	return index < childMasks_.size() ? childMasks_[index] : SceneMasks::None;
}

SceneLod::SceneLod() = default;

SceneLod::SceneLod(Gfx::LodChain chain, std::string name)
	: SceneGroup(std::move(name))
	, chain_(std::move(chain))
{
}

std::size_t SceneLod::select(float error) const noexcept
{
	if (children_.empty())
		return 0u;
	return std::min(chain_.select(error), children_.size() - 1u);
}

std::shared_ptr<SceneNode> SceneLod::selectedChild(float error) const
{
	if (children_.empty())
		return {};
	return children_[std::min(select(error), children_.size() - 1u)];
}

SceneLayer::SceneLayer() = default;

SceneLayer::SceneLayer(std::string name)
	: SceneGroup(std::move(name))
{
}

SceneLayer::SceneLayer(SceneMask subgraphMask, std::string name)
	: SceneGroup(std::move(name))
	, subgraphMask_(subgraphMask)
{
}


SceneStaticMesh::SceneStaticMesh() = default;

SceneStaticMesh::SceneStaticMesh(std::shared_ptr<const SceneMeshResource> resource,
		std::shared_ptr<const SceneMaterial> material, std::string name)
	: SceneNode(std::move(name))
	, material_(std::move(material))
{
	setMeshResource(std::move(resource));
}

void SceneStaticMesh::setMeshResource(std::shared_ptr<const SceneMeshResource> resource)
{
	resource_ = std::move(resource);
	ranges_.clear();
	if (resource_ && resource_->isValid())
		ranges_ = Gfx::drawRangesOf(*resource_->mesh);
	markBoundsDirty();
}

void SceneStaticMesh::setLocalBoundsOverride(const Elv::Util::Aabb& bounds) noexcept
{
	localBoundsOverride_ = bounds;
	hasLocalBoundsOverride_ = true;
	markBoundsDirty();
}

void SceneStaticMesh::clearLocalBoundsOverride() noexcept
{
	hasLocalBoundsOverride_ = false;
	localBoundsOverride_ = {};
	markBoundsDirty();
}

Elv::Util::Aabb SceneStaticMesh::localBounds() const noexcept
{
	if (hasLocalBoundsOverride_)
		return localBoundsOverride_;
	if (!resource_ || !resource_->isValid())
		return {};
	return meshBounds(*resource_->mesh);
}

void SceneStaticMesh::refreshWorldBounds() const noexcept
{
	worldBounds_ = transformBounds(localBounds(), worldMatrix_);
	boundsDirty_ = false;
}

SceneMorphNode::SceneMorphNode() = default;

SceneMorphNode::SceneMorphNode(std::shared_ptr<const SceneMeshResource> resource,
		std::shared_ptr<const SceneMaterial> material,
		std::shared_ptr<Gfx::MorphTargetSet> morphTargets, std::string name)
	: SceneStaticMesh(std::move(resource), std::move(material), std::move(name))
	, morphTargets_(std::move(morphTargets))
{
}

SceneInstancedMesh::SceneInstancedMesh() = default;

SceneInstancedMesh::SceneInstancedMesh(std::shared_ptr<const SceneMeshResource> resource,
		std::shared_ptr<const SceneMaterial> material, std::span<const Gfx::InstanceRecord> instances,
		std::string name)
	: SceneNode(std::move(name))
	, material_(std::move(material))
{
	setMeshResource(std::move(resource));
	setInstances(instances);
}

void SceneInstancedMesh::setMeshResource(std::shared_ptr<const SceneMeshResource> resource)
{
	resource_ = std::move(resource);
	ranges_.clear();
	if (resource_ && resource_->isValid())
		ranges_ = Gfx::drawRangesOf(*resource_->mesh);
	markBoundsDirty();
}

void SceneInstancedMesh::setInstances(std::span<const Gfx::InstanceRecord> instances)
{
	instances_.assign(instances.begin(), instances.end());
	++instancesRevision_;
	markBoundsDirty();
}

Elv::Util::Aabb SceneInstancedMesh::localBounds() const noexcept
{
	if (!resource_ || !resource_->isValid() || instances_.empty())
		return {};
	const Elv::Util::Aabb mesh = meshBounds(*resource_->mesh);
	Elv::Util::Aabb bounds;
	for (const Gfx::InstanceRecord& instance : instances_)
		bounds.unionWith(transformBounds(mesh, glm::dmat4(instance.model)));
	return bounds;
}

void SceneInstancedMesh::refreshWorldBounds() const noexcept
{
	worldBounds_ = transformBounds(localBounds(), worldMatrix_);
	boundsDirty_ = false;
}

SceneCamera::SceneCamera() = default;

SceneCamera::SceneCamera(std::string name)
	: SceneNode(std::move(name))
{
}

void SceneCamera::setPerspective(float fovYRadians, float aspect, float nearPlane, float farPlane)
{
	projection_ = Projection::Perspective;
	fovY_ = fovYRadians;
	aspect_ = aspect;
	nearPlane_ = nearPlane;
	farPlane_ = farPlane;
}

void SceneCamera::setOrthographic(float left, float right, float bottom, float top, float nearPlane,
		float farPlane)
{
	projection_ = Projection::Orthographic;
	left_ = left;
	right_ = right;
	bottom_ = bottom;
	top_ = top;
	nearPlane_ = nearPlane;
	farPlane_ = farPlane;
}

Gfx::Camera SceneCamera::makeCamera(const Gfx::ClipSpaceConventions& conventions,
		float overrideAspect) const
{
	Gfx::Camera camera(conventions);
	camera.setViewMatrix(glm::mat4(glm::inverse(worldMatrix())));
	const float effectiveAspect = overrideAspect > 1e-6f ? overrideAspect : aspect_;
	if (projection_ == Projection::Perspective)
		camera.setPerspective(fovY_, effectiveAspect, nearPlane_, farPlane_);
	else
		camera.setOrthographic(left_, right_, bottom_, top_, nearPlane_, farPlane_);
	return camera;
}

SceneLight::SceneLight() = default;

SceneLight::SceneLight(Kind kind, std::string name)
	: SceneNode(std::move(name))
	, kind_(kind)
{
}

SceneGraph::SceneGraph()
	: SceneGroup("SceneGraph")
{
}

void SceneGraph::setPhysics(std::shared_ptr<ScenePhysics> physics)
{
	physics_ = std::move(physics);
}

ScenePhysicsBodyId SceneGraph::attachPhysics(SceneNode& node, bool kinematic)
{
	if (!physics_) {
		node.physicsBinding().body = 0;
		return 0;
	}
	const ScenePhysicsBodyId body = physics_->attach(node);
	node.physicsBinding().body = body;
	node.physicsBinding().enabled = body != 0;
	node.physicsBinding().kinematic = kinematic;
	return body;
}

void SceneGraph::detachPhysics(SceneNode& node)
{
	if (physics_ && node.physicsBinding().body != 0)
		physics_->detach(node.physicsBinding().body);
	node.physicsBinding().body = 0;
	node.physicsBinding().enabled = false;
}

void SceneGraph::stepPhysics(const SceneUpdateContext& context)
{
	if (!physics_)
		return;
	SceneUpdateContext stepContext = context;
	physics_->step(stepContext);
	physics_->sync(*this);
}

SceneNode* SceneGraph::findNodeIn(SceneNode& node, SceneNodeId id) noexcept
{
	if (node.id() == id)
		return &node;
	if (auto* group = dynamic_cast<SceneGroup*>(&node)) {
		for (const std::shared_ptr<SceneNode>& child : group->children()) {
			if (!child)
				continue;
			if (SceneNode* found = findNodeIn(*child, id))
				return found;
		}
	}
	return nullptr;
}

SceneNode* SceneGraph::findNode(SceneNodeId id) const noexcept
{
	if (id == InvalidSceneNodeId)
		return nullptr;
	return findNodeIn(const_cast<SceneGraph&>(*this), id);
}

} // namespace Scene
} // namespace Lotte

