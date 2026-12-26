#include "DescriptorIr.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Mh::ScriptingGen {

namespace {

using Json = nlohmann::ordered_json;

std::string_view trim(std::string_view s)
{
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
	return s;
}

std::vector<std::string_view> splitTopLevel(std::string_view s, char delimiter)
{
	std::vector<std::string_view> parts;
	int depth = 0;
	std::size_t start = 0;
	for (std::size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '<') {
			++depth;
		} else if (s[i] == '>') {
			--depth;
			if (depth < 0) {
				throw std::runtime_error("Unmatched '>' in type expression '" + std::string(s) + "'");
			}
		} else if (s[i] == delimiter && depth == 0) {
			parts.push_back(trim(s.substr(start, i - start)));
			start = i + 1;
		}
	}
	if (depth != 0) {
		throw std::runtime_error("Unmatched '<' in type expression '" + std::string(s) + "'");
	}
	parts.push_back(trim(s.substr(start)));
	return parts;
}

void rejectForbiddenLayoutKeys(const Json& node, const std::string& path)
{
	static constexpr std::array<const char*, 6> kForbidden{ {
		"sizeof", "offset", "byteOffset", "stride", "layout", "memoryImage"
	} };
	if (node.is_object()) {
		for (auto it = node.begin(); it != node.end(); ++it) {
			for (const char* banned : kForbidden) {
				if (it.key() == banned) {
					throw std::runtime_error(
						path + ": forbidden layout key '" + banned + "' (EN-8/EN-9 prohibit raw C++ offsets)");
				}
			}
			rejectForbiddenLayoutKeys(it.value(), path + "." + it.key());
		}
	} else if (node.is_array()) {
		for (std::size_t i = 0; i < node.size(); ++i) {
			rejectForbiddenLayoutKeys(node[i], path + "[" + std::to_string(i) + "]");
		}
	}
}

std::string jsonString(const Json& obj, const char* key, const std::string& fallback = {})
{
	if (!obj.contains(key)) return fallback;
	const auto& v = obj.at(key);
	if (!v.is_string()) {
		throw std::runtime_error(std::string("Field '") + key + "' must be a string");
	}
	return v.get<std::string>();
}

bool jsonBool(const Json& obj, const char* key, bool fallback = false)
{
	if (!obj.contains(key)) return fallback;
	const auto& v = obj.at(key);
	if (!v.is_boolean()) {
		throw std::runtime_error(std::string("Field '") + key + "' must be a boolean");
	}
	return v.get<bool>();
}

DefaultValue parseDefaultValue(const Json& node)
{
	DefaultValue out;
	if (node.is_null()) {
		out.kind = DefaultValue::Kind::Null;
	} else if (node.is_boolean()) {
		out.kind = DefaultValue::Kind::Bool;
		out.boolVal = node.get<bool>();
	} else if (node.is_number_integer() || node.is_number_unsigned()) {
		out.kind = DefaultValue::Kind::Int;
		out.intVal = node.get<std::int64_t>();
	} else if (node.is_number_float()) {
		out.kind = DefaultValue::Kind::Float;
		out.floatVal = node.get<double>();
	} else if (node.is_string()) {
		out.kind = DefaultValue::Kind::String;
		out.strVal = node.get<std::string>();
	} else {
		throw std::runtime_error("Unsupported default literal type in descriptor");
	}
	return out;
}

ParamDecl parseParam(const Json& node)
{
	if (!node.is_object()) throw std::runtime_error("Parameter must be a JSON object");
	ParamDecl p;
	p.name = jsonString(node, "name");
	if (p.name.empty()) throw std::runtime_error("Parameter is missing 'name'");
	const std::string typeStr = jsonString(node, "type");
	if (typeStr.empty()) throw std::runtime_error("Parameter '" + p.name + "' is missing 'type'");
	p.type = parseTypeRef(typeStr);
	if (node.contains("default")) {
		p.defaultValue = parseDefaultValue(node.at("default"));
	}
	return p;
}

OwnershipMode parseOwnership(std::string_view s, const std::string& objName)
{
	if (s.empty() || s == "shared") return OwnershipMode::Shared;
	if (s == "unique") return OwnershipMode::Unique;
	if (s == "borrowed") return OwnershipMode::Borrowed;
	throw std::runtime_error("object '" + objName + "': unknown ownership '" + std::string(s) + "'");
}

WasmSelfMode parseWasmSelf(std::string_view s, const std::string& objName)
{
	if (s.empty() || s == "both") return WasmSelfMode::Both;
	if (s == "handle") return WasmSelfMode::Handle;
	if (s == "externref") return WasmSelfMode::ExternRef;
	throw std::runtime_error("object '" + objName + "': unknown wasmSelf '" + std::string(s) + "'");
}

FinalizeMode parseFinalize(std::string_view s, const std::string& objName)
{
	if (s.empty() || s == "foreground") return FinalizeMode::Foreground;
	if (s == "none") return FinalizeMode::None;
	if (s == "background") {
		throw std::runtime_error(
			"object '" + objName + "': finalize 'background' is forbidden for engine-facing wrappers");
	}
	throw std::runtime_error("object '" + objName + "': unknown finalize policy '" + std::string(s) + "'");
}

bool isReservedMemberName(std::string_view name) noexcept
{
	return name == "dispose" || name == "release" || name == "handle" || name == "valid";
}

bool isIntKind(TypeKind k) noexcept
{
	switch (k) {
	case TypeKind::I8:
	case TypeKind::I16:
	case TypeKind::I32:
	case TypeKind::I64:
	case TypeKind::U8:
	case TypeKind::U16:
	case TypeKind::U32:
	case TypeKind::U64:
		return true;
	default:
		return false;
	}
}

bool defaultMatchesType(const DefaultValue& d, const TypeRef& t) noexcept
{
	if (!d.present()) return true;
	if (t.kind == TypeKind::Optional) {
		if (d.kind == DefaultValue::Kind::Null) return true;
		return !t.args.empty() && defaultMatchesType(d, t.args[0]);
	}
	switch (t.kind) {
	case TypeKind::Bool:
		return d.kind == DefaultValue::Kind::Bool;
	case TypeKind::F32:
	case TypeKind::F64:
		return d.kind == DefaultValue::Kind::Float || d.kind == DefaultValue::Kind::Int;
	case TypeKind::String:
		return d.kind == DefaultValue::Kind::String;
	case TypeKind::Enum:
		return d.kind == DefaultValue::Kind::String || d.kind == DefaultValue::Kind::Int;
	case TypeKind::Flags:
		return d.kind == DefaultValue::Kind::Int;
	case TypeKind::Object:
	case TypeKind::Delegate:
		return d.kind == DefaultValue::Kind::Null;
	default:
		if (isIntKind(t.kind)) {
			return d.kind == DefaultValue::Kind::Int;
		}
		return false;
	}
}

void collectReferencedTypes(const TypeRef& type,
							const std::set<std::string>& declaredEnums,
							const std::set<std::string>& declaredFlags,
							const std::set<std::string>& declaredValues,
							const std::set<std::string>& declaredObjects,
							const std::set<std::string>& declaredDelegates,
							const std::set<std::string>& externals,
							const std::string& context)
{
	auto checkNamed = [&](const char* prefix, const std::set<std::string>& localSet) {
		const std::string qualified = std::string(prefix) + ":" + type.refName;
		if (localSet.count(type.refName) == 0 && externals.count(qualified) == 0) {
			throw std::runtime_error(context + ": unresolved type reference '" + qualified + "'");
		}
	};

	switch (type.kind) {
	case TypeKind::Enum: checkNamed("enum", declaredEnums); break;
	case TypeKind::Flags: checkNamed("flags", declaredFlags); break;
	case TypeKind::Value: checkNamed("value", declaredValues); break;
	case TypeKind::Object: checkNamed("object", declaredObjects); break;
	case TypeKind::Delegate: checkNamed("delegate", declaredDelegates); break;
	default: break;
	}
	for (const auto& child : type.args) {
		collectReferencedTypes(child, declaredEnums, declaredFlags, declaredValues,
							   declaredObjects, declaredDelegates, externals, context);
	}
}

} // namespace

TypeRef parseTypeRef(std::string_view spelling)
{
	const std::string_view s = trim(spelling);
	if (s.empty()) {
		throw std::runtime_error("Empty type expression");
	}

	// Generic forms: optional<T>, array<T, N>, vector<T>, map<K, V>, set<T>, promise<T>
	if (const std::size_t lt = s.find('<'); lt != std::string_view::npos) {
		if (s.back() != '>') {
			throw std::runtime_error("Missing closing '>' in type '" + std::string(s) + "'");
		}
		const std::string_view head = trim(s.substr(0, lt));
		const std::string_view inner = s.substr(lt + 1, s.size() - lt - 2);
		const auto args = splitTopLevel(inner, ',');
		TypeRef out;
		if (head == "optional") {
			if (args.size() != 1) throw std::runtime_error("optional<T> expects 1 type argument");
			out.kind = TypeKind::Optional;
			out.args.push_back(parseTypeRef(args[0]));
			return out;
		}
		if (head == "vector") {
			if (args.size() != 1) throw std::runtime_error("vector<T> expects 1 type argument");
			out.kind = TypeKind::Vector;
			out.args.push_back(parseTypeRef(args[0]));
			return out;
		}
		if (head == "set") {
			if (args.size() != 1) throw std::runtime_error("set<T> expects 1 type argument");
			out.kind = TypeKind::Set;
			out.args.push_back(parseTypeRef(args[0]));
			return out;
		}
		if (head == "promise") {
			if (args.size() != 1) throw std::runtime_error("promise<T> expects 1 type argument");
			out.kind = TypeKind::Promise;
			out.args.push_back(parseTypeRef(args[0]));
			return out;
		}
		if (head == "map") {
			if (args.size() != 2) throw std::runtime_error("map<K, V> expects 2 type arguments");
			out.kind = TypeKind::Map;
			out.args.push_back(parseTypeRef(args[0]));
			out.args.push_back(parseTypeRef(args[1]));
			return out;
		}
		if (head == "array") {
			if (args.size() != 2) throw std::runtime_error("array<T, N> expects 2 arguments");
			out.kind = TypeKind::Array;
			out.args.push_back(parseTypeRef(args[0]));
			std::size_t count = 0;
			try {
				std::size_t pos = 0;
				const std::string countStr(args[1]);
				count = std::stoull(countStr, &pos);
				if (pos != countStr.size() || count == 0) {
					throw std::runtime_error("invalid");
				}
			} catch (...) {
				throw std::runtime_error("array<T, N> requires a positive integer length");
			}
			out.arraySize = count;
			return out;
		}
		throw std::runtime_error("Unknown generic type '" + std::string(head) + "'");
	}

	// Prefixed references: enum:Name, flags:Name, value:Name, object:Name, delegate:Name
	if (const std::size_t colon = s.find(':'); colon != std::string_view::npos) {
		const std::string_view prefix = trim(s.substr(0, colon));
		const std::string_view refName = trim(s.substr(colon + 1));
		if (refName.empty()) {
			throw std::runtime_error("Empty reference name in type '" + std::string(s) + "'");
		}
		TypeRef out;
		out.refName = std::string(refName);
		if (prefix == "enum") out.kind = TypeKind::Enum;
		else if (prefix == "flags") out.kind = TypeKind::Flags;
		else if (prefix == "value") out.kind = TypeKind::Value;
		else if (prefix == "object") out.kind = TypeKind::Object;
		else if (prefix == "delegate") out.kind = TypeKind::Delegate;
		else throw std::runtime_error("Unknown type reference prefix '" + std::string(prefix) + "'");
		return out;
	}

	TypeRef out;
	if (s == "void") out.kind = TypeKind::Void;
	else if (s == "bool") out.kind = TypeKind::Bool;
	else if (s == "i8") out.kind = TypeKind::I8;
	else if (s == "i16") out.kind = TypeKind::I16;
	else if (s == "i32") out.kind = TypeKind::I32;
	else if (s == "i64") out.kind = TypeKind::I64;
	else if (s == "u8") out.kind = TypeKind::U8;
	else if (s == "u16") out.kind = TypeKind::U16;
	else if (s == "u32") out.kind = TypeKind::U32;
	else if (s == "u64") out.kind = TypeKind::U64;
	else if (s == "f32") out.kind = TypeKind::F32;
	else if (s == "f64") out.kind = TypeKind::F64;
	else if (s == "string") out.kind = TypeKind::String;
	else if (s == "bytes") out.kind = TypeKind::Bytes;
	else if (s == "vec2") out.kind = TypeKind::Vec2;
	else if (s == "vec3") out.kind = TypeKind::Vec3;
	else if (s == "vec4") out.kind = TypeKind::Vec4;
	else if (s == "ivec2") out.kind = TypeKind::IVec2;
	else if (s == "uvec2") out.kind = TypeKind::UVec2;
	else if (s == "quat") out.kind = TypeKind::Quat;
	else if (s == "mat4") out.kind = TypeKind::Mat4;
	else throw std::runtime_error("Unknown type '" + std::string(s) + "'");
	return out;
}

std::string formatTypeRef(const TypeRef& type)
{
	switch (type.kind) {
	case TypeKind::Void: return "void";
	case TypeKind::Bool: return "bool";
	case TypeKind::I8: return "i8";
	case TypeKind::I16: return "i16";
	case TypeKind::I32: return "i32";
	case TypeKind::I64: return "i64";
	case TypeKind::U8: return "u8";
	case TypeKind::U16: return "u16";
	case TypeKind::U32: return "u32";
	case TypeKind::U64: return "u64";
	case TypeKind::F32: return "f32";
	case TypeKind::F64: return "f64";
	case TypeKind::String: return "string";
	case TypeKind::Bytes: return "bytes";
	case TypeKind::Vec2: return "vec2";
	case TypeKind::Vec3: return "vec3";
	case TypeKind::Vec4: return "vec4";
	case TypeKind::IVec2: return "ivec2";
	case TypeKind::UVec2: return "uvec2";
	case TypeKind::Quat: return "quat";
	case TypeKind::Mat4: return "mat4";
	case TypeKind::Optional: return "optional<" + formatTypeRef(type.args.at(0)) + ">";
	case TypeKind::Vector: return "vector<" + formatTypeRef(type.args.at(0)) + ">";
	case TypeKind::Set: return "set<" + formatTypeRef(type.args.at(0)) + ">";
	case TypeKind::Promise: return "promise<" + formatTypeRef(type.args.at(0)) + ">";
	case TypeKind::Map: return "map<" + formatTypeRef(type.args.at(0)) + ", " + formatTypeRef(type.args.at(1)) + ">";
	case TypeKind::Array: return "array<" + formatTypeRef(type.args.at(0)) + ", " + std::to_string(type.arraySize) + ">";
	case TypeKind::Enum: return "enum:" + type.refName;
	case TypeKind::Flags: return "flags:" + type.refName;
	case TypeKind::Value: return "value:" + type.refName;
	case TypeKind::Object: return "object:" + type.refName;
	case TypeKind::Delegate: return "delegate:" + type.refName;
	}
	return "void";
}

ModuleDescriptor parseDescriptorJson(std::string_view jsonText)
{
	Json root;
	try {
		root = Json::parse(jsonText.begin(), jsonText.end());
	} catch (const std::exception& e) {
		throw std::runtime_error(std::string("Invalid descriptor JSON: ") + e.what());
	}
	if (!root.is_object()) {
		throw std::runtime_error("Descriptor root must be a JSON object");
	}
	rejectForbiddenLayoutKeys(root, "descriptor");

	ModuleDescriptor desc;
	desc.schema = jsonString(root, "schema");
	desc.module = jsonString(root, "module");
	desc.cppNamespace = jsonString(root, "cppNamespace");

	if (root.contains("headers")) {
		if (!root.at("headers").is_array()) throw std::runtime_error("'headers' must be an array");
		for (const auto& h : root.at("headers")) {
			desc.headers.push_back(h.get<std::string>());
		}
	}
	if (root.contains("externalTypes")) {
		if (!root.at("externalTypes").is_array()) throw std::runtime_error("'externalTypes' must be an array");
		for (const auto& t : root.at("externalTypes")) {
			desc.externalTypes.push_back(t.get<std::string>());
		}
	}
	if (root.contains("enums")) {
		for (const auto& item : root.at("enums")) {
			EnumDecl e;
			e.name = jsonString(item, "name");
			e.cppType = jsonString(item, "cppType");
			if (item.contains("values")) {
				for (const auto& v : item.at("values")) {
					EnumValueDecl ev;
					if (v.is_string()) {
						ev.name = v.get<std::string>();
						ev.cppEnumerator = ev.name;
					} else if (v.is_object()) {
						ev.name = jsonString(v, "name");
						ev.cppEnumerator = jsonString(v, "cpp", ev.name);
					} else {
						throw std::runtime_error("enum '" + e.name + "': value must be string or object");
					}
					e.values.push_back(std::move(ev));
				}
			}
			desc.enums.push_back(std::move(e));
		}
	}
	if (root.contains("flags")) {
		for (const auto& item : root.at("flags")) {
			FlagsDecl f;
			f.name = jsonString(item, "name");
			f.cppType = jsonString(item, "cppType");
			if (item.contains("bits")) {
				for (const auto& b : item.at("bits")) {
					FlagBitDecl fb;
					if (b.is_string()) {
						fb.name = b.get<std::string>();
						fb.cppEnumerator = fb.name;
					} else if (b.is_object()) {
						fb.name = jsonString(b, "name");
						fb.cppEnumerator = jsonString(b, "cpp", fb.name);
					} else {
						throw std::runtime_error("flags '" + f.name + "': bit must be string or object");
					}
					f.bits.push_back(std::move(fb));
				}
			}
			desc.flags.push_back(std::move(f));
		}
	}
	if (root.contains("values")) {
		for (const auto& item : root.at("values")) {
			ValueDecl v;
			v.name = jsonString(item, "name");
			v.cppType = jsonString(item, "cppType");
			if (item.contains("fields")) {
				for (const auto& f : item.at("fields")) {
					ValueFieldDecl vf;
					vf.name = jsonString(f, "name");
					vf.cppName = jsonString(f, "cppName", vf.name);
					vf.type = parseTypeRef(jsonString(f, "type"));
					if (f.contains("default")) {
						vf.defaultValue = parseDefaultValue(f.at("default"));
					}
					v.fields.push_back(std::move(vf));
				}
			}
			desc.values.push_back(std::move(v));
		}
	}
	if (root.contains("objects")) {
		for (const auto& item : root.at("objects")) {
			ObjectDecl o;
			o.name = jsonString(item, "name");
			o.version = item.contains("version") ? item.at("version").get<std::uint32_t>() : 1u;
			o.cppType = jsonString(item, "cppType");
			o.base = jsonString(item, "base");
			o.ownership = parseOwnership(jsonString(item, "ownership"), o.name);
			o.wasmSelf = parseWasmSelf(jsonString(item, "wasmSelf"), o.name);
			o.finalize = parseFinalize(jsonString(item, "finalize"), o.name);
			o.lockPolicy = jsonString(item, "lockPolicy");
			if (item.contains("constructors")) {
				for (const auto& c : item.at("constructors")) {
					ConstructorDecl cd;
					cd.name = jsonString(c, "name", "create");
					cd.postInit = jsonString(c, "postInit");
					if (c.contains("params")) {
						for (const auto& p : c.at("params")) {
							cd.params.push_back(parseParam(p));
						}
					}
					if (c.contains("optionsBag")) {
						cd.hasOptionsBag = true;
						const auto& bag = c.at("optionsBag");
						if (bag.contains("fields")) {
							for (const auto& f : bag.at("fields")) {
								OptionsFieldDecl of;
								of.name = jsonString(f, "name");
								of.type = parseTypeRef(jsonString(f, "type"));
								if (f.contains("default")) {
									of.defaultValue = parseDefaultValue(f.at("default"));
								}
								of.cppSetter = jsonString(f, "cppSetter");
								of.cppField = jsonString(f, "cppField");
								of.required = jsonBool(f, "required", !of.defaultValue.present());
								cd.optionsFields.push_back(std::move(of));
							}
						}
					}
					o.constructors.push_back(std::move(cd));
				}
			}
			if (item.contains("properties")) {
				for (const auto& p : item.at("properties")) {
					PropertyDecl pd;
					pd.name = jsonString(p, "name");
					pd.type = parseTypeRef(jsonString(p, "type"));
					pd.getMethodName = jsonString(p, "get");
					pd.setMethodName = jsonString(p, "set");
					pd.cppGet = jsonString(p, "cppGet");
					pd.cppSet = jsonString(p, "cppSet");
					pd.cppField = jsonString(p, "cppField");
					pd.readOnly = pd.cppSet.empty() && pd.setMethodName.empty() && pd.cppField.empty();
					if (!pd.cppField.empty() && p.contains("readOnly")) {
						pd.readOnly = jsonBool(p, "readOnly");
					}
					o.properties.push_back(std::move(pd));
				}
			}
			if (item.contains("methods")) {
				for (const auto& m : item.at("methods")) {
					MethodDecl md;
					md.name = jsonString(m, "name");
					md.cppName = jsonString(m, "cppName", md.name);
					md.isConst = jsonBool(m, "const", false);
					if (m.contains("params")) {
						for (const auto& p : m.at("params")) {
							md.params.push_back(parseParam(p));
						}
					}
					const std::string retStr = jsonString(m, "returns", "void");
					md.returnType = parseTypeRef(retStr);
					md.isAsync = jsonBool(m, "async", false);
					md.failable = jsonBool(m, "failable", false);
					md.lockPolicy = jsonString(m, "lockPolicy");
					o.methods.push_back(std::move(md));
				}
			}
			if (item.contains("signals")) {
				for (const auto& s : item.at("signals")) {
					SignalDecl sd;
					sd.name = jsonString(s, "name");
					sd.cppMember = jsonString(s, "cppMember", sd.name);
					sd.jsEventName = jsonString(s, "jsEventName");
					if (s.contains("cppArgs")) {
						for (const auto& a : s.at("cppArgs")) {
							sd.cppArgs.push_back(parseTypeRef(a.get<std::string>()));
						}
					}
					if (s.contains("project") && s.at("project").contains("dropArgs")) {
						for (const auto& idx : s.at("project").at("dropArgs")) {
							sd.dropArgs.push_back(idx.get<std::size_t>());
						}
					}
					o.signals.push_back(std::move(sd));
				}
			}
			desc.objects.push_back(std::move(o));
		}
	}
	if (root.contains("delegates")) {
		for (const auto& item : root.at("delegates")) {
			DelegateDecl d;
			d.name = jsonString(item, "name");
			d.cppInterface = jsonString(item, "cppInterface");
			if (item.contains("methods")) {
				for (const auto& m : item.at("methods")) {
					DelegateMethodDecl dm;
					dm.name = jsonString(m, "name");
					if (m.contains("params")) {
						for (const auto& p : m.at("params")) {
							dm.params.push_back(parseParam(p));
						}
					}
					dm.returnType = parseTypeRef(jsonString(m, "returns", "void"));
					dm.optional = jsonBool(m, "optional", false);
					if (m.contains("defaultReturn")) {
						dm.defaultReturn = parseDefaultValue(m.at("defaultReturn"));
					}
					d.methods.push_back(std::move(dm));
				}
			}
			desc.delegates.push_back(std::move(d));
		}
	}
	if (root.contains("functions")) {
		for (const auto& item : root.at("functions")) {
			FunctionDecl fn;
			fn.name = jsonString(item, "name");
			fn.cppName = jsonString(item, "cppName", fn.name);
			if (item.contains("params")) {
				for (const auto& p : item.at("params")) {
					fn.params.push_back(parseParam(p));
				}
			}
			fn.returnType = parseTypeRef(jsonString(item, "returns", "void"));
			fn.lockPolicy = jsonString(item, "lockPolicy");
			fn.isAsync = jsonBool(item, "async", false);
			fn.failable = jsonBool(item, "failable", false);
			desc.functions.push_back(std::move(fn));
		}
	}

	validateDescriptor(desc);
	return desc;
}

void validateDescriptor(const ModuleDescriptor& desc)
{
	if (desc.schema != "mh.scripting/1") {
		throw std::runtime_error("Unsupported schema '" + desc.schema + "'; expected 'mh.scripting/1'");
	}
	if (desc.module.empty()) {
		throw std::runtime_error("Descriptor is missing 'module'");
	}
	if (desc.cppNamespace.empty()) {
		throw std::runtime_error("Descriptor is missing 'cppNamespace'");
	}

	std::set<std::string> topLevelNames;
	std::set<std::string> declaredEnums;
	std::set<std::string> declaredFlags;
	std::set<std::string> declaredValues;
	std::set<std::string> declaredObjects;
	std::set<std::string> declaredDelegates;
	std::set<std::string> externals(desc.externalTypes.begin(), desc.externalTypes.end());

	auto registerTopLevel = [&](const std::string& name, const char* kind, std::set<std::string>* targetSet) {
		if (name.empty()) {
			throw std::runtime_error(std::string("Empty name in ") + kind);
		}
		if (!topLevelNames.insert(name).second) {
			throw std::runtime_error("Duplicate top-level declaration name '" + name + "'");
		}
		if (targetSet != nullptr) {
			targetSet->insert(name);
		}
	};

	for (const auto& e : desc.enums) registerTopLevel(e.name, "enums", &declaredEnums);
	for (const auto& f : desc.flags) registerTopLevel(f.name, "flags", &declaredFlags);
	for (const auto& v : desc.values) registerTopLevel(v.name, "values", &declaredValues);
	for (const auto& o : desc.objects) registerTopLevel(o.name, "objects", &declaredObjects);
	for (const auto& d : desc.delegates) registerTopLevel(d.name, "delegates", &declaredDelegates);
	for (const auto& fn : desc.functions) registerTopLevel(fn.name, "functions", nullptr);

	for (const auto& v : desc.values) {
		std::set<std::string> fieldNames;
		for (const auto& f : v.fields) {
			if (f.name.empty() || !fieldNames.insert(f.name).second) {
				throw std::runtime_error("value '" + v.name + "': duplicate or empty field '" + f.name + "'");
			}
			collectReferencedTypes(f.type, declaredEnums, declaredFlags, declaredValues,
								   declaredObjects, declaredDelegates, externals,
								   "value '" + v.name + "' field '" + f.name + "'");
			if (!defaultMatchesType(f.defaultValue, f.type)) {
				throw std::runtime_error("value '" + v.name + "' field '" + f.name + "': default does not match type");
			}
		}
	}

	for (const auto& o : desc.objects) {
		if (o.version == 0) {
			throw std::runtime_error("object '" + o.name + "': version must be >= 1");
		}
		if (o.cppType.empty()) {
			throw std::runtime_error("object '" + o.name + "': missing cppType");
		}
		if (!o.base.empty() && declaredObjects.count(o.base) == 0 && externals.count("object:" + o.base) == 0) {
			throw std::runtime_error("object '" + o.name + "': unresolved base object '" + o.base + "'");
		}
		if (o.finalize != FinalizeMode::Foreground && o.finalize != FinalizeMode::None) {
			throw std::runtime_error("object '" + o.name + "': invalid finalize mode");
		}

		std::set<std::string> members;
		auto registerMember = [&](const std::string& name, const char* kind) {
			if (name.empty()) {
				throw std::runtime_error("object '" + o.name + "': empty name in " + kind);
			}
			if (isReservedMemberName(name)) {
				throw std::runtime_error("object '" + o.name + "': member '" + name + "' is reserved");
			}
			if (!members.insert(name).second) {
				throw std::runtime_error("object '" + o.name + "': duplicate member '" + name + "'");
			}
		};

		for (const auto& c : o.constructors) {
			bool seenDefault = false;
			for (const auto& p : c.params) {
				collectReferencedTypes(p.type, declaredEnums, declaredFlags, declaredValues,
									   declaredObjects, declaredDelegates, externals,
									   "object '" + o.name + "' ctor param '" + p.name + "'");
				if (!defaultMatchesType(p.defaultValue, p.type)) {
					throw std::runtime_error("object '" + o.name + "' ctor param '" + p.name + "': default mismatch");
				}
				if (p.defaultValue.present()) seenDefault = true;
				else if (seenDefault) throw std::runtime_error("object '" + o.name + "' ctor '" + c.name + "': non-default parameter follows default");
			}
			std::set<std::string> optNames;
			for (const auto& f : c.optionsFields) {
				if (f.name.empty() || !optNames.insert(f.name).second) {
					throw std::runtime_error("object '" + o.name + "' optionsBag: duplicate or empty field '" + f.name + "'");
				}
				collectReferencedTypes(f.type, declaredEnums, declaredFlags, declaredValues,
									   declaredObjects, declaredDelegates, externals,
									   "object '" + o.name + "' option '" + f.name + "'");
				if (!defaultMatchesType(f.defaultValue, f.type)) {
					throw std::runtime_error("object '" + o.name + "' option '" + f.name + "': default literal does not match type");
				}
			}
		}

		for (const auto& p : o.properties) {
			registerMember(p.name, "properties");
			if (p.type.kind == TypeKind::Void) {
				throw std::runtime_error("object '" + o.name + "' property '" + p.name + "': type cannot be void");
			}
			if (p.cppGet.empty() && p.cppField.empty()) {
				throw std::runtime_error("object '" + o.name + "' property '" + p.name + "': missing cppGet or cppField");
			}
			collectReferencedTypes(p.type, declaredEnums, declaredFlags, declaredValues,
								   declaredObjects, declaredDelegates, externals,
								   "object '" + o.name + "' property '" + p.name + "'");
		}

		for (const auto& m : o.methods) {
			registerMember(m.name, "methods");
			bool seenDefault = false;
			for (const auto& p : m.params) {
				collectReferencedTypes(p.type, declaredEnums, declaredFlags, declaredValues,
									   declaredObjects, declaredDelegates, externals,
									   "object '" + o.name + "' method '" + m.name + "' param '" + p.name + "'");
				if (!defaultMatchesType(p.defaultValue, p.type)) {
					throw std::runtime_error("object '" + o.name + "' method '" + m.name + "' param '" + p.name + "': default mismatch");
				}
				if (p.defaultValue.present()) seenDefault = true;
				else if (seenDefault) throw std::runtime_error("object '" + o.name + "' method '" + m.name + "': non-default parameter follows default");
			}
			collectReferencedTypes(m.returnType, declaredEnums, declaredFlags, declaredValues,
								   declaredObjects, declaredDelegates, externals,
								   "object '" + o.name + "' method '" + m.name + "' return");
		}

		for (const auto& s : o.signals) {
			const std::string eventName = s.jsEventName.empty() ? s.name : s.jsEventName;
			registerMember(eventName, "signals");
			for (const auto& a : s.cppArgs) {
				collectReferencedTypes(a, declaredEnums, declaredFlags, declaredValues,
									   declaredObjects, declaredDelegates, externals,
									   "object '" + o.name + "' signal '" + s.name + "' arg");
			}
			for (std::size_t dropIdx : s.dropArgs) {
				if (dropIdx >= s.cppArgs.size()) {
					throw std::runtime_error(
						"object '" + o.name + "' signal '" + s.name + "': dropArgs index out of range");
				}
			}
		}
	}

	for (const auto& d : desc.delegates) {
		if (d.cppInterface.empty()) {
			throw std::runtime_error("delegate '" + d.name + "': missing cppInterface");
		}
		std::set<std::string> dmNames;
		for (const auto& m : d.methods) {
			if (m.name.empty() || !dmNames.insert(m.name).second) {
				throw std::runtime_error("delegate '" + d.name + "': duplicate or empty method '" + m.name + "'");
			}
			for (const auto& p : m.params) {
				collectReferencedTypes(p.type, declaredEnums, declaredFlags, declaredValues,
									   declaredObjects, declaredDelegates, externals,
									   "delegate '" + d.name + "' method '" + m.name + "' param '" + p.name + "'");
			}
			collectReferencedTypes(m.returnType, declaredEnums, declaredFlags, declaredValues,
								   declaredObjects, declaredDelegates, externals,
								   "delegate '" + d.name + "' method '" + m.name + "' return");
			if (m.defaultReturn.present() && !defaultMatchesType(m.defaultReturn, m.returnType)) {
				throw std::runtime_error("delegate '" + d.name + "' method '" + m.name + "': defaultReturn mismatch");
			}
		}
	}

	for (const auto& fn : desc.functions) {
		bool seenDefault = false;
		for (const auto& p : fn.params) {
			collectReferencedTypes(p.type, declaredEnums, declaredFlags, declaredValues,
								   declaredObjects, declaredDelegates, externals,
								   "function '" + fn.name + "' param '" + p.name + "'");
			if (!defaultMatchesType(p.defaultValue, p.type)) {
				throw std::runtime_error("function '" + fn.name + "' param '" + p.name + "': default mismatch");
			}
			if (p.defaultValue.present()) seenDefault = true;
			else if (seenDefault) throw std::runtime_error("function '" + fn.name + "': non-default parameter follows default");
		}
		collectReferencedTypes(fn.returnType, declaredEnums, declaredFlags, declaredValues,
							   declaredObjects, declaredDelegates, externals,
							   "function '" + fn.name + "' return");
	}
}

} // namespace Mh::ScriptingGen
