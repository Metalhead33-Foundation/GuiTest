#ifndef MH_SCRIPTING_BINARY_BINARYIO_HPP
#define MH_SCRIPTING_BINARY_BINARYIO_HPP
/**
 * @file BinaryIo.hpp
 * @brief Endian-aware scalar, batch, and schema-driven binary I/O over `Elv::Io::DataStream`.
 *
 * Exposes `Elv::Io::DataStream<Elv::Util::Endian::Little|Big>` and dynamic schemas
 * wire-compatible with @ref Elv::Io::ObjectDefinition (`ElvDataSerializationSchema.hpp`)
 * to both QuickJS and WasmJIT without hand-rolling integer codecs or raw memory layouts.
 */
#include <Elvavena/Io/ElvDataSerializationSchema.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Util/Serialization/ElvEndianness.hpp>
#include <Scripting/ScriptingLib.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Mh::Scripting::Binary {

/**
 * @brief Interpreted primitive scalar kind for dynamic binary and batch operations.
 */
enum class ScalarKind : std::uint8_t {
	Bool = 0,  ///< 1-byte boolean (`0` or non-zero).
	Int8,      ///< 1-byte signed integer.
	Uint8,     ///< 1-byte unsigned integer.
	Int16,     ///< 2-byte signed integer.
	Uint16,    ///< 2-byte unsigned integer.
	Int32,     ///< 4-byte signed integer.
	Uint32,    ///< 4-byte unsigned integer.
	Int64,     ///< 8-byte signed integer.
	Uint64,    ///< 8-byte unsigned integer.
	Float32,   ///< 4-byte IEEE 754 float.
	Float64    ///< 8-byte IEEE 754 double.
};

/**
 * @brief Returns the wire byte width of @p kind.
 * @param kind Scalar kind to measure.
 * @return Size in bytes (`1`, `2`, `4`, or `8`).
 */
MH_SCRIPTING_API std::size_t scalarByteWidth(ScalarKind kind) noexcept;

/**
 * @brief Parses a script-facing scalar type name (`"bool"`, `"i8"`, `"u8"`, `"i16"`, `"u16"`,
 *        `"i32"`, `"u32"`, `"i64"`, `"u64"`, `"f32"`, `"f64"`).
 * @param name Case-sensitive scalar spelling.
 * @return Matching @ref ScalarKind.
 * @throws std::invalid_argument When @p name is unrecognized.
 */
MH_SCRIPTING_API ScalarKind parseScalarKind(std::string_view name);

/**
 * @brief Returns the canonical script spelling of @p kind.
 * @param kind Scalar kind.
 * @return Static null-terminated spelling.
 */
MH_SCRIPTING_API const char* scalarKindName(ScalarKind kind) noexcept;

/**
 * @brief Parses an endianness string (`"little"`/`"le"` or `"big"`/`"be"`).
 * @param name Endianness spelling (case-insensitive).
 * @return Matching `Elv::Util::Endian`.
 * @throws std::invalid_argument When @p name is unrecognized.
 */
MH_SCRIPTING_API Elv::Util::Endian parseEndianness(std::string_view name);

/**
 * @brief Returns the canonical string spelling (`"little"` or `"big"`) of @p endianness.
 * @param endianness Byte order.
 * @return Static null-terminated spelling.
 */
MH_SCRIPTING_API const char* endiannessName(Elv::Util::Endian endianness) noexcept;

/**
 * @brief Bounds-checked endian-aware reader/writer over any `Elv::Io::Device`.
 *
 * All multi-byte reads and writes delegate strictly to
 * `Elv::Io::DataStream<Elv::Util::Endian::Little|Big, Elv::Io::Device>`.
 */
class MH_SCRIPTING_API BinaryStream {
public:
	/**
	 * @brief Constructs a stream borrowing @p device.
	 * @param device Underlying readable/writable `Elv::Io::Device`.
	 * @param endianness Default byte order for multi-byte operations.
	 */
	explicit BinaryStream(Elv::Io::Device& device,
						  Elv::Util::Endian endianness = Elv::Util::Endian::Little) noexcept
		: device_(device), endianness_(endianness)
	{
	}

	/** @brief Returns the borrowed underlying device. */
	Elv::Io::Device& device() noexcept { return device_; }
	/** @brief Returns the borrowed underlying device (const). */
	const Elv::Io::Device& device() const noexcept { return device_; }
	/** @brief Returns the current default byte order. */
	Elv::Util::Endian endianness() const noexcept { return endianness_; }
	/** @brief Changes the default byte order. */
	void setEndianness(Elv::Util::Endian endianness) noexcept { endianness_ = endianness; }

	/** @brief Returns the current cursor offset in bytes. */
	long tell() const { return device_.tell(); }
	/** @brief Returns the total device size in bytes. */
	std::size_t size() const { return device_.size(); }
	/** @brief Seeks relative to @p origin and returns the resulting position. */
	long seek(long offset, Elv::Io::SeekOrigin origin = Elv::Io::SeekOrigin::SET);

	/** @brief Reads one boolean byte. */
	bool readBool();
	/** @brief Writes one boolean byte. */
	void writeBool(bool value);

	/** @brief Reads one signed 8-bit integer. */
	std::int8_t readInt8();
	/** @brief Writes one signed 8-bit integer. */
	void writeInt8(std::int8_t value);

	/** @brief Reads one unsigned 8-bit integer. */
	std::uint8_t readUint8();
	/** @brief Writes one unsigned 8-bit integer. */
	void writeUint8(std::uint8_t value);

	/** @brief Reads one signed 16-bit integer using @p endianness. */
	std::int16_t readInt16(Elv::Util::Endian endianness);
	/** @brief Reads one signed 16-bit integer using the stream's default byte order. */
	std::int16_t readInt16() { return readInt16(endianness_); }
	/** @brief Writes one signed 16-bit integer using @p endianness. */
	void writeInt16(std::int16_t value, Elv::Util::Endian endianness);
	/** @brief Writes one signed 16-bit integer using the stream's default byte order. */
	void writeInt16(std::int16_t value) { writeInt16(value, endianness_); }

	/** @brief Reads one unsigned 16-bit integer using @p endianness. */
	std::uint16_t readUint16(Elv::Util::Endian endianness);
	/** @brief Reads one unsigned 16-bit integer using the stream's default byte order. */
	std::uint16_t readUint16() { return readUint16(endianness_); }
	/** @brief Writes one unsigned 16-bit integer using @p endianness. */
	void writeUint16(std::uint16_t value, Elv::Util::Endian endianness);
	/** @brief Writes one unsigned 16-bit integer using the stream's default byte order. */
	void writeUint16(std::uint16_t value) { writeUint16(value, endianness_); }

	/** @brief Reads one signed 32-bit integer using @p endianness. */
	std::int32_t readInt32(Elv::Util::Endian endianness);
	/** @brief Reads one signed 32-bit integer using the stream's default byte order. */
	std::int32_t readInt32() { return readInt32(endianness_); }
	/** @brief Writes one signed 32-bit integer using @p endianness. */
	void writeInt32(std::int32_t value, Elv::Util::Endian endianness);
	/** @brief Writes one signed 32-bit integer using the stream's default byte order. */
	void writeInt32(std::int32_t value) { writeInt32(value, endianness_); }

	/** @brief Reads one unsigned 32-bit integer using @p endianness. */
	std::uint32_t readUint32(Elv::Util::Endian endianness);
	/** @brief Reads one unsigned 32-bit integer using the stream's default byte order. */
	std::uint32_t readUint32() { return readUint32(endianness_); }
	/** @brief Writes one unsigned 32-bit integer using @p endianness. */
	void writeUint32(std::uint32_t value, Elv::Util::Endian endianness);
	/** @brief Writes one unsigned 32-bit integer using the stream's default byte order. */
	void writeUint32(std::uint32_t value) { writeUint32(value, endianness_); }

	/** @brief Reads one signed 64-bit integer using @p endianness. */
	std::int64_t readInt64(Elv::Util::Endian endianness);
	/** @brief Reads one signed 64-bit integer using the stream's default byte order. */
	std::int64_t readInt64() { return readInt64(endianness_); }
	/** @brief Writes one signed 64-bit integer using @p endianness. */
	void writeInt64(std::int64_t value, Elv::Util::Endian endianness);
	/** @brief Writes one signed 64-bit integer using the stream's default byte order. */
	void writeInt64(std::int64_t value) { writeInt64(value, endianness_); }

	/** @brief Reads one unsigned 64-bit integer using @p endianness. */
	std::uint64_t readUint64(Elv::Util::Endian endianness);
	/** @brief Reads one unsigned 64-bit integer using the stream's default byte order. */
	std::uint64_t readUint64() { return readUint64(endianness_); }
	/** @brief Writes one unsigned 64-bit integer using @p endianness. */
	void writeUint64(std::uint64_t value, Elv::Util::Endian endianness);
	/** @brief Writes one unsigned 64-bit integer using the stream's default byte order. */
	void writeUint64(std::uint64_t value) { writeUint64(value, endianness_); }

	/** @brief Reads one 32-bit IEEE 754 float using @p endianness. */
	float readFloat32(Elv::Util::Endian endianness);
	/** @brief Reads one 32-bit IEEE 754 float using the stream's default byte order. */
	float readFloat32() { return readFloat32(endianness_); }
	/** @brief Writes one 32-bit IEEE 754 float using @p endianness. */
	void writeFloat32(float value, Elv::Util::Endian endianness);
	/** @brief Writes one 32-bit IEEE 754 float using the stream's default byte order. */
	void writeFloat32(float value) { writeFloat32(value, endianness_); }

	/** @brief Reads one 64-bit IEEE 754 double using @p endianness. */
	double readFloat64(Elv::Util::Endian endianness);
	/** @brief Reads one 64-bit IEEE 754 double using the stream's default byte order. */
	double readFloat64() { return readFloat64(endianness_); }
	/** @brief Writes one 64-bit IEEE 754 double using @p endianness. */
	void writeFloat64(double value, Elv::Util::Endian endianness);
	/** @brief Writes one 64-bit IEEE 754 double using the stream's default byte order. */
	void writeFloat64(double value) { writeFloat64(value, endianness_); }

	/** @brief Reads exactly @p count raw bytes without any length prefix. */
	std::vector<std::byte> readRawBytes(std::size_t count);
	/** @brief Writes raw bytes without any length prefix. */
	void writeRawBytes(std::span<const std::byte> bytes);

	/**
	 * @brief Reads a `DataType::VAR_STRING` (`uint32_t` length incl. NUL + bytes + NUL).
	 * @param endianness Byte order of the length prefix.
	 */
	std::string readVarString(Elv::Util::Endian endianness);
	/** @brief Reads a `DataType::VAR_STRING` using the stream's default byte order. */
	std::string readVarString() { return readVarString(endianness_); }

	/**
	 * @brief Writes a `DataType::VAR_STRING` (`uint32_t` length incl. NUL + bytes + NUL).
	 * @param text UTF-8 text payload.
	 * @param endianness Byte order of the length prefix.
	 */
	void writeVarString(std::string_view text, Elv::Util::Endian endianness);
	/** @brief Writes a `DataType::VAR_STRING` using the stream's default byte order. */
	void writeVarString(std::string_view text) { writeVarString(text, endianness_); }

	/**
	 * @brief Reads a fixed-width `DataType::NSTRING` buffer, trimming trailing NUL bytes.
	 * @param byteLength Exact wire width in bytes.
	 */
	std::string readFixedString(std::uint32_t byteLength);

	/**
	 * @brief Writes a fixed-width `DataType::NSTRING` buffer, zero-padding or truncating to @p byteLength.
	 * @param text UTF-8 text payload.
	 * @param byteLength Exact wire width in bytes.
	 */
	void writeFixedString(std::string_view text, std::uint32_t byteLength);

	/**
	 * @brief Reads @p count homogeneous scalars of @p kind directly into a byte buffer in native byte order.
	 * @param kind Element scalar kind.
	 * @param count Number of elements to read.
	 * @param dstNativeBytes Destination span of size `count * scalarByteWidth(kind)`.
	 * @param endianness Wire byte order.
	 */
	void readScalarBatchBytes(ScalarKind kind, std::size_t count,
							  std::span<std::byte> dstNativeBytes,
							  Elv::Util::Endian endianness);

	/**
	 * @brief Writes @p count homogeneous scalars of @p kind from native byte order into @p endianness wire order.
	 * @param kind Element scalar kind.
	 * @param count Number of elements to write.
	 * @param srcNativeBytes Source span of size `count * scalarByteWidth(kind)`.
	 * @param endianness Wire byte order.
	 */
	void writeScalarBatchBytes(ScalarKind kind, std::size_t count,
							   std::span<const std::byte> srcNativeBytes,
							   Elv::Util::Endian endianness);

	/**
	 * @brief Reads @p count typed scalars into a `std::vector<T>` using `Elv::Io::DataStream`.
	 * @tparam T Arithmetic scalar type (`bool`, `int8_t`..`uint64_t`, `float`, `double`).
	 * @param count Number of elements to read.
	 * @param endianness Wire byte order.
	 */
	template <typename T>
	std::vector<T> readTypedArray(std::size_t count, Elv::Util::Endian endianness)
	{
		ensureReadable(count * sizeof(T));
		std::vector<T> out(count);
		if (count == 0) return out;
		if (endianness == Elv::Util::Endian::Little) {
			Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> stream(device_);
			for (T& v : out) stream >> v;
		} else {
			Elv::Io::DataStream<Elv::Util::Endian::Big, Elv::Io::Device> stream(device_);
			for (T& v : out) stream >> v;
		}
		return out;
	}

	/**
	 * @brief Writes a span of typed scalars using `Elv::Io::DataStream`.
	 * @tparam T Arithmetic scalar type (`bool`, `int8_t`..`uint64_t`, `float`, `double`).
	 * @param values Source elements.
	 * @param endianness Wire byte order.
	 */
	template <typename T>
	void writeTypedArray(std::span<const T> values, Elv::Util::Endian endianness)
	{
		if (values.empty()) return;
		if (endianness == Elv::Util::Endian::Little) {
			Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> stream(device_);
			for (const T& v : values) stream << v;
		} else {
			Elv::Io::DataStream<Elv::Util::Endian::Big, Elv::Io::Device> stream(device_);
			for (const T& v : values) stream << v;
		}
	}

	/**
	 * @brief Verifies at least @p byteCount bytes remain before reading.
	 * @param byteCount Required byte count.
	 * @throws std::out_of_range When fewer than @p byteCount bytes remain.
	 */
	void ensureReadable(std::size_t byteCount) const;

private:
	Elv::Io::Device& device_;
	Elv::Util::Endian endianness_ = Elv::Util::Endian::Little;
};

struct SchemaType;

/**
 * @brief Named field entry inside a dynamic @ref SchemaType object descriptor.
 */
struct SchemaField {
	/** @brief Field name used by script objects and diagnostics. */
	std::string name;
	/** @brief Field wire type descriptor. */
	std::shared_ptr<SchemaType> type;
};

/**
 * @brief Dynamic binary schema node mirroring @ref Elv::Io::DataType (`ElvDataSerializationSchema.hpp`).
 */
struct SchemaType {
	/** @brief Wire category matching `Elv::Io::DataType`. */
	Elv::Io::DataType dataType = Elv::Io::DataType::DUMMY;
	/** @brief Optional signed/unsigned/float interpretation for `INT8`..`INT64`. */
	ScalarKind scalarKind = ScalarKind::Uint8;
	/** @brief Fixed length for `NSTRING` (bytes) or `NARRAY` (elements). */
	std::uint32_t fixedLength = 0;
	/** @brief Ordered field list for `OBJECT`. */
	std::vector<SchemaField> fields;
	/** @brief Element schema for `VAR_ARRAY`, `NARRAY`, and `LIST`. */
	std::shared_ptr<SchemaType> elementType;
	/** @brief Key schema for `MAP`. */
	std::shared_ptr<SchemaType> keyType;
	/** @brief Value schema for `MAP`. */
	std::shared_ptr<SchemaType> valueType;

	/** @brief Helper constructing a scalar `SchemaType`. */
	static SchemaType scalar(ScalarKind kind);
	/** @brief Helper constructing a `VAR_STRING` `SchemaType`. */
	static SchemaType varString();
	/** @brief Helper constructing a fixed-width `NSTRING` `SchemaType`. */
	static SchemaType fixedString(std::uint32_t byteLength);
	/** @brief Helper constructing a `VAR_ARRAY` `SchemaType`. */
	static SchemaType varArray(SchemaType elem);
	/** @brief Helper constructing an `NARRAY` `SchemaType`. */
	static SchemaType fixedArray(SchemaType elem, std::uint32_t length);
	/** @brief Helper constructing a `LIST` `SchemaType`. */
	static SchemaType list(SchemaType elem);
	/** @brief Helper constructing a `MAP` `SchemaType`. */
	static SchemaType map(SchemaType key, SchemaType value);
	/** @brief Helper constructing an `OBJECT` `SchemaType`. */
	static SchemaType object(std::vector<SchemaField> objectFields);
};

struct BinaryValue;

/** @brief Ordered list of named object field values. */
using BinaryObjectValue = std::vector<std::pair<std::string, BinaryValue>>;
/** @brief Ordered list of map key/value pairs. */
using BinaryMapValue = std::vector<std::pair<BinaryValue, BinaryValue>>;

/**
 * @brief Dynamic value carrier for schema-driven serialization/deserialization.
 */
struct BinaryValue {
	/** @brief Active payload variant. */
	std::variant<
		std::monostate,
		bool,
		std::int64_t,
		std::uint64_t,
		double,
		std::string,
		std::vector<std::byte>,
		std::vector<BinaryValue>,
		BinaryObjectValue,
		BinaryMapValue
	> data;
};

/**
 * @brief Serializes @p value into @p device according to @p schema, wire-compatible with
 *        @ref Elv::Io::ObjectDefinition::serialize.
 * @param device Output device.
 * @param endianness Byte order for multi-byte primitives and length prefixes.
 * @param schema Schema governing wire encoding.
 * @param value Value to serialize.
 */
MH_SCRIPTING_API void serializeValue(Elv::Io::Device& device, Elv::Util::Endian endianness,
									 const SchemaType& schema, const BinaryValue& value);

/**
 * @brief Deserializes a value from @p device according to @p schema, wire-compatible with
 *        @ref Elv::Io::ObjectDefinition::deserialize.
 * @param device Input device.
 * @param endianness Byte order for multi-byte primitives and length prefixes.
 * @param schema Schema governing wire decoding.
 * @return Decoded dynamic value.
 */
MH_SCRIPTING_API BinaryValue deserializeValue(Elv::Io::Device& device, Elv::Util::Endian endianness,
											  const SchemaType& schema);

/**
 * @brief Reflects a C++ @ref Elv::Io::TypeDefinition into a dynamic @ref SchemaType.
 * @param def Source C++ type descriptor.
 * @param fallbackPrefix Field-name prefix used for nested anonymous objects.
 * @return Equivalent @ref SchemaType.
 */
MH_SCRIPTING_API SchemaType schemaFromElvType(const Elv::Io::TypeDefinition& def,
											   std::string_view fallbackPrefix = "field_");

/**
 * @brief Reflects a C++ @ref Elv::Io::ObjectDefinition into a dynamic @ref SchemaType.
 * @param def Source C++ object descriptor.
 * @param fieldNames Optional ordered field names aligned to `def.fields`.
 * @return Equivalent `DataType::OBJECT` @ref SchemaType.
 */
MH_SCRIPTING_API SchemaType schemaFromElvObject(const Elv::Io::ObjectDefinition& def,
												 std::span<const std::string_view> fieldNames = {});

} // namespace Mh::Scripting::Binary

#endif // MH_SCRIPTING_BINARY_BINARYIO_HPP
