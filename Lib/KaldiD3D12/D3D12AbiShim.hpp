#ifndef KALDID3D12ABISHIM_HPP
#define KALDID3D12ABISHIM_HPP
/**
 * @file D3D12AbiShim.hpp
 * @brief The three Direct3D 12 methods whose *ABI* differs between the Windows SDK and Wine.
 *
 * The Windows SDK declares struct-returning methods as C++ member functions that return the
 * struct **by value**:
 *
 * @code
 * D3D12_CPU_DESCRIPTOR_HANDLE ID3D12DescriptorHeap::GetCPUDescriptorHandleForHeapStart();
 * D3D12_RESOURCE_DESC          ID3D12Resource::GetDesc();
 * @endcode
 *
 * Wine - and therefore every Wine-derived implementation, including vkd3d-proton - spells the
 * same methods with an explicit out-parameter, because the C ABI it targets has no way to return
 * a large struct otherwise. A caller compiled against the SDK headers and run against such a
 * library reads garbage or crashes inside the call: the callee returns the *pointer* it was
 * handed, and the caller reads it as the handle.
 *
 * That is invisible on Windows (both sides use the SDK ABI) and fatal on a Linux harness, so the
 * executor calls these three methods through this header. Define `KALDI_D3D12_WINE_ABI` to select
 * the Wine convention - the probes in `docs/graphics/DIRECT3D_NATIVE.md` do.
 */
#include "D3D12Context.hpp"

namespace D3D12 {
namespace abi {

/**
 * @brief `ID3D12DescriptorHeap::GetCPUDescriptorHandleForHeapStart`.
 * @param heap Heap to query.
 */
inline D3D12_CPU_DESCRIPTOR_HANDLE heapCpuStart(ID3D12DescriptorHeap* heap) noexcept
{
#if defined(KALDI_D3D12_WINE_ABI)
	// vtable: QI/AddRef/Release, GetPrivateData, SetPrivateData, SetPrivateDataInterface,
	// SetName, GetDevice, GetDesc, GetCPUDescriptorHandleForHeapStart.
	using WineFn = D3D12_CPU_DESCRIPTOR_HANDLE*(STDMETHODCALLTYPE*)(ID3D12DescriptorHeap*,
									D3D12_CPU_DESCRIPTOR_HANDLE*);
	D3D12_CPU_DESCRIPTOR_HANDLE handle {};
	auto** vtable = *reinterpret_cast<void***>(heap);
	reinterpret_cast<WineFn>(vtable[9])(heap, &handle);
	return handle;
#else
	return heap->GetCPUDescriptorHandleForHeapStart();
#endif
}

/**
 * @brief `ID3D12DescriptorHeap::GetGPUDescriptorHandleForHeapStart`.
 * @param heap Heap to query.
 */
inline D3D12_GPU_DESCRIPTOR_HANDLE heapGpuStart(ID3D12DescriptorHeap* heap) noexcept
{
#if defined(KALDI_D3D12_WINE_ABI)
	using WineFn = D3D12_GPU_DESCRIPTOR_HANDLE*(STDMETHODCALLTYPE*)(ID3D12DescriptorHeap*,
									D3D12_GPU_DESCRIPTOR_HANDLE*);
	D3D12_GPU_DESCRIPTOR_HANDLE handle {};
	auto** vtable = *reinterpret_cast<void***>(heap);
	reinterpret_cast<WineFn>(vtable[10])(heap, &handle);
	return handle;
#else
	return heap->GetGPUDescriptorHandleForHeapStart();
#endif
}

/**
 * @brief `ID3D12Resource::GetDesc`.
 * @param resource Resource to describe.
 */
inline D3D12_RESOURCE_DESC resourceDescription(ID3D12Resource* resource) noexcept
{
#if defined(KALDI_D3D12_WINE_ABI)
	// vtable: QI/AddRef/Release, GetPrivateData, SetPrivateData, SetPrivateDataInterface,
	// SetName, GetDevice, Map, Unmap, GetDesc (slot 10).
	using WineFn = void(STDMETHODCALLTYPE*)(ID3D12Resource*, D3D12_RESOURCE_DESC*);
	D3D12_RESOURCE_DESC desc {};
	auto** vtable = *reinterpret_cast<void***>(resource);
	reinterpret_cast<WineFn>(vtable[10])(resource, &desc);
	return desc;
#else
	return resource->GetDesc();
#endif
}

}
}

#endif // KALDID3D12ABISHIM_HPP
