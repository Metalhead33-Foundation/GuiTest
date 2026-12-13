#ifndef LTETEXTUREVIEW_HPP
#define LTETEXTUREVIEW_HPP
/**
 * @file LteTextureView.hpp
 * @brief A display-only leaf that presents a texture rectangle.
 *
 * This is the consumer half of the render-surface seam. It knows a `GuiTextureBinding`, a source
 * window and how to fit that window into its widget rectangle; it does **not** know whether the
 * texture came from a 3D scene, a 2D render target, a cached icon atlas or a decoded PNG.
 *
 * A `TextureView` never renders a surface itself. A live `RenderSurface` is rendered during the
 * frame's surface prepass, and this widget samples the resulting image from the GUI batch. Calling
 * a render pass from `render()` would split the GUI batch around a Kaldi state change; see
 * `docs/gui/RENDER_SURFACES.md`.
 *
 * @section lte_texture_view_fit Fitting and UV windows
 *
 * The default is `Stretch`: the source window fills the widget rectangle. `Contain` preserves the
 * source aspect and leaves spare space, while `Cover` fills the rectangle and crops the source
 * window. `sourceSize` is the source's pixel size; without it the view cannot preserve an aspect
 * and treats the source window as square.
 *
 * `flipV` exists because a render target's row zero is its bottom edge in the HAL's clip space,
 * while the GUI's top-left corner is the window's row zero. A plain decoded texture normally wants
 * `false`; a `RenderSurface` presenter wants `true`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief How a texture window is fitted into the widget rectangle. */
enum class TextureFit : std::uint8_t {
	Stretch, /**< Fill the rectangle, changing the source aspect. */
	Contain, /**< Preserve the source aspect and leave letterbox space. */
	Cover    /**< Preserve the source aspect, fill the rectangle and crop the source. */
};

/** @brief Name of a @ref TextureFit, or `nullptr` past the last entry. */
MH_LOTTE_API const char* textureFitName(TextureFit fit) noexcept;

/**
 * @brief A non-interactive image leaf.
 *
 * The widget holds no GPU resource and no render target: it is a view of a texture binding. Its
 * rectangle, z-index, clipping, visibility and hit-testing are the normal `Widget` rules.
 */
class MH_LOTTE_API TextureView : public Widget {
public:
	/** @brief Creates an empty view with no texture. */
	TextureView();
	/** @brief Creates a view bound to @p binding. */
	explicit TextureView(GuiTextureBinding binding);

	/// @name Texture
	///@{
	/** @brief The texture and sampler this view samples. */
	const GuiTextureBinding& binding() const noexcept { return textureBinding; }
	/** @brief Replaces the texture and sampler. */
	void setBinding(GuiTextureBinding value) noexcept { textureBinding = value; }

	/** @brief The normalized source window; the default is the whole texture. */
	const TextureCoordDuo& sourceWindow() const noexcept { return window; }
	/** @brief Replaces the normalized source window. */
	void setSourceWindow(const TextureCoordDuo& value) noexcept { window = value; }
	/** @brief Restores the default `(0,0)`-`(1,1)` source window. */
	void clearSourceWindow() noexcept;
	///@}

	/// @name Presentation
	///@{
	/** @brief Source size in pixels, used by `Contain` and `Cover`. */
	const glm::fvec2& sourceSize() const noexcept { return sourcePixels; }
	/** @brief Replaces the source size; non-positive axes are ignored by the fit math. */
	void setSourceSize(const glm::fvec2& value) noexcept { sourcePixels = value; }

	/** @brief How the source window is fitted into the widget rectangle. */
	TextureFit fit() const noexcept { return fitMode; }
	/** @brief Replaces the fitting mode. */
	void setFit(TextureFit value) noexcept { fitMode = value; }

	/** @brief Whether the source's V axis is flipped for presentation. */
	bool flipV() const noexcept { return flipVertical; }
	/** @brief Sets the V flip; see the file documentation for when it is needed. */
	void setFlipV(bool value) noexcept { flipVertical = value; }

	/** @brief Tint applied to the sampled texture. */
	const glm::fvec4& tint() const noexcept { return tintColour; }
	/** @brief Replaces the tint. */
	void setTint(const glm::fvec4& value) noexcept { tintColour = value; }
	///@}

	/// @name Widget
	///@{
	/** @brief Display-only: a click is not consumed. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Submits one textured quad, fitted and V-flipped as configured. */
	void render(GuiRenderer& renderer) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation; a live surface is advanced by its owner's prepass. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Texture and sampler sampled by every submission. */
	GuiTextureBinding textureBinding {};
	/** @brief Normalized source rectangle. */
	TextureCoordDuo window {};
	/** @brief Source size in pixels for aspect-preserving fits. */
	glm::fvec2 sourcePixels { 1.0f, 1.0f };
	/** @brief Fitting policy. */
	TextureFit fitMode = TextureFit::Stretch;
	/** @brief Whether V is flipped for presentation. */
	bool flipVertical = false;
	/** @brief Colour multiplier applied to the texture. */
	glm::fvec4 tintColour { 1.0f };
};

} // namespace Gui
} // namespace Lotte

#endif // LTETEXTUREVIEW_HPP
