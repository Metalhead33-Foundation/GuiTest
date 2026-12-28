#ifndef MH_SCRIPTING_RUBY_RUBYITEMMODEL_HPP
#define MH_SCRIPTING_RUBY_RUBYITEMMODEL_HPP
/**
 * @file RubyItemModel.hpp
 * @brief Header-only `Lotte::Gui::AbstractItemModel` adapters backed by `Ruby::Delegate`.
 *
 * Bridges a Ruby object or `Hash` option bag (via @ref Mh::Scripting::Ruby::Delegate) to
 * `Lotte::Gui::AbstractListModel`, `Lotte::Gui::AbstractTableModel`, and
 * `Lotte::Gui::AbstractItemModel`, following `docs/gui/DELEGATION.md` §3.
 *
 * Deliberately **header-only** so `libMhScriptingRuby.so` keeps zero dependency on `Lotte`.
 */
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Ruby/RubyDelegate.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Ruby {

/** @brief Optional host hooks attached to a Ruby-backed item model. */
struct RubyModelCallbacks {
	/** @brief Called when a Ruby callback raises or fails conversion. */
	std::function<void(std::string_view method, std::string_view error)> onError;
};

namespace detail {

inline const char* rubyModelRoleName(Lotte::Gui::ItemRole role) noexcept
{
	switch (role) {
	case Lotte::Gui::ItemRole::Display: return "display";
	case Lotte::Gui::ItemRole::Decoration: return "decoration";
	case Lotte::Gui::ItemRole::Edit: return "edit";
	case Lotte::Gui::ItemRole::ToolTip: return "tooltip";
	case Lotte::Gui::ItemRole::CheckState: return "checkState";
	case Lotte::Gui::ItemRole::TextAlignment: return "textAlignment";
	case Lotte::Gui::ItemRole::Background: return "background";
	case Lotte::Gui::ItemRole::Foreground: return "foreground";
	case Lotte::Gui::ItemRole::SizeHint: return "sizeHint";
	default: return "user";
	}
}

inline Lotte::Gui::ItemFlags rubyFlagFromName(std::string_view name) noexcept
{
	using Lotte::Gui::ItemFlag;
	using Lotte::Gui::ItemFlags;
	if (name == "selectable") return ItemFlags(ItemFlag::Selectable);
	if (name == "editable") return ItemFlags(ItemFlag::Editable);
	if (name == "enabled") return ItemFlags(ItemFlag::Enabled);
	if (name == "checkable") return ItemFlags(ItemFlag::Checkable);
	if (name == "dragEnabled") return ItemFlags(ItemFlag::DragEnabled);
	if (name == "dropEnabled") return ItemFlags(ItemFlag::DropEnabled);
	if (name == "userCheckable") return ItemFlags(ItemFlag::UserCheckable);
	return 0;
}

inline bool readRubyColourArray(VALUE arr, glm::fvec4& out)
{
	if (!RB_TYPE_P(arr, T_ARRAY) || RARRAY_LEN(arr) < 4) {
		return false;
	}
	float comps[4]{};
	for (long i = 0; i < 4; ++i) {
		VALUE elem = rb_ary_entry(arr, i);
		if (!RB_INTEGER_TYPE_P(elem) && !RB_FLOAT_TYPE_P(elem)) {
			return false;
		}
		comps[i] = static_cast<float>(NUM2DBL(elem));
	}
	out = glm::fvec4(comps[0], comps[1], comps[2], comps[3]);
	return true;
}

inline VALUE rubyHashGetKey(VALUE hash, const char* key)
{
	VALUE sym = ID2SYM(rb_intern(key));
	if (RTEST(rb_funcallv(hash, rb_intern("key?"), 1, &sym))) {
		return rb_hash_aref(hash, sym);
	}
	VALUE str = rb_str_new_cstr(key);
	if (RTEST(rb_funcallv(hash, rb_intern("key?"), 1, &str))) {
		return rb_hash_aref(hash, str);
	}
	return Qundef;
}

inline std::string rubySymOrStr(VALUE val)
{
	if (RB_TYPE_P(val, T_STRING)) {
		return std::string(RSTRING_PTR(val), static_cast<std::size_t>(RSTRING_LEN(val)));
	}
	if (RB_TYPE_P(val, T_SYMBOL)) {
		VALUE str = rb_sym2str(val);
		return std::string(RSTRING_PTR(str), static_cast<std::size_t>(RSTRING_LEN(str)));
	}
	return {};
}

inline Lotte::Gui::ItemData rubyValueToItemData(VALUE val)
{
	using Lotte::Gui::ItemData;
	if (NIL_P(val)) {
		return {};
	}
	if (RB_TYPE_P(val, T_TRUE)) {
		return ItemData(true);
	}
	if (RB_TYPE_P(val, T_FALSE)) {
		return ItemData(false);
	}
	if (RB_TYPE_P(val, T_STRING)) {
		return ItemData(std::string(RSTRING_PTR(val), static_cast<std::size_t>(RSTRING_LEN(val))));
	}
	if (RB_INTEGER_TYPE_P(val) || RB_FLOAT_TYPE_P(val)) {
		return ItemData(NUM2DBL(val));
	}
	if (RB_TYPE_P(val, T_ARRAY)) {
		glm::fvec4 colour{};
		if (readRubyColourArray(val, colour)) {
			return ItemData(colour);
		}
		return {};
	}
	if (RB_TYPE_P(val, T_HASH)) {
		VALUE col = rubyHashGetKey(val, "colour");
		if (col != Qundef && RB_TYPE_P(col, T_ARRAY)) {
			glm::fvec4 colour{};
			if (readRubyColourArray(col, colour)) {
				return ItemData(colour);
			}
		}
		VALUE cs = rubyHashGetKey(val, "checkState");
		if (cs != Qundef && (RB_INTEGER_TYPE_P(cs) || RB_FLOAT_TYPE_P(cs))) {
			const int state = std::clamp(static_cast<int>(NUM2LL(cs)), 0, 2);
			return ItemData(static_cast<Lotte::Gui::CheckState>(state));
		}
		VALUE txt = rubyHashGetKey(val, "text");
		if (txt != Qundef && RB_TYPE_P(txt, T_STRING)) {
			return ItemData(std::string(RSTRING_PTR(txt), static_cast<std::size_t>(RSTRING_LEN(txt))));
		}
	}
	return {};
}

inline VALUE itemDataToRubyValue(const Lotte::Gui::ItemData& data)
{
	if (data.isText()) {
		return rb_utf8_str_new(data.text().data(), static_cast<long>(data.text().size()));
	}
	if (data.isColour()) {
		const glm::fvec4 c = data.colour();
		VALUE arr = rb_ary_new_capa(4);
		for (int i = 0; i < 4; ++i) {
			rb_ary_push(arr, DBL2NUM(static_cast<double>(c[i])));
		}
		return arr;
	}
	if (data.isNumeric()) {
		return DBL2NUM(data.number());
	}
	return Qnil;
}

inline Lotte::Gui::ItemFlags rubyValueToItemFlags(VALUE val)
{
	if (RB_INTEGER_TYPE_P(val) || RB_FLOAT_TYPE_P(val)) {
		return static_cast<Lotte::Gui::ItemFlags>(static_cast<std::uint32_t>(NUM2ULL(val)));
	}
	if (RB_TYPE_P(val, T_STRING) || RB_TYPE_P(val, T_SYMBOL)) {
		return rubyFlagFromName(rubySymOrStr(val));
	}
	if (RB_TYPE_P(val, T_ARRAY)) {
		Lotte::Gui::ItemFlags flags = 0;
		const long len = RARRAY_LEN(val);
		for (long i = 0; i < len; ++i) {
			VALUE elem = rb_ary_entry(val, i);
			flags |= rubyFlagFromName(rubySymOrStr(elem));
		}
		return flags;
	}
	return 0;
}

} // namespace detail

/**
 * @brief Shared error-contained operation bundle backing @ref RubyListModel, @ref RubyTableModel, and @ref RubyItemModel.
 */
class RubyModelOps {
public:
	/**
	 * @brief Constructs ops rooted at Ruby object/hash @p target.
	 * @param target Ruby model receiver.
	 * @param callbacks Optional error sink.
	 */
	explicit RubyModelOps(VALUE target, RubyModelCallbacks callbacks = {})
		: delegate_(target)
		, callbacks_(std::move(callbacks))
	{
	}

	/**
	 * @brief Adopts an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param callbacks Optional error sink.
	 */
	explicit RubyModelOps(Delegate delegate, RubyModelCallbacks callbacks = {}) noexcept
		: delegate_(std::move(delegate))
		, callbacks_(std::move(callbacks))
	{
	}

	/** @brief Releases the underlying GC root (idempotent). */
	void release() noexcept { delegate_.release(); }

	/** @brief True while bound to a live Ruby object. */
	bool alive() const noexcept { return delegate_.alive(); }

	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return delegate_; }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return delegate_; }

	/** @brief Queries `rowCount()`. Clamps negative values to 0. */
	int rowCount(const Lotte::Gui::ItemIndex& parent) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		try {
			int out = 0;
			runProtected([&]() {
				VALUE res = Qnil;
				bool found = false;
				if (!delegate_.call("rowCount", 0, nullptr, &res, &found) || !found) {
					return;
				}
				if (RB_INTEGER_TYPE_P(res) || RB_FLOAT_TYPE_P(res)) {
					out = std::max(static_cast<int>(NUM2LL(res)), 0);
				}
			});
			return out;
		} catch (const std::exception& e) {
			reportError("rowCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `columnCount()`, or `columns` property, or @p fallback. */
	int columnCount(const Lotte::Gui::ItemIndex& parent, int fallback) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		try {
			int out = std::max(fallback, 0);
			runProtected([&]() {
				if (delegate_.hasMethod("columnCount")) {
					VALUE res = Qnil;
					bool found = false;
					if (delegate_.call("columnCount", 0, nullptr, &res, &found) && found
						&& (RB_INTEGER_TYPE_P(res) || RB_FLOAT_TYPE_P(res))) {
						out = std::max(static_cast<int>(NUM2LL(res)), 0);
						return;
					}
				}
				VALUE cols = Qnil;
				if (delegate_.get("columns", &cols) && (RB_INTEGER_TYPE_P(cols) || RB_FLOAT_TYPE_P(cols))) {
					out = std::max(static_cast<int>(NUM2LL(cols)), 0);
				}
			});
			return out;
		} catch (const std::exception& e) {
			reportError("columnCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `data(row, column, role, roleName)`. */
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive() || !index.isValid()) {
			return {};
		}
		try {
			Lotte::Gui::ItemData out;
			runProtected([&]() {
				VALUE argv[4] = {
					INT2NUM(index.row()),
					INT2NUM(index.column()),
					INT2NUM(static_cast<int>(role)),
					rb_utf8_str_new_cstr(detail::rubyModelRoleName(role))
				};
				VALUE res = Qnil;
				bool found = false;
				if (!delegate_.call("data", 4, argv, &res, &found) || !found) {
					return;
				}
				out = detail::rubyValueToItemData(res);
			});
			return out;
		} catch (const std::exception& e) {
			reportError("data", e.what());
			return {};
		}
	}

	/** @brief Calls `setData(row, column, value, role)`. */
	bool setData(const Lotte::Gui::ItemIndex& index,
				 const Lotte::Gui::ItemData& value,
				 Lotte::Gui::ItemRole role) noexcept
	{
		if (!alive() || !index.isValid()) {
			return false;
		}
		try {
			bool ok = false;
			runProtected([&]() {
				VALUE argv[4] = {
					INT2NUM(index.row()),
					INT2NUM(index.column()),
					detail::itemDataToRubyValue(value),
					INT2NUM(static_cast<int>(role))
				};
				VALUE res = Qnil;
				bool found = false;
				if (delegate_.call("setData", 4, argv, &res, &found) && found) {
					ok = RTEST(res);
				}
			});
			return ok;
		} catch (const std::exception& e) {
			reportError("setData", e.what());
			return false;
		}
	}

	/** @brief Queries `flags(row, column)`. Defaults to `Selectable | Enabled` when absent. */
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		try {
			Lotte::Gui::ItemFlags out = Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Selectable)
				| Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Enabled);
			runProtected([&]() {
				VALUE argv[2] = {
					INT2NUM(index.row()),
					INT2NUM(index.column())
				};
				VALUE res = Qnil;
				bool found = false;
				if (!delegate_.call("flags", 2, argv, &res, &found) || !found) {
					return;
				}
				out = detail::rubyValueToItemFlags(res);
			});
			return out;
		} catch (const std::exception& e) {
			reportError("flags", e.what());
			return 0;
		}
	}

	/** @brief Queries `headerData(section, "horizontal"|"vertical", role)`. */
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive()) {
			return {};
		}
		try {
			std::string out;
			runProtected([&]() {
				VALUE argv[3] = {
					INT2NUM(section),
					rb_utf8_str_new_cstr(orientation == Lotte::Gui::ItemOrientation::Horizontal ? "horizontal" : "vertical"),
					INT2NUM(static_cast<int>(role))
				};
				VALUE res = Qnil;
				bool found = false;
				if (!delegate_.call("headerData", 3, argv, &res, &found) || !found) {
					return;
				}
				if (RB_TYPE_P(res, T_STRING)) {
					out.assign(RSTRING_PTR(res), static_cast<std::size_t>(RSTRING_LEN(res)));
				}
			});
			return out;
		} catch (const std::exception& e) {
			reportError("headerData", e.what());
			return {};
		}
	}

	/** @brief Optional tree helper calling `childId(pRow, pCol, pId, row, col)`. */
	std::uint64_t childId(const Lotte::Gui::ItemIndex& parent, int row, int column) const noexcept
	{
		if (!alive()) {
			return 0u;
		}
		try {
			return delegate_.callOr<std::uint64_t>(
				"childId",
				std::uint64_t{ 0 },
				parent.row(),
				parent.column(),
				parent.internalId(),
				row,
				column);
		} catch (const std::exception& e) {
			reportError("childId", e.what());
			return 0u;
		}
	}

	/** @brief Optional tree helper calling `parent(row, col, id)` returning `[row, col]` or `{row:, column:}`. */
	std::optional<std::pair<int, int>> parentCoords(const Lotte::Gui::ItemIndex& child) const noexcept
	{
		if (!alive() || !child.isValid()) {
			return std::nullopt;
		}
		try {
			std::optional<std::pair<int, int>> out;
			runProtected([&]() {
				VALUE argv[3] = {
					INT2NUM(child.row()),
					INT2NUM(child.column()),
					ULL2NUM(child.internalId())
				};
				VALUE res = Qnil;
				bool found = false;
				if (!delegate_.call("parent", 3, argv, &res, &found) || !found || NIL_P(res)) {
					return;
				}
				if (RB_TYPE_P(res, T_ARRAY) && RARRAY_LEN(res) >= 2) {
					const int r = static_cast<int>(NUM2LL(rb_ary_entry(res, 0)));
					const int c = static_cast<int>(NUM2LL(rb_ary_entry(res, 1)));
					if (r >= 0 && c >= 0) {
						out = std::pair<int, int>{ r, c };
					}
					return;
				}
				if (RB_TYPE_P(res, T_HASH)) {
					VALUE rv = detail::rubyHashGetKey(res, "row");
					VALUE cv = detail::rubyHashGetKey(res, "column");
					if (rv != Qundef && cv != Qundef && !NIL_P(rv) && !NIL_P(cv)) {
						const int r = static_cast<int>(NUM2LL(rv));
						const int c = static_cast<int>(NUM2LL(cv));
						if (r >= 0 && c >= 0) {
							out = std::pair<int, int>{ r, c };
						}
					}
				}
			});
			return out;
		} catch (const std::exception& e) {
			reportError("parent", e.what());
			return std::nullopt;
		}
	}

private:
	void reportError(std::string_view method, std::string_view message) const noexcept
	{
		if (callbacks_.onError) {
			try {
				callbacks_.onError(method, message);
			} catch (...) {
			}
		}
	}

	mutable Delegate delegate_;
	RubyModelCallbacks callbacks_{};
};

/** @brief Flat one-column `Lotte::Gui::AbstractListModel` delegated to a Ruby object. */
class RubyListModel final : public Lotte::Gui::AbstractListModel {
public:
	explicit RubyListModel(VALUE target, RubyModelCallbacks callbacks = {})
		: ops_(target, std::move(callbacks))
	{
	}

	explicit RubyListModel(Delegate delegate, RubyModelCallbacks callbacks = {}) noexcept
		: ops_(std::move(delegate), std::move(callbacks))
	{
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override { return ops_.rowCount(parent); }
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Unregisters the Ruby GC root before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Ruby object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable RubyModelOps ops_;
};

/** @brief Flat multi-column `Lotte::Gui::AbstractTableModel` delegated to a Ruby object. */
class RubyTableModel final : public Lotte::Gui::AbstractTableModel {
public:
	explicit RubyTableModel(VALUE target, int fallbackColumns = 0, RubyModelCallbacks callbacks = {})
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(target, std::move(callbacks))
	{
	}

	explicit RubyTableModel(Delegate delegate, int fallbackColumns = 0, RubyModelCallbacks callbacks = {}) noexcept
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(std::move(delegate), std::move(callbacks))
	{
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : ops_.rowCount(parent);
	}
	int columnCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : ops_.columnCount(parent, tableColumnCount());
	}
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Unregisters the Ruby GC root before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Ruby object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable RubyModelOps ops_;
};

/** @brief Hierarchical or custom `Lotte::Gui::AbstractItemModel` delegated to a Ruby object. */
class RubyItemModel final : public Lotte::Gui::AbstractItemModel {
public:
	explicit RubyItemModel(VALUE target, int fallbackColumns = 1, RubyModelCallbacks callbacks = {})
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(target, std::move(callbacks))
	{
	}

	explicit RubyItemModel(Delegate delegate, int fallbackColumns = 1, RubyModelCallbacks callbacks = {}) noexcept
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(std::move(delegate), std::move(callbacks))
	{
	}

	Lotte::Gui::ItemIndex index(int row,
								int column,
								const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		if (row < 0 || column < 0 || row >= rowCount(parent) || column >= columnCount(parent)) {
			return {};
		}
		return createIndex(row, column, ops_.childId(parent, row, column));
	}

	Lotte::Gui::ItemIndex parent(const Lotte::Gui::ItemIndex& child) const override
	{
		const auto coords = ops_.parentCoords(child);
		if (!coords.has_value()) {
			return {};
		}
		return createIndex(coords->first, coords->second, 0u);
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override { return ops_.rowCount(parent); }
	int columnCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return ops_.columnCount(parent, fallbackColumns_);
	}
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.data(index, role);
	}
	bool setData(const Lotte::Gui::ItemIndex& index,
				 Lotte::Gui::ItemData value,
				 Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Edit) override
	{
		return ops_.setData(index, value, role);
	}
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const override
	{
		return ops_.flags(index);
	}
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role = Lotte::Gui::ItemRole::Display) const override
	{
		return ops_.headerData(section, orientation, role);
	}

	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::modelReset. */
	void notifyReset() { modelReset.emit(); }
	/** @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle. */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Unregisters the Ruby GC root before teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Ruby object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	int fallbackColumns_ = 1;
	mutable RubyModelOps ops_;
};

} // namespace Mh::Scripting::Ruby

#endif // MH_SCRIPTING_RUBY_RUBYITEMMODEL_HPP
