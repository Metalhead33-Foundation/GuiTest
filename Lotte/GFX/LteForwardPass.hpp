#ifndef LTEFORWARDPASS_HPP
#define LTEFORWARDPASS_HPP
/**
 * @file LteForwardPass.hpp
 * @brief The first renderer: a camera, a target, one Lambert surface, one draw.
 *
 * This is step 2 of `docs/graphics/RENDERING_ROADMAP.md` §7, and it is deliberately the smallest
 * thing that can be called a renderer: it records **one** pass into a `RenderTarget`, binds **one**
 * pipeline, binds **one** mesh and draws **one** range. Tier 0 of the roadmap is "something
 * visible", not "a scene graph", and a pass that draws one mesh is what a scene loop is written
 * around.
 *
 * The recorded sequence is fixed, and `UnitTests '[forwardpass]'` asserts it command by command:
 *
 * ```text
 * BeginRenderPass -> SetViewport -> BindPipeline -> BindVertexBuffer -> BindIndexBuffer
 *     -> BindTexture(0, shadow) -> BindSampler(0) -> BindUniformBuffer(0, frame)
 *     -> BindUniformBuffer(1, surface) -> DrawIndexedTriangles -> EndRenderPass
 * ```
 *
 * @section lte_forward_pass_uniforms The two uniform blocks
 *
 * | Slot | Contents | Owner |
 * |---|---|---|
 * | 0 | `FrameUniforms`: `mat4 viewProjection`, `mat4 lightViewProjection`, the light direction, the light colour, ambient, the camera position, the shadow parameters | the pass, from @ref Lotte::Gfx::frameUniformsOf or @ref Lotte::Gfx::ForwardPass::record |
 * | 1 | `Material::SurfaceConstants`: base-colour factor and the unlit flag | the caller, per draw |
 *
 * Both are std140 blocks (208 and 32 bytes) and both are created by @ref Lotte::Gfx::ResourceFactory, so their
 * payloads are retained until submission exactly like every other recorded command. A block is
 * rebuilt only when its contents change, the same policy `Gfx::ColorGradingPass` uses - the
 * alternative is one GPU buffer allocation per frame for a 208-byte payload.
 *
 * The frame block holds the camera and the lights because those change per frame; the surface block
 * holds the material because that is what changes per draw. Splitting them is what lets a batching
 * renderer (§5.8) rebind only the second one between draws that share a camera.
 *
 * @section lte_forward_pass_shadow The shadow binding
 *
 * The fragment stage declares one sampled texture at slot 0 and one sampler at slot 0, which is the
 * directional shadow map's depth image (§5.3). Three things make that safe to declare
 * unconditionally:
 *
 * 1. `FrameUniforms::shadowParameters.x` is the enable flag, so a frame without a map never samples
 *    it and the fragment stage returns full visibility.
 * 2. A declared binding still needs a descriptor on Vulkan, so the pass keeps a 1x1 `R32F` texture
 *    holding `1.0` and binds it when the caller passes `0`. That texture is created on first use and
 *    owned by the pass, like `ColorGradingPass`'s identity cube.
 * 3. The light matrix and the biases travel in the frame block, filled by
 *    `DirectionalShadowMap::applyTo(FrameUniforms&)`. The CPU reference for the same lookup is
 *    `DirectionalShadowMap::visibility`, and `[shadow]` pins the two against each other.
 *
 * @section lte_forward_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface function the pass draws | `Material::shade`, `SurfaceInputs`, `LightSet`, `SurfaceConstants` (`Material/LteShading.hpp`) | a second Lambert |
 * | the shadow lookup's numbers | `DirectionalShadowMap`, `ShadowPass` (`GFX/LteShadowMap.hpp`) | a second light matrix or PCF tap |
 * | the pass bracket and its descriptor | `RenderTarget::beginPass` / `RenderPassScope` | a second begin/end pair |
 * | the camera and its backend-adapted projection | `Gfx::Camera` | a second view-projection |
 * | the mesh bindings and the indexed draw | `Gfx::recordBind` / `Gfx::recordDraw` (`GFX/LteMesh.hpp`) | a third copy of the stride and byte-offset arithmetic |
 * | the viewport rectangle | `ClipSpaceConventions::halRect` | a top-left/bottom-left conversion |
 * | pipelines, buffers and their payload lifetime | `Gfx::ResourceFactory`, `Gfx::Pipeline` | a second resource cache |
 *
 * @section lte_forward_pass_limits What this pass deliberately is not
 *
 * No depth state, blend state or rasterizer state is recorded: those are the *material's*
 * (`MaterialDescription::RenderState`) and belong to whatever keys pipelines on them, which is a
 * later step. No MSAA (§3.2), no resize policy (the caller recreates the target), and no frame graph
 * translation (§7.1 lists all three as not yet owned). What it does own is the ordering, because the
 * ordering is the part a backend cannot fix for you.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/**
 * @brief The per-frame uniform block: two matrices, then five `vec4`s.
 *
 * The layout is std140, which is what both the shader's `cbuffer FrameConstants : register(b0)`
 * and a WGSL `struct` of `mat4x4<f32>` values plus `vec4<f32>`s produce: 128 + 5 x 16 bytes. The
 * `w` components are padding - a `vec3` in a uniform block still occupies a `vec4`, so making the
 * padding explicit is what keeps the C++ side and the shader from drifting apart.
 */
struct FrameUniforms {
	/// @brief `projection * view`, as @ref Camera::viewProjection returns it.
	glm::mat4 viewProjection { 1.0f };
	/// @brief The directional light camera's world-to-clip matrix, from @ref DirectionalShadowMap.
	///
	/// Added with step 4 of `RENDERING_ROADMAP.md` §7: the shadow map is sampled in the fragment
	/// stage, so the matrix that projects a receiver into it belongs to the frame block rather than
	/// to a block of its own - every draw in a frame shares one light camera.
	glm::mat4 lightViewProjection { 1.0f };
	/// @brief Direction **towards** the light in world space; `w` unused.
	glm::fvec4 lightDirection { 0.0f, 1.0f, 0.0f, 0.0f };
	/// @brief Linear radiance of the directional light; `w` unused.
	glm::fvec4 lightColour { 1.0f, 1.0f, 1.0f, 0.0f };
	/// @brief Ambient radiance; `w` unused.
	glm::fvec4 ambient { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief World-space camera position; `w` unused.
	///
	/// Added with the GGX step: the specular lobe needs a view vector, and the shader derives it as
	/// `cameraPosition - worldPosition`. Everything before Cook-Torrance ignored it.
	glm::fvec4 cameraPosition { 0.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief The shadow lookup's parameters, the ones `DirectionalShadowMap` computes its
	 *        reference from: `x` 1 when a map is bound, `y` one texel in `[0, 1]` UV units,
	 *        `z` the normal bias, `w` the slope bias.
	 *
	 * `x == 0` is the documented "no map" state, and the fragment shader returns full visibility
	 * without sampling - which is also why the pass can bind a 1x1 fallback texture and still draw
	 * a complete pipeline.
	 */
	glm::fvec4 shadowParameters { 0.0f, 1.0f, 0.0f, 0.0f };
};

/// @brief The frame block must stay one 208-byte std140 block.
static_assert(sizeof(FrameUniforms) == 208,
			  "FrameUniforms must stay one 208-byte std140 uniform block");

/**
 * @brief Fills the per-frame block from a camera and a light set.
 * @param camera Camera whose `viewProjection()` is uploaded.
 * @param lights The directional light and the ambient term.
 * @return The block; the light direction is passed through unnormalized (the shader normalizes it).
 */
[[nodiscard]] MH_LOTTE_API FrameUniforms frameUniformsOf(const Camera& camera,
														  const Material::LightSet& lights) noexcept;

/**
 * @brief Records the forward pass: one pipeline, one mesh range, one draw.
 *
 * Move-only (the buffer and pipeline proxies own Kaldi handles and record their own destroy
 * commands). Create it once - it owns the pipeline and the two uniform buffers - then call
 * @ref record every frame.
 *
 * The object must outlive submission of the commands `record` produced: `CreatePipeline` keeps
 * pointers into the shader descriptors and the layout block it was given, and the vertex
 * descriptor points at the `Pipeline`'s attribute array. That is the same contract every recorder
 * in this tree follows (`GFX/LteResourceFactory.hpp`).
 */
class MH_LOTTE_API ForwardPass {
public:
	/** @brief Creates an empty, invalid pass. */
	ForwardPass();
	~ForwardPass();

	ForwardPass(const ForwardPass&) = delete;
	ForwardPass& operator=(const ForwardPass&) = delete;
	ForwardPass(ForwardPass&&) noexcept;
	ForwardPass& operator=(ForwardPass&&) noexcept;

	/**
	 * @brief Records the pipeline - its two shader modules and its vertex layout.
	 * @param factory Factory that records every create/destroy command.
	 * @param pipeline The shader binaries and the vertex input the pass draws with; copied, so the
	 *        caller may drop its own copy afterwards.
	 * @param skinned Declare the joint-palette storage buffer at slot 0 of set 3. The caller must
	 *        then use the palette overload of @ref record; a non-skinned pass cannot bind one.
	 * @return The pass.
	 * @throws std::invalid_argument When @p pipeline has no shader binary.
	 *
	 * The pipeline is built for that pipeline's own vertex layout - `Pipeline::vertexInput()` - so
	 * the descriptor the backend sees and the one `Gfx::recordBind` takes the stride from cannot
	 * disagree. The two uniform blocks are declared for the stages that read them: the frame block
	 * for vertex and fragment, the surface block for the fragment stage only. A skinned pipeline
	 * adds one read-only vertex-stage storage buffer for the `mat4` palette. The shadow texture and
	 * its sampler are declared for the fragment stage on **every** pipeline, because the same
	 * fragment module reads them (see the file comment's shadow section).
	 */
	static ForwardPass create(ResourceFactory& factory, const Pipeline& pipeline,
							  bool skinned = false);

	/** @brief True when the Kaldi pipeline exists. */
	[[nodiscard]] bool isValid() const noexcept { return pipelineHandle_.id() != 0; }
	/** @brief The graphics pipeline handle the pass binds. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept { return pipelineHandle_.id(); }
	/** @brief The per-frame uniform buffer bound at slot 0. */
	[[nodiscard]] Kld::HandleId frameUniformBuffer() const noexcept { return frameBuffer_.id(); }
	/** @brief The per-draw surface uniform buffer bound at slot 1. */
	[[nodiscard]] Kld::HandleId surfaceUniformBuffer() const noexcept
	{
		return surfaceBuffer_.id();
	}

	/**
	 * @brief Records one pass and one draw into a target.
	 * @param target Target whose pass brackets the draw; its extents become the viewport.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; a view with no geometry records nothing at all.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMap The shadow target's **depth image**, or `0` for an unshadowed frame.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * The target's colour image is what the caller composites afterwards; this pass does not
	 * resolve, copy or present anything.
	 *
	 * @p shadowDepthMap is a *handle*, not a `DirectionalShadowMap`: the map's CPU half owns the
	 * light camera and the biases (and fills @p frame through `applyTo`), while the depth image
	 * belongs to whichever `RenderTarget` `ShadowPass` rendered into. Both must describe the same
	 * frame, which is why they are passed together rather than each defaulting separately.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one *textured* draw into a target.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; its layout should carry `TexCoord0`.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMap The shadow target's depth image, or `0`.
	 * @param baseColourTexture The material's base-colour texture, or `0` for the white fallback.
	 * @param options Clear choices of the pass.
	 *
	 * The albedo product is `baseColourFactor * baseColourTexture * vertexColour`, which is what the
	 * fragment module documents; the fallback makes the texture optional, so this is an overload
	 * rather than a required argument everywhere.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
				Kld::HandleId baseColourTexture, const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one draw into a target, without a shadow map.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; a view with no geometry records nothing at all.
	 * @param range Submesh range to draw.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, const RenderPassOptions& options = {})
	{
		record(target, frame, surface, mesh, range, 0, options);
	}

	/**
	 * @brief Records one pass and one hard-skinned draw.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Skinned mesh to bind; its layout must include `Joints0` and `Weights0`.
	 * @param range Submesh range to draw.
	 * @param palette Palette uploaded into the storage buffer; this call records its per-frame
	 *        `recordUpdate()` before opening the pass, then binds the buffer at slot 0 of set 3.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid or was not created with `skinned = true`.
	 *
	 * The palette update is deliberately part of this call: the CPU matrices and the vertex shader
	 * must describe the same frame, and a caller that uploaded a stale palette would otherwise get
	 * a draw that looks like a pose one frame behind. `UploadedSkinPalette::recordCreate()` remains
	 * the one-time setup call; only ownership of the per-frame update moves here.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, UploadedSkinPalette& palette,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one draw, building the frame block from a camera and lights.
	 * @param target Target whose pass brackets the draw.
	 * @param camera Camera for this frame.
	 * @param lights Directional light and ambient term.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind.
	 * @param range Submesh range to draw.
	 * @param options Clear choices of the pass.
	 */
	void record(const RenderTarget& target, const Camera& camera,
				const Material::LightSet& lights, const Material::SurfaceConstants& surface,
				const MeshView& mesh, const MeshDrawRange& range,
				const RenderPassOptions& options = {})
	{
		record(target, frameUniformsOf(camera, lights), surface, mesh, range, options);
	}

private:
	/// @brief The heap block `CreatePipeline` keeps pointers into until submission.
	struct Layout;
	/// @brief Rebuilds the frame buffer when @p frame differs from the last upload.
	void uploadFrame(const FrameUniforms& frame);
	/// @brief Rebuilds the surface buffer when @p surface differs from the last upload.
	void uploadSurface(const Material::SurfaceConstants& surface);
	/// @brief Binds @p shadowDepthMap, or the pass's fully-lit fallback when it is `0`.
	Kld::HandleId shadowTexture(Kld::HandleId shadowDepthMap);
	/// @brief @p baseColourTexture, or a 1x1 white texel when the material has none.
	Kld::HandleId baseTexture(Kld::HandleId baseColourTexture);
	/// @brief Shared recording path; @p palette is null for an unskinned draw.
	void recordDraw(const RenderTarget& target, const FrameUniforms& frame,
					const Material::SurfaceConstants& surface, const MeshView& mesh,
					const MeshDrawRange& range, UploadedSkinPalette* palette,
					Kld::HandleId shadowDepthMap, Kld::HandleId baseColourTexture,
					const RenderPassOptions& options);

	ResourceFactory* factory_ = nullptr;
	/// @brief Owns the SPIR-V words and the vertex attributes the created pipeline points at.
	Pipeline pipeline_;
	Lotte::Pipeline pipelineHandle_;
	Buffer frameBuffer_;
	Buffer surfaceBuffer_;
	/// @brief Payload of @ref frameBuffer_; `createBuffer` retains it until submission.
	std::shared_ptr<FrameUniforms> frameData_;
	/// @brief Payload of @ref surfaceBuffer_.
	std::shared_ptr<Material::SurfaceConstants> surfaceData_;
	bool hasFrame_ = false;
	bool hasSurface_ = false;
	FrameUniforms lastFrame_ {};
	Material::SurfaceConstants lastSurface_ {};
	/// @brief True when the pipeline was created with the palette storage layout.
	bool skinning_ = false;
	/// @brief The sampler every shadow lookup uses.
	Sampler shadowSampler_;
	/// @brief 1x1 `R32F` texture holding `1.0`, bound when the caller passes no map.
	std::optional<Texture> shadowFallback_;
	/// @brief What @ref shadowFallback_'s texel points at; the upload reads it at submission.
	std::shared_ptr<float> shadowFallbackData_;
	/// @brief The sampler every base-colour lookup uses: linear filtering, wrapping. A level's
	///        textures tile, and the shadow sampler's nearest/clamp would turn a tiled wall into
	///        a smear of its edge texels.
	Sampler baseSampler_;
	/// @brief 1x1 white texture bound when the material names no base-colour texture.
	std::optional<Texture> baseFallback_;
	/// @brief What @ref baseFallback_'s texel points at.
	std::shared_ptr<glm::fvec4> baseFallbackData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFORWARDPASS_HPP
