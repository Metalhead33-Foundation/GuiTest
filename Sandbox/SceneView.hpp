#ifndef SANDBOX_SCENEVIEW_HPP
#define SANDBOX_SCENEVIEW_HPP
/**
 * @file SceneView.hpp
 * @brief The Sandbox's 3D scene: one camera, one reference floor, one draw.
 *
 * "New Game" opens this. It is deliberately empty of content - a checkerboard floor and a sky clear
 * - because it exists to demonstrate that the renderer, the depth buffer and the free-fly camera
 * work, not to ship a level. It is also built entirely out of parts the engine already has: a
 * `Gfx::RenderTarget` for colour and depth, the engine's `Gfx::ForwardPass` for the draw, and
 * `Gfx::Camera` for the projection. Nothing here is a second renderer.
 *
 * @section sandbox_sceneview_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the pass, its depth test and its pipeline | `Gfx::ForwardPass` | a second surface renderer |
 * | vertex and index buffers | `Gfx::MeshData`, `uploadMesh`, `MeshView` | a second stride recorder |
 * | the projection | `Gfx::Camera` + `ClipSpaceConventions` | a hand-rolled perspective |
 * | the target | `Gfx::RenderTarget` / `RenderPassScope` | a second framebuffer |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace Lotte {
namespace Gfx {
class KaldiContext;
}
} // namespace Lotte

namespace Sandbox {

/**
 * @brief A first-person camera: a position, a yaw and a pitch.
 *
 * Deliberately not a physics body: the Sandbox flies, it does not walk. Collision, gravity and step
 * offsets are a game's job, and a demo that pretended to have them would be mistaken for one.
 */
struct SceneCamera {
	/// @brief Eye position, world space (Y up).
	glm::fvec3 position { 0.0f, 96.0f, 224.0f };
	/// @brief Rotation about Y, radians; `0` looks down `-Z`.
	float yaw = 0.0f;
	/// @brief Rotation about X, radians; positive looks up, clamped just short of vertical.
	float pitch = -0.10f;
	/// @brief Vertical field of view, radians.
	float fovY = 1.1f;

	/** @brief The unit forward vector the camera looks along. */
	[[nodiscard]] glm::fvec3 forward() const noexcept;
	/** @brief The unit right vector, in the camera's horizontal plane. */
	[[nodiscard]] glm::fvec3 right() const noexcept;
	/** @brief The unit up vector. */
	[[nodiscard]] glm::fvec3 up() const noexcept;
	/**
	 * @brief Moves the camera in its own frame.
	 * @param forwardDistance,rightDistance,upDistance Distances along each axis, in world units.
	 */
	void move(float forwardDistance, float rightDistance, float upDistance) noexcept;
	/** @brief Applies a look delta in radians, clamping the pitch. */
	void look(float yawDelta, float pitchDelta) noexcept;
};

/**
 * @brief The empty 3D scene: a reference floor drawn into an offscreen colour+depth target.
 *
 * Move-only, like every recorder in this tree. The colour image is handed back so the shell can
 * present it as one textured quad and draw the interface on top.
 *
 * It also implements `Lotte::Gfx::RenderSurface`: the colour/depth target and the forward pass
 * are the first concrete producer behind that interface. A nested view can share the same image
 * through a GUI `TextureView`; the full-window case remains a root composition stage and does not
 * become a widget.
 */
class SceneView : public Lotte::Gfx::RenderSurface {
public:
	/** @brief Creates an empty, invalid view. */
	SceneView();
	~SceneView();
	SceneView(const SceneView&) = delete;
	SceneView& operator=(const SceneView&) = delete;
	SceneView(SceneView&&) noexcept;
	SceneView& operator=(SceneView&&) noexcept;

	/**
	 * @brief Builds the floor and every resource the scene needs.
	 * @param context The Kaldi context the frame renders through.
	 * @param width,height Target size in pixels.
	 * @param deferred Use the Tier-5 deferred pass + HDR resolve instead of Forward+.
	 * @return The view; @ref error says why it is invalid.
	 */
	[[nodiscard]] static SceneView create(Lotte::Gfx::KaldiContext& context, std::uint16_t width,
										  std::uint16_t height, bool deferred = false);

	/// @brief True when the pass, the mesh and the target exist.
	[[nodiscard]] bool isValid() const noexcept override;
	/// @brief Why @ref create failed, or empty.
	[[nodiscard]] const std::string& error() const noexcept { return error_; }
	/// @brief The offscreen target's colour image, for the shell to present.
	[[nodiscard]] Kld::HandleId colourImage() const noexcept { return target_.colorImage().id(); }
	/// @brief The final sampleable colour image (the same image @ref colourImage returns).
	[[nodiscard]] Kld::HandleId presentImage() const noexcept override { return colourImage(); }
	/// @brief Target size in pixels.
	[[nodiscard]] glm::uvec2 size() const noexcept override
	{
		return glm::uvec2(target_.width(), target_.height());
	}
	/// @brief Target width in pixels.
	[[nodiscard]] std::uint16_t width() const noexcept { return target_.width(); }
	/// @brief Target height in pixels.
	[[nodiscard]] std::uint16_t height() const noexcept { return target_.height(); }
	/// @brief Revision, bumped when a resize replaces the colour image.
	[[nodiscard]] std::uint64_t revision() const noexcept override { return revision_; }
	/// @brief The camera the scene renders with; the caller edits it directly.
	[[nodiscard]] SceneCamera& camera() noexcept { return camera_; }
	/// @brief The camera the scene renders with.
	[[nodiscard]] const SceneCamera& camera() const noexcept { return camera_; }
	/// @brief Triangles the floor is made of.
	[[nodiscard]] std::uint32_t triangles() const noexcept { return triangles_; }

	/**
	 * @brief Recreates the offscreen target for a new window size.
	 * @param width,height New extents in pixels; zero is ignored.
	 */
	void resize(std::uint16_t width, std::uint16_t height);
	/** @brief Interface overload; delegates to the two-axis form. */
	void resize(glm::uvec2 targetSize) override
	{
		resize(static_cast<std::uint16_t>(targetSize.x),
			   static_cast<std::uint16_t>(targetSize.y));
	}

	/**
	 * @brief Records the scene's pass into the offscreen target.
	 * @throws std::logic_error When the view is invalid.
	 *
	 * The pass clears to the sky, enables the depth test and draws the floor. It leaves its target
	 * bound; the shell restores the window and the interface state afterwards.
	 */
	void render() override;

private:
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	Lotte::Gfx::RenderTarget target_;
	Lotte::Gfx::ForwardPass pass_;
	bool deferredEnabled_ = false;
	std::unique_ptr<Lotte::Gfx::DeferredPass> deferredPass_;
	std::unique_ptr<Lotte::Gfx::HdrChain> deferredHdr_;
	Lotte::Gfx::GradeSettings deferredGrade_;
	std::unique_ptr<Lotte::Gfx::MeshData> mesh_;
	Lotte::Gfx::UploadedMesh uploaded_;
	Lotte::Gfx::MeshView meshView_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Material::SurfaceConstants surface_;
	SceneCamera camera_;
	std::string error_;
	std::uint32_t triangles_ = 0;
	/** @brief Presentation revision; a resize changes the colour-image handle. */
	std::uint64_t revision_ = 1u;
};

} // namespace Sandbox

#endif // SANDBOX_SCENEVIEW_HPP
