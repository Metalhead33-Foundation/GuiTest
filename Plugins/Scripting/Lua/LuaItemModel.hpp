#ifndef MH_SCRIPTING_LUA_LUAITEMMODEL_HPP
#define MH_SCRIPTING_LUA_LUAITEMMODEL_HPP
/**
 * @file LuaItemModel.hpp
 * @brief Header-only `Lotte::Gui::AbstractItemModel` adapters backed by `Lua::Delegate`.
 *
 * Bridges a Lua table or userdata object (via @ref Mh::Scripting::Lua::Delegate) to
 * `Lotte::Gui::AbstractListModel`, `Lotte::Gui::AbstractTableModel`, and
 * `Lotte::Gui::AbstractItemModel`, following `docs/gui/DELEGATION.md` §3.
 *
 * Deliberately **header-only** so `libMhScriptingLua.so` keeps zero dependency on `Lotte`.
 */
#include <Elvavena/Util/Core/ElvScopeGuard.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Lua/LuaDelegate.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Lua {

/** @brief Optional host hooks attached to a Lua-backed item model. */
struct LuaModelCallbacks {
	/** @brief Called when a Lua callback throws or fails conversion. */
	std::function<void(std::string_view method, std::string_view error)> onError;
};

namespace detail {

inline const char* luaModelRoleName(Lotte::Gui::ItemRole role) noexcept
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

inline Lotte::Gui::ItemFlags luaFlagFromName(std::string_view name) noexcept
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

inline bool readLuaColourArray(lua_State* L, int idx, glm::fvec4& out) noexcept
{
	idx = luaAbsIndex(L, idx);
	if (!lua_istable(L, idx) || luaRawLen(L, idx) < 4u) {
		return false;
	}
	float comps[4]{};
	for (int i = 0; i < 4; ++i) {
		lua_rawgeti(L, idx, i + 1);
		if (lua_type(L, -1) != LUA_TNUMBER) {
			lua_pop(L, 1);
			return false;
		}
		comps[i] = static_cast<float>(lua_tonumber(L, -1));
		lua_pop(L, 1);
	}
	out = glm::fvec4(comps[0], comps[1], comps[2], comps[3]);
	return true;
}

inline Lotte::Gui::ItemData luaValueToItemData(lua_State* L, int idx)
{
	using Lotte::Gui::ItemData;
	idx = luaAbsIndex(L, idx);
	const int t = lua_type(L, idx);
	if (t == LUA_TNIL || t == LUA_TNONE) {
		return {};
	}
	if (t == LUA_TBOOLEAN) {
		return ItemData(lua_toboolean(L, idx) != 0);
	}
	if (t == LUA_TNUMBER) {
		return ItemData(static_cast<double>(lua_tonumber(L, idx)));
	}
	if (t == LUA_TSTRING) {
		std::size_t len = 0;
		const char* s = lua_tolstring(L, idx, &len);
		return ItemData(std::string(s != nullptr ? s : "", len));
	}
	if (t == LUA_TTABLE) {
		glm::fvec4 colour{};
		if (readLuaColourArray(L, idx, colour)) {
			return ItemData(colour);
		}
		lua_getfield(L, idx, "colour");
		if (lua_istable(L, -1) && readLuaColourArray(L, -1, colour)) {
			lua_pop(L, 1);
			return ItemData(colour);
		}
		lua_pop(L, 1);

		lua_getfield(L, idx, "checkState");
		if (lua_type(L, -1) == LUA_TNUMBER) {
			const int state = std::clamp(static_cast<int>(lua_tonumber(L, -1)), 0, 2);
			lua_pop(L, 1);
			return ItemData(static_cast<Lotte::Gui::CheckState>(state));
		}
		lua_pop(L, 1);

		lua_getfield(L, idx, "text");
		if (lua_type(L, -1) == LUA_TSTRING) {
			std::size_t len = 0;
			const char* s = lua_tolstring(L, -1, &len);
			std::string text(s != nullptr ? s : "", len);
			lua_pop(L, 1);
			return ItemData(std::move(text));
		}
		lua_pop(L, 1);
	}
	return {};
}

inline void pushItemDataToLua(lua_State* L, const Lotte::Gui::ItemData& data)
{
	if (data.isText()) {
		lua_pushlstring(L, data.text().data(), data.text().size());
		return;
	}
	if (data.isColour()) {
		const glm::fvec4 c = data.colour();
		lua_createtable(L, 4, 0);
		for (int i = 0; i < 4; ++i) {
			lua_pushnumber(L, static_cast<lua_Number>(c[i]));
			lua_rawseti(L, -2, i + 1);
		}
		return;
	}
	if (data.isNumeric()) {
		lua_pushnumber(L, static_cast<lua_Number>(data.number()));
		return;
	}
	lua_pushnil(L);
}

inline Lotte::Gui::ItemFlags luaValueToItemFlags(lua_State* L, int idx)
{
	idx = luaAbsIndex(L, idx);
	const int t = lua_type(L, idx);
	if (t == LUA_TNUMBER) {
		return static_cast<Lotte::Gui::ItemFlags>(static_cast<std::uint32_t>(lua_tonumber(L, idx)));
	}
	if (t == LUA_TSTRING) {
		std::size_t len = 0;
		const char* s = lua_tolstring(L, idx, &len);
		return s != nullptr ? luaFlagFromName(std::string_view(s, len)) : 0;
	}
	if (t == LUA_TTABLE) {
		Lotte::Gui::ItemFlags flags = 0;
		const std::size_t n = luaRawLen(L, idx);
		for (std::size_t i = 1; i <= n; ++i) {
			lua_rawgeti(L, idx, static_cast<int>(i));
			if (lua_type(L, -1) == LUA_TSTRING) {
				std::size_t len = 0;
				const char* s = lua_tolstring(L, -1, &len);
				if (s != nullptr) {
					flags |= luaFlagFromName(std::string_view(s, len));
				}
			}
			lua_pop(L, 1);
		}
		return flags;
	}
	return 0;
}

} // namespace detail

/**
 * @brief Shared error-contained operation bundle backing @ref LuaListModel, @ref LuaTableModel, and @ref LuaItemModel.
 */
class LuaModelOps {
public:
	/**
	 * @brief Constructs ops rooted at the Lua table/userdata at @p targetIdx.
	 * @param L Active Lua state.
	 * @param targetIdx Stack index of the Lua model object.
	 * @param callbacks Optional error reporting hook.
	 */
	LuaModelOps(lua_State* L, int targetIdx, LuaModelCallbacks callbacks = {})
		: delegate_(L, targetIdx)
		, callbacks_(std::move(callbacks))
	{
	}

	/**
	 * @brief Adopts an already-constructed @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param callbacks Optional error reporting hook.
	 */
	explicit LuaModelOps(Delegate delegate, LuaModelCallbacks callbacks = {}) noexcept
		: delegate_(std::move(delegate))
		, callbacks_(std::move(callbacks))
	{
	}

	/** @brief Releases the underlying Lua registry root (idempotent). */
	void release() noexcept { delegate_.release(); }

	/** @brief True while bound to a live Lua object. */
	bool alive() const noexcept { return delegate_.alive(); }

	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return delegate_; }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return delegate_; }

	/** @brief Queries `target:rowCount()`. Clamps negative values to 0. */
	int rowCount(const Lotte::Gui::ItemIndex& parent) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			bool found = false;
			if (!delegate_.callRaw("rowCount", 0, 1, &found) || !found) {
				return 0;
			}
			if (lua_type(L, -1) != LUA_TNUMBER) {
				return 0;
			}
			return std::max(static_cast<int>(lua_tonumber(L, -1)), 0);
		} catch (const std::exception& e) {
			reportError("rowCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `target:columnCount()`, or `target.columns`, or @p fallback. */
	int columnCount(const Lotte::Gui::ItemIndex& parent, int fallback) const noexcept
	{
		(void)parent;
		if (!alive()) {
			return 0;
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			if (delegate_.hasMethod("columnCount")) {
				bool found = false;
				if (delegate_.callRaw("columnCount", 0, 1, &found) && found && lua_type(L, -1) == LUA_TNUMBER) {
					return std::max(static_cast<int>(lua_tonumber(L, -1)), 0);
				}
			}
			if (delegate_.pushProperty("columns") && lua_type(L, -1) == LUA_TNUMBER) {
				return std::max(static_cast<int>(lua_tonumber(L, -1)), 0);
			}
			return std::max(fallback, 0);
		} catch (const std::exception& e) {
			reportError("columnCount", e.what());
			return 0;
		}
	}

	/** @brief Queries `target:data(row, column, role, roleName)`. */
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive() || !index.isValid()) {
			return {};
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			lua_pushnumber(L, static_cast<lua_Number>(index.row()));
			lua_pushnumber(L, static_cast<lua_Number>(index.column()));
			lua_pushnumber(L, static_cast<lua_Number>(static_cast<int>(role)));
			lua_pushstring(L, detail::luaModelRoleName(role));
			bool found = false;
			if (!delegate_.callRaw("data", 4, 1, &found) || !found) {
				return {};
			}
			return detail::luaValueToItemData(L, -1);
		} catch (const std::exception& e) {
			reportError("data", e.what());
			return {};
		}
	}

	/** @brief Calls `target:setData(row, column, value, role)`. */
	bool setData(const Lotte::Gui::ItemIndex& index,
				 const Lotte::Gui::ItemData& value,
				 Lotte::Gui::ItemRole role) noexcept
	{
		if (!alive() || !index.isValid()) {
			return false;
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			lua_pushnumber(L, static_cast<lua_Number>(index.row()));
			lua_pushnumber(L, static_cast<lua_Number>(index.column()));
			detail::pushItemDataToLua(L, value);
			lua_pushnumber(L, static_cast<lua_Number>(static_cast<int>(role)));
			bool found = false;
			if (!delegate_.callRaw("setData", 4, 1, &found) || !found) {
				return false;
			}
			return lua_toboolean(L, -1) != 0;
		} catch (const std::exception& e) {
			reportError("setData", e.what());
			return false;
		}
	}

	/** @brief Queries `target:flags(row, column)`. Defaults to `Selectable | Enabled` when absent. */
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			lua_pushnumber(L, static_cast<lua_Number>(index.row()));
			lua_pushnumber(L, static_cast<lua_Number>(index.column()));
			bool found = false;
			if (!delegate_.callRaw("flags", 2, 1, &found) || !found) {
				return Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Selectable)
					| Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Enabled);
			}
			return detail::luaValueToItemFlags(L, -1);
		} catch (const std::exception& e) {
			reportError("flags", e.what());
			return 0;
		}
	}

	/** @brief Queries `target:headerData(section, "horizontal"|"vertical", role)`. */
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive()) {
			return {};
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			lua_pushnumber(L, static_cast<lua_Number>(section));
			lua_pushstring(L, orientation == Lotte::Gui::ItemOrientation::Horizontal ? "horizontal" : "vertical");
			lua_pushnumber(L, static_cast<lua_Number>(static_cast<int>(role)));
			bool found = false;
			if (!delegate_.callRaw("headerData", 3, 1, &found) || !found) {
				return {};
			}
			if (lua_type(L, -1) != LUA_TSTRING) {
				return {};
			}
			std::size_t len = 0;
			const char* s = lua_tolstring(L, -1, &len);
			return std::string(s != nullptr ? s : "", len);
		} catch (const std::exception& e) {
			reportError("headerData", e.what());
			return {};
		}
	}

	/** @brief Optional tree helper calling `target:childId(pRow, pCol, pId, row, col)`. */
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

	/** @brief Optional tree helper calling `target:parent(row, col, id)` returning `{ row, col }`. */
	std::optional<std::pair<int, int>> parentCoords(const Lotte::Gui::ItemIndex& child) const noexcept
	{
		if (!alive() || !child.isValid()) {
			return std::nullopt;
		}
		lua_State* L = delegate_.state();
		const int savedTop = lua_gettop(L);
		const auto guard = Elv::Util::ScopeGuard(
			[L, savedTop]() noexcept { lua_settop(L, savedTop); },
			Elv::Util::ScopeExitMode::Always);
		(void)guard;
		try {
			lua_pushnumber(L, static_cast<lua_Number>(child.row()));
			lua_pushnumber(L, static_cast<lua_Number>(child.column()));
			lua_pushnumber(L, static_cast<lua_Number>(child.internalId()));
			bool found = false;
			if (!delegate_.callRaw("parent", 3, 1, &found) || !found || !lua_istable(L, -1)) {
				return std::nullopt;
			}
			lua_rawgeti(L, -1, 1);
			lua_rawgeti(L, -2, 2);
			if (lua_type(L, -2) == LUA_TNUMBER && lua_type(L, -1) == LUA_TNUMBER) {
				const int r = static_cast<int>(lua_tonumber(L, -2));
				const int c = static_cast<int>(lua_tonumber(L, -1));
				if (r >= 0 && c >= 0) {
					return std::pair<int, int>{ r, c };
				}
				return std::nullopt;
			}
			lua_pop(L, 2);
			lua_getfield(L, -1, "row");
			lua_getfield(L, -2, "column");
			if (lua_type(L, -2) == LUA_TNUMBER && lua_type(L, -1) == LUA_TNUMBER) {
				const int r = static_cast<int>(lua_tonumber(L, -2));
				const int c = static_cast<int>(lua_tonumber(L, -1));
				if (r >= 0 && c >= 0) {
					return std::pair<int, int>{ r, c };
				}
			}
			return std::nullopt;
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
	LuaModelCallbacks callbacks_{};
};

/** @brief Flat one-column `Lotte::Gui::AbstractListModel` delegated to a Lua object. */
class LuaListModel final : public Lotte::Gui::AbstractListModel {
public:
	LuaListModel(lua_State* L, int targetIdx, LuaModelCallbacks callbacks = {})
		: ops_(L, targetIdx, std::move(callbacks))
	{
	}

	explicit LuaListModel(Delegate delegate, LuaModelCallbacks callbacks = {}) noexcept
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

	/** @brief Releases the rooted Lua delegate before closing `lua_State*`. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Lua object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable LuaModelOps ops_;
};

/** @brief Flat multi-column `Lotte::Gui::AbstractTableModel` delegated to a Lua object. */
class LuaTableModel final : public Lotte::Gui::AbstractTableModel {
public:
	LuaTableModel(lua_State* L, int targetIdx, int fallbackColumns = 0, LuaModelCallbacks callbacks = {})
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(L, targetIdx, std::move(callbacks))
	{
	}

	explicit LuaTableModel(Delegate delegate, int fallbackColumns = 0, LuaModelCallbacks callbacks = {}) noexcept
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

	/** @brief Releases the rooted Lua delegate before closing `lua_State*`. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Lua object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable LuaModelOps ops_;
};

/** @brief Hierarchical or custom `Lotte::Gui::AbstractItemModel` delegated to a Lua object. */
class LuaItemModel final : public Lotte::Gui::AbstractItemModel {
public:
	LuaItemModel(lua_State* L, int targetIdx, int fallbackColumns = 1, LuaModelCallbacks callbacks = {})
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(L, targetIdx, std::move(callbacks))
	{
	}

	explicit LuaItemModel(Delegate delegate, int fallbackColumns = 1, LuaModelCallbacks callbacks = {}) noexcept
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

	/** @brief Releases the rooted Lua delegate before closing `lua_State*`. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live Lua object. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	int fallbackColumns_ = 1;
	mutable LuaModelOps ops_;
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUAITEMMODEL_HPP
