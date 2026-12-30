#ifndef SANDBOX_GLTFSCENEVIEW_HPP
#define SANDBOX_GLTFSCENEVIEW_HPP
/**
 * @file GltfSceneView.hpp
 * @brief The first asset-backed 3D surface: glTF import, CPU residency, GPU upload, draw.
 *
 * This is a `Gfx::RenderSurface`, like the reference-floor `SceneView`, so the shell presents it
 * through the same root composition seam. The difference is inside: a glTF document is read
 * through `Euph::Asset::StreamingScheduler`, textures are decoded through Euphemy's image codecs,
 * and the GPU streamer owns the texture handles while `MeshData` owns the geometry bytes.
 *
 * @section sandbox_gltf_scene_view_pipeline The load pipeline
 *
 * 1. The source documents and their sidecar `.bin` files are catalogued and requested from the CPU
 *    runtime.
 * 2. The document bytes are parsed with `Asset::importGltf`; the runtime's `.bin` payload is moved
 *    into `GltfAsset::buffers[0]` (a JSON import cannot fetch an external buffer through PhysFS).
 * 3. Base-colour images referenced by the materials are requested as image assets and decoded
 *    asynchronously. They are downsampled before they become resident, which keeps 4K Sponza maps
 *    from consuming the whole machine.
 * 4. The glTF hierarchy is instantiated as `Lotte::Scene::SceneTransform` nodes in a
 *    `SceneGraph`; `SceneAnimationManager` drives node TRS and morph-weight clips (all target
 *    counts, including the eight-target Morph Stress Test). Geometry is still baked into
 *    world-space vertex ranges for the view's existing material/shadow/outline path, and the
 *    affected ranges are refreshed when an animated transform changes. Morph targets are read
 *    from the primitive accessors into `Gfx::MorphTargetSet`, uploaded through
 *    `UploadedMorphTargets`, and drawn by the morph-capable forward/shadow shader variants.
 * 4a. A primitive whose glTF node carries a `skin` is skinned from that skin's
 *    `Scene::SceneSkinNode`: the node composes `jointWorld * inverseBind` per joint whenever an
 *    animated joint moved, and the affected ranges are re-baked through the palette (the mesh
 *    node's own transform is not applied, as glTF requires). The skin's joints are the same
 *    `SceneTransform` nodes the clip already animates, so no second animation path exists.
 * 5. Completed textures go through `GpuAssetStreamer`; geometry goes through `uploadMesh` because
 *    a mesh is a vertex/index pair plus a layout, not one opaque buffer.
 */
#include <Lotte/GFX/LteAutoExposure.hpp>
#include "SceneSurface.hpp"
#include <Lotte/LotteLib.hpp>
#include <Gltf/LteGltfIO.hpp>
#include <Lotte/Asset/LteGpuAssetStreamer.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteGraphMaterial.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <Lotte/GFX/LteClusterPass.hpp>
#include <Lotte/GFX/LteIblPrefilter.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteGrass.hpp>
#include <Lotte/GFX/LteOcean.hpp>
#include <Lotte/GFX/LteWaterPass.hpp>
#include <Lotte/GFX/LteMeshUpload.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <Lotte/Scene/LteSceneSkin.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/GFX/LteProbeUpdate.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/GFX/LteDepthHierarchy.hpp>
#include <Lotte/GFX/LteHiZTrace.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Procedural/LteProceduralMaterialTextures.hpp>
#include <Lotte/GFX/LteRenderSurface.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/GFX/LteShadowCascades.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <Elvavena/Util/Concurrency/ElvThreadPool.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Elv {
namespace Io {
class System;
}
} // namespace Elv

namespace Lotte {
namespace Gfx {
class KaldiContext;
}
} // namespace Lotte

namespace Sandbox {

struct SceneCamera;

/** @brief A glTF scene rendered into an offscreen colour/depth target. */
class GltfSceneView : public SceneSurface {
public:
	/** @brief One glTF document and the sidecar buffers it needs, aligned by glTF buffer index. */
	struct SceneSource {
		/** @brief Human label used in logs and errors. */
		std::string label;
		/** @brief Virtual directory the document and its image URIs resolve against (trailing slash). */
		std::string directory;
		/** @brief Virtual path of the `.gltf` document. */
		std::string document;
		/** @brief Virtual path per glTF buffer; an empty entry means an embedded/data-URI buffer. */
		std::vector<std::string> buffers;
	};
	/** @brief One selectable scene: Sponza (two sources) or one glTF-Sample-Assets model. */
	struct SceneDescription {
		/** @brief A viseme track expanded at load time against the face maps it names. */
		struct VisemeSource {
			/** @brief Virtual path of the `.lvis` track (`Asset/LteVisemeFormat.hpp`). */
			std::string track;
			/** @brief Virtual paths of the `.lvmap` maps, one per mesh (`Asset/LteVisemeMap.hpp`). */
			std::vector<std::string> maps;
		};
		/** @brief Name shown in the scene selector. */
		std::string name;
		/** @brief Documents to load together. */
		std::vector<SceneSource> sources;
		/** @brief True for the hand-tuned Sponza demo (camera, sun balance, area-light fixture). */
		bool sponza = false;
		/**
		 * @brief True for the built-in Water Viewer: no glTF sources at all, just the FFT ocean
		 *        and the 64 x 64 water grid (`bWater` is forced on for this entry).
		 */
		bool waterViewer = false;
		/**
		 * @brief Virtual path of a voice the demo speaks once it is playing, or empty.
		 *
		 * The lip-sync demo's morph-weight clips start from the scene's first frame; the voice
		 * starts at the same moment, so the mouth and the sound line up.
		 */
		std::string voice;
		/**
		 * @brief Whether the document's animation clips loop (the default).
		 *
		 * A voice line's lip-sync clips must not: the line plays once, so the mouth has to close
		 * and stay closed rather than start over. Loop is playback state and glTF has no place
		 * for it, so the host (this entry) decides.
		 */
		bool loopAnimations = true;
		/**
		 * @brief True for a BSP level (`Sandbox/BspScene`): the plugin parses and culls it and
		 *        no glTF source is loaded.
		 *
		 * The levels come after every glTF scene: the format is a demonstration, not the
		 * engine's map format (`Plugins/Bsp/README.md`).
		 */
		bool bsp = false;
		/** @brief Virtual path of the `.bsp` file when @ref bsp is set. */
		std::string bspPath;
		/** @brief Virtual directory the level's shader names resolve against, with its trailing
		 *         slash (for example `/rtcw/`). */
		std::string bspRoot;
		/**
		 * @brief True for a Sith-engine `.jkl` 3D sector-portal level (`Sandbox/JklScene`).
		 */
		bool jkl = false;
		/** @brief Virtual path of the `.gob` archive holding @ref jklEntry when @ref jkl is set. */
		std::string jklArchive;
		/** @brief Relative `.jkl` entry path inside @ref jklArchive. */
		std::string jklEntry;
		/** @brief Virtual paths of `.gob` archives searched for `.cmp` and `.mat` resources. */
		std::vector<std::string> jklResourceArchives;
		/**
		 * @brief True for a Build Engine `.MAP` v7 2.5D sector-portal level (`Sandbox/BuildScene`).
		 */
		bool build = false;
		/** @brief Virtual path of the `.MAP` file when @ref build is set. */
		std::string buildPath;
		/** @brief Virtual root directory of the mounted `.GRP` archive (e.g. `/duke/`). */
		std::string buildRoot;
		/**
		 * @brief True for the Daggerfall `WOODS.WLD` streaming 2D cell-grid world
		 *        (`Sandbox/DaggerfallScene`).
		 */
		bool daggerfall = false;
		/** @brief Virtual root directory of `ARENA2` (e.g. `/daggerfall/`). */
		std::string daggerfallRoot;
		/**
		 * @brief Viseme tracks the runtime expands into morph-weight animation itself.
		 *
		 * No `expand-visemes` stage and no `.lanim` here: the track and the face's maps are
		 * read beside the document and `expandVisemeTrack` runs at load time, against each
		 * mesh's own morph target set, so a game that ships thousands of voiced lines pays
		 * for one `.lvis` and one map per rig rather than one clip per line per rig.
		 */
		std::vector<VisemeSource> visemes;
	};

	/**
	 * @brief Enumerates the selectable scenes, with Sponza first.
	 * @param io Mounted virtual filesystem.
	 * @param root Virtual directory holding the glTF-Sample-Assets `Models` tree.
	 * @return The Sponza demo followed by every model directory that carries a `glTF/*.gltf`.
	 */
	[[nodiscard]] static std::vector<SceneDescription> discoverScenes(Elv::Io::System& io,
		const std::string& root = "/gltf_samples/Models");

	/** @brief One loading-screen snapshot (`SceneProgress`, shared with every scene view). */
	using Progress = SceneProgress;

	GltfSceneView();
	~GltfSceneView();
	GltfSceneView(const GltfSceneView&) = delete;
	GltfSceneView& operator=(const GltfSceneView&) = delete;

	/**
	 * @brief Creates the target, the pass and the load job for the configured scene.
	 * @param context Kaldi context; must outlive the view.
	 * @param io PhysFS-backed virtual filesystem; must outlive the view.
	 * @param width,height Initial target size.
	 * @param textureLimit Maximum decoded 3D-texture extent; the quality setting caps it.
	 * @param scene Scene description from @ref discoverScenes.
	 * @param antialias Anti-aliasing mode selected for the HDR chain.
	 * @param hashedAlpha Enable stochastic alpha coverage for alpha-tested materials.
	 * @param taa Enable the pre-bloom temporal anti-aliasing resolve and camera jitter.
	 * @param proceduralMaterial Run the procedural material compute and texture-pack passes.
	 * @param proceduralSize Procedural texture edge in pixels; clamped to at least 16.
	 * @param proceduralParams Packed procedural recipe/style used when @p proceduralMaterial is set.
	 * @param proceduralTerrain Compose the procedural material from `TerrainMaterialPass` layers.
	 * @param wboit Enable the weighted-blended OIT resolve stage.
	 * @param dof Enable the bounded depth-of-field stage.
	 * @param grass Add a chunked grass field (`bGrass`): scatter, compaction, the main draws and
	 *        the cascade shadow draws.
	 * @param water Add the FFT ocean and the water surface (`bWater`): `OceanFftPass` plus
	 *        `WaterPass` over a `waterGridMesh` follows the scene colour.
	 * @param motionBlur Enable the bounded motion-blur stage (`bMotionBlur`); `HdrChain` produces
	 *        the velocity texture itself (`VelocityPass`) from the scene depth and the previous
	 *        view-projection.
	 * @param probes Enable the irradiance probe grid (`bProbes`): `ProbeUpdatePass` fills a fixed
	 *        world-space grid per frame and the forward shader samples it for its ambient term
	 *        (storage-buffer slot 5, bound through `ForwardPass::setProbeBuffer`).
	 * @param fog Enable the bounded froxel-fog composite (`bFog`) in `HdrChainDescription::fog`.
	 * @param instanced Honour `EXT_mesh_gpu_instancing` (`bInstanced`): a node whose document node
	 *        carries the extension is drawn through the instanced forward pass with one
	 *        `InstanceBuffer` record per instance, instead of once at the node's own transform.
	 *        Off, the extension is ignored and the node is drawn once - the A/B for a capture.
	 * @param ssaoVariant Which SSAO estimator the AO stage runs (`uSsaoVariant`): the default
	 *        golden-angle spiral, or the HBAO/SAO/GTAO horizon variants (`SsaoVariant`).
	 * @param wboitLayers WBOIT layers per pixel (`uWboitLayers`, clamped to
	 *        `1..Material::kWboitMaxLayers`): `1` is plain WBOIT, `2`/`3` the stochastic layered
	 *        variant; ignored when @p wboit is false.
	 * @param shadowQuality Shadow tier preset (`uShadowQuality`: 0 Low, 1 Medium, 2 High).
	 * @param shadowFilter Shader shadow filter (`uShadowFilter`: 0 PCF, 1 PCSS, 2 VSM).
	 * @param probeBounces Diffuse probe-grid bounces (`uProbeBounces`, clamped to
	 *        `ProbeUpdateMaxBounces`).
	 * @param lensFlare Add the additive image-space lens-flare look and its light sprite
	 * @param autoExposure Enable histogram auto exposure in the HDR chain (`bAutoExposure`): the
	 *        chain measures the pre-bloom colour, adapts the exposure and the grading pass
	 *        multiplies it in; the 1x1 state is read back every frame into
	 *        @ref exposureState for the HUD readout.
	 * @param hiZOcclusion Enable the GPU Hi-Z pyramid + synchronous occlusion verdict readback
	 *        (`bHiZOcclusion`, default @c false to avoid mid-frame GPU pipeline stalls).
	 * @param profileEnabled Enable periodic per-pass GPU/CPU timing logs (`--profile` or
	 *        `bProfile`).
	 * @param deferred Use the Tier-5 clustered deferred G-buffer + compute lighting path
	 *        (`sRenderer = "deferred"` or `--renderer=deferred`).
	 * @param graphMaterials Opt-in: compile Core-PBR Early-Z opaque draws through `SpirvAsm`
	 *        (`--graph-materials` or `bGraphMaterials=1`).
	 * @return The view; @ref error() says why it is invalid.
	 */
	[[nodiscard]] static std::unique_ptr<GltfSceneView> create(Lotte::Gfx::KaldiContext& context,
		Elv::Io::System& io, std::uint16_t width, std::uint16_t height,
		std::uint32_t textureLimit, const SceneDescription& scene,
		Lotte::Gfx::AntialiasMode antialias = Lotte::Gfx::AntialiasMode::Smaa,
		bool hashedAlpha = false, bool taa = false, bool proceduralMaterial = false,
		std::uint32_t proceduralSize = 128u,
		const Lotte::Procedural::ProceduralMaterialParams& proceduralParams = {},
		bool proceduralTerrain = false, bool wboit = false, bool dof = false,
		bool grass = false, bool water = false, bool motionBlur = false, bool probes = false,
		bool fog = false, bool instanced = false,
		Lotte::Gfx::SsaoVariant ssaoVariant = Lotte::Gfx::SsaoVariant::DepthDifference,
		std::uint8_t wboitLayers = 1,
		Lotte::Gfx::ShadowQualityTier shadowQuality = Lotte::Gfx::ShadowQualityTier::Medium,
		Lotte::Gfx::ShadowFilterMode shadowFilter = Lotte::Gfx::ShadowFilterMode::Pcf,
		std::uint32_t probeBounces = 2u, bool lensFlare = false, bool autoExposure = false,
		bool hiZOcclusion = false, bool profileEnabled = false, bool deferred = false,
		bool graphMaterials = false);

	[[nodiscard]] bool isValid() const noexcept override;
	[[nodiscard]] const std::string& error() const noexcept override { return error_; }
	[[nodiscard]] const Progress& progress() const noexcept override { return progress_; }
	[[nodiscard]] bool isReady() const noexcept override { return progress_.ready; }
	[[nodiscard]] bool failed() const noexcept override { return progress_.failed; }

	/**
	 * @brief The last auto-exposure readback: adapted luminance, derived exposure and the EV100
	 *        it meters (`ExposureState`; `valid` false until the first readback lands, and
	 *        always false with @c bAutoExposure off).
	 *
	 * The readback is one `OpReadImage2D` of the 1x1 state image per frame, decoded by
	 * `decodeExposureReadback`: a HUD or an eye-adaptation readout shows EV100 and the exposure
	 * multiplier from here.
	 */
	[[nodiscard]] Lotte::Gfx::ExposureState exposureState() const noexcept override { return exposureState_; }
	void setScreenSpaceDisplacement(
		const Lotte::Gfx::ScreenSpaceDisplacementSettings& settings) override
	{
		if (hdr_) hdr_->setScreenSpaceDisplacement(settings);
		configureForwardPasses([&settings](Lotte::Gfx::ForwardPass& pass) {
			pass.setScreenSpaceDisplacementEnabled(settings.enabled);
		});
	}
	[[nodiscard]] Lotte::Gfx::ScreenSpaceDisplacementSettings screenSpaceDisplacement()
		const noexcept override
	{
		return hdr_ ? hdr_->screenSpaceDisplacement()
			: Lotte::Gfx::ScreenSpaceDisplacementSettings {};
	}

	/** @brief Pumps I/O, geometry building and GPU upload; call once per frame while loading. */
	void update(float deltaSeconds) override;

	[[nodiscard]] glm::uvec2 size() const noexcept override
	{
		return glm::uvec2(target_.width(), target_.height());
	}
	void resize(glm::uvec2 targetSize) override;
	void render() override;
	[[nodiscard]] Kld::HandleId presentImage() const noexcept override
	{
		return target_.colorImage().id();
	}
	[[nodiscard]] std::uint64_t revision() const noexcept override { return revision_; }

	[[nodiscard]] SceneCamera& camera() noexcept override { return *camera_; }
	[[nodiscard]] const SceneCamera& camera() const noexcept override { return *camera_; }
	[[nodiscard]] std::uint32_t triangles() const noexcept override { return triangles_; }
	[[nodiscard]] std::size_t drawCount() const noexcept override { return draws_.size(); }
	/** @brief The result of one screen-space pick (`ScenePickResult`, shared with every scene view). */
	using PickResult = ScenePickResult;
	/**
	 * @brief Casts the camera ray through a pixel and returns the nearest primitive bound hit.
	 * @param pixel Pixel position, origin at the target's top-left corner.
	 * @param viewport Target size in pixels.
	 * @return The nearest hit, or a result with @ref PickResult::hit false.
	 */
	[[nodiscard]] PickResult pick(glm::fvec2 pixel, glm::fvec2 viewport) const;
	/**
	 * @brief Picks at @p pixel and stores the hit as the selected item for the outline mask.
	 * @param pixel Pixel position, origin at the target's top-left corner.
	 * @param viewport Target size in pixels.
	 * @return The pick result; a miss clears the selection.
	 */
	[[nodiscard]] PickResult select(glm::fvec2 pixel, glm::fvec2 viewport) override;
	/** @brief Clears the selection outline. */
	void clearSelection() noexcept override;
	/** @brief True when an item is selected for the outline. */
	[[nodiscard]] bool hasSelection() const noexcept override
	{
		return selectedDraw_ != kNoSelection && selectedItem_ != kNoSelection;
	}
	/** @brief Name of the loaded scene, for the loading cover and status line. */
	[[nodiscard]] const std::string& sceneName() const noexcept { return sceneName_; }
	/** @brief Suggested walk speed in world units per second for this scene's scale. */
	[[nodiscard]] float moveSpeed() const noexcept override { return moveSpeed_; }

	/** @brief Enables or disables periodic per-pass GPU/CPU timing logs. */
	void setProfilingEnabled(bool enabled) noexcept;
	/** @brief Returns whether periodic per-pass GPU/CPU timing logs are enabled. */
	[[nodiscard]] bool profilingEnabled() const noexcept { return profileEnabled_; }
	/** @brief Feeds host-side frame timings into the rolling profiler summary. */
	void recordHostTimings(double sceneRecordMs, double endFrameMs, double frameDeltaMs) noexcept;


private:
	struct Source;
	struct TextureRecord;
	struct DrawItem;
	struct MaterialTextures;
	struct MaterialDraw;
	struct BuildUnit;
	struct SkinRuntime;
	struct MaterialAnimationRuntime;
	/**
	 * @brief Applies one forward-pass setting to the world-space pass and, when instancing is on,
	 *        to the instanced pass as well, so both describe the same frame.
	 */
	template <typename Applicator> void configureForwardPasses(Applicator&& apply)
	{
		apply(pass_);
		if (opaquePass_.isValid())
			apply(opaquePass_);
		if (corePass_.isValid())
			apply(corePass_);
		if (coreOpaquePass_.isValid())
			apply(coreOpaquePass_);
		if (instancedPass_.isValid())
			apply(instancedPass_);
		if (instancedOpaquePass_.isValid())
			apply(instancedOpaquePass_);
		if (coreInstancedPass_.isValid())
			apply(coreInstancedPass_);
		if (coreInstancedOpaquePass_.isValid())
			apply(coreInstancedOpaquePass_);
	}
	/** @brief Adapter metadata for one glTF node; the hierarchy itself is a `SceneTransform`. */
	struct NodeRecord {
		std::shared_ptr<Lotte::Scene::SceneTransform> transform;
		glm::vec3 baseTranslation { 0.0f };
		glm::quat baseRotation { 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 baseScale { 1.0f };
		std::size_t sourceIndex = 0;
		std::uint32_t documentNode = std::numeric_limits<std::uint32_t>::max();
		std::uint32_t parent = std::numeric_limits<std::uint32_t>::max();
		std::vector<std::uint32_t> children;
		struct Item {
			std::size_t draw = 0;
			std::size_t item = 0;
		};
		std::vector<Item> items;
		Elv::Util::Aabb bounds;
	};

	Lotte::Gfx::KaldiContext* context_ = nullptr;
	Elv::Io::System* io_ = nullptr;
	Lotte::Gfx::RenderTarget target_;
	std::unique_ptr<Lotte::Gfx::HdrChain> hdr_;
	bool deferredEnabled_ = false;
	std::unique_ptr<Lotte::Gfx::DeferredPass> deferredPass_;
	std::unique_ptr<Lotte::Gfx::WboitPass> deferredWboit_;
	Kld::HandleId deferredLitImage_ = 0u;
	Lotte::Gfx::GradeSettings grade_ {};
	/// @brief Monotonic frame counter driving the animated film-grain seed.
	std::uint32_t animFrame_ = 0u;
	Lotte::Gfx::LinearFrameGraph frameGraph_;
	Lotte::Gfx::ForwardPass pass_;
	/// @brief Early-Z solid opaque variant (`lambert_opaque.frag`: no SV_Depth write, no discard).
	Lotte::Gfx::ForwardPass opaquePass_;
	/// @brief Lean Core-PBR non-morph variant (`lambert.vert` + `lambert_core.frag`).
	Lotte::Gfx::ForwardPass corePass_;
	/// @brief Lean Core-PBR non-morph Early-Z variant (`lambert.vert` + `lambert_core_opaque.frag`).
	Lotte::Gfx::ForwardPass coreOpaquePass_;
	/// @brief The instanced sibling of @ref pass_ (`bInstanced`); invalid when the stage is off.
	Lotte::Gfx::ForwardPass instancedPass_;
	/// @brief Instanced Early-Z solid opaque variant (`lambert_opaque.frag`).
	Lotte::Gfx::ForwardPass instancedOpaquePass_;
	/// @brief Instanced lean Core-PBR variant (`lambert_instanced.vert` + `lambert_core.frag`).
	Lotte::Gfx::ForwardPass coreInstancedPass_;
	/// @brief Instanced lean Core-PBR Early-Z variant (`lambert_instanced.vert` + `lambert_core_opaque.frag`).
	Lotte::Gfx::ForwardPass coreInstancedOpaquePass_;
	bool instanced_ = false;
	/// @brief The SSAO estimator every `HdrChain` (re)creation hands to `SsaoSettings::variant`.
	Lotte::Gfx::SsaoVariant ssaoVariant_ = Lotte::Gfx::SsaoVariant::DepthDifference;
	/// @brief `bAutoExposure`: `HdrChainDescription::autoExposure.enabled`.
	bool autoExposure_ = false;
	/// @brief Latest `decodeExposureReadback` of the 1x1 exposure state.
	Lotte::Gfx::ExposureState exposureState_ {};
	/// @brief `OpReadImage2D` callback: decodes the pixel into @ref exposureState_.
	static void onExposureReadback(const void* data, std::uint32_t size, std::uint16_t width,
			std::uint16_t height, std::uint32_t rowPitch, void* userData);
	Lotte::Gfx::RenderTarget shadowTarget_;
	Lotte::Gfx::DirectionalShadowMap shadowMap_;
	Lotte::Gfx::ShadowPass shadowPass_;
	/// @brief Non-morphed shadow/prepass sibling (`shadow.vert` + `shadow.frag`).
	Lotte::Gfx::ShadowPass staticShadowPass_;
	/// @brief `bInstanced`: the shadow stage's instanced sibling (`shadow_instanced.vert`).
	Lotte::Gfx::ShadowPass instancedShadowPass_;
	/// @brief Sentinel for "nothing selected" in @ref selectedDraw_ / @ref selectedItem_.
	static constexpr std::size_t kNoSelection = std::numeric_limits<std::size_t>::max();
	/// @brief The selected scene draw/item indices (`select`), or @ref kNoSelection.
	std::size_t selectedDraw_ = kNoSelection;
	std::size_t selectedItem_ = kNoSelection;
	/// @brief Shadow quality tier selected for the cascade atlas (`uShadowQuality`).
	Lotte::Gfx::ShadowQualityTier shadowQuality_ = Lotte::Gfx::ShadowQualityTier::Low;
	/// @brief Shader shadow filter (`uShadowFilter`: PCF/PCSS/VSM).
	Lotte::Gfx::ShadowFilterMode shadowFilter_ = Lotte::Gfx::ShadowFilterMode::Pcf;
	/// @brief Cascade depth atlas and the CPU light cameras for its tiles.
	Lotte::Gfx::CascadeShadowAtlas cascadeShadowAtlas_;
	std::array<Lotte::Gfx::DirectionalShadowMap, 3> shadowMaps_;
	/// @brief Spot shadow maps sharing one 2x2 atlas target.
	Lotte::Gfx::RenderTarget spotShadowTarget_;
	Lotte::Gfx::SpotShadowArray spotShadowArray_;
	/// @brief Point shadow maps sharing one multi-light 6x4 face atlas target.
	Lotte::Gfx::RenderTarget pointShadowAtlas_;
	Lotte::Gfx::PointShadowArray pointShadowArray_;
	/// @brief Compatibility sentinel for the old single-spot/point selection paths.
	std::uint32_t spotLightIndex_ = Lotte::Material::NoIndex;
	std::uint32_t pointLightIndex_ = Lotte::Material::NoIndex;
	/// @brief CPU-assigned cluster light map: 16 x (8 x 24) RGBA8 texels.
	Lotte::Gfx::WriteableTexture2D clusterMap_;
	/// @brief GPU compute cluster assignment; used when the backend creates its pipeline.
	Lotte::Gfx::ClusterPass clusterPass_;
	Lotte::Gfx::SkyboxPass skybox_;
	Lotte::Procedural::ProceduralMaterialPass proceduralPass_;
	Lotte::Gfx::ProceduralMaterialTextures proceduralTextures_;
	Lotte::Procedural::ProceduralMaterialParams proceduralParams_ {};
	Lotte::Procedural::TerrainMaterialPass terrainPass_;
	Lotte::Procedural::TerrainGpuParams terrainParams_ {};
	std::vector<float> terrainElevation_;
	/// @brief GPU height texture for the terrain-conforming grass scatter (`bGrass` + terrain).
	std::optional<Lotte::Texture> terrainHeightTexture_;
	bool proceduralMaterial_ = false;
	bool proceduralTerrain_ = false;
	bool proceduralReady_ = false;
	std::uint32_t proceduralSize_ = 128u;
	/// @brief Chunked grass field (`bGrass`): scatter, draw, LOD meshes and the chunk table.
	bool grassEnabled_ = false;
	Lotte::Gfx::GrassScatterPass grassScatter_;
	Lotte::Gfx::GrassDraw grassDraw_;
	Lotte::Gfx::GrassFieldSettings grassSettings_ {};
	std::vector<Lotte::Gfx::GrassChunk> grassChunks_;
	std::optional<Lotte::Gfx::MeshData> grassBladeData_;
	std::optional<Lotte::Gfx::MeshData> grassQuadData_;
	std::unique_ptr<Lotte::Gfx::UploadedMesh> grassBladeMesh_;
	std::unique_ptr<Lotte::Gfx::UploadedMesh> grassQuadMesh_;
	std::vector<Lotte::Gfx::MeshDrawRange> grassBladeRanges_;
	std::vector<Lotte::Gfx::MeshDrawRange> grassQuadRanges_;
	/// @brief FFT ocean and water surface (`bWater`).
	bool waterEnabled_ = false;
	Lotte::Gfx::OceanFftPass oceanPass_;
	Lotte::Gfx::WaterPass waterPass_;
	/// @brief Screen-space reflections over the opaque scene for the water surface (slot 17).
	///        Its Hi-Z chain is the HDR chain's (`HdrChain::recordDepthHierarchy`).
	Lotte::Gfx::ScreenSpaceReflectionPass reflectionPass_;
	std::optional<Lotte::Gfx::RenderTarget> reflectionTarget_;
	/// @brief Water surface prepass: encoded meso normal (colour) + surface depth (depth attachment).
	std::optional<Lotte::Gfx::RenderTarget> reflectionSurface_;
	Lotte::Gfx::OceanSettings oceanSettings_ {};
	std::optional<Lotte::Gfx::MeshData> waterGridData_;
	std::unique_ptr<Lotte::Gfx::UploadedMesh> waterGridMesh_;
	std::vector<Lotte::Gfx::MeshDrawRange> waterGridRanges_;
	/// @brief `bLensFlare`: additive lens-flare look plus its projected Sandbox light sprite.
	bool lensFlareEnabled_ = false;
	/// @brief Probe-grid ambient (`bProbes`): `ProbeUpdatePass` over a fixed world-space grid.
	bool probesEnabled_ = false;
	std::optional<Lotte::Gfx::ProbeUpdatePass> probePass_;
	std::uint32_t probeBounces_ = 2u;
	glm::fvec3 probeBoundsMin_ { -30.0f, -15.0f, -30.0f };
	glm::fvec3 probeBoundsMax_ { 30.0f, 20.0f, 30.0f };
	glm::uvec3 probeCounts_ { 8u, 4u, 8u };
	Lotte::Texture skyCube_;
	std::array<std::vector<std::uint8_t>, 6> skyFaceData_;
	/// @brief GPU-preprocessed IBL targets owned by the prefilter pass (`recordEnvironmentIbl`).
	std::optional<Lotte::Gfx::IblPrefilterPass> iblPrefilter_;
	bool environmentIbl_ = false;
	std::uint32_t environmentMips_ = 1u;
	std::uint32_t textureLimit_ = 1024u;
	Lotte::Gfx::AntialiasMode antialias_ = Lotte::Gfx::AntialiasMode::Smaa;
	bool hashedAlpha_ = false;
	/// @brief `bWboit`: the transparent queue runs through the WBOIT emit stage, not blended draws.
	bool wboit_ = false;
	/// @brief `uWboitLayers`: WBOIT layers per pixel (`1..Material::kWboitMaxLayers`).
	std::uint8_t wboitLayers_ = 1;
	bool taa_ = false;
	/// @brief Previous frame's unjittered canonical view-projection for temporal AA history.
	glm::mat4 previousCanonicalViewProjection_ { 1.0f };
	std::unique_ptr<SceneCamera> camera_;
	Lotte::Gfx::FrameUniforms frame_;
	Lotte::Gfx::PunctualLightBlock lights_;
	std::string error_;
	std::uint64_t revision_ = 1u;
	std::uint32_t triangles_ = 0;
	std::string sceneName_ = "Sponza Demo";
	bool sponza_ = true;
	/// @brief Built-in water viewer (`SceneDescription::waterViewer`): no glTF sources.
	bool waterViewer_ = false;
	/// @brief Whether the clips loop; false for a demo whose voice plays once.
	bool loopAnimations_ = true;
	/// @brief Viseme tracks expanded when the geometry is ready (`SceneDescription::visemes`).
	std::vector<SceneDescription::VisemeSource> visemeSources_;
	float moveSpeed_ = 16.0f;
	float nearPlane_ = 0.1f;
	float farPlane_ = 16384.0f;
	float cascadeFarPlane_ = 80.0f;
	float environmentIntensity_ = 0.3f;
	float aoWorldRadius_ = 2.5f;
	float aoBias_ = 0.02f;

	Euph::Asset::AssetCatalog catalog_;
	Euph::Asset::ResourceRegistry cpuRegistry_;
	Euph::Asset::ResidencyManager residency_;
	Elv::Util::ThreadPool pool_;
	std::unique_ptr<Euph::Asset::StreamingScheduler> scheduler_;
	Lotte::Asset::GpuAssetStreamer gpuStreamer_;

	std::vector<Source> sources_;
	std::vector<TextureRecord> textures_;
	std::unordered_map<std::string, Euph::Asset::AssetId> textureByPath_;
	std::unordered_map<Euph::Asset::AssetId, std::size_t> textureIndex_;
	std::vector<std::unique_ptr<MaterialDraw>> draws_;
	Lotte::Scene::SceneGraph sceneGraph_;
	std::vector<NodeRecord> sceneNodes_;
	std::vector<std::uint32_t> sceneRoots_;
		std::vector<BuildUnit> buildUnits_;
	/// @brief One entry per glTF skin: the scene node that composes its palette each frame.
	std::vector<SkinRuntime> skins_;
	/// @brief Imported node/morph keyframe clips; the scene animation manager drives them.
	Lotte::Scene::SceneAnimationManager animationManager_;
	double animationTime_ = 0.0;
	std::vector<std::unique_ptr<MaterialAnimationRuntime>> materialAnimations_;
	bool animationsInitialized_ = false;
	/// @brief Material-to-pipeline cache: one backend pipeline per (shader, layout, material state),
	///        with the fixed-function state baked into the pipeline at creation.
	Lotte::Gfx::MaterialPipelineCache materialPipelineCache_;
	/// @brief Coalesces the low-visible-primitive diagnostic to one line per episode.
	bool lowVisibilityLogged_ = false;
	/// @brief Live GPU mip-level Hi-Z occlusion consumer (2-frame ring).
	std::unique_ptr<Lotte::Gfx::HiZOcclusionConsumer> hiZConsumer_;
	std::vector<Elv::Util::Aabb> hiZCandidateBounds_;
	std::vector<std::uint32_t> drawItemCandidateOffsets_;
	glm::fvec3 previousOcclusionEye_ { 0.0f };
	glm::fvec3 previousOcclusionForward_ { 0.0f, 0.0f, -1.0f };
	bool previousOcclusionPoseValid_ = false;
	std::uint32_t occludedItems_ = 0u;
	/// @brief True when static spot/point shadow atlases need to be re-rendered.
	bool staticShadowsDirty_ = true;
	/// @brief Per-cascade cached light matrices so unchanged cascade tiles skip re-rendering.
	std::array<glm::mat4, 3> cachedCascadeVp_ {};
	std::array<bool, 3> cachedCascadeValid_ { false, false, false };
	std::optional<Lotte::Gfx::MeshData> depthClearData_;
	std::unique_ptr<Lotte::Gfx::UploadedMesh> depthClearMesh_;
	Lotte::Gfx::MeshDrawRange depthClearRange_ {};
	/// @brief Opt-in gate for Hi-Z depth pyramid build + synchronous verdict readback.
	bool hiZOcclusion_ = false;
	/// @brief True when any uploaded draw uses the transmission/refraction target.
	bool hasTransmissiveDraws_ = false;
	/// @brief True when the last Deferred frame queued at least one transmissive surface draw.
	bool deferredHasTransmissiveDraws_ = false;
	/// @brief True when the outline mask holds a drawn selection and needs clearing on deselect.
	bool outlineMaskPopulated_ = true;
	/// @brief Per-pass GPU + CPU profiler state (disabled unless `--profile`, `bProfile`, or `F4`).
	bool profileEnabled_ = false;
	bool profilePoolsReady_ = false;
	bool profileQueriesSupported_ = false;
	float profileTimestampPeriodNs_ = 0.0f;
	static constexpr std::uint32_t kProfileQueryCount = 14u;
	std::array<Lotte::QueryPool, 3> profilePools_ {};
	std::array<bool, 3> profilePoolWritten_ {};
	std::uint64_t profileFrameCount_ = 0u;
	std::array<std::uint64_t, kProfileQueryCount> lastGpuTicks_ {};
	bool lastGpuTicksValid_ = false;
	double profShadowMs_ = 0.0;
	double profPrepMs_ = 0.0;
	double profPrepassMs_ = 0.0;
	double profForwardMs_ = 0.0;
	double profPostMs_ = 0.0;
	double profHostRecordMs_ = 0.0;
	double profEndFrameMs_ = 0.0;
	double profFrameDeltaMs_ = 0.0;
	std::uint32_t profCpuSamples_ = 0u;
	std::uint32_t profHostSamples_ = 0u;
	std::size_t profShadowDraws_ = 0u;
	std::size_t profPrepassDraws_ = 0u;
	std::size_t profOpaqueDraws_ = 0u;
	std::size_t profCoreOpaqueDraws_ = 0u;
	std::size_t profTranspDraws_ = 0u;
	std::size_t profCoreTranspDraws_ = 0u;
	static void onProfileQueryResults(const std::uint64_t* values, std::uint32_t count,
		void* userData);
	/// @brief Reusable per-frame batch vectors to avoid heap churn inside `render()`.
	struct VisibleRef {
		std::size_t draw = 0;
		std::size_t item = 0;
	};
	std::vector<VisibleRef> opaqueRefs_;
	std::vector<VisibleRef> transparentRefs_;
	std::vector<Lotte::Gfx::ShadowPass::BatchTile> shadowBatchTiles_;
	std::vector<std::vector<Lotte::Gfx::ShadowPass::BatchDraw>> shadowBatchTileDraws_;
	std::vector<Lotte::Gfx::ShadowPass::BatchTile> staticShadowBatchTiles_;
	std::vector<std::vector<Lotte::Gfx::ShadowPass::BatchDraw>> staticShadowBatchTileDraws_;
	std::vector<Lotte::Gfx::ShadowPass::BatchTile> instShadowBatchTiles_;
	std::vector<std::vector<Lotte::Gfx::ShadowPass::BatchDraw>> instShadowBatchTileDraws_;
	std::vector<Lotte::Gfx::ShadowPass::BatchDraw> depthPrepassDraws_;
	std::vector<Lotte::Gfx::ShadowPass::BatchDraw> staticDepthPrepassDraws_;
	std::vector<Lotte::Gfx::ShadowPass::BatchDraw> instDepthPrepassDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> earlyZOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreEarlyZOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> instEarlyZOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreInstEarlyZOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> opaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> instOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreInstOpaqueBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> transmissiveBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> transparentBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreTransparentBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> instTransparentBatchDraws_;
	std::vector<Lotte::Gfx::ForwardPass::BatchDraw> coreInstTransparentBatchDraws_;
	/// @brief Opt-in `SpirvAsm` Core-PBR forward material state (`--graph-materials` / `bGraphMaterials`).
	bool graphMaterialsEnabled_ = false;
	Lotte::Gfx::GraphMaterialCache graphMaterialCache_;
	std::unordered_map<std::uint32_t, std::shared_ptr<const Lotte::Gfx::CompiledGraphMaterial>>
		graphArchetypes_;
	std::vector<Lotte::Gfx::GraphMaterialInstance> graphStaticInstances_;
	std::vector<Lotte::Gfx::GraphMaterialInstance> graphInstInstances_;
	std::size_t graphStaticCount_ = 0u;
	std::size_t graphInstCount_ = 0u;
	std::vector<std::size_t> graphStaticInstIndices_;
	std::vector<std::size_t> graphInstInstIndices_;
	std::vector<Lotte::Gfx::ForwardPass::GraphBatchDraw> graphStaticDraws_;
	std::vector<Lotte::Gfx::ForwardPass::GraphBatchDraw> graphInstDraws_;
	std::size_t buildCursor_ = 0;
	bool geometryUploaded_ = false;

	Progress progress_;
	Euph::Asset::StreamProgress lastCpuProgress_;
	Lotte::Asset::GpuStreamProgress lastGpuProgress_;
	std::uint64_t cpuBudget_ = 1536ull << 20;
	std::uint64_t gpuBudget_ = 768ull << 20;
	std::uint64_t geometryGpuBytes_ = 0;

	enum class Phase : std::uint8_t { Reading, Parsing, Building, Uploading, Ready, Failed };
	Phase phase_ = Phase::Reading;
	Euph::Asset::AssetId nextAssetId_ = 1;

	void addSource(const std::string& label, const std::string& directory,
		const std::string& document, const std::vector<std::string>& buffers);
	void frameScene();
	void requestSources();
	void parseSources();
	void createDrawsAndBuildUnits();
	void collectLights();
	void loadSkybox();
	/// @brief Records the GPU irradiance/prefilter/BRDF-LUT dispatches from the uploaded sky cube.
	void recordEnvironmentIbl();
	void buildClusterMap();
	void buildFrameGraph();
	/// @brief Installs the WBOIT emit pipelines on the current `hdr_` chain (create and resize).
	void installWboitEmit();
	/// @brief (Re)creates `deferredPass_` and `deferredWboit_` when @ref deferredEnabled_ is set.
	void createDeferredResources();
	/// @brief Installs the outline mask pipelines on the current `hdr_` chain (create and resize).
	void installOutlineMask();
	void queueTextures();
	void buildOneUnit();
	void initializeAnimations();
	/// @brief Expands every declared viseme track into `MorphWeights` clips (`visemeSources_`).
	void initializeVisemeClips();
	void updateAnimations(float deltaSeconds);
	void rebuildUnitVertices(Source& source, MaterialDraw& draw, BuildUnit& unit);
	/// @brief Palette of the skin @p unit is bound to, or null for a static primitive.
	[[nodiscard]] const Lotte::Gfx::SkinPalette* skinPaletteFor(const BuildUnit& unit) const noexcept;
	void pumpGpu();
	void uploadGeometry();
	void updateProgress();
	void fail(std::string message);
	[[nodiscard]] std::string resolveImagePath(const Source& source, const std::string& uri) const;
	[[nodiscard]] Euph::Asset::AssetId textureForMaterial(const Source& source,
		std::uint32_t materialIndex,
		Lotte::Material::TextureSlot slot = Lotte::Material::TextureSlot::BaseColour);
};

} // namespace Sandbox

#endif // SANDBOX_GLTFSCENEVIEW_HPP
