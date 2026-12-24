#include "EuphZlib.hpp"
/**
 * @file EuphZlib.cpp
 * @brief Implements the standard-zlib compression and decompression proxy devices.
 */
#include <zlib.h>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace Euph {
namespace Io {

namespace {

/** @brief Input buffer size for the compressor. */
constexpr size_t compressorChunkSize = 64 * 1024;
/** @brief Input buffer size for the decompressor. */
constexpr size_t decompressorInputSize = 64 * 1024;

int checkedLevel(int level) noexcept
{
	return std::clamp(level, -1, 9);
}

size_t compressorOutputBound() noexcept
{
	return static_cast<size_t>(compressBound(static_cast<uLong>(compressorChunkSize)));
}

std::string zlibMessage(const char* action, int code, const char* detail = nullptr)
{
	std::string message(action);
	message += " (";
	message += detail != nullptr && detail[0] != '\0' ? detail : zError(code);
	message += ")";
	return message;
}

}

size_t ZlibCompressor::processInBufferToOutBuffer()
{
	auto* stream = static_cast<z_stream*>(handle);
	stream->next_in = bufferCursor > 0
		? reinterpret_cast<Bytef*>(inBuffer.data()) : Z_NULL;
	stream->avail_in = static_cast<uInt>(bufferCursor);
	stream->next_out = reinterpret_cast<Bytef*>(outBuffer.data());
	stream->avail_out = static_cast<uInt>(outBuffer.size());
	const int result = deflate(stream, Z_NO_FLUSH);
	if (result != Z_OK && result != Z_BUF_ERROR)
		throw std::runtime_error(zlibMessage("Zlib compression failed", result, stream->msg));
	if (stream->avail_in != 0)
		throw std::runtime_error("Zlib compression output buffer is too small");
	return outBuffer.size() - static_cast<size_t>(stream->avail_out);
}

size_t ZlibCompressor::writePrefix(Device& device)
{
	(void)device;
	return 0;
}

size_t ZlibCompressor::writePostfix(Device& device)
{
	(void)device;
	return 0;
}

ZlibCompressor::ZlibCompressor(Device* underlyingDevice, int level)
	: Elv::Io::BufferedWriteDeviceProxy(underlyingDevice, compressorChunkSize,
									   compressorOutputBound())
	, handle(nullptr)
	, finalized(false)
{
	auto* stream = new z_stream {};
	stream->zalloc = Z_NULL;
	stream->zfree = Z_NULL;
	stream->opaque = Z_NULL;
	const int result = deflateInit(stream, checkedLevel(level));
	if (result != Z_OK) {
		delete stream;
		throw std::runtime_error(zlibMessage("Zlib compression initialization failed", result));
	}
	handle = stream;
}

ZlibCompressor::~ZlibCompressor()
{
	if (handle != nullptr) {
		try {
			onFinish();
		} catch (...) {
			// A destructor cannot report a finalization failure without terminating the process.
		}
		deflateEnd(static_cast<z_stream*>(handle));
		delete static_cast<z_stream*>(handle);
		handle = nullptr;
	}
}

ZlibCompressor::ZlibCompressor(ZlibCompressor&& mov)
	: Elv::Io::BufferedWriteDeviceProxy(std::move(mov))
	, handle(mov.handle)
	, finalized(mov.finalized)
{
	mov.handle = nullptr;
	mov.finalized = true;
}

ZlibCompressor& ZlibCompressor::operator=(ZlibCompressor&& mov)
{
	if (this != &mov) {
		if (handle != nullptr) {
			try {
				onFinish();
			} catch (...) {
			}
			deflateEnd(static_cast<z_stream*>(handle));
			delete static_cast<z_stream*>(handle);
			handle = nullptr;
		}
		Elv::Io::BufferedWriteDeviceProxy::operator=(std::move(mov));
		handle = mov.handle;
		finalized = mov.finalized;
		mov.handle = nullptr;
		mov.finalized = true;
	}
	return *this;
}

void ZlibCompressor::setCompressionLevel(int level)
{
	auto* stream = static_cast<z_stream*>(handle);
	if (stream == nullptr || finalized)
		return;
	stream->next_out = reinterpret_cast<Bytef*>(outBuffer.data());
	stream->avail_out = static_cast<uInt>(outBuffer.size());
	const int result = deflateParams(stream, checkedLevel(level), Z_DEFAULT_STRATEGY);
	if (result != Z_OK)
		throw std::runtime_error(zlibMessage("Zlib compression level change failed", result,
											stream->msg));
	const size_t produced = outBuffer.size() - static_cast<size_t>(stream->avail_out);
	if (produced > 0 && underlyingDevice != nullptr)
		underlyingDevice->write(outBuffer.data(), 1, produced);
}

void ZlibCompressor::onFinish()
{
	if (finalized || underlyingDevice == nullptr || handle == nullptr)
		return;
	if (bufferCursor > 0)
		flushBufferToUnderlyingDevice();
	auto* stream = static_cast<z_stream*>(handle);
	for (;;) {
		stream->next_in = Z_NULL;
		stream->avail_in = 0;
		stream->next_out = reinterpret_cast<Bytef*>(outBuffer.data());
		stream->avail_out = static_cast<uInt>(outBuffer.size());
		const int result = deflate(stream, Z_FINISH);
		if (result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR)
			throw std::runtime_error(zlibMessage("Zlib finalization failed", result, stream->msg));
		const size_t produced = outBuffer.size() - static_cast<size_t>(stream->avail_out);
		if (produced > 0)
			underlyingDevice->write(outBuffer.data(), 1, produced);
		if (result == Z_STREAM_END)
			break;
		if (produced == 0)
			throw std::runtime_error("Zlib finalization made no progress");
	}
	underlyingDevice->flush();
	finalized = true;
}

size_t ZlibDecompressor::processInBufferToOutBuffer(size_t bytesRead)
{
	if (finished)
		return 0;
	auto* stream = static_cast<z_stream*>(handle);
	if (bytesRead > 0) {
		pendingInput.insert(pendingInput.end(), inBuffer.begin(),
							inBuffer.begin() + static_cast<std::ptrdiff_t>(bytesRead));
	}
	size_t producedTotal = 0;
	for (;;) {
		if (producedTotal >= outBuffer.size())
			return producedTotal;
		const size_t producedBefore = producedTotal;
		stream->next_in = pendingInput.empty()
			? Z_NULL : reinterpret_cast<Bytef*>(pendingInput.data());
		stream->avail_in = static_cast<uInt>(pendingInput.size());
		stream->next_out = reinterpret_cast<Bytef*>(outBuffer.data() + producedTotal);
		stream->avail_out = static_cast<uInt>(outBuffer.size() - producedTotal);
		const uInt inputBefore = stream->avail_in;
		const int result = inflate(stream, Z_NO_FLUSH);
		const size_t consumed = static_cast<size_t>(inputBefore - stream->avail_in);
		if (consumed > 0) {
			pendingInput.erase(pendingInput.begin(),
							   pendingInput.begin() + static_cast<std::ptrdiff_t>(consumed));
		}
		producedTotal = outBuffer.size() - static_cast<size_t>(stream->avail_out);
		if (result == Z_STREAM_END) {
			finished = true;
			return producedTotal;
		}
		if (result != Z_OK && result != Z_BUF_ERROR)
			throw std::runtime_error(
				zlibMessage("Zlib decompression failed", result, stream->msg));
		if (producedTotal >= outBuffer.size())
			return producedTotal;
		if (consumed > 0)
			continue;
		if (!pendingInput.empty() && producedTotal > producedBefore)
			continue;
		if (!pendingInput.empty() && result == Z_BUF_ERROR)
			throw std::runtime_error("Zlib stream could not be decoded");
		if (pendingInput.empty() && producedTotal > producedBefore && result == Z_OK) {
			// Output was produced but the stream has not ended; ask the device for more input.
		}
		if (underlyingDevice == nullptr)
			throw std::runtime_error("Zlib stream ended before its trailer");
		const size_t got = underlyingDevice->read(inBuffer.data(), 1, inBuffer.size());
		if (got == 0)
			throw std::runtime_error("Zlib stream ended before its trailer");
		pendingInput.insert(pendingInput.end(), inBuffer.begin(),
							inBuffer.begin() + static_cast<std::ptrdiff_t>(got));
		if (producedTotal == producedBefore && pendingInput.empty())
			throw std::runtime_error("Zlib decompression made no progress");
	}
}

ZlibDecompressor::ZlibDecompressor(Device* underlyingDevice, size_t outputBufferSize)
	: Elv::Io::BufferedReadDeviceProxy(
		underlyingDevice, decompressorInputSize,
		std::clamp<size_t>(outputBufferSize, 1,
						   static_cast<size_t>(std::numeric_limits<uInt>::max())))
	, handle(nullptr)
	, finished(false)
{
	auto* stream = new z_stream {};
	stream->zalloc = Z_NULL;
	stream->zfree = Z_NULL;
	stream->opaque = Z_NULL;
	const int result = inflateInit(stream);
	if (result != Z_OK) {
		delete stream;
		throw std::runtime_error(zlibMessage("Zlib decompression initialization failed", result));
	}
	handle = stream;
}

ZlibDecompressor::~ZlibDecompressor()
{
	if (handle != nullptr) {
		inflateEnd(static_cast<z_stream*>(handle));
		delete static_cast<z_stream*>(handle);
		handle = nullptr;
	}
}

ZlibDecompressor::ZlibDecompressor(ZlibDecompressor&& mov)
	: Elv::Io::BufferedReadDeviceProxy(std::move(mov))
	, handle(mov.handle)
	, finished(mov.finished)
	, pendingInput(std::move(mov.pendingInput))
{
	mov.handle = nullptr;
	mov.finished = true;
}

ZlibDecompressor& ZlibDecompressor::operator=(ZlibDecompressor&& mov)
{
	if (this != &mov) {
		if (handle != nullptr) {
			inflateEnd(static_cast<z_stream*>(handle));
			delete static_cast<z_stream*>(handle);
			handle = nullptr;
		}
		Elv::Io::BufferedReadDeviceProxy::operator=(std::move(mov));
		handle = mov.handle;
		finished = mov.finished;
		pendingInput = std::move(mov.pendingInput);
		mov.handle = nullptr;
		mov.finished = true;
	}
	return *this;
}

}
}
