#include "BinaryQuickJs.hpp"
#include "BinaryIo.hpp"
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Scripting/QuickJS/JsBindingRuntime.hpp>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Mh::Scripting::Binary {

namespace {

struct BufferState {
	Euph::Io::MemoryDevice device;
	BinaryStream stream;

	explicit BufferState(Elv::Util::Endian endianness)
		: device(Elv::Io::Mode::READ_WRITE), stream(device, endianness)
	{
	}

	BufferState(std::span<const std::byte> initial, Elv::Util::Endian endianness)
		: device(Elv::Io::Mode::READ_WRITE), stream(device, endianness)
	{
		if (!initial.empty()) {
			device.write(initial.data(), 1, initial.size());
			device.seek(0, Elv::Io::SeekOrigin::SET);
		}
	}
};

using BufferHolder = Mh::Scripting::Qjs::NativeHolder<
	BufferState, Mh::Scripting::Qjs::NativeOwnership::Unique>;
using SchemaHolder = Mh::Scripting::Qjs::NativeHolder<
	SchemaType, Mh::Scripting::Qjs::NativeOwnership::Unique>;

JSClassID gBufferClassId = 0;
JSClassID gSchemaClassId = 0;

Elv::Util::Endian optionalEndianArg(JSContext* cx, int argc, JSValueConst* argv,
									int index, Elv::Util::Endian fallback)
{
	if (argc <= index || JS_IsUndefined(argv[index]) || JS_IsNull(argv[index])) {
		return fallback;
	}
	return parseEndianness(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[index]));
}

JSValue valueToJs(JSContext* cx, const BinaryValue& val)
{
	if (std::holds_alternative<std::monostate>(val.data)) return JS_NULL;
	if (const auto* b = std::get_if<bool>(&val.data)) return JS_NewBool(cx, *b);
	if (const auto* i = std::get_if<std::int64_t>(&val.data)) {
		if (*i >= -2147483648LL && *i <= 2147483647LL) {
			return JS_NewInt32(cx, static_cast<std::int32_t>(*i));
		}
		return JS_NewBigInt64(cx, *i);
	}
	if (const auto* u = std::get_if<std::uint64_t>(&val.data)) {
		if (*u <= 0xFFFFFFFFULL) {
			return JS_NewUint32(cx, static_cast<std::uint32_t>(*u));
		}
		return JS_NewBigUint64(cx, *u);
	}
	if (const auto* d = std::get_if<double>(&val.data)) return JS_NewFloat64(cx, *d);
	if (const auto* s = std::get_if<std::string>(&val.data)) return JS_NewStringLen(cx, s->data(), s->size());
	if (const auto* bytes = std::get_if<std::vector<std::byte>>(&val.data)) {
		return JS_NewUint8ArrayCopy(cx, reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size());
	}
	if (const auto* arr = std::get_if<std::vector<BinaryValue>>(&val.data)) {
		JSValue jsArr = JS_NewArray(cx);
		if (JS_IsException(jsArr)) return JS_EXCEPTION;
		for (std::size_t idx = 0; idx < arr->size(); ++idx) {
			JSValue elem = valueToJs(cx, (*arr)[idx]);
			if (JS_IsException(elem)) {
				JS_FreeValue(cx, jsArr);
				return JS_EXCEPTION;
			}
			JS_SetPropertyUint32(cx, jsArr, static_cast<std::uint32_t>(idx), elem);
		}
		return jsArr;
	}
	if (const auto* obj = std::get_if<BinaryObjectValue>(&val.data)) {
		JSValue jsObj = JS_NewObjectProto(cx, JS_NULL);
		if (JS_IsException(jsObj)) return JS_EXCEPTION;
		for (const auto& [k, v] : *obj) {
			JSValue fv = valueToJs(cx, v);
			if (JS_IsException(fv)) {
				JS_FreeValue(cx, jsObj);
				return JS_EXCEPTION;
			}
			JS_SetPropertyStr(cx, jsObj, k.c_str(), fv);
		}
		return jsObj;
	}
	if (const auto* mapVal = std::get_if<BinaryMapValue>(&val.data)) {
		JSValue entries = JS_NewArray(cx);
		if (JS_IsException(entries)) return JS_EXCEPTION;
		for (std::size_t idx = 0; idx < mapVal->size(); ++idx) {
			JSValue pair = JS_NewArray(cx);
			JSValue k = valueToJs(cx, (*mapVal)[idx].first);
			JSValue v = valueToJs(cx, (*mapVal)[idx].second);
			if (JS_IsException(pair) || JS_IsException(k) || JS_IsException(v)) {
				JS_FreeValue(cx, pair);
				JS_FreeValue(cx, k);
				JS_FreeValue(cx, v);
				JS_FreeValue(cx, entries);
				return JS_EXCEPTION;
			}
			JS_SetPropertyUint32(cx, pair, 0, k);
			JS_SetPropertyUint32(cx, pair, 1, v);
			JS_SetPropertyUint32(cx, entries, static_cast<std::uint32_t>(idx), pair);
		}
		JSValue global = JS_GetGlobalObject(cx);
		JSValue mapCtor = JS_GetPropertyStr(cx, global, "Map");
		JS_FreeValue(cx, global);
		JSValueConst args[1] = { entries };
		JSValue mapObj = JS_CallConstructor(cx, mapCtor, 1, args);
		JS_FreeValue(cx, mapCtor);
		JS_FreeValue(cx, entries);
		return mapObj;
	}
	return JS_NULL;
}

BinaryValue jsToValue(JSContext* cx, JSValueConst jsVal, const SchemaType& schema)
{
	switch (schema.dataType) {
		case Elv::Io::DataType::DUMMY:
			return BinaryValue{};
		case Elv::Io::DataType::INT8:
		case Elv::Io::DataType::INT16:
		case Elv::Io::DataType::INT32:
		case Elv::Io::DataType::INT64:
			switch (schema.scalarKind) {
				case ScalarKind::Bool:
					return BinaryValue{ Mh::Scripting::Qjs::QjsValueCodec<bool>::fromJs(cx, jsVal) };
				case ScalarKind::Int8:
				case ScalarKind::Int16:
				case ScalarKind::Int32:
				case ScalarKind::Int64:
					return BinaryValue{ Mh::Scripting::Qjs::QjsValueCodec<std::int64_t>::fromJs(cx, jsVal) };
				case ScalarKind::Uint8:
				case ScalarKind::Uint16:
				case ScalarKind::Uint32:
				case ScalarKind::Uint64:
					return BinaryValue{ Mh::Scripting::Qjs::QjsValueCodec<std::uint64_t>::fromJs(cx, jsVal) };
				case ScalarKind::Float32:
				case ScalarKind::Float64:
					return BinaryValue{ Mh::Scripting::Qjs::QjsValueCodec<double>::fromJs(cx, jsVal) };
			}
			break;
		case Elv::Io::DataType::VAR_STRING:
		case Elv::Io::DataType::NSTRING:
			return BinaryValue{ Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, jsVal) };
		case Elv::Io::DataType::OBJECT: {
			if (!JS_IsObject(jsVal)) {
				throw std::invalid_argument("Binary.Schema: expected JS object for OBJECT field");
			}
			BinaryObjectValue obj;
			obj.reserve(schema.fields.size());
			for (const SchemaField& field : schema.fields) {
				JSValue prop = JS_GetPropertyStr(cx, jsVal, field.name.c_str());
				if (JS_IsException(prop)) {
					throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
				}
				try {
					obj.emplace_back(field.name, jsToValue(cx, prop, *field.type));
				} catch (...) {
					JS_FreeValue(cx, prop);
					throw;
				}
				JS_FreeValue(cx, prop);
			}
			return BinaryValue{ std::move(obj) };
		}
		case Elv::Io::DataType::VAR_ARRAY:
		case Elv::Io::DataType::NARRAY:
		case Elv::Io::DataType::LIST: {
			if (!schema.elementType) {
				throw std::invalid_argument("Binary.Schema: array schema missing element type");
			}
			if (!JS_IsObject(jsVal) || Mh::Scripting::Qjs::qjsIsArray(cx, jsVal) <= 0) {
				throw std::invalid_argument("Binary.Schema: expected JS array");
			}
			JSValue lenVal = JS_GetPropertyStr(cx, jsVal, "length");
			std::uint32_t len = 0;
			if (JS_IsException(lenVal) || JS_ToUint32(cx, &len, lenVal) < 0) {
				JS_FreeValue(cx, lenVal);
				throw std::invalid_argument("Binary.Schema: invalid array length");
			}
			JS_FreeValue(cx, lenVal);
			std::vector<BinaryValue> arr;
			arr.reserve(len);
			for (std::uint32_t i = 0; i < len; ++i) {
				JSValue elem = JS_GetPropertyUint32(cx, jsVal, i);
				if (JS_IsException(elem)) {
					throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
				}
				try {
					arr.push_back(jsToValue(cx, elem, *schema.elementType));
				} catch (...) {
					JS_FreeValue(cx, elem);
					throw;
				}
				JS_FreeValue(cx, elem);
			}
			return BinaryValue{ std::move(arr) };
		}
		case Elv::Io::DataType::MAP: {
			if (!schema.keyType || !schema.valueType) {
				throw std::invalid_argument("Binary.Schema: map schema missing key or value type");
			}
			BinaryMapValue mapVal;
			JSValue entriesMethod = JS_GetPropertyStr(cx, jsVal, "entries");
			if (!JS_IsException(entriesMethod) && JS_IsFunction(cx, entriesMethod)) {
				JSValue iter = JS_Call(cx, entriesMethod, jsVal, 0, nullptr);
				JS_FreeValue(cx, entriesMethod);
				JSValue global = JS_GetGlobalObject(cx);
				JSValue arrayCtor = JS_GetPropertyStr(cx, global, "Array");
				JS_FreeValue(cx, global);
				JSValue fromFn = JS_GetPropertyStr(cx, arrayCtor, "from");
				JSValueConst fromArgs[1] = { iter };
				JSValue pairArr = JS_Call(cx, fromFn, arrayCtor, 1, fromArgs);
				JS_FreeValue(cx, fromFn);
				JS_FreeValue(cx, arrayCtor);
				JS_FreeValue(cx, iter);
				if (JS_IsException(pairArr)) {
					throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
				}
				JSValue lenVal = JS_GetPropertyStr(cx, pairArr, "length");
				std::uint32_t len = 0;
				JS_ToUint32(cx, &len, lenVal);
				JS_FreeValue(cx, lenVal);
				mapVal.reserve(len);
				for (std::uint32_t i = 0; i < len; ++i) {
					JSValue pair = JS_GetPropertyUint32(cx, pairArr, i);
					JSValue k = JS_GetPropertyUint32(cx, pair, 0);
					JSValue v = JS_GetPropertyUint32(cx, pair, 1);
					try {
						mapVal.emplace_back(jsToValue(cx, k, *schema.keyType),
											jsToValue(cx, v, *schema.valueType));
					} catch (...) {
						JS_FreeValue(cx, k);
						JS_FreeValue(cx, v);
						JS_FreeValue(cx, pair);
						JS_FreeValue(cx, pairArr);
						throw;
					}
					JS_FreeValue(cx, k);
					JS_FreeValue(cx, v);
					JS_FreeValue(cx, pair);
				}
				JS_FreeValue(cx, pairArr);
				return BinaryValue{ std::move(mapVal) };
			}
			JS_FreeValue(cx, entriesMethod);
			if (JS_IsException(entriesMethod)) (void)JS_GetException(cx);
			if (!JS_IsObject(jsVal)) {
				throw std::invalid_argument("Binary.Schema: expected Map or plain object for MAP");
			}
			JSPropertyEnum* props = nullptr;
			std::uint32_t propCount = 0;
			if (JS_GetOwnPropertyNames(cx, &props, &propCount, jsVal,
									   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
				throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
			}
			mapVal.reserve(propCount);
			for (std::uint32_t i = 0; i < propCount; ++i) {
				const char* kstr = JS_AtomToCString(cx, props[i].atom);
				JSValue kJs = JS_NewString(cx, kstr ? kstr : "");
				JSValue vJs = JS_GetProperty(cx, jsVal, props[i].atom);
				if (kstr) JS_FreeCString(cx, kstr);
				try {
					mapVal.emplace_back(jsToValue(cx, kJs, *schema.keyType),
										jsToValue(cx, vJs, *schema.valueType));
				} catch (...) {
					JS_FreeValue(cx, kJs);
					JS_FreeValue(cx, vJs);
					JS_FreePropertyEnum(cx, props, propCount);
					throw;
				}
				JS_FreeValue(cx, kJs);
				JS_FreeValue(cx, vJs);
			}
			JS_FreePropertyEnum(cx, props, propCount);
			return BinaryValue{ std::move(mapVal) };
		}
	}
	return BinaryValue{};
}

SchemaType parseSchemaFromJs(JSContext* cx, JSValueConst desc)
{
	if (JS_IsString(desc)) {
		const std::string kind = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, desc);
		if (kind == "varString" || kind == "string") return SchemaType::varString();
		return SchemaType::scalar(parseScalarKind(kind));
	}
	if (!JS_IsObject(desc)) {
		throw std::invalid_argument("Binary.Schema: schema descriptor must be a string or object");
	}
	Mh::Scripting::Qjs::QjsOptionsReader reader(cx, desc);
	const std::string typeName = reader.require<std::string>("type");
	if (typeName == "varString" || typeName == "string") {
		return SchemaType::varString();
	}
	if (typeName == "fixedString" || typeName == "nstring") {
		return SchemaType::fixedString(reader.require<std::uint32_t>("length"));
	}
	if (typeName == "object") {
		JSValue fieldsVal = JS_GetPropertyStr(cx, desc, "fields");
		if (JS_IsException(fieldsVal) || Mh::Scripting::Qjs::qjsIsArray(cx, fieldsVal) <= 0) {
			JS_FreeValue(cx, fieldsVal);
			throw std::invalid_argument("Binary.Schema: object schema requires 'fields' array");
		}
		JSValue lenVal = JS_GetPropertyStr(cx, fieldsVal, "length");
		std::uint32_t len = 0;
		JS_ToUint32(cx, &len, lenVal);
		JS_FreeValue(cx, lenVal);
		std::vector<SchemaField> fields;
		fields.reserve(len);
		for (std::uint32_t i = 0; i < len; ++i) {
			JSValue fObj = JS_GetPropertyUint32(cx, fieldsVal, i);
			try {
				Mh::Scripting::Qjs::QjsOptionsReader fReader(cx, fObj);
				SchemaField field;
				field.name = fReader.require<std::string>("name");
				JSValue fType = JS_GetPropertyStr(cx, fObj, "type");
				if (JS_IsException(fType)) {
					throw std::runtime_error(Mh::Scripting::Qjs::takePendingExceptionString(cx));
				}
				try {
					field.type = std::make_shared<SchemaType>(parseSchemaFromJs(cx, fType));
				} catch (...) {
					JS_FreeValue(cx, fType);
					throw;
				}
				JS_FreeValue(cx, fType);
				fields.push_back(std::move(field));
			} catch (...) {
				JS_FreeValue(cx, fObj);
				JS_FreeValue(cx, fieldsVal);
				throw;
			}
			JS_FreeValue(cx, fObj);
		}
		JS_FreeValue(cx, fieldsVal);
		return SchemaType::object(std::move(fields));
	}
	if (typeName == "varArray" || typeName == "array" || typeName == "list") {
		JSValue elemVal = JS_GetPropertyStr(cx, desc, "element");
		if (JS_IsException(elemVal) || JS_IsUndefined(elemVal)) {
			JS_FreeValue(cx, elemVal);
			throw std::invalid_argument("Binary.Schema: array/list schema requires 'element'");
		}
		SchemaType elem = parseSchemaFromJs(cx, elemVal);
		JS_FreeValue(cx, elemVal);
		return typeName == "list" ? SchemaType::list(std::move(elem)) : SchemaType::varArray(std::move(elem));
	}
	if (typeName == "fixedArray" || typeName == "narray") {
		const std::uint32_t len = reader.require<std::uint32_t>("length");
		JSValue elemVal = JS_GetPropertyStr(cx, desc, "element");
		if (JS_IsException(elemVal) || JS_IsUndefined(elemVal)) {
			JS_FreeValue(cx, elemVal);
			throw std::invalid_argument("Binary.Schema: fixedArray schema requires 'element'");
		}
		SchemaType elem = parseSchemaFromJs(cx, elemVal);
		JS_FreeValue(cx, elemVal);
		return SchemaType::fixedArray(std::move(elem), len);
	}
	if (typeName == "map") {
		JSValue keyVal = JS_GetPropertyStr(cx, desc, "key");
		JSValue valVal = JS_GetPropertyStr(cx, desc, "value");
		if (JS_IsException(keyVal) || JS_IsUndefined(keyVal) || JS_IsException(valVal) || JS_IsUndefined(valVal)) {
			JS_FreeValue(cx, keyVal);
			JS_FreeValue(cx, valVal);
			throw std::invalid_argument("Binary.Schema: map schema requires 'key' and 'value'");
		}
		SchemaType k = parseSchemaFromJs(cx, keyVal);
		SchemaType v = parseSchemaFromJs(cx, valVal);
		JS_FreeValue(cx, keyVal);
		JS_FreeValue(cx, valVal);
		return SchemaType::map(std::move(k), std::move(v));
	}
	return SchemaType::scalar(parseScalarKind(typeName));
}

BufferState* requireBuffer(JSContext* cx, JSValueConst val)
{
	return Mh::Scripting::Qjs::requireHolder<BufferHolder>(cx, gBufferClassId, val)->raw();
}

SchemaType* requireSchema(JSContext* cx, JSValueConst val)
{
	return Mh::Scripting::Qjs::requireHolder<SchemaHolder>(cx, gSchemaClassId, val)->raw();
}

// ─── Binary.Buffer methods ───────────────────────────────────────────────────

JSValue js_buffer_ctor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		Elv::Util::Endian endian = Elv::Util::Endian::Little;
		std::unique_ptr<BufferState> state;
		if (argc >= 1 && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) {
			if (JS_IsString(argv[0])) {
				endian = parseEndianness(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]));
				state = std::make_unique<BufferState>(endian);
			} else {
				const auto bytes = Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::fromJs(cx, argv[0]);
				endian = optionalEndianArg(cx, argc, argv, 1, endian);
				state = std::make_unique<BufferState>(bytes, endian);
			}
		} else {
			state = std::make_unique<BufferState>(endian);
		}
		JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
		JSValue obj = JS_IsObject(proto)
			? JS_NewObjectProtoClass(cx, proto, gBufferClassId)
			: JS_NewObjectClass(cx, gBufferClassId);
		JS_FreeValue(cx, proto);
		if (JS_IsException(obj)) return JS_EXCEPTION;
		JS_SetOpaque(obj, new BufferHolder(cx, std::move(state)));
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_valid(JSContext* cx, JSValueConst thisVal) { return Mh::Scripting::Qjs::qjsValidGetter<BufferHolder>(cx, gBufferClassId, thisVal); }
JSValue js_buffer_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*) { return Mh::Scripting::Qjs::qjsDisposeMethod<BufferHolder>(cx, gBufferClassId, thisVal); }

JSValue js_buffer_get_endian(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewString(cx, endiannessName(requireBuffer(cx, thisVal)->stream.endianness()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_set_endian(JSContext* cx, JSValueConst thisVal, JSValueConst val)
{
	try {
		requireBuffer(cx, thisVal)->stream.setEndianness(
			parseEndianness(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, val)));
		return JS_UNDEFINED;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_get_size(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(requireBuffer(cx, thisVal)->stream.size()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_get_position(JSContext* cx, JSValueConst thisVal)
{
	try {
		return JS_NewFloat64(cx, static_cast<double>(requireBuffer(cx, thisVal)->stream.tell()));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_seek(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		BufferState* b = requireBuffer(cx, thisVal);
		const double offset = argc >= 1 ? Mh::Scripting::Qjs::QjsValueCodec<double>::fromJs(cx, argv[0]) : 0.0;
		Elv::Io::SeekOrigin origin = Elv::Io::SeekOrigin::SET;
		if (argc >= 2 && JS_IsString(argv[1])) {
			const std::string o = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[1]);
			if (o == "cur" || o == "current") origin = Elv::Io::SeekOrigin::CUR;
			else if (o == "end") origin = Elv::Io::SeekOrigin::END;
		}
		return JS_NewFloat64(cx, static_cast<double>(b->stream.seek(static_cast<long>(offset), origin)));
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_buffer_to_bytes(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try {
		BufferState* b = requireBuffer(cx, thisVal);
		const long saved = b->stream.tell();
		const std::size_t total = b->stream.size();
		b->stream.seek(0, Elv::Io::SeekOrigin::SET);
		const std::vector<std::byte> bytes = b->stream.readRawBytes(total);
		b->stream.seek(saved, Elv::Io::SeekOrigin::SET);
		return Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::toJs(cx, bytes);
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

#define MH_BIN_READ_SCALAR_FN(fnName, method, cppType) \
	JSValue fnName(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv) { \
		try { \
			BufferState* b = requireBuffer(cx, thisVal); \
			const auto e = optionalEndianArg(cx, argc, argv, 0, b->stream.endianness()); \
			return Mh::Scripting::Qjs::QjsValueCodec<cppType>::toJs(cx, b->stream.method(e)); \
		} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); } \
	}

#define MH_BIN_WRITE_SCALAR_FN(fnName, method, cppType) \
	JSValue fnName(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv) { \
		try { \
			if (argc < 1) throw std::invalid_argument("Expected scalar value"); \
			BufferState* b = requireBuffer(cx, thisVal); \
			const auto v = Mh::Scripting::Qjs::QjsValueCodec<cppType>::fromJs(cx, argv[0]); \
			const auto e = optionalEndianArg(cx, argc, argv, 1, b->stream.endianness()); \
			b->stream.method(v, e); \
			return JS_UNDEFINED; \
		} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); } \
	}

JSValue js_buf_read_bool(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try { return JS_NewBool(cx, requireBuffer(cx, thisVal)->stream.readBool()); }
	catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}
JSValue js_buf_write_bool(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected boolean value");
		requireBuffer(cx, thisVal)->stream.writeBool(Mh::Scripting::Qjs::QjsValueCodec<bool>::fromJs(cx, argv[0]));
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}
JSValue js_buf_read_i8(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try { return JS_NewInt32(cx, requireBuffer(cx, thisVal)->stream.readInt8()); }
	catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}
JSValue js_buf_write_i8(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected int8 value");
		requireBuffer(cx, thisVal)->stream.writeInt8(Mh::Scripting::Qjs::QjsValueCodec<std::int8_t>::fromJs(cx, argv[0]));
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}
JSValue js_buf_read_u8(JSContext* cx, JSValueConst thisVal, int, JSValueConst*)
{
	try { return JS_NewUint32(cx, requireBuffer(cx, thisVal)->stream.readUint8()); }
	catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}
JSValue js_buf_write_u8(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected uint8 value");
		requireBuffer(cx, thisVal)->stream.writeUint8(Mh::Scripting::Qjs::QjsValueCodec<std::uint8_t>::fromJs(cx, argv[0]));
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

MH_BIN_READ_SCALAR_FN(js_buf_read_i16, readInt16, std::int16_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_i16, writeInt16, std::int16_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_u16, readUint16, std::uint16_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_u16, writeUint16, std::uint16_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_i32, readInt32, std::int32_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_i32, writeInt32, std::int32_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_u32, readUint32, std::uint32_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_u32, writeUint32, std::uint32_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_i64, readInt64, std::int64_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_i64, writeInt64, std::int64_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_u64, readUint64, std::uint64_t)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_u64, writeUint64, std::uint64_t)
MH_BIN_READ_SCALAR_FN(js_buf_read_f32, readFloat32, float)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_f32, writeFloat32, float)
MH_BIN_READ_SCALAR_FN(js_buf_read_f64, readFloat64, double)
MH_BIN_WRITE_SCALAR_FN(js_buf_write_f64, writeFloat64, double)

#undef MH_BIN_READ_SCALAR_FN
#undef MH_BIN_WRITE_SCALAR_FN

JSValue js_buf_read_bytes(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected byte count");
		const auto count = Mh::Scripting::Qjs::QjsValueCodec<std::uint32_t>::fromJs(cx, argv[0]);
		return Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::toJs(
			cx, requireBuffer(cx, thisVal)->stream.readRawBytes(count));
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_write_bytes(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected byte buffer");
		const auto bytes = Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::fromJs(cx, argv[0]);
		requireBuffer(cx, thisVal)->stream.writeRawBytes(bytes);
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_read_var_string(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		BufferState* b = requireBuffer(cx, thisVal);
		const auto e = optionalEndianArg(cx, argc, argv, 0, b->stream.endianness());
		const std::string s = b->stream.readVarString(e);
		return JS_NewStringLen(cx, s.data(), s.size());
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_write_var_string(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected string");
		BufferState* b = requireBuffer(cx, thisVal);
		const std::string s = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]);
		const auto e = optionalEndianArg(cx, argc, argv, 1, b->stream.endianness());
		b->stream.writeVarString(s, e);
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_read_fixed_string(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected fixed byte length");
		const auto len = Mh::Scripting::Qjs::QjsValueCodec<std::uint32_t>::fromJs(cx, argv[0]);
		const std::string s = requireBuffer(cx, thisVal)->stream.readFixedString(len);
		return JS_NewStringLen(cx, s.data(), s.size());
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_write_fixed_string(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 2) throw std::invalid_argument("Expected (string, byteLength)");
		const std::string s = Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]);
		const auto len = Mh::Scripting::Qjs::QjsValueCodec<std::uint32_t>::fromJs(cx, argv[1]);
		requireBuffer(cx, thisVal)->stream.writeFixedString(s, len);
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_read_array(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 2) throw std::invalid_argument("Expected (kind, count[, endian])");
		BufferState* b = requireBuffer(cx, thisVal);
		const ScalarKind kind = parseScalarKind(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]));
		const auto count = Mh::Scripting::Qjs::QjsValueCodec<std::uint32_t>::fromJs(cx, argv[1]);
		const auto endian = optionalEndianArg(cx, argc, argv, 2, b->stream.endianness());
		JSValue arr = JS_NewArray(cx);
		if (JS_IsException(arr)) return JS_EXCEPTION;
		auto fill = [&](auto tag) {
			using T = decltype(tag);
			const auto values = b->stream.readTypedArray<T>(count, endian);
			for (std::size_t i = 0; i < values.size(); ++i) {
				JS_SetPropertyUint32(cx, arr, static_cast<std::uint32_t>(i),
									 Mh::Scripting::Qjs::QjsValueCodec<T>::toJs(cx, values[i]));
			}
		};
		switch (kind) {
			case ScalarKind::Bool:    fill(std::uint8_t{}); break;
			case ScalarKind::Int8:    fill(std::int8_t{}); break;
			case ScalarKind::Uint8:   fill(std::uint8_t{}); break;
			case ScalarKind::Int16:   fill(std::int16_t{}); break;
			case ScalarKind::Uint16:  fill(std::uint16_t{}); break;
			case ScalarKind::Int32:   fill(std::int32_t{}); break;
			case ScalarKind::Uint32:  fill(std::uint32_t{}); break;
			case ScalarKind::Int64:   fill(std::int64_t{}); break;
			case ScalarKind::Uint64:  fill(std::uint64_t{}); break;
			case ScalarKind::Float32: fill(float{}); break;
			case ScalarKind::Float64: fill(double{}); break;
		}
		return arr;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_write_array(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 2) throw std::invalid_argument("Expected (kind, values[, endian])");
		BufferState* b = requireBuffer(cx, thisVal);
		const ScalarKind kind = parseScalarKind(Mh::Scripting::Qjs::QjsValueCodec<std::string>::fromJs(cx, argv[0]));
		const auto endian = optionalEndianArg(cx, argc, argv, 2, b->stream.endianness());
		auto flush = [&](auto tag) {
			using T = decltype(tag);
			const auto values = Mh::Scripting::Qjs::QjsValueCodec<std::vector<T>>::fromJs(cx, argv[1]);
			b->stream.writeTypedArray<T>(values, endian);
		};
		switch (kind) {
			case ScalarKind::Bool:    flush(std::uint8_t{}); break;
			case ScalarKind::Int8:    flush(std::int8_t{}); break;
			case ScalarKind::Uint8:   flush(std::uint8_t{}); break;
			case ScalarKind::Int16:   flush(std::int16_t{}); break;
			case ScalarKind::Uint16:  flush(std::uint16_t{}); break;
			case ScalarKind::Int32:   flush(std::int32_t{}); break;
			case ScalarKind::Uint32:  flush(std::uint32_t{}); break;
			case ScalarKind::Int64:   flush(std::int64_t{}); break;
			case ScalarKind::Uint64:  flush(std::uint64_t{}); break;
			case ScalarKind::Float32: flush(float{}); break;
			case ScalarKind::Float64: flush(double{}); break;
		}
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_read_batch(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Expected specs array");
		BufferState* b = requireBuffer(cx, thisVal);
		const auto endian = optionalEndianArg(cx, argc, argv, 1, b->stream.endianness());
		const auto specs = Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::string>>::fromJs(cx, argv[0]);
		JSValue out = JS_NewArray(cx);
		if (JS_IsException(out)) return JS_EXCEPTION;
		for (std::size_t i = 0; i < specs.size(); ++i) {
			const SchemaType st = (specs[i] == "varString" || specs[i] == "string")
				? SchemaType::varString()
				: SchemaType::scalar(parseScalarKind(specs[i]));
			JSValue v = valueToJs(cx, deserializeValue(b->device, endian, st));
			if (JS_IsException(v)) {
				JS_FreeValue(cx, out);
				return JS_EXCEPTION;
			}
			JS_SetPropertyUint32(cx, out, static_cast<std::uint32_t>(i), v);
		}
		return out;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_buf_write_batch(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 2) throw std::invalid_argument("Expected (specs, values[, endian])");
		BufferState* b = requireBuffer(cx, thisVal);
		const auto endian = optionalEndianArg(cx, argc, argv, 2, b->stream.endianness());
		const auto specs = Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::string>>::fromJs(cx, argv[0]);
		if (Mh::Scripting::Qjs::qjsIsArray(cx, argv[1]) <= 0) {
			throw std::invalid_argument("Binary.Buffer.writeBatch: expected values array");
		}
		for (std::size_t i = 0; i < specs.size(); ++i) {
			const SchemaType st = (specs[i] == "varString" || specs[i] == "string")
				? SchemaType::varString()
				: SchemaType::scalar(parseScalarKind(specs[i]));
			JSValue elem = JS_GetPropertyUint32(cx, argv[1], static_cast<std::uint32_t>(i));
			if (JS_IsException(elem)) {
				return JS_EXCEPTION;
			}
			try {
				serializeValue(b->device, endian, st, jsToValue(cx, elem, st));
			} catch (...) {
				JS_FreeValue(cx, elem);
				throw;
			}
			JS_FreeValue(cx, elem);
		}
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

// ─── Binary.Schema methods ───────────────────────────────────────────────────

JSValue js_schema_ctor(JSContext* cx, JSValueConst newTarget, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) {
			throw std::invalid_argument("Binary.Schema: expected schema descriptor");
		}
		auto schema = std::make_unique<SchemaType>(parseSchemaFromJs(cx, argv[0]));
		JSValue proto = JS_GetPropertyStr(cx, newTarget, "prototype");
		JSValue obj = JS_IsObject(proto)
			? JS_NewObjectProtoClass(cx, proto, gSchemaClassId)
			: JS_NewObjectClass(cx, gSchemaClassId);
		JS_FreeValue(cx, proto);
		if (JS_IsException(obj)) return JS_EXCEPTION;
		JS_SetOpaque(obj, new SchemaHolder(cx, std::move(schema)));
		return obj;
	} catch (...) {
		return Mh::Scripting::Qjs::translateCurrentException(cx);
	}
}

JSValue js_schema_valid(JSContext* cx, JSValueConst thisVal) { return Mh::Scripting::Qjs::qjsValidGetter<SchemaHolder>(cx, gSchemaClassId, thisVal); }
JSValue js_schema_dispose(JSContext* cx, JSValueConst thisVal, int, JSValueConst*) { return Mh::Scripting::Qjs::qjsDisposeMethod<SchemaHolder>(cx, gSchemaClassId, thisVal); }

JSValue js_schema_encode(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Binary.Schema.encode: expected value");
		const SchemaType* schema = requireSchema(cx, thisVal);
		const auto endian = optionalEndianArg(cx, argc, argv, 1, Elv::Util::Endian::Little);
		Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
		serializeValue(dev, endian, *schema, jsToValue(cx, argv[0], *schema));
		const std::size_t total = dev.size();
		dev.seek(0, Elv::Io::SeekOrigin::SET);
		std::vector<std::byte> bytes(total);
		if (total > 0) dev.read(bytes.data(), 1, total);
		return Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::toJs(cx, bytes);
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_schema_decode(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Binary.Schema.decode: expected Uint8Array or ArrayBuffer");
		const SchemaType* schema = requireSchema(cx, thisVal);
		const auto bytes = Mh::Scripting::Qjs::QjsValueCodec<std::vector<std::byte>>::fromJs(cx, argv[0]);
		const auto endian = optionalEndianArg(cx, argc, argv, 1, Elv::Util::Endian::Little);
		Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
		if (!bytes.empty()) {
			dev.write(bytes.data(), 1, bytes.size());
			dev.seek(0, Elv::Io::SeekOrigin::SET);
		}
		return valueToJs(cx, deserializeValue(dev, endian, *schema));
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_schema_write_to(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 2) throw std::invalid_argument("Binary.Schema.writeTo: expected (buffer, value[, endian])");
		const SchemaType* schema = requireSchema(cx, thisVal);
		BufferState* b = requireBuffer(cx, argv[0]);
		const auto endian = optionalEndianArg(cx, argc, argv, 2, b->stream.endianness());
		serializeValue(b->device, endian, *schema, jsToValue(cx, argv[1], *schema));
		return JS_UNDEFINED;
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

JSValue js_schema_read_from(JSContext* cx, JSValueConst thisVal, int argc, JSValueConst* argv)
{
	try {
		if (argc < 1) throw std::invalid_argument("Binary.Schema.readFrom: expected (buffer[, endian])");
		const SchemaType* schema = requireSchema(cx, thisVal);
		BufferState* b = requireBuffer(cx, argv[0]);
		const auto endian = optionalEndianArg(cx, argc, argv, 1, b->stream.endianness());
		return valueToJs(cx, deserializeValue(b->device, endian, *schema));
	} catch (...) { return Mh::Scripting::Qjs::translateCurrentException(cx); }
}

} // namespace

void registerBinaryQuickJsModule(JSContext* cx, JSValueConst moduleObj)
{
	// Endian enum object
	JSValue endianObj = JS_NewObjectProto(cx, JS_NULL);
	JS_DefinePropertyValueStr(cx, endianObj, "Little", JS_NewString(cx, "little"), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, endianObj, "Big", JS_NewString(cx, "big"), JS_PROP_ENUMERABLE);
	JS_DefinePropertyValueStr(cx, moduleObj, "Endian", endianObj, JS_PROP_ENUMERABLE);

	// Binary.Buffer
	if (gBufferClassId == 0) Mh::Scripting::Qjs::qjsNewClassId(cx, &gBufferClassId);
	JSClassDef bufDef{};
	bufDef.class_name = "Buffer";
	bufDef.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<BufferHolder>;
	if (!JS_IsRegisteredClass(JS_GetRuntime(cx), gBufferClassId)) {
		JS_NewClass(JS_GetRuntime(cx), gBufferClassId, &bufDef);
	}
	static const JSCFunctionListEntry kBufferProto[] = {
		JS_CGETSET_DEF("valid", js_buffer_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_buffer_dispose),
		JS_CGETSET_DEF("endian", js_buffer_get_endian, js_buffer_set_endian),
		JS_CGETSET_DEF("size", js_buffer_get_size, nullptr),
		JS_CGETSET_DEF("position", js_buffer_get_position, nullptr),
		JS_CFUNC_DEF("seek", 2, js_buffer_seek),
		JS_CFUNC_DEF("toBytes", 0, js_buffer_to_bytes),
		JS_CFUNC_DEF("readBool", 0, js_buf_read_bool),
		JS_CFUNC_DEF("writeBool", 1, js_buf_write_bool),
		JS_CFUNC_DEF("readInt8", 0, js_buf_read_i8),
		JS_CFUNC_DEF("writeInt8", 1, js_buf_write_i8),
		JS_CFUNC_DEF("readUint8", 0, js_buf_read_u8),
		JS_CFUNC_DEF("writeUint8", 1, js_buf_write_u8),
		JS_CFUNC_DEF("readInt16", 1, js_buf_read_i16),
		JS_CFUNC_DEF("writeInt16", 2, js_buf_write_i16),
		JS_CFUNC_DEF("readUint16", 1, js_buf_read_u16),
		JS_CFUNC_DEF("writeUint16", 2, js_buf_write_u16),
		JS_CFUNC_DEF("readInt32", 1, js_buf_read_i32),
		JS_CFUNC_DEF("writeInt32", 2, js_buf_write_i32),
		JS_CFUNC_DEF("readUint32", 1, js_buf_read_u32),
		JS_CFUNC_DEF("writeUint32", 2, js_buf_write_u32),
		JS_CFUNC_DEF("readInt64", 1, js_buf_read_i64),
		JS_CFUNC_DEF("writeInt64", 2, js_buf_write_i64),
		JS_CFUNC_DEF("readUint64", 1, js_buf_read_u64),
		JS_CFUNC_DEF("writeUint64", 2, js_buf_write_u64),
		JS_CFUNC_DEF("readFloat32", 1, js_buf_read_f32),
		JS_CFUNC_DEF("writeFloat32", 2, js_buf_write_f32),
		JS_CFUNC_DEF("readFloat64", 1, js_buf_read_f64),
		JS_CFUNC_DEF("writeFloat64", 2, js_buf_write_f64),
		JS_CFUNC_DEF("readBytes", 1, js_buf_read_bytes),
		JS_CFUNC_DEF("writeBytes", 1, js_buf_write_bytes),
		JS_CFUNC_DEF("readVarString", 1, js_buf_read_var_string),
		JS_CFUNC_DEF("writeVarString", 2, js_buf_write_var_string),
		JS_CFUNC_DEF("readFixedString", 1, js_buf_read_fixed_string),
		JS_CFUNC_DEF("writeFixedString", 2, js_buf_write_fixed_string),
		JS_CFUNC_DEF("readArray", 3, js_buf_read_array),
		JS_CFUNC_DEF("writeArray", 3, js_buf_write_array),
		JS_CFUNC_DEF("readBatch", 2, js_buf_read_batch),
		JS_CFUNC_DEF("writeBatch", 3, js_buf_write_batch),
	};
	JSValue bufProto = JS_NewObjectProto(cx, JS_NULL);
	JS_SetPropertyFunctionList(cx, bufProto, kBufferProto,
							   static_cast<int>(sizeof(kBufferProto) / sizeof(kBufferProto[0])));
	JSValue bufCtor = JS_NewCFunction2(cx, js_buffer_ctor, "Buffer", 2, JS_CFUNC_constructor, 0);
	JS_SetConstructor(cx, bufCtor, bufProto);
	JS_SetClassProto(cx, gBufferClassId, bufProto);
	JS_SetPropertyStr(cx, moduleObj, "Buffer", bufCtor);

	// Binary.Schema
	if (gSchemaClassId == 0) Mh::Scripting::Qjs::qjsNewClassId(cx, &gSchemaClassId);
	JSClassDef schDef{};
	schDef.class_name = "Schema";
	schDef.finalizer = &Mh::Scripting::Qjs::qjsClassFinalizer<SchemaHolder>;
	if (!JS_IsRegisteredClass(JS_GetRuntime(cx), gSchemaClassId)) {
		JS_NewClass(JS_GetRuntime(cx), gSchemaClassId, &schDef);
	}
	static const JSCFunctionListEntry kSchemaProto[] = {
		JS_CGETSET_DEF("valid", js_schema_valid, nullptr),
		JS_CFUNC_DEF("dispose", 0, js_schema_dispose),
		JS_CFUNC_DEF("encode", 2, js_schema_encode),
		JS_CFUNC_DEF("decode", 2, js_schema_decode),
		JS_CFUNC_DEF("writeTo", 3, js_schema_write_to),
		JS_CFUNC_DEF("readFrom", 2, js_schema_read_from),
	};
	JSValue schProto = JS_NewObjectProto(cx, JS_NULL);
	JS_SetPropertyFunctionList(cx, schProto, kSchemaProto,
							   static_cast<int>(sizeof(kSchemaProto) / sizeof(kSchemaProto[0])));
	JSValue schCtor = JS_NewCFunction2(cx, js_schema_ctor, "Schema", 1, JS_CFUNC_constructor, 0);
	JS_SetConstructor(cx, schCtor, schProto);
	JS_SetClassProto(cx, gSchemaClassId, schProto);
	JS_SetPropertyStr(cx, moduleObj, "Schema", schCtor);
}

} // namespace Mh::Scripting::Binary
