/**
 * @file D3D12ExecutorResources.cpp
 * @brief Buffer, texture, sampler, image and framebuffer handlers for the D3D12 executor.
 */
#include "D3D12AbiShim.hpp"
#include "D3D12CommandExecutor.hpp"
#include "D3D12Modern.hpp"
#include <D3DUtil.hpp>
#include <algorithm>
#include <cstring>

namespace D3D12 {

namespace {

/** @brief Releases a COM pointer and nulls it. */
template <typename T>
void releaseCom(T*& object) noexcept
{
	if (object != nullptr) {
		object->Release();
		object = nullptr;
	}
}

/** @brief Mip extent on one axis, clamped to one texel. */
std::uint32_t mipExtent(std::uint32_t size, unsigned level) noexcept
{
	const std::uint32_t shifted = level >= 32 ? 0u : size >> level;
	return shifted == 0 ? 1u : shifted;
}

/** @brief True when @p format advertises @p required support bits. */
bool formatSupports(ID3D12Device* device, DXGI_FORMAT format,
		    D3D12_FORMAT_SUPPORT1 required) noexcept
{
	D3D12_FEATURE_DATA_FORMAT_SUPPORT data {};
	data.Format = format;
	return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data,
						      sizeof(data)))
		&& (data.Support1 & required) == required;
}

/** @brief True when @p format supports typed UAV stores. */
bool formatSupportsTypedUavStore(ID3D12Device* device, DXGI_FORMAT format) noexcept
{
	D3D12_FEATURE_DATA_FORMAT_SUPPORT data {};
	data.Format = format;
	return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data,
						      sizeof(data)))
		&& (data.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
}

/** @brief Heap properties for a heap type. */
D3D12_HEAP_PROPERTIES heapProps(D3D12_HEAP_TYPE type) noexcept
{
	D3D12_HEAP_PROPERTIES props {};
	props.Type = type;
	props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	props.CreationNodeMask = 1;
	props.VisibleNodeMask = 1;
	return props;
}

/** @brief Buffer resource description. */
D3D12_RESOURCE_DESC bufferDesc(std::uint64_t size) noexcept
{
	D3D12_RESOURCE_DESC desc {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = size;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_UNKNOWN;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	return desc;
}

/** @brief Builds a texture resource description. */
D3D12_RESOURCE_DESC textureDesc(TextureObject& object, bool renderTarget, bool depthTarget,
				bool unorderedAccess) noexcept
{
	D3D12_RESOURCE_DESC desc {};
	desc.Dimension = object.dimension;
	desc.Width = object.width;
	desc.Height = object.height;
	desc.DepthOrArraySize = static_cast<UINT16>(object.threeDimensional ? object.depth
									 : object.layers);
	desc.MipLevels = static_cast<UINT16>(object.levels);
	desc.Format = object.format;
	desc.SampleDesc.Count = static_cast<UINT>(object.samples);
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	if (renderTarget) {
		desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
	}
	if (depthTarget) {
		desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
	}
	if (unorderedAccess) {
		desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	}
	return desc;
}

/** @brief Carries a map callback through the readback callback's signature. */
struct MapAsReadContext {
	Kld::BufferMapCallback callback = nullptr;
	void* userData = nullptr;
};

/** @brief Adapts `BufferReadbackCallback` to `BufferMapCallback`. */
void mapAsReadTrampoline(const void* data, std::uint32_t size, void* userData)
{
	auto* context = static_cast<MapAsReadContext*>(userData);
	if (context != nullptr && context->callback != nullptr) {
		context->callback(const_cast<void*>(data), size, context->userData);
	}
}

} // namespace

void CommandExecutor::releaseTexture(TextureObject& object) noexcept
{
	retire(object.resource);
	for (auto& entry : object.tileHeaps) {
		retire(entry.second);
	}
	object.tileHeaps.clear();
}

Kld::HalStatus CommandExecutor::createBuffer(const Kld::OpCreateBufferObject& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer handle is zero or already in use");
	}
	if (op.size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a buffer needs a non-zero size");
	}
	const bool uniform = (op.policy & Kld::BUFFER_USAGE_UNIFORM) != 0;
	const std::uint64_t size = uniform ? D3D::alignUp(op.size, 256) : op.size;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = bufferDesc(size);
	if ((op.policy & Kld::BUFFER_USAGE_STORAGE) != 0) {
		desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	}
	D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
	if (op.data != nullptr) {
		initialState = D3D12_RESOURCE_STATE_COPY_DEST;
	}
	BufferObject object;
	object.size = op.size;
	object.policy = op.policy;
	object.state = initialState;
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 initialState, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(buffer) failed");
	}
	buffers_.emplace(op.id, object);
	if (op.data != nullptr) {
		// The initial state is COPY_DEST, so the staging copy below is the only barrier needed and
		// the executor tracks the result.
		ID3D12Resource* uploadResource = nullptr;
		std::uint64_t uploadOffset = 0;
		const Kld::HalStatus staged = stageUpload(op.data, op.size, uploadResource, uploadOffset);
		if (!staged.ok()) {
			return staged;
		}
		const Kld::HalStatus recording = ensureRecording();
		if (!recording.ok()) {
			return recording;
		}
		BufferObject& stored = buffers_[op.id];
		slot().list->CopyBufferRegion(stored.resource, 0, uploadResource, uploadOffset, op.size);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyBuffer(const Kld::OpDestroy& op)
{
	const auto found = buffers_.find(op.id);
	if (found == buffers_.end()) {
		return failInvalidHandle("buffer", op.id);
	}
	for (VertexBindingState& binding : vertexBindings_) {
		if (binding.buffer == op.id) {
			binding = VertexBindingState {};
		}
	}
	if (indexBinding_.buffer == op.id) {
		indexBinding_ = IndexBindingState {};
	}
	retire(found->second.resource);
	buffers_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeBuffer(const Kld::OpResizeBufferObject& op)
{
	BufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	if (op.size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a buffer needs a non-zero size");
	}
	const bool uniform = (object->policy & Kld::BUFFER_USAGE_UNIFORM) != 0;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = bufferDesc(uniform ? D3D::alignUp(op.size, 256) : op.size);
	if ((object->policy & Kld::BUFFER_USAGE_STORAGE) != 0) {
		desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	}
	ID3D12Resource* resized = nullptr;
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&resized)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(resize) failed");
	}
	retire(object->resource);
	object->resource = resized;
	object->size = op.size;
	object->state = D3D12_RESOURCE_STATE_COMMON;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateBuffer(const Kld::OpUpdateBufferObject& op)
{
	BufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	if (op.data == nullptr || op.offset > object->size || op.size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer update range is outside the buffer");
	}
	ID3D12Resource* uploadResource = nullptr;
	std::uint64_t uploadOffset = 0;
	Kld::HalStatus status = stageUpload(op.data, op.size, uploadResource, uploadOffset);
	if (!status.ok()) {
		return status;
	}
	status = transitionBuffer(*object, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	slot().list->CopyBufferRegion(object->resource, op.offset, uploadResource, uploadOffset, op.size);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::mapBuffer(const Kld::OpMapBufferObject& op)
{
	BufferObject* object = buffer(op.id);
	if (object == nullptr) {
		return failInvalidHandle("buffer", op.id);
	}
	if (op.callback == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "MapBuffer needs a callback");
	}
	// D3D12 has no mapping of device-local memory; the honest answer is either a staged readback
	// (for read-only maps) or a refusal that names the alternative.
	if (op.access == Kld::BufferMapAccess::ReadOnly) {
		// There is no mapping of device-local memory in D3D12, but a read-only map *is* a readback
		// with a different callback shape - so it is answered rather than refused.
		MapAsReadContext context { op.callback, op.userData };
		Kld::OpReadBuffer read {};
		read.buffer = op.id;
		read.offset = op.offset;
		read.size = op.size != 0 ? op.size : object->size - std::min(op.offset, object->size);
		read.callback = mapAsReadTrampoline;
		read.userData = &context;
		return readBuffer(read);
	}
	return failUnsupported("D3D12 has no persistent CPU mapping of a device-local buffer; use "
			       "UpdateBuffer for uploads and ReadBuffer for reads");
}

Kld::HalStatus CommandExecutor::createVertexArray(const Kld::OpCreateVertexArrayObject& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "vertex array handle is zero or already in use");
	}
	if (op.descriptor == nullptr || op.elementCount > op.descriptor->descriptors.size()) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the vertex array descriptor or element count is invalid");
	}
	// D3D12 has no vertex-array object: the input layout belongs to the PSO and is built from the
	// same descriptor at `CreatePipeline`.
	return Kld::HalOk;
}

namespace {

/** @brief Everything an upload needs, resolved for one subresource. */
struct UploadFootprint {
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout {};
	UINT rows = 0;
	UINT64 rowSize = 0;
	UINT64 total = 0;
};

} // namespace

Kld::HalStatus CommandExecutor::uploadTextureRegion(TextureObject& texture, const void* pixels,
						   std::uint8_t mipLevel, std::uint16_t layer,
						   std::uint16_t x, std::uint16_t y, std::uint16_t width,
						   std::uint16_t height, std::uint32_t bytesPerRow)
{
	if (pixels == nullptr || width == 0 || height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the upload has no pixel data");
	}
	if (texture.resource == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState, "the texture has no resource");
	}
	const D3D12_RESOURCE_DESC desc = abi::resourceDescription(texture.resource);
	const std::uint32_t subresource = static_cast<std::uint32_t>(mipLevel)
		+ texture.levels * static_cast<std::uint32_t>(layer);
	UploadFootprint footprint;
	context_.device()->GetCopyableFootprints(&desc, subresource, 1, 0, &footprint.layout,
						 &footprint.rows, &footprint.rowSize, &footprint.total);
	// A placed footprint's row pitch is 256-byte aligned, so the rows are re-packed before they go
	// into the upload ring; a direct memcpy of the caller's buffer would shear the image.
	const std::size_t pitch = footprint.layout.Footprint.RowPitch;
	std::vector<std::uint8_t> staged(pitch * height, 0);
	const std::size_t copyBytes = std::min<std::size_t>(bytesPerRow, pitch);
	for (std::uint32_t row = 0; row < height; ++row) {
		std::memcpy(staged.data() + row * pitch,
			    static_cast<const std::uint8_t*>(pixels) + static_cast<std::size_t>(row) * bytesPerRow,
			    copyBytes);
	}
	ID3D12Resource* uploadResource = nullptr;
	std::uint64_t uploadOffset = 0;
	Kld::HalStatus status = stageUpload(staged.data(), staged.size(), uploadResource, uploadOffset);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(texture, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	D3D12_TEXTURE_COPY_LOCATION destination {};
	destination.pResource = texture.resource;
	destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	destination.SubresourceIndex = subresource;
	D3D12_TEXTURE_COPY_LOCATION source {};
	source.pResource = uploadResource;
	source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	source.PlacedFootprint.Offset = uploadOffset;
	source.PlacedFootprint.Footprint = footprint.layout.Footprint;
	const D3D12_BOX box { x, y, 0, static_cast<UINT>(x + width), static_cast<UINT>(y + height), 1 };
	slot().list->CopyTextureRegion(&destination, x, y, 0, &source, &box);
	return Kld::HalOk;
}

namespace {

/** @brief Pixel size of one texel of @p format, or zero for a block-compressed format. */
std::uint32_t texelBytes(DXGI_FORMAT format) noexcept
{
	switch (format) {
		case DXGI_FORMAT_R8G8B8A8_UNORM:
		case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		case DXGI_FORMAT_B8G8R8A8_UNORM:
		case DXGI_FORMAT_R32_UINT:
		case DXGI_FORMAT_R32_FLOAT:
		case DXGI_FORMAT_D32_FLOAT:
			return 4;
		case DXGI_FORMAT_R16G16B16A16_FLOAT:
		case DXGI_FORMAT_R16G16_UNORM:
		case DXGI_FORMAT_R32G32_FLOAT:
			return 8;
		case DXGI_FORMAT_R32G32B32A32_FLOAT:
			return 16;
		case DXGI_FORMAT_R8_UNORM:
			return 1;
		case DXGI_FORMAT_R8G8_UNORM:
		case DXGI_FORMAT_R16_FLOAT:
		case DXGI_FORMAT_R16_UINT:
			return 2;
		default:
			return 0;
	}
}

} // namespace

Kld::HalStatus CommandExecutor::createTexture1D(const Kld::OpCreateTexture1D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested 1D texture format cannot be expressed in DXGI");
	}
	if (op.width == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 1D texture needs a non-zero width");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.dimension = D3D12_RESOURCE_DIMENSION_TEXTURE1D;
	object.width = op.width;
	object.height = 1;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(1D) failed");
	}
	textures_.emplace(op.id, object);
	TextureObject& stored = textures_[op.id];
	if (op.pixels != nullptr) {
		const Kld::HalStatus status = uploadTextureRegion(stored, op.pixels, 0, 0, 0, 0, op.width, 1,
							  op.width * 4u);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture2D(const Kld::OpCreateTexture2D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested 2D texture format cannot be expressed in DXGI");
	}
	if (op.feedbackMap != 0) {
		return failUnsupported("sampler feedback maps need the D3D12 Ultimate sampler feedback "
				       "tier and a paired map resource this executor does not create");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D texture needs non-zero extents");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	if (op.tiled) {
		if (op.pixels != nullptr) {
			return fail(Kld::HalStatusCode::InvalidCommand,
				    "a tiled texture must be created without initial pixels; map tiles with "
				    "BindTile");
		}
		if (tiledResourcesTier_ == 0) {
			return failUnsupported("this device does not report tiled-resource support "
					       "(D3D12_FEATURE_D3D12_OPTIONS::TiledResourcesTier)");
		}
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	object.tiled = op.tiled;
	const bool allowUav = !op.tiled
		&& formatSupports(context_.device(), format, D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)
		&& formatSupportsTypedUavStore(context_.device(), format);
	object.unorderedAccess = allowUav;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, allowUav);
	if (op.tiled) {
		desc.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
		if (FAILED(context_.device()->CreateReservedResource(&desc,
					D3D12_RESOURCE_STATE_COMMON, nullptr,
					IID_PPV_ARGS(&object.resource)))) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "CreateReservedResource(2D) failed");
		}
	} else if (FAILED(context_.device()->CreateCommittedResource(
				   &heap, D3D12_HEAP_FLAG_NONE, &desc,
				   D3D12_RESOURCE_STATE_COMMON, nullptr,
				   IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(2D) failed");
	}
	textures_.emplace(op.id, object);
	TextureObject& stored = textures_[op.id];
	if (op.pixels != nullptr) {
		const Kld::HalStatus status = uploadTextureRegion(stored, op.pixels, 0, 0, 0, 0, op.width,
							  op.height, op.width * 4u);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createCompressedTexture2D(const Kld::OpCreateCompressedTexture2D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested block-compressed format cannot be expressed in DXGI");
	}
	if (op.width == 0 || op.height == 0 || op.mipCount == 0 || op.mips == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a compressed texture needs extents, a mip count and a mip array");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipCount;
	object.compressed = true;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(BC) failed");
	}
	textures_.emplace(op.id, object);
	TextureObject& stored = textures_[op.id];
	for (std::uint8_t level = 0; level < op.mipCount; ++level) {
		const Kld::TextureMipData& mip = op.mips[level];
		if (mip.data == nullptr || mip.byteSize == 0) {
			return fail(Kld::HalStatusCode::InvalidCommand, "a compressed mip has no payload");
		}
		const std::uint32_t blocks =
			(mipExtent(op.width, level) + op.layout.blockWidth - 1) / op.layout.blockWidth;
		const Kld::HalStatus status = uploadTextureRegion(stored, mip.data, level, 0, 0, 0,
								  mip.width, mip.height,
								  blocks * op.layout.bytesPerBlock);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTextureFromDecodeTarget(
	const Kld::OpCreateTexture2DFromDecodeTarget& op)
{
	if (op.source == nullptr || op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the decode target or texture handle is invalid");
	}
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.source->getFormat());
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the decoded image format cannot be expressed in DXGI");
	}
	TextureUploadInfo info;
	std::vector<D3D12_SUBRESOURCE_DATA> subresources = makeSubresources(*op.source, info);
	if (subresources.empty()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the decode target has no frames");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.source->getFormat();
	object.width = info.width;
	object.height = info.height;
	object.levels = std::max<std::uint32_t>(info.levels, 1);
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(decode) failed");
	}
	textures_.emplace(op.id, object);
	TextureObject& stored = textures_[op.id];
	for (std::uint8_t level = 0; level < info.levels; ++level) {
		const Kld::HalStatus status = uploadTextureRegion(stored, subresources[level].pData,
								  level, 0, 0, 0,
								  static_cast<std::uint16_t>(mipExtent(info.width, level)),
								  static_cast<std::uint16_t>(mipExtent(info.height, level)),
								  subresources[level].RowPitch);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture3D(const Kld::OpCreateTexture3D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested 3D texture format cannot be expressed in DXGI");
	}
	if (op.width == 0 || op.height == 0 || op.depth == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 3D texture needs non-zero extents");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
	object.width = op.width;
	object.height = op.height;
	object.depth = op.depth;
	object.threeDimensional = true;
	object.storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	object.unorderedAccess = object.storage;
	object.levels = op.generateMipmaps
		? D3D::mipLevelCount(std::max({ op.width, op.height, op.depth }), 1) : 1;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, object.storage);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(3D) failed");
	}
	textures_.emplace(op.id, object);
	if (op.pixels != nullptr) {
		TextureObject& stored = textures_[op.id];
		const Kld::HalStatus status = uploadTextureRegion(stored, op.pixels, 0, 0, 0, 0, op.width,
								  op.height, op.width * 4u);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTextureCube(const Kld::OpCreateTextureCube& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested cube-map format cannot be expressed in DXGI");
	}
	if (op.size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a cube map needs a non-zero face size");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.size;
	object.height = op.size;
	object.layers = 6;
	object.cube = true;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(cube) failed");
	}
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture2DArray(const Kld::OpCreateTexture2DArray& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested array format cannot be expressed in DXGI");
	}
	if (op.width == 0 || op.height == 0 || op.layers == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a texture array needs extents and layers");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.layers = op.layers;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	object.arrayTexture = true;
	object.storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, false, false, object.storage);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(array) failed");
	}
	textures_.emplace(op.id, object);
	if (op.pixels != nullptr) {
		TextureObject& stored = textures_[op.id];
		const Kld::HalStatus status = uploadTextureRegion(stored, op.pixels, 0, 0, 0, 0, op.width,
								  op.height, op.width * 4u);
		if (!status.ok()) {
			return status;
		}
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyTexture(const Kld::OpDestroy& op)
{
	const auto found = textures_.find(op.id);
	if (found == textures_.end()) {
		return failInvalidHandle("texture", op.id);
	}
	releaseTexture(found->second);
	textures_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeTexture2D(const Kld::OpResizeTexture2D& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested resize format cannot be expressed in DXGI");
	}
	TextureObject replacement;
	replacement.format = format;
	replacement.euphemyFormat = op.format;
	replacement.width = op.width;
	replacement.height = op.height;
	replacement.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(replacement, false, false, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&replacement.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(resize) failed");
	}
	releaseTexture(*object);
	*object = replacement;
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateTexture2D(const Kld::OpUpdateTexture2D& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	const std::uint32_t bytesPerTexel = texelBytes(object->format);
	if (bytesPerTexel == 0) {
		return failUnsupported("the texture's format has no plain texel size; use the compressed "
				       "update path");
	}
	return uploadTextureRegion(*object, op.pixels, op.mipLevel, 0, op.x, op.y, op.width, op.height,
				   op.width * bytesPerTexel);
}

Kld::HalStatus CommandExecutor::updateCompressedTexture2D(
	const Kld::OpUpdateCompressedTexture2D& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (!object->compressed) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateCompressedTexture2D requires a block-compressed texture");
	}
	if (op.data == nullptr || op.byteSize == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the compressed update has no payload");
	}
	const std::uint32_t blocksPerRow = (op.width + op.layout.blockWidth - 1) / op.layout.blockWidth;
	return uploadTextureRegion(*object, op.data, op.mipLevel, 0, op.x, op.y, op.width, op.height,
				   blocksPerRow * op.layout.bytesPerBlock);
}

Kld::HalStatus CommandExecutor::updateTextureCubeFace(const Kld::OpUpdateTextureCubeFace& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (!object->cube) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateTextureCubeFace requires a cube map");
	}
	return uploadTextureRegion(*object, op.pixels, op.mipLevel, static_cast<std::uint16_t>(op.face),
				   op.x, op.y, op.width, op.height, op.width * 4u);
}

Kld::HalStatus CommandExecutor::updateTexture2DArray(const Kld::OpUpdateTexture2DArray& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->layers == 1 || op.layer >= object->layers) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the layer is outside the array");
	}
	return uploadTextureRegion(*object, op.pixels, op.mipLevel, op.layer, op.x, op.y, op.width,
				   op.height, op.width * 4u);
}

Kld::HalStatus CommandExecutor::blitTexture2D(const Kld::OpBlitTexture2D& op)
{
	TextureObject* source = texture(op.source);
	if (source == nullptr) {
		return failInvalidHandle("texture", op.source);
	}
	TextureObject* destination = texture(op.destination);
	if (destination == nullptr) {
		return failInvalidHandle("texture", op.destination);
	}
	if (source->format != destination->format) {
		return failUnsupported("CopyTextureRegion needs matching formats");
	}
	Kld::HalStatus status = transitionTexture(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	D3D12_TEXTURE_COPY_LOCATION sourceLocation {};
	sourceLocation.pResource = source->resource;
	sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	sourceLocation.SubresourceIndex = 0;
	D3D12_TEXTURE_COPY_LOCATION destinationLocation {};
	destinationLocation.pResource = destination->resource;
	destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	destinationLocation.SubresourceIndex = 0;
	const D3D12_BOX box { op.sourceX, op.sourceY, 0, static_cast<UINT>(op.sourceX + op.width),
			      static_cast<UINT>(op.sourceY + op.height), 1 };
	slot().list->CopyTextureRegion(&destinationLocation, op.destinationX, op.destinationY, 0,
				       &sourceLocation, &box);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::generateTextureMipmaps(const Kld::OpGenerateTextureMipmaps& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->levels <= 1) {
		return Kld::HalOk;
	}
	if (object->tiled) {
		return failUnsupported("mip generation on a tiled (sparse) texture needs every mip "
				       "level mapped and is not supported yet");
	}
	if (!object->unorderedAccess) {
		return failUnsupported("mip generation needs a texture created with "
				       "ALLOW_UNORDERED_ACCESS; create it with generateMipmaps enabled "
				       "and a format that supports typed UAV stores");
	}
	if (!formatSupports(context_.device(), object->format,
			    D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)
	    || !formatSupportsTypedUavStore(context_.device(), object->format)) {
		return failUnsupported("this texture format cannot be both sampled and written "
				       "through a typed UAV for mip generation");
	}
	Kld::HalStatus status = ensureMipPipeline();
	if (!status.ok()) {
		return status;
	}
	// A single resource cannot be in a read state and a write state at once in the legacy
	// D3D12 state model, so both mips are bound as UAVs: u0 reads the previous level and u1
	// writes the new one, with the whole resource in UNORDERED_ACCESS.
	status = transitionTexture(*object, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	if (!status.ok()) {
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		return status;
	}
	ID3D12GraphicsCommandList* list = slot().list;
	list->SetComputeRootSignature(rootSignature_);
	list->SetPipelineState(mipPipeline_);
	for (std::uint32_t level = 1; level < object->levels; ++level) {
		// Keep the helper descriptors in the upper part of the UAV ring (16..): the bind
		// path uses only the first eight UAV slots.
		const std::uint32_t uavSlot = 16u + 2u * (level - 1);
		const D3D12_CPU_DESCRIPTOR_HANDLE srcUav = descriptorAt(3, uavSlot, "mip source");
		const D3D12_CPU_DESCRIPTOR_HANDLE dstUav = descriptorAt(3, uavSlot + 1u,
									 "mip destination");
		if (srcUav.ptr == 0 || dstUav.ptr == 0) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "the per-frame descriptor ring cannot hold the mip descriptors");
		}
		D3D12_UNORDERED_ACCESS_VIEW_DESC srcDesc {};
		srcDesc.Format = object->format;
		srcDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		srcDesc.Texture2D.MipSlice = level - 1;
		srcDesc.Texture2D.PlaneSlice = 0;
		context_.device()->CreateUnorderedAccessView(object->resource, nullptr, &srcDesc, srcUav);
		D3D12_UNORDERED_ACCESS_VIEW_DESC dstDesc {};
		dstDesc.Format = object->format;
		dstDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		dstDesc.Texture2D.MipSlice = level;
		dstDesc.Texture2D.PlaneSlice = 0;
		context_.device()->CreateUnorderedAccessView(object->resource, nullptr, &dstDesc, dstUav);
		D3D12_GPU_DESCRIPTOR_HANDLE table3 = rangeStartGpu(frameSlot_, 3);
		table3.ptr += static_cast<UINT64>(uavSlot) * descriptorSizes_[0];
		list->SetComputeRootDescriptorTable(0, rangeStartGpu(frameSlot_, 0));
		list->SetComputeRootDescriptorTable(1, rangeStartGpu(frameSlot_, 1));
		list->SetComputeRootDescriptorTable(2, rangeStartGpu(frameSlot_, 2));
		list->SetComputeRootDescriptorTable(3, table3);
		const std::uint32_t width = mipExtent(object->width, level);
		const std::uint32_t height = mipExtent(object->height, level);
		list->Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::bindTile(const Kld::OpBindTile& op)
{
	TextureObject* object = texture(op.texture);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.texture);
	}
	if (!object->tiled) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "BindTile requires a texture created with tiled enabled");
	}
	if (tiledResourcesTier_ == 0) {
		return failUnsupported("this device does not report tiled-resource support "
				       "(D3D12_FEATURE_D3D12_OPTIONS::TiledResourcesTier)");
	}
	if (op.mipLevel >= object->levels || op.arrayLayer >= object->layers) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the tiled subresource coordinates are outside the texture");
	}
	const std::uint32_t subresource = static_cast<std::uint32_t>(op.mipLevel)
		+ object->levels * static_cast<std::uint32_t>(op.arrayLayer);
	UINT totalTiles = 0;
	D3D12_PACKED_MIP_INFO packedMips {};
	D3D12_TILE_SHAPE tileShape {};
	UINT tilingCount = 1;
	D3D12_SUBRESOURCE_TILING tiling {};
	context_.device()->GetResourceTiling(object->resource, &totalTiles, &packedMips,
					     &tileShape, &tilingCount, subresource, &tiling);
	if (tilingCount == 0) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "GetResourceTiling returned no tiling for the subresource");
	}
	if (op.mipLevel >= packedMips.NumStandardMips && packedMips.NumPackedMips > 0) {
		return failUnsupported("tiles in the packed tail of a tiled mip chain cannot be "
				       "mapped individually");
	}
	if (op.x >= tiling.WidthInTiles || op.y >= tiling.HeightInTiles) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the tile column or row is outside the mip");
	}
	const std::uint64_t key = (static_cast<std::uint64_t>(op.mipLevel) << 48)
		| (static_cast<std::uint64_t>(op.arrayLayer) << 32)
		| (static_cast<std::uint64_t>(op.x) << 16)
		| static_cast<std::uint64_t>(op.y);
	const D3D12_TILED_RESOURCE_COORDINATE coordinate {
		static_cast<UINT>(op.x), static_cast<UINT>(op.y), 0, subresource
	};
	const D3D12_TILE_REGION_SIZE region { 1, TRUE, 1, 1, 1 };
	const UINT heapOffsets[1] = { 0 };
	const UINT tileCounts[1] = { 1 };
	auto oldHeap = object->tileHeaps.find(key);
	if (op.sourceBuffer == 0) {
		const D3D12_TILE_RANGE_FLAGS flags[1] = { D3D12_TILE_RANGE_FLAG_NULL };
		modern::updateTileMappings(context_.commandQueue(), object->resource, 1,
					   &coordinate, &region, nullptr, 1, flags,
					   heapOffsets, tileCounts,
					   D3D12_TILE_MAPPING_FLAG_NONE);
		if (oldHeap != object->tileHeaps.end()) {
			retire(oldHeap->second);
			object->tileHeaps.erase(oldHeap);
		}
		return Kld::HalOk;
	}
	BufferObject* source = buffer(op.sourceBuffer);
	if (source == nullptr) {
		return failInvalidHandle("buffer", op.sourceBuffer);
	}
	constexpr std::uint64_t tileBytes = 65536ull;
	if (op.sourceOffset > source->size
	    || static_cast<std::uint64_t>(source->size) - op.sourceOffset < tileBytes) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the source buffer does not contain a complete 64 KiB tile at the "
			    "requested offset");
	}
	if ((op.sourceOffset % tileBytes) != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the source buffer offset for a tile must be 64 KiB aligned");
	}
	D3D12_HEAP_DESC heapDesc {};
	heapDesc.SizeInBytes = tileBytes;
	heapDesc.Properties = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	heapDesc.Alignment = 0;
	heapDesc.Flags = D3D12_HEAP_FLAG_NONE;
	ID3D12Heap* heap = nullptr;
	if (FAILED(context_.device()->CreateHeap(&heapDesc, IID_PPV_ARGS(&heap)))) {
		return fail(Kld::HalStatusCode::AllocationFailed,
			    "CreateHeap for a tiled-resource tile failed");
	}
	const D3D12_TILE_RANGE_FLAGS flags[1] = { D3D12_TILE_RANGE_FLAG_NONE };
	modern::updateTileMappings(context_.commandQueue(), object->resource, 1, &coordinate,
				   &region, heap, 1, flags, heapOffsets, tileCounts,
				   D3D12_TILE_MAPPING_FLAG_NONE);
	Kld::HalStatus status = transitionTexture(*object, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		retire(heap);
		return status;
	}
	status = transitionBuffer(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		retire(heap);
		return status;
	}
	status = ensureRecording();
	if (!status.ok()) {
		retire(heap);
		return status;
	}
	slot().list->CopyTiles(object->resource, &coordinate, &region, source->resource,
			       op.sourceOffset,
			       D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
	if (oldHeap != object->tileHeaps.end()) {
		retire(oldHeap->second);
		oldHeap->second = heap;
	} else {
		object->tileHeaps.emplace(key, heap);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createSampler(const Kld::OpCreateSampler& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "sampler handle is zero or already in use");
	}
	const auto filter = [](Kld::SamplerFiltering value) {
		switch (value) {
			case Kld::SamplerFiltering::NEAREST: return D3D12_FILTER_MIN_MAG_MIP_POINT;
			case Kld::SamplerFiltering::LINEAR: return D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			case Kld::SamplerFiltering::NEAREST_MIPMAP_NEAREST:
				return D3D12_FILTER_MIN_MAG_MIP_POINT;
			case Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST:
				return D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			case Kld::SamplerFiltering::NEAREST_MIPMAP_LINEAR:
				return D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR;
			case Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR:
				return D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		}
		return D3D12_FILTER_MIN_MAG_MIP_LINEAR;
	};
	const auto wrap = [](Kld::SamplerWrapping value) {
		switch (value) {
			case Kld::SamplerWrapping::CLAMP_TO_EDGE: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			case Kld::SamplerWrapping::CLAMP_TO_BORDER: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
			case Kld::SamplerWrapping::MIRRORED_REPEAT: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
			case Kld::SamplerWrapping::REPEAT: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		}
		return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	};
	SamplerObject object;
	object.desc.Filter = filter(op.filtering);
	if (op.maxAnisotropy > 1.0f) {
		object.desc.Filter = D3D12_FILTER_ANISOTROPIC;
	}
	object.desc.AddressU = wrap(op.wrapping[0]);
	object.desc.AddressV = wrap(op.wrapping[1]);
	object.desc.AddressW = wrap(op.wrapping[2]);
	object.desc.MipLODBias = op.lodBias;
	object.desc.MaxAnisotropy = std::max<UINT>(1, static_cast<UINT>(op.maxAnisotropy));
	object.desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
	object.desc.MinLOD = op.minLod;
	object.desc.MaxLOD = op.maxLod > 0.0f ? op.maxLod : D3D12_FLOAT32_MAX;
	samplers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroySampler(const Kld::OpDestroy& op)
{
	const auto found = samplers_.find(op.id);
	if (found == samplers_.end()) {
		return failInvalidHandle("sampler", op.id);
	}
	samplers_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createImage2D(const Kld::OpCreateImage2D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested image format cannot be expressed in DXGI");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "an image needs non-zero extents");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	object.renderable = (op.usage & Kld::IMAGE_USAGE_COLOR_ATTACHMENT) != 0;
	object.depthTarget = D3D::isDepthFormat(op.format)
		|| (op.usage & Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT) != 0;
	object.storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	object.sampleable = !object.depthTarget;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, object.renderable, object.depthTarget,
					       object.storage);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(image) failed");
	}
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeImage2D(const Kld::OpResizeImage2D& op)
{
	TextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	// Recreate through the same path so the flags stay in step with the declared usage.
	const Kld::OpCreateImage2D recreate { op.id, op.format, op.width, op.height, op.mipLevels,
					      op.usage };
	releaseTexture(*object);
	images_.erase(op.id);
	return createImage2D(recreate);
}

Kld::HalStatus CommandExecutor::createMultisampledImage2D(
	const Kld::OpCreateMultisampledImage2D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested image format cannot be expressed in DXGI");
	}
	if (op.width == 0 || op.height == 0 || op.samples == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a multisampled image needs extents and a sample count");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "image handle is zero or already in use");
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.samples = op.samples;
	object.depthTarget = D3D::isDepthFormat(op.format);
	object.renderable = !object.depthTarget;
	object.sampleable = false;
	D3D12_HEAP_PROPERTIES heap = heapProps(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_RESOURCE_DESC desc = textureDesc(object, object.renderable, object.depthTarget, false);
	if (FAILED(context_.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
							 D3D12_RESOURCE_STATE_COMMON, nullptr,
							 IID_PPV_ARGS(&object.resource)))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateCommittedResource(MSAA) failed");
	}
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateImage2D(const Kld::OpUpdateImage2D& op)
{
	TextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	if (object->samples > 1) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "a multisampled image cannot be written by a copy");
	}
	return uploadTextureRegion(*object, op.pixels, op.mipLevel, 0, op.x, op.y, op.width, op.height,
				   op.width * 4u);
}

Kld::HalStatus CommandExecutor::blitImage2D(const Kld::OpBlitImage2D& op)
{
	TextureObject* source = image(op.source);
	if (source == nullptr) {
		return failInvalidHandle("image", op.source);
	}
	TextureObject* destination = image(op.destination);
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destination);
	}
	Kld::HalStatus status = transitionTexture(*source, D3D12_RESOURCE_STATE_COPY_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(*destination, D3D12_RESOURCE_STATE_COPY_DEST);
	if (!status.ok()) {
		return status;
	}
	D3D12_TEXTURE_COPY_LOCATION sourceLocation {};
	sourceLocation.pResource = source->resource;
	sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	sourceLocation.SubresourceIndex = 0;
	D3D12_TEXTURE_COPY_LOCATION destinationLocation {};
	destinationLocation.pResource = destination->resource;
	destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	destinationLocation.SubresourceIndex = 0;
	const D3D12_BOX box { op.sourceX, op.sourceY, 0, static_cast<UINT>(op.sourceX + op.width),
			      static_cast<UINT>(op.sourceY + op.height), 1 };
	slot().list->CopyTextureRegion(&destinationLocation, op.destinationX, op.destinationY, 0,
				       &sourceLocation, &box);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resolveImage2D(const Kld::OpResolveImage2D& op)
{
	TextureObject* source = image(op.source);
	if (source == nullptr) {
		return failInvalidHandle("image", op.source);
	}
	TextureObject* destination = image(op.destination);
	if (destination == nullptr) {
		return failInvalidHandle("image", op.destination);
	}
	if (source->samples == 1) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "ResolveImage2D needs a multisampled source image");
	}
	if (destination->samples != 1) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the resolve destination must be a single-sample image");
	}
	if (source->format != destination->format) {
		return failUnsupported("ResolveSubresource needs matching formats");
	}
	Kld::HalStatus status = transitionTexture(*source, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
	if (!status.ok()) {
		return status;
	}
	status = transitionTexture(*destination, D3D12_RESOURCE_STATE_RESOLVE_DEST);
	if (!status.ok()) {
		return status;
	}
	// ResolveSubresource resolves both colour and depth/stencil subresources; depth takes the
	// first sample, matching the portable OpResolveImage2D contract.
	slot().list->ResolveSubresource(destination->resource, 0, source->resource, 0,
					destination->format);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyImage(const Kld::OpDestroyImage& op)
{
	const auto found = images_.find(op.id);
	if (found == images_.end()) {
		return failInvalidHandle("image", op.id);
	}
	// A framebuffer that referenced this image keeps its descriptor handles, so it is invalidated
	// rather than left pointing at a released resource.
	for (auto entry = framebuffers_.begin(); entry != framebuffers_.end();) {
		bool references = entry->second.depthImage == op.id;
		for (Kld::HandleId colorImage : entry->second.colorImages) {
			references = references || colorImage == op.id;
		}
		if (references) {
			entry = framebuffers_.erase(entry);
		} else {
			++entry;
		}
	}
	releaseTexture(found->second);
	images_.erase(found);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createFramebuffer(const Kld::OpCreateFramebuffer& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "framebuffer handle is zero or already in use");
	}
	if (op.attachments == nullptr && op.attachmentCount != 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the attachment array is null");
	}
	FramebufferObject object;
	object.width = op.width;
	object.height = op.height;
	object.samples = 1;
	std::vector<TextureObject*> colors;
	TextureObject* depth = nullptr;
	for (std::uint32_t index = 0; index < op.attachmentCount; ++index) {
		const Kld::FramebufferAttachment& attachment = op.attachments[index];
		TextureObject* target = image(attachment.image);
		if (target == nullptr) {
			return failInvalidHandle("image", attachment.image);
		}
		if (target->samples > 1) {
			object.samples = target->samples;
		}
		switch (attachment.role) {
			case Kld::FramebufferAttachmentRole::Color:
				if (!target->renderable) {
					return fail(Kld::HalStatusCode::InvalidResourceState,
						    "the image was not created with COLOR_ATTACHMENT usage");
				}
				if (object.colorImages.size() <= attachment.colorAttachmentIndex) {
					object.colorImages.resize(attachment.colorAttachmentIndex + 1, 0);
					colors.resize(attachment.colorAttachmentIndex + 1, nullptr);
				}
				object.colorImages[attachment.colorAttachmentIndex] = attachment.image;
				colors[attachment.colorAttachmentIndex] = target;
				break;
			case Kld::FramebufferAttachmentRole::Depth:
			case Kld::FramebufferAttachmentRole::Stencil:
			case Kld::FramebufferAttachmentRole::DepthStencil:
				if (!target->depthTarget) {
					return fail(Kld::HalStatusCode::InvalidResourceState,
						    "the image was not created with DEPTH_STENCIL_ATTACHMENT usage");
				}
				object.depthImage = attachment.image;
				depth = target;
				break;
		}
	}
	// Views live in the persistent RTV/DSV heaps: they are stable for the image's lifetime and the
	// heaps are large enough for a frame graph's working set (an exhausted heap is an error, not
	// a wrap-around).
	for (TextureObject* color : colors) {
		if (color == nullptr) {
			object.colorViews.push_back(D3D12_CPU_DESCRIPTOR_HANDLE {});
			object.colorFormats.push_back(DXGI_FORMAT_UNKNOWN);
			continue;
		}
		if (renderTargetsUsed_ >= renderTargetCapacity) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "the framebuffer RTV heap is exhausted (256 views)");
		}
		D3D12_CPU_DESCRIPTOR_HANDLE handle =
			abi::heapCpuStart(renderTargetHeap_);
		handle.ptr += static_cast<SIZE_T>(renderTargetsUsed_++) * renderTargetSize_;
		context_.device()->CreateRenderTargetView(color->resource, nullptr, handle);
		object.colorViews.push_back(handle);
		object.colorFormats.push_back(color->format);
	}
	if (depth != nullptr) {
		if (depthStencilsUsed_ >= depthStencilCapacity) {
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "the framebuffer DSV heap is exhausted (64 views)");
		}
		object.depthView = abi::heapCpuStart(depthStencilHeap_);
		object.depthView.ptr += static_cast<SIZE_T>(depthStencilsUsed_++) * depthStencilSize_;
		context_.device()->CreateDepthStencilView(depth->resource, nullptr, object.depthView);
		object.depthFormat = depth->format;
	}
	framebuffers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyFramebuffer(const Kld::OpDestroyFramebuffer& op)
{
	const auto found = framebuffers_.find(op.id);
	if (found == framebuffers_.end()) {
		return failInvalidHandle("framebuffer", op.id);
	}
	if (boundFramebuffer_ == op.id) {
		boundFramebuffer_ = Kld::DefaultFramebuffer;
	}
	framebuffers_.erase(found);
	return Kld::HalOk;
}

}
