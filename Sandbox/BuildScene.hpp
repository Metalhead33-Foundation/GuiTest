#ifndef SANDBOX_BUILDSCENE_HPP
#define SANDBOX_BUILDSCENE_HPP
/**
 * @file BuildScene.hpp
 * @brief One Build Engine `.MAP` v7 2.5D sector-portal level as a Sandbox scene: `Plugins/Build`
 *        parses, triangulates and portal-culls the level, and this view renders it through the
 *        shared skybox, IBL, cascaded-shadow and HDR post-processing pipeline.
 *
 * @section sandbox_buildscene_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | `.MAP`, `.ART`, `PALETTE.DAT`, portal culling | `Lotte::Build::BuildMap`, `BuildPalette`, `BuildArtBank`, `BuildCuller` | a second parser or culler |
 * | forward PBR & shadows | `Lotte::Gfx::ForwardPass`, `ShadowPass`, `CascadeShadowAtlas` | a second renderer |
 * | skybox & IBL | `Lotte::Gfx::SkyboxPass`, `IblPrefilterPass` | a second sky or cubemap prefilter |
 * | HDR, SSAO, bloom, tonemap | `Lotte::Gfx::HdrChain`, `GradeSettings` | a second post chain |
 */
#include "FancyWaterOverlay.hpp"
#include "SceneSurface.hpp"
#include "SceneView.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Build/LteBuildArt.hpp>
#include <Build/LteBuildCull.hpp>
#include <Build/LteBuildMap.hpp>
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
 * @brief The Build Engine 2.5D sector-portal scene view: one vertex buffer, a per-frame
 *        portal-culled index buffer, lit with the shared skybox, IBL, cascaded shadows and HDR
 *        post chain.
 */
class BuildScene : public SceneSurface {
public:
	BuildScene();
	~BuildScene() override;
	BuildScene(const BuildScene&) = delete;
	BuildScene& operator=(const BuildScene&) = delete;

	/**
	 * @brief Loads one Build `.MAP` level from a mounted `.GRP` root and creates its GPU resources.
	 * @param context Kaldi context; must outlive the view.
	 * @param io Mounted virtual filesystem carrying `DUKE3D.GRP` (mounted at @p grpRoot) and the
	 *        shared skybox.
	 * @param mapPath Virtual path to the `.MAP` file (e.g. `/duke/E1L1.MAP`).
	 * @param grpRoot Virtual root directory holding `PALETTE.DAT` and `TILES*.ART` (e.g. `/duke/`).
	 * @param width,height Initial target size.
	 * @param fancyWater Opt-in replacement of water surfaces with dynamic tessellated FFT ocean.
	 * @param deferred Use the Tier-5 clustered deferred path instead of Forward+.
	 * @return The view; @ref isValid is false and @ref error explains why on failure.
	 */
	[[nodiscard]] static std::unique_ptr<BuildScene> create(Lotte::Gfx::KaldiContext& context,
			Elv::Io::System& io, const std::string& mapPath, const std::string& grpRoot,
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
	ScenePickResult select(glm::fvec2 pixel, glm::fvec2 viewport) override;
	void clearSelection() noexcept override;
	[[nodiscard]] bool hasSelection() const noexcept override { return false; }
	[[nodiscard]] Lotte::Gfx::ExposureState exposureState() const noexcept override
	{
		return Lotte::Gfx::ExposureState {};
	}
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

	/** @brief The last frame's sector-portal culling result. */
	[[nodiscard]] const Lotte::Build::BuildDrawList& drawList() const noexcept { return drawList_; }
	/** @brief The scene graph populated with the level's light and `picnum` batch nodes. */
	[[nodiscard]] const Lotte::Scene::SceneGraph& sceneGraph() const noexcept { return sceneGraph_; }

private:
	struct TileTexture {
		std::optional<Lotte::Texture> texture;
		Kld::HandleId handle = 0;
	};

	void loadSkybox(Elv::Io::System& io);
	void recordEnvironmentIbl();
	void buildVertexBuffer();
	void createHdrChain(std::uint16_t width, std::uint16_t height);
	void createDeferredResources(std::uint16_t width, std::uint16_t height);

	Lotte::Gfx::KaldiContext* context_ = nullptr;
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	Lotte::Gfx::RenderTarget target_;
	std::unique_ptr<Lotte::Gfx::HdrChain> hdr_;
	bool deferredEnabled_ = false;
	std::unique_ptr<Lotte::Gfx::DeferredPass> deferredPass_;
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
	Lotte::Build::BuildMap map_;
	Lotte::Build::BuildCuller culler_;
	Lotte::Build::BuildDrawList drawList_;
	std::shared_ptr<Lotte::Gfx::MeshData> vertexData_;
	std::shared_ptr<Lotte::Scene::SceneMeshResource> levelMeshResource_;
	Lotte::Scene::SceneGraph sceneGraph_;
	std::shared_ptr<Lotte::Scene::SceneLight> sunLight_;
	std::vector<std::shared_ptr<Lotte::Scene::SceneStaticMesh>> batchNodes_;
	std::unordered_map<std::uint32_t, std::uint32_t> picnumToSlot_;
	std::unordered_map<Lotte::Scene::SceneNodeId, std::uint32_t> nodeToPicnum_;
	std::unordered_map<Lotte::Scene::SceneNodeId, std::uint32_t> nodeToSlot_;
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
	std::unordered_map<std::uint32_t, TileTexture> tileTextures_;
	std::vector<glm::vec3> waterPositions_;
	std::unique_ptr<FancyWaterOverlay> fancyWater_;
	SceneCamera camera_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Material::SurfaceConstants surface_;
	glm::mat4 previousCanonicalViewProjection_ { 1.0f };
	std::uint32_t animFrame_ = 0u;
	std::uint64_t revision_ = 1u;
	std::uint32_t triangles_ = 0u;
	std::size_t drawCount_ = 0u;
	float moveSpeed_ = 12.0f;
	bool ready_ = false;
	std::string error_;
	SceneProgress progress_;
};

} // namespace Sandbox

#endif // SANDBOX_BUILDSCENE_HPP
