#ifndef KALDID3D12MODERN_HPP
#define KALDID3D12MODERN_HPP
/**
 * @file D3D12Modern.hpp
 * @brief Modern Direct3D 12 declarations that the vendored header set predates.
 *
 * `extern/directx-headers` is a mingw-w64 snapshot from before pipeline-state streams,
 * mesh shaders, variable-rate shading and the heap parameter of `UpdateTileMappings`.
 * A Windows SDK has all of them, but Kaldi must compile against both header sets. This
 * header therefore supplies the missing structures with their documented stable layouts
 * and calls the modern COM methods through their established vtable slots, using the
 * public interface GUIDs. It deliberately uses its own type names so it can coexist with
 * a newer SDK's declarations without redefinition.
 */
#include "D3D12Context.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace D3D12 {
namespace modern {

/** @brief `D3D12_VARIABLE_SHADING_RATE_TIER` values. */
enum class VariableShadingRateTier : uint32_t {
	NotSupported = 0,
	Tier1 = 1,
	Tier2 = 2
};

/** @brief `D3D12_MESH_SHADER_TIER` values. */
enum class MeshShaderTier : uint32_t {
	NotSupported = 0,
	Tier1 = 10
};

/** @brief `D3D12_SHADING_RATE` values (the 12_2/extension encoding). */
enum class ShadingRate : uint32_t {
	Rate1x1 = 0x0,
	Rate1x2 = 0x1,
	Rate2x1 = 0x4,
	Rate2x2 = 0x5,
	Rate2x4 = 0x6,
	Rate4x2 = 0x9,
	Rate4x4 = 0xa
};

/** @brief `D3D12_SHADING_RATE_COMBINER` values. */
enum class ShadingRateCombiner : uint32_t {
	Passthrough = 0,
	Override = 1,
	Min = 2,
	Max = 3,
	Sum = 4
};

/** @brief Layout of `D3D12_FEATURE_DATA_D3D12_OPTIONS6`. */
struct FeatureDataOptions6 {
	BOOL AdditionalShadingRatesSupported;
	BOOL PerPrimitiveShadingRateSupportedWithViewportIndexing;
	uint32_t VariableShadingRateTier;
	uint32_t ShadingRateImageTileSize;
	BOOL BackgroundProcessingSupported;
};

/** @brief Layout of `D3D12_FEATURE_DATA_D3D12_OPTIONS7`. */
struct FeatureDataOptions7 {
	uint32_t MeshShaderTier;
	uint32_t SamplerFeedbackTier;
};

/** @brief `D3D12_PIPELINE_STATE_SUBOBJECT_TYPE` values used by the executor. */
enum class SubobjectType : uint32_t {
	RootSignature = 0,
	VS = 1,
	PS = 2,
	DS = 3,
	HS = 4,
	GS = 5,
	CS = 6,
	StreamOutput = 7,
	Blend = 8,
	SampleMask = 9,
	Rasterizer = 10,
	DepthStencil = 11,
	InputLayout = 12,
	IbStripCutValue = 13,
	PrimitiveTopology = 14,
	RenderTargetFormats = 15,
	DepthStencilFormat = 16,
	SampleDesc = 17,
	NodeMask = 18,
	CachedPso = 19,
	Flags = 20,
	DepthStencil1 = 21,
	ViewInstancing = 22,
	AS = 24,
	MS = 25
};

/** @brief Layout of `D3D12_PIPELINE_STATE_STREAM_DESC`. */
struct PipelineStateStreamDesc {
	SIZE_T SizeInBytes;
	void* pPipelineStateSubobjectStream;
};

/** @brief Layout of `D3D12_RT_FORMAT_ARRAY`. */
struct RenderTargetFormatArray {
	DXGI_FORMAT RTFormats[8];
	UINT NumRenderTargets;
};

/**
 * @brief Appends one pipeline-state subobject to a byte stream.
 *
 * The runtime parses the stream as a sequence of `{ enum type; T value; }` records padded
 * to a pointer-sized boundary. The local record preserves the natural member alignment
 * of the API's parser; only the stream stride is rounded to `sizeof(void*)`.
 */
template <typename T>
inline void appendSubobject(std::vector<std::uint8_t>& stream, SubobjectType type, const T& value)
{
	const std::size_t offset = (stream.size() + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
	stream.resize(offset, 0);
	struct Record {
		SubobjectType type;
		T value;
	};
	const Record record { type, value };
	const std::size_t stride = (sizeof(Record) + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
	stream.resize(offset + stride, 0);
	std::memcpy(stream.data() + offset, &record, sizeof(Record));
}

/** @brief Public `ID3D12Device2` IID. */
inline const IID kIID_ID3D12Device2 {
	0x30baa41e, 0xb15b, 0x475c, { 0xa0, 0xbb, 0x1a, 0xf5, 0xc5, 0xb6, 0x43, 0x28 }
};

/** @brief Public `ID3D12GraphicsCommandList5` IID. */
inline const IID kIID_ID3D12GraphicsCommandList5 {
	0x55050859, 0x4024, 0x474c, { 0x87, 0xf5, 0x64, 0x72, 0xea, 0xee, 0x44, 0xea }
};

/** @brief Public `ID3D12GraphicsCommandList6` IID. */
inline const IID kIID_ID3D12GraphicsCommandList6 {
	0xc3827890, 0xe548, 0x4cfa, { 0x96, 0xcf, 0x56, 0x89, 0xa9, 0x37, 0x0f, 0x80 }
};

/**
 * @brief Calls `ID3D12Device2::CreatePipelineState` without requiring its declaration.
 * @return `E_NOINTERFACE` when the device cannot expose the interface.
 */
inline HRESULT createPipelineState(ID3D12Device* device,
				   const PipelineStateStreamDesc* desc,
				   REFIID riid,
				   void** pipelineState) noexcept
{
	if (device == nullptr || desc == nullptr || pipelineState == nullptr) {
		return E_INVALIDARG;
	}
	void* raw = nullptr;
	const HRESULT queried = device->QueryInterface(kIID_ID3D12Device2, &raw);
	if (FAILED(queried)) {
		return queried;
	}
	// IUnknown (3) + ID3D12Device methods (44) + ID3D12Device1 methods (3) = slot 47.
	using CreateFn = HRESULT (STDMETHODCALLTYPE*)(void*, const PipelineStateStreamDesc*,
						     REFIID, void**);
	auto** vtable = *reinterpret_cast<void***>(raw);
	const HRESULT result = reinterpret_cast<CreateFn>(vtable[47])(raw, desc, riid, pipelineState);
	static_cast<IUnknown*>(raw)->Release();
	return result;
}

/**
 * @brief Calls `ID3D12GraphicsCommandList5::RSSetShadingRate`.
 * @return `E_NOINTERFACE` when the command list cannot expose the interface.
 */
inline HRESULT setShadingRate(ID3D12GraphicsCommandList* list, uint32_t base,
			      const uint32_t combiners[2]) noexcept
{
	if (list == nullptr) {
		return E_INVALIDARG;
	}
	void* raw = nullptr;
	const HRESULT queried = list->QueryInterface(kIID_ID3D12GraphicsCommandList5, &raw);
	if (FAILED(queried)) {
		return queried;
	}
	// IUnknown (3) + ID3D12CommandList (1) + command-list methods through List4 = slot 77.
	using SetFn = void (STDMETHODCALLTYPE*)(void*, uint32_t, const uint32_t*);
	auto** vtable = *reinterpret_cast<void***>(raw);
	reinterpret_cast<SetFn>(vtable[77])(raw, base, combiners);
	static_cast<IUnknown*>(raw)->Release();
	return S_OK;
}

/**
 * @brief Calls `ID3D12GraphicsCommandList6::DispatchMesh`.
 * @return `E_NOINTERFACE` when the command list cannot expose the interface.
 */
inline HRESULT dispatchMesh(ID3D12GraphicsCommandList* list, UINT x, UINT y, UINT z) noexcept
{
	if (list == nullptr) {
		return E_INVALIDARG;
	}
	void* raw = nullptr;
	const HRESULT queried = list->QueryInterface(kIID_ID3D12GraphicsCommandList6, &raw);
	if (FAILED(queried)) {
		return queried;
	}
	// ID3D12GraphicsCommandList6 adds DispatchMesh after List5: slot 79.
	using DispatchFn = void (STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT);
	auto** vtable = *reinterpret_cast<void***>(raw);
	reinterpret_cast<DispatchFn>(vtable[79])(raw, x, y, z);
	static_cast<IUnknown*>(raw)->Release();
	return S_OK;
}

/**
 * @brief Calls the modern `ID3D12CommandQueue::UpdateTileMappings` signature.
 *
 * The vendored header predates the `ID3D12Heap*` parameter. The method is in the same
 * vtable slot in every version, so this wrapper supplies the modern argument list.
 */
inline void updateTileMappings(ID3D12CommandQueue* queue, ID3D12Resource* resource,
			       UINT regionCount,
			       const D3D12_TILED_RESOURCE_COORDINATE* regionCoords,
			       const D3D12_TILE_REGION_SIZE* regionSizes, ID3D12Heap* heap,
			       UINT rangeCount, const D3D12_TILE_RANGE_FLAGS* rangeFlags,
			       const UINT* heapRangeOffsets, const UINT* rangeTileCounts,
			       D3D12_TILE_MAPPING_FLAGS flags) noexcept
{
	if (queue == nullptr) {
		return;
	}
	// UpdateTileMappings is slot 8 in the published command-queue vtable.
	using UpdateFn = void (STDMETHODCALLTYPE*)(void*, ID3D12Resource*, UINT,
						  const D3D12_TILED_RESOURCE_COORDINATE*,
						  const D3D12_TILE_REGION_SIZE*, ID3D12Heap*,
						  UINT, const D3D12_TILE_RANGE_FLAGS*,
						  const UINT*, const UINT*,
						  D3D12_TILE_MAPPING_FLAGS);
	auto** vtable = *reinterpret_cast<void***>(queue);
	reinterpret_cast<UpdateFn>(vtable[8])(queue, resource, regionCount, regionCoords,
					      regionSizes, heap, rangeCount, rangeFlags,
					      heapRangeOffsets, rangeTileCounts, flags);
}

} // namespace modern
} // namespace D3D12

#endif // KALDID3D12MODERN_HPP
