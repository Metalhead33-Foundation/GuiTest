#ifndef LTESHELLPASS_HPP
#define LTESHELLPASS_HPP
/**
 * @file LteShellPass.hpp
 * @brief Records the instanced shell-layer draws: `shell.vert`/`shell.frag` over a mesh.
 *
 * One `record` call opens a load-preserving pass on the caller's target, sets the rasterizer state
 * to `CullMode::NoCulling` (the back faces of an extruded shell are visible, as in Acerola's
 * `Shell.shader`), binds the mesh at vertex binding 0 and the pass's per-instance shell-index
 * stream at vertex binding 1 (`OpBindVertexBuffer{ binding = 1, instanceDivisor = 1 }`), and
 * records **one** indexed instanced draw with `instanceCount = shellLayerCountForDistance(...)`.
 * The shell index is the per-instance attribute at location 3 (`TEXCOORD3`), so no per-shell
 * uniform update is recorded.
 *
 * The CPU half of the look is `Material/LteShell.hpp` (`shellLayerOffset`,
 * `shellStrandCoverage`, `shellAmbientOcclusion`, `shellShade`); the fragment stage transcribes
 * those and `Material::shadePbr` through `pbr_shading.hlsl`. @ref recordShadow records the same
 * shell extrusion into a shadow cascade with `shell_shadow.vert`/`shell_shadow.frag`, a depth-only
 * pipeline whose fragment stage keeps the identical strand-coverage cut.
 *
 * @section lte_shell_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the frame and material blocks | `Gfx::FrameUniforms` (`LteForwardPass.hpp`) and `Material::SurfaceConstants` (`LteShading.hpp`) | a second frame/material block |
 * | the shell formulas | `shell_common.hlsl` (GPU) and `Material/LteShell.hpp` (CPU) | a second shell arithmetic |
 * | the per-instance shell index | `Kld::VertexStepMode::Instance`, `VertexLayoutBuilder::withInstance`, `Gfx::recordBindVertexStream` | a per-shell uniform update loop |
 * | the `Cull Off` state | `RenderStateCache` / `Material::RenderState` (`GFX/LtePipelineCache.hpp`) | a private rasterizer-state op |
 * | the draw | `Gfx::recordBind`/`Gfx::recordDrawInstanced` (`GFX/LteMesh.hpp`) | a second index/offset conversion |
 * | the pass and viewport | `RenderTarget::beginPass`, `ClipSpaceConventions::halRect` | a second viewport flip |
 * | resources | `ResourceFactory`, `VertexLayoutBuilder`, embedded shaders | a second pipeline or resource cache |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Material/LteShell.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <array>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/** @brief Per-call choices for @ref ShellPass::record. */
struct ShellDrawOptions {
	/// @brief View distance for @ref Material::shellLayerCountForDistance; `0` draws every layer.
	float viewDistance = 0.0f;
	/// @brief Direction the curvature displacement bends towards; unused while
	///        `ShellSettings::displacementStrength` is zero.
	glm::vec3 displacementDirection { 0.0f, 0.0f, 0.0f };
	/// @brief The material's base-colour texture; `0` binds a 1x1 white fallback.
	Kld::HandleId baseColourTexture = 0;
	/// @brief Pass load/clear policy; the defaults keep the opaque scene colour and depth.
	RenderPassOptions pass { false, false };
};

/**
 * @brief The shell-layer draw recorder.
 *
 * Owns the pipeline, the per-instance shell-index vertex buffer (one `float` per layer, filled
 * `0, 1, ..., maxLayers - 1`), the frame/shell/material uniform buffers, a wrapping linear sampler
 * and a 1x1 white texture for a material without a base colour map. Prepared records go to the
 * factory's command buffer.
 */
class MH_LOTTE_API ShellPass {
public:
	ShellPass();
	~ShellPass();
	ShellPass(const ShellPass&) = delete;
	ShellPass& operator=(const ShellPass&) = delete;
	ShellPass(ShellPass&&) noexcept;
	ShellPass& operator=(ShellPass&&) noexcept;

	/**
	 * @brief Creates the pipeline and the pass's resources.
	 * @param factory Factory that records every create/destroy command.
	 * @param maxLayers Capacity of the per-instance shell-index stream; must be non-zero.
	 * @throws std::invalid_argument When @p maxLayers is zero.
	 */
	[[nodiscard]] static ShellPass create(ResourceFactory& factory,
			std::uint32_t maxLayers = 64);

	/** @brief True when the pipeline and the per-instance stream exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Capacity of the per-instance shell-index stream. */
	[[nodiscard]] std::uint32_t maxLayers() const noexcept { return maxLayers_; }
	/** @brief The per-instance shell-index vertex buffer (bound at binding 1). */
	[[nodiscard]] Kld::HandleId instanceStream() const noexcept { return instanceStream_.id(); }

	/**
	 * @brief Records the shell draws of @p mesh.
	 * @param target Target the opaque scene was drawn into; the pass loads it (`options.pass`).
	 * @param frame The frame block, as `frameUniformsOf(camera, lights)` builds it.
	 * @param surface The material's base-colour/metallic-roughness block.
	 * @param mesh World-space mesh to instance; no draw is recorded when it has no indices.
	 * @param range Index range; its `instanceCount` is replaced by the LOD layer count.
	 * @param settings Shell shape, strand mask, AO and LOD.
	 * @param options View distance, displacement direction, base map and pass options.
	 * @throws std::logic_error When the pass or @p target is invalid.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
			const Material::SurfaceConstants& surface, const MeshView& mesh,
			const MeshDrawRange& range, const Material::ShellSettings& settings,
			const ShellDrawOptions& options = {});

	/**
	 * @brief Records the depth-only shell draw into one shadow cascade.
	 * @param shadowTarget The cascade's depth target.
	 * @param lightViewProjection The light camera's combined view-projection.
	 * @param frame The frame block (the alpha-test parameters of the coverage cut).
	 * @param mesh World-space mesh to instance; no draw when it has no indices.
	 * @param range Index range; its `instanceCount` is replaced by the LOD layer count.
	 * @param settings Shell shape, strand mask and LOD (AO is unused by a depth pass).
	 * @param options View distance (layer count), displacement direction and pass options.
	 * @throws std::logic_error When the pass or @p shadowTarget is invalid.
	 */
	void recordShadow(const RenderTarget& shadowTarget, const glm::mat4& lightViewProjection,
			const FrameUniforms& frame, const MeshView& mesh, const MeshDrawRange& range,
			const Material::ShellSettings& settings, const ShellDrawOptions& options = {});

private:
	struct ShellUniforms;
	ResourceFactory* factory_ = nullptr;
	std::uint32_t maxLayers_ = 0;
	Lotte::Pipeline pipeline_;
	Lotte::Pipeline shadowPipeline_;
	Buffer shadowProjectionBuffer_;
	Buffer frameBuffer_;
	Buffer shellBuffer_;
	Buffer surfaceBuffer_;
	Buffer instanceStream_;
	Sampler sampler_;
	std::optional<Texture> whiteFallback_;
	std::array<std::uint8_t, 4> whitePixels_ { 255u, 255u, 255u, 255u };
	std::shared_ptr<FrameUniforms> frameData_;
	std::shared_ptr<glm::mat4> shadowProjection_;
	std::shared_ptr<ShellUniforms> shellData_;
	std::shared_ptr<Material::SurfaceConstants> surfaceData_;
	RenderStateCache stateCache_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESHELLPASS_HPP
