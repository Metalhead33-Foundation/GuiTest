#ifndef SANDBOX_BSPSCENE_HPP
#define SANDBOX_BSPSCENE_HPP
/**
 * @file BspScene.hpp
 * @brief One IBSP level as a Sandbox scene: the plugin decides what is visible, this view draws it.
 *
 * The plugin (`Plugins/Bsp`) parses the level and culls a frame. This view owns what a renderer
 * owns: one vertex buffer uploaded once, **one index buffer rewritten every frame** from the
 * culler's `BspDrawList`, one `ForwardPass` draw per `(texture, lightmap)` batch, and a base
 * colour texture per batch decoded from the mounted archive. There is no draw per BSP node and no
 * static whole-map mesh (`Plugins/Bsp/README.md` says why).
 *
 * @section sandbox_bspscene_space Space
 *
 * The format is Z-up and this engine is Y-up, so the vertex buffer is rotated once at upload
 * (`(x, y, z) -> (x, z, -y)`) and the culler - which works in the level's own space - is handed
 * the view frustum and the eye rotated back by the inverse. Nothing else in the view sees the
 * difference, and the camera stays the Sandbox's Y-up `SceneCamera`.
 *
 * @section sandbox_bspscene_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the level and its culling | `Lotte::Bsp::BspMap`, `BspCuller`, `BspDrawList` | a second traversal |
 * | the pass and its pipeline | `Lotte::Gfx::ForwardPass` | a second surface renderer |
 * | the vertex layout and the mesh | `Lotte::Gfx::MeshData`, `VertexLayoutBuilder`, `MeshView` | a second stride |
 * | the camera and the frustum | `Sandbox::SceneCamera`, `Lotte::Gfx::Camera`, `Elv::Util::Frustum` | a second projection |
 * | the textures | `Lotte::Gfx::decodeImagePayload`, `ResourceFactory::createTexture2D` | a third image decoder |
 * | the target | `Lotte::Gfx::RenderTarget` | a second framebuffer |
 */
#include "SceneSurface.hpp"
#include "SceneView.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Bsp/LteBspCull.hpp>
#include <Bsp/LteBspMap.hpp>
#include <Bsp/LteBspShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {
class KaldiContext;
}
} // namespace Lotte

namespace Sandbox {

/**
 * @brief The BSP scene view: one level, one vertex buffer, an index buffer rewritten per frame.
 *
 * Unlike `GltfSceneView` the level loads synchronously - a file read, a parse and two buffer
 * creates - so @ref isReady is true the moment the view exists and @ref update does nothing.
 */
class BspScene : public SceneSurface {
public:
	BspScene();
	~BspScene() override;
	BspScene(const BspScene&) = delete;
	BspScene& operator=(const BspScene&) = delete;

	/**
	 * @brief Loads one level and creates its GPU resources.
	 * @param context Kaldi context; must outlive the view.
	 * @param io Mounted virtual filesystem carrying the level and its textures.
	 * @param levelPath Virtual path of the `.bsp` file.
	 * @param textureRoot Virtual directory the level's shader names resolve against (trailing
	 *        slash), for example `/rtcw/`: a surface named `textures/wall01` reads
	 *        `/rtcw/textures/wall01.tga` (or `.jpg`, `.png`).
	 * @param width,height Initial target size.
	 * @return The view; @ref isValid is false and @ref error says why when loading failed.
	 */
	[[nodiscard]] static std::unique_ptr<BspScene> create(Lotte::Gfx::KaldiContext& context,
			Elv::Io::System& io, const std::string& levelPath, const std::string& textureRoot,
			std::uint16_t width, std::uint16_t height);

	[[nodiscard]] bool isValid() const noexcept override;
	[[nodiscard]] glm::uvec2 size() const noexcept override;
	void resize(glm::uvec2 targetSize) override;
	void render() override;
	[[nodiscard]] Kld::HandleId presentImage() const noexcept override
	{
		return target_.colorImage().id();
	}
	[[nodiscard]] std::uint64_t revision() const noexcept override { return revision_; }

	/** @brief Nothing to pump: the level loaded when the view was created. */
	void update(float deltaSeconds) override;
	[[nodiscard]] bool isReady() const noexcept override { return ready_; }
	[[nodiscard]] bool failed() const noexcept override { return !error_.empty(); }
	[[nodiscard]] const std::string& error() const noexcept override { return error_; }
	[[nodiscard]] const SceneProgress& progress() const noexcept override { return progress_; }
	[[nodiscard]] SceneCamera& camera() noexcept override { return camera_; }
	[[nodiscard]] const SceneCamera& camera() const noexcept override { return camera_; }
	[[nodiscard]] float moveSpeed() const noexcept override { return moveSpeed_; }
	[[nodiscard]] std::uint32_t triangles() const noexcept override { return triangles_; }
	[[nodiscard]] std::size_t drawCount() const noexcept override { return drawCount_; }
	/** @brief Picking is not wired for a level yet: the call clears the selection and misses. */
	ScenePickResult select(glm::fvec2 pixel, glm::fvec2 viewport) override;
	void clearSelection() noexcept override;
	[[nodiscard]] bool hasSelection() const noexcept override { return false; }
	[[nodiscard]] Lotte::Gfx::ExposureState exposureState() const noexcept override
	{
		return Lotte::Gfx::ExposureState {};
	}

	/** @brief The parsed level. */
	[[nodiscard]] const Lotte::Bsp::BspMap& map() const noexcept { return map_; }
	/** @brief The last frame's culling result (for a HUD or a capture script). */
	[[nodiscard]] const Lotte::Bsp::BspDrawList& drawList() const noexcept { return drawList_; }
	/** @brief Batches whose base colour texture did not resolve in the archive. */
	[[nodiscard]] std::size_t unresolvedTextures() const noexcept { return unresolvedTextures_; }

private:
	/// @brief One batch's base colour texture: the decoded image's GPU handle, or none.
	struct BatchTexture {
		std::optional<Lotte::Texture> texture;
		Kld::HandleId handle = 0;
	};

	void loadShaders(Elv::Io::System& io, const std::string& textureRoot);
	void loadTextures(Elv::Io::System& io, const std::string& textureRoot);
	void buildVertexBuffer();
	/// @brief Rotates the world-space frustum and eye into the level's Z-up space.
	[[nodiscard]] static Elv::Util::Frustum toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept;
	/// @brief Rotates one engine-space point into the level's Z-up space.
	[[nodiscard]] static glm::vec3 toLevelSpace(const glm::vec3& point) noexcept;

	Lotte::Gfx::KaldiContext* context_ = nullptr;
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	Lotte::Gfx::RenderTarget target_;
	Lotte::Gfx::ForwardPass pass_;
	Lotte::Bsp::BspMap map_;
	Lotte::Bsp::BspShaderTable shaders_;
	Lotte::Bsp::BspCuller culler_;
	Lotte::Bsp::BspDrawList drawList_;
	std::optional<Lotte::Gfx::MeshData> vertexData_;
	Lotte::Gfx::MeshView meshView_;
	std::optional<Lotte::Buffer> vertexBuffer_;
	std::optional<Lotte::Buffer> indexBuffer_;
	std::vector<BatchTexture> batchTextures_;
	std::size_t unresolvedTextures_ = 0u;
	SceneCamera camera_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Material::SurfaceConstants surface_;
	std::uint64_t revision_ = 1u;
	std::uint32_t triangles_ = 0u;
	std::size_t drawCount_ = 0u;
	float moveSpeed_ = 320.0f;
	bool ready_ = false;
	std::string error_;
	SceneProgress progress_;
};

} // namespace Sandbox

#endif // SANDBOX_BSPSCENE_HPP

