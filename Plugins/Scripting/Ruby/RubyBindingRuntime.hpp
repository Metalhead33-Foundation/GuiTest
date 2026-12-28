#ifndef MH_SCRIPTING_RUBY_RUBYBINDINGRUNTIME_HPP
#define MH_SCRIPTING_RUBY_RUBYBINDINGRUNTIME_HPP
/**
 * @file RubyBindingRuntime.hpp
 * @brief CRuby `TypedData` and `VALUE` codec helpers for generated `mh.scripting/1` wrappers.
 */
#include <Scripting/QuickJS/JsBindingCommon.hpp>
#include <Scripting/Ruby/RubyCompat.hpp>
#include <Scripting/Ruby/RubyCore.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Mh::Scripting::Ruby {

/**
 * @brief Runs @p fn and translates C++ exceptions to `rb_raise` only after all C++
 *        RAII destructors have unwound (never `longjmp`ing across live C++ frames).
 */
template <typename Fn>
inline VALUE rubyBoundaryCall(Fn&& fn)
{
	bool hasError = false;
	VALUE errClass = rb_eRuntimeError;
	char errBuf[512]{};
	VALUE result = Qnil;
	{
		try {
			result = fn();
		} catch (const std::invalid_argument& e) {
			hasError = true;
			errClass = rb_eArgError;
			std::snprintf(errBuf, sizeof(errBuf), "%s", e.what());
		} catch (const std::exception& e) {
			hasError = true;
			errClass = rb_eRuntimeError;
			std::snprintf(errBuf, sizeof(errBuf), "%s", e.what());
		} catch (...) {
			hasError = true;
			errClass = rb_eRuntimeError;
			std::snprintf(errBuf, sizeof(errBuf), "Unknown C++ exception");
		}
	}
	if (hasError) {
		rb_raise(errClass, "%s", errBuf);
	}
	return result;
}

/** @brief Ownership mode for a C++ object wrapped by @ref RubyNativeHolder. */
enum class RubyNativeOwnership {
	Unique,
	Shared,
	Borrowed
};

/**
 * @brief Typed wrapper holder storing a `Unique`, `Shared`, or `Borrowed` C++ instance.
 */
template <typename T, RubyNativeOwnership Ownership = RubyNativeOwnership::Shared>
class RubyNativeHolder final : public RubyHolderBase {
public:
	using ValueType = T;
	static constexpr RubyNativeOwnership ownership = Ownership;

	RubyNativeHolder(VALUE scope, std::unique_ptr<T> ptr)
		requires (Ownership == RubyNativeOwnership::Unique)
		: unique_(std::move(ptr))
	{
		registerHolder(scope, this);
	}

	RubyNativeHolder(VALUE scope, std::shared_ptr<T> ptr)
		requires (Ownership == RubyNativeOwnership::Shared)
		: shared_(std::move(ptr))
	{
		registerHolder(scope, this);
	}

	RubyNativeHolder(VALUE scope, T* ptr)
		requires (Ownership == RubyNativeOwnership::Borrowed)
		: borrowed_(ptr)
	{
		registerHolder(scope, this);
	}

	~RubyNativeHolder() override
	{
		connections_.disconnectAll();
		unregisterHolder(this);
	}

	RubyNativeHolder(const RubyNativeHolder&) = delete;
	RubyNativeHolder& operator=(const RubyNativeHolder&) = delete;

	T* raw() const noexcept
	{
		if constexpr (Ownership == RubyNativeOwnership::Unique) {
			return unique_.get();
		} else if constexpr (Ownership == RubyNativeOwnership::Shared) {
			return shared_.get();
		} else {
			return borrowed_;
		}
	}

	bool isDisposed() const noexcept override { return raw() == nullptr; }

	void dispose() noexcept override
	{
		ConnectionBag localConnections = std::move(connections_);
		std::unique_ptr<T> localUnique;
		std::shared_ptr<T> localShared;
		if constexpr (Ownership == RubyNativeOwnership::Unique) {
			localUnique = std::move(unique_);
		} else if constexpr (Ownership == RubyNativeOwnership::Shared) {
			localShared = std::move(shared_);
		} else {
			borrowed_ = nullptr;
		}
		localConnections.disconnectAll();
	}

private:
	std::unique_ptr<T> unique_{};
	std::shared_ptr<T> shared_{};
	T* borrowed_ = nullptr;
};

/** @brief `TypedData` free callback disposing and deleting a @ref RubyNativeHolder. */
template <typename Holder>
inline void rubyHolderFree(void* ptr)
{
	auto* holder = static_cast<Holder*>(ptr);
	if (holder != nullptr) {
		RubyHolderBase::unregisterHolder(holder);
		holder->dispose();
		delete holder;
	}
}

/** @brief Returns the static `rb_data_type_t` descriptor for @p Holder. */
template <typename Holder>
inline const rb_data_type_t* rubyHolderDataType(const char* typeName) noexcept
{
	static rb_data_type_t dataType{};
	if (dataType.wrap_struct_name == nullptr) {
		dataType.wrap_struct_name = typeName;
		dataType.function.dfree = &rubyHolderFree<Holder>;
		dataType.flags = RUBY_TYPED_FREE_IMMEDIATELY;
	}
	return &dataType;
}

/** @brief Wraps @p holder into a Ruby `TypedData` object of class @p klass. */
template <typename Holder>
inline VALUE wrapRubyHolder(VALUE klass, Holder* holder, const rb_data_type_t* dataType)
{
	return TypedData_Wrap_Struct(klass, dataType, holder);
}

/** @brief Validates and returns a live holder pointer from Ruby `VALUE` @p self. */
template <typename Holder>
inline Holder* requireRubyHolder(VALUE self, const rb_data_type_t* dataType)
{
	Holder* holder = nullptr;
	TypedData_Get_Struct(self, Holder, dataType, holder);
	if (holder == nullptr) {
		throw std::invalid_argument("Invalid native receiver object");
	}
	if (holder->isDisposed()) {
		throw std::invalid_argument("Native object has been disposed");
	}
	return holder;
}

/** @brief Idempotent `dispose` method helper for a @ref RubyNativeHolder. */
template <typename Holder>
inline VALUE rubyDisposeMethod(VALUE self, const rb_data_type_t* dataType)
{
	Holder* holder = nullptr;
	TypedData_Get_Struct(self, Holder, dataType, holder);
	if (holder != nullptr) {
		holder->dispose();
	}
	return Qnil;
}

/** @brief Read-only `valid` getter helper for a @ref RubyNativeHolder. */
template <typename Holder>
inline VALUE rubyValidGetter(VALUE self, const rb_data_type_t* dataType)
{
	Holder* holder = nullptr;
	TypedData_Get_Struct(self, Holder, dataType, holder);
	if (holder == nullptr || holder->isDisposed()) {
		return Qfalse;
	}
	if constexpr (requires(const typename Holder::ValueType& o) {
		{ o.isValid() } -> std::convertible_to<bool>;
	}) {
		return holder->raw()->isValid() ? Qtrue : Qfalse;
	} else {
		return Qtrue;
	}
}

// ─── Typed Ruby VALUE codec ──────────────────────────────────────────────────

/** @brief Primary template for CRuby `VALUE` marshalling. */
template <typename T>
struct RubyValueCodec;

/** @brief Codec specialization for `bool`. */
template <>
struct RubyValueCodec<bool> {
	static VALUE toRuby(bool value) { return value ? Qtrue : Qfalse; }
	static bool fromRuby(VALUE value) { return RTEST(value); }
};

/** @brief Codec specialization for integral types (excluding `bool`). */
template <std::integral T>
	requires (!std::same_as<T, bool>)
struct RubyValueCodec<T> {
	static VALUE toRuby(T value)
	{
		if constexpr (std::is_signed_v<T>) {
			return LL2NUM(static_cast<LONG_LONG>(value));
		} else {
			return ULL2NUM(static_cast<unsigned LONG_LONG>(value));
		}
	}
	static T fromRuby(VALUE value)
	{
		if constexpr (std::is_signed_v<T>) {
			return static_cast<T>(NUM2LL(value));
		} else {
			return static_cast<T>(NUM2ULL(value));
		}
	}
};

/** @brief Codec specialization for floating-point types. */
template <std::floating_point T>
struct RubyValueCodec<T> {
	static VALUE toRuby(T value) { return DBL2NUM(static_cast<double>(value)); }
	static T fromRuby(VALUE value) { return static_cast<T>(NUM2DBL(value)); }
};

/** @brief Codec specialization for `std::string`. */
template <>
struct RubyValueCodec<std::string> {
	static VALUE toRuby(const std::string& value)
	{
		return rb_utf8_str_new(value.data(), static_cast<long>(value.size()));
	}
	static std::string fromRuby(VALUE value)
	{
		if (!RB_TYPE_P(value, T_STRING)) {
			throw std::invalid_argument("Expected a Ruby String");
		}
		return std::string(RSTRING_PTR(value), static_cast<std::size_t>(RSTRING_LEN(value)));
	}
};

/** @brief Codec specialization for `std::string_view`. */
template <>
struct RubyValueCodec<std::string_view> {
	static VALUE toRuby(std::string_view value)
	{
		return rb_utf8_str_new(value.data(), static_cast<long>(value.size()));
	}
	static std::string fromRuby(VALUE value) { return RubyValueCodec<std::string>::fromRuby(value); }
};

/** @brief Codec specialization for raw byte buffers mapped to ASCII-8BIT Ruby `String`. */
template <>
struct RubyValueCodec<std::vector<std::byte>> {
	static VALUE toRuby(const std::vector<std::byte>& value)
	{
		return rb_str_new(reinterpret_cast<const char*>(value.data()), static_cast<long>(value.size()));
	}
	static std::vector<std::byte> fromRuby(VALUE value)
	{
		if (!RB_TYPE_P(value, T_STRING)) {
			throw std::invalid_argument("Expected a binary Ruby String");
		}
		const auto* ptr = reinterpret_cast<const std::byte*>(RSTRING_PTR(value));
		return std::vector<std::byte>(ptr, ptr + RSTRING_LEN(value));
	}
};

/** @brief Codec specialization for `std::optional<T>`. */
template <typename T>
struct RubyValueCodec<std::optional<T>> {
	static VALUE toRuby(const std::optional<T>& value)
	{
		return value.has_value() ? RubyValueCodec<std::decay_t<T>>::toRuby(*value) : Qnil;
	}
	static std::optional<T> fromRuby(VALUE value)
	{
		if (NIL_P(value)) {
			return std::nullopt;
		}
		return RubyValueCodec<std::decay_t<T>>::fromRuby(value);
	}
};

/** @brief Codec specialization for opt-in enum types via @ref EnumTraits. */
template <typename E>
	requires (std::is_enum_v<E> && EnumTraits<E>::enabled)
struct RubyValueCodec<E> {
	static VALUE toRuby(E value)
	{
		const std::string_view name = EnumTraits<E>::descriptor().toString(value);
		return rb_utf8_str_new(name.data(), static_cast<long>(name.size()));
	}
	static E fromRuby(VALUE value)
	{
		const auto& desc = EnumTraits<E>::descriptor();
		if (RB_TYPE_P(value, T_STRING)) {
			return desc.fromString(RubyValueCodec<std::string>::fromRuby(value));
		}
		if (RB_INTEGER_TYPE_P(value)) {
			return desc.fromInteger(static_cast<std::int64_t>(NUM2LL(value)));
		}
		throw std::invalid_argument(std::string("Expected String or Integer for ") + desc.typeName);
	}
};

/** @brief Codec specialization for opt-in bitflag types via @ref FlagsTraits. */
template <typename E>
	requires ((std::is_enum_v<E> || std::is_unsigned_v<E>) && FlagsTraits<E>::enabled)
struct RubyValueCodec<E> {
	static VALUE toRuby(E value) { return ULL2NUM(FlagsTraits<E>::descriptor().toMask(value)); }
	static E fromRuby(VALUE value) { return FlagsTraits<E>::descriptor().fromMask(NUM2ULL(value)); }
};

namespace detail {

template <typename Vec, std::size_t N>
inline VALUE toRubyVec(const Vec& v)
{
	VALUE arr = rb_ary_new_capa(static_cast<long>(N));
	for (std::size_t i = 0; i < N; ++i) {
		rb_ary_push(arr, DBL2NUM(static_cast<double>(v[static_cast<typename Vec::length_type>(i)])));
	}
	return arr;
}

template <typename Vec, std::size_t N>
inline Vec fromRubyVec(VALUE val)
{
	if (!RB_TYPE_P(val, T_ARRAY) || RARRAY_LEN(val) < static_cast<long>(N)) {
		throw std::invalid_argument("Expected a Ruby Array of numeric components");
	}
	Vec out{};
	for (std::size_t i = 0; i < N; ++i) {
		out[static_cast<typename Vec::length_type>(i)] = static_cast<typename Vec::value_type>(
			NUM2DBL(rb_ary_entry(val, static_cast<long>(i))));
	}
	return out;
}

} // namespace detail

/** @brief Codec specialization for `glm::vec2`. */
template <> struct RubyValueCodec<glm::vec2> {
	static VALUE toRuby(const glm::vec2& v) { return detail::toRubyVec<glm::vec2, 2>(v); }
	static glm::vec2 fromRuby(VALUE val) { return detail::fromRubyVec<glm::vec2, 2>(val); }
};

/** @brief Codec specialization for `glm::vec3`. */
template <> struct RubyValueCodec<glm::vec3> {
	static VALUE toRuby(const glm::vec3& v) { return detail::toRubyVec<glm::vec3, 3>(v); }
	static glm::vec3 fromRuby(VALUE val) { return detail::fromRubyVec<glm::vec3, 3>(val); }
};

/** @brief Codec specialization for `glm::vec4`. */
template <> struct RubyValueCodec<glm::vec4> {
	static VALUE toRuby(const glm::vec4& v) { return detail::toRubyVec<glm::vec4, 4>(v); }
	static glm::vec4 fromRuby(VALUE val) { return detail::fromRubyVec<glm::vec4, 4>(val); }
};

/** @brief Codec specialization for `glm::ivec2`. */
template <> struct RubyValueCodec<glm::ivec2> {
	static VALUE toRuby(const glm::ivec2& v) { return detail::toRubyVec<glm::ivec2, 2>(v); }
	static glm::ivec2 fromRuby(VALUE val) { return detail::fromRubyVec<glm::ivec2, 2>(val); }
};

/** @brief Codec specialization for `glm::uvec2`. */
template <> struct RubyValueCodec<glm::uvec2> {
	static VALUE toRuby(const glm::uvec2& v) { return detail::toRubyVec<glm::uvec2, 2>(v); }
	static glm::uvec2 fromRuby(VALUE val) { return detail::fromRubyVec<glm::uvec2, 2>(val); }
};

/** @brief Codec specialization for `glm::quat`. */
template <> struct RubyValueCodec<glm::quat> {
	static VALUE toRuby(const glm::quat& q)
	{
		VALUE arr = rb_ary_new_capa(4);
		rb_ary_push(arr, DBL2NUM(q.x));
		rb_ary_push(arr, DBL2NUM(q.y));
		rb_ary_push(arr, DBL2NUM(q.z));
		rb_ary_push(arr, DBL2NUM(q.w));
		return arr;
	}
	static glm::quat fromRuby(VALUE val)
	{
		const glm::vec4 v = detail::fromRubyVec<glm::vec4, 4>(val);
		return glm::quat(v.w, v.x, v.y, v.z);
	}
};

/** @brief Codec specialization for `glm::mat4`. */
template <> struct RubyValueCodec<glm::mat4> {
	static VALUE toRuby(const glm::mat4& m)
	{
		VALUE arr = rb_ary_new_capa(16);
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				rb_ary_push(arr, DBL2NUM(m[c][r]));
			}
		}
		return arr;
	}
	static glm::mat4 fromRuby(VALUE val)
	{
		if (!RB_TYPE_P(val, T_ARRAY) || RARRAY_LEN(val) < 16) {
			throw std::invalid_argument("Expected a 16-element Ruby Array for mat4");
		}
		glm::mat4 m(1.0f);
		for (int c = 0; c < 4; ++c) {
			for (int r = 0; r < 4; ++r) {
				m[c][r] = static_cast<float>(NUM2DBL(rb_ary_entry(val, c * 4 + r)));
			}
		}
		return m;
	}
};

/** @brief Codec specialization for `std::vector<T>`. */
template <typename T>
	requires (!std::same_as<T, std::byte>)
struct RubyValueCodec<std::vector<T>> {
	static VALUE toRuby(const std::vector<T>& v)
	{
		VALUE arr = rb_ary_new_capa(static_cast<long>(v.size()));
		for (const auto& elem : v) {
			rb_ary_push(arr, RubyValueCodec<std::decay_t<T>>::toRuby(elem));
		}
		return arr;
	}
	static std::vector<T> fromRuby(VALUE val)
	{
		if (!RB_TYPE_P(val, T_ARRAY)) {
			throw std::invalid_argument("Expected a Ruby Array");
		}
		const long len = RARRAY_LEN(val);
		std::vector<T> out;
		out.reserve(static_cast<std::size_t>(len));
		for (long i = 0; i < len; ++i) {
			out.push_back(RubyValueCodec<std::decay_t<T>>::fromRuby(rb_ary_entry(val, i)));
		}
		return out;
	}
};

/** @brief Codec specialization for `std::array<T, N>`. */
template <typename T, std::size_t N>
struct RubyValueCodec<std::array<T, N>> {
	static VALUE toRuby(const std::array<T, N>& arr)
	{
		VALUE out = rb_ary_new_capa(static_cast<long>(N));
		for (const auto& elem : arr) {
			rb_ary_push(out, RubyValueCodec<std::decay_t<T>>::toRuby(elem));
		}
		return out;
	}
	static std::array<T, N> fromRuby(VALUE val)
	{
		if (!RB_TYPE_P(val, T_ARRAY) || RARRAY_LEN(val) < static_cast<long>(N)) {
			throw std::invalid_argument("Expected a fixed-length Ruby Array");
		}
		std::array<T, N> out{};
		for (std::size_t i = 0; i < N; ++i) {
			out[i] = RubyValueCodec<std::decay_t<T>>::fromRuby(rb_ary_entry(val, static_cast<long>(i)));
		}
		return out;
	}
};

/** @brief Codec specialization for `std::map<K, V>`. */
template <typename K, typename V>
struct RubyValueCodec<std::map<K, V>> {
	static VALUE toRuby(const std::map<K, V>& m)
	{
		VALUE hash = rb_hash_new();
		for (const auto& [k, v] : m) {
			rb_hash_aset(hash,
						 RubyValueCodec<std::decay_t<K>>::toRuby(k),
						 RubyValueCodec<std::decay_t<V>>::toRuby(v));
		}
		return hash;
	}
	static std::map<K, V> fromRuby(VALUE val)
	{
		if (!RB_TYPE_P(val, T_HASH)) {
			throw std::invalid_argument("Expected a Ruby Hash");
		}
		std::map<K, V> out;
		VALUE keys = rb_funcallv(val, rb_intern("keys"), 0, nullptr);
		const long len = RARRAY_LEN(keys);
		for (long i = 0; i < len; ++i) {
			VALUE k = rb_ary_entry(keys, i);
			VALUE v = rb_hash_aref(val, k);
			out.emplace(RubyValueCodec<std::decay_t<K>>::fromRuby(k),
						RubyValueCodec<std::decay_t<V>>::fromRuby(v));
		}
		return out;
	}
};

/** @brief Codec specialization for `std::set<T>`. */
template <typename T>
struct RubyValueCodec<std::set<T>> {
	static VALUE toRuby(const std::set<T>& s)
	{
		VALUE arr = rb_ary_new_capa(static_cast<long>(s.size()));
		for (const auto& elem : s) {
			rb_ary_push(arr, RubyValueCodec<std::decay_t<T>>::toRuby(elem));
		}
		return arr;
	}
	static std::set<T> fromRuby(VALUE val)
	{
		auto vec = RubyValueCodec<std::vector<T>>::fromRuby(val);
		return std::set<T>(vec.begin(), vec.end());
	}
};

} // namespace Mh::Scripting::Ruby

#endif // MH_SCRIPTING_RUBY_RUBYBINDINGRUNTIME_HPP
