#ifndef LTEKALDIGUIRENDERER_HPP
#define LTEKALDIGUIRENDERER_HPP
/**
 * @file LteKaldiGuiRenderer.hpp
 * @brief The first concrete `Lotte::Gui::GuiRenderer:` records into Kaldi.
 *
 * `LteGuiRenderer.hpp` defined the primitive vocabulary and the batching policy but
 * shipped no implementation. This is that implementation, kept deliberately small:
 *
 * - two pipelines only: **coloured** (`ColouredGuiVertex`, used for solid quads,
 *   triangles, gradients and lines) and **textured** (`ColouredTexturedGuiVertex`,
 *   used for every textured quad, tinted or not);
 * - positions are converted to clip space on the CPU, so neither shader needs a
 *   uniform buffer, push constants or a camera - the renderer owns the viewport
 *   size instead. The transform is
 *   @ref Lotte::Gfx::ClipSpaceConventions::pixelToClip taken from the factory's
 *   device, which is what keeps the same pixel-space UI upright on Vulkan (y-down
 *   clip space) and on OpenGL/Direct3D (y-up);
 * - geometry accumulates in @ref Lotte::Gui::GuiGeometryBatch objects and is
 *   recorded by one end-of-frame `flush()`. A texture change closes the current
 *   textured *run* (a texture+sampler state plus its index range) and starts a new
 *   one, so draws are still grouped by state without recording anything mid-frame.
 *
 * @section lte_kaldi_gui_renderer_shaders Shaders
 *
 * The HLSL lives in `Lotte/Shaders/` and is compiled **at build time** by the
 * `ShaderGen` subproject into the modules this file looks up through
 * @ref Lotte::Gfx::embeddedShader (dxc, Vulkan SPIR-V 1.0, `spirv-opt -O`). Nothing
 * is compiled at construction time; see `docs/graphics/OFFLINE_SHADERS.md`.
 * The texture and sampler use the binding numbers the Vulkan backend documents
 * (`[[vk::binding(0, 0)]]` / `[[vk::binding(0, 1)]]`: set 0 is sampled textures,
 * set 1 is samplers), so the same pipeline also works on the GL backend, which
 * cross-compiles the blob with SPIRV-Cross.
 *
 * @section lte_kaldi_gui_renderer_frame Frame usage
 *
 * @code
 * renderer.beginFrame();                 // resets the CPU caches
 * renderer.render(someQuad);
 * cursor.render(renderer, mousePosition);
 * renderer.flush();                      // records uploads, state and draws
 * @endcode
 *
 * `flush()` must be called before the frame's command batch is submitted
 * (`KaldiContext::endFrame()`), because the upload commands point into the CPU
 * caches and those caches are only cleared by the next `beginFrame()`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Lotte/Gui/Core/LteGuiRenderCache.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteGuiVertex.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Construction-time settings of @ref KaldiGuiRenderer. */
struct KaldiGuiRendererSettings {
	/** @brief Initial framebuffer width in pixels; at least 1. */
	std::uint16_t viewportWidth = 1;
	/** @brief Initial framebuffer height in pixels; at least 1. */
	std::uint16_t viewportHeight = 1;
	/**
	 * @brief Clip-space y direction used by the pixel transform.
	 *
	 * Empty (the default) means "use the factory's conventions", which the factory
	 * derives from its device: `Down` on Vulkan, `Up` on OpenGL/Direct3D, `Up` when
	 * no device is attached. Set it explicitly only when rendering without a device
	 * (tests, offline recording).
	 */
	std::optional<Kld::ClipSpaceYAxis> clipSpaceYAxis;
	/** @brief Optional shader library used for built-in overrides and custom effects. */
	const Gfx::ShaderLibrary* shaderLibrary = nullptr;
	/** @brief Optional override shader names for the five built-in 2D pipelines. */
	std::string colourVertex;
	std::string colourFragment;
	std::string texturedVertex;
	std::string texturedFragment;
	std::string shapeVertex;
	std::string shapeFragment;
	std::string maskedVertex;
	std::string maskedFragment;
	std::string effectVertex;
	std::string effectFragment;
};

/**
 * @brief Kaldi-backed GUI renderer.
 *
 * Owns the two pipelines, one sampler, and the CPU geometry caches. Every Kaldi
 * proxy it owns records its destroy command into the factory's dispatcher, so the
 * renderer must be destroyed before the factory's dispatcher and device.
 */
class MH_LOTTE_API KaldiGuiRenderer final : public GuiRenderer {
public:
	/**
	 * @brief Compiles the shaders and creates the pipelines.
	 * @param factory Factory used for every Kaldi resource.
	 * @param settings Initial viewport size.
	 * @throws std::runtime_error When a shader fails to compile.
	 */
	explicit KaldiGuiRenderer(Gfx::ResourceFactory& factory,
				  KaldiGuiRendererSettings settings = {});
	~KaldiGuiRenderer() override;

	KaldiGuiRenderer(const KaldiGuiRenderer&) = delete;
	KaldiGuiRenderer& operator=(const KaldiGuiRenderer&) = delete;
	KaldiGuiRenderer(KaldiGuiRenderer&&) = delete;
	KaldiGuiRenderer& operator=(KaldiGuiRenderer&&) = delete;

	/** @brief Updates the pixel-to-clip-space transform for the next frame. */
	void setViewportSize(std::uint16_t width, std::uint16_t height) noexcept;
	/** @brief The current viewport size in pixels. */
	glm::fvec2 viewportSize() const noexcept;
	/** @brief The conventions the pixel transform follows. */
	const Gfx::ClipSpaceConventions& conventions() const noexcept { return conventions_; }

	/**
	 * @brief Resets the per-frame CPU caches.
	 *
	 * Call once at the start of every frame, before the first `render()` call. The
	 * previous frame's caches are only released here, after their submission has
	 * completed.
	 */
	void beginFrame();

	/// @name GuiRenderer
	///@{
	void render(const ColouredQuad& target) override;
	void render(const GradientQuad& target) override;
	void render(const ColouredTriangle& target) override;
	void render(const GradientTriangle& target) override;
	void render(const ColouredLine& target) override;
	void render(const GradientLine& target) override;
	void render(const TexturedQuad& target) override;
	void render(const ColouredTexturedQuad& target) override;
	void render(const GradientTexturedQuad& target) override;
	void render(const ColouredTexturedQuadCorners& target) override;
	bool supportsTexturedTriangles() const noexcept override { return true; }
	void render(const ColouredTexturedTriangle& target) override;
	void render(const ColouredTexturedPolygon& target) override;
	void render(const SdfRect& target) override;
	void render(const SdfArc& target) override;
	void render(const MaskedTexturedQuad& target) override;
	void render(const GuiEffectQuad& target) override;
	void render(const CustomEffectQuad& target) override;

	void pushBlendMode(GuiBlendMode mode) override;
	void popBlendMode() override;
	GuiBlendMode blendMode() const noexcept override;

	void pushTransform(const glm::fmat3& matrix) override;
	void popTransform() override;
	glm::fmat3 currentTransform() const noexcept override;

	void pushOpacity(float opacity) override;
	void popOpacity() override;
	float currentOpacity() const noexcept override;

	void pushTint(const glm::fvec4& tint) override;
	void popTint() override;
	glm::fvec4 currentTint() const noexcept override;

	/**
	 * @brief Registers an offline-compiled fragment shader for @ref CustomEffectQuad.
	 *
	 * Uses the configured @ref Gfx::ShaderLibrary when set, falling back to
	 * `Gfx::embeddedShader()`.
	 *
	 * @param fragmentShaderName Manifest or shader-library name.
	 * @return 1-based effect identifier for @ref CustomEffectQuad::effectId.
	 * @throws std::out_of_range When @p fragmentShaderName cannot be resolved.
	 */
	std::uint32_t registerCustomEffect(std::string_view fragmentShaderName);
	/** @brief Registers a custom fragment shader binary paired with the default effect vertex shader. */
	std::uint32_t registerCustomEffect(const Gfx::ShaderBinary& fragmentShader);
	/** @brief Registers a custom vertex/fragment shader binary pair for @ref CustomEffectQuad. */
	std::uint32_t registerCustomEffect(const Gfx::ShaderBinary& vertexShader,
									   const Gfx::ShaderBinary& fragmentShader);
	/** @brief Registers a custom effect resolved from @p library. */
	std::uint32_t registerCustomEffect(const Gfx::ShaderLibrary& library,
									   std::string_view fragmentName,
									   std::string_view vertexName = "gui.effect.vert");
	/** @brief Loads a custom effect from precompiled `.spv` file(s) via `Elv::Io::System`. */
	std::uint32_t registerCustomEffect(Elv::Io::System& io,
									   std::string_view fragmentPath,
									   std::string_view vertexPath = "");
	/** @brief Registers or replaces a named custom effect from shader binaries. */
	std::uint32_t registerNamedCustomEffect(std::string effectName,
											const Gfx::ShaderBinary& vertexShader,
											const Gfx::ShaderBinary& fragmentShader);
	/** @brief Registers or replaces a named custom effect from @p library. */
	std::uint32_t registerNamedCustomEffect(std::string effectName,
											const Gfx::ShaderLibrary& library,
											std::string_view fragmentName,
											std::string_view vertexName = "gui.effect.vert");
	/** @brief Registers or replaces a named custom effect loaded from `Elv::Io::System`. */
	std::uint32_t registerNamedCustomEffect(std::string effectName,
											Elv::Io::System& io,
											std::string_view fragmentPath,
											std::string_view vertexPath = "");
	/** @brief Resolves a named custom effect to its 1-based id, or `0` if unknown. */
	std::uint32_t findCustomEffect(std::string_view name) const noexcept override;
	/**
	 * @brief Records every pending batch, in the order textured, coloured, lines.
	 *
	 * Safe to call when nothing is pending.
	 *
	 * @warning `flush()` is the **last** renderer call of a frame. The upload
	 *          commands point into the CPU vertex caches, so appending more geometry
	 *          afterwards could reallocate those caches and invalidate the pointer
	 *          before the frame is submitted. Call @ref beginFrame() to start the
	 *          next frame's cache. The one sanctioned exception is the clip pair
	 *          below, which flushes for you and then starts a fresh batch.
	 */
	void flush() override;

	/** @brief Clipping is honoured: the renderer records a scissor per batch. */
	bool supportsClipping() const noexcept override { return true; }
	/**
	 * @brief Flushes the current batch and restricts the next one to @p rect.
	 * @param rect Rectangle in top-left pixels; clips nest by intersection.
	 */
	void pushClip(const Gfx::PixelRect& rect) override;
	/** @brief Flushes the current batch and ends the innermost clip. */
	void popClip() override;
	/** @brief Effective clip rectangle when a clip is pushed, or empty when unclipped. */
	std::optional<Gfx::PixelRect> activeClip() const noexcept override
	{
		return clipStack_.empty() ? std::nullopt : std::optional<Gfx::PixelRect>(clipRect());
	}
	///@}

	/**
	 * @brief The effective clip rectangle in top-left pixels.
	 *
	 * The whole viewport when no clip is pushed, otherwise the intersection of every pushed
	 * rectangle. Exposed because it is what a scroll area's own hit test needs to agree with.
	 */
	[[nodiscard]] Gfx::PixelRect clipRect() const noexcept;
	/** @brief Number of open @ref pushClip calls. */
	[[nodiscard]] std::size_t clipDepth() const noexcept { return clipStack_.size(); }

private:
	/** @brief One texture-state run inside the textured batch. */
	struct TexturedRun {
		/** @brief Texture and sampler bound for the run. */
		GuiTextureBinding binding;
		/** @brief First index of the run. */
		std::uint32_t indexBegin = 0;
		/** @brief Number of indices in the run. */
		std::uint32_t indexCount = 0;
	};

	/** @brief One texture-state run inside the masked batch. */
	struct MaskedRun {
		Kld::HandleId contentTexture = 0;
		Kld::HandleId maskTexture = 0;
		std::uint32_t indexBegin = 0;
		std::uint32_t indexCount = 0;
	};

	/** @brief One texture/pipeline run inside the effect batch. */
	struct EffectRun {
		Kld::HandleId sourceTexture = 0;
		std::uint32_t customEffectId = 0;
		std::uint32_t indexBegin = 0;
		std::uint32_t indexCount = 0;
	};

	/** @brief Owned custom effect pipeline built from an embedded fragment shader. */
	struct CustomEffectPipeline {
		Gfx::Pipeline shader;
		std::vector<Kld::ShaderBinaryDescriptor> descriptors;
		Kld::VertexDescriptor input {};
		Lotte::Pipeline pipeline;
	};

	/** @brief Applies the active 2D transform and converts pixels to clip space. */
	glm::fvec2 toNdc(glm::fvec2 pixel) const noexcept;
	/** @brief Applies active tint and opacity multipliers to @p colour. */
	glm::fvec4 modulateColour(const glm::fvec4& colour) const noexcept;
	/** @brief Builds the HAL blend state for a @ref GuiBlendMode. */
	static Kld::OpSetBlendState blendStateFor(GuiBlendMode mode) noexcept;
	/** @brief Ensures the textured run matches @p binding. */
	void ensureTexturedRun(const GuiTextureBinding& binding);
	/** @brief Appends four coloured corners as two triangles. */
	void appendColouredQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
				const glm::fvec4 (&colours)[4]);
	/** @brief Appends a tinted/plain textured quad, starting a run on a texture change. */
	void appendTexturedQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
				const glm::fvec2 (&uv)[2], const GuiTextureBinding& binding,
				const glm::fvec4 (&colours)[4]);
	/** @brief Records viewport, scissor and blend state. */
	void recordDrawState();
	/** @brief Records the pending textured runs. */
	void flushTextured();
	/** @brief Records the pending coloured triangle run. */
	void flushColoured();
	/** @brief Records the pending line run. */
	void flushLines();
	/** @brief Records pending SDF shape draws. */
	void flushShapes();
	/** @brief Records pending masked quad runs. */
	void flushMasked();
	/** @brief Records pending built-in and custom effect runs. */
	void flushEffects();

	/** @brief Non-owning resource factory. */
	Gfx::ResourceFactory& factory_;
	/** @brief Optional shader library borrowed from settings. */
	const Gfx::ShaderLibrary* shaderLibrary_ = nullptr;
	/** @brief Default vertex shader used when registering fragment-only custom effects. */
	Gfx::ShaderBinary defaultEffectVertex_;

	/** @brief Coloured pipeline: owning shader container, descriptors and Kaldi proxy. */
	Gfx::Pipeline colourShader_;
	std::vector<Kld::ShaderBinaryDescriptor> colourDescriptors_;
	Kld::VertexDescriptor colourInput_ {};
	Lotte::Pipeline colourPipeline_;

	/** @brief Textured pipeline: owning shader container, descriptors and Kaldi proxy. */
	Gfx::Pipeline texturedShader_;
	std::vector<Kld::ShaderBinaryDescriptor> texturedDescriptors_;
	Kld::VertexDescriptor texturedInput_ {};
	Kld::SampledTextureBindingLayout texturedSampledLayout_ {};
	Kld::SamplerBindingLayout texturedSamplerLayout_ {};
	Kld::PipelineBindingLayout texturedBindings_ {};
	Lotte::Pipeline texturedPipeline_;

	/** @brief Analytical SDF shape pipeline (`gui.shape.vert`/`frag`). */
	Gfx::Pipeline shapeShader_;
	std::vector<Kld::ShaderBinaryDescriptor> shapeDescriptors_;
	Kld::VertexDescriptor shapeInput_ {};
	Lotte::Pipeline shapePipeline_;

	/** @brief Masked quad pipeline (`gui.masked.vert`/`frag`, 2 sampled textures). */
	Gfx::Pipeline maskedShader_;
	std::vector<Kld::ShaderBinaryDescriptor> maskedDescriptors_;
	Kld::VertexDescriptor maskedInput_ {};
	Kld::SampledTextureBindingLayout maskedSampledLayouts_[2] {};
	Kld::SamplerBindingLayout maskedSamplerLayout_ {};
	Kld::PipelineBindingLayout maskedBindings_ {};
	Lotte::Pipeline maskedPipeline_;

	/** @brief UI effect pipeline (`gui.effect.vert`/`frag`). */
	Gfx::Pipeline effectShader_;
	std::vector<Kld::ShaderBinaryDescriptor> effectDescriptors_;
	Kld::VertexDescriptor effectInput_ {};
	Kld::SampledTextureBindingLayout effectSampledLayout_ {};
	Kld::SamplerBindingLayout effectSamplerLayout_ {};
	Kld::PipelineBindingLayout effectBindings_ {};
	Lotte::Pipeline effectPipeline_;
	/** @brief Custom effect pipelines retained in stable shared allocations. */
	std::vector<std::shared_ptr<CustomEffectPipeline>> customEffectPipelines_;
	/** @brief Maps logical custom effect names to 1-based ids in @ref customEffectPipelines_. */
	std::unordered_map<std::string, std::uint32_t> namedCustomEffects_;

	/** @brief 1x1 white fallback texture for unbacked mask/effect quads. */
	Gfx::WriteableTexture2D whiteTexture_;

	/** @brief Sampler used by every textured draw. */
	Lotte::Sampler sampler_;
	/** @brief Active blend state applied before each run. */
	Kld::OpSetBlendState blend_ {};

	/** @brief CPU geometry caches. */
	GuiGeometryBatch<ColouredGuiVertex> colourBatch_;
	GuiGeometryBatch<ColouredGuiVertex> lineBatch_;
	GuiGeometryBatch<ColouredTexturedGuiVertex> texturedBatch_;
	GuiGeometryBatch<GuiShapeVertex> shapeBatch_;
	GuiGeometryBatch<GuiMaskedVertex> maskedBatch_;
	GuiGeometryBatch<GuiEffectVertex> effectBatch_;

	/** @brief Index offset already recorded this frame, per batch. */
	std::uint32_t colourDrawn_ = 0;
	std::uint32_t lineDrawn_ = 0;
	std::uint32_t shapeDrawn_ = 0;
	/** @brief Texture-state runs accumulated for this frame's textured/masked/effect batches. */
	std::vector<TexturedRun> texturedRuns_;
	std::vector<MaskedRun> maskedRuns_;
	std::vector<EffectRun> effectRuns_;
	/** @brief Texture the next appended quad belongs to. */
	GuiTextureBinding activeTexture_ {};

	/** @brief Viewport size in pixels, never zero. */
	std::uint16_t viewportWidth_ = 1;
	std::uint16_t viewportHeight_ = 1;
	/** @brief Backend conventions used by @ref toNdc() and the draw state. */
	Gfx::ClipSpaceConventions conventions_;
	/** @brief Open clip rectangles, in top-left pixels; intersected by @ref clipRect. */
	std::vector<Gfx::PixelRect> clipStack_;
	/** @brief Active blend mode stack. */
	std::vector<GuiBlendMode> blendStack_;
	/** @brief Accumulated 2D transform stack. */
	std::vector<glm::fmat3> transformStack_;
	/** @brief Accumulated scalar opacity stack. */
	std::vector<float> opacityStack_;
	/** @brief Accumulated tint/opacity stack. */
	std::vector<glm::fvec4> tintStack_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEKALDIGUIRENDERER_HPP
