#ifndef SANDBOX_BSPSCENE_HPP
#define SANDBOX_BSPSCENE_HPP
/**
 * @file BspScene.hpp
 * @brief One IBSP level as a Sandbox scene: the plugin decides what is visible, this view draws it
 *        through the same skybox, IBL, cascaded-shadow and HDR post-processing pipeline as the
 *        glTF scenes.
 *
 * The plugin (`Plugins/Bsp`) parses the level and culls a frame. This view owns what a renderer
 * owns: one vertex buffer uploaded once (`BspMap::vertices` followed by `BspCuller::extraVertices`),
 * **one dynamic index buffer rewritten every frame** from the culler's `BspDrawList`, one static
 * shadow index buffer for the three-cascade directional shadow pass, one `ForwardPass` PBR draw
 * per `(texture, lightmap)` batch into `HdrChain::sceneTarget()`, the shared cubemap skybox with
 * GPU-prefiltered IBL, and the HDR resolve (SSAO, bloom, ACES tonemapping, FXAA, dithering) into
 * the presented target.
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
 * | the level and its culling | `Lotte::Bsp::BspMap`, `BspCuller`, `BspDrawList`, `BspShaderTable` | a second traversal |
 * | the pass and its pipeline | `Lotte::Gfx::ForwardPass`, `ShadowPass` | a second surface/shadow renderer |
 * | skybox and IBL | `Lotte::Gfx::SkyboxPass`, `IblPrefilterPass` | a second sky or cubemap prefilter |
 * | directional shadows | `Lotte::Gfx::CascadeShadowAtlas`, `DirectionalShadowMap`, `computeCascades` | a second cascade splitter |
 * | HDR, SSAO, bloom, tonemap | `Lotte::Gfx::HdrChain`, `GradeSettings` | a second post chain |
 * | the vertex layout and the mesh | `Lotte::Gfx::MeshData`, `VertexLayoutBuilder`, `MeshView` | a second stride |
 * | the camera and the frustum | `Sandbox::SceneCamera`, `Lotte::Gfx::Camera`, `Elv::Util::Frustum` | a second projection |
 * | the textures | `Lotte::Gfx::decodeImagePayload`, `ResourceFactory::createTexture2D` | a third image decoder |
 * | the target | `Lotte::Gfx::RenderTarget` | a second framebuffer |
 */
#include "FancyWaterOverlay.hpp"
#include "SceneSurface.hpp"
#include "SceneView.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Bsp/LteBspCull.hpp>
#include <Bsp/LteBspMap.hpp>
#include <Bsp/LteBspShader.hpp>
#include <Lotte/GFX/LteColorGrading.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteHiZTrace.hpp>
#include <Lotte/GFX/LteIblPrefilter.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShadowCascades.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gfx {
class KaldiContext;
}
} // namespace Lotte

namespace Sandbox {

/**
 * @brief The BSP scene view: one level, one vertex buffer, an index buffer rewritten per frame,
 *        lit with the shared skybox, IBL, cascaded directional shadows and HDR post chain.
 *
 * Unlike `GltfSceneView` the level loads synchronously - a file read, a parse and buffer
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
	 * @param io Mounted virtual filesystem carrying the level, its textures, `.shader` scripts
	 *        and the shared skybox cubemap.
	 * @param levelPath Virtual path of the `.bsp` file.
	 * @param textureRoot Virtual directory the level's shader names resolve against (trailing
	 *        slash), for example `/rtcw/`: a surface named `textures/wall01` reads
	 *        `/rtcw/textures/wall01.tga` (or `.jpg`, `.png`).
	 * @param width,height Initial target size.
	 * @param fancyWater Opt-in replacement of water surfaces with dynamic tessellated FFT ocean.
	 * @param deferred Use the Tier-5 clustered deferred path instead of Forward+.
	 * @return The view; @ref isValid is false and @ref error says why when loading failed.
	 */
	[[nodiscard]] static std::unique_ptr<BspScene> create(Lotte::Gfx::KaldiContext& context,
			Elv::Io::System& io, const std::string& levelPath, const std::string& textureRoot,
			std::uint16_t width, std::uint16_t height, bool fancyWater = false,
			bool deferred = false);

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
	void setScreenSpaceDisplacement(
		const Lotte::Gfx::ScreenSpaceDisplacementSettings& settings) override
	{
		if (hdr_) hdr_->setScreenSpaceDisplacement(settings);
	}
	[[nodiscard]] Lotte::Gfx::ScreenSpaceDisplacementSettings screenSpaceDisplacement()
		const noexcept override
	{
		return hdr_ ? hdr_->screenSpaceDisplacement()
			: Lotte::Gfx::ScreenSpaceDisplacementSettings {};
	}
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
	/** @brief The scene graph populated with the level's light and batch nodes. */
	[[nodiscard]] const Lotte::Scene::SceneGraph& sceneGraph() const noexcept { return sceneGraph_; }

private:
	/// @brief One batch's base colour texture and resolved shader rendering state.
	struct BatchTexture {
		std::optional<Lotte::Texture> texture;
		Kld::HandleId handle = 0;
		Lotte::Bsp::BspBlendMode blendMode = Lotte::Bsp::BspBlendMode::Opaque;
		Lotte::Bsp::BspAlphaFunc alphaFunc = Lotte::Bsp::BspAlphaFunc::None;
		bool polygonOffset = false;
		bool depthWrite = true;
	};

	void loadShaders(Elv::Io::System& io, const std::string& textureRoot);
	void loadTextures(Elv::Io::System& io, const std::string& textureRoot);
	void loadSkybox(Elv::Io::System& io);
	void recordEnvironmentIbl();
	void buildVertexBuffer();
	void createHdrChain(std::uint16_t width, std::uint16_t height);
	void createDeferredResources(std::uint16_t width, std::uint16_t height);
	/// @brief Rotates the world-space frustum and eye into the level's Z-up space.
	[[nodiscard]] static Elv::Util::Frustum toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept;
	/// @brief Rotates one engine-space point into the level's Z-up space.
	[[nodiscard]] static glm::vec3 toLevelSpace(const glm::vec3& point) noexcept;

	Lotte::Gfx::KaldiContext* context_ = nullptr;
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	Lotte::Gfx::RenderTarget target_;
	std::unique_ptr<Lotte::Gfx::HdrChain> hdr_;
	bool deferredEnabled_ = false;
	std::unique_ptr<Lotte::Gfx::DeferredPass> deferredPass_;
	std::unique_ptr<Lotte::Gfx::WboitPass> deferredWboit_;
	Kld::HandleId deferredLitImage_ = 0u;
	Lotte::Gfx::GradeSettings grade_;
	Kld::TextureFormat outputFormat_ = Kld::TextureFormat::RGBA8U;
	Lotte::Gfx::ForwardPass pass_;
	Lotte::Gfx::ShadowPass shadowPass_;
	Lotte::Gfx::CascadeShadowAtlas cascadeShadowAtlas_;
	std::array<Lotte::Gfx::DirectionalShadowMap, 3> shadowMaps_;
	Lotte::Gfx::SkyboxPass skybox_;
	Lotte::Texture skyCube_;
	std::array<std::vector<std::uint8_t>, 6> skyFaceData_;
	std::optional<Lotte::Gfx::IblPrefilterPass> iblPrefilter_;
	bool environmentIbl_ = false;
	std::uint32_t environmentMips_ = 1u;
	float environmentIntensity_ = 0.65f;
	Lotte::Bsp::BspMap map_;
	Lotte::Bsp::BspShaderTable shaders_;
	Lotte::Bsp::BspCuller culler_;
	Lotte::Bsp::BspDrawList drawList_;
	std::shared_ptr<Lotte::Gfx::MeshData> vertexData_;
	std::shared_ptr<Lotte::Scene::SceneMeshResource> levelMeshResource_;
	Lotte::Scene::SceneGraph sceneGraph_;
	std::shared_ptr<Lotte::Scene::SceneLight> sunLight_;
	std::vector<std::shared_ptr<Lotte::Scene::SceneStaticMesh>> batchNodes_;
	std::unordered_map<Lotte::Scene::SceneNodeId, std::uint32_t> nodeToBatchSlot_;
	std::unique_ptr<Lotte::Gfx::HiZOcclusionConsumer> hiZConsumer_;
	std::vector<Elv::Util::Aabb> hiZCandidateBounds_;
	glm::fvec3 previousOcclusionEye_ { 0.0f };
	glm::fvec3 previousOcclusionForward_ { 0.0f, 0.0f, -1.0f };
	bool previousOcclusionPoseValid_ = false;
	Lotte::Gfx::MeshView meshView_;
	Lotte::Gfx::MeshView shadowMeshView_;
	std::optional<Lotte::Buffer> vertexBuffer_;
	std::optional<Lotte::Buffer> indexBuffer_;
	std::optional<Lotte::Buffer> shadowIndexBuffer_;
	std::uint32_t shadowIndexCount_ = 0u;
	std::vector<BatchTexture> batchTextures_;
	std::vector<bool> textureIsWater_;
	std::vector<glm::vec3> waterPositions_;
	std::unique_ptr<FancyWaterOverlay> fancyWater_;
	std::size_t unresolvedTextures_ = 0u;
	SceneCamera camera_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Material::SurfaceConstants surface_;
	glm::mat4 previousCanonicalViewProjection_ { 1.0f };
	std::uint32_t animFrame_ = 0u;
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
