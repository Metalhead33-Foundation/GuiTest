#ifndef LTESCENESKIN_HPP
#define LTESCENESKIN_HPP
/**
 * @file LteSceneSkin.hpp
 * @brief The joint-to-palette playback bridge: a scene node that composes a `SkinPalette` from
 *        its joints' world transforms.
 *
 * Hard skinning needs one matrix per joint per frame - `jointWorld * inverseBind` - and the
 * vertex shader reads it by joint index. Every piece of that existed separately:
 * `Gfx::SkinPalette` owns the composition, `Asset::buildSkinPalette` fills a palette from a
 * glTF skin's inverse bind accessor, and `Gfx::ForwardPass`'s skinned `record()` binds the SSBO.
 * What was missing was the per-frame link between an **animated joint node** and that palette: a
 * scene-side record that names the joints, carries their bind matrices and recomposes the
 * palette whenever a joint moved. This header is that record.
 *
 * @section lte_scene_skin_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | skinning matrix composition | `Gfx::SkinPalette` (`GFX/LteSkinPalette.hpp`) | a second `jointWorld * inverseBind` |
 * | node identity and hierarchy | `SceneNode`, `SceneUpdateContext` (`Scene/LteSceneNode.hpp`) | a second transform or clock |
 * | world transform refresh | `SceneNode::refreshWorldTransform` | a private ancestor walk |
 * | joint order and bind matrices | `Asset::GltfSkin`, `Asset::readInverseBindMatrices` (`Plugins/Gltf/LteGltfMesh.hpp`) | a second skin record |
 *
 * @section lte_scene_skin_semantics The glTF semantics it follows
 *
 * The joint list **is** the skin's joint order: a `JOINTS_0` component holds an index into it,
 * so a joint appended at the end never renumbers the others. The palette entry for joint `j` is
 * `jointWorld_j * inverseBind_j`, and the mesh node's own transform is deliberately **not** part
 * of it - glTF ignores the referencing node's transform for a skinned mesh, because the joint
 * world transforms already carry the scene transform. A skin whose document omits its inverse
 * bind matrices binds identity, which is the specification's "the bind pose is the node's own".
 *
 * @section lte_scene_skin_ordering Ordering
 *
 * `update()` refreshes each joint's world transform itself
 * (`SceneNode::refreshWorldTransform`, which walks the ancestors), so the node is
 * order-independent inside a traversal: a visitor may reach it before the joints it names and
 * it still composes this frame's pose. The palette is recomposed only when a joint's world
 * matrix actually changed; `SceneSkinNode::revision()` reports that, which is what a CPU
 * skinning consumer compares to decide whether to deform the vertices again.
 *
 * @section lte_scene_skin_consumers Who reads the palette
 *
 * Two consumers, and neither adds a second data model:
 *
 * - a **GPU skinned draw** uploads `palette().bytes()` through `Gfx::UploadedSkinPalette` and
 *   binds it through `Gfx::ForwardPass`'s skinned `record()` overload;
 * - a **CPU bake** (the Sandbox's world-space vertex ranges, a test, a tool) reads
 *   `palette().matrices()` and blends the four influences itself, exactly as
 *   `lambert_skinned.vert.hlsl` does in the shader.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Scene {

/**
 * @brief Joint-to-palette bridge: composes `jointWorld * inverseBind` for its joints each update.
 *
 * A leaf node: it has no children and describes no bounds. Attach it anywhere in the graph that
 * the update traversal visits (the scene root is the natural place); the joints may live
 * anywhere else, because @ref update refreshes them itself.
 */
class MH_LOTTE_API SceneSkinNode : public SceneNode
{
  public:
	SceneSkinNode();
	/** @param name Node name, usually the skin's name from the document. */
	explicit SceneSkinNode(std::string name);
	~SceneSkinNode() override = default;

	/**
	 * @brief Sets the joints, in the order the `JOINTS_0` indices address them.
	 * @param joints Joint nodes; a null entry is left at identity.
	 *
	 * The nodes are referenced, not owned: they belong to the scene graph the skin is bound to
	 * and a `shared_ptr` is held so the skin may be created before the clip that drives them is
	 * wired. Replacing the list resets the palette to identity and bumps @ref revision.
	 */
	void setJoints(std::vector<std::shared_ptr<SceneNode>> joints);

	/**
	 * @brief The joints, in palette order.
	 * @return The joint nodes.
	 */
	[[nodiscard]] const std::vector<std::shared_ptr<SceneNode>>& joints() const noexcept
	{
		return joints_;
	}

	/**
	 * @brief Sets the inverse bind matrices, one per joint, in the same order.
	 * @param inverseBinds Bind matrices; a list shorter than the joint list binds identity for
	 *        the joints it does not cover, and an empty list binds identity for all - which is
	 *        what glTF means by an absent `inverseBindMatrices` accessor.
	 *
	 * Replacing the list forces the next @ref update to recompose the palette and bumps
	 * @ref revision.
	 */
	void setInverseBindMatrices(std::vector<glm::mat4> inverseBinds);

	/**
	 * @brief The inverse bind matrices, in joint order.
	 * @return The bind matrices.
	 */
	[[nodiscard]] const std::vector<glm::mat4>& inverseBindMatrices() const noexcept
	{
		return inverseBindMatrices_;
	}

	/**
	 * @brief Recomposes the palette when a joint's world transform changed since the last call.
	 * @param context Frame context; unused - the joints carry the time-dependent state.
	 *
	 * Called by `updateScene`'s visitor (`SceneUpdateVisitor::beforeNode`). Calling it directly
	 * is equally valid: after moving joints by hand, or once when the skin is created to prime
	 * the bind pose.
	 */
	void update(const SceneUpdateContext& context) override;

	/**
	 * @brief Number of joints, i.e. the palette's size.
	 * @return The joint count.
	 */
	[[nodiscard]] std::uint32_t jointCount() const noexcept
	{
		return static_cast<std::uint32_t>(joints_.size());
	}

	/**
	 * @brief The palette to read this frame.
	 * @return The mutable palette.
	 */
	[[nodiscard]] Gfx::SkinPalette& palette() noexcept { return palette_; }

	/**
	 * @brief The palette as it was last written.
	 * @return The palette.
	 */
	[[nodiscard]] const Gfx::SkinPalette& palette() const noexcept { return palette_; }

	/**
	 * @brief The previous frame's skinning palette (for dynamic motion-vector passes).
	 * @return The snapshot captured before the most recent pose update.
	 */
	[[nodiscard]] const Gfx::SkinPalette& previousPalette() const noexcept
	{
		return previousPalette_;
	}

	/**
	 * @brief Copies the current @ref palette into @ref previousPalette.
	 *
	 * Call once per frame on skins whose joints did not move so dynamic velocity shaders emit
	 * zero skeletal motion on static frames.
	 */
	void rememberPreviousPalette();

	/**
	 * @brief A token that changes whenever the palette may differ.
	 * @return The revision, bumped by @ref setJoints, @ref setInverseBindMatrices and by every
	 *         @ref update that wrote a new matrix.
	 */
	[[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

  private:
	/// @brief Joints in `JOINTS_0` order; a null entry stays at identity.
	std::vector<std::shared_ptr<SceneNode>> joints_;
	/// @brief One bind matrix per joint, or empty for "all identity".
	std::vector<glm::mat4> inverseBindMatrices_;
	/// @brief `jointWorld * inverseBind` per joint, as of the last @ref update.
	Gfx::SkinPalette palette_;
	/// @brief Previous frame's palette snapshot for dynamic velocity computation.
	Gfx::SkinPalette previousPalette_;
	/// @brief The joint world matrices the palette was composed from, all-zero until the first
	///        update: a valid affine matrix always ends with the row `(0, 0, 0, 1)`.
	std::vector<glm::mat4> lastJointWorld_;
	/// @brief Bumped whenever the palette may have changed.
	std::uint64_t revision_ = 0;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENESKIN_HPP
