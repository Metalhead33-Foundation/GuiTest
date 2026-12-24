#ifndef EUPHZLIB_HPP
#define EUPHZLIB_HPP
/**
 * @file EuphZlib.hpp
 * @brief ZLIB compression and decompression proxy devices.
 *
 * `ZlibCompressor` and `ZlibDecompressor` are the zlib counterparts of
 * @ref Euph::Io::ZstdCompressor and @ref Euph::Io::ZstdDecompressor, and of
 * @ref Euph::Io::SnappyCompressor and @ref Euph::Io::SnappyDecompressor. They compress everything
 * written to them (respectively decompress everything read from them) while leaving the
 * underlying @ref Elv::Io::Device untouched.
 *
 * Unlike Snappy, zlib has its own standard stream framing (header, DEFLATE blocks, Adler-32
 * trailer), so this module adds no custom magic or chunk header. The bytes produced are an
 * ordinary zlib stream - readable by `uncompress()`, Python's `zlib`, and KTX 2.0's ZLIB
 * supercompression scheme.
 *
 * @section euph_zlib_units Sizes and compatibility
 *
 * The compressor buffers input in 64 KiB chunks and sizes its output buffer with
 * `compressBound()`, so one `deflate()` call always fits. The decompressor has an internal
 * pending-input buffer because a `BufferedReadDeviceProxy` replaces its input buffer on every
 * fill; output that fills before compressed input is consumed is resumed on the next call.
 *
 * @warning Like the other buffered read proxies, `size()`, `tell()` and `eof()` describe the
 *          *compressed* device, not the decompressed stream. Read until `read()` returns zero.
 *
 * @code
 * Euph::Io::File raw("/tmp/payload.bin", Euph::Io::File::Mode::WRITE);
 * {
 *     Euph::Io::ZlibCompressor compressor(&raw);
 *     compressor.write(bytes.data(), 1, bytes.size());
 * }   // the destructor writes the zlib trailer
 *
 * Euph::Io::File stored("/tmp/payload.bin", Euph::Io::File::Mode::READ);
 * Euph::Io::ZlibDecompressor decompressor(&stored);
 * while (const size_t got = decompressor.read(out.data() + filled, 1, out.size() - filled))
 *     filled += got;
 * @endcode
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Io/ElvIoDeviceProxy.hpp>
#include <cstddef>
#include <vector>
namespace Euph {
namespace Io {

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(ZlibCompressor)
/**
 * @brief ZLIB compression proxy device for an underlying Device.
 *
 * Data written to this device is buffered and deflated in 64 KiB chunks. Flushing or destroying
 * the compressor emits the final DEFLATE block and zlib trailer. The proxy is write-only:
 * `read()` always returns `0`.
 */
class MH_EUPH_API ZlibCompressor : public Elv::Io::BufferedWriteDeviceProxy {
private:
	/** @brief Pointer to the private `z_stream`; opaque so zlib.h stays implementation-only. */
	void* handle;

	/** @brief Whether @ref onFinish already emitted the final block and trailer. */
	bool finalized;

	/** @brief Deleted copy constructor: the compressor owns stream state. */
	ZlibCompressor(const ZlibCompressor& cpy) = delete;

	/** @brief Deleted copy assignment operator. */
	ZlibCompressor& operator=(const ZlibCompressor& cpy) = delete;
protected:
	/**
	 * @brief Deflates the pending input buffer into the output buffer without ending the stream.
	 * @return Number of compressed bytes written.
	 * @throws std::runtime_error When zlib rejects the stream or the output buffer is too small.
	 */
	size_t processInBufferToOutBuffer() override;

	/**
	 * @brief No prefix is written: zlib emits its own stream header on the first deflate call.
	 * @param device Unused.
	 * @return Always `0`.
	 */
	size_t writePrefix(Device& device) override;

	/**
	 * @brief No postfix is written: the trailer is emitted by @ref onFinish.
	 * @param device Unused.
	 * @return Always `0`.
	 */
	size_t writePostfix(Device& device) override;

public:
	/**
	 * @brief Constructs a compressor writing to underlyingDevice.
	 * @param underlyingDevice Device that receives the compressed stream; must outlive this object.
	 * @param level zlib compression level: `-1` (default), `0` (store) through `9` (best).
	 */
	explicit ZlibCompressor(Device* underlyingDevice, int level = -1);

	/** @brief Finalizes the compressed stream and releases the zlib context. */
	~ZlibCompressor();

	/**
	 * @brief Move constructor.
	 * @param mov Compressor to take over; left finalised so its destructor writes nothing.
	 */
	ZlibCompressor(ZlibCompressor&& mov);

	/**
	 * @brief Move assignment operator.
	 * @param mov Compressor to take over; left finalised.
	 * @return Reference to this compressor.
	 */
	ZlibCompressor& operator=(ZlibCompressor&& mov);

	/**
	 * @brief Changes the compression level for subsequent input.
	 * @param level zlib compression level (`0..9`, or `-1` for the default).
	 */
	void setCompressionLevel(int level);

	/**
	 * @brief Flushes the pending chunk, ends the DEFLATE stream and writes the trailer.
	 *
	 * Called automatically by the destructor. A second call does nothing.
	 */
	void onFinish() override;
};

DEFINE_CLASS_WITH_POLYMORPHIC_ALLOCATOR(ZlibDecompressor)
/**
 * @brief ZLIB decompression proxy device for an underlying Device.
 *
 * Reads a standard zlib stream and provides its uncompressed bytes. The proxy is read-only:
 * `write()` always returns `0`.
 */
class MH_EUPH_API ZlibDecompressor : public Elv::Io::BufferedReadDeviceProxy {
private:
	/** @brief Pointer to the private `z_stream`; opaque so zlib.h stays implementation-only. */
	void* handle;

	/** @brief Whether the zlib stream reached `Z_STREAM_END`. */
	bool finished;

	/** @brief Compressed bytes read but not yet consumed by `inflate()`. */
	std::vector<std::byte> pendingInput;

	/** @brief Deleted copy constructor: the decompressor owns stream state. */
	ZlibDecompressor(const ZlibDecompressor& cpy) = delete;

	/** @brief Deleted copy assignment operator. */
	ZlibDecompressor& operator=(const ZlibDecompressor& cpy) = delete;
protected:
	/**
	 * @brief Inflates input into the output buffer, resuming pending input across fills.
	 * @param bytesRead Number of bytes the base class just read into the input buffer.
	 * @return Number of decompressed bytes written, or `0` at the end of the stream.
	 * @throws std::runtime_error On a corrupt or truncated zlib stream.
	 */
	size_t processInBufferToOutBuffer(size_t bytesRead) override;

public:
	/**
	 * @brief Constructs a decompressor reading from underlyingDevice.
	 * @param underlyingDevice Device holding the compressed zlib stream; must outlive this object.
	 * @param outputBufferSize Largest number of decompressed bytes produced in one fill, in bytes.
	 */
	explicit ZlibDecompressor(Device* underlyingDevice,
							  size_t outputBufferSize = 256 * 1024);

	/** @brief Releases the zlib context. */
	~ZlibDecompressor();

	/**
	 * @brief Move constructor.
	 * @param mov Decompressor to take over; left empty.
	 */
	ZlibDecompressor(ZlibDecompressor&& mov);

	/**
	 * @brief Move assignment operator.
	 * @param mov Decompressor to take over; left empty.
	 * @return Reference to this decompressor.
	 */
	ZlibDecompressor& operator=(ZlibDecompressor&& mov);
};

}
}
#endif // EUPHZLIB_HPP
