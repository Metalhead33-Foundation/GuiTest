/**
 * @file D3D12Capabilities.cpp
 * @brief Implements D3D12Capabilities.hpp.
 *
 * Everything here is a read-only device query; no resource or command list is
 * created, so the probe is safe to call right after device creation.
 */
#include "D3D12Capabilities.hpp"
#include "D3D12Modern.hpp"
#include <cstdint>

/*
 * The slot and register limits reported below are spelled `D3D12_*` by the Windows SDK's `d3d12.h`,
 * but mingw-w64's `d3d12.h` - which is what `extern/directx-headers` ships - only carries the
 * `D3D12_*_REGISTER_COUNT` family. The values themselves are fixed by the Direct3D 11/12
 * specifications and match the `D3D11_*` spelling in the same header set, so the five constants
 * are provided here when the header set leaves them out.
 */
#ifndef D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT
#define D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT 32
#endif
#ifndef D3D12_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT
#define D3D12_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT 128
#endif
#ifndef D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT
#define D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT 16
#endif
#ifndef D3D12_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT
#define D3D12_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT 14
#endif
#ifndef D3D12_PS_CS_UAV_REGISTER_COUNT
#define D3D12_PS_CS_UAV_REGISTER_COUNT 8
#endif
#ifndef D3D_FEATURE_LEVEL_12_2
/*
 * `D3D_FEATURE_LEVEL_12_2` (DirectX 12 Ultimate) arrived after the vendored header set, which
 * stops at `12_1`. Unlike the D3D11 backend this level *is* reachable here, so the value has to be
 * the one the specification assigns rather than something the switch never sees.
 */
#define D3D_FEATURE_LEVEL_12_2 static_cast<D3D_FEATURE_LEVEL>(0xc200)
#endif

namespace D3D12 {

namespace {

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
	D3D::Feature::UavOnlyRendering,
	D3D::Feature::ConstantBufferOffsetting,
	D3D::Feature::LogicalBlendOps,
	D3D::Feature::TypedUavLoadAdditional,
	D3D::Feature::ConservativeRaster,
	D3D::Feature::TiledResources,
	D3D::Feature::MeshShaders,
	D3D::Feature::VariableRateShading,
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
std::uint32_t highestSampleCount(ID3D12Device* device) noexcept
{
	static constexpr UINT candidates[] = { 64, 32, 16, 8, 4, 2 };
	for (const UINT count : candidates) {
		D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS data {};
		data.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		data.SampleCount = count;
		data.Flags = D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE;
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &data, sizeof(data))) &&
		    data.NumQualityLevels > 0) {
			return count;
		}
	}
	return 1;
}

/** @brief True when @p format advertises at least the @p required support bits. */
bool formatSupports(ID3D12Device* device, DXGI_FORMAT format, D3D12_FORMAT_SUPPORT1 required) noexcept
{
	D3D12_FEATURE_DATA_FORMAT_SUPPORT data {};
	data.Format = format;
	if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data, sizeof(data)))) {
		return false;
	}
	const auto support = static_cast<D3D12_FORMAT_SUPPORT1>(data.Support1 & required);
	return support == required;
}

/**
 * @brief The highest Direct3D 12 feature level this device answers for.
 *
 * Unlike Direct3D 11 there is no `GetFeatureLevel()`: the levels are a `CheckFeatureSupport`
 * query, asked highest first because a device answers for everything at or below what it returns.
 */
D3D::FeatureLevel queryFeatureLevel(ID3D12Device* device) noexcept
{
	static constexpr D3D_FEATURE_LEVEL kCandidates[] = {
		D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
		D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0
	};
	D3D12_FEATURE_DATA_FEATURE_LEVELS levels {};
	levels.NumFeatureLevels = static_cast<UINT>(sizeof(kCandidates) / sizeof(kCandidates[0]));
	levels.pFeatureLevelsRequested = kCandidates;
	levels.MaxSupportedFeatureLevel = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof(levels)))) {
		return D3D::FeatureLevel::Level11_0; // the floor every Direct3D 12 device meets
	}
	switch (levels.MaxSupportedFeatureLevel) {
		case D3D_FEATURE_LEVEL_12_2: return D3D::FeatureLevel::Level12_2;
		case D3D_FEATURE_LEVEL_12_1: return D3D::FeatureLevel::Level12_1;
		case D3D_FEATURE_LEVEL_12_0: return D3D::FeatureLevel::Level12_0;
		case D3D_FEATURE_LEVEL_11_1: return D3D::FeatureLevel::Level11_1;
		default: return D3D::FeatureLevel::Level11_0;
	}
}

/**
 * @brief Whether the live device really has @p feature, where a real query exists.
 *
 * The format rules are left to the device even at 12_2 (BC support is still a query), and the
 * features that have a `CheckFeatureSupport` tier - tiled resources, conservative rasterization,
 * ray tracing, mesh shaders, shading rate - are asked rather than assumed.
 */
bool deviceSupportsFeature(ID3D12Device* device, const Kld::HalCapabilities& capabilities,
			   D3D::Feature feature) noexcept
{
	switch (feature) {
		case D3D::Feature::Bc4Bc5:
			return formatSupports(device, DXGI_FORMAT_BC4_UNORM, D3D12_FORMAT_SUPPORT1_TEXTURE2D)
				&& formatSupports(device, DXGI_FORMAT_BC5_UNORM,
						  D3D12_FORMAT_SUPPORT1_TEXTURE2D);
		case D3D::Feature::Bc6hBc7:
			return formatSupports(device, DXGI_FORMAT_BC6H_UF16, D3D12_FORMAT_SUPPORT1_TEXTURE2D)
				&& formatSupports(device, DXGI_FORMAT_BC7_UNORM,
						  D3D12_FORMAT_SUPPORT1_TEXTURE2D);
		case D3D::Feature::FullFloatFormats:
			return formatSupports(device, DXGI_FORMAT_R32G32B32A32_FLOAT,
					      D3D12_FORMAT_SUPPORT1_RENDER_TARGET);
		case D3D::Feature::MultisampledTextures:
			return formatSupports(device, DXGI_FORMAT_R8G8B8A8_UNORM,
					      D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET);
		case D3D::Feature::LargeTextures8K:
			return capabilities.maxTexture2DSize >= 8192u;
		case D3D::Feature::LargeTextures16K:
			return capabilities.maxTexture2DSize >= 16384u;
		case D3D::Feature::ExtendedSampleCounts:
			return capabilities.maxSamples > 4u;
		case D3D::Feature::TiledResources: {
			D3D12_FEATURE_DATA_D3D12_OPTIONS options {};
			if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
							      sizeof(options)))) {
				return false;
			}
			return options.TiledResourcesTier != D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED;
		}
		case D3D::Feature::ConservativeRaster: {
			D3D12_FEATURE_DATA_D3D12_OPTIONS options {};
			if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options,
							      sizeof(options)))) {
				return false;
			}
			return options.ConservativeRasterizationTier
				!= D3D12_CONSERVATIVE_RASTERIZATION_TIER_NOT_SUPPORTED;
		}
		case D3D::Feature::MeshShaders: {
			D3D12::modern::FeatureDataOptions7 options {};
			if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options,
							      sizeof(options)))) {
				return false;
			}
			return options.MeshShaderTier
				>= static_cast<std::uint32_t>(D3D12::modern::MeshShaderTier::Tier1);
		}
		case D3D::Feature::VariableRateShading: {
			D3D12::modern::FeatureDataOptions6 options {};
			if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options,
							      sizeof(options)))) {
				return false;
			}
			return options.VariableShadingRateTier
				>= static_cast<std::uint32_t>(
					D3D12::modern::VariableShadingRateTier::Tier1);
		}
		default:
			return true;
	}
}

} // namespace

Kld::HalCapabilities probeCapabilities(ID3D12Device* device) noexcept
{
	Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();
	if (device == nullptr) {
		return capabilities;
	}

	capabilities.maxTexture1DSize = D3D12_REQ_TEXTURE1D_U_DIMENSION;
	capabilities.maxTexture2DSize = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	capabilities.maxTexture3DSize = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
	capabilities.maxTextureArrayLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
	capabilities.maxCubeMapSize = D3D12_REQ_TEXTURECUBE_DIMENSION;
	capabilities.maxSamples = highestSampleCount(device);
	capabilities.maxColorAttachments = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
	capabilities.maxVertexAttributes = D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
	capabilities.maxVertexBuffers = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
	capabilities.maxSampledTextureBindings = D3D12_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
	capabilities.maxSamplerBindings = D3D12_COMMONSHADER_SAMPLER_SLOT_COUNT;
	capabilities.maxUniformBufferBindings = D3D12_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
	capabilities.maxStorageBufferBindings = D3D12_PS_CS_UAV_REGISTER_COUNT;
	capabilities.maxStorageImageBindings = D3D12_PS_CS_UAV_REGISTER_COUNT;
	capabilities.maxFramesInFlight = Kld::kDefaultMaxFramesInFlight;

	// D3D12 devices are feature level 11_0 by definition, so compute, indirect
	// work, UAVs (storage resources), queries, readback and resolves are all
	// available without further device features.
	capabilities.supportsCompute = true;
	capabilities.supportsIndirectDraw = true;
	capabilities.supportsStorageResources = true;
	capabilities.supportsQueries = true;
	capabilities.supportsReadback = true;
	capabilities.supportsMultisampleResolve = true;
	// Hull/domain stages, patch-list topology and `OpDrawPatches` all arrive with feature level
	// 11_0; D3D12 devices are 11_0 or newer by definition, but read the queried level so the
	// capability still follows the real device answer.
	const D3D::FeatureLevel level = queryFeatureLevel(device);
	capabilities.supportsTessellation = level >= D3D::FeatureLevel::Level11_0;
	// Direct3D clip space matches OpenGL's: NDC +1 is the top of the framebuffer.
	capabilities.clipSpaceYAxis = Kld::ClipSpaceYAxis::Up;
	// Explicit swapchains are a validated view of the context's own swap chain, exactly as in
	// the GL backend.
	capabilities.supportsExplicitSwapchains = true;
	// Ten-bit output (HAL 1.4): not offered here, for the same reason as the Direct3D 11 backend -
	// the swap chain and its back-buffer format belong to the context, and this probe does not
	// promise a ten-bit one; `presentationFormat` stays `INVALID` and `supportsTenBitStorageImage`
	// false while `D3DUtil` translates `RGB10A2U` to `DXGI_FORMAT_R10G10B10A2_UNORM` already.
	// D3D12 timestamp frequency is queried from the command queue rather than the device,
	// so `timestampPeriodNs` remains `0.0f` in the device-only capability probe.
	capabilities.supportedPresentModes = Kld::PresentModeFlagFifo | Kld::PresentModeFlagImmediate;
	capabilities.version = Kld::KaldiHalVersion1_5;
	// BeginEvent/EndEvent are part of the command-list interface (PIX markers).
	capabilities.supportsDebugLabels = true;
	capabilities.supportsTextureCompression =
		formatSupports(device, DXGI_FORMAT_BC1_UNORM,
			       static_cast<D3D12_FORMAT_SUPPORT1>(D3D12_FORMAT_SUPPORT1_TEXTURE2D |
								  D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)) &&
		formatSupports(device, DXGI_FORMAT_BC3_UNORM,
			       static_cast<D3D12_FORMAT_SUPPORT1>(D3D12_FORMAT_SUPPORT1_TEXTURE2D |
								  D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE));

	// Direct3D exposes block compression through BCn and nothing else: ETC2, ASTC and PVRTC
	// are families this API cannot sample at all, so they stay zero rather than "unknown".
	capabilities.compressedFormats = capabilities.supportsTextureCompression
		? static_cast<uint32_t>(Kld::CompressedBC)
		: static_cast<uint32_t>(Kld::CompressedNone);
	return capabilities;
}

D3D::FeatureTable probeFeatureReport(ID3D12Device* device) noexcept
{
	D3D::FeatureTable table;
	table.fill(D3D::FeatureStatus::NotExpressible);
	if (device == nullptr) {
		return table;
	}
	const Kld::HalCapabilities limits = probeCapabilities(device);
	const D3D::FeatureLevel level = queryFeatureLevel(device);
	for (std::size_t index = 0; index < D3D::featureCount(); ++index) {
		const auto feature = static_cast<D3D::Feature>(index);
		table.rows[index] = D3D::reportFeature(level, feature, D3D::canExpress(feature),
						      deviceSupportsFeature(device, limits, feature),
						      executorHandlesFeature(feature));
	}
	return table;
}

}
