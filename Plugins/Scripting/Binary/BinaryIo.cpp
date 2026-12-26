#include "BinaryIo.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

namespace Mh::Scripting::Binary {

namespace {

template <Elv::Util::Endian E, typename T>
T readOne(Elv::Io::Device& dev)
{
	Elv::Io::DataStream<E, Elv::Io::Device> stream(dev);
	T value{};
	stream >> value;
	return value;
}

template <Elv::Util::Endian E, typename T>
void writeOne(Elv::Io::Device& dev, T value)
{
	Elv::Io::DataStream<E, Elv::Io::Device> stream(dev);
	stream << value;
}

template <typename T>
T readWithEndian(BinaryStream& s, Elv::Util::Endian endianness)
{
	s.ensureReadable(sizeof(T));
	if (endianness == Elv::Util::Endian::Little) {
		return readOne<Elv::Util::Endian::Little, T>(s.device());
	}
	return readOne<Elv::Util::Endian::Big, T>(s.device());
}

template <typename T>
void writeWithEndian(BinaryStream& s, T value, Elv::Util::Endian endianness)
{
	if (endianness == Elv::Util::Endian::Little) {
		writeOne<Elv::Util::Endian::Little, T>(s.device(), value);
	} else {
		writeOne<Elv::Util::Endian::Big, T>(s.device(), value);
	}
}

std::int64_t asSigned(const BinaryValue& v)
{
	if (const auto* p = std::get_if<std::int64_t>(&v.data)) return *p;
	if (const auto* p = std::get_if<std::uint64_t>(&v.data)) return static_cast<std::int64_t>(*p);
	if (const auto* p = std::get_if<double>(&v.data)) return static_cast<std::int64_t>(*p);
	if (const auto* p = std::get_if<bool>(&v.data)) return *p ? 1 : 0;
	throw std::invalid_argument("Binary schema: expected signed numeric value");
}

std::uint64_t asUnsigned(const BinaryValue& v)
{
	if (const auto* p = std::get_if<std::uint64_t>(&v.data)) return *p;
	if (const auto* p = std::get_if<std::int64_t>(&v.data)) return static_cast<std::uint64_t>(*p);
	if (const auto* p = std::get_if<double>(&v.data)) return static_cast<std::uint64_t>(*p);
	if (const auto* p = std::get_if<bool>(&v.data)) return *p ? 1u : 0u;
	throw std::invalid_argument("Binary schema: expected unsigned numeric value");
}

double asDouble(const BinaryValue& v)
{
	if (const auto* p = std::get_if<double>(&v.data)) return *p;
	if (const auto* p = std::get_if<std::int64_t>(&v.data)) return static_cast<double>(*p);
	if (const auto* p = std::get_if<std::uint64_t>(&v.data)) return static_cast<double>(*p);
	if (const auto* p = std::get_if<bool>(&v.data)) return *p ? 1.0 : 0.0;
	throw std::invalid_argument("Binary schema: expected floating-point value");
}

void writeScalar(BinaryStream& s, ScalarKind kind, const BinaryValue& value, Elv::Util::Endian endian)
{
	switch (kind) {
		case ScalarKind::Bool:    s.writeBool(asUnsigned(value) != 0); break;
		case ScalarKind::Int8:    s.writeInt8(static_cast<std::int8_t>(asSigned(value))); break;
		case ScalarKind::Uint8:   s.writeUint8(static_cast<std::uint8_t>(asUnsigned(value))); break;
		case ScalarKind::Int16:   s.writeInt16(static_cast<std::int16_t>(asSigned(value)), endian); break;
		case ScalarKind::Uint16:  s.writeUint16(static_cast<std::uint16_t>(asUnsigned(value)), endian); break;
		case ScalarKind::Int32:   s.writeInt32(static_cast<std::int32_t>(asSigned(value)), endian); break;
		case ScalarKind::Uint32:  s.writeUint32(static_cast<std::uint32_t>(asUnsigned(value)), endian); break;
		case ScalarKind::Int64:   s.writeInt64(asSigned(value), endian); break;
		case ScalarKind::Uint64:  s.writeUint64(asUnsigned(value), endian); break;
		case ScalarKind::Float32: s.writeFloat32(static_cast<float>(asDouble(value)), endian); break;
		case ScalarKind::Float64: s.writeFloat64(asDouble(value), endian); break;
	}
}

BinaryValue readScalar(BinaryStream& s, ScalarKind kind, Elv::Util::Endian endian)
{
	switch (kind) {
		case ScalarKind::Bool:    return BinaryValue{ s.readBool() };
		case ScalarKind::Int8:    return BinaryValue{ static_cast<std::int64_t>(s.readInt8()) };
		case ScalarKind::Uint8:   return BinaryValue{ static_cast<std::uint64_t>(s.readUint8()) };
		case ScalarKind::Int16:   return BinaryValue{ static_cast<std::int64_t>(s.readInt16(endian)) };
		case ScalarKind::Uint16:  return BinaryValue{ static_cast<std::uint64_t>(s.readUint16(endian)) };
		case ScalarKind::Int32:   return BinaryValue{ static_cast<std::int64_t>(s.readInt32(endian)) };
		case ScalarKind::Uint32:  return BinaryValue{ static_cast<std::uint64_t>(s.readUint32(endian)) };
		case ScalarKind::Int64:   return BinaryValue{ s.readInt64(endian) };
		case ScalarKind::Uint64:  return BinaryValue{ s.readUint64(endian) };
		case ScalarKind::Float32: return BinaryValue{ static_cast<double>(s.readFloat32(endian)) };
		case ScalarKind::Float64: return BinaryValue{ s.readFloat64(endian) };
	}
	return BinaryValue{};
}

ScalarKind defaultScalarKindFor(Elv::Io::DataType dt)
{
	switch (dt) {
		case Elv::Io::DataType::INT8:  return ScalarKind::Uint8;
		case Elv::Io::DataType::INT16: return ScalarKind::Uint16;
		case Elv::Io::DataType::INT32: return ScalarKind::Uint32;
		case Elv::Io::DataType::INT64: return ScalarKind::Uint64;
		default:                       return ScalarKind::Uint8;
	}
}

const BinaryValue* findObjectField(const BinaryObjectValue& obj, const std::string& name)
{
	for (const auto& [k, v] : obj) {
		if (k == name) return &v;
	}
	return nullptr;
}

template <typename T>
void readBatchTyped(BinaryStream& s, std::size_t count, std::span<std::byte> dst, Elv::Util::Endian endian)
{
	const std::size_t bytesNeeded = count * sizeof(T);
	if (dst.size() < bytesNeeded) {
		throw std::invalid_argument("BinaryStream: destination buffer is too small for batch read");
	}
	const std::vector<T> values = s.readTypedArray<T>(count, endian);
	if (bytesNeeded > 0) {
		std::memcpy(dst.data(), values.data(), bytesNeeded);
	}
}

template <typename T>
void writeBatchTyped(BinaryStream& s, std::size_t count, std::span<const std::byte> src, Elv::Util::Endian endian)
{
	const std::size_t bytesNeeded = count * sizeof(T);
	if (src.size() < bytesNeeded) {
		throw std::invalid_argument("BinaryStream: source buffer is too small for batch write");
	}
	std::vector<T> values(count);
	if (bytesNeeded > 0) {
		std::memcpy(values.data(), src.data(), bytesNeeded);
	}
	s.writeTypedArray<T>(values, endian);
}

} // namespace

std::size_t scalarByteWidth(ScalarKind kind) noexcept
{
	switch (kind) {
		case ScalarKind::Bool:
		case ScalarKind::Int8:
		case ScalarKind::Uint8:   return 1;
		case ScalarKind::Int16:
		case ScalarKind::Uint16:  return 2;
		case ScalarKind::Int32:
		case ScalarKind::Uint32:
		case ScalarKind::Float32: return 4;
		case ScalarKind::Int64:
		case ScalarKind::Uint64:
		case ScalarKind::Float64: return 8;
	}
	return 1;
}

ScalarKind parseScalarKind(std::string_view name)
{
	if (name == "bool") return ScalarKind::Bool;
	if (name == "i8" || name == "int8") return ScalarKind::Int8;
	if (name == "u8" || name == "uint8") return ScalarKind::Uint8;
	if (name == "i16" || name == "int16") return ScalarKind::Int16;
	if (name == "u16" || name == "uint16") return ScalarKind::Uint16;
	if (name == "i32" || name == "int32") return ScalarKind::Int32;
	if (name == "u32" || name == "uint32") return ScalarKind::Uint32;
	if (name == "i64" || name == "int64") return ScalarKind::Int64;
	if (name == "u64" || name == "uint64") return ScalarKind::Uint64;
	if (name == "f32" || name == "float32" || name == "float") return ScalarKind::Float32;
	if (name == "f64" || name == "float64" || name == "double") return ScalarKind::Float64;
	throw std::invalid_argument("Unknown binary scalar kind: '" + std::string(name) + "'");
}

const char* scalarKindName(ScalarKind kind) noexcept
{
	switch (kind) {
		case ScalarKind::Bool:    return "bool";
		case ScalarKind::Int8:    return "i8";
		case ScalarKind::Uint8:   return "u8";
		case ScalarKind::Int16:   return "i16";
		case ScalarKind::Uint16:  return "u16";
		case ScalarKind::Int32:   return "i32";
		case ScalarKind::Uint32:  return "u32";
		case ScalarKind::Int64:   return "i64";
		case ScalarKind::Uint64:  return "u64";
		case ScalarKind::Float32: return "f32";
		case ScalarKind::Float64: return "f64";
	}
	return "u8";
}

Elv::Util::Endian parseEndianness(std::string_view name)
{
	std::string lower(name);
	std::transform(lower.begin(), lower.end(), lower.begin(),
				   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (lower == "little" || lower == "le") return Elv::Util::Endian::Little;
	if (lower == "big" || lower == "be") return Elv::Util::Endian::Big;
	throw std::invalid_argument("Unknown endianness: '" + std::string(name) + "'");
}

const char* endiannessName(Elv::Util::Endian endianness) noexcept
{
	return endianness == Elv::Util::Endian::Big ? "big" : "little";
}

long BinaryStream::seek(long offset, Elv::Io::SeekOrigin origin)
{
	if (device_.seek(offset, origin) != 0) {
		throw std::out_of_range("BinaryStream: seek offset rejected by device");
	}
	return device_.tell();
}

void BinaryStream::ensureReadable(std::size_t byteCount) const
{
	const long pos = device_.tell();
	const std::size_t total = device_.size();
	if (pos < 0) {
		throw std::out_of_range("BinaryStream: device cursor is invalid");
	}
	const std::size_t upos = static_cast<std::size_t>(pos);
	if (upos > total || byteCount > total - upos) {
		throw std::out_of_range("BinaryStream: unexpected EOF while reading binary data");
	}
}

bool BinaryStream::readBool() { return readUint8() != 0; }
void BinaryStream::writeBool(bool value) { writeUint8(value ? 1u : 0u); }

std::int8_t BinaryStream::readInt8() { return readWithEndian<std::int8_t>(*this, endianness_); }
void BinaryStream::writeInt8(std::int8_t value) { writeWithEndian<std::int8_t>(*this, value, endianness_); }

std::uint8_t BinaryStream::readUint8() { return readWithEndian<std::uint8_t>(*this, endianness_); }
void BinaryStream::writeUint8(std::uint8_t value) { writeWithEndian<std::uint8_t>(*this, value, endianness_); }

std::int16_t BinaryStream::readInt16(Elv::Util::Endian e) { return readWithEndian<std::int16_t>(*this, e); }
void BinaryStream::writeInt16(std::int16_t v, Elv::Util::Endian e) { writeWithEndian<std::int16_t>(*this, v, e); }

std::uint16_t BinaryStream::readUint16(Elv::Util::Endian e) { return readWithEndian<std::uint16_t>(*this, e); }
void BinaryStream::writeUint16(std::uint16_t v, Elv::Util::Endian e) { writeWithEndian<std::uint16_t>(*this, v, e); }

std::int32_t BinaryStream::readInt32(Elv::Util::Endian e) { return readWithEndian<std::int32_t>(*this, e); }
void BinaryStream::writeInt32(std::int32_t v, Elv::Util::Endian e) { writeWithEndian<std::int32_t>(*this, v, e); }

std::uint32_t BinaryStream::readUint32(Elv::Util::Endian e) { return readWithEndian<std::uint32_t>(*this, e); }
void BinaryStream::writeUint32(std::uint32_t v, Elv::Util::Endian e) { writeWithEndian<std::uint32_t>(*this, v, e); }

std::int64_t BinaryStream::readInt64(Elv::Util::Endian e) { return readWithEndian<std::int64_t>(*this, e); }
void BinaryStream::writeInt64(std::int64_t v, Elv::Util::Endian e) { writeWithEndian<std::int64_t>(*this, v, e); }

std::uint64_t BinaryStream::readUint64(Elv::Util::Endian e) { return readWithEndian<std::uint64_t>(*this, e); }
void BinaryStream::writeUint64(std::uint64_t v, Elv::Util::Endian e) { writeWithEndian<std::uint64_t>(*this, v, e); }

float BinaryStream::readFloat32(Elv::Util::Endian e) { return readWithEndian<float>(*this, e); }
void BinaryStream::writeFloat32(float v, Elv::Util::Endian e) { writeWithEndian<float>(*this, v, e); }

double BinaryStream::readFloat64(Elv::Util::Endian e) { return readWithEndian<double>(*this, e); }
void BinaryStream::writeFloat64(double v, Elv::Util::Endian e) { writeWithEndian<double>(*this, v, e); }

std::vector<std::byte> BinaryStream::readRawBytes(std::size_t count)
{
	ensureReadable(count);
	std::vector<std::byte> out(count);
	if (count > 0) {
		const std::size_t got = device_.read(out.data(), 1, count);
		if (got != count) {
			throw std::out_of_range("BinaryStream: short read on raw bytes");
		}
	}
	return out;
}

void BinaryStream::writeRawBytes(std::span<const std::byte> bytes)
{
	if (!bytes.empty()) {
		const std::size_t put = device_.write(bytes.data(), 1, bytes.size());
		if (put != bytes.size()) {
			throw std::runtime_error("BinaryStream: short write on raw bytes");
		}
	}
}

std::string BinaryStream::readVarString(Elv::Util::Endian endianness)
{
	const std::uint32_t wireLen = readUint32(endianness);
	if (wireLen == 0) {
		return {};
	}
	ensureReadable(wireLen);
	std::string out(static_cast<std::size_t>(wireLen - 1u), '\0');
	if (!out.empty()) {
		device_.read(out.data(), 1, out.size());
	}
	char nul = '\0';
	device_.read(&nul, 1, 1);
	return out;
}

void BinaryStream::writeVarString(std::string_view text, Elv::Util::Endian endianness)
{
	const std::uint32_t wireLen = static_cast<std::uint32_t>(text.size() + 1u);
	writeUint32(wireLen, endianness);
	if (!text.empty()) {
		device_.write(text.data(), 1, text.size());
	}
	const char nul = '\0';
	device_.write(&nul, 1, 1);
}

std::string BinaryStream::readFixedString(std::uint32_t byteLength)
{
	ensureReadable(byteLength);
	std::string out(byteLength, '\0');
	if (byteLength > 0) {
		device_.read(out.data(), 1, byteLength);
	}
	const std::size_t firstNul = out.find('\0');
	if (firstNul != std::string::npos) {
		out.resize(firstNul);
	}
	return out;
}

void BinaryStream::writeFixedString(std::string_view text, std::uint32_t byteLength)
{
	std::string buf(byteLength, '\0');
	const std::size_t copyLen = std::min<std::size_t>(text.size(), byteLength);
	if (copyLen > 0) {
		std::memcpy(buf.data(), text.data(), copyLen);
	}
	if (byteLength > 0) {
		device_.write(buf.data(), 1, byteLength);
	}
}

void BinaryStream::readScalarBatchBytes(ScalarKind kind, std::size_t count,
										std::span<std::byte> dstNativeBytes,
										Elv::Util::Endian endianness)
{
	switch (kind) {
		case ScalarKind::Bool:    readBatchTyped<std::uint8_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Int8:    readBatchTyped<std::int8_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Uint8:   readBatchTyped<std::uint8_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Int16:   readBatchTyped<std::int16_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Uint16:  readBatchTyped<std::uint16_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Int32:   readBatchTyped<std::int32_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Uint32:  readBatchTyped<std::uint32_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Int64:   readBatchTyped<std::int64_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Uint64:  readBatchTyped<std::uint64_t>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Float32: readBatchTyped<float>(*this, count, dstNativeBytes, endianness); break;
		case ScalarKind::Float64: readBatchTyped<double>(*this, count, dstNativeBytes, endianness); break;
	}
}

void BinaryStream::writeScalarBatchBytes(ScalarKind kind, std::size_t count,
										 std::span<const std::byte> srcNativeBytes,
										 Elv::Util::Endian endianness)
{
	switch (kind) {
		case ScalarKind::Bool:    writeBatchTyped<std::uint8_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Int8:    writeBatchTyped<std::int8_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Uint8:   writeBatchTyped<std::uint8_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Int16:   writeBatchTyped<std::int16_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Uint16:  writeBatchTyped<std::uint16_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Int32:   writeBatchTyped<std::int32_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Uint32:  writeBatchTyped<std::uint32_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Int64:   writeBatchTyped<std::int64_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Uint64:  writeBatchTyped<std::uint64_t>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Float32: writeBatchTyped<float>(*this, count, srcNativeBytes, endianness); break;
		case ScalarKind::Float64: writeBatchTyped<double>(*this, count, srcNativeBytes, endianness); break;
	}
}

SchemaType SchemaType::scalar(ScalarKind kind)
{
	SchemaType t;
	t.scalarKind = kind;
	switch (kind) {
		case ScalarKind::Bool:
		case ScalarKind::Int8:
		case ScalarKind::Uint8:   t.dataType = Elv::Io::DataType::INT8; break;
		case ScalarKind::Int16:
		case ScalarKind::Uint16:  t.dataType = Elv::Io::DataType::INT16; break;
		case ScalarKind::Int32:
		case ScalarKind::Uint32:
		case ScalarKind::Float32: t.dataType = Elv::Io::DataType::INT32; break;
		case ScalarKind::Int64:
		case ScalarKind::Uint64:
		case ScalarKind::Float64: t.dataType = Elv::Io::DataType::INT64; break;
	}
	return t;
}

SchemaType SchemaType::varString()
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::VAR_STRING;
	return t;
}

SchemaType SchemaType::fixedString(std::uint32_t byteLength)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::NSTRING;
	t.fixedLength = byteLength;
	return t;
}

SchemaType SchemaType::varArray(SchemaType elem)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::VAR_ARRAY;
	t.elementType = std::make_shared<SchemaType>(std::move(elem));
	return t;
}

SchemaType SchemaType::fixedArray(SchemaType elem, std::uint32_t length)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::NARRAY;
	t.fixedLength = length;
	t.elementType = std::make_shared<SchemaType>(std::move(elem));
	return t;
}

SchemaType SchemaType::list(SchemaType elem)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::LIST;
	t.elementType = std::make_shared<SchemaType>(std::move(elem));
	return t;
}

SchemaType SchemaType::map(SchemaType key, SchemaType value)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::MAP;
	t.keyType = std::make_shared<SchemaType>(std::move(key));
	t.valueType = std::make_shared<SchemaType>(std::move(value));
	return t;
}

SchemaType SchemaType::object(std::vector<SchemaField> objectFields)
{
	SchemaType t;
	t.dataType = Elv::Io::DataType::OBJECT;
	t.fields = std::move(objectFields);
	return t;
}

void serializeValue(Elv::Io::Device& device, Elv::Util::Endian endianness,
					const SchemaType& schema, const BinaryValue& value)
{
	BinaryStream s(device, endianness);
	switch (schema.dataType) {
		case Elv::Io::DataType::DUMMY:
			break;
		case Elv::Io::DataType::INT8:
		case Elv::Io::DataType::INT16:
		case Elv::Io::DataType::INT32:
		case Elv::Io::DataType::INT64:
			writeScalar(s, schema.scalarKind, value, endianness);
			break;
		case Elv::Io::DataType::VAR_STRING: {
			const auto* str = std::get_if<std::string>(&value.data);
			if (str == nullptr) {
				throw std::invalid_argument("Binary schema: expected string for VAR_STRING");
			}
			s.writeVarString(*str, endianness);
			break;
		}
		case Elv::Io::DataType::NSTRING: {
			const auto* str = std::get_if<std::string>(&value.data);
			if (str == nullptr) {
				throw std::invalid_argument("Binary schema: expected string for NSTRING");
			}
			s.writeFixedString(*str, schema.fixedLength);
			break;
		}
		case Elv::Io::DataType::OBJECT: {
			const auto* obj = std::get_if<BinaryObjectValue>(&value.data);
			if (obj == nullptr) {
				throw std::invalid_argument("Binary schema: expected object for OBJECT");
			}
			for (const SchemaField& field : schema.fields) {
				const BinaryValue* fv = findObjectField(*obj, field.name);
				if (fv == nullptr) {
					throw std::invalid_argument("Binary schema: missing object field '" + field.name + "'");
				}
				serializeValue(device, endianness, *field.type, *fv);
			}
			break;
		}
		case Elv::Io::DataType::VAR_ARRAY:
		case Elv::Io::DataType::LIST: {
			if (!schema.elementType) {
				throw std::invalid_argument("Binary schema: array/list missing elementType");
			}
			const auto* arr = std::get_if<std::vector<BinaryValue>>(&value.data);
			if (arr == nullptr) {
				throw std::invalid_argument("Binary schema: expected array for VAR_ARRAY/LIST");
			}
			s.writeUint32(static_cast<std::uint32_t>(arr->size()), endianness);
			for (const BinaryValue& elem : *arr) {
				serializeValue(device, endianness, *schema.elementType, elem);
			}
			break;
		}
		case Elv::Io::DataType::NARRAY: {
			if (!schema.elementType) {
				throw std::invalid_argument("Binary schema: NARRAY missing elementType");
			}
			const auto* arr = std::get_if<std::vector<BinaryValue>>(&value.data);
			if (arr == nullptr || arr->size() != schema.fixedLength) {
				throw std::invalid_argument("Binary schema: NARRAY element count mismatch");
			}
			for (const BinaryValue& elem : *arr) {
				serializeValue(device, endianness, *schema.elementType, elem);
			}
			break;
		}
		case Elv::Io::DataType::MAP: {
			if (!schema.keyType || !schema.valueType) {
				throw std::invalid_argument("Binary schema: MAP missing keyType or valueType");
			}
			const auto* mapVal = std::get_if<BinaryMapValue>(&value.data);
			if (mapVal == nullptr) {
				throw std::invalid_argument("Binary schema: expected map for MAP");
			}
			s.writeUint32(static_cast<std::uint32_t>(mapVal->size()), endianness);
			for (const auto& [k, v] : *mapVal) {
				serializeValue(device, endianness, *schema.keyType, k);
				serializeValue(device, endianness, *schema.valueType, v);
			}
			break;
		}
	}
}

BinaryValue deserializeValue(Elv::Io::Device& device, Elv::Util::Endian endianness,
							 const SchemaType& schema)
{
	BinaryStream s(device, endianness);
	switch (schema.dataType) {
		case Elv::Io::DataType::DUMMY:
			return BinaryValue{};
		case Elv::Io::DataType::INT8:
		case Elv::Io::DataType::INT16:
		case Elv::Io::DataType::INT32:
		case Elv::Io::DataType::INT64:
			return readScalar(s, schema.scalarKind, endianness);
		case Elv::Io::DataType::VAR_STRING:
			return BinaryValue{ s.readVarString(endianness) };
		case Elv::Io::DataType::NSTRING:
			return BinaryValue{ s.readFixedString(schema.fixedLength) };
		case Elv::Io::DataType::OBJECT: {
			BinaryObjectValue obj;
			obj.reserve(schema.fields.size());
			for (const SchemaField& field : schema.fields) {
				obj.emplace_back(field.name, deserializeValue(device, endianness, *field.type));
			}
			return BinaryValue{ std::move(obj) };
		}
		case Elv::Io::DataType::VAR_ARRAY:
		case Elv::Io::DataType::LIST: {
			if (!schema.elementType) {
				throw std::invalid_argument("Binary schema: array/list missing elementType");
			}
			const std::uint32_t count = s.readUint32(endianness);
			std::vector<BinaryValue> arr;
			arr.reserve(count);
			for (std::uint32_t i = 0; i < count; ++i) {
				arr.push_back(deserializeValue(device, endianness, *schema.elementType));
			}
			return BinaryValue{ std::move(arr) };
		}
		case Elv::Io::DataType::NARRAY: {
			if (!schema.elementType) {
				throw std::invalid_argument("Binary schema: NARRAY missing elementType");
			}
			std::vector<BinaryValue> arr;
			arr.reserve(schema.fixedLength);
			for (std::uint32_t i = 0; i < schema.fixedLength; ++i) {
				arr.push_back(deserializeValue(device, endianness, *schema.elementType));
			}
			return BinaryValue{ std::move(arr) };
		}
		case Elv::Io::DataType::MAP: {
			if (!schema.keyType || !schema.valueType) {
				throw std::invalid_argument("Binary schema: MAP missing keyType or valueType");
			}
			const std::uint32_t count = s.readUint32(endianness);
			BinaryMapValue mapVal;
			mapVal.reserve(count);
			for (std::uint32_t i = 0; i < count; ++i) {
				BinaryValue k = deserializeValue(device, endianness, *schema.keyType);
				BinaryValue v = deserializeValue(device, endianness, *schema.valueType);
				mapVal.emplace_back(std::move(k), std::move(v));
			}
			return BinaryValue{ std::move(mapVal) };
		}
	}
	return BinaryValue{};
}

SchemaType schemaFromElvType(const Elv::Io::TypeDefinition& def, std::string_view fallbackPrefix)
{
	switch (def.dataType) {
		case Elv::Io::DataType::DUMMY:
			return SchemaType{};
		case Elv::Io::DataType::INT8:
		case Elv::Io::DataType::INT16:
		case Elv::Io::DataType::INT32:
		case Elv::Io::DataType::INT64:
			return SchemaType::scalar(defaultScalarKindFor(def.dataType));
		case Elv::Io::DataType::VAR_STRING:
			return SchemaType::varString();
		case Elv::Io::DataType::NSTRING:
			return SchemaType::fixedString(def.length);
		case Elv::Io::DataType::VAR_ARRAY:
			return SchemaType::varArray(
				schemaFromElvType(*static_cast<const Elv::Io::TypeDefinition*>(def.subType), fallbackPrefix));
		case Elv::Io::DataType::NARRAY:
			return SchemaType::fixedArray(
				schemaFromElvType(*static_cast<const Elv::Io::TypeDefinition*>(def.subType), fallbackPrefix),
				def.length);
		case Elv::Io::DataType::LIST:
			return SchemaType::list(
				schemaFromElvType(*static_cast<const Elv::Io::TypeDefinition*>(def.subType), fallbackPrefix));
		case Elv::Io::DataType::MAP: {
			const auto* pair = static_cast<const Elv::Io::MapTypedef*>(def.subType);
			return SchemaType::map(
				schemaFromElvType(pair->first, fallbackPrefix),
				schemaFromElvType(pair->second, fallbackPrefix));
		}
		case Elv::Io::DataType::OBJECT:
			return schemaFromElvObject(*static_cast<const Elv::Io::ObjectDefinition*>(def.subType), {});
	}
	return SchemaType{};
}

SchemaType schemaFromElvObject(const Elv::Io::ObjectDefinition& def,
							   std::span<const std::string_view> fieldNames)
{
	std::vector<SchemaField> fields;
	fields.reserve(def.fieldCount);
	for (std::size_t i = 0; i < def.fieldCount; ++i) {
		SchemaField f;
		f.name = (i < fieldNames.size() && !fieldNames[i].empty())
			? std::string(fieldNames[i])
			: ("field_" + std::to_string(i));
		f.type = std::make_shared<SchemaType>(schemaFromElvType(*def.fields[i].typeDef));
		fields.push_back(std::move(f));
	}
	return SchemaType::object(std::move(fields));
}

} // namespace Mh::Scripting::Binary
