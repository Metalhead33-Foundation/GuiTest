#include <Lotte/Procedural/LteIconGpuRenderer.hpp>
#include <Lotte/Procedural/LteIconGpu.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/Procedural/LteGuiMaterials.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace Lotte {
namespace Procedural {
namespace {

using Elv::Util::clamp01;

struct MergeParams { glm::uvec4 size { 0 }; glm::fvec4 params { 0 }; };
struct ContextParams { glm::uvec4 size { 0 }; glm::fvec4 style { 0 }; };
struct BlurParams { glm::uvec4 size { 0 }; };
struct CoverageParams { glm::uvec4 size { 0 }; glm::fvec4 grow { 0 }; };
struct ShiftParams { glm::uvec4 size { 0 }; glm::fvec4 offset { 0 }; };
struct EdtParams { glm::uvec4 size { 0 }; glm::fvec4 limit { 0 }; };
struct CompositeParams { glm::fvec4 colour { 0 }; glm::uvec4 flags { 0 }; };
struct MaterialParams {
	glm::uvec4 meta { 0 };
	glm::fvec4 colour0 { 0 };
	glm::fvec4 colour1 { 0 };
	glm::fvec4 colour2 { 0 };
	glm::fvec4 colour3 { 0 };
	glm::fvec4 params0 { 0 };
	glm::fvec4 params1 { 0 };
	glm::fvec4 params2 { 0 };
	glm::fvec4 params3 { 0 };
};
struct PaintParams {
	glm::fvec4 hi { 0 };
	glm::fvec4 lo { 0 };
	glm::fvec4 edge { 0 };
	glm::fvec4 rim { 0 };
	glm::fvec4 shadow { 0 };
	glm::fvec4 shadowParams { 0 };
	glm::fvec4 glow { 0 };
	glm::fvec4 glowParams { 0 };
	glm::fvec4 extrusion { 0 };
	glm::fvec4 light { 0 };
	glm::fvec4 halfVector { 0 };
	glm::fvec4 materialTint { 0 };
	glm::fvec4 innerGlow { 0 };
	glm::fvec4 pattern { 0 };
	glm::fvec4 params0 { 0 };
	glm::fvec4 params1 { 0 };
	glm::fvec4 params2 { 0 };
	glm::fvec4 params3 { 0 };
	glm::uvec4 canvas { 0 };
	glm::uvec4 flags { 0 };
};
struct CubeFaceParams { glm::uvec4 size { 0 }; glm::fvec4 stoneDark { 0 }; glm::fvec4 stoneLight { 0 }; };
struct CubeDishParams { glm::uvec4 size { 0 }; glm::fvec4 paletteDish { 0 }; glm::fvec4 params { 0 }; };
struct CubeRaycastParams {
	glm::uvec4 sizes { 0 };
	glm::fvec4 rotation0 { 0 };
	glm::fvec4 rotation1 { 0 };
	glm::fvec4 rotation2 { 0 };
	glm::fvec4 inverse0 { 0 };
	glm::fvec4 inverse1 { 0 };
	glm::fvec4 inverse2 { 0 };
	glm::fvec4 camera { 0 };
	glm::fvec4 light { 0 };
	glm::fvec4 halfVector { 0 };
	glm::fvec4 direction { 0 };
	glm::fvec4 paletteGlow { 0 };
};
static_assert(sizeof(MergeParams) == 32, "merge block size");
static_assert(sizeof(MaterialParams) == 144, "material block size");
static_assert(sizeof(PaintParams) == 320, "paint block size");
static_assert(sizeof(CubeFaceParams) == 48, "cube face block size");
static_assert(sizeof(CubeRaycastParams) == 192, "cube raycast block size");

struct BindingSpec {
	std::uint32_t slot = 0;
	std::uint32_t size = 16;
	Kld::StorageAccess access = Kld::StorageAccess::ReadOnly;
	bool image = false;
};

struct PipelineLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 8> buffers {};
	std::array<Kld::StorageImageBindingLayout, 1> images {};
	Kld::PipelineBindingLayout binding {};
};

Lotte::ComputePipeline createCompute(Lotte::Gfx::ResourceFactory& factory, const char* shaderName,
		std::initializer_list<BindingSpec> specs)
{
	auto layout = std::make_shared<PipelineLayout>();
	const Lotte::Gfx::EmbeddedShader& shader = Lotte::Gfx::embeddedShader(shaderName);
	layout->shader = shader.descriptor();
	std::uint32_t bufferCount = 0;
	std::uint32_t imageCount = 0;
	for (const BindingSpec& spec : specs) {
		if (spec.image) {
			layout->images[imageCount++] = Kld::StorageImageBindingLayout {
				spec.slot, spec.access, Kld::ShaderStage::Compute, 1u };
		} else {
			layout->buffers[bufferCount++] = Kld::StorageBufferBindingLayout {
				spec.slot, spec.size, spec.access, Kld::ShaderStage::Compute };
		}
	}
	layout->binding.storageBuffers = layout->buffers.data();
	layout->binding.storageBufferCount = bufferCount;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = imageCount;
	factory.retain(layout);
	return factory.createComputePipeline("LotteIconGpu", &layout->shader, &layout->binding);
}

std::uint32_t aligned16(std::uint32_t value) noexcept { return (value + 15u) & ~15u; }

glm::fmat3 layerToPixels(const IconLayerSpec& layer, glm::fvec2 centre, float half)
{
	const float width = float(layer.field.width);
	const float height = float(layer.field.height);
	const float aspectX = width >= height ? 1.0f : width / height;
	const float aspectY = height >= width ? 1.0f : height / width;
	const float scaleX = layer.scale * aspectX * (layer.flipX ? -1.0f : 1.0f);
	const float scaleY = layer.scale * aspectY * (layer.flipY ? -1.0f : 1.0f);
	const float cosRotation = std::cos(layer.rotation);
	const float sinRotation = std::sin(layer.rotation);
	const glm::fvec2 corner(-scaleX, -scaleY);
	const glm::fvec2 rotated(cosRotation * corner.x - sinRotation * corner.y,
		sinRotation * corner.x + cosRotation * corner.y);
	const glm::fvec3 column0(half * (cosRotation * 2.0f * scaleX),
		half * (sinRotation * 2.0f * scaleX), 0.0f);
	const glm::fvec3 column1(half * (-sinRotation * 2.0f * scaleY),
		half * (cosRotation * 2.0f * scaleY), 0.0f);
	const glm::fvec3 column2(centre.x + half * (rotated.x + layer.offset.x),
		centre.y + half * (rotated.y + layer.offset.y), 1.0f);
	return glm::fmat3(column0, column1, column2);
}

glm::fvec3 brightenIcon(glm::fvec3 colour)
{
	return glm::clamp(glm::mix(colour, glm::fvec3(1.0f), 0.55f), glm::fvec3(0.0f),
		glm::fvec3(1.0f));
}

glm::fvec3 dimIcon(glm::fvec3 colour, float factor)
{
	return glm::clamp(colour * factor, glm::fvec3(0.0f), glm::fvec3(1.0f));
}

float luminanceOf(glm::fvec3 colour)
{
	return Elv::Util::rec709Luminance(colour);
}

glm::fvec3 desaturate(glm::fvec3 colour, float amount)
{
	return glm::mix(colour, glm::fvec3(luminanceOf(colour)), amount);
}

float blurRadius(float sigma)
{
	if (!(sigma > 0.35f)) return 0.0f;
	return float(std::max(1, int(std::lround(std::sqrt(double(sigma) * sigma + 0.25) - 0.5))));
}

MaterialParams buildMaterialParams(const IconLayerStyle& style, const IconPalette& palette,
		std::uint32_t extent, std::uint32_t role)
{
	MaterialParams params;
	const std::uint32_t side = std::max<std::uint32_t>(extent, 16u);
	const float span = 128.0f / float(side);
	const std::uint32_t seed = style.materialSeed != 0 ? style.materialSeed : 1u;
	params.params2.x = span;
	const int recipe = style.materialRecipe;
	if (recipe == 0 || recipe == 1) {
		GuiStoneStyle stone = Lotte::Procedural::stoneStyle(StonePalette::Blue, seed);
		stone.dark = palette.dish;
		stone.mid = glm::mix(palette.stoneDark, palette.stoneLight, 0.55f);
		stone.light = palette.stoneLight;
		stone.frost = brightenIcon(palette.stoneLight);
		if (recipe == 1) {
			stone.dark = dimIcon(desaturate(stone.dark, 0.80f), 0.70f);
			stone.mid = desaturate(stone.mid, 0.70f);
			stone.light = desaturate(stone.light, 0.60f);
			stone.frost = desaturate(stone.frost, 0.50f);
		}
		stone.seed = seed;
		params.meta = glm::uvec4(recipe == 0 ? 1u : 2u, seed, role * 128u * 128u, 128u);
		params.colour0 = glm::fvec4(stone.dark, 0.0f);
		params.colour1 = glm::fvec4(stone.mid, 0.0f);
		params.colour2 = glm::fvec4(stone.light, 0.0f);
		params.colour3 = glm::fvec4(stone.frost, 0.0f);
		params.params0 = glm::fvec4(stone.angle, stone.streak, stone.crack, stone.wear);
		params.params1 = glm::fvec4(stone.wearWidth, stone.scale, stone.microAmplitude, 1.0f);
	} else if (recipe == 2) {
		const float brightness = std::max(clamp01(luminanceOf(palette.glyphLo) * 1.7f), 0.45f);
		params.meta = glm::uvec4(3u, seed, 0u, 0u);
		params.colour0 = glm::fvec4(0.486f, 0.290f, 0.063f, 0.0f);
		params.colour1 = glm::fvec4(0.890f, 0.675f, 0.251f, 0.0f);
		params.params1.w = brightness;
	} else if (recipe == 3) {
		params.meta = glm::uvec4(4u, seed, 0u, 0u);
		params.colour0 = glm::fvec4(dimIcon(palette.glow, 0.45f), 0.0f);
		params.colour1 = glm::fvec4(brightenIcon(palette.glow), 0.0f);
		params.params2.y = float(side) * 0.30f;
	} else if (recipe == 4) {
		params.meta = glm::uvec4(5u, seed, 0u, 0u);
		params.colour0 = glm::fvec4(0.839f, 0.612f, 0.369f, 0.0f);
		params.colour1 = glm::fvec4(0.922f, 0.741f, 0.486f, 0.0f);
		params.colour2 = glm::fvec4(0.788f, 0.596f, 0.396f, 0.0f);
		params.colour3 = glm::fvec4(0.576f, 0.349f, 0.165f, 0.0f);
	} else {
		params.meta = glm::uvec4(0u, seed, 0u, 0u);
	}
	params.meta.w = (side << 16) | (params.meta.w & 0xFFFFu);
	return params;
}

PaintParams buildPaintParams(const IconLayerStyle& style, const IconRenderSettings& settings,
		std::uint32_t extent, bool materialFill, bool paintPattern)
{
	PaintParams params;
	const glm::fvec3 light = glm::normalize(glm::length(settings.lightDirection) > 1e-6f
		? glm::vec3(settings.lightDirection) : glm::fvec3(0.0f, 0.0f, 1.0f));
	const glm::fvec3 half = glm::normalize(light + glm::fvec3(0.0f, 0.0f, 1.0f));
	params.hi = glm::fvec4(style.hi, float(style.fill));
	params.lo = glm::fvec4(style.lo, float(style.blend));
	params.edge = glm::fvec4(style.edge, style.outlineWidth);
	params.rim = glm::fvec4(style.rim, style.rimWidth);
	params.shadow = glm::fvec4(style.shadowColour, style.shadowOpacity);
	params.shadowParams = glm::fvec4(style.shadowOffset.x, style.shadowOffset.y,
		style.shadowSoftness, style.bevelWidth);
	params.glow = glm::fvec4(style.glowColour, style.glowWidth);
	params.glowParams = glm::fvec4(style.glowStrength, style.glowFalloff, style.extrusionDepth,
		style.opacity);
	params.extrusion = glm::fvec4(style.extrusionColour, style.bevelStrength);
	params.light = glm::fvec4(light, style.glossExponent);
	params.halfVector = glm::fvec4(half, style.specular);
	params.materialTint = glm::fvec4(style.materialTint, style.gloss);
	params.innerGlow = glm::fvec4(style.innerGlowColour, style.innerGlowStrength);
	params.pattern = glm::fvec4(style.patternColour,
		float(static_cast<std::uint8_t>(style.pattern)));
	params.params1 = glm::fvec4(0.0f, 0.0f, style.innerGlowWidth, float(style.patternLines));
	params.params3 = glm::fvec4(style.metalness, style.verticalGradient,
		style.extrusionDirection.x, style.extrusionDirection.y);
	params.canvas = glm::uvec4(extent, extent, 0u, 0u);
	params.flags = glm::uvec4(materialFill ? 1u : 0u, paintPattern ? 1u : 0u,
		materialFill ? 1u : 0u, 0u);
	return params;
}

} // namespace

struct IconGpuRenderer::Pipelines {
	Lotte::ComputePipeline raster;
	Lotte::ComputePipeline fieldOps;
	Lotte::ComputePipeline context;
	Lotte::ComputePipeline blur;
	Lotte::ComputePipeline coverage;
	Lotte::ComputePipeline shift;
	Lotte::ComputePipeline edt;
	Lotte::ComputePipeline composite;
	Lotte::ComputePipeline material;
	Lotte::ComputePipeline layerPaint;
	Lotte::ComputePipeline resolve;
	Lotte::ComputePipeline resolveLinear;
	Lotte::ComputePipeline cubeFace;
	Lotte::ComputePipeline cubeDish;
	Lotte::ComputePipeline cubeEmblem;
	Lotte::ComputePipeline cubeEmblemGlow;
	Lotte::ComputePipeline cubeRaycast;
	Lotte::ComputePipeline cubeHalo;
	Lotte::ComputePipeline clearPlane;
	Lotte::ComputePipeline clearComposite;
	Lotte::ComputePipeline normalsPrep;
};

struct IconGpuRenderer::Buffers {
	Buffer payload;
	Buffer params;
	std::array<std::array<Buffer, 2>, 6> roleFields;
	std::array<Buffer, 6> roleDeep;
	std::array<Buffer, 6> roleNormals;
	std::array<Buffer, 6> roleContext;
	Buffer scratchField;
	Buffer normalsTemp;
	Buffer materialSamples;
	std::array<Buffer, 2> composite;
	std::array<Buffer, 4> planes;
	Buffer squaredA;
	Buffer squaredB;
	Buffer crackField;
	std::array<Buffer, 2> frontFace;
	Buffer topFace;
	Buffer flankFace;
	Buffer emblemBuffer;
	Buffer cubeResult;
	Image outputImage;
	std::vector<std::byte> arena;
	std::vector<glm::fvec4> payloadData;
	std::vector<float> crackData;
};

IconGpuRenderer::IconGpuRenderer() = default;
IconGpuRenderer::~IconGpuRenderer() = default;
IconGpuRenderer::IconGpuRenderer(IconGpuRenderer&&) noexcept = default;
IconGpuRenderer& IconGpuRenderer::operator=(IconGpuRenderer&&) noexcept = default;
bool IconGpuRenderer::isValid() const noexcept
{
	return pipelines_ != nullptr && pipelines_->raster.id() != 0 && buffers_ != nullptr;
}
Kld::HandleId IconGpuRenderer::presentImage() const noexcept
{
	return buffers_ ? buffers_->outputImage.id() : Kld::HandleId { 0 };
}

IconGpuRenderer IconGpuRenderer::create(Lotte::Gfx::ResourceFactory& factory,
		std::uint32_t outputSize, std::uint32_t faceResolution, std::uint32_t maxLayers,
		std::uint32_t maxPayloadTexels)
{
	if (outputSize == 0 || maxLayers == 0 || maxPayloadTexels == 0)
		throw std::invalid_argument("IconGpuRenderer: invalid extents or capacities");
	IconGpuRenderer renderer;
	renderer.factory_ = &factory;
	renderer.outputSize_ = outputSize;
	renderer.faceResolution_ = std::max<std::uint32_t>(32u, faceResolution);
	renderer.capacity_ = std::max(outputSize, renderer.faceResolution_);
	renderer.maxLayers_ = maxLayers;
	renderer.maxPayloadTexels_ = maxPayloadTexels;

	const std::uint32_t fieldBytes = renderer.capacity_ * renderer.capacity_ * 8u;
	const std::uint32_t floatBytes = renderer.capacity_ * renderer.capacity_ * 4u;
	const std::uint32_t float4Bytes = renderer.capacity_ * renderer.capacity_ * 16u;
	const std::uint32_t faceBytes = renderer.capacity_ * renderer.capacity_ * 32u;
	const std::uint32_t payloadBytes = maxPayloadTexels * 2u * 16u;
	const std::uint32_t paramsBytes = 2u * 1024u * 1024u;
	const std::uint32_t crackBytes = 6u * 128u * 128u * 4u;

	renderer.pipelines_ = std::make_unique<Pipelines>();
	Pipelines& p = *renderer.pipelines_;
	p.raster = createCompute(factory, "icon_sdf_raster.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 96, Kld::StorageAccess::ReadOnly },
		{ 2, 8, Kld::StorageAccess::ReadWrite } });
	p.fieldOps = createCompute(factory, "icon_field_ops.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 8, Kld::StorageAccess::ReadOnly },
		{ 2, 8, Kld::StorageAccess::ReadWrite }, { 3, 32, Kld::StorageAccess::ReadOnly } });
	p.context = createCompute(factory, "icon_context.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 16, Kld::StorageAccess::ReadWrite }, { 3, 32, Kld::StorageAccess::ReadOnly } });
	p.blur = createCompute(factory, "icon_blur.comp", {
		{ 0, 4, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadWrite },
		{ 2, 16, Kld::StorageAccess::ReadOnly } });
	p.coverage = createCompute(factory, "icon_coverage.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadWrite },
		{ 2, 32, Kld::StorageAccess::ReadOnly } });
	p.shift = createCompute(factory, "icon_shift.comp", {
		{ 0, 4, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadWrite },
		{ 2, 32, Kld::StorageAccess::ReadOnly } });
	p.edt = createCompute(factory, "icon_edt.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 4, Kld::StorageAccess::ReadWrite }, { 3, 4, Kld::StorageAccess::ReadWrite },
		{ 4, 32, Kld::StorageAccess::ReadOnly } });
	p.composite = createCompute(factory, "icon_composite.comp", {
		{ 0, 4, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 16, Kld::StorageAccess::ReadOnly }, { 3, 16, Kld::StorageAccess::ReadOnly },
		{ 4, 16, Kld::StorageAccess::ReadWrite }, { 5, 32, Kld::StorageAccess::ReadOnly } });
	p.material = createCompute(factory, "icon_material_eval.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 144, Kld::StorageAccess::ReadOnly }, { 3, 16, Kld::StorageAccess::ReadWrite } });
	p.layerPaint = createCompute(factory, "icon_layer_paint.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 4, Kld::StorageAccess::ReadOnly }, { 3, 16, Kld::StorageAccess::ReadOnly },
		{ 4, 16, Kld::StorageAccess::ReadOnly }, { 5, 16, Kld::StorageAccess::ReadWrite },
		{ 6, 320, Kld::StorageAccess::ReadOnly }, { 7, 16, Kld::StorageAccess::ReadOnly } });
	p.resolve = createCompute(factory, "icon_resolve.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 16, Kld::StorageAccess::ReadOnly },
		{ 2, 1, Kld::StorageAccess::ReadWrite, true } });
	p.resolveLinear = createCompute(factory, "icon_resolve_linear.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 16, Kld::StorageAccess::ReadWrite },
		{ 2, 16, Kld::StorageAccess::ReadOnly } });
	p.cubeFace = createCompute(factory, "icon_cube_face.comp", {
		{ 0, 16, Kld::StorageAccess::ReadWrite }, { 1, 48, Kld::StorageAccess::ReadOnly } });
	p.cubeDish = createCompute(factory, "icon_cube_dish_merge.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 4, Kld::StorageAccess::ReadOnly }, { 3, 4, Kld::StorageAccess::ReadOnly },
		{ 4, 16, Kld::StorageAccess::ReadWrite }, { 5, 48, Kld::StorageAccess::ReadOnly } });
	p.cubeEmblem = createCompute(factory, "icon_cube_emblem.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 16, Kld::StorageAccess::ReadOnly },
		{ 2, 16, Kld::StorageAccess::ReadWrite }, { 3, 4, Kld::StorageAccess::ReadWrite },
		{ 4, 48, Kld::StorageAccess::ReadOnly } });
	p.cubeEmblemGlow = createCompute(factory, "icon_cube_emblem_glow.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 4, Kld::StorageAccess::ReadOnly }, { 3, 4, Kld::StorageAccess::ReadOnly },
		{ 4, 16, Kld::StorageAccess::ReadWrite }, { 5, 48, Kld::StorageAccess::ReadOnly } });
	p.cubeRaycast = createCompute(factory, "icon_cube_raycast.comp", {
		{ 0, 16, Kld::StorageAccess::ReadOnly }, { 1, 16, Kld::StorageAccess::ReadOnly },
		{ 2, 16, Kld::StorageAccess::ReadOnly }, { 3, 192, Kld::StorageAccess::ReadOnly },
		{ 4, 16, Kld::StorageAccess::ReadWrite }, { 5, 4, Kld::StorageAccess::ReadWrite } });
	p.cubeHalo = createCompute(factory, "icon_cube_halo.comp", {
		{ 0, 4, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadOnly },
		{ 2, 4, Kld::StorageAccess::ReadWrite }, { 3, 48, Kld::StorageAccess::ReadOnly } });
	p.clearPlane = createCompute(factory, "icon_clear.comp", {
		{ 0, 4, Kld::StorageAccess::ReadWrite }, { 1, 32, Kld::StorageAccess::ReadOnly } });
	p.clearComposite = createCompute(factory, "icon_clear4.comp", {
		{ 0, 16, Kld::StorageAccess::ReadWrite }, { 1, 16, Kld::StorageAccess::ReadOnly } });
	p.normalsPrep = createCompute(factory, "icon_normals_prep.comp", {
		{ 0, 8, Kld::StorageAccess::ReadOnly }, { 1, 4, Kld::StorageAccess::ReadWrite },
		{ 2, 32, Kld::StorageAccess::ReadOnly } });

	renderer.buffers_ = std::make_unique<Buffers>();
	Buffers& b = *renderer.buffers_;
	const auto makeFloat = [&]() { return factory.createBuffer(floatBytes, Kld::BUFFER_USAGE_STORAGE); };
	const auto makeVec2 = [&]() { return factory.createBuffer(fieldBytes, Kld::BUFFER_USAGE_STORAGE); };
	const auto makeVec4 = [&]() { return factory.createBuffer(float4Bytes, Kld::BUFFER_USAGE_STORAGE); };
	b.payload = factory.createBuffer(payloadBytes, Kld::BUFFER_USAGE_STORAGE);
	b.params = factory.createBuffer(paramsBytes, Kld::BUFFER_USAGE_STORAGE);
	for (auto& pair : b.roleFields) {
		pair[0] = makeVec2();
		pair[1] = makeVec2();
	}
	for (std::size_t role = 0; role < 6; ++role) {
		b.roleDeep[role] = makeFloat();
		b.roleNormals[role] = makeFloat();
		b.roleContext[role] = factory.createBuffer(32u, Kld::BUFFER_USAGE_STORAGE);
	}
	b.scratchField = makeVec2();
	b.normalsTemp = makeFloat();
	b.materialSamples = factory.createBuffer(float4Bytes * 2u, Kld::BUFFER_USAGE_STORAGE);
	b.composite[0] = makeVec4();
	b.composite[1] = makeVec4();
	for (Buffer& plane : b.planes) plane = makeFloat();
	b.squaredA = makeFloat();
	b.squaredB = makeFloat();
	b.crackField = factory.createBuffer(crackBytes, Kld::BUFFER_USAGE_STORAGE);
	b.frontFace[0] = factory.createBuffer(faceBytes, Kld::BUFFER_USAGE_STORAGE);
	b.frontFace[1] = factory.createBuffer(faceBytes, Kld::BUFFER_USAGE_STORAGE);
	b.topFace = factory.createBuffer(faceBytes, Kld::BUFFER_USAGE_STORAGE);
	b.flankFace = factory.createBuffer(faceBytes, Kld::BUFFER_USAGE_STORAGE);
	b.emblemBuffer = factory.createBuffer(float4Bytes, Kld::BUFFER_USAGE_STORAGE);
	b.cubeResult = factory.createBuffer(float4Bytes, Kld::BUFFER_USAGE_STORAGE);
	const std::uint32_t imageUsage = std::uint32_t(Kld::IMAGE_USAGE_STORAGE)
		| std::uint32_t(Kld::IMAGE_USAGE_SAMPLED);
	b.outputImage = factory.createImage2D(Kld::TextureFormat::RGBA8U,
		std::uint16_t(outputSize), std::uint16_t(outputSize), 1u, imageUsage);
	b.arena.assign(paramsBytes, std::byte { 0 });
	b.payloadData.reserve(std::size_t(maxPayloadTexels) * 2u);
	b.crackData.assign(6u * 128u * 128u, 0.0f);
	return renderer;
}

void IconGpuRenderer::record(CommandBuffer& commands, const IconSpec& spec,
		const IconRenderSettings& settings)
{
	if (!isValid() || spec.layers.empty())
		return;
	Pipelines& p = *pipelines_;
	Buffers& b = *buffers_;
	b.payloadData.clear();
	const std::uint32_t outputExtent = outputSize_;
	const auto floatSize = [](std::uint32_t extent) { return extent * extent * 4u; };
	const auto fieldSize = [](std::uint32_t extent) { return extent * extent * 8u; };
	const auto vec4Size = [](std::uint32_t extent) { return extent * extent * 16u; };
	const auto faceSize = [](std::uint32_t extent) { return extent * extent * 32u; };
	const auto groups = [](std::uint32_t extent) { return (extent + 7u) / 8u; };

	std::uint32_t arenaCursor = 0;
	const auto addParam = [&](const auto& value) -> std::uint32_t {
		arenaCursor = aligned16(arenaCursor);
		const std::uint32_t bytes = static_cast<std::uint32_t>(sizeof(value));
		if (std::size_t(arenaCursor) + bytes > b.arena.size())
			throw std::runtime_error("IconGpuRenderer: parameter arena exhausted");
		std::memcpy(b.arena.data() + arenaCursor, &value, bytes);
		b.params.update(arenaCursor, bytes, b.arena.data() + arenaCursor);
		const std::uint32_t offset = arenaCursor;
		arenaCursor += bytes;
		return offset;
	};
	const auto bindBuffer = [&](std::uint32_t slot, const Buffer& buffer, std::uint32_t offset,
			std::uint32_t size, Kld::StorageAccess access) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { slot, buffer.id(), offset, size, access } } });
	};
	const auto bindPipeline = [&](const Lotte::ComputePipeline& pipeline) {
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline.id() } } });
	};
	const auto dispatch = [&](std::uint32_t groupsX, std::uint32_t groupsY,
			std::uint32_t groupsZ = 1u) {
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groupsX, groupsY, groupsZ } } });
	};
	const auto dispatch2D = [&](std::uint32_t extent) {
		dispatch(groups(extent), groups(extent));
	};

	const auto clearPlane = [&](std::uint32_t extent, std::uint32_t planeIndex, float value) {
		CoverageParams params;
		params.size = glm::uvec4(extent, extent, 0u, 0u);
		params.grow.x = value;
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.clearPlane);
		bindBuffer(0, b.planes[planeIndex], 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
		bindBuffer(1, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	const auto clearComposite = [&](std::uint32_t extent, std::uint32_t index) {
		const glm::uvec4 size(extent, extent, 0u, 0u);
		const std::uint32_t offset = addParam(size);
		bindPipeline(p.clearComposite);
		bindBuffer(0, b.composite[index], 0, vec4Size(extent), Kld::StorageAccess::ReadWrite);
		bindBuffer(1, b.params, offset, 16, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	const auto shiftPlane = [&](std::uint32_t extent, std::uint32_t source, std::uint32_t dest,
			glm::fvec2 offset) {
		ShiftParams params;
		params.size = glm::uvec4(extent, extent, 0u, 0u);
		params.offset = glm::fvec4(offset, 0.0f, 0.0f);
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.shift);
		bindBuffer(0, b.planes[source], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[dest], 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
		bindBuffer(2, b.params, paramOffset, 32, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	const auto blurPass = [&](std::uint32_t extent, std::uint32_t source, std::uint32_t dest,
			std::uint32_t radius, bool horizontal) {
		BlurParams params;
		params.size = glm::uvec4(extent, extent, radius, horizontal ? 1u : 0u);
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.blur);
		bindBuffer(0, b.planes[source], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[dest], 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
		bindBuffer(2, b.params, paramOffset, 16, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	const auto blurPlane = [&](std::uint32_t extent, std::uint32_t planeIndex,
			std::uint32_t tempIndex, float sigma) {
		const float radius = blurRadius(sigma);
		if (radius <= 0.0f) return;
		for (int pass = 0; pass < 3; ++pass) {
			blurPass(extent, planeIndex, tempIndex, std::uint32_t(radius), true);
			blurPass(extent, tempIndex, planeIndex, std::uint32_t(radius), false);
		}
	};
	const auto compositeConstant = [&](std::uint32_t extent, std::uint32_t coverage,
			std::uint32_t clip, bool hasClip, glm::fvec3 colour, float opacity,
			std::uint32_t mode, std::uint32_t& compositeIndex) {
		CompositeParams params;
		params.colour = glm::fvec4(colour, opacity);
		params.flags = glm::uvec4(mode, hasClip ? 1u : 0u, extent, extent);
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.composite);
		bindBuffer(0, b.planes[coverage], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[hasClip ? clip : coverage], 0, floatSize(extent),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.composite[compositeIndex], 0, vec4Size(extent),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(3, b.composite[compositeIndex], 0, vec4Size(extent),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(4, b.composite[1u - compositeIndex], 0, vec4Size(extent),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(5, b.params, paramOffset, 32, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
		compositeIndex = 1u - compositeIndex;
	};
	const auto compositeFromColor = [&](std::uint32_t extent, const Buffer& colourBuffer,
			std::uint32_t& compositeIndex) {
		CompositeParams params;
		params.colour = glm::fvec4(0.0f);
		params.flags = glm::uvec4(4u, 0u, extent, extent);
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.composite);
		bindBuffer(0, b.planes[0], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[0], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, colourBuffer, 0, vec4Size(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(3, b.composite[compositeIndex], 0, vec4Size(extent),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(4, b.composite[1u - compositeIndex], 0, vec4Size(extent),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(5, b.params, paramOffset, 32, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
		compositeIndex = 1u - compositeIndex;
	};
	const auto coverageFromField = [&](std::uint32_t extent, const Buffer& field, float grow,
			std::uint32_t targetPlane, bool maxWithTarget) {
		CoverageParams params;
		params.size = glm::uvec4(extent, extent, maxWithTarget ? 1u : 0u, 0u);
		params.grow.x = grow;
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.coverage);
		bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[targetPlane], 0, floatSize(extent),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(2, b.params, paramOffset, 32, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	std::array<std::uint32_t, 6> roleParity {};
	std::array<float, 6> roleSaturation {};
	const auto blurBufferPass = [&](std::uint32_t extent, const Buffer& source, const Buffer& dest,
			std::uint32_t radius, bool horizontal) {
		BlurParams params;
		params.size = glm::uvec4(extent, extent, radius, horizontal ? 1u : 0u);
		const std::uint32_t paramOffset = addParam(params);
		bindPipeline(p.blur);
		bindBuffer(0, source, 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, dest, 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
		bindBuffer(2, b.params, paramOffset, 16, Kld::StorageAccess::ReadOnly);
		dispatch2D(extent);
	};
	const auto blurBufferPair = [&](std::uint32_t extent, const Buffer& a, const Buffer& temp,
			float sigma) {
		const float radius = blurRadius(sigma);
		if (radius <= 0.0f) return;
		for (int pass = 0; pass < 3; ++pass) {
			blurBufferPass(extent, a, temp, std::uint32_t(radius), true);
			blurBufferPass(extent, temp, a, std::uint32_t(radius), false);
		}
	};
	const auto prepareRole = [&](std::uint32_t extent, std::uint32_t role,
			const IconLayerStyle& style) {
		const Buffer& field = b.roleFields[role][roleParity[role]];
		{
			MergeParams params;
			params.size = glm::uvec4(extent, extent, 3u, 0u);
			params.params.x = style.bevelWidth * 2.0f + 2.0f;
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.normalsPrep);
			bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.roleNormals[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(2, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch2D(extent);
		}
		blurBufferPair(extent, b.roleNormals[role], b.normalsTemp, 0.8f);
		const float saturation = roleSaturation[role] > 1.0e8f ? 1.0e8f
			: roleSaturation[role];
		{
			EdtParams params;
			params.size = glm::uvec4(extent, extent, 0u, 0u);
			params.limit.x = saturation * 0.8f;
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.edt);
			bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.squaredB, 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.squaredA, 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.roleDeep[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(4, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch(1u, 1u);
		}
		for (const std::uint32_t mode : { 1u, 2u }) {
			EdtParams params;
			params.size = glm::uvec4(extent, extent, mode, 0u);
			params.limit.x = saturation * 0.8f;
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.edt);
			bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(1, mode == 1u ? b.squaredA : b.squaredB, 0, floatSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(2, mode == 1u ? b.squaredB : b.squaredA, 0, floatSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.roleDeep[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(4, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch(extent, 1u);
		}
		{
			EdtParams params;
			params.size = glm::uvec4(extent, extent, 3u, 0u);
			params.limit.x = saturation * 0.8f;
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.edt);
			bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.squaredA, 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.squaredB, 0, floatSize(extent), Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.roleDeep[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(4, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch(1u, 1u);
		}
		{
			ContextParams params;
			params.size = glm::uvec4(extent, extent, 0u, 0u);
			params.style.x = std::max({ style.outlineWidth, style.glowWidth, style.extrusionDepth,
				style.shadowSoftness + glm::length(style.shadowOffset) }) + 4.0f;
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.context);
			bindBuffer(0, field, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.roleDeep[role], 0, floatSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.roleContext[role], 0, 32, Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch(1u, 1u);
		}
	};

	const auto recordStage = [&](const IconSpec& stageSpec, const IconRenderSettings& stageSettings,
			std::uint32_t extent, bool plateOnly, bool paintStages, int resolveMode,
			glm::fvec2 layerCentre, float layerHalf) {
		std::array<IconLayerStyle, 6> roleStyles;
		std::array<bool, 6> roleStyled {};
		for (std::uint32_t role = 0; role < 6; ++role)
			roleStyles[role] = iconLayerStyle(static_cast<IconLayerRole>(role), stageSpec.palette,
				stageSettings);
		for (const IconLayerSpec& layer : stageSpec.layers) {
			if (!layer.field.isValid()) continue;
			const std::uint32_t role = static_cast<std::uint32_t>(layer.role);
			if (role >= 6 || roleStyled[role]) continue;
			roleStyles[role] = layer.style;
			roleStyled[role] = true;
		}
		b.crackData.assign(6u * 128u * 128u, 0.0f);
		bool hasCracks = false;
		for (std::uint32_t role = 0; role < 6; ++role) {
			const IconLayerStyle& style = roleStyles[role];
			if (style.fill != IconFillMode::Material) continue;
			if (style.materialRecipe != 0 && style.materialRecipe != 1) continue;
			const std::uint32_t seed = style.materialSeed != 0 ? style.materialSeed
				: stageSettings.seed;
			const GuiField field = makeVoronoiCrackField(128u, 128u, 32u, seed);
			if (!field.isValid()) continue;
			std::copy_n(field.samples.begin(), 128u * 128u,
				b.crackData.begin() + role * 128u * 128u);
			hasCracks = true;
		}
		if (hasCracks)
			b.crackField.update(0, 6u * 128u * 128u * 4u, b.crackData.data());

		for (std::uint32_t role = 0; role < 6; ++role) {
			roleParity[role] = 0u;
			roleSaturation[role] = 1.0e9f;
			MergeParams params;
			params.size = glm::uvec4(extent, extent, 0u, 0u);
			const std::uint32_t offset = addParam(params);
			bindPipeline(p.fieldOps);
			bindBuffer(0, b.roleFields[role][1], 0, fieldSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.scratchField, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.roleFields[role][0], 0, fieldSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.params, offset, 32, Kld::StorageAccess::ReadOnly);
			dispatch2D(extent);
		}

		for (const IconLayerSpec& layer : stageSpec.layers) {
			if (!layer.field.isValid()) continue;
			const std::uint32_t role = static_cast<std::uint32_t>(layer.role);
			if (role >= 6) continue;
			if (plateOnly && role != 0u) continue;
			std::vector<glm::fvec4> packed = packIconSdfPayload(layer.field);
			if (packed.empty()) continue;
			if (b.payloadData.size() + packed.size() > b.payloadData.capacity())
				throw std::runtime_error("IconGpuRenderer: payload capacity exhausted");
			const std::size_t payloadOffsetTexels = b.payloadData.size();
			b.payloadData.insert(b.payloadData.end(), packed.begin(), packed.end());
			const std::uint32_t payloadOffsetBytes = static_cast<std::uint32_t>(
				payloadOffsetTexels * sizeof(glm::fvec4));
			const std::uint32_t payloadBytes = static_cast<std::uint32_t>(
				packed.size() * sizeof(glm::fvec4));
			b.payload.update(payloadOffsetBytes, payloadBytes,
				b.payloadData.data() + payloadOffsetTexels);
			IconGpuRasterParams raster = makeIconRasterParams(layer,
				layerToPixels(layer, layerCentre, layerHalf), layer.grow * layerHalf, extent,
				extent);
			raster.payloadOffset.x = static_cast<std::uint32_t>(payloadOffsetTexels);
			const std::uint32_t rasterOffset = addParam(raster);
			bindPipeline(p.raster);
			bindBuffer(0, b.payload, payloadOffsetBytes, payloadBytes,
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.params, rasterOffset, 96, Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.scratchField, 0, fieldSize(extent),
				Kld::StorageAccess::ReadWrite);
			dispatch2D(extent);

			MergeParams merge;
			merge.size = glm::uvec4(extent, extent, 1u, 0u);
			const std::uint32_t mergeOffset = addParam(merge);
			bindPipeline(p.fieldOps);
			bindBuffer(0, b.roleFields[role][roleParity[role]], 0, fieldSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.scratchField, 0, fieldSize(extent), Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.roleFields[role][1u - roleParity[role]], 0, fieldSize(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(3, b.params, mergeOffset, 32, Kld::StorageAccess::ReadOnly);
			dispatch2D(extent);
			roleParity[role] = 1u - roleParity[role];
			const float saturation = 0.5f * raster.parameters.z + raster.parameters.w;
			roleSaturation[role] = std::min(roleSaturation[role], saturation);
		}

		if (!plateOnly) {
			for (const std::uint32_t role : { 1u, 2u, 3u }) {
				MergeParams merge;
				merge.size = glm::uvec4(extent, extent, 2u, 0u);
				const std::uint32_t mergeOffset = addParam(merge);
				bindPipeline(p.fieldOps);
				bindBuffer(0, b.roleFields[role][roleParity[role]], 0, fieldSize(extent),
					Kld::StorageAccess::ReadOnly);
				bindBuffer(1, b.roleFields[5][roleParity[5]], 0, fieldSize(extent),
					Kld::StorageAccess::ReadOnly);
				bindBuffer(2, b.roleFields[role][1u - roleParity[role]], 0, fieldSize(extent),
					Kld::StorageAccess::ReadWrite);
				bindBuffer(3, b.params, mergeOffset, 32, Kld::StorageAccess::ReadOnly);
				dispatch2D(extent);
				roleParity[role] = 1u - roleParity[role];
			}
		}

		if (plateOnly) {
			prepareRole(extent, 0u, roleStyles[0]);
			return;
		}
		for (std::uint32_t role = 0; role < 5; ++role)
			prepareRole(extent, role, roleStyles[role]);
		if (!paintStages) return;

		std::uint32_t compositeIndex = 0u;
		clearComposite(extent, compositeIndex);
		const auto paintRole = [&](std::uint32_t role, bool paintPattern) {
			const IconLayerStyle& style = roleStyles[role];
			const bool materialFill = style.fill == IconFillMode::Material
				&& style.materialRecipe >= 0;
			if (materialFill) {
				const MaterialParams material = buildMaterialParams(style, stageSpec.palette,
					extent, role);
				const std::uint32_t materialOffset = addParam(material);
				bindPipeline(p.material);
				bindBuffer(0, b.roleFields[role][roleParity[role]], 0, fieldSize(extent),
					Kld::StorageAccess::ReadOnly);
				bindBuffer(1, b.crackField, 0, 6u * 128u * 128u * 4u,
					Kld::StorageAccess::ReadOnly);
				bindBuffer(2, b.params, materialOffset, 144, Kld::StorageAccess::ReadOnly);
				bindBuffer(3, b.materialSamples, 0, vec4Size(extent) * 2u,
					Kld::StorageAccess::ReadWrite);
				dispatch2D(extent);
			}
			const PaintParams paint = buildPaintParams(style, stageSettings, extent, materialFill,
				paintPattern);
			const std::uint32_t paintOffset = addParam(paint);
			bindPipeline(p.layerPaint);
			bindBuffer(0, b.roleFields[role][roleParity[role]], 0, fieldSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.roleDeep[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(2, b.roleNormals[role], 0, floatSize(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(3, b.materialSamples, 0, vec4Size(extent) * 2u,
				Kld::StorageAccess::ReadOnly);
			bindBuffer(4, b.composite[compositeIndex], 0, vec4Size(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(5, b.composite[1u - compositeIndex], 0, vec4Size(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(6, b.params, paintOffset, 320, Kld::StorageAccess::ReadOnly);
			bindBuffer(7, b.roleContext[role], 0, 32, Kld::StorageAccess::ReadOnly);
			dispatch2D(extent);
			compositeIndex = 1u - compositeIndex;
		};
		const auto silhouette = [&](std::initializer_list<std::uint32_t> roles) {
			clearPlane(extent, 0u, 0.0f);
			for (const std::uint32_t role : roles) {
				coverageFromField(extent, b.roleFields[role][roleParity[role]],
					roleStyles[role].outlineWidth, 0u, true);
			}
		};
		const glm::fvec3 shadowColour(0.08f, 0.03f, 0.14f);
		if (stageSettings.dropShadow && stageSettings.shadowStrength > 0.0f) {
			silhouette({ 0u, 1u, 2u, 3u });
			shiftPlane(extent, 0u, 1u, glm::fvec2(0.0f, stageSettings.shadowOffset
				* float(extent)));
			blurPlane(extent, 1u, 2u, stageSettings.shadowBlur * float(extent));
			compositeConstant(extent, 1u, 1u, false, shadowColour,
				stageSettings.shadowStrength, 0u, compositeIndex);
		}
		const bool paintedPlate = roleStyled[0];
		if (paintedPlate)
			paintRole(0u, true);
		if (paintedPlate && stageSettings.dropShadow && stageSettings.shadowStrength > 0.0f) {
			silhouette({ 1u, 2u, 3u });
			coverageFromField(extent, b.roleFields[0][roleParity[0]], 0.0f, 1u, false);
			shiftPlane(extent, 0u, 2u, glm::fvec2(stageSettings.shadowOffset * float(extent) * 0.4f,
				stageSettings.shadowOffset * float(extent) * 0.9f));
			blurPlane(extent, 2u, 3u, stageSettings.shadowBlur * float(extent) * 0.8f);
			compositeConstant(extent, 2u, 1u, true, shadowColour,
				std::min(1.0f, stageSettings.shadowStrength * 1.2f), 0u, compositeIndex);
		}
		for (std::uint32_t role = 1u; role < 5u; ++role) {
			if (roleStyled[role]) paintRole(role, false);
		}
		if (stageSettings.glowWidth > 0.0f && stageSettings.glowStrength > 0.0f) {
			silhouette({ 0u, 1u, 2u, 3u });
			blurPlane(extent, 0u, 1u, stageSettings.glowWidth * float(extent));
			compositeConstant(extent, 0u, 0u, false, stageSpec.palette.glow,
				stageSettings.glowStrength * 0.5f, 1u, compositeIndex);
		}
		if (resolveMode == 1) {
			const glm::uvec4 size(extent, extent, 0u, 0u);
			const std::uint32_t sizeOffset = addParam(size);
			bindPipeline(p.resolve);
			bindBuffer(0, b.composite[compositeIndex], 0, vec4Size(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.params, sizeOffset, 16, Kld::StorageAccess::ReadOnly);
			b.outputImage.bindStorage(2, 0, 0, Kld::StorageAccess::ReadWrite);
			dispatch2D(extent);
		} else if (resolveMode == 2) {
			const glm::uvec4 size(extent, extent, 0u, 0u);
			const std::uint32_t sizeOffset = addParam(size);
			bindPipeline(p.resolveLinear);
			bindBuffer(0, b.composite[compositeIndex], 0, vec4Size(extent),
				Kld::StorageAccess::ReadOnly);
			bindBuffer(1, b.emblemBuffer, 0, vec4Size(extent),
				Kld::StorageAccess::ReadWrite);
			bindBuffer(2, b.params, sizeOffset, 16, Kld::StorageAccess::ReadOnly);
			dispatch2D(extent);
		}
	};

	if (settings.style != IconStyle::Cube) {
		const float half = 0.5f * float(outputExtent) * (1.0f - 2.0f * settings.margin);
		recordStage(spec, settings, outputExtent, false, true, 1,
			glm::fvec2(0.5f * float(outputExtent)), half);
		return;
	}

	const std::uint32_t faceSide = std::min<std::uint32_t>(
		std::max<std::uint32_t>(32u, settings.faceResolution), capacity_);
	const std::uint32_t smallSide = std::max<std::uint32_t>(16u, faceSide / 2u);
	IconRenderSettings emblemSettings = settings;
	emblemSettings.style = IconStyle::Glyph;
	emblemSettings.size = faceSide;
	emblemSettings.margin = 0.02f;
	emblemSettings.dropShadow = false;
	emblemSettings.glowWidth = 0.14f;
	emblemSettings.glowStrength = 1.0f;
	const IconLayerStyle glowStyle = iconLayerStyle(IconLayerRole::Glyph, spec.palette,
		emblemSettings);
	IconSpec emblemSpec;
	emblemSpec.palette = spec.palette;
	for (const IconLayerSpec& layer : spec.layers) {
		if (layer.role == IconLayerRole::Plate) continue;
		IconLayerSpec copy = layer;
		if (copy.role != IconLayerRole::Cut) {
			copy.role = IconLayerRole::Glyph;
			copy.style = layer.style.fill == IconFillMode::Material ? layer.style : glowStyle;
		}
		emblemSpec.layers.push_back(copy);
	}
	if (!emblemSpec.layers.empty()) {
		const float half = 0.5f * float(faceSide) * (1.0f - 2.0f * emblemSettings.margin);
		recordStage(emblemSpec, emblemSettings, faceSide, false, true, 2,
			glm::fvec2(0.5f * float(faceSide)), half);
	} else {
		const glm::uvec4 size(faceSide, faceSide, 0u, 0u);
		const std::uint32_t sizeOffset = addParam(size);
		bindPipeline(p.clearComposite);
		bindBuffer(0, b.emblemBuffer, 0, vec4Size(faceSide), Kld::StorageAccess::ReadWrite);
		bindBuffer(1, b.params, sizeOffset, 16, Kld::StorageAccess::ReadOnly);
		dispatch2D(faceSide);
	}

	const auto recordFace = [&](const Buffer& dest, std::uint32_t side, std::uint32_t seed,
			std::uint32_t kind) {
		CubeFaceParams params;
		params.size = glm::uvec4(side, seed, kind, 0u);
		params.stoneDark = glm::fvec4(spec.palette.stoneDark, 0.0f);
		params.stoneLight = glm::fvec4(spec.palette.stoneLight, 0.0f);
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeFace);
		bindBuffer(0, dest, 0, faceSize(side), Kld::StorageAccess::ReadWrite);
		bindBuffer(1, b.params, offset, 48, Kld::StorageAccess::ReadOnly);
		dispatch2D(side);
	};
	recordFace(b.frontFace[0], faceSide, settings.seed, 0u);
	recordFace(b.topFace, smallSide, settings.seed * 7u + 3u, 1u);
	recordFace(b.flankFace, smallSide, settings.seed * 13u + 5u, 2u);

	const float px = float(faceSide) / 256.0f;
	const float dishHalf = 0.5f * float(faceSide) * settings.cubeContentScale;
	recordStage(spec, settings, faceSide, true, false, 0,
		glm::fvec2(0.5f * float(faceSide)), dishHalf);
	coverageFromField(faceSide, b.roleFields[0][roleParity[0]], 0.0f, 0u, false);
	shiftPlane(faceSide, 0u, 1u, glm::fvec2(0.0f));
	blurPlane(faceSide, 1u, 2u, 1.6f * px);
	{
		CubeDishParams params;
		params.size = glm::uvec4(faceSide, faceSide, faceSide, 0u);
		params.paletteDish = glm::fvec4(spec.palette.dish, 0.0f);
		params.params = glm::fvec4(px, float(faceSide), 0.0f, 0.0f);
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeDish);
		bindBuffer(0, b.frontFace[0], 0, faceSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[0], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.planes[1], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(3, b.roleDeep[0], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(4, b.frontFace[1], 0, faceSize(faceSide), Kld::StorageAccess::ReadWrite);
		bindBuffer(5, b.params, offset, 48, Kld::StorageAccess::ReadOnly);
		dispatch2D(faceSide);
	}
	std::uint32_t frontIndex = 1u;
	{
		CubeDishParams params;
		params.size = glm::uvec4(faceSide, faceSide, faceSide, 0u);
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeEmblem);
		bindBuffer(0, b.frontFace[frontIndex], 0, faceSize(faceSide),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.emblemBuffer, 0, vec4Size(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.frontFace[1u - frontIndex], 0, faceSize(faceSide),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(3, b.planes[0], 0, floatSize(faceSide), Kld::StorageAccess::ReadWrite);
		bindBuffer(4, b.params, offset, 48, Kld::StorageAccess::ReadOnly);
		dispatch2D(faceSide);
	}
	frontIndex = 1u - frontIndex;
	shiftPlane(faceSide, 0u, 1u, glm::fvec2(0.0f));
	blurPlane(faceSide, 1u, 2u, 6.0f * px);
	shiftPlane(faceSide, 0u, 2u, glm::fvec2(0.0f));
	blurPlane(faceSide, 2u, 3u, 2.0f * px);
	{
		CubeDishParams params;
		params.size = glm::uvec4(faceSide, faceSide, faceSide, 0u);
		params.paletteDish = glm::fvec4(spec.palette.glow, 0.0f);
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeEmblemGlow);
		bindBuffer(0, b.frontFace[frontIndex], 0, faceSize(faceSide),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[0], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.planes[1], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(3, b.planes[2], 0, floatSize(faceSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(4, b.frontFace[1u - frontIndex], 0, faceSize(faceSide),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(5, b.params, offset, 48, Kld::StorageAccess::ReadOnly);
		dispatch2D(faceSide);
	}
	frontIndex = 1u - frontIndex;

	const auto rotateX = [](float angle) {
		const float c = std::cos(angle);
		const float s = std::sin(angle);
		glm::mat3 m(1.0f);
		m[1][1] = c;
		m[1][2] = s;
		m[2][1] = -s;
		m[2][2] = c;
		return m;
	};
	const auto rotateY = [](float angle) {
		const float c = std::cos(angle);
		const float s = std::sin(angle);
		glm::mat3 m(1.0f);
		m[0][0] = c;
		m[0][2] = -s;
		m[2][0] = s;
		m[2][2] = c;
		return m;
	};
	const glm::mat3 rotation = rotateX(glm::radians(settings.cubePitchDegrees))
		* rotateY(glm::radians(settings.cubeYawDegrees));
	const glm::mat3 inverse = glm::transpose(rotation);
	float minX = 1.0e9f;
	float maxX = -1.0e9f;
	float minY = 1.0e9f;
	float maxY = -1.0e9f;
	for (int corner = 0; corner < 8; ++corner) {
		const glm::vec3 point = rotation * glm::vec3((corner & 1) ? 1.0f : -1.0f,
			(corner & 2) ? 1.0f : -1.0f, (corner & 4) ? 1.0f : -1.0f);
		minX = std::min(minX, point.x);
		maxX = std::max(maxX, point.x);
		minY = std::min(minY, point.y);
		maxY = std::max(maxY, point.y);
	}
	const float scale = settings.cubeFill * float(outputExtent)
		/ std::max(maxX - minX, maxY - minY);
	const float centreX = 0.5f * (minX + maxX);
	const float centreY = 0.5f * (minY + maxY);
	const glm::fvec3 light = glm::normalize(glm::fvec3(-0.45f, 0.78f, 0.55f));
	const glm::fvec3 half = glm::normalize(light + glm::fvec3(0.0f, 0.0f, 1.0f));
	const glm::fvec3 direction = inverse * glm::vec3(0.0f, 0.0f, -1.0f);
	{
		CubeRaycastParams params;
		params.sizes = glm::uvec4(outputExtent, faceSide, smallSide,
			std::max(1u, settings.supersample));
		params.rotation0 = glm::fvec4(rotation[0], 0.0f);
		params.rotation1 = glm::fvec4(rotation[1], 0.0f);
		params.rotation2 = glm::fvec4(rotation[2], 0.0f);
		params.inverse0 = glm::fvec4(inverse[0], 0.0f);
		params.inverse1 = glm::fvec4(inverse[1], 0.0f);
		params.inverse2 = glm::fvec4(inverse[2], 0.0f);
		params.camera = glm::fvec4(scale, centreX, centreY, 0.0f);
		params.light = glm::fvec4(light, settings.cubeBevel);
		params.halfVector = glm::fvec4(half, settings.cubeGlowStrength);
		params.direction = glm::fvec4(direction, settings.cubeShadowStrength);
		params.paletteGlow = glm::fvec4(spec.palette.glow, 0.0f);
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeRaycast);
		bindBuffer(0, b.frontFace[frontIndex], 0, faceSize(faceSide),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.topFace, 0, faceSize(smallSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.flankFace, 0, faceSize(smallSide), Kld::StorageAccess::ReadOnly);
		bindBuffer(3, b.params, offset, 192, Kld::StorageAccess::ReadOnly);
		bindBuffer(4, b.cubeResult, 0, vec4Size(outputExtent),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(5, b.planes[0], 0, floatSize(outputExtent),
			Kld::StorageAccess::ReadWrite);
		dispatch2D(outputExtent);
	}
	std::uint32_t compositeIndex = 0u;
	clearComposite(outputExtent, compositeIndex);
	const glm::fvec3 shadowColour(0.08f, 0.03f, 0.14f);
	shiftPlane(outputExtent, 0u, 1u, glm::fvec2(0.010f * float(outputExtent),
		0.035f * float(outputExtent)));
	blurPlane(outputExtent, 1u, 2u, 0.028f * float(outputExtent));
	compositeConstant(outputExtent, 1u, 1u, false, shadowColour,
		settings.cubeShadowStrength, 0u, compositeIndex);
	shiftPlane(outputExtent, 0u, 1u, glm::fvec2(0.0f));
	blurPlane(outputExtent, 1u, 2u, settings.cubeGlowRadius * float(outputExtent));
	shiftPlane(outputExtent, 0u, 2u, glm::fvec2(0.0f));
	blurPlane(outputExtent, 2u, 3u, settings.cubeGlowRadius * float(outputExtent) * 0.4f);
	{
		CubeDishParams params;
		params.size = glm::uvec4(outputExtent, outputExtent, outputExtent, 0u);
		params.params.y = settings.cubeGlowStrength;
		const std::uint32_t offset = addParam(params);
		bindPipeline(p.cubeHalo);
		bindBuffer(0, b.planes[1], 0, floatSize(outputExtent), Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.planes[2], 0, floatSize(outputExtent), Kld::StorageAccess::ReadOnly);
		bindBuffer(2, b.planes[3], 0, floatSize(outputExtent),
			Kld::StorageAccess::ReadWrite);
		bindBuffer(3, b.params, offset, 48, Kld::StorageAccess::ReadOnly);
		dispatch2D(outputExtent);
	}
	compositeConstant(outputExtent, 3u, 3u, false, spec.palette.glow, 1.0f, 1u,
		compositeIndex);
	compositeFromColor(outputExtent, b.cubeResult, compositeIndex);
	{
		const glm::uvec4 size(outputExtent, outputExtent, 0u, 0u);
		const std::uint32_t sizeOffset = addParam(size);
		bindPipeline(p.resolve);
		bindBuffer(0, b.composite[compositeIndex], 0, vec4Size(outputExtent),
			Kld::StorageAccess::ReadOnly);
		bindBuffer(1, b.params, sizeOffset, 16, Kld::StorageAccess::ReadOnly);
		b.outputImage.bindStorage(2, 0, 0, Kld::StorageAccess::ReadWrite);
		dispatch2D(outputExtent);
	}
}

} // namespace Procedural
} // namespace Lotte

