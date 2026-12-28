#ifndef LTETEXTRENDERER_HPP
#define LTETEXTRENDERER_HPP
/**
 * @file LteTextRenderer.hpp
 * @brief SDF/MSDF/MSDFA text rendering over a `FontRepository`'s atlases.
 *
 * This is the rendering half of the text pipeline:
 *
 * - `TextLayout` positions glyphs and decorations (@ref LteTextLayout.hpp);
 * - `FontRepository` owns faces and their lazy `FontAtlas` pages;
 * - `TextRenderer` ensures the glyphs a layout needs, groups the quads by atlas
 *   page, and records one indexed draw per page run.
 *
 * @section lte_text_renderer_vertex One vertex format, all styles
 *
 * A glyph is a quad with a texture coordinate, a fill colour and a `params`
 * vector. `params.x` selects how the sampled texture is decoded
 * (`0` = SDF `.r`, `1` = MSDF median of `.rgb`, `2` = MSDFA median of `.rgb`,
 * `3` = solid colour, used for underline/strikethrough; its quad uses UV 0..1 and
 * a one-pixel AA margin so the shader anti-aliases the intended edges). `params.y`/`z` are the
 * on-screen distance range in pixels for each axis, and `params.w` is the weight
 * threshold offset in pixels. Because all four values travel with the vertex:
 *
 * - colour changes do not split a draw call (per-vertex colour);
 * - weight is a shader threshold shift, not another face or atlas;
 * - different SDF modes can share one pipeline and one batch;
 * - no uniform buffer or push constant has to be updated between runs.
 *
 * @section lte_text_renderer_runs Runs and ordering
 *
 * Quads are appended in layout order. A change of atlas page closes the current
 * run and starts a new one; decorations are appended afterwards with a 1x1 white
 * texture, so underlines sit on top of the glyphs. `prepare()` ensures new glyphs
 * and submits their uploads before the frame; `flush()` records one indexed draw
 * per run.
 *
 * @section lte_text_renderer_effects Extending the look
 *
 * The layout and the atlas know nothing about the shader. A stylized pass (outline,
 * shadow, glow, gradient fill) can therefore be added by:
 *
 * - writing a different fragment shader over the same `TextGuiVertex` inputs, or
 * - adding fields to `TextGuiVertex`/`params` and extending one branch of the
 *   shader, without touching `TextLayout`, `FontAtlas` or `FontRepository`.
 *
 * The per-vertex parameter block is deliberately small and explicit so a future
 * style layer can replace the weight/range values with a material or style index.
 *
 * @warning `flush()` must be the last call of the frame. The upload and vertex
 *          commands point into CPU caches owned by the renderer and its atlases.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Lotte/Gui/Core/LteGuiRenderCache.hpp>
#include <Lotte/Text/LteFontAtlas.hpp>
#include <Lotte/Text/LteFontRepository.hpp>
#include <Lotte/Text/LteTextLayout.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Text {

/**
 * @brief Vertex layout shared by glyphs and solid decoration quads.
 *
 * `params` carries `(mode, onScreenPxRangeX, onScreenPxRangeY, weightPixels)`;
 * mode `3` is a solid anti-aliased rectangle used by underline/strikethrough.
 * See the file documentation.
 */
struct TextGuiVertex {
	/** @brief Position in pixels (converted to clip space before upload). */
	glm::fvec2 position = glm::fvec2(0.0f);
	/** @brief Texture coordinate inside the atlas page. */
	glm::fvec2 uv = glm::fvec2(0.0f);
	/** @brief Fill colour; alpha multiplies the SDF coverage. */
	glm::fvec4 colour = glm::fvec4(1.0f);
	/** @brief Mode, distance range and weight threshold offset (see the file docs). */
	glm::fvec4 params = glm::fvec4(0.0f);
	/** @brief Outline/stroke colour (straight alpha). */
	glm::fvec4 outlineColour = glm::fvec4(0.0f);
	/** @brief Outer glow colour (straight alpha). */
	glm::fvec4 glowColour = glm::fvec4(0.0f);
	/** @brief `(outlineWidthPx, glowRadiusPx, softnessPx, 0)`. */
	glm::fvec4 effectParams = glm::fvec4(0.0f);

	/** @brief Returns the Kaldi layout for this vertex type. */
	static const Kld::VertexDescriptor& getVertexDescriptor()
	{
		static const Kld::AttributeDescriptor attributes[] = {
			Kld::AttributeDescriptor{ "POSITION", 0, Kld::PrimitiveType::F32x2, offsetof(TextGuiVertex, position) },
			Kld::AttributeDescriptor{ "TEXCOORD", 0, Kld::PrimitiveType::F32x2, offsetof(TextGuiVertex, uv) },
			Kld::AttributeDescriptor{ "COLOR", 0, Kld::PrimitiveType::F32x4, offsetof(TextGuiVertex, colour) },
			Kld::AttributeDescriptor{ "TEXCOORD", 1, Kld::PrimitiveType::F32x4, offsetof(TextGuiVertex, params) },
			Kld::AttributeDescriptor{ "TEXCOORD", 2, Kld::PrimitiveType::F32x4, offsetof(TextGuiVertex, outlineColour) },
			Kld::AttributeDescriptor{ "TEXCOORD", 3, Kld::PrimitiveType::F32x4, offsetof(TextGuiVertex, glowColour) },
			Kld::AttributeDescriptor{ "TEXCOORD", 4, Kld::PrimitiveType::F32x4, offsetof(TextGuiVertex, effectParams) }
		};
		static const Kld::VertexDescriptor descriptor{ sizeof(TextGuiVertex), attributes };
		return descriptor;
	}
};

/** @brief Construction-time settings of @ref TextRenderer. */
struct TextRendererSettings {
	/** @brief Initial framebuffer width in pixels; at least 1. */
	std::uint16_t viewportWidth = 1;
	/** @brief Initial framebuffer height in pixels; at least 1. */
	std::uint16_t viewportHeight = 1;
	/**
	 * @brief Clip-space y direction.
	 *
	 * Empty uses the factory's device conventions, exactly like the GUI renderer.
	 */
	std::optional<Kld::ClipSpaceYAxis> clipSpaceYAxis;
	/**
	 * @brief Dilation for a 300-unit weight increase (normal -> bold), as a fraction of
	 *        the em size.
	 *
	 * The SDF stores a contour at the 0.5 level; the shader shifts the sampling
	 * threshold by `params.w` pixels, so a positive value thickens the glyph. 2.5% of
	 * the em per weight step keeps `bold` recognizable without the counters of a heavy
	 * display face filling in - the 4% it used to be melted a 34 px title into blobs.
	 */
	float boldStrength = 0.025f;
	/**
	 * @brief Constant threshold shift applied to every glyph, as a fraction of the em.
	 *
	 * Negative thins the reconstructed outline. The bias exists because a glyph's SDF
	 * is normalized per axis when it is packed, which leaves the nominal contour a
	 * little fatter than the drawn one; a small negative bias restores the crisp edge
	 * and keeps small text from looking smeared. It is em-relative, like
	 * @ref boldStrength, so it scales with the size instead of vanishing at 14 px and
	 * dominating at 64 px.
	 */
	float weightBias = -0.010f;
	/** @brief Optional shader library used to resolve custom default or registered text shaders. */
	const Gfx::ShaderLibrary* shaderLibrary = nullptr;
	/** @brief Optional vertex shader name overriding `"text.vert"`. */
	std::string vertexShader;
	/** @brief Optional fragment shader name overriding `"text.frag"`. */
	std::string fragmentShader;
	/** @brief Optional preloaded vertex shader binary overriding @ref vertexShader. */
	std::optional<Gfx::ShaderBinary> customVertexShader;
	/** @brief Optional preloaded fragment shader binary overriding @ref fragmentShader. */
	std::optional<Gfx::ShaderBinary> customFragmentShader;
};

/**
 * @brief Records glyph and decoration draws for a @ref TextLayout.
 *
 * The renderer borrows the factory and the repository. Both must outlive it.
 */
class MH_LOTTE_API TextRenderer
{
public:
	/**
	 * @brief Compiles the text shader and creates the pipeline and sampler.
	 * @param factory Factory used for every Kaldi resource.
	 * @param repository Repository that owns the faces and atlases.
	 * @param settings Initial viewport and style settings.
	 * @throws std::runtime_error When the shader fails to compile.
	 */
	TextRenderer(Gfx::ResourceFactory& factory, FontRepository& repository,
				 TextRendererSettings settings = {});
	~TextRenderer();

	TextRenderer(const TextRenderer&) = delete;
	TextRenderer& operator=(const TextRenderer&) = delete;
	TextRenderer(TextRenderer&&) = delete;
	TextRenderer& operator=(TextRenderer&&) = delete;

	/** @brief Updates the pixel-to-clip-space transform for the next frame. */
	void setViewportSize(std::uint16_t width, std::uint16_t height) noexcept;
	/** @brief The current viewport size in pixels. */
	glm::fvec2 viewportSize() const noexcept;
	/** @brief The conventions the pixel transform follows. */
	const Gfx::ClipSpaceConventions& conventions() const noexcept { return conventions_; }

	/**
	 * @brief Restricts subsequent @ref render calls to the intersection with @p rect.
	 *
	 * Coordinates are top-left pixels, matching `KaldiGuiRenderer::pushClip()`.
	 * Nested clips intersect, and changing the clip splits page runs so each run
	 * carries its own HAL scissor rectangle into @ref flush().
	 */
	void pushClip(const Gfx::PixelRect& rect);
	/** @brief Ends the most recent @ref pushClip call; a no-op when empty. */
	void popClip();
	/** @brief Effective clip rectangle in top-left pixels (viewport intersected with all open clips). */
	[[nodiscard]] Gfx::PixelRect clipRect() const noexcept;
	/** @brief Number of open @ref pushClip calls. */
	[[nodiscard]] std::size_t clipDepth() const noexcept { return clipStack_.size(); }

	/** @brief Pushes a colour/opacity multiplier onto the tint stack (multiplies with current). */
	void pushTint(const glm::fvec4& tint);
	/** @brief Ends the most recent @ref pushTint call; a no-op when empty. */
	void popTint();
	/** @brief Effective tint multiplier in force (`{1, 1, 1, 1}` when empty). */
	[[nodiscard]] glm::fvec4 currentTint() const noexcept { return tintStack_.empty() ? glm::fvec4(1.0f) : tintStack_.back(); }
	/** @brief Convenience wrapper multiplying alpha by @p opacity. */
	void pushOpacity(float opacity) { pushTint(glm::fvec4(1.0f, 1.0f, 1.0f, std::clamp(opacity, 0.0f, 1.0f))); }
	/** @brief Ends the most recent @ref pushOpacity call. */
	void popOpacity() { popTint(); }

	/** @brief Registers a custom fragment shader paired with the default text vertex shader. */
	std::uint32_t registerCustomShader(const Gfx::ShaderBinary& fragmentShader);
	/** @brief Registers a custom vertex/fragment shader pair over @ref TextGuiVertex. */
	std::uint32_t registerCustomShader(const Gfx::ShaderBinary& vertexShader,
									   const Gfx::ShaderBinary& fragmentShader);
	/** @brief Registers a custom text shader pair resolved from @p library. */
	std::uint32_t registerCustomShader(const Gfx::ShaderLibrary& library,
									   std::string_view fragmentName,
									   std::string_view vertexName = "text.vert");
	/** @brief Loads a custom text shader from `.spv` file(s) via `Elv::Io::System`. */
	std::uint32_t registerCustomShader(Elv::Io::System& io,
									   std::string_view fragmentPath,
									   std::string_view vertexPath = "");
	/** @brief Pushes a 1-based custom text shader id (`0` selects the default pipeline). */
	void pushCustomShader(std::uint32_t shaderId);
	/** @brief Pops the innermost custom text shader override. */
	void popCustomShader();
	/** @brief Returns the active custom text shader id (`0` for the default pipeline). */
	[[nodiscard]] std::uint32_t activeCustomShader() const noexcept
	{
		return customShaderStack_.empty() ? 0u : customShaderStack_.back();
	}

	/** @brief Resets the per-frame CPU caches, clip stack and run list. */
	void beginFrame();

	/**
	 * @brief Ensures the layout's glyphs and records their atlas uploads.
	 *
	 * Call **before** the frame begins (before `KaldiContext::beginFrame()` on a
	 * backend with render passes) and submit the recorded commands when this
	 * returns `true`. The method is idempotent: already-cached glyphs cost a hash
	 * lookup and record nothing.
	 * @param layout Layout whose glyphs will be rendered this frame.
	 * @return `true` when texture creation/upload commands were recorded and have
	 *         to be submitted before drawing.
	 * @throws std::invalid_argument When a glyph's face is not owned by the
	 *         repository.
	 */
	bool prepare(const TextLayout& layout);

	/**
	 * @brief Queues every drawable glyph and decoration of @p layout.
	 *
	 * Glyphs must have been ensured by @ref prepare(); a glyph that is not in its
	 * atlas yet is skipped for this frame. The returned quads are recorded by
	 * @ref flush().
	 * @param layout Layout to render; its faces must still be alive.
	 * @return Number of queued glyph quads.
	 * @throws std::invalid_argument When a glyph's face is not owned by the
	 *         repository.
	 */
	std::size_t render(const TextLayout& layout);

	/**
	 * @brief Records one draw per queued page run.
	 *
	 * Safe to call when nothing is pending.
	 */
	void flush();

	/** @brief Number of glyph quads queued since the last @ref beginFrame. */
	std::size_t queuedGlyphCount() const noexcept { return queuedGlyphs_; }
	/** @brief Number of page runs queued since the last @ref beginFrame. */
	std::size_t queuedRunCount() const noexcept { return runs_.size(); }

private:
	/** @brief One atlas page (or the white texture), its clip rect, shader id, and index range. */
	struct PageRun {
		/** @brief Texture bound for the run. */
		Kld::HandleId texture = 0;
		/** @brief Scissor clip rectangle in top-left pixels. */
		Gfx::PixelRect scissor {};
		/** @brief 1-based custom shader id, or `0` for the default pipeline. */
		std::uint32_t customShaderId = 0;
		/** @brief First index of the run. */
		std::uint32_t indexBegin = 0;
		/** @brief Number of indices in the run. */
		std::uint32_t indexCount = 0;
	};

	/** @brief Retained storage for one registered custom text shader pipeline. */
	struct CustomShaderPipeline {
		Gfx::Pipeline shader;
		std::vector<Kld::ShaderBinaryDescriptor> descriptors;
		Kld::VertexDescriptor input {};
		Lotte::Pipeline pipeline;
	};

	/** @brief Pixel position to the backend's clip space. */
	glm::fvec2 toNdc(glm::fvec2 pixel) const noexcept;
	/** @brief Starts a run when the bound texture changes. */
	void useTexture(Kld::HandleId texture);
	/** @brief Appends one glyph quad and its six indices. */
	void appendGlyphQuad(const GlyphQuad& quad, float mode, glm::fvec2 pxRange,
						 float weightPixels, const glm::fvec4& topColour,
						 const glm::fvec4& bottomColour,
						 const glm::fvec4& outlineColour,
						 const glm::fvec4& glowColour,
						 const glm::fvec4& effectParams);
	/** @brief Appends one solid, anti-aliased quad for a decoration line. */
	void appendDecorationQuad(glm::fvec2 from, glm::fvec2 to, float thickness,
							  const glm::fvec4& colour);
	/** @brief Records viewport, scissor and blend state. */
	void recordDrawState();
	/** @brief Returns the effective distance range of a face on one axis. */
	static float effectiveDistanceRange(const PreprocessedFontFace& face, bool horizontal);

	/** @brief Non-owning factory. */
	Gfx::ResourceFactory* factory_ = nullptr;
	/** @brief Repository that owns the faces and atlases. */
	FontRepository* repository_ = nullptr;

	/** @brief Owning shader container and its descriptors. */
	Gfx::ShaderBinary defaultVertexShader_;
	Gfx::Pipeline shader_;
	std::vector<Kld::ShaderBinaryDescriptor> descriptors_;
	Kld::VertexDescriptor input_ {};
	Kld::SampledTextureBindingLayout sampledLayout_ {};
	Kld::SamplerBindingLayout samplerLayout_ {};
	Kld::PipelineBindingLayout bindings_ {};
	Lotte::Pipeline pipeline_;
	/** @brief Custom text pipelines retained in stable shared allocations. */
	std::vector<std::shared_ptr<CustomShaderPipeline>> customShaders_;
	/** @brief Stack of active 1-based custom text shader ids. */
	std::vector<std::uint32_t> customShaderStack_;
	Lotte::Sampler sampler_;
	Kld::OpSetBlendState blend_ {};
	/** @brief 1x1 opaque texture used by solid decoration quads. */
	Gfx::WriteableTexture2D whiteTexture_;

	/** @brief CPU geometry cache. */
	Gui::GuiGeometryBatch<TextGuiVertex> batch_;
	/** @brief Page runs in append order. */
	std::vector<PageRun> runs_;
	/** @brief Texture of the run currently being filled. */
	Kld::HandleId activeTexture_ = 0;

	/** @brief Viewport size in pixels, never zero. */
	std::uint16_t viewportWidth_ = 1;
	std::uint16_t viewportHeight_ = 1;
	/** @brief Backend conventions used by @ref toNdc(). */
	Gfx::ClipSpaceConventions conventions_;
	/** @brief Style settings. */
	TextRendererSettings settings_;
	/** @brief Open clip rectangles in top-left pixels; intersected by @ref clipRect(). */
	std::vector<Gfx::PixelRect> clipStack_;
	/** @brief Accumulated tint/opacity stack (reset in @ref beginFrame()). */
	std::vector<glm::fvec4> tintStack_;
	/** @brief Glyph quads queued this frame. */
	std::size_t queuedGlyphs_ = 0;
};

} // namespace Text
} // namespace Lotte

#endif // LTETEXTRENDERER_HPP

