/**
 * @file D3D12Context.cpp
 * @brief Implements D3D12Context.hpp.
 *
 * @note The shipping build gates this unit behind `win32`; the Linux validation harness
 * compiles and runs it headless through vkd3d-proton.
 */
#include "D3D12Context.hpp"
#include "D3D12AbiShim.hpp"
// ID3D12Debug and D3D12GetDebugInterface live in the SDK-layers header, not in d3d12.h.
#include <d3d12sdklayers.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <string>
#if defined(MH_KALDI_D3D_NATIVE)
#include <wsi/native_xcb.h>
#include <xcb/xcb.h>
#endif

namespace D3D12 {

namespace {

/** @brief Builds the exception message for a failed call. */
[[noreturn]] void throwHResult(const char* step, HRESULT result)
{
	char code[16] {};
	std::snprintf(code, sizeof(code), "%08x", static_cast<std::uint32_t>(result));
	throw std::runtime_error(std::string("D3D12Context: ") + step + " failed (HRESULT 0x" + code + ")");
}

/** @brief Releases a COM pointer and nulls it. */
template <typename T>
void release(T*& object) noexcept
{
	if (object != nullptr) {
		object->Release();
		object = nullptr;
	}
}

} // namespace

Context::Context(HWND window, const ContextConfig& config)
	: config_(config)
	, window_(window)
{
	if (window_ == nullptr && !config_.offscreen) {
		throw std::invalid_argument("D3D12Context: no Win32 window was supplied");
	}

	if (window_ != nullptr) {
		RECT clientRect{};
		GetClientRect(window_, &clientRect);
		width_ = static_cast<unsigned>(clientRect.right - clientRect.left);
		height_ = static_cast<unsigned>(clientRect.bottom - clientRect.top);
		if (width_ == 0 || height_ == 0) {
			throw std::invalid_argument("D3D12Context: the window has a zero-sized client area");
		}
	} else {
		// An offscreen context records an extent but owns no drawable; callers that care use
		// `resize()` or render into their own resources.
		width_ = 1;
		height_ = 1;
	}

	if (config_.debugLayer) {
		ID3D12Debug* debugController = nullptr;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController)))) {
			debugController->EnableDebugLayer();
			debugController->Release();
		}
	}

	HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(&factory_));
	if (FAILED(result)) {
		throwHResult("CreateDXGIFactory1", result);
	}

	// Pick the first adapter that can create a device of the requested level; a
	// software adapter is only considered when the caller allows WARP.
	for (UINT index = 0; ; ++index) {
		IDXGIAdapter1* adapter = nullptr;
		if (factory_->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
			break;
		}
		DXGI_ADAPTER_DESC1 description{};
		adapter->GetDesc1(&description);
		const bool software = (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
		if ((!software || config_.allowWarp) &&
			SUCCEEDED(D3D12CreateDevice(adapter, config_.minimumFeatureLevel, IID_PPV_ARGS(&device_)))) {
			adapter->Release();
			break;
		}
		adapter->Release();
	}
	if (device_ == nullptr) {
		release(factory_);
		throw std::runtime_error("D3D12Context: no adapter could create a D3D12 device");
	}

	D3D12_COMMAND_QUEUE_DESC queueDesc{};
	queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
	queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
	result = device_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue_));
	if (FAILED(result)) {
		throwHResult("ID3D12Device::CreateCommandQueue", result);
	}

	if (config_.offscreen) {
		// Device, queue and the frame fence are all a headless context needs; the swap chain, its
		// RTV heap and the back-buffer views are the windowed path only.
		result = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
		if (FAILED(result)) {
			throwHResult("ID3D12Device::CreateFence", result);
		}
		fenceEvent_ = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (fenceEvent_ == nullptr) {
			throw std::runtime_error("D3D12Context: CreateEvent for the frame fence failed");
		}
		return;
	}

#if defined(MH_KALDI_D3D_NATIVE)
	// Software swap-chain over XCB: vkd3d-proton has no working DXGI swap-chain handoff on Linux,
	// so rendering targets a real D3D12 texture and `present()` copies it through a readback buffer
	// to `xcb_put_image`.
	const auto* xcbWin = reinterpret_cast<const dxvk_xcb_window*>(window_);
	if (xcbWin == nullptr || xcbWin->connection == nullptr || xcbWin->window == 0) {
		throw std::invalid_argument("D3D12Context: invalid DXVK XCB window descriptor");
	}
	xcbConnection_ = xcbWin->connection;
	xcbWindow_ = xcbWin->window;
	auto* conn = static_cast<xcb_connection_t*>(xcbConnection_);
	const xcb_get_geometry_cookie_t cookie = xcb_get_geometry(conn, xcbWindow_);
	if (xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(conn, cookie, nullptr)) {
		xcbDepth_ = geometry->depth;
		std::free(geometry);
	}
	xcbGc_ = xcb_generate_id(conn);
	xcb_create_gc(conn, xcbGc_, xcbWindow_, 0, nullptr);

	result = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
	if (FAILED(result)) {
		throwHResult("ID3D12Device::CreateFence", result);
	}
	fenceEvent_ = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	if (fenceEvent_ == nullptr) {
		throw std::runtime_error("D3D12Context: CreateEvent for the frame fence failed");
	}

	D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc {};
	rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtvHeapDesc.NumDescriptors = 1;
	rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	result = device_->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&renderTargetHeap_));
	if (FAILED(result)) {
		throwHResult("ID3D12Device::CreateDescriptorHeap(RTV)", result);
	}
	renderTargetDescriptorSize_ =
		device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	result = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
						 IID_PPV_ARGS(&presentAllocator_));
	if (FAILED(result)) {
		throwHResult("ID3D12Device::CreateCommandAllocator(present)", result);
	}
	result = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, presentAllocator_,
					    nullptr, IID_PPV_ARGS(&presentList_));
	if (FAILED(result)) {
		throwHResult("ID3D12Device::CreateCommandList(present)", result);
	}
	presentList_->Close();

	if (!createSoftwareBackBuffer()) {
		releaseSoftwareBackBuffer();
		release(presentList_);
		release(presentAllocator_);
		release(renderTargetHeap_);
		if (fenceEvent_ != nullptr) {
			CloseHandle(fenceEvent_);
			fenceEvent_ = nullptr;
		}
		release(fence_);
		if (xcbGc_ != 0) {
			xcb_free_gc(conn, xcbGc_);
			xcb_flush(conn);
			xcbGc_ = 0;
		}
		throw std::runtime_error(
			"D3D12Context: the software back buffer could not be created");
	}
	return;
#else
	if (!createBackBuffers()) {
		throw std::runtime_error("D3D12Context: the back-buffer render target views could not be created");
	}
#endif
}

Context::~Context()
{
	if (device_ != nullptr && commandQueue_ != nullptr && fence_ != nullptr) {
		waitForGpu();
	}
#if defined(MH_KALDI_D3D_NATIVE)
	releaseSoftwareBackBuffer();
	release(presentList_);
	release(presentAllocator_);
	if (xcbConnection_ != nullptr && xcbGc_ != 0) {
		auto* conn = static_cast<xcb_connection_t*>(xcbConnection_);
		xcb_free_gc(conn, xcbGc_);
		xcb_flush(conn);
		xcbGc_ = 0;
	}
#else
	releaseBackBuffers();
#endif
	release(renderTargetHeap_);
	if (fenceEvent_ != nullptr) {
		CloseHandle(fenceEvent_);
		fenceEvent_ = nullptr;
	}
	release(fence_);
	release(swapChain_);
	release(commandQueue_);
	release(device_);
	release(factory_);
}

#if defined(MH_KALDI_D3D_NATIVE)
bool Context::createSoftwareBackBuffer()
{
	if (device_ == nullptr || renderTargetHeap_ == nullptr || width_ == 0 || height_ == 0) {
		return false;
	}
	D3D12_HEAP_PROPERTIES defaultHeap {};
	defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC rtDesc {};
	rtDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	rtDesc.Width = width_;
	rtDesc.Height = height_;
	rtDesc.DepthOrArraySize = 1;
	rtDesc.MipLevels = 1;
	rtDesc.Format = config_.colorFormat;
	rtDesc.SampleDesc.Count = 1;
	rtDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	rtDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

	ID3D12Resource* backBuffer = nullptr;
	if (FAILED(device_->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &rtDesc,
						    D3D12_RESOURCE_STATE_COMMON, nullptr,
						    IID_PPV_ARGS(&backBuffer)))) {
		return false;
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE rtv = abi::heapCpuStart(renderTargetHeap_);
	device_->CreateRenderTargetView(backBuffer, nullptr, rtv);
	backBuffers_.assign(1, backBuffer);

	UINT numRows = 0;
	UINT64 rowSizeBytes = 0;
	UINT64 totalBytes = 0;
	device_->GetCopyableFootprints(&rtDesc, 0, 1, 0, &readbackFootprint_, &numRows, &rowSizeBytes,
					 &totalBytes);

	D3D12_HEAP_PROPERTIES readbackHeap {};
	readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
	D3D12_RESOURCE_DESC readbackDesc {};
	readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	readbackDesc.Width = totalBytes;
	readbackDesc.Height = 1;
	readbackDesc.DepthOrArraySize = 1;
	readbackDesc.MipLevels = 1;
	readbackDesc.Format = DXGI_FORMAT_UNKNOWN;
	readbackDesc.SampleDesc.Count = 1;
	readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	if (FAILED(device_->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
						    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
						    IID_PPV_ARGS(&readbackBuffer_)))) {
		releaseSoftwareBackBuffer();
		return false;
	}
	void* mapped = nullptr;
	if (FAILED(readbackBuffer_->Map(0, nullptr, &mapped)) || mapped == nullptr) {
		releaseSoftwareBackBuffer();
		return false;
	}
	readbackMapped_ = static_cast<uint8_t*>(mapped);
	presentScratch_.resize(static_cast<std::size_t>(width_) * height_ * 4u);
	return true;
}

void Context::releaseSoftwareBackBuffer() noexcept
{
	if (readbackBuffer_ != nullptr && readbackMapped_ != nullptr) {
		readbackBuffer_->Unmap(0, nullptr);
		readbackMapped_ = nullptr;
	}
	release(readbackBuffer_);
	releaseBackBuffers();
	presentScratch_.clear();
}

bool Context::presentSoftwareXcb()
{
	if (xcbConnection_ == nullptr || backBuffers_.empty() || backBuffers_[0] == nullptr
	    || readbackBuffer_ == nullptr || readbackMapped_ == nullptr
	    || presentAllocator_ == nullptr || presentList_ == nullptr) {
		return false;
	}
	if (FAILED(presentAllocator_->Reset())) {
		return false;
	}
	if (FAILED(presentList_->Reset(presentAllocator_, nullptr))) {
		return false;
	}
	D3D12_RESOURCE_BARRIER toCopy {};
	toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	toCopy.Transition.pResource = backBuffers_[0];
	toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
	toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
	presentList_->ResourceBarrier(1, &toCopy);

	D3D12_TEXTURE_COPY_LOCATION src {};
	src.pResource = backBuffers_[0];
	src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	src.SubresourceIndex = 0;

	D3D12_TEXTURE_COPY_LOCATION dst {};
	dst.pResource = readbackBuffer_;
	dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	dst.PlacedFootprint = readbackFootprint_;
	presentList_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

	D3D12_RESOURCE_BARRIER toPresent {};
	toPresent.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	toPresent.Transition.pResource = backBuffers_[0];
	toPresent.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
	toPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
	presentList_->ResourceBarrier(1, &toPresent);

	if (FAILED(presentList_->Close())) {
		return false;
	}
	ID3D12CommandList* lists[1] = { presentList_ };
	commandQueue_->ExecuteCommandLists(1, lists);
	waitForGpu();

	const std::size_t tightPitch = static_cast<std::size_t>(width_) * 4u;
	const std::size_t srcPitch = readbackFootprint_.Footprint.RowPitch;
	const uint8_t* pixels = readbackMapped_;
	if (srcPitch != tightPitch) {
		if (presentScratch_.size() < tightPitch * height_) {
			presentScratch_.resize(tightPitch * height_);
		}
		for (unsigned row = 0; row < height_; ++row) {
			std::memcpy(presentScratch_.data() + static_cast<std::size_t>(row) * tightPitch,
				    readbackMapped_ + static_cast<std::size_t>(row) * srcPitch,
				    tightPitch);
		}
		pixels = presentScratch_.data();
	}

	auto* conn = static_cast<xcb_connection_t*>(xcbConnection_);
	const unsigned maxStripRows = std::max<unsigned>(
		1u, (64u * 1024u) / std::max<unsigned>(static_cast<unsigned>(tightPitch), 1u));
	for (unsigned y = 0; y < height_; y += maxStripRows) {
		const unsigned rows = std::min(maxStripRows, height_ - y);
		xcb_put_image(conn, XCB_IMAGE_FORMAT_Z_PIXMAP, xcbWindow_, xcbGc_,
			      static_cast<uint16_t>(width_), static_cast<uint16_t>(rows), 0,
			      static_cast<int16_t>(y), 0, xcbDepth_,
			      static_cast<uint32_t>(rows * tightPitch),
			      pixels + static_cast<std::size_t>(y) * tightPitch);
	}
	xcb_flush(conn);
	return true;
}
#endif

bool Context::createBackBuffers()
{
	const uint32_t count = config_.bufferCount < 2 ? 2u : config_.bufferCount;
	backBuffers_.assign(count, nullptr);

	D3D12_CPU_DESCRIPTOR_HANDLE handle = abi::heapCpuStart(renderTargetHeap_);
	for (uint32_t index = 0; index < count; ++index) {
		const HRESULT result = swapChain_->GetBuffer(index, IID_PPV_ARGS(&backBuffers_[index]));
		if (FAILED(result)) {
			releaseBackBuffers();
			return false;
		}
		device_->CreateRenderTargetView(backBuffers_[index], nullptr, handle);
		handle.ptr += renderTargetDescriptorSize_;
	}
	return true;
}

void Context::releaseBackBuffers() noexcept
{
	for (ID3D12Resource*& buffer : backBuffers_) {
		release(buffer);
	}
	backBuffers_.clear();
}

ID3D12Resource* Context::backBuffer(uint32_t index) const
{
	return index < backBuffers_.size() ? backBuffers_[index] : nullptr;
}

D3D12_CPU_DESCRIPTOR_HANDLE Context::renderTargetView(uint32_t index) const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle = abi::heapCpuStart(renderTargetHeap_);
	handle.ptr += static_cast<SIZE_T>(renderTargetDescriptorSize_) * index;
	return handle;
}

uint32_t Context::currentBackBufferIndex() const
{
	return swapChain_ != nullptr ? swapChain_->GetCurrentBackBufferIndex() : 0;
}

void Context::waitForGpu()
{
	if (commandQueue_ == nullptr || fence_ == nullptr || fenceEvent_ == nullptr) {
		return;
	}
	++fenceValue_;
	if (FAILED(commandQueue_->Signal(fence_, fenceValue_))) {
		return;
	}
	// Polling rather than `SetEventOnCompletion`: an implementation that owns its own event
	// objects (vkd3d-proton on a Linux host) never signals a Win32 handle created here.
	for (int spin = 0; fence_->GetCompletedValue() < fenceValue_; ++spin) {
		if (spin > 5000) {
			return;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

bool Context::present()
{
	if (config_.offscreen) {
		// Nothing to present: the caller renders into its own images.
		return true;
	}
#if defined(MH_KALDI_D3D_NATIVE)
	if (xcbConnection_ != nullptr) {
		return presentSoftwareXcb();
	}
#endif
	if (swapChain_ == nullptr) {
		return false;
	}
	const HRESULT result = swapChain_->Present(config_.vsync ? 1 : 0, 0);
	return SUCCEEDED(result);
}

bool Context::resize(unsigned width, unsigned height)
{
	if (width == 0 || height == 0) {
		return false;
	}
	if (config_.offscreen) {
		width_ = width;
		height_ = height;
		return true;
	}
#if defined(MH_KALDI_D3D_NATIVE)
	if (xcbConnection_ != nullptr) {
		waitForGpu();
		releaseSoftwareBackBuffer();
		width_ = width;
		height_ = height;
		return createSoftwareBackBuffer();
	}
#endif
	if (swapChain_ == nullptr) {
		return false;
	}
	waitForGpu();
	releaseBackBuffers();
	width_ = width;
	height_ = height;
	const HRESULT result = swapChain_->ResizeBuffers(config_.bufferCount < 2 ? 2 : config_.bufferCount,
													width_, height_, config_.colorFormat,
													DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH);
	if (FAILED(result)) {
		return false;
	}
	return createBackBuffers();
}

}
