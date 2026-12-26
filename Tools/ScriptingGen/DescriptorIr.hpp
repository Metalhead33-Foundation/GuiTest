#ifndef MH_SCRIPTINGGEN_DESCRIPTORIR_HPP
#define MH_SCRIPTINGGEN_DESCRIPTORIR_HPP
/**
 * @file DescriptorIr.hpp
 * @brief Typed intermediate representation and validator for `mh.scripting/1` descriptors.
 *
 * JSON is parsed once at the tool boundary into these structs (`parseDescriptorJson`),
 * validated against every rule in `Plugins/Scripting/README.md` §7.4 (`validateDescriptor`),
 * and then consumed purely through C++ types by the QuickJS, TypeScript and WasmJIT
 * emitters. This tool is offline-only: no engine library links `nlohmann_json`.
 */
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Mh::ScriptingGen {

/** @brief Canonical type kinds supported by `mh.scripting/1`. */
enum class TypeKind {
	Void,
	Bool,
	I8,
	I16,
	I32,
	I64,
	U8,
	U16,
	U32,
	U64,
	F32,
	F64,
	String,
	Bytes,
	Vec2,
	Vec3,
	Vec4,
	IVec2,
	UVec2,
	Quat,
	Mat4,
	Optional,
	Array,
	Vector,
	Map,
	Set,
	Promise,
	Enum,
	Flags,
	Value,
	Object,
	Delegate
};

/** @brief Recursive typed reference parsed from a `mh.scripting/1` type spelling. */
struct TypeRef {
	/** @brief Primary type kind. */
	TypeKind kind = TypeKind::Void;
	/** @brief Referenced name for `enum:`, `flags:`, `value:`, `object:`, or `delegate:`. */
	std::string refName;
	/** @brief Fixed length for `array<T, N>`. */
	std::size_t arraySize = 0;
	/** @brief Nested element/key/value type arguments. */
	std::vector<TypeRef> args;
};

/** @brief Literal default value parsed for method parameters, options-bag fields or delegates. */
struct DefaultValue {
	/** @brief Value category of the literal. */
	enum class Kind {
		None,
		Null,
		Bool,
		Int,
		Float,
		String
	};

	/** @brief Active literal kind. */
	Kind kind = Kind::None;
	/** @brief Payload when @ref kind is `Bool`. */
	bool boolVal = false;
	/** @brief Payload when @ref kind is `Int`. */
	std::int64_t intVal = 0;
	/** @brief Payload when @ref kind is `Float`. */
	double floatVal = 0.0;
	/** @brief Payload when @ref kind is `String`. */
	std::string strVal;

	/** @brief Returns true when a literal value was provided. @return True if @ref kind is not `None`. */
	bool present() const noexcept { return kind != Kind::None; }
};

/** @brief One entry inside an @ref EnumDecl. */
struct EnumValueDecl {
	/** @brief Canonical script string name. */
	std::string name;
	/** @brief Explicit C++ enumerator identifier (defaults to `cppType::name` or capitalized name). */
	std::string cppEnumerator;
};

/** @brief Closed enumeration declaration. */
struct EnumDecl {
	/** @brief Script-visible enum name. */
	std::string name;
	/** @brief Qualified C++ enum type. */
	std::string cppType;
	/** @brief Declared enumerators in deterministic order. */
	std::vector<EnumValueDecl> values;
};

/** @brief One bit entry inside a @ref FlagsDecl. */
struct FlagBitDecl {
	/** @brief Canonical script flag name. */
	std::string name;
	/** @brief Explicit C++ enumerator/constant identifier. */
	std::string cppEnumerator;
};

/** @brief Bitmask enumeration declaration. */
struct FlagsDecl {
	/** @brief Script-visible flags name. */
	std::string name;
	/** @brief Qualified C++ bitmask type. */
	std::string cppType;
	/** @brief Declared flag bits in deterministic order. */
	std::vector<FlagBitDecl> bits;
};

/** @brief One field inside a by-value POD @ref ValueDecl. */
struct ValueFieldDecl {
	/** @brief Script property name. */
	std::string name;
	/** @brief C++ field name (defaults to @ref name). */
	std::string cppName;
	/** @brief Field type. */
	TypeRef type;
	/** @brief Optional default literal. */
	DefaultValue defaultValue;
};

/** @brief By-value POD struct declaration. */
struct ValueDecl {
	/** @brief Script interface name. */
	std::string name;
	/** @brief Qualified C++ struct type. */
	std::string cppType;
	/** @brief Struct fields in deterministic order. */
	std::vector<ValueFieldDecl> fields;
};

/** @brief Function, method, constructor or delegate parameter. */
struct ParamDecl {
	/** @brief Parameter identifier. */
	std::string name;
	/** @brief Parameter type. */
	TypeRef type;
	/** @brief Optional default literal (only valid on trailing parameters). */
	DefaultValue defaultValue;
};

/** @brief One field inside an options-bag constructor argument. */
struct OptionsFieldDecl {
	/** @brief Option property name. */
	std::string name;
	/** @brief Option value type. */
	TypeRef type;
	/** @brief Optional default literal. */
	DefaultValue defaultValue;
	/** @brief Optional C++ setter method invoked during construction. */
	std::string cppSetter;
	/** @brief Optional C++ data member assigned during construction. */
	std::string cppField;
	/** @brief True when the option must be supplied by the caller. */
	bool required = false;
};

/** @brief Constructor declaration on an @ref ObjectDecl. */
struct ConstructorDecl {
	/** @brief Constructor identifier (e.g. `"create"`). */
	std::string name;
	/** @brief Positional parameters. */
	std::vector<ParamDecl> params;
	/** @brief True when an `optionsBag` object argument is present. */
	bool hasOptionsBag = false;
	/** @brief Declared fields of the trailing options-bag object. */
	std::vector<OptionsFieldDecl> optionsFields;
	/** @brief Optional host hook tag invoked after constructing the instance. */
	std::string postInit;
};

/** @brief Accessor-backed or field-backed property on an @ref ObjectDecl. */
struct PropertyDecl {
	/** @brief Script property name. */
	std::string name;
	/** @brief Property type. */
	TypeRef type;
	/** @brief Optional explicit getter name in WasmJIT `methods[]`. */
	std::string getMethodName;
	/** @brief Optional explicit setter name in WasmJIT `methods[]`. */
	std::string setMethodName;
	/** @brief C++ getter member function name. */
	std::string cppGet;
	/** @brief C++ setter member function name. */
	std::string cppSet;
	/** @brief C++ data member name (alternative to `cppGet`/`cppSet`). */
	std::string cppField;
	/** @brief True when no setter is exposed. */
	bool readOnly = true;
};

/** @brief Method declaration on an @ref ObjectDecl. */
struct MethodDecl {
	/** @brief Script method name. */
	std::string name;
	/** @brief C++ member function name. */
	std::string cppName;
	/** @brief True when the C++ method is `const`. */
	bool isConst = false;
	/** @brief Method parameters. */
	std::vector<ParamDecl> params;
	/** @brief Return type (default `void`). */
	TypeRef returnType;
	/** @brief True when lowered as an async/Promise call. */
	bool isAsync = false;
	/** @brief True when the call is expected to throw/trap on failure. */
	bool failable = false;
	/** @brief Optional lock-policy type name overriding the object default. */
	std::string lockPolicy;
};

/** @brief Signal declaration on an @ref ObjectDecl. */
struct SignalDecl {
	/** @brief Signal identifier. */
	std::string name;
	/** @brief C++ `Elv::Util::Signal` member name. */
	std::string cppMember;
	/** @brief Argument types emitted by the C++ signal. */
	std::vector<TypeRef> cppArgs;
	/** @brief Zero-based indices dropped by the argument projector. */
	std::vector<std::size_t> dropArgs;
	/** @brief Script event handler property name (e.g. `"onChange"`). */
	std::string jsEventName;
};

/** @brief Ownership mode for a wrapped C++ object. */
enum class OwnershipMode {
	Unique,
	Shared,
	Borrowed
};

/** @brief Receiver wire form used when lowering to `wasmjit.binding/2`. */
enum class WasmSelfMode {
	Handle,
	ExternRef,
	Both
};

/** @brief Finalizer scheduling mode for a wrapped C++ object. */
enum class FinalizeMode {
	Foreground,
	None
};

/** @brief Wrapped native class declaration. */
struct ObjectDecl {
	/** @brief Script class name. */
	std::string name;
	/** @brief Descriptor version (`>= 1`). */
	std::uint32_t version = 1;
	/** @brief Qualified C++ class name. */
	std::string cppType;
	/** @brief Optional parent object name. */
	std::string base;
	/** @brief C++ lifetime ownership mode. */
	OwnershipMode ownership = OwnershipMode::Shared;
	/** @brief WasmJIT receiver representation. */
	WasmSelfMode wasmSelf = WasmSelfMode::Both;
	/** @brief QuickJS finalizer policy (never background). */
	FinalizeMode finalize = FinalizeMode::Foreground;
	/** @brief Optional default RAII lock-policy type name. */
	std::string lockPolicy;
	/** @brief Constructors. */
	std::vector<ConstructorDecl> constructors;
	/** @brief Properties. */
	std::vector<PropertyDecl> properties;
	/** @brief Methods. */
	std::vector<MethodDecl> methods;
	/** @brief Signals. */
	std::vector<SignalDecl> signals;
};

/** @brief One method on a reverse C++→script @ref DelegateDecl. */
struct DelegateMethodDecl {
	/** @brief Method name. */
	std::string name;
	/** @brief Parameters passed from C++ to script. */
	std::vector<ParamDecl> params;
	/** @brief Return type expected from script. */
	TypeRef returnType;
	/** @brief True when the script method may be omitted. */
	bool optional = false;
	/** @brief Default value returned when an optional method is absent. */
	DefaultValue defaultReturn;
};

/** @brief Reverse C++→script abstract interface declaration. */
struct DelegateDecl {
	/** @brief Script interface name. */
	std::string name;
	/** @brief Qualified C++ abstract base class name. */
	std::string cppInterface;
	/** @brief Virtual methods bridged to script. */
	std::vector<DelegateMethodDecl> methods;
};

/** @brief Free module-level function declaration. */
struct FunctionDecl {
	/** @brief Script function name. */
	std::string name;
	/** @brief Qualified or namespace-relative C++ function name. */
	std::string cppName;
	/** @brief Parameters. */
	std::vector<ParamDecl> params;
	/** @brief Return type. */
	TypeRef returnType;
	/** @brief Optional RAII lock-policy type name. */
	std::string lockPolicy;
	/** @brief True when lowered as an async/Promise call. */
	bool isAsync = false;
	/** @brief True when expected to throw/trap on failure. */
	bool failable = false;
};

/** @brief Complete validated `mh.scripting/1` module descriptor. */
struct ModuleDescriptor {
	/** @brief Envelope version; must be `"mh.scripting/1"`. */
	std::string schema;
	/** @brief Script/import module name (e.g. `"GUI"`). */
	std::string module;
	/** @brief Enclosing C++ namespace for unqualified symbols. */
	std::string cppNamespace;
	/** @brief Headers included by generated C++ wrappers. */
	std::vector<std::string> headers;
	/** @brief Optional externally declared type names (`"enum:Foo"`, `"object:Widget"`). */
	std::vector<std::string> externalTypes;
	/** @brief Declared enums. */
	std::vector<EnumDecl> enums;
	/** @brief Declared bitflags. */
	std::vector<FlagsDecl> flags;
	/** @brief Declared by-value POD structs. */
	std::vector<ValueDecl> values;
	/** @brief Declared native object classes. */
	std::vector<ObjectDecl> objects;
	/** @brief Declared reverse delegates. */
	std::vector<DelegateDecl> delegates;
	/** @brief Declared free functions. */
	std::vector<FunctionDecl> functions;
};

/**
 * @brief Parses a `mh.scripting/1` type expression string into a @ref TypeRef.
 * @param spelling Type expression (e.g. `"optional<string>"`, `"array<f32, 4>"`, `"enum:Mode"`).
 * @return Parsed recursive type tree.
 * @throws std::runtime_error On unknown syntax, missing arguments or invalid arity.
 */
TypeRef parseTypeRef(std::string_view spelling);

/**
 * @brief Formats a @ref TypeRef back into its canonical `mh.scripting/1` spelling.
 * @param type Type reference to format.
 * @return Canonical spelling string.
 */
std::string formatTypeRef(const TypeRef& type);

/**
 * @brief Parses and validates a `mh.scripting/1` JSON descriptor string.
 * @param jsonText Full UTF-8 JSON document.
 * @return Validated @ref ModuleDescriptor IR.
 * @throws std::runtime_error On malformed JSON, forbidden layout keys or rule violations.
 */
ModuleDescriptor parseDescriptorJson(std::string_view jsonText);

/**
 * @brief Validates an already-constructed @ref ModuleDescriptor against §7.4 rules.
 * @param desc Descriptor to validate.
 * @throws std::runtime_error Describing the first violated rule.
 */
void validateDescriptor(const ModuleDescriptor& desc);

} // namespace Mh::ScriptingGen

#endif // MH_SCRIPTINGGEN_DESCRIPTORIR_HPP
