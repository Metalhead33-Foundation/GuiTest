#ifndef LTERENDERSURFACE_HPP
#define LTERENDERSURFACE_HPP
/**
 * @file LteRenderSurface.hpp
 * @brief The producer side of the 2D/3D composition seam.
 *
 * A render surface is anything that records its own drawing into a target and can hand the
 * result to the GUI as one sampleable image. It deliberately says nothing about how the image is
 * produced: a `SceneView` can draw a 3D scene, a future icon baker can draw one mesh once, and a
 * 2D surface can use a `GuiRenderer` into a target. The GUI only needs the image.
 *
 * @section lte_render_surface_contract Contract
 *
 * - `render()` records commands; it does not begin or submit a frame.
 * - The surface is responsible for ending its own render pass. A render surface that leaves its
 *   target bound is following the same contract `SceneView` has always followed; the host that
 *   composes the frame restores the window and depth state before the GUI pass.
 * - `presentImage()` is the **final sampleable** image. An HDR/effect chain must resolve to the
 *   LDR image the GUI should sample, not expose its intermediate HDR target.
 * - The image handle can change after `resize()`. A presenter must ask for it again; caching a
 *   handle across a resize is a stale-resource bug.
 *
 * The surface does **not** own its presentation widget. A nested 3D view is a GUI leaf that samples
 * this image; a full-screen scene is a root composition stage and may be presented without any
 * widget at all. That split is documented in `docs/gui/RENDER_SURFACES.md`.
 *
 * @section lte_render_surface_lifetime Lifetime
 *
 * A surface owns its `RenderTarget` (and, in a future implementation, its frame graph or scene
 * graph). A widget or frame composer shares the surface but must not outlive the Kaldi context and
 * resource factory that created it. `SceneView` is the first implementation.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <glm/glm.hpp>
#include <cstdint>

namespace Lotte {
namespace Gfx {

/**
 * @brief A producer of one presentable image, with optional internal depth/frame work.
 *
 * Implementations are concrete (a scene, an icon baker, a custom pass); the GUI layer never
 * subclasses this to paint arbitrary geometry. A `TextureView` presents the image as a normal GUI
 * leaf.
 */
class MH_LOTTE_API RenderSurface {
public:
	/** @brief Releases the surface through the interface. */
	virtual ~RenderSurface() = default;

	/** @brief True when the surface has the resources it needs to render. */
	[[nodiscard]] virtual bool isValid() const noexcept = 0;

	/** @brief Colour-target size in pixels. */
	[[nodiscard]] virtual glm::uvec2 size() const noexcept = 0;

	/**
	 * @brief Recreates the target for a new colour-target size.
	 * @param size Width and height in pixels; implementations may ignore a zero axis.
	 *
	 * A resize may replace the colour image. `presentImage()` must be queried again afterwards.
	 */
	virtual void resize(glm::uvec2 size) = 0;

	/**
	 * @brief Records the surface's rendering commands.
	 *
	 * The host calls this before the GUI paint pass, then restores the window/depth state. Calling
	 * it from inside a widget's `render()` would split a GUI batch around a render pass, which is
	 * exactly what the composition seam exists to prevent.
	 */
	virtual void render() = 0;

	/**
	 * @brief The final sampleable colour image the GUI should present.
	 *
	 * Zero when the surface is invalid or has not rendered yet. The handle may change after a
	 * resize; callers query it at presentation time rather than storing it indefinitely.
	 */
	[[nodiscard]] virtual Kld::HandleId presentImage() const noexcept = 0;

	/**
	 * @brief Monotonic revision for cached presenters.
	 *
	 * The default is one stable revision. A surface that can produce a genuinely new image while
	 * its size stays the same (an icon bake, a dirty preview) increments it; a live animated scene
	 * may simply always report a new value or let its host mark it live.
	 */
	[[nodiscard]] virtual std::uint64_t revision() const noexcept { return 1u; }
};

} // namespace Gfx
} // namespace Lotte

#endif // LTERENDERSURFACE_HPP
