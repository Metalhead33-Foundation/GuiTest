#ifndef LTESCENENODE_HPP
#define LTESCENENODE_HPP
/**
 * @file LteSceneNode.hpp
 * @brief Backend-neutral scene node hierarchy, transforms, bounds and physics bindings.
 *
 * @section lte_scene_node_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child ownership and single parent | `std::shared_ptr` + raw parent, as `Lotte::Gui::Widget` | a second refcount/GC model |
 * | transforms | `glm::dvec3`/`dquat`/`dmat4` | a second matrix/quaternion type |
 * | bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second box type |
 * | LOD selection | `Gfx::LodChain`, `screenSpaceError` (`GFX/LteLod.hpp`) | a second LOD threshold scheme |
 * | instancing | `Gfx::InstanceRecord` (`GFX/LteInstancing.hpp`) | a second per-instance record |
 * | morph-target weights | `Gfx::MorphTargetSet` (`GFX/LteMorphTarget.hpp`) | a second morph resource |
 * | camera projection | `Gfx::Camera` (`GFX/LteCamera.hpp`) | a second projection vocabulary |
 * | mesh/material payload | `Gfx::MeshData`, `Material::MaterialDescription` via `LteSceneResource.hpp` | asset formats or renderer handles |
 * | physics bridge | `ScenePhysics` (`LteScenePhysics.hpp`) | any physics implementation |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <Lotte/Scene/LteScenePhysics.hpp>
#include <Lotte/Scene/LteSceneResource.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Scene {

class SceneVisitor;
class SceneGraph;

/** @brief Reference frame of a transform node. */
enum class SceneReferenceFrame : std::uint8_t {
	Relative, ///< Local matrix is relative to the parent world matrix.
	Absolute  ///< Local matrix is already world-space.
};

/**
 * @brief Base scene node.
 *
 * A node owns no renderer state and has no callback list. Bounds are cached and invalidated by
 * transform/child changes; visitors compute world matrices and bounds in explicit phases. The
 * parent pointer is non-owning and cleared when a child is removed from its group.
 */
class MH_LOTTE_API SceneNode {
public:
	SceneNode();
	explicit SceneNode(std::string name);
	virtual ~SceneNode();

	SceneNode(const SceneNode&) = delete;
	SceneNode& operator=(const SceneNode&) = delete;

	[[nodiscard]] SceneNodeId id() const noexcept { return id_; }
	[[nodiscard]] const std::string& name() const noexcept { return name_; }
	void setName(std::string name) { name_ = std::move(name); }
	[[nodiscard]] SceneNode* parent() const noexcept { return parent_; }

	[[nodiscard]] SceneMask mask() const noexcept { return mask_; }
	void setMask(SceneMask mask) noexcept { mask_ = mask; }
	[[nodiscard]] bool visible() const noexcept { return visible_; }
	void setVisible(bool visible) noexcept { visible_ = visible; }
	[[nodiscard]] bool castsShadow() const noexcept { return castsShadow_; }
	void setCastsShadow(bool value) noexcept { castsShadow_ = value; }
	[[nodiscard]] bool receivesShadow() const noexcept { return receivesShadow_; }
	void setReceivesShadow(bool value) noexcept { receivesShadow_ = value; }

	[[nodiscard]] SceneReferenceFrame referenceFrame() const noexcept { return frame_; }
	void setReferenceFrame(SceneReferenceFrame frame) noexcept;
	[[nodiscard]] const glm::dmat4& localMatrix() const noexcept { return localMatrix_; }
	[[nodiscard]] const glm::dmat4& worldMatrix() const noexcept { return worldMatrix_; }
	/** @brief Replaces the local matrix and marks transform/bounds dirty. */
	virtual void setLocalMatrix(const glm::dmat4& matrix);
	/** @brief Replaces the world matrix, converting through the parent inverse when relative. */
	virtual void setWorldMatrix(const glm::dmat4& world);

	[[nodiscard]] virtual Elv::Util::Aabb localBounds() const noexcept;
	/** @brief Cached world-space bounds, refreshed on demand when dirty. */
	[[nodiscard]] const Elv::Util::Aabb& worldBounds() const noexcept;
	/** @brief Marks this node and its ancestors' bounds dirty. */
	void markBoundsDirty() noexcept;
	/** @brief Marks this node's transform/bounds dirty (children are handled by update). */
	void markTransformDirty() noexcept;
	[[nodiscard]] bool boundsDirty() const noexcept { return boundsDirty_; }

	[[nodiscard]] ScenePhysicsBinding& physicsBinding() noexcept { return physics_; }
	[[nodiscard]] const ScenePhysicsBinding& physicsBinding() const noexcept { return physics_; }

	/** @brief Per-frame node behaviour hook; base does nothing. */
	virtual void update(const SceneUpdateContext& context) { (void)context; }

	/** @brief Typed double-dispatch entry. */
	virtual void accept(SceneVisitor& visitor);
	/** @brief Default child traversal; leaf nodes do nothing. */
	virtual void traverse(SceneVisitor& visitor) { (void)visitor; }

	/** @brief Recomputes `worldMatrix_` from @p parentWorld; called by the update visitor. */
	void updateWorldMatrix(const glm::dmat4& parentWorld) noexcept;
	/** @brief Refreshes cached world bounds; called lazily by @ref worldBounds. */
	virtual void refreshWorldBounds() const noexcept;
	/** @brief Updates this node and its ancestors' world matrices on demand. */
	void refreshWorldTransform() const noexcept;

protected:
	friend class SceneGroup;
	void setParent(SceneNode* parent) noexcept;
	[[nodiscard]] virtual Elv::Util::Aabb computeLocalBounds() const noexcept;

	SceneNodeId id_ = InvalidSceneNodeId;
	SceneNode* parent_ = nullptr;
	std::string name_;
	SceneMask mask_ = SceneMasks::Standard;
	bool visible_ = true;
	bool castsShadow_ = true;
	bool receivesShadow_ = true;
	SceneReferenceFrame frame_ = SceneReferenceFrame::Relative;
	glm::dmat4 localMatrix_ { 1.0 };
	glm::dmat4 worldMatrix_ { 1.0 };
	bool worldDirty_ = true;
	mutable Elv::Util::Aabb worldBounds_ {};
	mutable bool boundsDirty_ = true;
	ScenePhysicsBinding physics_ {};
};

/** @brief A node that owns an ordered list of single-parent children. */
class MH_LOTTE_API SceneGroup : public SceneNode {
public:
	SceneGroup();
	explicit SceneGroup(std::string name);
	~SceneGroup() override = default;

	bool addChild(std::shared_ptr<SceneNode> child);
	bool insertChild(std::size_t index, std::shared_ptr<SceneNode> child);
	virtual bool removeChild(const SceneNode* child);
	virtual void clearChildren();
	[[nodiscard]] std::size_t childCount() const noexcept { return children_.size(); }
	[[nodiscard]] const std::shared_ptr<SceneNode>& child(std::size_t index) const noexcept
	{
		return children_[index];
	}
	[[nodiscard]] std::span<const std::shared_ptr<SceneNode>> children() const noexcept
	{
		return children_;
	}

	void accept(SceneVisitor& visitor) override;
	void traverse(SceneVisitor& visitor) override;
	void refreshWorldBounds() const noexcept override;

protected:
	[[nodiscard]] Elv::Util::Aabb computeLocalBounds() const noexcept override;
	std::vector<std::shared_ptr<SceneNode>> children_;
};

/** @brief TRS transform group: `T * R * S` in double precision. */
class MH_LOTTE_API SceneTransform : public SceneGroup {
public:
	SceneTransform();
	explicit SceneTransform(std::string name);
	~SceneTransform() override = default;

	[[nodiscard]] const glm::dvec3& position() const noexcept { return position_; }
	[[nodiscard]] const glm::dquat& rotation() const noexcept { return rotation_; }
	[[nodiscard]] const glm::dvec3& scale() const noexcept { return scale_; }
	void setPosition(const glm::dvec3& position);
	void setRotation(const glm::dquat& rotation);
	void setScale(const glm::dvec3& scale);
	void setTransform(const glm::dvec3& position, const glm::dquat& rotation,
			const glm::dvec3& scale);
	void setLocalMatrix(const glm::dmat4& matrix) override;
	void accept(SceneVisitor& visitor) override;

private:
	void rebuildLocalMatrix() noexcept;
	glm::dvec3 position_ { 0.0 };
	glm::dquat rotation_ { 1.0, 0.0, 0.0, 0.0 };
	glm::dvec3 scale_ { 1.0 };
};

/** @brief Matrix transform group with a double-precision local matrix. */
class MH_LOTTE_API SceneMatrixTransform : public SceneGroup {
public:
	SceneMatrixTransform();
	explicit SceneMatrixTransform(std::string name);
	explicit SceneMatrixTransform(const glm::dmat4& matrix, std::string name = {});
	~SceneMatrixTransform() override = default;

	void setMatrix(const glm::dmat4& matrix) { setLocalMatrix(matrix); }
	[[nodiscard]] const glm::dmat4& matrix() const noexcept { return localMatrix(); }
	void accept(SceneVisitor& visitor) override;
};

/** @brief Group whose children are individually enabled by a scene mask. */
class MH_LOTTE_API SceneSwitch : public SceneGroup {
public:
	SceneSwitch();
	explicit SceneSwitch(std::string name);
	~SceneSwitch() override = default;

	bool addChild(std::shared_ptr<SceneNode> child, SceneMask childMask = SceneMasks::All);
	bool removeChild(const SceneNode* child) override;
	void clearChildren() override;
	void setChildMask(std::size_t index, SceneMask mask);
	[[nodiscard]] SceneMask childMask(std::size_t index) const noexcept;
	void accept(SceneVisitor& visitor) override;

private:
	std::vector<SceneMask> childMasks_;
};

/** @brief LOD group using the existing `Gfx::LodChain` screen-space thresholds. */
class MH_LOTTE_API SceneLod : public SceneGroup {
public:
	SceneLod();
	explicit SceneLod(Gfx::LodChain chain, std::string name = {});
	~SceneLod() override = default;

	[[nodiscard]] const Gfx::LodChain& chain() const noexcept { return chain_; }
	void setChain(Gfx::LodChain chain) noexcept { chain_ = std::move(chain); }
	[[nodiscard]] std::size_t select(float screenSpaceError) const noexcept;
	[[nodiscard]] std::shared_ptr<SceneNode> selectedChild(float screenSpaceError) const;
	void accept(SceneVisitor& visitor) override;

private:
	Gfx::LodChain chain_ {};
};

/** @brief Group applying an additional subtree mask override. */
class MH_LOTTE_API SceneLayer : public SceneGroup {
public:
	SceneLayer();
	explicit SceneLayer(std::string name);
	explicit SceneLayer(SceneMask subgraphMask, std::string name = {});
	~SceneLayer() override = default;

	[[nodiscard]] SceneMask subgraphMask() const noexcept { return subgraphMask_; }
	void setSubgraphMask(SceneMask mask) noexcept { subgraphMask_ = mask; }
	void accept(SceneVisitor& visitor) override;

private:
	SceneMask subgraphMask_ = SceneMasks::All;
};


/** @brief Static mesh leaf: shared mesh resource, optional material and draw ranges. */
class MH_LOTTE_API SceneStaticMesh : public SceneNode {
public:
	SceneStaticMesh();
	explicit SceneStaticMesh(std::shared_ptr<const SceneMeshResource> resource,
			std::shared_ptr<const SceneMaterial> material = {}, std::string name = {});
	~SceneStaticMesh() override = default;

	void setMeshResource(std::shared_ptr<const SceneMeshResource> resource);
	[[nodiscard]] const std::shared_ptr<const SceneMeshResource>& meshResource() const noexcept
	{
		return resource_;
	}
	void setMaterial(std::shared_ptr<const SceneMaterial> material) noexcept
	{
		material_ = std::move(material);
	}
	[[nodiscard]] const std::shared_ptr<const SceneMaterial>& material() const noexcept
	{
		return material_;
	}
	[[nodiscard]] const std::vector<Gfx::MeshDrawRange>& ranges() const noexcept { return ranges_; }
	void setRanges(std::vector<Gfx::MeshDrawRange> ranges) { ranges_ = std::move(ranges); }
	/**
	 * @brief Sets an explicit local-space bounding box to avoid rescanning a shared mesh.
	 * @param bounds Tight local-space box for this node.
	 */
	void setLocalBoundsOverride(const Elv::Util::Aabb& bounds) noexcept;
	/// @brief Clears any explicit local bounds override and falls back to the mesh bounds.
	void clearLocalBoundsOverride() noexcept;
	/// @brief True when an explicit local bounds override is active.
	[[nodiscard]] bool hasLocalBoundsOverride() const noexcept { return hasLocalBoundsOverride_; }
	void accept(SceneVisitor& visitor) override;
	[[nodiscard]] Elv::Util::Aabb localBounds() const noexcept override;
	void refreshWorldBounds() const noexcept override;

private:
	std::shared_ptr<const SceneMeshResource> resource_;
	std::shared_ptr<const SceneMaterial> material_;
	std::vector<Gfx::MeshDrawRange> ranges_;
	Elv::Util::Aabb localBoundsOverride_ {};
	bool hasLocalBoundsOverride_ = false;
};

/** @brief Static mesh leaf carrying the existing per-mesh morph-target weights. */
class MH_LOTTE_API SceneMorphNode : public SceneStaticMesh {
public:
	SceneMorphNode();
	explicit SceneMorphNode(std::shared_ptr<const SceneMeshResource> resource,
			std::shared_ptr<const SceneMaterial> material = {},
			std::shared_ptr<Gfx::MorphTargetSet> morphTargets = {}, std::string name = {});
	~SceneMorphNode() override = default;

	void setMorphTargets(std::shared_ptr<Gfx::MorphTargetSet> morphTargets) noexcept
	{
		morphTargets_ = std::move(morphTargets);
	}
	[[nodiscard]] const std::shared_ptr<Gfx::MorphTargetSet>& morphTargets() const noexcept
	{
		return morphTargets_;
	}

private:
	std::shared_ptr<Gfx::MorphTargetSet> morphTargets_;
};

/** @brief Instanced mesh leaf: shared mesh resource plus `Gfx::InstanceRecord` batch. */
class MH_LOTTE_API SceneInstancedMesh : public SceneNode {
public:
	SceneInstancedMesh();
	explicit SceneInstancedMesh(std::shared_ptr<const SceneMeshResource> resource,
			std::shared_ptr<const SceneMaterial> material = {},
			std::span<const Gfx::InstanceRecord> instances = {}, std::string name = {});
	~SceneInstancedMesh() override = default;

	void setMeshResource(std::shared_ptr<const SceneMeshResource> resource);
	[[nodiscard]] const std::shared_ptr<const SceneMeshResource>& meshResource() const noexcept
	{
		return resource_;
	}
	void setMaterial(std::shared_ptr<const SceneMaterial> material) noexcept
	{
		material_ = std::move(material);
	}
	[[nodiscard]] const std::shared_ptr<const SceneMaterial>& material() const noexcept
	{
		return material_;
	}
	void setInstances(std::span<const Gfx::InstanceRecord> instances);
	/** @brief Morph targets an instanced draw applies to every instance, or null. */
	void setMorphTargets(std::shared_ptr<Gfx::MorphTargetSet> morphTargets) noexcept
	{
		morphTargets_ = std::move(morphTargets);
	}
	[[nodiscard]] const std::shared_ptr<Gfx::MorphTargetSet>& morphTargets() const noexcept
	{
		return morphTargets_;
	}
	/** @brief First vertex of the morph range in the mesh's vertex buffer. */
	void setMorphVertexBase(std::uint32_t base) noexcept { morphVertexBase_ = base; }
	[[nodiscard]] std::uint32_t morphVertexBase() const noexcept { return morphVertexBase_; }
	[[nodiscard]] const std::vector<Gfx::InstanceRecord>& instances() const noexcept
	{
		return instances_;
	}
	[[nodiscard]] std::uint64_t instancesRevision() const noexcept { return instancesRevision_; }
	[[nodiscard]] const std::vector<Gfx::MeshDrawRange>& ranges() const noexcept { return ranges_; }
	void setRanges(std::vector<Gfx::MeshDrawRange> ranges) { ranges_ = std::move(ranges); }
	void accept(SceneVisitor& visitor) override;
	[[nodiscard]] Elv::Util::Aabb localBounds() const noexcept override;
	void refreshWorldBounds() const noexcept override;

private:
	std::shared_ptr<const SceneMeshResource> resource_;
	std::shared_ptr<const SceneMaterial> material_;
	std::vector<Gfx::InstanceRecord> instances_;
	std::vector<Gfx::MeshDrawRange> ranges_;
	std::uint64_t instancesRevision_ = 1;
	std::shared_ptr<Gfx::MorphTargetSet> morphTargets_;
	std::uint32_t morphVertexBase_ = 0u;
};

/** @brief Camera node: projection settings and a local/world pose. */
class MH_LOTTE_API SceneCamera : public SceneNode {
public:
	enum class Projection : std::uint8_t { Perspective, Orthographic };

	SceneCamera();
	explicit SceneCamera(std::string name);
	~SceneCamera() override = default;

	void setPerspective(float fovYRadians, float aspect, float nearPlane, float farPlane);
	void setOrthographic(float left, float right, float bottom, float top, float nearPlane,
			float farPlane);
	[[nodiscard]] Projection projection() const noexcept { return projection_; }
	[[nodiscard]] float fovY() const noexcept { return fovY_; }
	[[nodiscard]] float aspect() const noexcept { return aspect_; }
	[[nodiscard]] float nearPlane() const noexcept { return nearPlane_; }
	[[nodiscard]] float farPlane() const noexcept { return farPlane_; }
	[[nodiscard]] Gfx::Camera makeCamera(const Gfx::ClipSpaceConventions& conventions,
			float overrideAspect = 0.0f) const;
	void accept(SceneVisitor& visitor) override;

private:
	Projection projection_ = Projection::Perspective;
	float fovY_ = 1.0471975512f;
	float aspect_ = 1.0f;
	float nearPlane_ = 0.1f;
	float farPlane_ = 1000.0f;
	float left_ = -1.0f;
	float right_ = 1.0f;
	float bottom_ = -1.0f;
	float top_ = 1.0f;
};


/** @brief Light node: scene-side light data converted to Lotte's GPU light block by the adapter. */
class MH_LOTTE_API SceneLight : public SceneNode {
public:
	enum class Kind : std::uint8_t { Directional, Point, Spot };

	SceneLight();
	explicit SceneLight(Kind kind, std::string name = {});
	~SceneLight() override = default;

	[[nodiscard]] Kind kind() const noexcept { return kind_; }
	void setKind(Kind kind) noexcept { kind_ = kind; }
	[[nodiscard]] const glm::fvec3& colour() const noexcept { return colour_; }
	void setColour(const glm::fvec3& colour) noexcept { colour_ = colour; }
	[[nodiscard]] float intensity() const noexcept { return intensity_; }
	void setIntensity(float intensity) noexcept { intensity_ = intensity; }
	[[nodiscard]] float range() const noexcept { return range_; }
	void setRange(float range) noexcept { range_ = range; }
	[[nodiscard]] float innerCone() const noexcept { return innerCone_; }
	void setInnerCone(float radians) noexcept { innerCone_ = radians; }
	[[nodiscard]] float outerCone() const noexcept { return outerCone_; }
	void setOuterCone(float radians) noexcept { outerCone_ = radians; }
	void accept(SceneVisitor& visitor) override;

private:
	Kind kind_ = Kind::Directional;
	glm::fvec3 colour_ { 1.0f, 1.0f, 1.0f };
	float intensity_ = 1.0f;
	float range_ = 10.0f;
	float innerCone_ = 0.5235987756f;
	float outerCone_ = 0.7853981634f;
};

/** @brief Root group plus the optional embedder physics seam and node lookup. */
class MH_LOTTE_API SceneGraph : public SceneGroup {
public:
	SceneGraph();
	~SceneGraph() override = default;

	void setPhysics(std::shared_ptr<ScenePhysics> physics);
	[[nodiscard]] ScenePhysics* physics() const noexcept { return physics_.get(); }
	[[nodiscard]] const std::shared_ptr<ScenePhysics>& physicsShared() const noexcept
	{
		return physics_;
	}

	/** @brief Attaches @p node through the configured physics backend; returns 0 if absent. */
	ScenePhysicsBodyId attachPhysics(SceneNode& node, bool kinematic = false);
	/** @brief Detaches @p node from the physics backend and clears its binding. */
	void detachPhysics(SceneNode& node);
	/** @brief Calls the backend step then sync (no-op without a backend). */
	void stepPhysics(const SceneUpdateContext& context);
	/** @brief Runs the update visitor over the graph (world matrices + node updates). */
	void updateGraph(const SceneUpdateContext& context);

	[[nodiscard]] SceneNode* findNode(SceneNodeId id) const noexcept;
	void accept(SceneVisitor& visitor) override;

private:
	static SceneNode* findNodeIn(SceneNode& node, SceneNodeId id) noexcept;
	std::shared_ptr<ScenePhysics> physics_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENENODE_HPP

