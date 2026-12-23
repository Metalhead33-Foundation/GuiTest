/**
 * @file D3D11ExecutorResources.cpp
 * @brief Buffer, texture, sampler, image and framebuffer handlers for the D3D11 executor.
 */
#include "D3D11CommandExecutor.hpp"
#include "D3D11Util.hpp"
#include <D3DUtil.hpp>
#include <algorithm>
#include <cstring>

namespace D3D11 {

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

/** @brief D3D11 bind flags, usage and CPU access for a `Kld::BufferUsage` bitmask. */
struct BufferPlan {
	UINT bindFlags = 0;
	D3D11_USAGE usage = D3D11_USAGE_DEFAULT;
	UINT cpuAccess = 0;
};

BufferPlan planBuffer(std::uint32_t policy) noexcept
{
	BufferPlan plan;
	if ((policy & (Kld::BUFFER_USAGE_VERTEX | Kld::BUFFER_USAGE_INDEX)) != 0) {
		plan.bindFlags |= D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER;
	}
	if ((policy & Kld::BUFFER_USAGE_UNIFORM) != 0) {
		plan.bindFlags |= D3D11_BIND_CONSTANT_BUFFER;
	}
	if ((policy & Kld::BUFFER_USAGE_STORAGE) != 0) {
		plan.bindFlags |= D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
	}
	if ((policy & Kld::BUFFER_USAGE_INDIRECT) != 0) {
		// D3D11 has no bind flag for an indirect argument buffer; it is a plain buffer read by
		// `ExecuteIndirect`-style draws, which D3D11 spells DrawInstancedIndirect(buffer).
		plan.bindFlags |= 0;
	}
	if ((policy & Kld::BUFFER_USAGE_READBACK) != 0) {
		plan.usage = D3D11_USAGE_STAGING;
		plan.cpuAccess = D3D11_CPU_ACCESS_READ;
		plan.bindFlags = 0;
	}
	if (plan.bindFlags == 0 && plan.usage == D3D11_USAGE_DEFAULT) {
		// A transfer/indirect buffer still needs a bind flag to be usable as a copy target or a
		// draw argument; SHADER_RESOURCE is the least surprising choice.
		plan.bindFlags = D3D11_BIND_SHADER_RESOURCE;
	}
	return plan;
}

/** @brief Creates a typed SRV for @p resource. */
ID3D11ShaderResourceView* createSrv(ID3D11Device* device, ID3D11Resource* resource,
				   const D3D11_SHADER_RESOURCE_VIEW_DESC* desc) noexcept
{
	ID3D11ShaderResourceView* view = nullptr;
	if (device == nullptr || resource == nullptr) {
		return nullptr;
	}
	if (FAILED(device->CreateShaderResourceView(resource, desc, &view))) {
		return nullptr;
	}
	return view;
}

} // namespace

void CommandExecutor::releaseTexture(TextureObject& object) noexcept
{
	for (auto& entry : object.layerUavs) {
		releaseCom(entry.second);
	}
	object.layerUavs.clear();
	releaseCom(object.uav);
	releaseCom(object.dsv);
	releaseCom(object.rtv);
	releaseCom(object.srv);
	releaseCom(object.resource);
}

Kld::HalStatus CommandExecutor::createBuffer(const Kld::OpCreateBufferObject& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer handle is zero or already in use");
	}
	if (op.size == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a buffer needs a non-zero size");
	}
	const BufferPlan plan = planBuffer(op.policy);
	D3D11_BUFFER_DESC desc {};
	// Constant buffers are addressed in 16-byte registers, so their size is rounded up.
	desc.ByteWidth = (plan.bindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0
			 ? static_cast<UINT>(D3D::alignUp(op.size, 16))
			 : op.size;
	desc.Usage = plan.usage;
	desc.BindFlags = plan.bindFlags;
	desc.CPUAccessFlags = plan.cpuAccess;
	desc.MiscFlags = (plan.bindFlags & D3D11_BIND_UNORDERED_ACCESS) != 0
			 ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS
			 : 0;
	desc.StructureByteStride = 0;
	D3D11_SUBRESOURCE_DATA initial {};
	initial.pSysMem = op.data;
	BufferObject object;
	object.size = op.size;
	object.policy = op.policy;
	object.staging = plan.usage == D3D11_USAGE_STAGING;
	if (FAILED(context_.device()->CreateBuffer(&desc, op.data != nullptr ? &initial : nullptr,
						  &object.buffer))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateBuffer failed");
	}
	buffers_.emplace(op.id, object);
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
	releaseCom(found->second.buffer);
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
	const BufferPlan plan = planBuffer(object->policy);
	D3D11_BUFFER_DESC desc {};
	desc.ByteWidth = (plan.bindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0
			 ? static_cast<UINT>(D3D::alignUp(op.size, 16))
			 : op.size;
	desc.Usage = plan.usage;
	desc.BindFlags = plan.bindFlags;
	desc.CPUAccessFlags = plan.cpuAccess;
	desc.MiscFlags = (plan.bindFlags & D3D11_BIND_UNORDERED_ACCESS) != 0
			 ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS
			 : 0;
	ID3D11Buffer* resized = nullptr;
	if (FAILED(context_.device()->CreateBuffer(&desc, nullptr, &resized))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateBuffer (resize) failed");
	}
	releaseCom(object->buffer);
	object->buffer = resized;
	object->size = op.size;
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
	if (object->staging) {
		// A staging buffer is written through Map, not UpdateSubresource.
		D3D11_MAPPED_SUBRESOURCE mapped {};
		if (FAILED(context_.deviceContext()->Map(object->buffer, 0, D3D11_MAP_WRITE, 0, &mapped))) {
			return fail(Kld::HalStatusCode::BackendError, "Map(staging) failed");
		}
		std::memcpy(static_cast<std::uint8_t*>(mapped.pData) + op.offset, op.data, op.size);
		context_.deviceContext()->Unmap(object->buffer, 0);
		return Kld::HalOk;
	}
	const D3D11_BOX box { op.offset, 0, 0, op.offset + op.size, 1, 1 };
	context_.deviceContext()->UpdateSubresource(object->buffer, 0, &box, op.data, op.size, 0);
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
	const std::uint32_t size = op.size != 0 ? op.size
						 : object->size - std::min(op.offset, object->size);
	if (op.offset > object->size || size > object->size - op.offset) {
		return fail(Kld::HalStatusCode::InvalidCommand, "buffer map range is outside the buffer");
	}
	D3D11_MAP mode = toD3D11Map(op.access);
	// A default-usage buffer cannot be mapped; a persistent staging copy is not what the HAL
	// promises either, so the request is refused with the reason instead of silently no-oping.
	if (!object->staging && object->policy != 0) {
		D3D11_BUFFER_DESC desc {};
		object->buffer->GetDesc(&desc);
		if (desc.Usage == D3D11_USAGE_DEFAULT) {
			if (op.access == Kld::BufferMapAccess::ReadOnly) {
				return failUnsupported("mapping a device-local buffer for reading needs ReadBuffer");
			}
			// A write-only map of a GPU buffer is exactly `UpdateSubresource`; a discard map is
			// not something a default buffer supports.
			return failUnsupported("mapping a device-local buffer needs a dynamic or staging "
					       "buffer; use UpdateBuffer for a one-shot upload");
		}
		mode = toD3D11Map(op.access);
	}
	D3D11_MAPPED_SUBRESOURCE mapped {};
	if (FAILED(context_.deviceContext()->Map(object->buffer, 0, mode, 0, &mapped))) {
		return fail(Kld::HalStatusCode::BackendError, "Map failed");
	}
	op.callback(static_cast<std::uint8_t*>(mapped.pData) + op.offset, size, op.userData);
	context_.deviceContext()->Unmap(object->buffer, 0);
	return Kld::HalOk;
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
	// D3D11 has no vertex-array object: the input layout lives in the pipeline and is created
	// from the same `Kld::VertexDescriptor` there. The handle is reserved so a stream that creates
	// one still runs, and the layout itself is built at `CreatePipeline`.
	return Kld::HalOk;
}


namespace {

/** @brief One 2D resource description, shared by the plain, compressed, cube and array paths. */
struct Texture2DPlan {
	D3D11_TEXTURE2D_DESC desc {};
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

/** @brief Builds a 2D resource description. */
Texture2DPlan planTexture2D(std::uint32_t width, std::uint32_t height, std::uint32_t layers,
			   std::uint32_t levels, DXGI_FORMAT format, bool cube, bool renderable,
			   bool depth, UINT sampleCount) noexcept
{
	Texture2DPlan plan;
	plan.format = format;
	plan.desc.Width = width;
	plan.desc.Height = height;
	plan.desc.MipLevels = levels;
	plan.desc.ArraySize = layers;
	plan.desc.Format = format;
	plan.desc.SampleDesc.Count = sampleCount == 0 ? 1u : sampleCount;
	plan.desc.SampleDesc.Quality = 0;
	plan.desc.Usage = D3D11_USAGE_DEFAULT;
	plan.desc.BindFlags = depth ? D3D11_BIND_DEPTH_STENCIL
				    : (renderable ? D3D11_BIND_RENDER_TARGET
						  : D3D11_BIND_SHADER_RESOURCE);
	if (!depth) {
		plan.desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
	}
	plan.desc.CPUAccessFlags = 0;
	plan.desc.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
	if (levels > 1 && !depth) {
		plan.desc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
	}
	return plan;
}

/** @brief Binds the views a freshly created 2D resource needs. */
void buildTexture2DViews(ID3D11Device* device, TextureObject& object, bool cube, bool renderable,
			 bool depth, bool storage) noexcept
{
	if (!depth) {
		object.srv = createSrv(device, object.resource, nullptr);
	}
	if (renderable && !depth) {
		ID3D11RenderTargetView* view = nullptr;
		if (SUCCEEDED(device->CreateRenderTargetView(object.resource, nullptr, &view))) {
			object.rtv = view;
		}
	}
	if (depth) {
		ID3D11DepthStencilView* view = nullptr;
		if (SUCCEEDED(device->CreateDepthStencilView(object.resource, nullptr, &view))) {
			object.dsv = view;
		}
	}
	if (storage) {
		ID3D11UnorderedAccessView* view = nullptr;
		if (SUCCEEDED(device->CreateUnorderedAccessView(object.resource, nullptr, &view))) {
			object.uav = view;
		}
	}
	(void)cube;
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
	D3D11_TEXTURE1D_DESC desc {};
	desc.Width = op.width;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = format;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA initial {};
	initial.pSysMem = op.pixels;
	initial.SysMemPitch = op.width * 4u;
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = 1;
	ID3D11Texture1D* texture1D = nullptr;
	if (FAILED(context_.device()->CreateTexture1D(&desc, op.pixels != nullptr ? &initial : nullptr,
						      &texture1D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture1D failed");
	}
	object.resource = texture1D;
	object.srv = createSrv(context_.device(), object.resource, nullptr);
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTexture2D(const Kld::OpCreateTexture2D& op)
{
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.format);
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested 2D texture format cannot be expressed in DXGI");
	}
	if (op.tiled) {
		return failUnsupported("tiled (sparse) textures need a tile-mapping path this executor "
				       "does not have; create a dense texture instead");
	}
	if (op.feedbackMap != 0) {
		return failUnsupported("sampler feedback maps have no Direct3D 11 equivalent");
	}
	if (op.width == 0 || op.height == 0) {
		return fail(Kld::HalStatusCode::InvalidCommand, "a 2D texture needs non-zero extents");
	}
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "texture handle is zero or already in use");
	}
	const std::uint32_t levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const Texture2DPlan plan = planTexture2D(op.width, op.height, 1, levels, format, false, false,
						 false, 1);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = levels;
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D failed");
	}
	object.resource = texture2D;
	buildTexture2DViews(context_.device(), object, false, false, false, false);
	if (op.pixels != nullptr) {
		const std::uint32_t pitch = op.width * 4u;
		context_.deviceContext()->UpdateSubresource(object.resource, 0, nullptr, op.pixels, pitch, 0);
	}
	if (op.generateMipmaps && levels > 1 && object.srv != nullptr) {
		context_.deviceContext()->GenerateMips(object.srv);
	}
	textures_.emplace(op.id, object);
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
	const Texture2DPlan plan = planTexture2D(op.width, op.height, 1, op.mipCount, format, false,
						 false, false, 1);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = op.mipCount;
	object.compressed = true;
	// Block-compressed uploads go through `UpdateSubresource` with a block-row pitch, so the
	// initial data has to be supplied in the same order the HAL hands the mips over: one call per
	// level, because D3D11's initial-data array needs every level at once.
	std::vector<D3D11_SUBRESOURCE_DATA> initial(op.mipCount);
	for (std::uint8_t level = 0; level < op.mipCount; ++level) {
		const Kld::TextureMipData& mip = op.mips[level];
		if (mip.data == nullptr || mip.byteSize == 0) {
			return fail(Kld::HalStatusCode::InvalidCommand, "a compressed mip has no payload");
		}
		const std::uint32_t blocks = (mipExtent(op.width, level) + op.layout.blockWidth - 1)
					     / op.layout.blockWidth;
		initial[level].pSysMem = mip.data;
		initial[level].SysMemPitch = blocks * op.layout.bytesPerBlock;
		initial[level].SysMemSlicePitch = 0;
	}
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, initial.data(), &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (compressed) failed");
	}
	object.resource = texture2D;
	buildTexture2DViews(context_.device(), object, false, false, false, false);
	textures_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createTextureFromDecodeTarget(
	const Kld::OpCreateTexture2DFromDecodeTarget& op)
{
	if (op.source == nullptr || op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the decode target or texture handle is invalid");
	}
	TextureUploadInfo upload;
	std::vector<D3D11_SUBRESOURCE_DATA> subresources =
		makeSubresources(*op.source, upload);
	if (subresources.empty()) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the decode target has no frames");
	}
	const DXGI_FORMAT format = D3D::translateToDxgiFormat(op.source->getFormat());
	if (format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the decoded image format cannot be expressed in DXGI");
	}
	const std::uint32_t levels = std::max<std::uint32_t>(upload.levels, 1);
	const Texture2DPlan plan = planTexture2D(upload.width, upload.height, 1, levels, format, false,
						 false, false, 1);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.source->getFormat();
	object.width = upload.width;
	object.height = upload.height;
	object.levels = levels;
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, subresources.data(),
						     &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed,
			    "CreateTexture2D (decode target) failed");
	}
	object.resource = texture2D;
	buildTexture2DViews(context_.device(), object, false, false, false, false);
	if (op.generateMipmaps && levels > 1 && object.srv != nullptr) {
		context_.deviceContext()->GenerateMips(object.srv);
	}
	textures_.emplace(op.id, object);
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
	std::uint32_t levels = 1;
	if (op.generateMipmaps) {
		levels = D3D::mipLevelCount(std::max({ op.width, op.height, op.depth }), 1);
	}
	D3D11_TEXTURE3D_DESC desc {};
	desc.Width = op.width;
	desc.Height = op.height;
	desc.Depth = op.depth;
	desc.MipLevels = levels;
	desc.Format = format;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	if ((op.usage & Kld::IMAGE_USAGE_STORAGE) != 0) {
		desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	}
	if (levels > 1) {
		desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.depth = op.depth;
	object.levels = levels;
	object.threeDimensional = true;
	object.storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	ID3D11Texture3D* texture3D = nullptr;
	if (FAILED(context_.device()->CreateTexture3D(&desc, nullptr, &texture3D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture3D failed");
	}
	object.resource = texture3D;
	object.srv = createSrv(context_.device(), object.resource, nullptr);
	if (object.storage) {
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc {};
		uavDesc.Format = format;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
		uavDesc.Texture3D.MipSlice = 0;
		uavDesc.Texture3D.FirstWSlice = 0;
		uavDesc.Texture3D.WSize = op.depth;
		ID3D11UnorderedAccessView* uav = nullptr;
		if (FAILED(context_.device()->CreateUnorderedAccessView(object.resource, &uavDesc,
				&uav))) {
			releaseTexture(object);
			return fail(Kld::HalStatusCode::AllocationFailed,
				    "CreateUnorderedAccessView (3D storage) failed");
		}
		object.uav = uav;
	}
	if (op.pixels != nullptr) {
		context_.deviceContext()->UpdateSubresource(object.resource, 0, nullptr, op.pixels,
							op.width * 4u, op.width * op.height * 4u);
	}
	if (op.generateMipmaps && levels > 1 && object.srv != nullptr) {
		context_.deviceContext()->GenerateMips(object.srv);
	}
	textures_.emplace(op.id, object);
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
	const std::uint32_t levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const Texture2DPlan plan = planTexture2D(op.size, op.size, 6, levels, format, true, false, false, 1);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.size;
	object.height = op.size;
	object.layers = 6;
	object.levels = levels;
	object.cube = true;
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (cube) failed");
	}
	object.resource = texture2D;
	D3D11_SHADER_RESOURCE_VIEW_DESC view {};
	view.Format = format;
	view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
	view.TextureCube.MostDetailedMip = 0;
	view.TextureCube.MipLevels = levels;
	object.srv = createSrv(context_.device(), object.resource, &view);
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
	const std::uint32_t levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const bool storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	Texture2DPlan plan = planTexture2D(op.width, op.height, op.layers, levels, format, false,
					   false, false, 1);
	if (storage) {
		plan.desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	}
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.layers = op.layers;
	object.levels = levels;
	object.arrayTexture = true;
	object.storage = storage;
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (array) failed");
	}
	object.resource = texture2D;
	// Every array gets an explicit 2D-array shader-resource view: a `Texture2DArray` shader
	// binding needs the array view dimension even when the array has a single layer.
	D3D11_SHADER_RESOURCE_VIEW_DESC view {};
	view.Format = format;
	view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
	view.Texture2DArray.MostDetailedMip = 0;
	view.Texture2DArray.MipLevels = levels;
	view.Texture2DArray.FirstArraySlice = 0;
	view.Texture2DArray.ArraySize = op.layers;
	object.srv = createSrv(context_.device(), object.resource, &view);
	if (op.pixels != nullptr) {
		context_.deviceContext()->UpdateSubresource(object.resource, 0, nullptr, op.pixels,
							op.width * 4u, op.width * op.height * 4u);
	}
	if (op.generateMipmaps && levels > 1 && object.srv != nullptr) {
		context_.deviceContext()->GenerateMips(object.srv);
	}
	textures_.emplace(op.id, object);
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
	if (!object->srv && object->rtv == nullptr && object->dsv == nullptr) {
		return failUnsupported("this executor cannot resize a resource it has no view for");
	}
	// D3D11 resources are immutable in size; a resize recreates the resource and its views.
	TextureObject replacement;
	replacement.format = D3D::translateToDxgiFormat(op.format);
	if (replacement.format == DXGI_FORMAT_UNKNOWN) {
		return failUnsupported("the requested resize format cannot be expressed in DXGI");
	}
	replacement.euphemyFormat = op.format;
	replacement.width = op.width;
	replacement.height = op.height;
	replacement.levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const Texture2DPlan plan = planTexture2D(op.width, op.height, 1, replacement.levels,
						 replacement.format, false, object->rtv != nullptr,
						 object->dsv != nullptr, 1);
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (resize) failed");
	}
	replacement.resource = texture2D;
	buildTexture2DViews(context_.device(), replacement, false, object->rtv != nullptr,
			    object->dsv != nullptr, object->uav != nullptr);
	releaseTexture(*object);
	*object = replacement;
	if (op.generateMipmaps && object->levels > 1 && object->srv != nullptr) {
		context_.deviceContext()->GenerateMips(object->srv);
	}
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateTexture2D(const Kld::OpUpdateTexture2D& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (op.pixels == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the texture update has no pixel data");
	}
	const UINT subresource = D3D11CalcSubresource(op.mipLevel, 0, object->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->UpdateSubresource(object->resource, subresource, &box, op.pixels,
						    static_cast<UINT>(op.width) * 4u, 0);
	return Kld::HalOk;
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
	const UINT subresource = D3D11CalcSubresource(op.mipLevel, 0, object->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->UpdateSubresource(object->resource, subresource, &box, op.data,
						    blocksPerRow * op.layout.bytesPerBlock, 0);
	return Kld::HalOk;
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
	if (op.pixels == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the face update has no pixel data");
	}
	const UINT subresource = D3D11CalcSubresource(op.mipLevel, static_cast<UINT>(op.face),
						      object->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->UpdateSubresource(object->resource, subresource, &box, op.pixels,
						    static_cast<UINT>(op.width) * 4u, 0);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateTexture2DArray(const Kld::OpUpdateTexture2DArray& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->layers == 1) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "UpdateTexture2DArray requires a texture array");
	}
	if (op.layer >= object->layers || op.pixels == nullptr) {
		return fail(Kld::HalStatusCode::InvalidCommand, "the layer or pixel data is invalid");
	}
	const UINT subresource = D3D11CalcSubresource(op.mipLevel, op.layer, object->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->UpdateSubresource(object->resource, subresource, &box, op.pixels,
						    static_cast<UINT>(op.width) * 4u, 0);
	return Kld::HalOk;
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
		return failUnsupported("D3D11 cannot blit between different texture formats");
	}
	const D3D11_BOX box { op.sourceX, op.sourceY, 0, op.sourceX + op.width,
			      op.sourceY + op.height, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->resource, 0, op.destinationX,
							op.destinationY, 0, source->resource, 0, &box);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::generateTextureMipmaps(const Kld::OpGenerateTextureMipmaps& op)
{
	TextureObject* object = texture(op.id);
	if (object == nullptr) {
		return failInvalidHandle("texture", op.id);
	}
	if (object->srv == nullptr) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "the texture has no shader-resource view to generate mipmaps from");
	}
	context_.deviceContext()->GenerateMips(object->srv);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::createSampler(const Kld::OpCreateSampler& op)
{
	if (op.id == 0 || isHandleInUse(op.id)) {
		return fail(Kld::HalStatusCode::InvalidCommand, "sampler handle is zero or already in use");
	}
	const auto filter = [](Kld::SamplerFiltering value) {
		switch (value) {
			case Kld::SamplerFiltering::NEAREST: return D3D11_FILTER_MIN_MAG_MIP_POINT;
			case Kld::SamplerFiltering::LINEAR: return D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			case Kld::SamplerFiltering::NEAREST_MIPMAP_NEAREST:
				return D3D11_FILTER_MIN_MAG_MIP_POINT;
			case Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST:
				return D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			case Kld::SamplerFiltering::NEAREST_MIPMAP_LINEAR:
				return D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
			case Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR:
				return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		}
		return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	};
	const auto wrap = [](Kld::SamplerWrapping value) {
		switch (value) {
			case Kld::SamplerWrapping::CLAMP_TO_EDGE: return D3D11_TEXTURE_ADDRESS_CLAMP;
			case Kld::SamplerWrapping::CLAMP_TO_BORDER: return D3D11_TEXTURE_ADDRESS_BORDER;
			case Kld::SamplerWrapping::MIRRORED_REPEAT: return D3D11_TEXTURE_ADDRESS_MIRROR;
			case Kld::SamplerWrapping::REPEAT: return D3D11_TEXTURE_ADDRESS_WRAP;
		}
		return D3D11_TEXTURE_ADDRESS_WRAP;
	};
	D3D11_SAMPLER_DESC desc {};
	desc.Filter = filter(op.filtering);
	desc.AddressU = wrap(op.wrapping[0]);
	desc.AddressV = wrap(op.wrapping[1]);
	desc.AddressW = wrap(op.wrapping[2]);
	desc.MipLODBias = op.lodBias;
	desc.MaxAnisotropy = std::max<UINT>(1, static_cast<UINT>(op.maxAnisotropy));
	if (op.maxAnisotropy > 1.0f) {
		desc.Filter = D3D11_FILTER_ANISOTROPIC;
	}
	desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	desc.BorderColor[0] = 0.0f;
	desc.BorderColor[1] = 0.0f;
	desc.BorderColor[2] = 0.0f;
	desc.BorderColor[3] = 0.0f;
	desc.MinLOD = op.minLod;
	desc.MaxLOD = op.maxLod > 0.0f ? op.maxLod : D3D11_FLOAT32_MAX;
	SamplerObject object;
	if (FAILED(context_.device()->CreateSamplerState(&desc, &object.state))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateSamplerState failed");
	}
	samplers_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroySampler(const Kld::OpDestroy& op)
{
	const auto found = samplers_.find(op.id);
	if (found == samplers_.end()) {
		return failInvalidHandle("sampler", op.id);
	}
	releaseCom(found->second.state);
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
	const bool depth = D3D::isDepthFormat(op.format)
		|| (op.usage & Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT) != 0;
	const bool renderable = (op.usage & Kld::IMAGE_USAGE_COLOR_ATTACHMENT) != 0;
	const bool storage = (op.usage & Kld::IMAGE_USAGE_STORAGE) != 0;
	const std::uint32_t levels = op.mipLevels > 0 ? op.mipLevels : 1;
	const Texture2DPlan plan = planTexture2D(op.width, op.height, 1, levels, format, false,
						 renderable, depth, 1);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.levels = levels;
	D3D11_TEXTURE2D_DESC desc = plan.desc;
	if (storage) {
		desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	}
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (image) failed");
	}
	object.resource = texture2D;
	buildTexture2DViews(context_.device(), object, false, renderable, depth, storage);
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::resizeImage2D(const Kld::OpResizeImage2D& op)
{
	TextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	const Kld::HalStatus status = destroyImage(Kld::OpDestroyImage { op.id });
	if (!status.ok()) {
		return status;
	}
	return createImage2D(Kld::OpCreateImage2D { op.id, op.format, op.width, op.height, op.mipLevels,
						   op.usage });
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
	const bool depth = D3D::isDepthFormat(op.format);
	const Texture2DPlan plan = planTexture2D(op.width, op.height, 1, 1, format, false, !depth,
						 depth, op.samples);
	TextureObject object;
	object.format = format;
	object.euphemyFormat = op.format;
	object.width = op.width;
	object.height = op.height;
	object.multisampled = true;
	ID3D11Texture2D* texture2D = nullptr;
	if (FAILED(context_.device()->CreateTexture2D(&plan.desc, nullptr, &texture2D))) {
		return fail(Kld::HalStatusCode::AllocationFailed, "CreateTexture2D (multisampled) failed");
	}
	object.resource = texture2D;
	buildTexture2DViews(context_.device(), object, false, !depth, depth, false);
	images_.emplace(op.id, object);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::updateImage2D(const Kld::OpUpdateImage2D& op)
{
	TextureObject* object = image(op.id);
	if (object == nullptr) {
		return failInvalidHandle("image", op.id);
	}
	if (op.pixels == nullptr || object->multisampled) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the image update needs pixel data and a single-sample image");
	}
	const UINT subresource = D3D11CalcSubresource(op.mipLevel, 0, object->levels);
	const D3D11_BOX box { op.x, op.y, 0, op.x + op.width, op.y + op.height, 1 };
	context_.deviceContext()->UpdateSubresource(object->resource, subresource, &box, op.pixels,
						    static_cast<UINT>(op.width) * 4u, 0);
	return Kld::HalOk;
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
	const D3D11_BOX box { op.sourceX, op.sourceY, 0, op.sourceX + op.width,
			      op.sourceY + op.height, 1 };
	context_.deviceContext()->CopySubresourceRegion(destination->resource, 0, op.destinationX,
							op.destinationY, 0, source->resource, 0, &box);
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
	if (!source->multisampled) {
		return fail(Kld::HalStatusCode::InvalidResourceState,
			    "ResolveImage2D needs a multisampled source image");
	}
	if (destination->multisampled) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "the resolve destination must be a single-sample image");
	}
	if (source->format != destination->format) {
		return fail(Kld::HalStatusCode::InvalidCommand,
			    "a resolve needs matching source and destination formats");
	}
	if (op.sourceX != 0 || op.sourceY != 0 || op.destinationX != 0 || op.destinationY != 0
	    || op.width != destination->width || op.height != destination->height) {
		return failUnsupported("ResolveSubresource resolves a whole subresource; a partial "
				       "region would have to go through a shader pass");
	}
	// ResolveSubresource covers colour and depth/stencil resources on D3D11; depth takes the
	// first sample, matching the portable OpResolveImage2D contract.
	context_.deviceContext()->ResolveSubresource(destination->resource, 0, source->resource, 0,
						     destination->format);
	return Kld::HalOk;
}

Kld::HalStatus CommandExecutor::destroyImage(const Kld::OpDestroyImage& op)
{
	const auto found = images_.find(op.id);
	if (found == images_.end()) {
		return failInvalidHandle("image", op.id);
	}
	for (auto& entry : framebuffers_) {
		std::vector<ID3D11RenderTargetView*>& targets = entry.second.renderTargets;
		for (ID3D11RenderTargetView*& view : targets) {
			if (view == found->second.rtv) {
				view = nullptr;
			}
		}
		if (entry.second.depthStencil == found->second.dsv) {
			entry.second.depthStencil = nullptr;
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
	std::uint32_t highestColorIndex = 0;
	for (std::uint32_t index = 0; index < op.attachmentCount; ++index) {
		const Kld::FramebufferAttachment& attachment = op.attachments[index];
		TextureObject* target = image(attachment.image);
		if (target == nullptr) {
			return failInvalidHandle("image", attachment.image);
		}
		switch (attachment.role) {
			case Kld::FramebufferAttachmentRole::Color:
				if (target->rtv == nullptr) {
					return fail(Kld::HalStatusCode::InvalidResourceState,
						    "the image was not created with COLOR_ATTACHMENT usage");
				}
				highestColorIndex = std::max(highestColorIndex,
							     attachment.colorAttachmentIndex);
				if (object.renderTargets.size() <= attachment.colorAttachmentIndex) {
					object.renderTargets.resize(attachment.colorAttachmentIndex + 1, nullptr);
				}
				object.renderTargets[attachment.colorAttachmentIndex] = target->rtv;
				break;
			case Kld::FramebufferAttachmentRole::Depth:
			case Kld::FramebufferAttachmentRole::Stencil:
			case Kld::FramebufferAttachmentRole::DepthStencil:
				if (target->dsv == nullptr) {
					return fail(Kld::HalStatusCode::InvalidResourceState,
						    "the image was not created with DEPTH_STENCIL_ATTACHMENT usage");
				}
				object.depthStencil = target->dsv;
				break;
		}
	}
	(void)highestColorIndex;
	// The views belong to the images: destroying the framebuffer must not destroy them, so the
	// entries are released (not owned) here - `releaseAll` only releases what it created.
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
		applyRenderTargets();
	}
	found->second.renderTargets.clear();
	found->second.depthStencil = nullptr;
	framebuffers_.erase(found);
	return Kld::HalOk;
}

}
