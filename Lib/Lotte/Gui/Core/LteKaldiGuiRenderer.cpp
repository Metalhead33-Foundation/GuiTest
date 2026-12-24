#include "Lotte/Gui/Core/LteKaldiGuiRenderer.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

namespace {

/**
 * @brief Builds the stage list of one pipeline from two embedded modules.
 * @param vertexName Manifest name of the vertex stage.
 * @param fragmentName Manifest name of the fragment stage.
 * @return Owning binaries ready for a @ref Lotte::Gfx::Pipeline.
 * @throws std::out_of_range When the build does not contain one of the modules,
 *         which is a packaging error rather than a run-time condition.
 */
std::vector<Lotte::Gfx::ShaderBinary> stagesOf(const char* vertexName, const char* fragmentName)
{
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader(vertexName);
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader(fragmentName);
	return { Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			 Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) };
}

/** @brief Copies a Kaldi vertex descriptor's attributes into an owning vector. */
std::vector<Kld::AttributeDescriptor> attributesOf(const Kld::VertexDescriptor& descriptor)
{
	return std::vector<Kld::AttributeDescriptor>(descriptor.descriptors.begin(),
						     descriptor.descriptors.end());
}

} // namespace

KaldiGuiRenderer::KaldiGuiRenderer(Gfx::ResourceFactory& factory,
				   KaldiGuiRendererSettings settings)
	: factory_(factory)
{
	viewportWidth_ = std::max<std::uint16_t>(1, settings.viewportWidth);
	viewportHeight_ = std::max<std::uint16_t>(1, settings.viewportHeight);

	// Vulkan's clip space is y-down and OpenGL/Direct3D's is y-up. The factory has
	// already resolved that (and the winding/depth/rectangle consequences of it)
	// from the device, so the renderer just follows along; the setting is only an
	// override for device-less recording.
	conventions_ = settings.clipSpaceYAxis ? Gfx::ClipSpaceConventions::fromYAxis(
							 *settings.clipSpaceYAxis)
					       : factory_.conventions();

	// Straight-alpha blending: the GUI authors PNGs with straight alpha, and the
	// shader deliberately does not premultiply.
	blend_ = Kld::OpSetBlendState{
		true,
		Kld::BlendFactor::SrcAlpha,
		Kld::BlendFactor::OneMinusSrcAlpha,
		Kld::BlendOp::Add,
		Kld::BlendFactor::One,
		Kld::BlendFactor::OneMinusSrcAlpha,
		Kld::BlendOp::Add,
		static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL)
	};

	// Both pipelines are assembled from modules compiled, validated and optimized at
	// build time (`Lotte/Shaders/*.hlsl` through `ShaderGen`). Nothing here can fail
	// for a reason a shader could have caused, which is the point of the offline
	// experiment: no compiler, no diagnostics, no cache lookup.
	colourShader_ = Lotte::Gfx::Pipeline(
		stagesOf("gui.colour.vert", "gui.colour.frag"),
		attributesOf(ColouredGuiVertex::getVertexDescriptor()),
		sizeof(ColouredGuiVertex));
	texturedShader_ = Lotte::Gfx::Pipeline(
		stagesOf("gui.textured.vert", "gui.textured.frag"),
		attributesOf(ColouredTexturedGuiVertex::getVertexDescriptor()),
		sizeof(ColouredTexturedGuiVertex));

	// The descriptors and vertex inputs are views into the shader containers, so
	// they are built after the containers have their final address and stay members
	// until the recorded create commands have been submitted.
	colourInput_ = colourShader_.vertexInput();
	colourDescriptors_ = colourShader_.shaderDescriptors();
	texturedInput_ = texturedShader_.vertexInput();
	texturedDescriptors_ = texturedShader_.shaderDescriptors();

	texturedSampledLayout_ = Kld::SampledTextureBindingLayout{
		0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment
	};
	texturedSamplerLayout_ = Kld::SamplerBindingLayout{ 0, 1, Kld::ShaderStage::Fragment };
	texturedBindings_ = Kld::PipelineBindingLayout{
		&texturedSampledLayout_, 1,
		&texturedSamplerLayout_, 1,
		nullptr, 0,
		nullptr, 0,
		nullptr, 0
	};

	colourPipeline_ = factory_.createPipeline(
		"LotteGuiColour", colourDescriptors_.data(),
		static_cast<std::uint32_t>(colourDescriptors_.size()), &colourInput_);
	texturedPipeline_ = factory_.createPipeline(
		"LotteGuiTextured", texturedDescriptors_.data(),
		static_cast<std::uint32_t>(texturedDescriptors_.size()), &texturedInput_,
		&texturedBindings_);
	sampler_ = factory_.createSampler(Kld::SamplerFiltering::LINEAR,
					  Kld::SamplerWrapping::CLAMP_TO_EDGE);
}

KaldiGuiRenderer::~KaldiGuiRenderer() = default;

void KaldiGuiRenderer::setViewportSize(std::uint16_t width, std::uint16_t height) noexcept
{
	viewportWidth_ = std::max<std::uint16_t>(1, width);
	viewportHeight_ = std::max<std::uint16_t>(1, height);
}

glm::fvec2 KaldiGuiRenderer::viewportSize() const noexcept
{
	return glm::fvec2(float(viewportWidth_), float(viewportHeight_));
}

void KaldiGuiRenderer::beginFrame()
{
	colourBatch_.clear();
	lineBatch_.clear();
	texturedBatch_.clear();
	colourDrawn_ = 0;
	lineDrawn_ = 0;
	texturedRuns_.clear();
	activeTexture_ = GuiTextureBinding{};
	// A clip that was not popped (an exception in the middle of a scroll area) must not leak into
	// the next frame; the frame is the natural reset point.
	clipStack_.clear();
}

Gfx::PixelRect KaldiGuiRenderer::clipRect() const noexcept
{
	// Start from the whole viewport and intersect what was pushed; the clips nest, so a scroll
	// area inside a scroll area produces the smaller of the two.
	Gfx::PixelRect rect { 0.0f, 0.0f, static_cast<float>(viewportWidth_),
						  static_cast<float>(viewportHeight_) };
	for (const Gfx::PixelRect& clip : clipStack_) {
		const float left = std::max(rect.x, clip.x);
		const float top = std::max(rect.y, clip.y);
		const float right = std::min(rect.right(), clip.right());
		const float bottom = std::min(rect.bottom(), clip.bottom());
		rect = Gfx::PixelRect { left, top, std::max(right - left, 0.0f),
								std::max(bottom - top, 0.0f) };
	}
	return rect;
}

void KaldiGuiRenderer::pushClip(const Gfx::PixelRect& rect)
{
	// The scissor is part of the state a batch is recorded with, so the geometry already batched
	// has to be closed under the *old* rectangle first.
	flush();
	clipStack_.push_back(rect);
}

void KaldiGuiRenderer::popClip()
{
	if (clipStack_.empty()) {
		return;
	}
	flush();
	clipStack_.pop_back();
}

glm::fvec2 KaldiGuiRenderer::toNdc(glm::fvec2 pixel) const noexcept
{
	return conventions_.pixelToClip(pixel, viewportSize());
}

void KaldiGuiRenderer::appendColouredQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
					  const glm::fvec4 (&colours)[4])
{
	const glm::fvec2 topLeftNdc = toNdc(topLeft);
	const glm::fvec2 bottomRightNdc = toNdc(bottomRight);
	colourBatch_.appendQuad(
		ColouredGuiVertex{ topLeftNdc, colours[0] },
		ColouredGuiVertex{ glm::fvec2(bottomRightNdc.x, topLeftNdc.y), colours[1] },
		ColouredGuiVertex{ glm::fvec2(topLeftNdc.x, bottomRightNdc.y), colours[2] },
		ColouredGuiVertex{ bottomRightNdc, colours[3] });
}

void KaldiGuiRenderer::appendTexturedQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
					  const glm::fvec2 (&uv)[2],
					  const GuiTextureBinding& binding,
					  const glm::fvec4 (&colours)[4])
{
	// A texture (or sampler) change closes the current run and starts a new one.
	// Nothing is recorded here: every run is drawn by the single end-of-frame
	// flush(), which is also what keeps the recorded upload pointers valid.
	if (texturedRuns_.empty() || activeTexture_.texture != binding.texture ||
	    activeTexture_.sampler != binding.sampler) {
		activeTexture_ = binding;
		TexturedRun run;
		run.binding = binding;
		run.indexBegin = static_cast<std::uint32_t>(texturedBatch_.getIndices().size());
		texturedRuns_.push_back(run);
	}
	const glm::fvec2 topLeftNdc = toNdc(topLeft);
	const glm::fvec2 bottomRightNdc = toNdc(bottomRight);
	texturedBatch_.appendQuad(
		ColouredTexturedGuiVertex{ topLeftNdc, uv[0], colours[0] },
		ColouredTexturedGuiVertex{ glm::fvec2(bottomRightNdc.x, topLeftNdc.y),
					   glm::fvec2(uv[1].x, uv[0].y), colours[1] },
		ColouredTexturedGuiVertex{ glm::fvec2(topLeftNdc.x, bottomRightNdc.y),
					   glm::fvec2(uv[0].x, uv[1].y), colours[2] },
		ColouredTexturedGuiVertex{ bottomRightNdc, uv[1], colours[3] });
	texturedRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::render(const ColouredQuad& target)
{
	const glm::fvec4 colours[4] = { target.colour, target.colour, target.colour,
					target.colour };
	appendColouredQuad(target.topLeft, target.bottomRight, colours);
}

void KaldiGuiRenderer::render(const GradientQuad& target)
{
	appendColouredQuad(target.topLeft, target.bottomRight, target.colour);
}

void KaldiGuiRenderer::render(const ColouredTriangle& target)
{
	const std::uint32_t base = static_cast<std::uint32_t>(colourBatch_.getVertices().size());
	for (int corner = 0; corner < 3; ++corner) {
		colourBatch_.getVertices().push_back(
			ColouredGuiVertex{ toNdc(target.position[corner]), target.colour });
		colourBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(corner));
	}
}

void KaldiGuiRenderer::render(const GradientTriangle& target)
{
	const std::uint32_t base = static_cast<std::uint32_t>(colourBatch_.getVertices().size());
	for (int corner = 0; corner < 3; ++corner) {
		colourBatch_.getVertices().push_back(
			ColouredGuiVertex{ toNdc(target.position[corner]), target.colour[corner] });
		colourBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(corner));
	}
}

void KaldiGuiRenderer::render(const ColouredLine& target)
{
	lineBatch_.appendLine(ColouredGuiVertex{ toNdc(target.position[0]), target.colour },
			      ColouredGuiVertex{ toNdc(target.position[1]), target.colour });
}

void KaldiGuiRenderer::render(const GradientLine& target)
{
	lineBatch_.appendLine(ColouredGuiVertex{ toNdc(target.position[0]), target.colour[0] },
			      ColouredGuiVertex{ toNdc(target.position[1]), target.colour[1] });
}

void KaldiGuiRenderer::render(const TexturedQuad& target)
{
	const glm::fvec4 white(1.0f);
	const glm::fvec4 colours[4] = { white, white, white, white };
	appendTexturedQuad(target.topLeft, target.bottomRight, target.uv, target.binding,
			   colours);
}

void KaldiGuiRenderer::render(const ColouredTexturedQuad& target)
{
	const glm::fvec4 colours[4] = { target.colour, target.colour, target.colour,
					target.colour };
	appendTexturedQuad(target.topLeft, target.bottomRight, target.uv, target.binding,
			   colours);
}

void KaldiGuiRenderer::render(const GradientTexturedQuad& target)
{
	appendTexturedQuad(target.topLeft, target.bottomRight, target.uv, target.binding,
			   target.colour);
}

void KaldiGuiRenderer::render(const ColouredTexturedQuadCorners& target)
{
	// Same run bookkeeping as `appendTexturedQuad`, but the four positions are independent, so
	// a needle or tick can be an angled textured sprite instead of a line primitive.
	if (texturedRuns_.empty() || activeTexture_.texture != target.binding.texture ||
	    activeTexture_.sampler != target.binding.sampler) {
		activeTexture_ = target.binding;
		TexturedRun run;
		run.binding = target.binding;
		run.indexBegin = static_cast<std::uint32_t>(texturedBatch_.getIndices().size());
		texturedRuns_.push_back(run);
	}
	texturedBatch_.appendQuad(
		ColouredTexturedGuiVertex{ toNdc(target.position[0]), target.uv[0], target.colour },
		ColouredTexturedGuiVertex{ toNdc(target.position[1]), target.uv[1], target.colour },
		ColouredTexturedGuiVertex{ toNdc(target.position[2]), target.uv[2], target.colour },
		ColouredTexturedGuiVertex{ toNdc(target.position[3]), target.uv[3], target.colour });
	texturedRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::recordDrawState()
{
	CommandBuffer& commands = factory_.commands();
	// The GUI fills its target, so this is a trivial conversion - but routing it
	// through the conventions keeps sub-viewports (a 3D scene inside a 2D frame)
	// correct without the caller knowing that the HAL measures rectangles from the
	// bottom edge.
	const Gfx::PixelRect viewport = conventions_.halRect(
		Gfx::PixelRect{ 0.0f, 0.0f, float(viewportWidth_), float(viewportHeight_) },
		float(viewportHeight_));
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width,
				  viewport.height, 0.0f, 1.0f);
	// The scissor is the effective clip (`pushClip`/`popClip`), converted to the HAL's
	// bottom-left rectangle exactly like the viewport. With no clip open it equals the viewport,
	// which is what the renderer has always recorded.
	const Gfx::PixelRect scissor = conventions_.halRect(clipRect(), float(viewportHeight_));
	KldOopDetail::setScissor(commands, static_cast<std::int32_t>(std::lround(scissor.x)),
				 static_cast<std::int32_t>(std::lround(scissor.y)),
				 static_cast<std::uint32_t>(std::max(scissor.width, 0.0f)),
				 static_cast<std::uint32_t>(std::max(scissor.height, 0.0f)));
	KldOopDetail::setBlendState(commands, blend_);
}

void KaldiGuiRenderer::flushTextured()
{
	const std::uint32_t total = static_cast<std::uint32_t>(texturedBatch_.getIndices().size());
	if (total == 0 || texturedRuns_.empty()) {
		texturedRuns_.clear();
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	texturedPipeline_.bind();
	texturedBatch_.recordUpload(commands);
	texturedBatch_.recordBind(commands);
	for (const TexturedRun& run : texturedRuns_) {
		if (run.indexCount == 0 || run.binding.texture == 0) {
			continue;
		}
		commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { 0u, run.binding.texture,
						     Kld::TextureBindingType::Texture2D } } });
		sampler_.bind(0);
		texturedBatch_.recordDraw(
			commands, GuiGeometryBatch<ColouredTexturedGuiVertex>::Range{
					  run.indexBegin, run.indexCount, 0 });
	}
	texturedRuns_.clear();
}

void KaldiGuiRenderer::flushColoured()
{
	const std::uint32_t total = static_cast<std::uint32_t>(colourBatch_.getIndices().size());
	if (total <= colourDrawn_) {
		colourDrawn_ = total;
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	colourPipeline_.bind();
	colourBatch_.recordUpload(commands);
	colourBatch_.recordBind(commands);
	colourBatch_.recordDraw(
		commands, GuiGeometryBatch<ColouredGuiVertex>::Range{
				  colourDrawn_, total - colourDrawn_, 0 });
	colourDrawn_ = total;
}

void KaldiGuiRenderer::flushLines()
{
	const std::uint32_t total = static_cast<std::uint32_t>(lineBatch_.getIndices().size());
	if (total <= lineDrawn_) {
		lineDrawn_ = total;
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	colourPipeline_.bind();
	lineBatch_.recordUpload(commands);
	lineBatch_.recordBind(commands);
	lineBatch_.recordDrawLines(
		commands, 1.0f,
		GuiGeometryBatch<ColouredGuiVertex>::Range{ lineDrawn_,
							   total - lineDrawn_, 0 });
	lineDrawn_ = total;
}

void KaldiGuiRenderer::flush()
{
	// Textured geometry is flushed first so a cursor or a glyph always sits on top
	// of the coloured layers recorded in the same frame. Finer ordering needs the
	// layer key the renderer contract describes; it does not exist yet.
	flushTextured();
	flushColoured();
	flushLines();
}

} // namespace Gui
} // namespace Lotte
