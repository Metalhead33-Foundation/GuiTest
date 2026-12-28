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
 */
std::vector<Lotte::Gfx::ShaderBinary> stagesOf(const Lotte::Gfx::ShaderLibrary* library,
												const std::string& vertexOverride,
												const char* defaultVertex,
												const std::string& fragmentOverride,
												const char* defaultFragment)
{
	const auto resolve = [&](const std::string& overrideName, const char* fallbackName,
							 Kld::ShaderStage expected) -> Lotte::Gfx::ShaderBinary {
		const std::string_view chosen = overrideName.empty()
			? std::string_view(fallbackName) : std::string_view(overrideName);
		if (library != nullptr) {
			return library->require(chosen, expected);
		}
		const Lotte::Gfx::EmbeddedShader& embedded = Lotte::Gfx::embeddedShader(chosen);
		return Lotte::Gfx::ShaderBinary(embedded.stage, embedded.wordSpan());
	};
	return { resolve(vertexOverride, defaultVertex, Kld::ShaderStage::Vertex),
			 resolve(fragmentOverride, defaultFragment, Kld::ShaderStage::Fragment) };
}

/** @brief Copies a Kaldi vertex descriptor's attributes into an owning vector. */
std::vector<Kld::AttributeDescriptor> attributesOf(const Kld::VertexDescriptor& descriptor)
{
	return std::vector<Kld::AttributeDescriptor>(descriptor.descriptors.begin(),
						     descriptor.descriptors.end());
}

} // namespace

Kld::OpSetBlendState KaldiGuiRenderer::blendStateFor(GuiBlendMode mode) noexcept
{
	switch (mode) {
	case GuiBlendMode::Alpha:
		return Kld::OpSetBlendState{
			true,
			Kld::BlendFactor::SrcAlpha,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			Kld::BlendFactor::One,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL)
		};
	case GuiBlendMode::Premultiplied:
		return Kld::OpSetBlendState{
			true,
			Kld::BlendFactor::One,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			Kld::BlendFactor::One,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL)
		};
	case GuiBlendMode::Additive:
		return Kld::OpSetBlendState{
			true,
			Kld::BlendFactor::SrcAlpha,
			Kld::BlendFactor::One,
			Kld::BlendOp::Add,
			Kld::BlendFactor::One,
			Kld::BlendFactor::One,
			Kld::BlendOp::Add,
			static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL)
		};
	case GuiBlendMode::Multiply:
		return Kld::OpSetBlendState{
			true,
			Kld::BlendFactor::DstColor,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			Kld::BlendFactor::DstAlpha,
			Kld::BlendFactor::OneMinusSrcAlpha,
			Kld::BlendOp::Add,
			static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL)
		};
	}
	return blendStateFor(GuiBlendMode::Alpha);
}

KaldiGuiRenderer::KaldiGuiRenderer(Gfx::ResourceFactory& factory,
				   KaldiGuiRendererSettings settings)
	: factory_(factory)
	, shaderLibrary_(settings.shaderLibrary)
{
	viewportWidth_ = std::max<std::uint16_t>(1, settings.viewportWidth);
	viewportHeight_ = std::max<std::uint16_t>(1, settings.viewportHeight);
	conventions_ = settings.clipSpaceYAxis ? Gfx::ClipSpaceConventions::fromYAxis(
							 *settings.clipSpaceYAxis)
					       : factory_.conventions();

	blend_ = blendStateFor(GuiBlendMode::Alpha);

	colourShader_ = Lotte::Gfx::Pipeline(
		stagesOf(shaderLibrary_, settings.colourVertex, "gui.colour.vert",
				 settings.colourFragment, "gui.colour.frag"),
		attributesOf(ColouredGuiVertex::getVertexDescriptor()),
		sizeof(ColouredGuiVertex));
	texturedShader_ = Lotte::Gfx::Pipeline(
		stagesOf(shaderLibrary_, settings.texturedVertex, "gui.textured.vert",
				 settings.texturedFragment, "gui.textured.frag"),
		attributesOf(ColouredTexturedGuiVertex::getVertexDescriptor()),
		sizeof(ColouredTexturedGuiVertex));
	shapeShader_ = Lotte::Gfx::Pipeline(
		stagesOf(shaderLibrary_, settings.shapeVertex, "gui.shape.vert",
				 settings.shapeFragment, "gui.shape.frag"),
		attributesOf(GuiShapeVertex::getVertexDescriptor()),
		sizeof(GuiShapeVertex));
	maskedShader_ = Lotte::Gfx::Pipeline(
		stagesOf(shaderLibrary_, settings.maskedVertex, "gui.masked.vert",
				 settings.maskedFragment, "gui.masked.frag"),
		attributesOf(GuiMaskedVertex::getVertexDescriptor()),
		sizeof(GuiMaskedVertex));
	auto effectStages = stagesOf(shaderLibrary_, settings.effectVertex, "gui.effect.vert",
								 settings.effectFragment, "gui.effect.frag");
	defaultEffectVertex_ = effectStages.front();
	effectShader_ = Lotte::Gfx::Pipeline(
		std::move(effectStages),
		attributesOf(GuiEffectVertex::getVertexDescriptor()),
		sizeof(GuiEffectVertex));

	colourInput_ = colourShader_.vertexInput();
	colourDescriptors_ = colourShader_.shaderDescriptors();
	texturedInput_ = texturedShader_.vertexInput();
	texturedDescriptors_ = texturedShader_.shaderDescriptors();
	shapeInput_ = shapeShader_.vertexInput();
	shapeDescriptors_ = shapeShader_.shaderDescriptors();
	maskedInput_ = maskedShader_.vertexInput();
	maskedDescriptors_ = maskedShader_.shaderDescriptors();
	effectInput_ = effectShader_.vertexInput();
	effectDescriptors_ = effectShader_.shaderDescriptors();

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

	maskedSampledLayouts_[0] = Kld::SampledTextureBindingLayout{
		0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment
	};
	maskedSampledLayouts_[1] = Kld::SampledTextureBindingLayout{
		1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment
	};
	maskedSamplerLayout_ = Kld::SamplerBindingLayout{ 0, 1, Kld::ShaderStage::Fragment };
	maskedBindings_ = Kld::PipelineBindingLayout{
		maskedSampledLayouts_, 2,
		&maskedSamplerLayout_, 1,
		nullptr, 0,
		nullptr, 0,
		nullptr, 0
	};

	effectSampledLayout_ = Kld::SampledTextureBindingLayout{
		0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment
	};
	effectSamplerLayout_ = Kld::SamplerBindingLayout{ 0, 1, Kld::ShaderStage::Fragment };
	effectBindings_ = Kld::PipelineBindingLayout{
		&effectSampledLayout_, 1,
		&effectSamplerLayout_, 1,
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
	shapePipeline_ = factory_.createPipeline(
		"LotteGuiShape", shapeDescriptors_.data(),
		static_cast<std::uint32_t>(shapeDescriptors_.size()), &shapeInput_);
	maskedPipeline_ = factory_.createPipeline(
		"LotteGuiMasked", maskedDescriptors_.data(),
		static_cast<std::uint32_t>(maskedDescriptors_.size()), &maskedInput_,
		&maskedBindings_);
	effectPipeline_ = factory_.createPipeline(
		"LotteGuiEffect", effectDescriptors_.data(),
		static_cast<std::uint32_t>(effectDescriptors_.size()), &effectInput_,
		&effectBindings_);

	sampler_ = factory_.createSampler(Kld::SamplerFiltering::LINEAR,
					  Kld::SamplerWrapping::CLAMP_TO_EDGE);

	whiteTexture_ = Gfx::WriteableTexture2D::create(factory_, 1, 1);
	whiteTexture_.fill(255, 255, 255, 255);
	whiteTexture_.recordUpdate();
}

KaldiGuiRenderer::~KaldiGuiRenderer() = default;

std::uint32_t KaldiGuiRenderer::registerCustomEffect(const Gfx::ShaderBinary& vertexShader,
													const Gfx::ShaderBinary& fragmentShader)
{
	// Heap-allocate and retain before createPipeline() so OpCreatePipeline's raw
	// pointers never dangle on vector reallocation or before queue submission.
	auto entry = std::make_shared<CustomEffectPipeline>();
	entry->shader = Lotte::Gfx::Pipeline(
		{ vertexShader, fragmentShader },
		attributesOf(GuiEffectVertex::getVertexDescriptor()),
		sizeof(GuiEffectVertex));
	entry->input = entry->shader.vertexInput();
	entry->descriptors = entry->shader.shaderDescriptors();
	factory_.retain(entry);
	entry->pipeline = factory_.createPipeline(
		"LotteGuiCustomEffect", entry->descriptors.data(),
		static_cast<std::uint32_t>(entry->descriptors.size()),
		&entry->input, &effectBindings_);
	customEffectPipelines_.push_back(std::move(entry));
	return static_cast<std::uint32_t>(customEffectPipelines_.size());
}

std::uint32_t KaldiGuiRenderer::registerCustomEffect(const Gfx::ShaderBinary& fragmentShader)
{
	return registerCustomEffect(defaultEffectVertex_, fragmentShader);
}

std::uint32_t KaldiGuiRenderer::registerCustomEffect(std::string_view fragmentShaderName)
{
	if (shaderLibrary_ != nullptr) {
		return registerCustomEffect(
			*shaderLibrary_, fragmentShaderName, "gui.effect.vert");
	}
	const Lotte::Gfx::EmbeddedShader& fragment =
		Lotte::Gfx::embeddedShader(std::string(fragmentShaderName));
	return registerCustomEffect(
		defaultEffectVertex_, Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()));
}

std::uint32_t KaldiGuiRenderer::registerCustomEffect(const Gfx::ShaderLibrary& library,
													std::string_view fragmentName,
													std::string_view vertexName)
{
	const Gfx::ShaderBinary vs = vertexName.empty()
		? defaultEffectVertex_
		: library.require(vertexName, Kld::ShaderStage::Vertex);
	const Gfx::ShaderBinary fs = library.require(fragmentName, Kld::ShaderStage::Fragment);
	return registerCustomEffect(vs, fs);
}

std::uint32_t KaldiGuiRenderer::registerCustomEffect(Elv::Io::System& io,
													std::string_view fragmentPath,
													std::string_view vertexPath)
{
	const Gfx::ShaderBinary vs = vertexPath.empty()
		? defaultEffectVertex_
		: Gfx::loadShaderBinary(Kld::ShaderStage::Vertex, io, vertexPath);
	const Gfx::ShaderBinary fs =
		Gfx::loadShaderBinary(Kld::ShaderStage::Fragment, io, fragmentPath);
	return registerCustomEffect(vs, fs);
}

std::uint32_t KaldiGuiRenderer::registerNamedCustomEffect(std::string effectName,
														 const Gfx::ShaderBinary& vertexShader,
														 const Gfx::ShaderBinary& fragmentShader)
{
	auto entry = std::make_shared<CustomEffectPipeline>();
	entry->shader = Lotte::Gfx::Pipeline(
		{ vertexShader, fragmentShader },
		attributesOf(GuiEffectVertex::getVertexDescriptor()),
		sizeof(GuiEffectVertex));
	entry->input = entry->shader.vertexInput();
	entry->descriptors = entry->shader.shaderDescriptors();
	factory_.retain(entry);
	entry->pipeline = factory_.createPipeline(
		effectName.c_str(), entry->descriptors.data(),
		static_cast<std::uint32_t>(entry->descriptors.size()),
		&entry->input, &effectBindings_);

	if (const auto found = namedCustomEffects_.find(effectName);
		found != namedCustomEffects_.end() && found->second > 0u
		&& found->second <= customEffectPipelines_.size()) {
		customEffectPipelines_[found->second - 1u] = std::move(entry);
		return found->second;
	}
	customEffectPipelines_.push_back(std::move(entry));
	const auto id = static_cast<std::uint32_t>(customEffectPipelines_.size());
	namedCustomEffects_.emplace(std::move(effectName), id);
	return id;
}

std::uint32_t KaldiGuiRenderer::registerNamedCustomEffect(std::string effectName,
														 const Gfx::ShaderLibrary& library,
														 std::string_view fragmentName,
														 std::string_view vertexName)
{
	const Gfx::ShaderBinary vs = vertexName.empty()
		? defaultEffectVertex_
		: library.require(vertexName, Kld::ShaderStage::Vertex);
	const Gfx::ShaderBinary fs = library.require(fragmentName, Kld::ShaderStage::Fragment);
	return registerNamedCustomEffect(std::move(effectName), vs, fs);
}

std::uint32_t KaldiGuiRenderer::registerNamedCustomEffect(std::string effectName,
														 Elv::Io::System& io,
														 std::string_view fragmentPath,
														 std::string_view vertexPath)
{
	const Gfx::ShaderBinary vs = vertexPath.empty()
		? defaultEffectVertex_
		: Gfx::loadShaderBinary(Kld::ShaderStage::Vertex, io, vertexPath);
	const Gfx::ShaderBinary fs =
		Gfx::loadShaderBinary(Kld::ShaderStage::Fragment, io, fragmentPath);
	return registerNamedCustomEffect(std::move(effectName), vs, fs);
}

std::uint32_t KaldiGuiRenderer::findCustomEffect(std::string_view name) const noexcept
{
	const auto found = namedCustomEffects_.find(std::string(name));
	return found == namedCustomEffects_.end() ? 0u : found->second;
}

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
	shapeBatch_.clear();
	maskedBatch_.clear();
	effectBatch_.clear();
	colourDrawn_ = 0;
	lineDrawn_ = 0;
	shapeDrawn_ = 0;
	texturedRuns_.clear();
	maskedRuns_.clear();
	effectRuns_.clear();
	activeTexture_ = GuiTextureBinding{};
	clipStack_.clear();
	blendStack_.clear();
	transformStack_.clear();
	opacityStack_.clear();
	tintStack_.clear();
	blend_ = blendStateFor(GuiBlendMode::Alpha);
}

Gfx::PixelRect KaldiGuiRenderer::clipRect() const noexcept
{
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

void KaldiGuiRenderer::pushBlendMode(GuiBlendMode mode)
{
	const GuiBlendMode previous = blendMode();
	if (previous != mode) {
		flush();
	}
	blendStack_.push_back(mode);
	blend_ = blendStateFor(mode);
}

void KaldiGuiRenderer::popBlendMode()
{
	if (blendStack_.empty()) {
		return;
	}
	const GuiBlendMode previous = blendStack_.back();
	blendStack_.pop_back();
	const GuiBlendMode next = blendMode();
	if (previous != next) {
		flush();
	}
	blend_ = blendStateFor(next);
}

GuiBlendMode KaldiGuiRenderer::blendMode() const noexcept
{
	return blendStack_.empty() ? GuiBlendMode::Alpha : blendStack_.back();
}

void KaldiGuiRenderer::pushTransform(const glm::fmat3& matrix)
{
	transformStack_.push_back(currentTransform() * matrix);
}

void KaldiGuiRenderer::popTransform()
{
	if (!transformStack_.empty()) {
		transformStack_.pop_back();
	}
}

glm::fmat3 KaldiGuiRenderer::currentTransform() const noexcept
{
	return transformStack_.empty() ? glm::fmat3(1.0f) : transformStack_.back();
}

void KaldiGuiRenderer::pushOpacity(float opacity)
{
	opacityStack_.push_back(currentOpacity() * std::clamp(opacity, 0.0f, 1.0f));
}

void KaldiGuiRenderer::popOpacity()
{
	if (!opacityStack_.empty()) {
		opacityStack_.pop_back();
	}
}

float KaldiGuiRenderer::currentOpacity() const noexcept
{
	return opacityStack_.empty() ? 1.0f : opacityStack_.back();
}

void KaldiGuiRenderer::pushTint(const glm::fvec4& tint)
{
	tintStack_.push_back(currentTint() * tint);
}

void KaldiGuiRenderer::popTint()
{
	if (!tintStack_.empty()) {
		tintStack_.pop_back();
	}
}

glm::fvec4 KaldiGuiRenderer::currentTint() const noexcept
{
	return tintStack_.empty() ? glm::fvec4(1.0f) : tintStack_.back();
}

glm::fvec2 KaldiGuiRenderer::toNdc(glm::fvec2 pixel) const noexcept
{
	if (!transformStack_.empty()) {
		const glm::fvec3 transformed = transformStack_.back() * glm::fvec3(pixel.x, pixel.y, 1.0f);
		pixel = glm::fvec2(transformed.x, transformed.y);
	}
	return conventions_.pixelToClip(pixel, viewportSize());
}

glm::fvec4 KaldiGuiRenderer::modulateColour(const glm::fvec4& colour) const noexcept
{
	glm::fvec4 result = colour * currentTint();
	result.a *= currentOpacity();
	return result;
}

void KaldiGuiRenderer::ensureTexturedRun(const GuiTextureBinding& binding)
{
	if (texturedRuns_.empty() || activeTexture_.texture != binding.texture ||
	    activeTexture_.sampler != binding.sampler) {
		activeTexture_ = binding;
		TexturedRun run;
		run.binding = binding;
		run.indexBegin = static_cast<std::uint32_t>(texturedBatch_.getIndices().size());
		texturedRuns_.push_back(run);
	}
}

void KaldiGuiRenderer::appendColouredQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
					  const glm::fvec4 (&colours)[4])
{
	const glm::fvec2 p0 = toNdc(topLeft);
	const glm::fvec2 p1 = toNdc(glm::fvec2(bottomRight.x, topLeft.y));
	const glm::fvec2 p2 = toNdc(glm::fvec2(topLeft.x, bottomRight.y));
	const glm::fvec2 p3 = toNdc(bottomRight);
	colourBatch_.appendQuad(
		ColouredGuiVertex{ p0, modulateColour(colours[0]) },
		ColouredGuiVertex{ p1, modulateColour(colours[1]) },
		ColouredGuiVertex{ p2, modulateColour(colours[2]) },
		ColouredGuiVertex{ p3, modulateColour(colours[3]) });
}

void KaldiGuiRenderer::appendTexturedQuad(glm::fvec2 topLeft, glm::fvec2 bottomRight,
					  const glm::fvec2 (&uv)[2],
					  const GuiTextureBinding& binding,
					  const glm::fvec4 (&colours)[4])
{
	ensureTexturedRun(binding);
	const glm::fvec2 p0 = toNdc(topLeft);
	const glm::fvec2 p1 = toNdc(glm::fvec2(bottomRight.x, topLeft.y));
	const glm::fvec2 p2 = toNdc(glm::fvec2(topLeft.x, bottomRight.y));
	const glm::fvec2 p3 = toNdc(bottomRight);
	texturedBatch_.appendQuad(
		ColouredTexturedGuiVertex{ p0, uv[0], modulateColour(colours[0]) },
		ColouredTexturedGuiVertex{ p1, glm::fvec2(uv[1].x, uv[0].y), modulateColour(colours[1]) },
		ColouredTexturedGuiVertex{ p2, glm::fvec2(uv[0].x, uv[1].y), modulateColour(colours[2]) },
		ColouredTexturedGuiVertex{ p3, uv[1], modulateColour(colours[3]) });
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
	const glm::fvec4 c = modulateColour(target.colour);
	const std::uint32_t base = static_cast<std::uint32_t>(colourBatch_.getVertices().size());
	for (int corner = 0; corner < 3; ++corner) {
		colourBatch_.getVertices().push_back(
			ColouredGuiVertex{ toNdc(target.position[corner]), c });
		colourBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(corner));
	}
}

void KaldiGuiRenderer::render(const GradientTriangle& target)
{
	const std::uint32_t base = static_cast<std::uint32_t>(colourBatch_.getVertices().size());
	for (int corner = 0; corner < 3; ++corner) {
		colourBatch_.getVertices().push_back(
			ColouredGuiVertex{ toNdc(target.position[corner]), modulateColour(target.colour[corner]) });
		colourBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(corner));
	}
}

void KaldiGuiRenderer::render(const ColouredLine& target)
{
	const glm::fvec4 c = modulateColour(target.colour);
	lineBatch_.appendLine(ColouredGuiVertex{ toNdc(target.position[0]), c },
			      ColouredGuiVertex{ toNdc(target.position[1]), c });
}

void KaldiGuiRenderer::render(const GradientLine& target)
{
	lineBatch_.appendLine(ColouredGuiVertex{ toNdc(target.position[0]), modulateColour(target.colour[0]) },
			      ColouredGuiVertex{ toNdc(target.position[1]), modulateColour(target.colour[1]) });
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
	ensureTexturedRun(target.binding);
	const glm::fvec4 c = modulateColour(target.colour);
	texturedBatch_.appendQuad(
		ColouredTexturedGuiVertex{ toNdc(target.position[0]), target.uv[0], c },
		ColouredTexturedGuiVertex{ toNdc(target.position[1]), target.uv[1], c },
		ColouredTexturedGuiVertex{ toNdc(target.position[2]), target.uv[2], c },
		ColouredTexturedGuiVertex{ toNdc(target.position[3]), target.uv[3], c });
	texturedRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::render(const ColouredTexturedTriangle& target)
{
	ensureTexturedRun(target.binding);
	const glm::fvec4 c = modulateColour(target.colour);
	const std::uint32_t base = static_cast<std::uint32_t>(texturedBatch_.getVertices().size());
	for (int i = 0; i < 3; ++i) {
		texturedBatch_.getVertices().push_back(
			ColouredTexturedGuiVertex{ toNdc(target.position[i]), target.uv[i], c });
		texturedBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(i));
	}
	texturedRuns_.back().indexCount += 3;
}

void KaldiGuiRenderer::render(const ColouredTexturedPolygon& target)
{
	const std::size_t count = std::min(target.positions.size(), target.uvs.size());
	if (count < 3) {
		return;
	}
	ensureTexturedRun(target.binding);
	const glm::fvec4 c = modulateColour(target.colour);
	const std::uint32_t base = static_cast<std::uint32_t>(texturedBatch_.getVertices().size());
	for (std::size_t i = 0; i < count; ++i) {
		texturedBatch_.getVertices().push_back(
			ColouredTexturedGuiVertex{ toNdc(target.positions[i]), target.uvs[i], c });
	}
	for (std::size_t i = 1; i + 1 < count; ++i) {
		texturedBatch_.getIndices().push_back(base);
		texturedBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(i));
		texturedBatch_.getIndices().push_back(base + static_cast<std::uint32_t>(i + 1));
		texturedRuns_.back().indexCount += 3;
	}
}

void KaldiGuiRenderer::render(const SdfRect& target)
{
	const glm::fvec2 minimum = glm::min(target.topLeft, target.bottomRight);
	const glm::fvec2 maximum = glm::max(target.topLeft, target.bottomRight);
	const glm::fvec2 halfSize = (maximum - minimum) * 0.5f;
	if (halfSize.x <= 0.0f || halfSize.y <= 0.0f) {
		return;
	}
	constexpr float pad = 1.0f;
	const glm::fvec2 p0 = minimum - glm::fvec2(pad);
	const glm::fvec2 p1(maximum.x + pad, minimum.y - pad);
	const glm::fvec2 p2(minimum.x - pad, maximum.y + pad);
	const glm::fvec2 p3 = maximum + glm::fvec2(pad);
	const glm::fvec2 lp0(-halfSize.x - pad, -halfSize.y - pad);
	const glm::fvec2 lp1(halfSize.x + pad, -halfSize.y - pad);
	const glm::fvec2 lp2(-halfSize.x - pad, halfSize.y + pad);
	const glm::fvec2 lp3(halfSize.x + pad, halfSize.y + pad);
	const glm::fvec4 topFill = modulateColour(target.fillColour);
	const glm::fvec4 botFill = modulateColour(target.fillBottomColour.value_or(target.fillColour));
	const glm::fvec4 border = modulateColour(target.borderColour);
	const glm::fvec4 params(halfSize.x, halfSize.y, std::max(target.borderWidth, 0.0f),
							target.chamfered ? 1.0f : 0.0f);
	shapeBatch_.appendQuad(
		GuiShapeVertex{ toNdc(p0), lp0, topFill, border, params, target.cornerRadii },
		GuiShapeVertex{ toNdc(p1), lp1, topFill, border, params, target.cornerRadii },
		GuiShapeVertex{ toNdc(p2), lp2, botFill, border, params, target.cornerRadii },
		GuiShapeVertex{ toNdc(p3), lp3, botFill, border, params, target.cornerRadii });
}

void KaldiGuiRenderer::render(const SdfArc& target)
{
	if (target.outerRadius <= 0.0f) {
		return;
	}
	const float extent = target.outerRadius + 1.0f;
	const glm::fvec2 p0 = target.centre + glm::fvec2(-extent, -extent);
	const glm::fvec2 p1 = target.centre + glm::fvec2(extent, -extent);
	const glm::fvec2 p2 = target.centre + glm::fvec2(-extent, extent);
	const glm::fvec2 p3 = target.centre + glm::fvec2(extent, extent);
	const glm::fvec4 fill = modulateColour(target.fillColour);
	const glm::fvec4 border = modulateColour(target.borderColour);
	const glm::fvec4 params(extent, extent, std::max(target.borderWidth, 0.0f), 2.0f);
	const glm::fvec4 corner(std::max(target.innerRadius, 0.0f), target.outerRadius,
							target.startAngleRadians, target.sweepAngleRadians);
	shapeBatch_.appendQuad(
		GuiShapeVertex{ toNdc(p0), glm::fvec2(-extent, -extent), fill, border, params, corner },
		GuiShapeVertex{ toNdc(p1), glm::fvec2(extent, -extent), fill, border, params, corner },
		GuiShapeVertex{ toNdc(p2), glm::fvec2(-extent, extent), fill, border, params, corner },
		GuiShapeVertex{ toNdc(p3), glm::fvec2(extent, extent), fill, border, params, corner });
}

void KaldiGuiRenderer::render(const MaskedTexturedQuad& target)
{
	const glm::fvec2 minimum = glm::min(target.topLeft, target.bottomRight);
	const glm::fvec2 maximum = glm::max(target.topLeft, target.bottomRight);
	const glm::fvec2 halfSize = (maximum - minimum) * 0.5f;
	if (halfSize.x <= 0.0f || halfSize.y <= 0.0f) {
		return;
	}
	const Kld::HandleId contentTex = target.contentBinding.texture != 0
		? target.contentBinding.texture : whiteTexture_.handle();
	const Kld::HandleId maskTex = target.maskBinding.texture != 0
		? target.maskBinding.texture : whiteTexture_.handle();
	if (maskedRuns_.empty()
		|| maskedRuns_.back().contentTexture != contentTex
		|| maskedRuns_.back().maskTexture != maskTex) {
		MaskedRun run;
		run.contentTexture = contentTex;
		run.maskTexture = maskTex;
		run.indexBegin = static_cast<std::uint32_t>(maskedBatch_.getIndices().size());
		maskedRuns_.push_back(run);
	}
	const float modeValue = static_cast<float>(target.mode);
	const glm::fvec4 params(halfSize.x, halfSize.y, modeValue, std::max(target.cornerRadius, 0.0f));
	const glm::fvec4 c = modulateColour(target.colour);
	maskedBatch_.appendQuad(
		GuiMaskedVertex{ toNdc(minimum), target.uv[0], target.maskUv[0], c, params,
						 glm::fvec2(-halfSize.x, -halfSize.y) },
		GuiMaskedVertex{ toNdc(glm::fvec2(maximum.x, minimum.y)),
						 glm::fvec2(target.uv[1].x, target.uv[0].y),
						 glm::fvec2(target.maskUv[1].x, target.maskUv[0].y), c, params,
						 glm::fvec2(halfSize.x, -halfSize.y) },
		GuiMaskedVertex{ toNdc(glm::fvec2(minimum.x, maximum.y)),
						 glm::fvec2(target.uv[0].x, target.uv[1].y),
						 glm::fvec2(target.maskUv[0].x, target.maskUv[1].y), c, params,
						 glm::fvec2(-halfSize.x, halfSize.y) },
		GuiMaskedVertex{ toNdc(maximum), target.uv[1], target.maskUv[1], c, params,
						 glm::fvec2(halfSize.x, halfSize.y) });
	maskedRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::render(const GuiEffectQuad& target)
{
	const glm::fvec2 minimum = glm::min(target.topLeft, target.bottomRight);
	const glm::fvec2 maximum = glm::max(target.topLeft, target.bottomRight);
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	const Kld::HandleId sourceTex = target.sourceBinding.texture != 0
		? target.sourceBinding.texture : whiteTexture_.handle();
	if (effectRuns_.empty()
		|| effectRuns_.back().sourceTexture != sourceTex
		|| effectRuns_.back().customEffectId != 0) {
		EffectRun run;
		run.sourceTexture = sourceTex;
		run.customEffectId = 0;
		run.indexBegin = static_cast<std::uint32_t>(effectBatch_.getIndices().size());
		effectRuns_.push_back(run);
	}
	const glm::fvec2 texel = (target.texelSize.x > 0.0f && target.texelSize.y > 0.0f)
		? target.texelSize
		: glm::fvec2(1.0f / float(viewportWidth_), 1.0f / float(viewportHeight_));
	const glm::fvec4 params(target.intensity, target.timeSeconds, target.frequency, 0.0f);
	const glm::fvec4 extra(static_cast<float>(target.kind), texel.x, texel.y, 0.0f);
	const glm::fvec4 c = modulateColour(target.colour);
	effectBatch_.appendQuad(
		GuiEffectVertex{ toNdc(minimum), target.uv[0], c, params, extra },
		GuiEffectVertex{ toNdc(glm::fvec2(maximum.x, minimum.y)),
						 glm::fvec2(target.uv[1].x, target.uv[0].y), c, params, extra },
		GuiEffectVertex{ toNdc(glm::fvec2(minimum.x, maximum.y)),
						 glm::fvec2(target.uv[0].x, target.uv[1].y), c, params, extra },
		GuiEffectVertex{ toNdc(maximum), target.uv[1], c, params, extra });
	effectRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::render(const CustomEffectQuad& target)
{
	if (target.effectId == 0 || target.effectId > customEffectPipelines_.size()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(target.topLeft, target.bottomRight);
	const glm::fvec2 maximum = glm::max(target.topLeft, target.bottomRight);
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
		return;
	}
	const Kld::HandleId sourceTex = target.sourceBinding.texture != 0
		? target.sourceBinding.texture : whiteTexture_.handle();
	if (effectRuns_.empty()
		|| effectRuns_.back().sourceTexture != sourceTex
		|| effectRuns_.back().customEffectId != target.effectId) {
		EffectRun run;
		run.sourceTexture = sourceTex;
		run.customEffectId = target.effectId;
		run.indexBegin = static_cast<std::uint32_t>(effectBatch_.getIndices().size());
		effectRuns_.push_back(run);
	}
	const glm::fvec4 c = modulateColour(target.colour);
	effectBatch_.appendQuad(
		GuiEffectVertex{ toNdc(minimum), target.uv[0], c, target.params, target.extra },
		GuiEffectVertex{ toNdc(glm::fvec2(maximum.x, minimum.y)),
						 glm::fvec2(target.uv[1].x, target.uv[0].y), c, target.params, target.extra },
		GuiEffectVertex{ toNdc(glm::fvec2(minimum.x, maximum.y)),
						 glm::fvec2(target.uv[0].x, target.uv[1].y), c, target.params, target.extra },
		GuiEffectVertex{ toNdc(maximum), target.uv[1], c, target.params, target.extra });
	effectRuns_.back().indexCount += 6;
}

void KaldiGuiRenderer::recordDrawState()
{
	CommandBuffer& commands = factory_.commands();
	const Gfx::PixelRect viewport = conventions_.halRect(
		Gfx::PixelRect{ 0.0f, 0.0f, float(viewportWidth_), float(viewportHeight_) },
		float(viewportHeight_));
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width,
				  viewport.height, 0.0f, 1.0f);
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

void KaldiGuiRenderer::flushShapes()
{
	const std::uint32_t total = static_cast<std::uint32_t>(shapeBatch_.getIndices().size());
	if (total <= shapeDrawn_) {
		shapeDrawn_ = total;
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	shapePipeline_.bind();
	shapeBatch_.recordUpload(commands);
	shapeBatch_.recordBind(commands);
	shapeBatch_.recordDraw(
		commands, GuiGeometryBatch<GuiShapeVertex>::Range{
				  shapeDrawn_, total - shapeDrawn_, 0 });
	shapeDrawn_ = total;
}

void KaldiGuiRenderer::flushMasked()
{
	if (maskedBatch_.empty() || maskedRuns_.empty()) {
		maskedRuns_.clear();
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	maskedPipeline_.bind();
	maskedBatch_.recordUpload(commands);
	maskedBatch_.recordBind(commands);
	for (const MaskedRun& run : maskedRuns_) {
		if (run.indexCount == 0) {
			continue;
		}
		commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { 0u, run.contentTexture,
						     Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { 1u, run.maskTexture,
						     Kld::TextureBindingType::Texture2D } } });
		sampler_.bind(0);
		maskedBatch_.recordDraw(
			commands, GuiGeometryBatch<GuiMaskedVertex>::Range{
					  run.indexBegin, run.indexCount, 0 });
	}
	maskedRuns_.clear();
}

void KaldiGuiRenderer::flushEffects()
{
	if (effectBatch_.empty() || effectRuns_.empty()) {
		effectRuns_.clear();
		return;
	}
	CommandBuffer& commands = factory_.commands();
	recordDrawState();
	effectBatch_.recordUpload(commands);
	effectBatch_.recordBind(commands);
	std::uint32_t boundEffect = ~std::uint32_t(0);
	for (const EffectRun& run : effectRuns_) {
		if (run.indexCount == 0) {
			continue;
		}
		if (run.customEffectId != boundEffect) {
			if (run.customEffectId == 0) {
				effectPipeline_.bind();
			} else if (run.customEffectId <= customEffectPipelines_.size()
					   && customEffectPipelines_[run.customEffectId - 1] != nullptr) {
				customEffectPipelines_[run.customEffectId - 1]->pipeline.bind();
			} else {
				continue;
			}
			boundEffect = run.customEffectId;
		}
		commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { 0u, run.sourceTexture,
						     Kld::TextureBindingType::Texture2D } } });
		sampler_.bind(0);
		effectBatch_.recordDraw(
			commands, GuiGeometryBatch<GuiEffectVertex>::Range{
					  run.indexBegin, run.indexCount, 0 });
	}
	effectRuns_.clear();
}

void KaldiGuiRenderer::flush()
{
	flushTextured();
	flushColoured();
	flushLines();
	flushShapes();
	flushMasked();
	flushEffects();
}

} // namespace Gui
} // namespace Lotte
