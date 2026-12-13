#ifndef ELVDATASTREAM_HPP
#define ELVDATASTREAM_HPP
/**
 * @file ElvDataStream.hpp
 * @brief Declares the ElvDataStream API in the Elvavena/Io module.
 *
 * This header is part of the public declaration surface for Elvavena/Io.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Util/Containers/ElvContainerBasic.hpp>
#include <Elvavena/Util/Serialization/ElvEndianness.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
namespace Elv {
namespace Io {

// ----------------------------------------------------------------------------
// Core Algorithms
// ----------------------------------------------------------------------------

/**
 * @brief Reads an Unsigned Little Endian Base 128 (ULEB128) encoded value from the device.
 *
 * @tparam UInt The unsigned integer type to read into.
 * @param dev The device to read from.
 * @return The decoded unsigned integer value.
 * @throws std::runtime_error If an unexpected EOF is encountered.
 * @throws std::overflow_error If the decoded value exceeds the capacity of the target UInt type.
 */
template <typename UInt, DeviceLike IODev = Device>
UInt readULEB128(IODev& dev) {
	static_assert(std::is_unsigned_v<UInt>);
	constexpr unsigned bits = sizeof(UInt) * 8;
	// Wasm allows at most ceil(N/7) bytes for an N-bit integer.
	constexpr unsigned maxBytes = (bits + 6) / 7;
	UInt result = 0;
	unsigned shift = 0;

	for (unsigned byteIndex = 0;; ++byteIndex) {
		std::uint8_t byte = 0;
		if (dev.read(&byte, 1, 1) != 1)
			throw std::runtime_error("Unexpected EOF reading ULEB128");
		if (byteIndex >= maxBytes)
			throw std::overflow_error("integer representation too long");
		if (shift >= bits)
			throw std::overflow_error("integer too large");
		// In the final byte only the bits that still fit in UInt may be set.
		const unsigned remaining = bits - shift;
		if (remaining < 7) {
			const unsigned mask = (1u << remaining) - 1;
			if ((byte & 0x7F) > mask)
				throw std::overflow_error("integer too large");
		}

		result |= UInt(byte & 0x7F) << shift;

		if ((byte & 0x80) == 0) break;

		shift += 7;
	}
	return result;
}

/**
 * @brief Reads a Signed Little Endian Base 128 (SLEB128) encoded value from the device.
 *
 * @tparam SInt The signed integer type to read into.
 * @param dev The device to read from.
 * @return The decoded signed integer value.
 * @throws std::runtime_error If an unexpected EOF is encountered.
 * @throws std::overflow_error If the decoded value exceeds the capacity of the target SInt type.
 */
template <typename SInt, DeviceLike IODev = Device>
SInt readSLEB128(IODev& dev) {
	static_assert(std::is_signed_v<SInt>);
	using UInt = std::make_unsigned_t<SInt>;
	constexpr unsigned bits = sizeof(SInt) * 8;
	constexpr unsigned maxBytes = (bits + 6) / 7;
	UInt result = 0;
	unsigned shift = 0;
	std::uint8_t byte = 0;

	for (unsigned byteIndex = 0;; ++byteIndex) {
		if (dev.read(&byte, 1, 1) != 1)
			throw std::runtime_error("Unexpected EOF reading SLEB128");
		if (byteIndex >= maxBytes)
			throw std::overflow_error("integer representation too long");
		if (shift >= bits)
			throw std::overflow_error("integer too large");

		const unsigned payload = byte & 0x7F;
		const unsigned remaining = bits - shift;
		if (remaining < 7) {
			// The bits above the value's width must repeat its sign bit.
			const unsigned mask = (1u << remaining) - 1;
			const unsigned valueBits = payload & mask;
			const unsigned highBits = payload >> remaining;
			const unsigned sign = (valueBits >> (remaining - 1)) & 1;
			const unsigned expectedHigh = sign ? (0x7Fu >> remaining) : 0u;
			if (highBits != expectedHigh)
				throw std::overflow_error("integer too large");
		}

		result |= UInt(payload) << shift;
		shift += 7;

		if ((byte & 0x80) == 0) break;
	}

	// Sign extension into the remaining bits of the type.
	if (shift < bits && (byte & 0x40))
		result |= ~UInt(0) << shift;

	return static_cast<SInt>(result);
}

/**
 * @brief Writes an unsigned integer value to the device using ULEB128 encoding.
 *
 * @tparam UInt The unsigned integer type to write.
 * @param dev The device to write to.
 * @param value The unsigned integer value to encode and write.
 */
template <typename UInt, DeviceLike IODev = Device>
void writeULEB128(IODev& dev, UInt value) {
	static_assert(std::is_unsigned_v<UInt>);
	do {
		std::uint8_t byte = value & 0x7F;
		value >>= 7;
		if (value != 0) byte |= 0x80;
		dev.write(&byte, 1, 1);
	} while (value != 0);
}

/**
 * @brief Writes a signed integer value to the device using SLEB128 encoding.
 *
 * @tparam SInt The signed integer type to write.
 * @param dev The device to write to.
 * @param value The signed integer value to encode and write.
 */
template <typename SInt, DeviceLike IODev = Device>
void writeSLEB128(IODev& dev, SInt value) {
	static_assert(std::is_signed_v<SInt>);
	bool more = true;
	while (more) {
		std::uint8_t byte = value & 0x7F;
		// Arithmetic shift is guaranteed for signed types in C++20.
		// Before that, it is implementation defined (but usually arithmetic).
		value >>= 7;

		bool signBit = byte & 0x40; // The sign bit of the *byte*, not the original value

		if ((value == 0 && !signBit) || (value == -1 && signBit)) {
			more = false;
		} else {
			byte |= 0x80;
		}
		dev.write(&byte, 1, 1);
	}
}

// ----------------------------------------------------------------------------
// Wrappers (Hold References!)
// ----------------------------------------------------------------------------

/**
 * @brief A wrapper struct used to indicate that an unsigned integer should be processed as ULEB128.
 *
 * @tparam T The unsigned integer type.
 */
template <typename T>
struct ULEB128 {
	T& ref; ///< Reference to the underlying unsigned integer value.
	/** @brief Documents the ULEB128 constant or macro. */
	explicit ULEB128(T& v) : ref(v) {}
};

/**
 * @brief A wrapper struct used to indicate that a signed integer should be processed as SLEB128.
 *
 * @tparam T The signed integer type.
 */
template <typename T>
struct SLEB128 {
	T& ref; ///< Reference to the underlying signed integer value.
	/** @brief Documents the SLEB128 constant or macro. */
	explicit SLEB128(T& v) : ref(v) {}
};

// ----------------------------------------------------------------------------
// Helper Functions (For syntax: stream >> Leb(var))
// ----------------------------------------------------------------------------

/**
 * @brief Helper function to automatically wrap a variable for LEB128 processing based on its signedness.
 *
 * @tparam T The integer type to wrap.
 * @param val Reference to the value to be wrapped.
 * @return A ULEB128 wrapper if T is unsigned, or an SLEB128 wrapper if T is signed.
 */
template <typename T> auto Leb(T& val) {
	if constexpr (std::is_signed_v<T>) return SLEB128<T>(val);
	else return ULEB128<T>(val);
}

/**
 * @brief Template struct for handling data streaming with specified endianness.
 *
 * This struct provides functionality to read and write data to a device with a specified endianness.
 * It supports various data types and standard library containers, automatically handling endianness conversion where necessary.
 *
 * @tparam io_endianness The endianness to use for data streaming. Defaults to Util::Endian::Big.
 * @tparam IoType The type of device to use - so we can avoid runtime polymorphism when it's not strictly necessary. Defaults to Elv::Io::Device.
 */
template <Util::Endian io_endianness = Util::Endian::Big, DeviceLike IoType = Device>
struct DataStream {
	/// @brief Reference to the device used for reading and writing data.
	IoType& device;

	/**
	 * @brief Constructor for DataStream.
	 *
	 * Initializes the DataStream with a reference to a device.
	 *
	 * @param ndevice Reference to the device to be used for data streaming.
	 */
	DataStream(IoType& ndevice) : device(ndevice) {
	}

	/**
	 * @brief Operator to write a monostate to the stream.
	 *
	 * This operator does nothing since monostate has no data.
	 *
	 * @param ptr monostate to be written (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(std::monostate ptr) {
		(void)ptr;
		return *this;
	}

	/**
	 * @brief Operator to read a monostate from the stream.
	 *
	 * This operator does nothing since monostate has no data.
	 *
	 * @param ptr monostate to be read (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(std::monostate& ptr) {
		(void)ptr;
		return *this;
	}

	/**
	 * @brief Operator to write a nullptr_t to the stream.
	 *
	 * This operator does nothing since nullptr_t has no data.
	 *
	 * @param ptr nullptr_t to be written (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(std::nullptr_t ptr) {
		(void)ptr;
		return *this;
	}

	/**
	 * @brief Operator to read a nullptr_t from the stream.
	 *
	 * This operator does nothing since nullptr_t has no data.
	 *
	 * @param ptr nullptr_t to be read (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(std::nullptr_t& ptr) {
		(void)ptr;
		return *this;
	}

	/**
	 * @brief Operator to write a std::nullopt_t to the stream.
	 *
	 * This operator does nothing since std::nullopt_t has no data.
	 *
	 * @param ptr std::nullopt_t to be written (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(std::nullopt_t ptr) {
		(void)ptr;
		return *this;
	}

	/**
	 * @brief Operator to read a std::nullopt_t from the stream.
	 *
	 * This operator does nothing since std::nullopt_t has no data.
	 *
	 * @param ptr std::nullopt_t to be read (ignored).
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(std::nullopt_t& ptr) {
		(void)ptr;
		return *this;
	}

#ifdef __UINT8_TYPE__
	/**
	 * @brief Operator to write a uint8_t to the stream.
	 *
	 * Writes a single uint8_t value to the device.
	 *
	 * @param data uint8_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint8_t data) {
		device.write(&data, sizeof(uint8_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint8_t from the stream.
	 *
	 * Reads a single uint8_t value from the device.
	 *
	 * @param data uint8_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint8_t& data) {
		device.read(&data, sizeof(uint8_t), 1);
		return *this;
	}
#endif

#ifdef __INT8_TYPE__
	/**
	 * @brief Operator to write an int8_t to the stream.
	 *
	 * Writes a single int8_t value to the device.
	 *
	 * @param data int8_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int8_t data) {
		device.write(&data, sizeof(int8_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int8_t from the stream.
	 *
	 * Reads a single int8_t value from the device.
	 *
	 * @param data int8_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int8_t& data) {
		device.read(&data, sizeof(int8_t), 1);
		return *this;
	}
#endif

	/**
	 * @brief Operator to write a bool to the stream.
	 *
	 * Writes a single bool value to the device.
	 *
	 * @param data bool value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(bool data) {
		device.write(&data, sizeof(bool), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a bool from the stream.
	 *
	 * Reads a single bool value from the device.
	 *
	 * @param data bool value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(bool& data) {
		device.read(&data, sizeof(bool), 1);
		return *this;
	}

#ifdef __UINT16_TYPE__
	/**
	 * @brief Operator to write a uint16_t to the stream.
	 *
	 * Writes a single uint16_t value to the device, converting endianness if necessary.
	 *
	 * @param data uint16_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint16_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(uint16_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint16_t from the stream.
	 *
	 * Reads a single uint16_t value from the device, converting endianness if necessary.
	 *
	 * @param data uint16_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint16_t& data) {
		device.read(&data, sizeof(uint16_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __INT16_TYPE__
	/**
	 * @brief Operator to write an int16_t to the stream.
	 *
	 * Writes a single int16_t value to the device, converting endianness if necessary.
	 *
	 * @param data int16_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int16_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(int16_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int16_t from the stream.
	 *
	 * Reads a single int16_t value from the device, converting endianness if necessary.
	 *
	 * @param data int16_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int16_t& data) {
		device.read(&data, sizeof(int16_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

	/**
	 * @brief Operator to write a half_float::half to the stream.
	 *
	 * Writes a single half_float::half value to the device, converting endianness if necessary.
	 *
	 * @param data half_float::half value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(half_float::half data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(half_float::half), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a half_float::half from the stream.
	 *
	 * Reads a single half_float::half value from the device, converting endianness if necessary.
	 *
	 * @param data half_float::half value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(half_float::half& data) {
		device.read(&data, sizeof(half_float::half), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

#ifdef __UINT24_TYPE__
	/**
	 * @brief Operator to write a uint24_t to the stream.
	 *
	 * Writes a single uint24_t value to the device, converting endianness if necessary.
	 *
	 * @param data uint24_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint24_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(uint24_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint24_t from the stream.
	 *
	 * Reads a single uint24_t value from the device, converting endianness if necessary.
	 *
	 * @param data uint24_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint24_t& data) {
		device.read(&data, sizeof(uint24_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __INT24_TYPE__
	/**
	 * @brief Operator to write an int24_t to the stream.
	 *
	 * Writes a single int24_t value to the device, converting endianness if necessary.
	 *
	 * @param data int24_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int24_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(int24_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int24_t from the stream.
	 *
	 * Reads a single int24_t value from the device, converting endianness if necessary.
	 *
	 * @param data int24_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int24_t& data) {
		device.read(&data, sizeof(int24_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __UINT32_TYPE__
	/**
	 * @brief Operator to write a uint32_t to the stream.
	 *
	 * Writes a single uint32_t value to the device, converting endianness if necessary.
	 *
	 * @param data uint32_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint32_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(uint32_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint32_t from the stream.
	 *
	 * Reads a single uint32_t value from the device, converting endianness if necessary.
	 *
	 * @param data uint32_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint32_t& data) {
		device.read(&data, sizeof(uint32_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __INT32_TYPE__
	/**
	 * @brief Operator to write an int32_t to the stream.
	 *
	 * Writes a single int32_t value to the device, converting endianness if necessary.
	 *
	 * @param data int32_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int32_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(int32_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int32_t from the stream.
	 *
	 * Reads a single int32_t value from the device, converting endianness if necessary.
	 *
	 * @param data int32_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int32_t& data) {
		device.read(&data, sizeof(int32_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

	/**
	 * @brief Operator to write a float to the stream.
	 *
	 * Writes a single float value to the device, converting endianness if necessary.
	 *
	 * @param data float value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(float data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(float), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a float from the stream.
	 *
	 * Reads a single float value from the device, converting endianness if necessary.
	 *
	 * @param data float value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(float& data) {
		device.read(&data, sizeof(float), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

#ifdef __UINT48_TYPE__
	/**
	 * @brief Operator to write a uint48_t to the stream.
	 *
	 * Writes a single uint48_t value to the device, converting endianness if necessary.
	 *
	 * @param data uint48_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint48_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(uint48_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint48_t from the stream.
	 *
	 * Reads a single uint48_t value from the device, converting endianness if necessary.
	 *
	 * @param data uint48_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint48_t& data) {
		device.read(&data, sizeof(uint48_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __INT48_TYPE__
	/**
	 * @brief Operator to write an int48_t to the stream.
	 *
	 * Writes a single int48_t value to the device, converting endianness if necessary.
	 *
	 * @param data int48_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int48_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(int48_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int48_t from the stream.
	 *
	 * Reads a single int48_t value from the device, converting endianness if necessary.
	 *
	 * @param data int48_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int48_t& data) {
		device.read(&data, sizeof(int48_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __UINT64_TYPE__
	/**
	 * @brief Operator to write a uint64_t to the stream.
	 *
	 * Writes a single uint64_t value to the device, converting endianness if necessary.
	 *
	 * @param data uint64_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(uint64_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(uint64_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a uint64_t from the stream.
	 *
	 * Reads a single uint64_t value from the device, converting endianness if necessary.
	 *
	 * @param data uint64_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(uint64_t& data) {
		device.read(&data, sizeof(uint64_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

#ifdef __INT64_TYPE__
	/**
	 * @brief Operator to write an int64_t to the stream.
	 *
	 * Writes a single int64_t value to the device, converting endianness if necessary.
	 *
	 * @param data int64_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(int64_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(int64_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an int64_t from the stream.
	 *
	 * Reads a single int64_t value from the device, converting endianness if necessary.
	 *
	 * @param data int64_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(int64_t& data) {
		device.read(&data, sizeof(int64_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

	/**
	 * @brief Operator to write a double to the stream.
	 *
	 * Writes a single double value to the device, converting endianness if necessary.
	 *
	 * @param data double value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(double data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(double), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a double from the stream.
	 *
	 * Reads a single double value from the device, converting endianness if necessary.
	 *
	 * @param data double value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(double& data) {
		device.read(&data, sizeof(double), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

	/**
	 * @brief Operator to write a char to the stream.
	 *
	 * Writes a single char value to the device.
	 *
	 * @param data char value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(char data) {
		device.write(&data, sizeof(char), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a char from the stream.
	 *
	 * Reads a single char value from the device.
	 *
	 * @param data char value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(char& data) {
		device.read(&data, sizeof(char), 1);
		return *this;
	}

	/**
	 * @brief Operator to write a char8_t to the stream.
	 *
	 * Writes a single char8_t value to the device.
	 *
	 * @param data char8_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(char8_t data) {
		device.write(&data, sizeof(char8_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a char8_t from the stream.
	 *
	 * Reads a single char8_t value from the device.
	 *
	 * @param data char8_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(char8_t& data) {
		device.read(&data, sizeof(char8_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to write a char16_t to the stream.
	 *
	 * Writes a single char16_t value to the device, converting endianness if necessary.
	 *
	 * @param data char16_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(char16_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(char16_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a char16_t from the stream.
	 *
	 * Reads a single char16_t value from the device, converting endianness if necessary.
	 *
	 * @param data char16_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(char16_t& data) {
		device.read(&data, sizeof(char16_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

	/**
	 * @brief Operator to write a char32_t to the stream.
	 *
	 * Writes a single char32_t value to the device, converting endianness if necessary.
	 *
	 * @param data char32_t value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(char32_t data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(char32_t), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a char32_t from the stream.
	 *
	 * Reads a single char32_t value from the device, converting endianness if necessary.
	 *
	 * @param data char32_t value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(char32_t& data) {
		device.read(&data, sizeof(char32_t), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

#ifdef __GNUC__
	/**
	 * @brief Operator to write an unsigned __int128 to the stream.
	 *
	 * Writes a single unsigned __int128 value to the device, converting endianness if necessary.
	 *
	 * @param data unsigned __int128 value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(unsigned __int128 data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(unsigned __int128), 1);
		return *this;
	}

	/**
	 * @brief Operator to read an unsigned __int128 from the stream.
	 *
	 * Reads a single unsigned __int128 value from the device, converting endianness if necessary.
	 *
	 * @param data unsigned __int128 value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(unsigned __int128& data) {
		device.read(&data, sizeof(unsigned __int128), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}

	/**
	 * @brief Operator to write a __int128 to the stream.
	 *
	 * Writes a single __int128 value to the device, converting endianness if necessary.
	 *
	 * @param data __int128 value to be written.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator<<(__int128 data) {
		Util::convert_endian<Util::Endian::Native, io_endianness>(data);
		device.write(&data, sizeof(__int128), 1);
		return *this;
	}

	/**
	 * @brief Operator to read a __int128 from the stream.
	 *
	 * Reads a single __int128 value from the device, converting endianness if necessary.
	 *
	 * @param data __int128 value to be read.
	 * @return Reference to the current DataStream instance.
	 */
	inline DataStream& operator>>(__int128& data) {
		device.read(&data, sizeof(__int128), 1);
		Util::convert_endian<io_endianness, Util::Endian::Native>(data);
		return *this;
	}
#endif

	/**
	 * @brief Operator to write a std::basic_string to the stream.
	 *
	 * Delegates to the `std::basic_string_view` overload. Without this
	 * overload, `std::basic_string` satisfies `VectorLike` and would be written
	 * as a raw byte container (no null terminator), while the matching reader
	 * expects the string encoding.
	 *
	 * @tparam CharT Character type of the string.
	 * @tparam Traits Traits class of the string.
	 * @tparam Allocator Allocator type of the string.
	 * @param data std::basic_string to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template<class CharT, class Traits = std::char_traits<CharT>, class Allocator = std::allocator<CharT>>
	inline DataStream& operator<<(const std::basic_string<CharT, Traits, Allocator>& data) {
		return *this << std::basic_string_view<CharT, Traits>(data);
	}

	/**
	 * @brief Operator to write a std::basic_string_view to the stream.
	 *
	 * Writes the size and contents of a std::basic_string_view to the device.
	 *
	 * @tparam CharT Character type of the string.
	 * @tparam Traits Traits class of the string.
	 * @param data std::basic_string_view to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template<class CharT, class Traits = std::char_traits<CharT>>
	inline DataStream& operator<<(std::basic_string_view<CharT, Traits> data) {
		const uint32_t total_elements = static_cast<uint32_t>(data.size() + 1); // Content + null

		// Write element count (endian-converted via operator<<(uint32_t))
		*this << total_elements;

		// writeElements handles fast block writes for 1-byte/native chars
		// and element-by-element endian conversion for multi-byte chars
		writeElements<CharT>(data.begin(), data.end(), false);

		// Write null terminator (converted via operator<<(CharT))
		const CharT null_char{};
		return *this << null_char;
	}

	/**
	 * @brief Operator to read a std::basic_string from the stream.
	 *
	 * Reads the size and contents of a std::basic_string from the device.
	 *
	 * @tparam CharT Character type of the string.
	 * @tparam Traits Traits class of the string.
	 * @tparam Allocator Allocator type of the string.
	 * @param data std::basic_string to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template<class CharT, class Traits = std::char_traits<CharT>, class Allocator = std::allocator<CharT>>
	inline DataStream& operator>>(std::basic_string<CharT, Traits, Allocator>& data) {
		uint32_t total_elements = 0;
		*this >> total_elements;

		if (total_elements == 0) {
			data.clear();
			return *this;
		}

		data.resize(total_elements - 1); // Exclude trailing null from string length

		// Reads payload characters
		readElementsInto<CharT>(data.begin(), data.end());

		// Consume and discard trailing null terminator from stream
		CharT null_char;
		return *this >> null_char;
	}

	/**
	 * @brief Operator to write a std::optional to the stream.
	 *
	 * Writes the presence and value (if any) of a std::optional to the device.
	 *
	 * @tparam T Type of the value contained in the std::optional.
	 * @param opt std::optional to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T>
	inline DataStream& operator<<(const std::optional<T>& opt) {
		const bool hasValue = opt.has_value();
		*this << hasValue;
		if (hasValue) {
			*this << *opt; // Unchecked access (safe because hasValue was checked)
		}
		return *this;
	}

	/**
	 * @brief Operator to read a std::optional from the stream.
	 *
	 * Reads the presence and value (if any) of a std::optional from the device.
	 *
	 * @tparam T Type of the value contained in the std::optional.
	 * @param opt std::optional to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T>
	inline DataStream& operator>>(std::optional<T>& opt) {
		bool hasValue = false;
		*this >> hasValue;

		if (hasValue) {
			if (opt.has_value()) {
				// Reuse existing memory buffer directly
				*this >> *opt;
			} else {
				// Emplace default value, then read directly into optional's buffer
				*this >> opt.emplace();
			}
		} else {
			opt.reset(); // Clear optional if no value present
		}
		return *this;
	}

	/**
	 * @brief Operator to write a std::pair to the stream.
	 *
	 * Writes both elements of a std::pair to the device.
	 *
	 * @tparam T1 Type of the first element in the pair.
	 * @tparam T2 Type of the second element in the pair.
	 * @param pair std::pair to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T1, typename T2>
	inline DataStream& operator<<(const std::pair<T1, T2>& pair) {
		return *this << pair.first << pair.second;
	}

	/**
	 * @brief Operator to read a std::pair from the stream.
	 *
	 * Reads both elements of a std::pair from the device.
	 *
	 * @tparam T1 Type of the first element in the pair.
	 * @tparam T2 Type of the second element in the pair.
	 * @param pair std::pair to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T1, typename T2>
	inline DataStream& operator>>(std::pair<T1, T2>& pair) {
		return *this >> const_cast<std::remove_const_t<T1>&>(pair.first)
		>> const_cast<std::remove_const_t<T2>&>(pair.second);
	}

	/**
	 * @brief Writes a range of elements to the stream.
	 *
	 * Writes the size and contents of a range of elements to the device.
	 *
	 * @tparam Element Type of the elements.
	 * @tparam Iterator Iterator type.
	 * @param first Beginning iterator of the range.
	 * @param last End iterator of the range.
	 * @param writeSize Whether to write the size of the range.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Element, typename Iterator>
	DataStream& writeElements(Iterator first, Iterator last, bool writeSize = true) {
		if (writeSize) {
			*this << static_cast<uint32_t>(std::distance(first, last));
		}

		// Check if endianness swap is unnecessary
		constexpr bool is_native_endian = (io_endianness == Util::Endian::Native);
		constexpr bool is_single_byte = (sizeof(Element) == 1);

		// Bulk write ONLY if single-byte OR if stream endianness matches host endianness
		if constexpr ((is_single_byte || is_native_endian) &&
					  std::is_trivially_copyable_v<Element> &&
					  std::contiguous_iterator<Iterator>) {
			if (first != last) {
				const auto bytes = static_cast<size_t>(std::distance(first, last)) * sizeof(Element);
				device.write(std::to_address(first), 1, bytes);
			}
		} else {
			// Must iterate so operator<<(Element) applies convert_endian
			std::for_each(first, last, [this](const auto& item) {
				*this << item;
			});
		}
		return *this;
	}

	/**
	 * @brief Reads a range of elements from the stream.
	 *
	 * Reads the contents of a range of elements from the device.
	 *
	 * @tparam Element Type of the elements.
	 * @tparam Iterator Iterator type.
	 * @param first Beginning iterator of the range.
	 * @param last End iterator of the range.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Element, typename Iterator>
	DataStream& readElementsInto(Iterator first, Iterator last) {
		constexpr bool is_native_endian = (io_endianness == Util::Endian::Native);
		constexpr bool is_single_byte = (sizeof(Element) == 1);

		if constexpr ((is_single_byte || is_native_endian) &&
					  std::is_trivially_copyable_v<Element> &&
					  std::contiguous_iterator<Iterator>) {
			if (first != last) {
				const auto bytes = static_cast<size_t>(std::distance(first, last)) * sizeof(Element);
				device.read(std::to_address(first), 1, bytes);
			}
		} else {
			// Must iterate so operator>>(Element&) applies convert_endian
			std::for_each(first, last, [this](auto&& item) {
				*this >> item;
			});
		}
		return *this;
	}

	/**
	 * @brief Operator to write a container to the stream.
	 *
	 * Writes the size and contents of a container to the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::VectorLike<Container>
	inline DataStream& operator<<(const Container& data) {
		*this << static_cast<uint32_t>(data.size());
		// Delegate iteration & bulk byte optimizations entirely to writeElements
		return writeElements<typename Container::value_type>(data.begin(), data.end(), false);
	}

	/**
	 * @brief Operator to read a container from the stream.
	 *
	 * Reads the size and contents of a container from the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::VectorLike<Container>
	inline DataStream& operator>>(Container& data) {
		uint32_t size = 0;
		*this >> size;
		data.resize(size);
		// Delegate iteration & bulk byte optimizations entirely to readElementsInto
		return readElementsInto<typename Container::value_type>(data.begin(), data.end());
	}

	/**
	 * @brief Operator to write a map-like container to the stream.
	 *
	 * Writes the size and contents of a map-like container to the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::MapLike<Container>
	inline DataStream& operator<<(const Container& data) {
		*this << static_cast<uint32_t>(data.size());
		// Maps store std::pair<const Key, Value>, which operator<< handles per pair
		return writeElements<typename Container::value_type>(data.begin(), data.end(), false);
	}

	/**
	 * @brief Operator to read a map-like container from the stream.
	 *
	 * Reads the size and contents of a map-like container from the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::MapLike<Container>
	inline DataStream& operator>>(Container& data) {
		uint32_t size = 0;
		*this >> size;
		data.clear(); // FIX 1: Clear existing elements before reading new ones

		// Pre-reserve for unordered_map / hash maps if supported
		if constexpr (requires { data.reserve(size); }) {
			data.reserve(size);
		}

		for (uint32_t i = 0; i < size; ++i) {
			typename Container::key_type tmpKey;
			typename Container::mapped_type tmpVal;
			*this >> tmpKey >> tmpVal;
			data.emplace(std::move(tmpKey), std::move(tmpVal));
		}
		return *this;
	}

	/**
	 * @brief Operator to write a sequential container to the stream.
	 *
	 * Writes the size and contents of a sequential container to the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::SequentialContainer<Container>
	inline DataStream& operator<<(const Container& data) {
		*this << static_cast<uint32_t>(data.size());
		// FIX 2: Added typename before Container::value_type
		return writeElements<typename Container::value_type>(data.begin(), data.end(), false);
	}

	/**
	 * @brief Operator to read a sequential container from the stream.
	 *
	 * Reads the size and contents of a sequential container from the device.
	 *
	 * @tparam Container Type of the container.
	 * @param data Container to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename Container>
		requires Util::SequentialContainer<Container>
	inline DataStream& operator>>(Container& data) {
		uint32_t size = 0;
		*this >> size;
		data.clear(); // FIX 1: Clear existing elements before reading new ones

		// Pre-reserve if the sequential container supports it (e.g., std::unordered_set)
		if constexpr (requires { data.reserve(size); }) {
			data.reserve(size);
		}

		for (uint32_t i = 0; i < size; ++i) {
			typename Container::value_type tmpData;
			*this >> tmpData;

			// Use emplace or insert depending on what the container supports
			if constexpr (requires { data.emplace_back(std::move(tmpData)); }) {
				data.emplace_back(std::move(tmpData));
			} else if constexpr (requires { data.emplace(std::move(tmpData)); }) {
				data.emplace(std::move(tmpData));
			} else {
				data.insert(std::move(tmpData));
			}
		}
		return *this;
	}

	/**
	 * @brief Operator to write a std::span to the stream.
	 *
	 * Writes the contents of a std::span to the device.
	 *
	 * @tparam T Type of the elements in the span.
	 * @param data std::span to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T>
	inline DataStream& operator<<(const std::span<const T>& data) {
		if constexpr(sizeof(T) == sizeof(std::byte)) {
			device.write(data.data(), 1, data.size());
		} else {
			return writeElements<T>(data.begin(), data.end(), false);
		}
		return *this;
	}

	/**
	 * @brief Operator to read a std::span from the stream.
	 *
	 * Reads the contents of a std::span from the device.
	 *
	 * @tparam T Type of the elements in the span.
	 * @param data std::span to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T>
	inline DataStream& operator>>(std::span<T>& data) {
		if constexpr(sizeof(T) == sizeof(std::byte)) {
			device.read(data.data(), 1, data.size());
		} else {
			readElementsInto<T>(data.begin(), data.end());
		}
		return *this;
	}

	/**
	 * @brief Operator to write a std::array to the stream.
	 *
	 * Writes the contents of a std::array to the device.
	 *
	 * @tparam T Type of the elements in the array.
	 * @tparam N Size of the array.
	 * @param data std::array to be written.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T, size_t N>
	inline DataStream& operator<<(const std::array<T, N>& data) {
		if constexpr(sizeof(T) == sizeof(std::byte)) {
			device.write(data.data(), 1, data.size());
		} else {
			return writeElements<T>(data.begin(), data.end(), false);
		}
		return *this;
	}

	/**
	 * @brief Operator to read a std::array from the stream.
	 *
	 * Reads the contents of a std::array from the device.
	 *
	 * @tparam T Type of the elements in the array.
	 * @tparam N Size of the array.
	 * @param data std::array to be read.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T, size_t N> inline DataStream& operator>>(std::array<T,N>& data) {
		if constexpr(sizeof(T) == sizeof(std::byte)) {
			device.read(data.data (), 1, data.size () );
			return *this;
		} else readElementsInto<T>(data.begin(), data.end());
		return *this;
	}


	// ----------------------------------------------------------------------------
	// Stream Operators
	// ----------------------------------------------------------------------------

	/**
	 * @brief Operator to read an unsigned LEB128 encoded value from the stream.
	 *
	 * @tparam T The unsigned integer type.
	 * @param wrapper ULEB128 wrapper containing a reference to the target variable.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> DataStream& operator>>(ULEB128<T> wrapper) {
		wrapper.ref = readULEB128<T>(device);
		return *this;
	}

	/**
	 * @brief Operator to write an unsigned LEB128 encoded value to the stream.
	 *
	 * @tparam T The unsigned integer type.
	 * @param wrapper ULEB128 wrapper containing a reference to the source variable.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> DataStream& operator<<(ULEB128<T> wrapper) {
		writeULEB128<T>(device, wrapper.ref);
		return *this;
	}

	/**
	 * @brief Operator to read a signed LEB128 encoded value from the stream.
	 *
	 * @tparam T The signed integer type.
	 * @param wrapper SLEB128 wrapper containing a reference to the target variable.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> DataStream& operator>>(SLEB128<T> wrapper) {
		wrapper.ref = readSLEB128<T>(device);
		return *this;
	}

	/**
	 * @brief Operator to write a signed LEB128 encoded value to the stream.
	 *
	 * @tparam T The signed integer type.
	 * @param wrapper SLEB128 wrapper containing a reference to the source variable.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> DataStream& operator<<(SLEB128<T> wrapper) {
		writeSLEB128<T>(device, wrapper.ref);
		return *this;
	}

	/**
	 * @brief Convenience function to read a value of type T from the stream and return it.
	 *
	 * @tparam T The type of value to read.
	 * @return The read value of type T.
	 */
	template <typename T> inline T read() {
		 T data;
		 *this >> data;
		 return data;
	};
	/**
	 * @brief Convenience function to read a value of enum type T from the stream and return it.
	 *
	 * @tparam T The enum type of value to read.
	 * @return The read value of type T.
	 */
	template <typename T> inline T read_enum() {
		 std::underlying_type_t<T> data;
		 *this >> data;
		 return static_cast<T>(data);
	};
	/**
	 * @brief Convenience function to read a value of enum type T from the stream.
	 *
	 * @tparam T The enum type of value to read.
	 * @param output The enum to be written to.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> inline DataStream& read_enum(T& output) {
		 std::underlying_type_t<T> data;
		 *this >> data;
		 output = static_cast<T>(data);
		 return *this;
	};
	/**
	 * @brief Convenience function to write a value of enum type T into the stream.
	 *
	 * @tparam T The enum type of value to written.
	 * @param output The enum to be written from.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> inline DataStream& write_enum(T output) {
		 return *this << static_cast<std::underlying_type_t<T>>(output);
	};

	/**
	 * @brief Convenience function to read a LEB128 encoded value of type T from the stream and return it.
	 *
	 * Automatically handles signed/unsigned LEB128 decoding based on the type T.
	 *
	 * @tparam T The integer type to read.
	 * @return The decoded value of type T.
	 */
	template <typename T> inline T readLEB128() {
		 T data;
		 *this >> Leb(data);
		 return data;
	};
	/**
	 * @brief Convenience function to read a LEB128 encoded value of type T from the stream and return it.
	 *
	 * Automatically handles signed/unsigned LEB128 decoding based on the type T.
	 *
	 * @tparam T The enum type to read.
	 * @return The decoded value of type T.
	 */
	template <typename T> inline T readLEB128_enum() {
		 std::underlying_type_t<T> data;
		 *this >> Leb(data);
		 return static_cast<T>(data);
	};
	/**
	 * @brief Convenience function to read a value of a LEB128 enum type T from the stream.
	 *
	 * Automatically handles signed/unsigned LEB128 decoding based on the type T.
	 *
	 * @tparam T The enum type of value to read.
	 * @param output The enum to be written to.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> inline DataStream& readLEB128_enum(T& output) {
		 std::underlying_type_t<T> data;
		 *this >> Leb(data);
		 output = static_cast<T>(data);
		 return *this;
	};
	/**
	 * @brief Convenience function to write a value of a LEB128 enum type T into the stream.
	 *
	 * Automatically handles signed/unsigned LEB128 decoding based on the type T.
	 *
	 * @tparam T The enum type of value to written.
	 * @param output The enum to be written from.
	 * @return Reference to the current DataStream instance.
	 */
	template <typename T> inline DataStream& writeLEB128_enum(T output) {
		 std::underlying_type_t<T> data = static_cast<std::underlying_type_t<T>>(output);
		 return *this << Leb(data);
	};
};

}
}
#endif // ELVDATASTREAM_HPP
