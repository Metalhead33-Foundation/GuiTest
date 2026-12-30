#ifndef SANDBOX_DAGGERFALLSCENE_HPP
#define SANDBOX_DAGGERFALLSCENE_HPP
/**
 * @file DaggerfallScene.hpp
 * @brief The Elder Scrolls II: Daggerfall streaming 2D cell-grid scene: `Plugins/Daggerfall`
 *        streams Iliac Bay terrain cells from `WOODS.WLD` on demand around the camera and
 *        frustum-culls resident cells, while this view routes per-cell vertex buffers and the
 *        terrain texture through `Euph::Asset::ResourceRegistry`, `ResidencyManager`, and
 *        `Lotte::Asset::GpuAssetStreamer`, rendering through the shared skybox, IBL, CSM and HDR
 *        pipeline.
 *
 * @section sandbox_daggerfallscene_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | `WOODS.WLD`, `PAL.PAL`, `TEXTURE.XXX`, cell streaming | `Lotte::Daggerfall::WoodsReader`, `DaggerfallPalette`, `DaggerfallTextureImage`, `DaggerfallGrid` | a second streamer |
 * | CPU asset residency & budget | `Euph::Asset::ResourceRegistry`, `ResidencyManager`, `makeBytePayload` | a custom CPU cache |
 * | GPU buffer/texture upload & eviction | `Lotte::Asset::GpuAssetStreamer`, `GpuCommandBatch`, `makeDecodeTargetPayload` | raw ad-hoc buffer creation |
 * | forward PBR & shadows | `Lotte::Gfx::ForwardPass`, `ShadowPass`, `CascadeShadowAtlas` | a second renderer |
 * | skybox & IBL | `Lotte::Gfx::SkyboxPass`, `IblPrefilterPass` | a second sky or cubemap prefilter |
 * | HDR, SSAO, bloom, tonemap | `Lotte::Gfx::HdrChain`, `GradeSettings` | a second post chain |
 */
#include "FancyWaterOverlay.hpp"
#include "SceneSurface.hpp"
#include "SceneView.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Daggerfall/LteDaggerfallGrid.hpp>
#include <Daggerfall/LteDaggerfallTex.hpp>
#include <Daggerfall/LteDaggerfallWoods.hpp>
#include <Lotte/Asset/LteGpuAssetStreamer.hpp>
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
 * @brief Streaming 2D cell-grid scene over Daggerfall's `WOODS.WLD` Iliac Bay continent,
 *        starting outside Privateer's Hold (`109, 158`).
 *
 * Each resident cell registers its vertex buffer as an asset in `Euph::Asset::ResourceRegistry`
 * and streams onto/off the GPU through `Lotte::Asset::GpuAssetStreamer` under explicit CPU and
 * GPU byte budgets.
 */
class DaggerfallScene : public SceneSurface {
public:
	DaggerfallScene();
	~DaggerfallScene() override;
	DaggerfallScene(const DaggerfallScene&) = delete;
	DaggerfallScene& operator=(const DaggerfallScene&) = delete;

	/**
	 * @brief Opens `WOODS.WLD` for on-demand cell streaming and creates GPU resources.
	 * @param context Kaldi context; must outlive the view.
	 * @param io Mounted virtual filesystem carrying `/daggerfall` (`ARENA2`) and the shared skybox.
	 * @param arena2Root Virtual root directory holding `WOODS.WLD`, `PAL.PAL` and `TEXTURE.302`.
	 * @param width,height Initial target size.
	 * @param fancyWater Opt-in replacement of water surfaces with dynamic tessellated FFT ocean.
	 * @param deferred Use the Tier-5 clustered deferred path instead of Forward+.
	 * @return The view; @ref isValid is false and @ref error explains why on failure.
	 */
	[[nodiscard]] static std::unique_ptr<DaggerfallScene> create(Lotte::Gfx::KaldiContext& context,
			Elv::Io::System& io, const std::string& arena2Root,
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
	/** @brief The scene graph populated with the sun light and streamed terrain cell nodes. */
	[[nodiscard]] const Lotte::Scene::SceneGraph& sceneGraph() const noexcept { return sceneGraph_; }

private:
	struct StreamedCell {
		Euph::Asset::AssetId assetId = 0;
		std::uint32_t vertexCount = 0;
		std::shared_ptr<Lotte::Scene::SceneStaticMesh> node;
	};

	void loadSkybox(Elv::Io::System& io);
	void recordEnvironmentIbl();
	void createHdrChain(std::uint16_t width, std::uint16_t height);
	void createDeferredResources(std::uint16_t width, std::uint16_t height);
	void queueCellUpload(const Lotte::Daggerfall::DaggerfallCell& cell);
	void flushGpuStreamer();
	void syncStreaming(const glm::vec3& eye);

	Lotte::Gfx::KaldiContext* context_ = nullptr;
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	Elv::Io::uDevice woodsDevice_;
	Lotte::Daggerfall::WoodsReader woods_;
	Lotte::Daggerfall::DaggerfallGrid grid_;
	Lotte::Gfx::VertexLayout layout_;

	// Engine CPU/GPU asset runtime & streaming layer.
	Euph::Asset::ResourceRegistry cpuRegistry_;
	Euph::Asset::ResidencyManager residency_;
	Lotte::Asset::GpuAssetStreamer gpuStreamer_;
	Euph::Asset::AssetId nextAssetId_ = 1u;
	/// @brief Terrain texture assets streamed from `TEXTURE.302`: 0=water, 1=dirt, 2=grass, 3=stone.
	std::array<Euph::Asset::AssetId, 4> terrainTextureAssetIds_ { 0u, 0u, 0u, 0u };
	std::uint64_t frameIndex_ = 1u;

	std::optional<Lotte::Buffer> sharedIndexBuffer_;
	std::uint32_t sharedIndexCount_ = 0u;
	std::unordered_map<Lotte::Daggerfall::DaggerfallCellCoord, StreamedCell,
					   Lotte::Daggerfall::DaggerfallCellCoordHash> streamedCells_;
	std::vector<Lotte::Daggerfall::DaggerfallCellCoord> visibleCells_;
	Lotte::Scene::SceneGraph sceneGraph_;
	std::shared_ptr<Lotte::Scene::SceneLight> sunLight_;
	std::shared_ptr<Lotte::Scene::SceneMeshResource> cellMeshResource_;
	std::array<std::shared_ptr<Lotte::Scene::SceneMaterial>, 4> terrainMaterials_;
	std::unordered_map<Lotte::Scene::SceneNodeId, Lotte::Daggerfall::DaggerfallCellCoord> nodeToCell_;
	std::unique_ptr<Lotte::Gfx::HiZOcclusionConsumer> hiZConsumer_;
	std::vector<Elv::Util::Aabb> hiZCandidateBounds_;
	std::unordered_map<Lotte::Scene::SceneNodeId, std::uint32_t> nodeToCandidate_;
	bool hiZBoundsDirty_ = true;
	glm::fvec3 previousOcclusionEye_ { 0.0f };
	glm::fvec3 previousOcclusionForward_ { 0.0f, 0.0f, -1.0f };
	bool previousOcclusionPoseValid_ = false;

	Lotte::Gfx::RenderTarget target_;
	std::unique_ptr<Lotte::Gfx::HdrChain> hdr_;
	bool deferredEnabled_ = false;
	std::unique_ptr<Lotte::Gfx::DeferredPass> deferredPass_;
	std::unique_ptr<FancyWaterOverlay> fancyWater_;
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

	SceneCamera camera_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Material::SurfaceConstants surface_;
	glm::mat4 previousCanonicalViewProjection_ { 1.0f };
	std::uint32_t animFrame_ = 0u;
	std::uint64_t revision_ = 1u;
	std::uint32_t triangles_ = 0u;
	std::size_t drawCount_ = 0u;
	float moveSpeed_ = 64.0f;
	bool ready_ = false;
	std::string error_;
	SceneProgress progress_;
};

} // namespace Sandbox

#endif // SANDBOX_DAGGERFALLSCENE_HPP
