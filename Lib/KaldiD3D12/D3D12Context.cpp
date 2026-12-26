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
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <string>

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

	if (!createBackBuffers()) {
		throw std::runtime_error("D3D12Context: the back-buffer render target views could not be created");
	}
}

Context::~Context()
{
	if (device_ != nullptr && commandQueue_ != nullptr && fence_ != nullptr) {
		waitForGpu();
	}
	releaseBackBuffers();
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
