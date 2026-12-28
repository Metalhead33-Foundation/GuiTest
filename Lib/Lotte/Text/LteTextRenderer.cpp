#include "LteTextRenderer.hpp"
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Text {

namespace {

/** @brief Copies a Kaldi vertex descriptor's attributes into an owning vector. */
std::vector<Kld::AttributeDescriptor> attributesOf(const Kld::VertexDescriptor& descriptor)
{
	return std::vector<Kld::AttributeDescriptor>(descriptor.descriptors.begin(),
												 descriptor.descriptors.end());
}

/** @brief Compares two pixel rectangles within a small floating-point tolerance. */
bool sameRect(const Gfx::PixelRect& a, const Gfx::PixelRect& b) noexcept
{
	constexpr float eps = 1e-4f;
	return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps
		&& std::abs(a.width - b.width) <= eps && std::abs(a.height - b.height) <= eps;
}

} // namespace

TextRenderer::TextRenderer(Gfx::ResourceFactory& factory, FontRepository& repository,
						   TextRendererSettings settings)
	: factory_(&factory), repository_(&repository), settings_(settings)
{
	viewportWidth_ = std::max<std::uint16_t>(1, settings_.viewportWidth);
	viewportHeight_ = std::max<std::uint16_t>(1, settings_.viewportHeight);
	conventions_ = settings_.clipSpaceYAxis
					   ? Gfx::ClipSpaceConventions::fromYAxis(*settings_.clipSpaceYAxis)
					   : factory_->conventions();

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

	// The text pipeline is assembled from the two modules compiled offline from
	// `Shaders/text.vert.hlsl` and `Shaders/text.frag.hlsl`; the same HLSL produced
	// the WGSL this file used to hold, so the MSDF/SDF and solid-line paths are
	// unchanged (`docs/graphics/OFFLINE_SHADERS.md`).
	const auto resolveStage = [&](const std::optional<Gfx::ShaderBinary>& direct,
								  const std::string& overrideName,
								  const char* fallbackName,
								  Kld::ShaderStage expected) -> Gfx::ShaderBinary {
		if (direct.has_value()) {
			return *direct;
		}
		const std::string_view chosen = overrideName.empty()
			? std::string_view(fallbackName) : std::string_view(overrideName);
		if (settings_.shaderLibrary != nullptr) {
			return settings_.shaderLibrary->require(chosen, expected);
		}
		const Lotte::Gfx::EmbeddedShader& embedded = Lotte::Gfx::embeddedShader(chosen);
		return Lotte::Gfx::ShaderBinary(embedded.stage, embedded.wordSpan());
	};

	defaultVertexShader_ = resolveStage(
		settings_.customVertexShader, settings_.vertexShader, "text.vert",
		Kld::ShaderStage::Vertex);
	Gfx::ShaderBinary fragmentBinary = resolveStage(
		settings_.customFragmentShader, settings_.fragmentShader, "text.frag",
		Kld::ShaderStage::Fragment);
	shader_ = Lotte::Gfx::Pipeline(
		{ defaultVertexShader_, std::move(fragmentBinary) },
		attributesOf(TextGuiVertex::getVertexDescriptor()), sizeof(TextGuiVertex));
	input_ = shader_.vertexInput();
	descriptors_ = shader_.shaderDescriptors();

	sampledLayout_ = Kld::SampledTextureBindingLayout{
		0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment
	};
	samplerLayout_ = Kld::SamplerBindingLayout{ 0, 1, Kld::ShaderStage::Fragment };
	bindings_ = Kld::PipelineBindingLayout{
		&sampledLayout_, 1,
		&samplerLayout_, 1,
		nullptr, 0,
		nullptr, 0,
		nullptr, 0
	};

	pipeline_ = factory_->createPipeline("LotteText", descriptors_.data(),
										static_cast<std::uint32_t>(descriptors_.size()),
										&input_, &bindings_);
	sampler_ = factory_->createSampler(Kld::SamplerFiltering::LINEAR,
									  Kld::SamplerWrapping::CLAMP_TO_EDGE);

	whiteTexture_ = Gfx::WriteableTexture2D::create(*factory_, 1, 1);
	whiteTexture_.fill(255, 255, 255, 255);
	whiteTexture_.recordUpdate();
}

TextRenderer::~TextRenderer() = default;

void TextRenderer::setViewportSize(std::uint16_t width, std::uint16_t height) noexcept
{
	viewportWidth_ = std::max<std::uint16_t>(1, width);
	viewportHeight_ = std::max<std::uint16_t>(1, height);
}

glm::fvec2 TextRenderer::viewportSize() const noexcept
{
	return glm::fvec2(float(viewportWidth_), float(viewportHeight_));
}

Gfx::PixelRect TextRenderer::clipRect() const noexcept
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

void TextRenderer::pushClip(const Gfx::PixelRect& rect)
{
	clipStack_.push_back(rect);
}

void TextRenderer::popClip()
{
	if (!clipStack_.empty()) {
		clipStack_.pop_back();
	}
}

void TextRenderer::pushTint(const glm::fvec4& tint)
{
	tintStack_.push_back(currentTint() * tint);
}

void TextRenderer::popTint()
{
	if (!tintStack_.empty()) {
		tintStack_.pop_back();
	}
}

void TextRenderer::beginFrame()
{
	batch_.clear();
	runs_.clear();
	clipStack_.clear();
	tintStack_.clear();
	customShaderStack_.clear();
	activeTexture_ = 0;
	queuedGlyphs_ = 0;
	if (repository_ != nullptr) {
		repository_->advanceFrame();
	}
}

std::uint32_t TextRenderer::registerCustomShader(const Gfx::ShaderBinary& vertexShader,
												 const Gfx::ShaderBinary& fragmentShader)
{
	auto entry = std::make_shared<CustomShaderPipeline>();
	entry->shader = Lotte::Gfx::Pipeline(
		{ vertexShader, fragmentShader },
		attributesOf(TextGuiVertex::getVertexDescriptor()), sizeof(TextGuiVertex));
	entry->input = entry->shader.vertexInput();
	entry->descriptors = entry->shader.shaderDescriptors();
	factory_->retain(entry);
	entry->pipeline = factory_->createPipeline(
		"LotteTextCustom", entry->descriptors.data(),
		static_cast<std::uint32_t>(entry->descriptors.size()),
		&entry->input, &bindings_);
	customShaders_.push_back(std::move(entry));
	return static_cast<std::uint32_t>(customShaders_.size());
}

std::uint32_t TextRenderer::registerCustomShader(const Gfx::ShaderBinary& fragmentShader)
{
	return registerCustomShader(defaultVertexShader_, fragmentShader);
}

std::uint32_t TextRenderer::registerCustomShader(const Gfx::ShaderLibrary& library,
												 std::string_view fragmentName,
												 std::string_view vertexName)
{
	const Gfx::ShaderBinary vs = vertexName.empty()
		? defaultVertexShader_
		: library.require(vertexName, Kld::ShaderStage::Vertex);
	const Gfx::ShaderBinary fs = library.require(fragmentName, Kld::ShaderStage::Fragment);
	return registerCustomShader(vs, fs);
}

std::uint32_t TextRenderer::registerCustomShader(Elv::Io::System& io,
												 std::string_view fragmentPath,
												 std::string_view vertexPath)
{
	const Gfx::ShaderBinary vs = vertexPath.empty()
		? defaultVertexShader_
		: Gfx::loadShaderBinary(Kld::ShaderStage::Vertex, io, vertexPath);
	const Gfx::ShaderBinary fs =
		Gfx::loadShaderBinary(Kld::ShaderStage::Fragment, io, fragmentPath);
	return registerCustomShader(vs, fs);
}

void TextRenderer::pushCustomShader(std::uint32_t shaderId)
{
	customShaderStack_.push_back(shaderId);
}

void TextRenderer::popCustomShader()
{
	if (!customShaderStack_.empty()) {
		customShaderStack_.pop_back();
	}
}

bool TextRenderer::prepare(const TextLayout& layout)
{
	std::vector<FontAtlas*> atlases;
	// First mark pages referenced by already-cached glyphs as hot so loading
	// missing glyphs later in the same layout cannot evict a page this frame needs.
	for (const PlacedGlyph& glyph : layout.glyphs) {
		if (glyph.faceIndex >= layout.faces.size()) {
			continue;
		}
		const PreprocessedFontFace* face = layout.faces[glyph.faceIndex];
		if (face == nullptr) {
			continue;
		}
		FontAtlas* atlas = repository_->atlasFor(face);
		if (atlas == nullptr) {
			continue;
		}
		const FontAtlasGlyph* cached = glyph.glyphIndex.has_value()
			? atlas->findGlyphIndex(*glyph.glyphIndex)
			: atlas->findGlyph(glyph.codePoint);
		if (cached != nullptr) {
			atlas->touchPage(cached->page);
		}
	}
	for (const PlacedGlyph& glyph : layout.glyphs) {
		if (glyph.faceIndex >= layout.faces.size()) {
			continue;
		}
		const PreprocessedFontFace* face = layout.faces[glyph.faceIndex];
		if (face == nullptr) {
			continue;
		}
		FontAtlas* atlas = repository_->atlasFor(face);
		if (atlas == nullptr) {
			continue;
		}
		// ensureGlyph*() records create/update work into the dispatcher; the caller
		// submits it before beginFrame(). Shaped glyphs are glyph-index-keyed so
		// version 5 ligature/alternate tiles resolve too.
		if (glyph.glyphIndex.has_value()) {
			atlas->ensureGlyphIndex(*glyph.glyphIndex);
		} else {
			atlas->ensureGlyph(glyph.codePoint);
		}
		if (std::find(atlases.begin(), atlases.end(), atlas) == atlases.end()) {
			atlases.push_back(atlas);
		}
	}
	bool recorded = false;
	for (FontAtlas* atlas : atlases) {
		if (atlas->recordUpdates()) {
			recorded = true;
		}
	}
	return recorded;
}

glm::fvec2 TextRenderer::toNdc(glm::fvec2 pixel) const noexcept
{
	return conventions_.pixelToClip(pixel, viewportSize());
}

float TextRenderer::effectiveDistanceRange(const PreprocessedFontFace& face, bool horizontal)
{
	const float stored = horizontal ? face.distanceRangeX : face.distanceRangeY;
	if (stored > 0.0f) {
		return stored;
	}
	const std::uint32_t storedSize = face.storedBitmapSize();
	if (storedSize > 0 && face.bitmapLogicalSize > 0) {
		const float nominal = float(face.bitmapPadding) * float(storedSize)
							  / float(face.bitmapLogicalSize);
		if (nominal > 0.0f) {
			return nominal;
		}
	}
	return storedSize > 0 ? float(storedSize) * 0.5f : 1.0f;
}

void TextRenderer::useTexture(Kld::HandleId texture)
{
	const Gfx::PixelRect activeClip = clipRect();
	const std::uint32_t shaderId = activeCustomShader();
	if (!runs_.empty() && activeTexture_ == texture
		&& runs_.back().customShaderId == shaderId
		&& sameRect(runs_.back().scissor, activeClip)) {
		return;
	}
	activeTexture_ = texture;
	PageRun run;
	run.texture = texture;
	run.scissor = activeClip;
	run.customShaderId = shaderId;
	run.indexBegin = static_cast<std::uint32_t>(batch_.getIndices().size());
	runs_.push_back(run);
}

void TextRenderer::appendGlyphQuad(const GlyphQuad& quad, float mode, glm::fvec2 pxRange,
								   float weightPixels, const glm::fvec4& topColour,
								   const glm::fvec4& bottomColour,
								   const glm::fvec4& outlineColour,
								   const glm::fvec4& glowColour,
								   const glm::fvec4& effectParams)
{
	const glm::fvec4 tint = currentTint();
	const glm::fvec4 params{ mode, pxRange.x, pxRange.y, weightPixels };
	const glm::fvec4 topMod = topColour * tint;
	const glm::fvec4 botMod = bottomColour * tint;
	const glm::fvec4 outMod = outlineColour * tint;
	const glm::fvec4 glowMod = glowColour * tint;
	const glm::fvec2 topLeft = toNdc(quad.position[0]);
	const glm::fvec2 topRight = toNdc(quad.position[1]);
	const glm::fvec2 bottomLeft = toNdc(quad.position[2]);
	const glm::fvec2 bottomRight = toNdc(quad.position[3]);
	batch_.appendQuad(
		TextGuiVertex{ topLeft, quad.uv[0], topMod, params, outMod, glowMod, effectParams },
		TextGuiVertex{ topRight, quad.uv[1], topMod, params, outMod, glowMod, effectParams },
		TextGuiVertex{ bottomLeft, quad.uv[2], botMod, params, outMod, glowMod, effectParams },
		TextGuiVertex{ bottomRight, quad.uv[3], botMod, params, outMod, glowMod, effectParams });
	runs_.back().indexCount += 6;
}

void TextRenderer::appendDecorationQuad(glm::fvec2 from, glm::fvec2 to, float thickness,
										const glm::fvec4& colour)
{
	if (to.x <= from.x) {
		return;
	}
	// Expand the quad by one pixel on every side so the shader has samples in the
	// neighbouring pixels to anti-alias the intended edge (a 1px quad alone only
	// covers one pixel centre and cannot produce coverage).
	constexpr float aaMargin = 1.0f;
	const float half = std::max(0.5f, thickness) * 0.5f + aaMargin;
	const glm::fvec2 topLeft(from.x - aaMargin, from.y - half);
	const glm::fvec2 topRight(to.x + aaMargin, from.y - half);
	const glm::fvec2 bottomLeft(from.x - aaMargin, from.y + half);
	const glm::fvec2 bottomRight(to.x + aaMargin, from.y + half);
	const glm::fvec4 params{ 3.0f, 0.0f, 0.0f, 0.0f };
	const glm::fvec4 modColour = colour * currentTint();
	const glm::fvec4 zero(0.0f);
	batch_.appendQuad(
		TextGuiVertex{ toNdc(topLeft), glm::fvec2(0.0f, 0.0f), modColour, params, zero, zero, zero },
		TextGuiVertex{ toNdc(topRight), glm::fvec2(1.0f, 0.0f), modColour, params, zero, zero, zero },
		TextGuiVertex{ toNdc(bottomLeft), glm::fvec2(0.0f, 1.0f), modColour, params, zero, zero, zero },
		TextGuiVertex{ toNdc(bottomRight), glm::fvec2(1.0f, 1.0f), modColour, params, zero, zero, zero });
	runs_.back().indexCount += 6;
}

std::size_t TextRenderer::render(const TextLayout& layout)
{
	const Gfx::PixelRect activeClip = clipRect();
	if (activeClip.width <= 0.0f || activeClip.height <= 0.0f) {
		return 0;
	}
	const std::size_t before = queuedGlyphs_;

	for (const PlacedGlyph& glyph : layout.glyphs) {
		if (glyph.faceIndex >= layout.faces.size() || glyph.styleIndex >= layout.styles.size()) {
			continue;
		}
		const PreprocessedFontFace* face = layout.faces[glyph.faceIndex];
		if (face == nullptr) {
			continue;
		}
		FontAtlas* atlas = repository_->atlasFor(face);
		if (atlas == nullptr) {
			continue;
		}
		GlyphQuad quad;
		if (!buildGlyphQuad(glyph, *atlas, quad)) {
			continue;
		}

		const TextStyle& style = layout.styles[glyph.styleIndex];
		const float tileSize = float(atlas->tileSize());
		const glm::fvec2 pxRange(effectiveDistanceRange(*face, true) * glyph.size.x / tileSize,
								 effectiveDistanceRange(*face, false) * glyph.size.y / tileSize);
		// Version 5 WODF faces carry their OS/2 weight class; older files fall back
		// to the repository registration (see FontRepository). A 300-unit increase
		// (normal -> bold) reproduces the historical 2.5%-of-em dilation, and every
		// run is additionally thinned by the constant bias so the reconstructed
		// contour keeps a crisp edge (see the settings doc).
		const FontWeight faceWeight = repository_->weightForFace(face);
		const float weightDelta = float(fontWeightValue(style.effectiveWeight()))
			- float(fontWeightValue(faceWeight));
		const float weightStep = float(fontWeightValue(FontWeight::Bold)
			- fontWeightValue(FontWeight::Normal));
		const float weightPixels = glyph.emSize * (settings_.boldStrength
			* (weightDelta / weightStep) + settings_.weightBias);
		const int modeValue = static_cast<int>(face->type);
		const float mode = static_cast<float>(modeValue >= 0 && modeValue <= 2 ? modeValue : 0);

		useTexture(atlas->pageTexture(quad.page));
		if (style.shadowColour.a > 0.0f
			&& (style.shadowOffset.x != 0.0f || style.shadowOffset.y != 0.0f
				|| style.shadowSoftness > 0.0f)) {
			GlyphQuad shadowQuad = quad;
			for (int corner = 0; corner < 4; ++corner) {
				shadowQuad.position[corner] += style.shadowOffset;
			}
			const glm::fvec4 zero(0.0f);
			const glm::fvec4 shadowParams(0.0f, 0.0f, std::max(style.shadowSoftness, 0.0f), 0.0f);
			appendGlyphQuad(shadowQuad, mode, pxRange, weightPixels,
							style.shadowColour, style.shadowColour, zero, zero, shadowParams);
		}
		const glm::fvec4 bottomColour = style.bottomColour.value_or(style.colour);
		const glm::fvec4 effectParams(std::max(style.outlineWidth, 0.0f),
									  std::max(style.glowRadius, 0.0f), 0.0f, 0.0f);
		appendGlyphQuad(quad, mode, pxRange, weightPixels, style.colour, bottomColour,
						style.outlineColour, style.glowColour, effectParams);
		++queuedGlyphs_;
	}

	for (const DecorationLine& line : layout.lines) {
		if (line.styleIndex >= layout.styles.size()) {
			continue;
		}
		const TextStyle& style = layout.styles[line.styleIndex];
		const float thickness = line.thickness > 0.0f ? line.thickness : 1.0f;
		useTexture(whiteTexture_.handle());
		appendDecorationQuad(line.from, line.to, thickness, style.colour);
	}

	return queuedGlyphs_ - before;
}

void TextRenderer::recordDrawState()
{
	CommandBuffer& commands = factory_->commands();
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

void TextRenderer::flush()
{
	if (batch_.empty() || runs_.empty()) {
		runs_.clear();
		return;
	}
	CommandBuffer& commands = factory_->commands();
	recordDrawState();
	pipeline_.bind();
	batch_.recordUpload(commands);
	batch_.recordBind(commands);
	sampler_.bind(0);
	bool hasScissor = false;
	Gfx::PixelRect activeScissor {};
	std::uint32_t activeShader = 0u;
	for (const PageRun& run : runs_) {
		if (run.texture == 0 || run.indexCount == 0) {
			continue;
		}
		if (run.customShaderId != activeShader) {
			if (run.customShaderId == 0u) {
				pipeline_.bind();
			} else if (run.customShaderId <= customShaders_.size()
					   && customShaders_[run.customShaderId - 1u] != nullptr) {
				customShaders_[run.customShaderId - 1u]->pipeline.bind();
			} else {
				pipeline_.bind();
			}
			activeShader = run.customShaderId;
		}
		if (!hasScissor || !sameRect(activeScissor, run.scissor)) {
			const Gfx::PixelRect scissor = conventions_.halRect(run.scissor, float(viewportHeight_));
			KldOopDetail::setScissor(commands,
									 static_cast<std::int32_t>(std::lround(scissor.x)),
									 static_cast<std::int32_t>(std::lround(scissor.y)),
									 static_cast<std::uint32_t>(std::max(scissor.width, 0.0f)),
									 static_cast<std::uint32_t>(std::max(scissor.height, 0.0f)));
			activeScissor = run.scissor;
			hasScissor = true;
		}
		commands.push({ Kld::Opcode::BindTexture,
						{ .opBindTexture = { 0u, run.texture, Kld::TextureBindingType::Texture2D } } });
		batch_.recordDraw(commands,
						  Gui::GuiGeometryBatch<TextGuiVertex>::Range{
							  run.indexBegin, run.indexCount, 0 });
	}
	runs_.clear();
}

} // namespace Text
} // namespace Lotte


