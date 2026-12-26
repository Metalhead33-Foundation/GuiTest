/**
 * @file D3D11Capabilities.cpp
 * @brief Implements D3D11Capabilities.hpp.
 *
 * Everything here is a read-only device query; no object is created and no
 * command is recorded, so the probe is safe to call right after device creation.
 */
#include "D3D11Capabilities.hpp"
#include <cstdint>

#ifndef D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT
/**
 * @brief Input-assembler element limit, when the header set does not define it.
 *
 * The value is fixed by the Direct3D 11 specification (a single input layout holds at most 32
 * elements), but it is a Windows SDK constant that `extern/directx-headers` - like the mingw-w64
 * headers it is built from - never defines. Spelling the fallback here keeps the probe compiling
 * against the vendored headers and against the SDK alike.
 */
#define D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT 32
#endif

#ifndef D3D_FEATURE_LEVEL_12_2
/**
 * @brief The 12_2 feature level, when the header set predates it.
 *
 * `D3D_FEATURE_LEVEL_12_2` arrived with DirectX 12 Ultimate; the vendored header set stops at
 * `12_1`, and a D3D11 device never reports 12_x at all. The numeric value is the one the
 * specification assigns, so the switch below maps a value it will never see rather than failing
 * to compile against a header set that has not caught up.
 */
#define D3D_FEATURE_LEVEL_12_2 static_cast<D3D_FEATURE_LEVEL>(0xc200)
#endif

namespace D3D11 {

namespace {

/**
 * @brief True when @p format advertises at least the @p required support bits.
 *
 * Declared here because `deviceSupportsFeature()` (below) asks about formats before the
 * definition appears; a Windows-only translation unit is easy to leave in that state, which is
 * why the synthetic-header probe exists.
 */
bool formatSupports(ID3D11Device* device, DXGI_FORMAT format, UINT required) noexcept;


/** @brief The nearest HAL feature class for a Direct3D 11 device. */
D3D::FeatureLevel featureLevelFromD3D(D3D_FEATURE_LEVEL level) noexcept
{
	switch (level) {
		case D3D_FEATURE_LEVEL_9_1: return D3D::FeatureLevel::Level9_3;
		case D3D_FEATURE_LEVEL_9_2: return D3D::FeatureLevel::Level9_3;
		case D3D_FEATURE_LEVEL_9_3: return D3D::FeatureLevel::Level9_3;
		case D3D_FEATURE_LEVEL_10_0: return D3D::FeatureLevel::Level10_0;
		case D3D_FEATURE_LEVEL_10_1: return D3D::FeatureLevel::Level10_1;
		case D3D_FEATURE_LEVEL_11_0: return D3D::FeatureLevel::Level11_0;
		case D3D_FEATURE_LEVEL_11_1: return D3D::FeatureLevel::Level11_1;
		case D3D_FEATURE_LEVEL_12_0: return D3D::FeatureLevel::Level12_0;
		case D3D_FEATURE_LEVEL_12_1: return D3D::FeatureLevel::Level12_1;
		case D3D_FEATURE_LEVEL_12_2: return D3D::FeatureLevel::Level12_2;
		default: return D3D::FeatureLevel::Unknown;
	}
}

/**
 * @brief Whether the live device really has @p feature, where a query exists.
 *
 * Everything a feature level *guarantees* answers `true` here without a call - the level is the
 * answer - and only the features the format rules leave to the device are actually asked.
 */
bool deviceSupportsFeature(ID3D11Device* device, const Kld::HalCapabilities& capabilities,
			   D3D::Feature feature) noexcept
{
	switch (feature) {
		case D3D::Feature::Bc4Bc5:
			return formatSupports(device, DXGI_FORMAT_BC4_UNORM, D3D11_FORMAT_SUPPORT_TEXTURE2D)
				&& formatSupports(device, DXGI_FORMAT_BC5_UNORM,
						  D3D11_FORMAT_SUPPORT_TEXTURE2D);
		case D3D::Feature::Bc6hBc7:
			return formatSupports(device, DXGI_FORMAT_BC6H_UF16, D3D11_FORMAT_SUPPORT_TEXTURE2D)
				&& formatSupports(device, DXGI_FORMAT_BC7_UNORM,
						  D3D11_FORMAT_SUPPORT_TEXTURE2D);
		case D3D::Feature::FullFloatFormats:
			return formatSupports(device, DXGI_FORMAT_R32G32B32A32_FLOAT,
					      D3D11_FORMAT_SUPPORT_RENDER_TARGET);
		case D3D::Feature::GeneralRenderTargets:
			return formatSupports(device, DXGI_FORMAT_R8G8B8A8_UNORM,
					      D3D11_FORMAT_SUPPORT_RENDER_TARGET);
		case D3D::Feature::MultisampledTextures:
			return formatSupports(device, DXGI_FORMAT_R8G8B8A8_UNORM,
					      D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET);
		case D3D::Feature::LargeTextures8K:
			return capabilities.maxTexture2DSize >= 8192u;
		case D3D::Feature::LargeTextures16K:
			return capabilities.maxTexture2DSize >= 16384u;
		case D3D::Feature::ExtendedSampleCounts:
			return capabilities.maxSamples > 4u;
		case D3D::Feature::TextureArrays:
			return capabilities.maxTextureArrayLayers > 1u;
		default:
			return true;
	}
}

// Features whose commands this executor implements. Everything else keeps reporting
// `BackendPending`, which is what that status exists for: the HAL can ask, the device has the
// hardware, and *this* backend still refuses (with a reason) at run time.
static constexpr D3D::Feature kExecuted[] = {
	D3D::Feature::GeometryShaders,
	D3D::Feature::AlphaToCoverage,
	D3D::Feature::TextureArrays,
	D3D::Feature::CubemapArrays,
	D3D::Feature::LargeTextures8K,
	D3D::Feature::LargeTextures16K,
	D3D::Feature::MultisampledTextures,
	D3D::Feature::ExtendedSampleCounts,
	D3D::Feature::TwoSidedStencil,
	D3D::Feature::GeneralRenderTargets,
	D3D::Feature::Bc4Bc5,
	D3D::Feature::Bc6hBc7,
	D3D::Feature::FullFloatFormats,
	D3D::Feature::ExtendedPixelFormats,
	D3D::Feature::Tessellation,
	D3D::Feature::ComputeShaders,
	D3D::Feature::IndirectDraw,
	D3D::Feature::StorageResources,
	D3D::Feature::UavEveryStage,
	D3D::Feature::TypedUavLoadAdditional,
	D3D::Feature::ResourceBindingTier2
};

/** @brief True when @p feature is in @ref kExecuted. */
bool executorHandlesFeature(D3D::Feature feature) noexcept
{
	for (const D3D::Feature handled : kExecuted) {
		if (handled == feature) {
			return true;
		}
	}
	return false;
}

/** @brief Highest MSAA sample count an RGBA8 render target accepts; 1 when none. */
std::uint32_t highestSampleCount(ID3D11Device* device) noexcept
{
	static constexpr UINT candidates[] = { 64, 32, 16, 8, 4, 2 };
	for (const UINT count : candidates) {
		UINT qualityLevels = 0;
		if (SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, count, &qualityLevels)) &&
		    qualityLevels > 0) {
			return count;
		}
	}
	return 1;
}

/** @brief True when @p format advertises at least the @p required support bits. */
bool formatSupports(ID3D11Device* device, DXGI_FORMAT format, UINT required) noexcept
{
	UINT support = 0;
	return SUCCEEDED(device->CheckFormatSupport(format, &support)) && (support & required) == required;
}

} // namespace

Kld::HalCapabilities probeCapabilities(ID3D11Device* device) noexcept
{
	Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();
	if (device == nullptr) {
		return capabilities;
	}

	// D3D11 has no runtime query for texture extents: the D3D11_REQ_* values are
	// the guaranteed minima every compliant device reaches.
	capabilities.maxTexture1DSize = D3D11_REQ_TEXTURE1D_U_DIMENSION;
	capabilities.maxTexture2DSize = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	capabilities.maxTexture3DSize = D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
	capabilities.maxTextureArrayLayers = D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
	capabilities.maxCubeMapSize = D3D11_REQ_TEXTURECUBE_DIMENSION;
	capabilities.maxSamples = highestSampleCount(device);
	capabilities.maxColorAttachments = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
	capabilities.maxVertexAttributes = D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
	capabilities.maxVertexBuffers = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
	capabilities.maxSampledTextureBindings = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
	capabilities.maxSamplerBindings = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
	capabilities.maxUniformBufferBindings = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
	capabilities.maxFramesInFlight = Kld::kDefaultMaxFramesInFlight;

	// Compute shaders, indirect draws and UAVs (storage resources) all arrive with
	// shader model 5 / feature level 11_0.
	const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
	const bool modern = level >= D3D_FEATURE_LEVEL_11_0;
	capabilities.supportsCompute = modern;
	capabilities.supportsIndirectDraw = modern;
	capabilities.supportsStorageResources = modern;
	capabilities.maxStorageBufferBindings = modern ? D3D11_PS_CS_UAV_REGISTER_COUNT : 0;
	capabilities.maxStorageImageBindings = modern ? D3D11_PS_CS_UAV_REGISTER_COUNT : 0;

	capabilities.supportsQueries = true;
	capabilities.supportsReadback = true;
	capabilities.supportsMultisampleResolve = true;
	// Hull/domain stages, patch-list topology and `OpDrawPatches` all arrive with feature level
	// 11_0; below that there is nothing for the tessellator to run on in this API.
	capabilities.supportsTessellation = level >= D3D_FEATURE_LEVEL_11_0;
	// Direct3D clip space matches OpenGL's: NDC +1 is the top of the framebuffer.
	capabilities.clipSpaceYAxis = Kld::ClipSpaceYAxis::Up;
	// Explicit swapchains are a validated view of the context's own swap chain, exactly as in
	// the GL backend.
	capabilities.supportsExplicitSwapchains = true;
	// Ten-bit output (HAL 1.4): not offered here. The swap chain is a bit-blt
	// (`DXGI_SWAP_EFFECT_DISCARD`) chain on an 8-bit back buffer, and a ten-bit back buffer needs
	// a flip-model chain this context does not create yet; `presentationFormat` therefore stays
	// `INVALID` (8-bit) and `supportsTenBitStorageImage` stays false, while `D3DUtil` translates
	// `RGB10A2U` to `DXGI_FORMAT_R10G10B10A2_UNORM` already.
	// D3D11 timestamp frequency is per-disjoint-query rather than a fixed device limit,
	// so `timestampPeriodNs` remains `0.0f`.
	capabilities.supportedPresentModes = Kld::PresentModeFlagFifo | Kld::PresentModeFlagImmediate;
	capabilities.version = Kld::KaldiHalVersion1_5;
	// Debug names through SetPrivateData are not label regions, and the D3D11
	// annotation layer/PIX markers are not wired up yet, so markers are not
	// consumed by this backend today.
	capabilities.supportsDebugLabels = false;
	capabilities.supportsTextureCompression =
		formatSupports(device, DXGI_FORMAT_BC1_UNORM, D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) &&
		formatSupports(device, DXGI_FORMAT_BC3_UNORM, D3D11_FORMAT_SUPPORT_SHADER_SAMPLE);

	// Direct3D exposes block compression through BCn and nothing else: ETC2, ASTC and PVRTC
	// are families this API cannot sample at all, so they stay zero rather than "unknown".
	capabilities.compressedFormats = capabilities.supportsTextureCompression
		? static_cast<uint32_t>(Kld::CompressedBC)
		: static_cast<uint32_t>(Kld::CompressedNone);
	return capabilities;
}

D3D::FeatureTable probeFeatureReport(ID3D11Device* device) noexcept
{
	D3D::FeatureTable table;
	table.fill(D3D::FeatureStatus::NotExpressible);
	if (device == nullptr) {
		return table;
	}
	// The limits come from the same read-only probe the capability snapshot uses, so the two
	// answers cannot disagree about what this device can hold.
	const Kld::HalCapabilities limits = probeCapabilities(device);
	const D3D::FeatureLevel level = featureLevelFromD3D(device->GetFeatureLevel());
	for (std::size_t index = 0; index < D3D::featureCount(); ++index) {
		const auto feature = static_cast<D3D::Feature>(index);
		table.rows[index] = D3D::reportFeature(level, feature, D3D::canExpress(feature),
						      deviceSupportsFeature(device, limits, feature),
						      executorHandlesFeature(feature));
	}
	return table;
}

}
