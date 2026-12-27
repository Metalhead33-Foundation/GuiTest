#ifndef SANDBOX_SCENESURFACE_HPP
#define SANDBOX_SCENESURFACE_HPP
/**
 * @file SceneSurface.hpp
 * @brief The 3D scene view contract the Sandbox's application code talks to.
 *
 * `GameSystem` opens a scene, pumps it while it loads, moves its camera and picks in it. Those
 * four things do not care where the geometry came from: a glTF document streamed through the
 * asset pipeline, a BSP level read by the BSP plugin, or the next map format a plugin adds. This
 * header is that shared surface - `Lotte::Gfx::RenderSurface` (the image producer) plus the
 * handful of scene operations the application performs on it.
 *
 * @section sandbox_scenesurface_implementations Implementations
 *
 * | View | Scene |
 * |---|---|
 * | `GltfSceneView` | glTF documents, the built-in water viewer, the level demos |
 * | `BspScene` | one IBSP level read through `Plugins/Bsp`, culled per frame by its BSP tree |
 *
 * @note The two result types (`SceneProgress`, `ScenePickResult`) live here rather than inside
 *       `GltfSceneView` so that a second implementation does not have to depend on the first.
 *       `GltfSceneView::Progress` and `GltfSceneView::PickResult` are aliases of them, which is
 *       what keeps existing call sites spelling the qualified name valid.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteScreenSpaceDisplacement.hpp>
#include <Lotte/GFX/LteAutoExposure.hpp>
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Sandbox {

struct SceneCamera;

/** @brief One loading-screen snapshot. */
struct SceneProgress {
	float fraction = 0.0f;
	std::string stage;
	std::string detail;
	std::size_t assetsResident = 0;
	std::size_t assetsTotal = 0;
	std::size_t buildUnitsDone = 0;
	std::size_t buildUnitsTotal = 0;
	std::size_t texturesResident = 0;
	std::size_t texturesTotal = 0;
	std::uint64_t cpuBytes = 0;
	std::uint64_t gpuBytes = 0;
	std::uint64_t cpuBudget = 0;
	std::uint64_t gpuBudget = 0;
	bool ready = false;
	bool failed = false;
};

/** @brief The result of one screen-space pick through the scene camera. */
struct ScenePickResult {
	bool hit = false;
	std::string node;
	std::string material;
	std::uint32_t primitive = 0;
	glm::vec3 point { 0.0f };
	float distance = 0.0f;
	/// @brief Scene draw/item indices of the hit; valid when @ref hit is true.
	std::size_t draw = 0;
	std::size_t item = 0;
};

/**
 * @brief A 3D scene view: a render surface plus the operations the application performs on it.
 *
 * The `RenderSurface` half (`isValid`, `size`, `resize`, `render`, `presentImage`,
 * `revision`) comes from Lotte; this interface adds what "opening a scene" means in the
 * Sandbox: pumping it while it loads, moving its camera, picking in it.
 */
class SceneSurface : public Lotte::Gfx::RenderSurface {
public:
	/** @brief Pumps loading work; call once per frame. */
	virtual void update(float deltaSeconds) = 0;
	/** @brief True once the scene can be drawn. */
	[[nodiscard]] virtual bool isReady() const noexcept = 0;
	/** @brief True when loading failed; @ref error says why. */
	[[nodiscard]] virtual bool failed() const noexcept = 0;
	/** @brief The failure message, empty while the scene is fine. */
	[[nodiscard]] virtual const std::string& error() const noexcept = 0;
	/** @brief The loading snapshot (a scene that loads synchronously reports `ready` at once). */
	[[nodiscard]] virtual const SceneProgress& progress() const noexcept = 0;
	/** @brief The view's camera. */
	[[nodiscard]] virtual SceneCamera& camera() noexcept = 0;
	/** @brief The view's camera. */
	[[nodiscard]] virtual const SceneCamera& camera() const noexcept = 0;
	/** @brief Suggested walk speed in world units per second for this scene's scale. */
	[[nodiscard]] virtual float moveSpeed() const noexcept = 0;
	/** @brief Triangles the last frame submitted. */
	[[nodiscard]] virtual std::uint32_t triangles() const noexcept = 0;
	/** @brief Draw calls the last frame recorded. */
	[[nodiscard]] virtual std::size_t drawCount() const noexcept = 0;
	/**
	 * @brief Picks at @p pixel and stores the hit as the selected item for the outline mask.
	 * @param pixel Pixel position, origin at the target's top-left corner.
	 * @param viewport Target size in pixels.
	 * @return The pick result; a miss clears the selection.
	 */
	virtual ScenePickResult select(glm::fvec2 pixel, glm::fvec2 viewport) = 0;
	/** @brief Clears the selection outline. */
	virtual void clearSelection() noexcept = 0;
	/** @brief True when an item is selected for the outline. */
	[[nodiscard]] virtual bool hasSelection() const noexcept = 0;
	/** @brief The last auto-exposure readback; `valid` false when there is none. */
	[[nodiscard]] virtual Lotte::Gfx::ExposureState exposureState() const noexcept = 0;
	/** @brief Updates Screen Space Displacement settings on the scene's HDR chain. */
	virtual void setScreenSpaceDisplacement(
		const Lotte::Gfx::ScreenSpaceDisplacementSettings&)
	{
	}
	/** @brief Current Screen Space Displacement settings. */
	[[nodiscard]] virtual Lotte::Gfx::ScreenSpaceDisplacementSettings screenSpaceDisplacement()
		const noexcept
	{
		return Lotte::Gfx::ScreenSpaceDisplacementSettings {};
	}
};

} // namespace Sandbox

#endif // SANDBOX_SCENESURFACE_HPP
