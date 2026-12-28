#include <Lotte/Material/LteMaterialModel.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <array>
#include <cctype>
#include <utility>

namespace Lotte {
namespace Material {

namespace {

/**
 * @brief One (name, value) pair of an enum's name table.
 * @tparam Enum Enum the table describes.
 */
template <typename Enum>
struct NameEntry {
	/// @brief Spelling a file uses.
	std::string_view name;
	/// @brief Value that spelling denotes.
	Enum value;
};

/**
 * @brief Looks a value up in a name table.
 * @tparam Enum Enum type.
 * @tparam Size Number of table entries.
 * @param table Name table to search.
 * @param value Value to name.
 * @param unknown Spelling to return when @p value is not in @p table.
 * @return The first spelling with that value.
 */
template <typename Enum, std::size_t Size>
std::string_view nameFrom(const std::array<NameEntry<Enum>, Size>& table, Enum value,
						  std::string_view unknown) noexcept
{
	for (const NameEntry<Enum>& entry : table) {
		if (entry.value == value)
			return entry.name;
	}
	return unknown;
}

/**
 * @brief Looks a spelling up in a name table.
 * @tparam Enum Enum type.
 * @tparam Size Number of table entries.
 * @param table Name table to search.
 * @param name Spelling to find.
 * @param value Receives the value on success.
 * @return True when @p name is in @p table.
 */
template <typename Enum, std::size_t Size>
bool valueFrom(const std::array<NameEntry<Enum>, Size>& table, std::string_view name,
			   Enum& value) noexcept
{
	for (const NameEntry<Enum>& entry : table) {
		if (Elv::Util::equalsIgnoreCaseAscii(entry.name, name)) {
			value = entry.value;
			return true;
		}
	}
	return false;
}

// --- the tables -------------------------------------------------------------------------

constexpr std::array<NameEntry<SurfaceFlag>, 32> kSurfaceFlags { {
	{ "noDraw", SurfaceFlag::NoDraw },
	{ "noMarks", SurfaceFlag::NoMarks },
	{ "castShadow", SurfaceFlag::CastShadow },
	{ "noLightMap", SurfaceFlag::NoLightMap },
	{ "noDynamicLight", SurfaceFlag::NoDynamicLight },
	{ "noLighting", SurfaceFlag::NoLighting },
	{ "trans", SurfaceFlag::Trans },
	{ "sky", SurfaceFlag::Sky },
	{ "flesh", SurfaceFlag::Flesh },
	{ "metal", SurfaceFlag::Metal },
	{ "wood", SurfaceFlag::Wood },
	{ "stone", SurfaceFlag::Stone },
	{ "water", SurfaceFlag::Water },
	{ "lava", SurfaceFlag::Lava },
	{ "slime", SurfaceFlag::Slime },
	{ "portal", SurfaceFlag::Portal },
	{ "mirror", SurfaceFlag::Mirror },
	{ "playerClip", SurfaceFlag::PlayerClip },
	{ "monsterClip", SurfaceFlag::MonsterClip },
	{ "clusterPortal", SurfaceFlag::ClusterPortal },
	{ "detail", SurfaceFlag::Detail },
	{ "noDamage", SurfaceFlag::NoDamage },
	{ "noDrop", SurfaceFlag::NoDrop },
	{ "noImpact", SurfaceFlag::NoImpact },
	{ "noSteps", SurfaceFlag::NoSteps },
	{ "slick", SurfaceFlag::Slick },
	{ "nonSolid", SurfaceFlag::NonSolid },
	{ "fog", SurfaceFlag::Fog },
	{ "noFog", SurfaceFlag::NoFog },
	{ "lightFilter", SurfaceFlag::LightFilter },
	{ "hint", SurfaceFlag::Hint },
	{ "autoSprite", SurfaceFlag::AutoSpriteFlag }
} };

constexpr std::array<NameEntry<AlphaMode>, 3> kAlphaModes { {
	{ "opaque", AlphaMode::Opaque },
	{ "mask", AlphaMode::Mask },
	{ "blend", AlphaMode::Blend }
} };

constexpr std::array<NameEntry<MaterialFeature>, 14> kMaterialFeatures { {
	{ "clearcoat", MaterialFeature::Clearcoat },
	{ "sheen", MaterialFeature::Sheen },
	{ "transmission", MaterialFeature::Transmission },
	{ "volume", MaterialFeature::Volume },
	{ "iridescence", MaterialFeature::Iridescence },
	{ "anisotropy", MaterialFeature::Anisotropy },
	{ "dispersion", MaterialFeature::Dispersion },
	{ "specular", MaterialFeature::Specular },
	{ "ior", MaterialFeature::Ior },
	{ "scatter", MaterialFeature::Scatter },
	{ "detail", MaterialFeature::Detail },
	{ "refractionCubemap", MaterialFeature::RefractionCubemap },
	{ "refractionThin", MaterialFeature::RefractionThin },
	{ "detailNormal", MaterialFeature::DetailNormal }
} };

constexpr std::array<NameEntry<RefractionMode>, 2> kRefractionModes { {
	{ "screenspace", RefractionMode::ScreenSpace },
	{ "cubemap", RefractionMode::Cubemap }
} };

constexpr std::array<NameEntry<RefractionType>, 2> kRefractionTypes { {
	{ "solid", RefractionType::Solid },
	{ "thin", RefractionType::Thin }
} };

constexpr std::array<NameEntry<TextureSlot>, 29> kTextureSlots { {
	{ "baseColour", TextureSlot::BaseColour },
	{ "metallicRoughness", TextureSlot::MetallicRoughness },
	{ "normal", TextureSlot::Normal },
	{ "occlusion", TextureSlot::Occlusion },
	{ "emissive", TextureSlot::Emissive },
	{ "heightMap", TextureSlot::HeightMap },
	{ "clearcoat", TextureSlot::Clearcoat },
	{ "clearcoatRoughness", TextureSlot::ClearcoatRoughness },
	{ "clearcoatNormal", TextureSlot::ClearcoatNormal },
	{ "sheenColour", TextureSlot::SheenColour },
	{ "sheenRoughness", TextureSlot::SheenRoughness },
	{ "transmission", TextureSlot::Transmission },
	{ "thickness", TextureSlot::Thickness },
	{ "iridescence", TextureSlot::Iridescence },
	{ "iridescenceThickness", TextureSlot::IridescenceThickness },
	{ "anisotropy", TextureSlot::Anisotropy },
	{ "specular", TextureSlot::Specular },
	{ "specularColour", TextureSlot::SpecularColour },
	{ "multiscatterColour", TextureSlot::MultiscatterColour },
	{ "detail", TextureSlot::Detail },
	{ "ambient", TextureSlot::Ambient },
	{ "shininess", TextureSlot::Shininess },
	{ "opacity", TextureSlot::Opacity },
	{ "displacement", TextureSlot::Displacement },
	{ "lightmap", TextureSlot::Lightmap },
	{ "reflection", TextureSlot::Reflection },
	{ "unknown", TextureSlot::Unknown },
	{ "macro", TextureSlot::Macro },
	{ "detailNormal", TextureSlot::DetailNormal }
} };

constexpr std::array<std::string_view, 29> kTextureSlotContracts { {
	"RGBA sRGB base colour (R,G,B colour, A opacity)",
	"G roughness, B metallic (R/A unused)",
	"RGB tangent-space normal",
	"R occlusion",
	"RGB sRGB emissive",
	"R height field",
	"R clearcoat intensity",
	"G clearcoat roughness",
	"RGB clearcoat tangent-space normal, scaled by the binding factor",
	"RGB sRGB sheen colour",
	"A sheen roughness",
	"R transmission fraction",
	"G thickness",
	"R iridescence factor",
	"G iridescence thickness in [0, 1] across the specified range",
	"RG anisotropy direction in [-1, 1], B strength",
	"A specular factor",
	"RGB sRGB specular colour",
	"RGB sRGB scattered transmission colour",
	"RGB linear multiplier over the base colour (white is identity)",
	"RGB ambient colour (legacy)",
	"R glossiness / Phong specular exponent (legacy)",
	"A opacity (legacy)",
	"R displacement height (legacy)",
	"RGB lightmap (legacy)",
	"RGB reflection colour (legacy)",
	"Unspecified texture stack (legacy)"
,
	"RGB macro variation multiplier (white identity)",
	"RGB tangent-space detail normal, blended into the base normal (0.5, 0.5, 1 is flat)"
} };

constexpr std::array<NameEntry<ShadingModel>, 12> kShadingModels { {
	{ "flat", ShadingModel::Flat },
	{ "gouraud", ShadingModel::Gouraud },
	{ "phong", ShadingModel::Phong },
	{ "blinn", ShadingModel::Blinn },
	{ "toon", ShadingModel::Toon },
	{ "orenNayar", ShadingModel::OrenNayar },
	{ "minnaert", ShadingModel::Minnaert },
	{ "cookTorrance", ShadingModel::CookTorrance },
	{ "unlit", ShadingModel::Unlit },
	{ "fresnel", ShadingModel::Fresnel },
	{ "pbr", ShadingModel::Pbr },
	{ "custom", ShadingModel::Custom }
} };

constexpr std::array<NameEntry<TextureOp>, 6> kTextureOps { {
	{ "multiply", TextureOp::Multiply },
	{ "add", TextureOp::Add },
	{ "subtract", TextureOp::Subtract },
	{ "divide", TextureOp::Divide },
	{ "smoothAdd", TextureOp::SmoothAdd },
	{ "signedAdd", TextureOp::SignedAdd }
} };

constexpr std::array<NameEntry<TextureMapping>, 6> kTextureMappings { {
	{ "uv", TextureMapping::Uv },
	{ "sphere", TextureMapping::Sphere },
	{ "cylinder", TextureMapping::Cylinder },
	{ "box", TextureMapping::Box },
	{ "plane", TextureMapping::Plane },
	{ "other", TextureMapping::Other }
} };

constexpr std::array<NameEntry<TextureFlag>, 3> kTextureFlags { {
	{ "invert", TextureFlag::Invert },
	{ "useAlpha", TextureFlag::UseAlpha },
	{ "ignoreAlpha", TextureFlag::IgnoreAlpha }
} };

constexpr std::array<NameEntry<RenderQueue>, 6> kRenderQueues { {
	{ "opaque", RenderQueue::Opaque },
	{ "alphaTest", RenderQueue::AlphaTest },
	{ "transparent", RenderQueue::Transparent },
	{ "overlay", RenderQueue::Overlay },
	{ "banner", RenderQueue::Overlay },
	{ "portal", RenderQueue::Overlay }
} };

constexpr std::array<NameEntry<BlendPreset>, 8> kBlendPresets { {
	{ "opaque", BlendPreset::Opaque },
	{ "alpha", BlendPreset::Alpha },
	{ "blend", BlendPreset::Alpha },
	{ "premultipliedAlpha", BlendPreset::PremultipliedAlpha },
	{ "additive", BlendPreset::Additive },
	{ "multiply", BlendPreset::Multiply },
	{ "filter", BlendPreset::Filter },
	{ "inverseDestinationAlpha", BlendPreset::InverseDestinationAlpha }
} };

constexpr std::array<NameEntry<Kld::BlendFactor>, 10> kBlendFactors { {
	{ "zero", Kld::BlendFactor::Zero },
	{ "one", Kld::BlendFactor::One },
	{ "srcColour", Kld::BlendFactor::SrcColor },
	{ "oneMinusSrcColour", Kld::BlendFactor::OneMinusSrcColor },
	{ "dstColour", Kld::BlendFactor::DstColor },
	{ "oneMinusDstColour", Kld::BlendFactor::OneMinusDstColor },
	{ "srcAlpha", Kld::BlendFactor::SrcAlpha },
	{ "oneMinusSrcAlpha", Kld::BlendFactor::OneMinusSrcAlpha },
	{ "dstAlpha", Kld::BlendFactor::DstAlpha },
	{ "oneMinusDstAlpha", Kld::BlendFactor::OneMinusDstAlpha }
} };

constexpr std::array<NameEntry<Kld::BlendOp>, 5> kBlendOps { {
	{ "add", Kld::BlendOp::Add },
	{ "subtract", Kld::BlendOp::Subtract },
	{ "reverseSubtract", Kld::BlendOp::ReverseSubtract },
	{ "min", Kld::BlendOp::Min },
	{ "max", Kld::BlendOp::Max }
} };

constexpr std::array<NameEntry<Kld::CompareOp>, 9> kCompareOps { {
	{ "never", Kld::CompareOp::Never },
	{ "less", Kld::CompareOp::Less },
	{ "equal", Kld::CompareOp::Equal },
	{ "lessOrEqual", Kld::CompareOp::LessOrEqual },
	{ "greater", Kld::CompareOp::Greater },
	{ "notEqual", Kld::CompareOp::NotEqual },
	{ "greaterOrEqual", Kld::CompareOp::GreaterOrEqual },
	{ "always", Kld::CompareOp::AlwaysPass },
	{ "alwaysPass", Kld::CompareOp::AlwaysPass }
} };

constexpr std::array<NameEntry<Kld::CullMode>, 4> kCullModes { {
	{ "none", Kld::CullMode::NoCulling },
	{ "front", Kld::CullMode::Front },
	{ "back", Kld::CullMode::Back },
	{ "both", Kld::CullMode::FrontAndBack }
} };

constexpr std::array<NameEntry<Kld::SamplerWrapping>, 4> kWrapModes { {
	{ "repeat", Kld::SamplerWrapping::REPEAT },
	{ "clamp", Kld::SamplerWrapping::CLAMP_TO_EDGE },
	{ "border", Kld::SamplerWrapping::CLAMP_TO_BORDER },
	{ "mirror", Kld::SamplerWrapping::MIRRORED_REPEAT }
} };

constexpr std::array<NameEntry<Kld::SamplerFiltering>, 6> kFilters { {
	{ "nearest", Kld::SamplerFiltering::NEAREST },
	{ "bilinear", Kld::SamplerFiltering::LINEAR },
	{ "linear", Kld::SamplerFiltering::LINEAR },
	{ "nearestMipmapNearest", Kld::SamplerFiltering::NEAREST_MIPMAP_NEAREST },
	{ "bilinearMipmapNearest", Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST },
	{ "trilinear", Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR }
} };

constexpr std::array<NameEntry<UvSource>, 3> kUvSources { {
	{ "base", UvSource::Base },
	{ "lightmap", UvSource::Lightmap },
	{ "environment", UvSource::Environment }
} };

constexpr std::array<NameEntry<UvModifierKind>, 5> kUvModifiers { {
	{ "scroll", UvModifierKind::Scroll },
	{ "scale", UvModifierKind::Scale },
	{ "rotate", UvModifierKind::Rotate },
	{ "stretch", UvModifierKind::Stretch },
	{ "turbulent", UvModifierKind::Turbulent }
} };

constexpr std::array<NameEntry<ColourSource>, 4> kColourSources { {
	{ "identity", ColourSource::Identity },
	{ "vertex", ColourSource::Vertex },
	{ "exact", ColourSource::Exact },
	{ "wave", ColourSource::Wave }
} };

constexpr std::array<NameEntry<AlphaSource>, 4> kAlphaSources { {
	{ "identity", AlphaSource::Identity },
	{ "vertex", AlphaSource::Vertex },
	{ "constant", AlphaSource::Constant },
	{ "wave", AlphaSource::Wave }
} };

constexpr std::array<NameEntry<DeformKind>, 5> kDeformKinds { {
	{ "wave", DeformKind::Wave },
	{ "normal", DeformKind::Normal },
	{ "bulge", DeformKind::Bulge },
	{ "move", DeformKind::Move },
	{ "autoSprite", DeformKind::AutoSprite }
} };

constexpr std::array<NameEntry<Euph::Util::Noise::Waveform>, 5> kWaveforms { {
	{ "sine", Euph::Util::Noise::Waveform::Sine },
	{ "sin", Euph::Util::Noise::Waveform::Sine },
	{ "triangle", Euph::Util::Noise::Waveform::Triangle },
	{ "sawtooth", Euph::Util::Noise::Waveform::Sawtooth },
	{ "square", Euph::Util::Noise::Waveform::Square }
} };

/// @brief Spelling returned for a value that is not a known enumerator.
constexpr std::string_view kUnknown = "unknown";

} // namespace

float WaveformSpec::sample(float time) const noexcept
{
	const float phaseInTurns = phase + frequency * time;
	return base + amplitude * Euph::Util::Noise::waveform(kind, phaseInTurns);
}

const TextureBinding& textureAt(const MaterialDescription& material, TextureSlot slot)
{
	return material.textures[static_cast<std::size_t>(slot)];
}

const SamplerDescription& samplerFor(const MaterialDescription& material,
									 const TextureBinding& binding)
{
	if (binding.sampler)
		return *binding.sampler;
	if (material.samplerOverride)
		return *material.samplerOverride;
	return defaultSampler;
}

const SamplerDescription& samplerFor(const MaterialDescription& material, TextureSlot slot)
{
	return samplerFor(material, textureAt(material, slot));
}

RenderState resolveRenderState(AlphaMode mode, bool doubleSided, float alphaCutoff,
		bool alphaToCoverage)
{
	RenderState state;
	state.cull = doubleSided ? Kld::CullMode::NoCulling : Kld::CullMode::Back;
	state.depth.testEnabled = true;
	state.depth.writeEnabled = true;
	state.depth.compare = Kld::CompareOp::LessOrEqual;

	switch (mode) {
	case AlphaMode::Opaque:
		break;
	case AlphaMode::Mask:
		state.alphaTest.enabled = true;
		state.alphaTest.compare = Kld::CompareOp::GreaterOrEqual;
		state.alphaTest.reference = alphaCutoff;
		// Alpha-to-coverage is the masked material's other answer to the cut-out: the coverage goes
		// to the hardware instead of a discard (`BlendState::alphaToCoverage`).
		state.blend.alphaToCoverage = alphaToCoverage;
		state.queue = RenderQueue::AlphaTest;
		break;
	case AlphaMode::Blend:
		state.blend = blendStateFor(BlendPreset::Alpha);
		state.depth.writeEnabled = false;
		state.queue = RenderQueue::Transparent;
		break;
	}
	return state;
}

BlendState blendStateFor(BlendPreset preset)
{
	BlendState state;
	switch (preset) {
	case BlendPreset::Opaque:
		break;
	case BlendPreset::Alpha:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::SrcAlpha;
		state.dstColour = Kld::BlendFactor::OneMinusSrcAlpha;
		state.srcAlpha = Kld::BlendFactor::SrcAlpha;
		state.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
		break;
	case BlendPreset::PremultipliedAlpha:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::One;
		state.dstColour = Kld::BlendFactor::OneMinusSrcAlpha;
		state.srcAlpha = Kld::BlendFactor::One;
		state.dstAlpha = Kld::BlendFactor::OneMinusSrcAlpha;
		break;
	case BlendPreset::Additive:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::One;
		state.dstColour = Kld::BlendFactor::One;
		state.srcAlpha = Kld::BlendFactor::One;
		state.dstAlpha = Kld::BlendFactor::One;
		break;
	case BlendPreset::Multiply:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::Zero;
		state.dstColour = Kld::BlendFactor::SrcColor;
		state.srcAlpha = Kld::BlendFactor::Zero;
		state.dstAlpha = Kld::BlendFactor::SrcAlpha;
		break;
	case BlendPreset::Filter:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::DstColor;
		state.dstColour = Kld::BlendFactor::Zero;
		state.srcAlpha = Kld::BlendFactor::DstAlpha;
		state.dstAlpha = Kld::BlendFactor::Zero;
		break;
	case BlendPreset::InverseDestinationAlpha:
		state.enabled = true;
		state.srcColour = Kld::BlendFactor::OneMinusDstAlpha;
		state.dstColour = Kld::BlendFactor::DstAlpha;
		state.srcAlpha = Kld::BlendFactor::OneMinusDstAlpha;
		state.dstAlpha = Kld::BlendFactor::DstAlpha;
		break;
	}
	return state;
}

std::string_view surfaceFlagName(SurfaceFlag flag)
{
	return nameFrom(kSurfaceFlags, flag, kUnknown);
}

bool parseSurfaceFlag(std::string_view name, SurfaceFlag& flag)
{
	return valueFrom(kSurfaceFlags, name, flag);
}

std::span<const SurfaceFlag> allSurfaceFlags()
{
	static const std::array<SurfaceFlag, kSurfaceFlags.size()> flags = [] {
		std::array<SurfaceFlag, kSurfaceFlags.size()> values {};
		for (std::size_t index = 0; index < kSurfaceFlags.size(); ++index)
			values[index] = kSurfaceFlags[index].value;
		return values;
	}();
	return flags;
}


std::string_view alphaModeName(AlphaMode mode)
{
	return nameFrom(kAlphaModes, mode, kUnknown);
}

bool parseAlphaMode(std::string_view name, AlphaMode& mode)
{
	return valueFrom(kAlphaModes, name, mode);
}

std::string_view materialFeatureName(MaterialFeature feature)
{
	return nameFrom(kMaterialFeatures, feature, kUnknown);
}

std::string_view textureSlotName(TextureSlot slot)
{
	return nameFrom(kTextureSlots, slot, kUnknown);
}

bool parseTextureSlot(std::string_view name, TextureSlot& slot)
{
	return valueFrom(kTextureSlots, name, slot);
}

std::string_view shadingModelName(ShadingModel model)
{
	return nameFrom(kShadingModels, model, kUnknown);
}

bool parseShadingModel(std::string_view name, ShadingModel& model)
{
	return valueFrom(kShadingModels, name, model);
}

std::string_view refractionModeName(RefractionMode mode)
{
	return nameFrom(kRefractionModes, mode, kUnknown);
}

bool parseRefractionMode(std::string_view name, RefractionMode& mode)
{
	return valueFrom(kRefractionModes, name, mode);
}

std::string_view refractionTypeName(RefractionType type)
{
	return nameFrom(kRefractionTypes, type, kUnknown);
}

bool parseRefractionType(std::string_view name, RefractionType& type)
{
	return valueFrom(kRefractionTypes, name, type);
}

std::string_view textureOpName(TextureOp op)
{
	return nameFrom(kTextureOps, op, kUnknown);
}

bool parseTextureOp(std::string_view name, TextureOp& op)
{
	return valueFrom(kTextureOps, name, op);
}

std::string_view textureMappingName(TextureMapping mapping)
{
	return nameFrom(kTextureMappings, mapping, kUnknown);
}

bool parseTextureMapping(std::string_view name, TextureMapping& mapping)
{
	return valueFrom(kTextureMappings, name, mapping);
}

std::string_view textureFlagName(TextureFlag flag)
{
	return nameFrom(kTextureFlags, flag, kUnknown);
}

bool parseTextureFlag(std::string_view name, TextureFlag& flag)
{
	return valueFrom(kTextureFlags, name, flag);
}

std::string_view textureSlotChannelContract(TextureSlot slot)
{
	const auto index = static_cast<std::size_t>(slot);
	return index < kTextureSlotContracts.size() ? kTextureSlotContracts[index]
											   : std::string_view("unknown");
}

bool parseMaterialFeature(std::string_view name, MaterialFeature& feature)
{
	return valueFrom(kMaterialFeatures, name, feature);
}

std::string_view renderQueueName(RenderQueue queue)
{
	return nameFrom(kRenderQueues, queue, kUnknown);
}

bool parseRenderQueue(std::string_view name, RenderQueue& queue)
{
	return valueFrom(kRenderQueues, name, queue);
}

std::string_view blendPresetName(BlendPreset preset)
{
	return nameFrom(kBlendPresets, preset, kUnknown);
}

bool parseBlendPreset(std::string_view name, BlendPreset& preset)
{
	return valueFrom(kBlendPresets, name, preset);
}

std::string_view blendFactorName(Kld::BlendFactor factor)
{
	return nameFrom(kBlendFactors, factor, kUnknown);
}

bool parseBlendFactor(std::string_view name, Kld::BlendFactor& factor)
{
	return valueFrom(kBlendFactors, name, factor);
}

std::string_view blendOpName(Kld::BlendOp op)
{
	return nameFrom(kBlendOps, op, kUnknown);
}

bool parseBlendOp(std::string_view name, Kld::BlendOp& op)
{
	return valueFrom(kBlendOps, name, op);
}

std::string_view compareOpName(Kld::CompareOp op)
{
	return nameFrom(kCompareOps, op, kUnknown);
}

bool parseCompareOp(std::string_view name, Kld::CompareOp& op)
{
	return valueFrom(kCompareOps, name, op);
}

std::string_view cullModeName(Kld::CullMode mode)
{
	return nameFrom(kCullModes, mode, kUnknown);
}

bool parseCullMode(std::string_view name, Kld::CullMode& mode)
{
	return valueFrom(kCullModes, name, mode);
}

std::string_view samplerWrappingName(Kld::SamplerWrapping wrapping)
{
	return nameFrom(kWrapModes, wrapping, kUnknown);
}

bool parseSamplerWrapping(std::string_view name, Kld::SamplerWrapping& wrapping)
{
	return valueFrom(kWrapModes, name, wrapping);
}

std::string_view samplerFilteringName(Kld::SamplerFiltering filtering)
{
	return nameFrom(kFilters, filtering, kUnknown);
}

bool parseSamplerFiltering(std::string_view name, Kld::SamplerFiltering& filtering)
{
	return valueFrom(kFilters, name, filtering);
}

std::string_view uvSourceName(UvSource source)
{
	return nameFrom(kUvSources, source, kUnknown);
}

bool parseUvSource(std::string_view name, UvSource& source)
{
	return valueFrom(kUvSources, name, source);
}

std::string_view uvModifierName(UvModifierKind kind)
{
	return nameFrom(kUvModifiers, kind, kUnknown);
}

bool parseUvModifierKind(std::string_view name, UvModifierKind& kind)
{
	return valueFrom(kUvModifiers, name, kind);
}

std::string_view colourSourceName(ColourSource source)
{
	return nameFrom(kColourSources, source, kUnknown);
}

bool parseColourSource(std::string_view name, ColourSource& source)
{
	return valueFrom(kColourSources, name, source);
}

std::string_view alphaSourceName(AlphaSource source)
{
	return nameFrom(kAlphaSources, source, kUnknown);
}

bool parseAlphaSource(std::string_view name, AlphaSource& source)
{
	return valueFrom(kAlphaSources, name, source);
}

std::string_view deformKindName(DeformKind kind)
{
	return nameFrom(kDeformKinds, kind, kUnknown);
}

bool parseDeformKind(std::string_view name, DeformKind& kind)
{
	return valueFrom(kDeformKinds, name, kind);
}

std::string_view waveformName(Euph::Util::Noise::Waveform kind)
{
	return nameFrom(kWaveforms, kind, kUnknown);
}

bool parseWaveform(std::string_view name, Euph::Util::Noise::Waveform& kind)
{
	return valueFrom(kWaveforms, name, kind);
}

const MaterialDescription* findMaterial(std::span<const MaterialDescription> materials,
									   std::string_view name)
{
	for (const MaterialDescription& material : materials) {
		if (material.name == name)
			return &material;
	}
	return nullptr;
}

LegacyPipelineState legacyPipelineStateFor(const MaterialDescription& material) noexcept
{
	LegacyPipelineState state;
	state.clampAnimationTime = material.legacy.clampTime;
	state.billboard = material.legacy.autoSprite2;
	state.projectionShadow = material.legacy.projectionShadow;
	state.mergeEntities = material.legacy.entityMergable;
	state.noMipmaps = material.legacy.noMipmaps;
	state.noPicMip = material.legacy.noPicMip;
	state.tessSize = material.legacy.tessSize;
	return state;
}

SamplerDescription legacySampler(const SamplerDescription& sampler,
		const LegacySurfaceOptions& options) noexcept
{
	SamplerDescription result = sampler;
	if (options.noMipmaps) {
		result.filtering = sampler.filtering == Kld::SamplerFiltering::NEAREST
			? Kld::SamplerFiltering::NEAREST : Kld::SamplerFiltering::LINEAR;
		result.lodBias = 0.0f;
	} else if (options.noPicMip) {
		result.lodBias = 0.0f;
	}
	return result;
}

float legacyAnimationTime(float time, const LegacySurfaceOptions& options) noexcept
{
	return options.clampTime ? std::clamp(time, 0.0f, 1.0f) : time;
}

float legacyTessellationLevel(const LegacySurfaceOptions& options, float defaultLevel) noexcept
{
	if (options.tessSize == 0u)
		return defaultLevel;
	return std::clamp(static_cast<float>(options.tessSize), 1.0f, 64.0f);
}

} // namespace Material
} // namespace Lotte




