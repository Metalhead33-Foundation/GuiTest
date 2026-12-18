#ifndef SANDBOX_RENDERSURFACEVIEW_HPP
#define SANDBOX_RENDERSURFACEVIEW_HPP
/**
 * @file RenderSurfaceView.hpp
 * @brief The Sandbox bridge between a GPU render surface and a GUI texture view.
 *
 * `RenderSurfaceView` is deliberately not part of Lotte's GUI library: it is the one place in the
 * playground that knows both a `Lotte::Gfx::RenderSurface` and a GUI widget. It owns no GPU
 * resource itself; it borrows a surface, sizes its target to the widget's rectangle, and refreshes
 * the `TextureView` binding after the surface has rendered.
 *
 * Rendering is a **prepass**, not part of `TextureView::render()`. `GameSystem` calls
 * `prepare()` before the GUI paint pass and restores the default framebuffer/depth state once
 * afterwards. This is what keeps the GUI batch intact.
 */
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <Lotte/Gui/Controls/LteTextureView.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Sandbox {

/**
 * @brief A live or cached surface presented as one GUI image.
 *
 * A live view renders every prepass (a rotating character); a cached view re-renders only when the
 * surface's revision changes (a static preview). The caller decides which policy applies.
 */
class RenderSurfaceView : public Lotte::Gui::TextureView {
public:
	/** @brief Creates a view with no surface. */
	RenderSurfaceView();
	/** @brief Creates a view presenting @p surface. */
	explicit RenderSurfaceView(std::shared_ptr<Lotte::Gfx::RenderSurface> surface);

	/** @brief The surface this view presents, or null. */
	const std::shared_ptr<Lotte::Gfx::RenderSurface>& surface() const noexcept { return renderSurface; }
	/** @brief Replaces the surface and invalidates the cached revision. */
	void setSurface(std::shared_ptr<Lotte::Gfx::RenderSurface> value) noexcept;

	/** @brief True when every prepass renders the surface. */
	bool live() const noexcept { return liveSurface; }
	/** @brief Sets the live/cached policy. */
	void setLive(bool value) noexcept { liveSurface = value; }

	/** @brief True when the surface target follows the widget rectangle. */
	bool autoResize() const noexcept { return resizeToWidget; }
	/** @brief Enables or disables target resizing from the widget rectangle. */
	void setAutoResize(bool value) noexcept { resizeToWidget = value; }

	/**
	 * @brief Renders the surface if it is due and refreshes the texture binding.
	 * @return True when the surface recorded a new image, false when it was skipped/cached.
	 *
	 * Must be called before the GUI paint pass. It leaves the surface's target bound; the frame
	 * composer restores the window and depth state after all surface prepasses.
	 */
	bool prepare();

private:
	/** @brief Shared surface, or null. */
	std::shared_ptr<Lotte::Gfx::RenderSurface> renderSurface;
	/** @brief Render every prepass, or only when the revision changes. */
	bool liveSurface = true;
	/** @brief Match the surface target to the widget's pixel rectangle. */
	bool resizeToWidget = true;
	/** @brief Revision last presented; zero means "never". */
	std::uint64_t lastRevision = 0u;
};

} // namespace Sandbox

#endif // SANDBOX_RENDERSURFACEVIEW_HPP
