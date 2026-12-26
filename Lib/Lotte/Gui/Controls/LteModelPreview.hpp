#ifndef LTEMODELPREVIEW_HPP
#define LTEMODELPREVIEW_HPP
/**
 * @file LteModelPreview.hpp
 * @brief Ergonomic 3D turntable/character preview wrapper over @ref Lotte::Gfx::RenderSurface
 *        and @ref Lotte::Gui::TextureView.
 *
 * Follows the composition contract in `docs/gui/RENDER_SURFACES.md`: the host calls
 * @ref Lotte::Gui::ModelPreview::prepareSurface() during the frame's prepass before the GUI batch opens, while
 * @ref Lotte::Gui::ModelPreview::render() only draws the composed `TextureView` quad (with transparent backdrop by default).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <Lotte/Gui/Controls/LteTextureView.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Orbit camera framing state exposed by @ref Lotte::Gui::ModelPreview. */
struct ModelPreviewCameraState {
	/** @brief Horizontal orbit angle in radians. */
	float yawRadians = 0.0f;
	/** @brief Vertical pitch angle in radians. */
	float pitchRadians = 0.15f;
	/** @brief Orbit distance from target. */
	float distance = 3.0f;
	/** @brief Pan offset applied to the orbit target. */
	glm::fvec3 targetOffset { 0.0f };
	/** @brief Minimum allowed pitch angle in radians. */
	float minPitchRadians = -1.2f;
	/** @brief Maximum allowed pitch angle in radians. */
	float maxPitchRadians = 1.2f;
	/** @brief Minimum allowed orbit distance. */
	float minDistance = 0.5f;
	/** @brief Maximum allowed orbit distance. */
	float maxDistance = 12.0f;
};

/** @brief Named framing and lighting preset for @ref Lotte::Gui::ModelPreview. */
struct ModelPreviewPreset {
	std::string name;
	float yawRadians = 0.0f;
	float pitchRadians = 0.15f;
	float distance = 3.0f;
	glm::fvec3 targetOffset { 0.0f };
	std::string lightingPreset;
};

/** @brief Visual and gesture sensitivity settings for @ref Lotte::Gui::ModelPreview. */
struct ModelPreviewStyle {
	/** @brief Defaults to false so transparent render targets compose directly over UI chrome. */
	bool drawBackground = false;
	glm::fvec4 backgroundColour { 0.0f };
	glm::fvec4 borderColour { 0.0f };
	float borderWidth = 0.0f;
	float orbitSensitivity = 0.01f;
	float zoomSensitivity = 0.15f;
	float panSensitivity = 0.005f;
	float keyOrbitStep = 0.15f;
};

/** @brief Interactive orbit/zoom/pan preview widget presenting a @ref Lotte::Gfx::RenderSurface. */
class MH_LOTTE_API ModelPreview : public Widget {
public:
	ModelPreview();

	/// @name Surface prepass seam
	///@{
	void setSurface(std::shared_ptr<Gfx::RenderSurface> surface) noexcept;
	const std::shared_ptr<Gfx::RenderSurface>& surface() const noexcept { return surface_; }
	void setLive(bool live) noexcept { live_ = live; }
	bool live() const noexcept { return live_; }
	void setAutoResize(bool enabled) noexcept { autoResize_ = enabled; }
	bool autoResize() const noexcept { return autoResize_; }
	/**
	 * @brief Runs the surface prepass if due and refreshes the internal `TextureView` binding.
	 * @param sampler Optional Kaldi sampler handle bound alongside `presentImage()`.
	 * @return True when the surface rendered a fresh image.
	 */
	bool prepareSurface(Kld::HandleId sampler = 0);
	TextureView& textureView() noexcept { return view_; }
	const TextureView& textureView() const noexcept { return view_; }
	///@}

	/// @name Camera gestures and presets
	///@{
	void setCameraState(const ModelPreviewCameraState& state);
	const ModelPreviewCameraState& cameraState() const noexcept { return camera_; }
	void orbitBy(float dYawRadians, float dPitchRadians);
	void zoomBy(float deltaDistance);
	void panBy(glm::fvec2 delta);
	void applyPreset(const ModelPreviewPreset& preset);
	void setAutoRotateSpeed(float radiansPerSecond) noexcept { autoRotateSpeed_ = radiansPerSecond; }
	float autoRotateSpeed() const noexcept { return autoRotateSpeed_; }
	void advance(float deltaSeconds) { timedUpdate(deltaSeconds); }
	///@}

	const ModelPreviewStyle& modelPreviewStyle() const noexcept { return style_; }
	void setModelPreviewStyle(const ModelPreviewStyle& value) noexcept { style_ = value; }

	bool selectable() const noexcept override { return true; }
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		     std::uint8_t clicks) override;
	void onPointerMove(const glm::fvec2& offset) override;
	bool onWheel(float notches, const glm::fvec2& offset) override;
	bool keyPress(const KeyEvent& event) override;
	void render(GuiRenderer& renderer) override;
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}

	/** @brief Emitted whenever the orbit camera state changes. */
	Elv::Util::Signal<const ModelPreviewCameraState&> cameraChanged;
	/** @brief Emitted when @ref applyPreset() activates a non-empty lighting preset name. */
	Elv::Util::Signal<const std::string&> lightingPresetChanged;

protected:
	void timedUpdate(float deltaSeconds) override;

private:
	void clampCamera() noexcept;

	std::shared_ptr<Gfx::RenderSurface> surface_;
	TextureView view_;
	ModelPreviewCameraState camera_;
	ModelPreviewStyle style_;
	bool live_ = true;
	bool autoResize_ = true;
	bool dirty_ = true;
	std::uint64_t lastRevision_ = 0;
	float autoRotateSpeed_ = 0.0f;

	bool orbiting_ = false;
	bool panning_ = false;
	glm::fvec2 lastPointer_ { 0.0f };
};

} // namespace Gui
} // namespace Lotte

#endif // LTEMODELPREVIEW_HPP
