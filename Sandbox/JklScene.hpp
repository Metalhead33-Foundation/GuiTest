#ifndef SANDBOX_JKLSCENE_HPP
#define SANDBOX_JKLSCENE_HPP
/**
 * @file JklScene.hpp
 * @brief One Sith-engine `.jkl` 3D sector-portal level as a Sandbox scene: `Plugins/Jkl` parses
 *        and portal-culls the level, and this view renders it through the shared skybox, IBL,
 *        cascaded-shadow and HDR post-processing pipeline.
 *
 * @section sandbox_jklscene_space Space
 *
 * `.jkl` levels are Z-up (~10 metres per unit) and this engine is Y-up, so vertices are rotated
 * once at upload (`(x, y, z) -> (x, z, -y)`) and the culler receives the view frustum and eye
 * rotated back by the inverse (`fromEngine`).
 *
 * @section sandbox_jklscene_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | `.gob`, `.jkl`, `.mat`, `.cmp`, portal culling | `Lotte::Jkl::GobArchive`, `JklMap`, `JklColormap`, `JklMaterialImage`, `JklCuller` | a second parser or culler |
 * | forward PBR & shadows | `Lotte::Gfx::ForwardPass`, `ShadowPass`, `CascadeShadowAtlas` | a second renderer |
 * | skybox & IBL | `Lotte::Gfx::SkyboxPass`, `IblPrefilterPass` | a second sky or cubemap prefilter |
 * | HDR, SSAO, bloom, tonemap | `Lotte::Gfx::HdrChain`, `GradeSettings` | a second post chain |
 */
#include "FancyWaterOverlay.hpp"
#include "SceneSurface.hpp"
#include "SceneView.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Jkl/LteJklArchive.hpp>
#include <Jkl/LteJklCull.hpp>
#include <Jkl/LteJklMap.hpp>
#include <Jkl/LteJklMaterial.hpp>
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
 * @brief The `.jkl` 3D sector-portal scene view: one vertex buffer, a per-frame portal-culled
 *        index buffer, lit with the shared skybox, IBL, cascaded shadows and HDR post chain.
 */
class JklScene : public SceneSurface {
public:
	JklScene();
	~JklScene() override;
	JklScene(const JklScene&) = delete;
	JklScene& operator=(const JklScene&) = delete;

	/**
	 * @brief Loads one `.jkl` level from mounted `.gob` archives and creates its GPU resources.
	 * @param context Kaldi context; must outlive the view.
	 * @param io Mounted virtual filesystem carrying the `.gob` archives and shared skybox.
	 * @param levelArchive Virtual path to the `.gob` archive holding @p levelEntry.
	 * @param levelEntry Relative path of the `.jkl` entry inside @p levelArchive.
	 * @param resourceArchives Ordered list of `.gob` virtual paths searched for `.cmp` and `.mat`
	 *        resources.
	 * @param width,height Initial target size.
	 * @param fancyWater Opt-in replacement of water surfaces with dynamic tessellated FFT ocean.
	 * @param deferred Use the Tier-5 clustered deferred path instead of Forward+.
	 * @return The view; @ref isValid is false and @ref error explains why on failure.
	 */
	[[nodiscard]] static std::unique_ptr<JklScene> create(Lotte::Gfx::KaldiContext& context,
			Elv::Io::System& io, const std::string& levelArchive, const std::string& levelEntry,
			const std::vector<std::string>& resourceArchives,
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
	[[nodiscard]] const Lotte::Jkl::JklDrawList& drawList() const noexcept { return drawList_; }
	/** @brief The scene graph populated with the level's light and material batch nodes. */
	[[nodiscard]] const Lotte::Scene::SceneGraph& sceneGraph() const noexcept { return sceneGraph_; }

private:
	struct BatchTexture {
		std::optional<Lotte::Texture> texture;
		Kld::HandleId handle = 0;
		bool hasTransparency = false;
	};

	void loadSkybox(Elv::Io::System& io);
	void recordEnvironmentIbl();
	void buildVertexBuffer();
	void createHdrChain(std::uint16_t width, std::uint16_t height);
	void createDeferredResources(std::uint16_t width, std::uint16_t height);
	[[nodiscard]] static Elv::Util::Frustum toLevelSpace(const Elv::Util::Frustum& worldFrustum) noexcept;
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
	Lotte::Jkl::JklMap map_;
	Lotte::Jkl::JklCuller culler_;
	Lotte::Jkl::JklDrawList drawList_;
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
	float moveSpeed_ = 3.0f;
	bool ready_ = false;
	std::string error_;
	SceneProgress progress_;
};

} // namespace Sandbox

#endif // SANDBOX_JKLSCENE_HPP
