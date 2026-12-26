#ifndef MH_SCRIPTING_WASM_WASMITEMMODEL_HPP
#define MH_SCRIPTING_WASM_WASMITEMMODEL_HPP
/**
 * @file WasmItemModel.hpp
 * @brief Header-only `Lotte::Gui::AbstractItemModel` adapters backed by `Wasm::Delegate`.
 *
 * Bridges a WebAssembly core module instance (via @ref Mh::Scripting::Wasm::Delegate)
 * to `Lotte::Gui::AbstractListModel`, `Lotte::Gui::AbstractTableModel`, and
 * `Lotte::Gui::AbstractItemModel`, paralleling `Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp`.
 *
 * This header is deliberately **header-only** and NOT compiled into `libMhScripting.so`
 * so `libMhScripting.so` stays free of any `Lotte` link dependency and `Lib/Lotte`
 * stays free of any WasmJIT dependency. Applications and tests that already link both
 * libraries include this header directly.
 *
 * @section wasm_item_model_abi Expected guest export contract
 *
 * All names are resolved with `DelegateOptions::prefix`, and `DelegateOptions::selfHandle`
 * (when set) is prepended automatically as argument 0 so one Wasm module instance can
 * back multiple independent models:
 *
 * | Export | Signature | Notes |
 * |---|---|---|
 * | `rowCount` | `() -> i32` or `(parentRow: i32, parentCol: i32, parentId: i64) -> i32` | Required for non-empty models; negative values clamp to 0 |
 * | `columnCount` | `() -> i32` or `(parentRow: i32, parentCol: i32, parentId: i64) -> i32` | Optional; defaults to 1 (list) or constructor value (table) |
 * | `dataKind` | `(row: i32, col: i32, role: i32) -> i32` | Optional; returns @ref Mh::Scripting::Wasm::WasmDataKind. When absent, `data` is treated as packed UTF-8 text |
 * | `data` | `(row: i32, col: i32, role: i32) -> i64` | Returns packed `DelegateSlice` (`(len << 32) \| ptr`) to UTF-8 text, or `0` |
 * | `dataInt` | `(row: i32, col: i32, role: i32) -> i32` | Used for `Int`, `Bool`, `CheckState`, and `ColourRgba8` kinds |
 * | `dataNumber` | `(row: i32, col: i32, role: i32) -> f64` | Used for `Double` kind |
 * | `setData` | `(row: i32, col: i32, role: i32, ptr: i32, len: i32) -> i32` | Optional text setter; requires `allocMethod` on `DelegateOptions` |
 * | `setDataInt` | `(row: i32, col: i32, role: i32, value: i32) -> i32` | Optional int/bool/check/colour setter |
 * | `setDataNumber` | `(row: i32, col: i32, role: i32, value: f64) -> i32` | Optional numeric setter |
 * | `flags` | `(row: i32, col: i32) -> i32` | Optional `Lotte::Gui::ItemFlags` mask; defaults to `Selectable \| Enabled` |
 * | `headerData` | `(section: i32, orientation: i32, role: i32) -> i64` | Optional packed UTF-8 header caption |
 * | `childId` | `(parentRow: i32, parentCol: i32, parentId: i64, row: i32, col: i32) -> i64` | Optional opaque node id for hierarchical @ref Mh::Scripting::Wasm::WasmItemModel |
 * | `parent` | `(row: i32, col: i32, id: i64) -> i64` | Optional packed `(col << 32) \| row` parent coordinates; negative means root |
 *
 * @section wasm_item_model_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | Wasm export dispatch, `self` binding, linear-memory UTF-8 staging | `Mh::Scripting::Wasm::Delegate` | Second Wasm call wrapper or unchecked memory access |
 * | Model base classes, roles, flags, signals | `Lotte::Gui::AbstractItemModel`, `AbstractListModel`, `AbstractTableModel`, `ItemData` | Custom model/signal hierarchy |
 * | Check-state vocabulary | `Lotte::Gui::CheckState` | Duplicate enum |
 * | Colour values | `glm::fvec4` | Private RGBA struct |
 *
 * Header-only by layering (§3 case 2 of `docs/REUSE.md`): `libMhScripting` must not
 * link `Lotte`, and `Lotte` must not link WasmJIT.
 */
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Wasm/WasmDelegate.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Wasm {

/** @brief Discriminant returned by an optional guest `dataKind(row, col, role)` export. */
enum class WasmDataKind : std::int32_t {
	Invalid = 0,     //!< No value for this role.
	Text = 1,        //!< UTF-8 text returned by `data()` as a packed `DelegateSlice`.
	Int = 2,         //!< Signed 32-bit integer returned by `dataInt()`.
	Double = 3,      //!< 64-bit floating-point value returned by `dataNumber()`.
	Bool = 4,        //!< Boolean (`!= 0`) returned by `dataInt()`.
	CheckState = 5,  //!< `Lotte::Gui::CheckState` ordinal returned by `dataInt()`.
	ColourRgba8 = 6  //!< Packed `0xRRGGBBAA` colour returned by `dataInt()`.
};

/** @brief Optional host hooks attached to a Wasm-backed item model. */
struct WasmModelCallbacks {
	/** @brief Called when a guest export traps or throws; receives logical method name and message. */
	std::function<void(std::string_view method, std::string_view error)> onError;
};

/**
 * @brief Shared trap-safe operation bundle backing @ref WasmListModel, @ref WasmTableModel, and @ref WasmItemModel.
 *
 * Parallels `JsModelOps` in `Sandbox/JS/Wrappers/GUI/JsGuiModels.cpp`: every guest call
 * catches `std::exception` (including `WASM::Trap`), notifies @ref WasmModelCallbacks::onError
 * when provided, and returns a safe default so a misbehaving guest cannot crash the GUI frame.
 */
class WasmModelOps {
public:
	/**
	 * @brief Wraps a `WASM::ModuleInstance` with a new @ref Delegate.
	 * @param instance Borrowed module instance; must outlive this object unless @ref release() runs first.
	 * @param options Prefix, optional `self` handle, memory name, and optional allocator/dispose hooks.
	 * @param callbacks Optional error reporting callback.
	 */
	explicit WasmModelOps(WASM::ModuleInstance& instance,
						  DelegateOptions options = {},
						  WasmModelCallbacks callbacks = {})
		: delegate_(instance, std::move(options))
		, callbacks_(std::move(callbacks))
	{
	}

	/**
	 * @brief Adopts an already-constructed @ref Delegate.
	 * @param delegate Delegate to move into this ops bundle.
	 * @param callbacks Optional error reporting callback.
	 */
	explicit WasmModelOps(Delegate delegate, WasmModelCallbacks callbacks = {}) noexcept
		: delegate_(std::move(delegate))
		, callbacks_(std::move(callbacks))
	{
	}

	/** @brief Detaches the underlying delegate (idempotent, trap-safe). */
	void release() noexcept { delegate_.release(); }

	/** @brief True while the underlying delegate is bound to a live module instance. */
	bool alive() const noexcept { return delegate_.alive(); }

	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return delegate_; }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return delegate_; }

	/**
	 * @brief Queries `rowCount()` or `rowCount(parentRow, parentCol, parentId)`.
	 * @param parent Parent index (invalid for root).
	 * @return Clamped non-negative row count, or `0` when absent, detached, or trapped.
	 */
	int rowCount(const Lotte::Gui::ItemIndex& parent) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		try {
			const auto arity = delegate_.methodParamCount("rowCount");
			if (!arity.has_value()) {
				return 0;
			}
			std::optional<std::int32_t> count;
			if (*arity == 0u) {
				count = delegate_.tryCall<std::int32_t>("rowCount");
			} else if (*arity == 3u) {
				count = delegate_.tryCall<std::int32_t>(
					"rowCount",
					static_cast<std::int32_t>(parent.row()),
					static_cast<std::int32_t>(parent.column()),
					static_cast<std::int64_t>(parent.internalId()));
			}
			return count.has_value() ? std::max(*count, 0) : 0;
		} catch (const std::exception& error) {
			reportError("rowCount", error.what());
			return 0;
		}
	}

	/**
	 * @brief Queries `columnCount()` or `columnCount(parentRow, parentCol, parentId)`.
	 * @param parent Parent index (invalid for root).
	 * @param fallback Value returned when `columnCount` is not exported.
	 * @return Clamped non-negative column count, or @p fallback when absent.
	 */
	int columnCount(const Lotte::Gui::ItemIndex& parent, int fallback) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		try {
			const auto arity = delegate_.methodParamCount("columnCount");
			if (!arity.has_value()) {
				return std::max(fallback, 0);
			}
			std::optional<std::int32_t> count;
			if (*arity == 0u) {
				count = delegate_.tryCall<std::int32_t>("columnCount");
			} else if (*arity == 3u) {
				count = delegate_.tryCall<std::int32_t>(
					"columnCount",
					static_cast<std::int32_t>(parent.row()),
					static_cast<std::int32_t>(parent.column()),
					static_cast<std::int64_t>(parent.internalId()));
			} else {
				return std::max(fallback, 0);
			}
			return count.has_value() ? std::max(*count, 0) : std::max(fallback, 0);
		} catch (const std::exception& error) {
			reportError("columnCount", error.what());
			return 0;
		}
	}

	/**
	 * @brief Queries cell data for @p index and @p role, containing any guest trap.
	 * @param index Target cell index.
	 * @param role Requested data role.
	 * @return Populated `Lotte::Gui::ItemData`, or invalid `{}` on absence, invalid index, or trap.
	 */
	Lotte::Gui::ItemData data(const Lotte::Gui::ItemIndex& index,
							  Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive() || !index.isValid()) {
			return {};
		}
		try {
			const auto row = static_cast<std::int32_t>(index.row());
			const auto col = static_cast<std::int32_t>(index.column());
			const auto roleInt = static_cast<std::int32_t>(role);

			if (delegate_.hasMethod("dataKind")) {
				const auto kindRaw = delegate_.tryCall<std::int32_t>("dataKind", row, col, roleInt);
				if (!kindRaw.has_value()) {
					return {};
				}
				switch (static_cast<WasmDataKind>(*kindRaw)) {
				case WasmDataKind::Invalid:
					return {};
				case WasmDataKind::Text: {
					const auto packed = delegate_.tryCall<std::uint64_t>("data", row, col, roleInt);
					if (!packed.has_value() || *packed == 0u) {
						return {};
					}
					if (auto text = delegate_.readPackedUtf8(*packed)) {
						return Lotte::Gui::ItemData(std::move(*text));
					}
					return {};
				}
				case WasmDataKind::Int: {
					if (auto v = delegate_.tryCall<std::int32_t>("dataInt", row, col, roleInt)) {
						return Lotte::Gui::ItemData(static_cast<int>(*v));
					}
					return {};
				}
				case WasmDataKind::Double: {
					if (auto v = delegate_.tryCall<double>("dataNumber", row, col, roleInt)) {
						return Lotte::Gui::ItemData(*v);
					}
					return {};
				}
				case WasmDataKind::Bool: {
					if (auto v = delegate_.tryCall<std::int32_t>("dataInt", row, col, roleInt)) {
						return Lotte::Gui::ItemData(*v != 0);
					}
					return {};
				}
				case WasmDataKind::CheckState: {
					if (auto v = delegate_.tryCall<std::int32_t>("dataInt", row, col, roleInt)) {
						const int clamped = std::clamp(static_cast<int>(*v), 0, 2);
						return Lotte::Gui::ItemData(static_cast<Lotte::Gui::CheckState>(clamped));
					}
					return {};
				}
				case WasmDataKind::ColourRgba8: {
					if (auto v = delegate_.tryCall<std::uint32_t>("dataInt", row, col, roleInt)) {
						const std::uint32_t u = *v;
						const float r = static_cast<float>((u >> 24) & 0xFFu) / 255.0f;
						const float g = static_cast<float>((u >> 16) & 0xFFu) / 255.0f;
						const float b = static_cast<float>((u >> 8) & 0xFFu) / 255.0f;
						const float a = static_cast<float>(u & 0xFFu) / 255.0f;
						return Lotte::Gui::ItemData(glm::fvec4(r, g, b, a));
					}
					return {};
				}
				default:
					return {};
				}
			}

			const auto packed = delegate_.tryCall<std::uint64_t>("data", row, col, roleInt);
			if (!packed.has_value() || *packed == 0u) {
				return {};
			}
			if (auto text = delegate_.readPackedUtf8(*packed)) {
				return Lotte::Gui::ItemData(std::move(*text));
			}
			return {};
		} catch (const std::exception& error) {
			reportError("data", error.what());
			return {};
		}
	}

	/**
	 * @brief Writes a role value through `setData`, `setDataInt`, or `setDataNumber`.
	 * @param index Target cell index.
	 * @param value Value to write.
	 * @param role Target role.
	 * @return True if the guest accepted the write; false otherwise.
	 */
	bool setData(const Lotte::Gui::ItemIndex& index,
				 const Lotte::Gui::ItemData& value,
				 Lotte::Gui::ItemRole role) noexcept
	{
		if (!alive() || !index.isValid()) {
			return false;
		}
		try {
			const auto row = static_cast<std::int32_t>(index.row());
			const auto col = static_cast<std::int32_t>(index.column());
			const auto roleInt = static_cast<std::int32_t>(role);

			if (value.isText()) {
				bool ok = false;
				const bool staged = delegate_.withGuestUtf8(
					value.text(),
					[&](std::uint32_t ptr, std::uint32_t len) {
						const auto res = delegate_.tryCall<std::int32_t>(
							"setData",
							row,
							col,
							roleInt,
							static_cast<std::int32_t>(ptr),
							static_cast<std::int32_t>(len));
						ok = res.value_or(0) != 0;
					});
				return staged && ok;
			}
			if (value.isColour()) {
				const glm::fvec4 c = value.colour();
				const auto toByte = [](float ch) -> std::uint32_t {
					const float clamped = std::clamp(ch, 0.0f, 1.0f);
					return static_cast<std::uint32_t>(std::lround(clamped * 255.0f)) & 0xFFu;
				};
				const std::uint32_t packed = (toByte(c.r) << 24)
					| (toByte(c.g) << 16)
					| (toByte(c.b) << 8)
					| toByte(c.a);
				return delegate_.tryCall<std::int32_t>(
					"setDataInt", row, col, roleInt, static_cast<std::int32_t>(packed)).value_or(0) != 0;
			}
			if (value.isNumeric()) {
				if (delegate_.hasMethod("setDataNumber")) {
					return delegate_.tryCall<std::int32_t>(
						"setDataNumber", row, col, roleInt, value.number()).value_or(0) != 0;
				}
				return delegate_.tryCall<std::int32_t>(
					"setDataInt", row, col, roleInt, static_cast<std::int32_t>(value.number())).value_or(0) != 0;
			}
			return false;
		} catch (const std::exception& error) {
			reportError("setData", error.what());
			return false;
		}
	}

	/**
	 * @brief Queries `flags(row, col)`.
	 * @param index Target cell index.
	 * @return Guest flag mask, `Selectable | Enabled` when absent, or `0` on detach/trap.
	 */
	Lotte::Gui::ItemFlags flags(const Lotte::Gui::ItemIndex& index) const noexcept
	{
		if (!alive()) {
			return 0;
		}
		try {
			const auto res = delegate_.tryCall<std::uint32_t>(
				"flags",
				static_cast<std::int32_t>(index.row()),
				static_cast<std::int32_t>(index.column()));
			if (!res.has_value()) {
				return Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Selectable)
					| Lotte::Gui::ItemFlags(Lotte::Gui::ItemFlag::Enabled);
			}
			return static_cast<Lotte::Gui::ItemFlags>(*res);
		} catch (const std::exception& error) {
			reportError("flags", error.what());
			return 0;
		}
	}

	/**
	 * @brief Queries `headerData(section, orientation, role)`.
	 * @param section Column or row index.
	 * @param orientation Header orientation (`Horizontal` or `Vertical`).
	 * @param role Requested role.
	 * @return Header caption UTF-8 text, or empty string when absent, detached, or trapped.
	 */
	std::string headerData(int section,
						   Lotte::Gui::ItemOrientation orientation,
						   Lotte::Gui::ItemRole role) const noexcept
	{
		if (!alive()) {
			return {};
		}
		try {
			const auto packed = delegate_.tryCall<std::uint64_t>(
				"headerData",
				static_cast<std::int32_t>(section),
				static_cast<std::int32_t>(orientation),
				static_cast<std::int32_t>(role));
			if (!packed.has_value() || *packed == 0u) {
				return {};
			}
			if (auto text = delegate_.readPackedUtf8(*packed)) {
				return std::move(*text);
			}
			return {};
		} catch (const std::exception& error) {
			reportError("headerData", error.what());
			return {};
		}
	}

	/**
	 * @brief Queries an opaque node id for a child index via optional `childId`.
	 * @param parent Parent index.
	 * @param row Child row.
	 * @param column Child column.
	 * @return Node id, or `0` when absent, detached, or trapped.
	 */
	std::uint64_t childId(const Lotte::Gui::ItemIndex& parent, int row, int column) const noexcept
	{
		if (!alive()) {
			return 0u;
		}
		try {
			return delegate_.tryCall<std::uint64_t>(
				"childId",
				static_cast<std::int32_t>(parent.row()),
				static_cast<std::int32_t>(parent.column()),
				static_cast<std::int64_t>(parent.internalId()),
				static_cast<std::int32_t>(row),
				static_cast<std::int32_t>(column)).value_or(0u);
		} catch (const std::exception& error) {
			reportError("childId", error.what());
			return 0u;
		}
	}

	/**
	 * @brief Queries packed `(col << 32) | row` parent coordinates via optional `parent`.
	 * @param child Child index.
	 * @return `(parentRow, parentColumn)` pair, or `std::nullopt` for root/absent/trap.
	 */
	std::optional<std::pair<int, int>> parentCoords(const Lotte::Gui::ItemIndex& child) const noexcept
	{
		if (!alive() || !child.isValid()) {
			return std::nullopt;
		}
		try {
			const auto packed = delegate_.tryCall<std::int64_t>(
				"parent",
				static_cast<std::int32_t>(child.row()),
				static_cast<std::int32_t>(child.column()),
				static_cast<std::int64_t>(child.internalId()));
			if (!packed.has_value() || *packed < 0) {
				return std::nullopt;
			}
			const auto raw = static_cast<std::uint64_t>(*packed);
			const int parentRow = static_cast<int>(static_cast<std::uint32_t>(raw & 0xFFFFFFFFu));
			const int parentCol = static_cast<int>(static_cast<std::uint32_t>(raw >> 32));
			return std::pair<int, int>{ parentRow, parentCol };
		} catch (const std::exception& error) {
			reportError("parent", error.what());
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
	WasmModelCallbacks callbacks_{};
};

/** @brief Flat one-column `Lotte::Gui::AbstractListModel` delegated to a Wasm module instance. */
class WasmListModel final : public Lotte::Gui::AbstractListModel {
public:
	/**
	 * @brief Constructs a list model bound to @p instance.
	 * @param instance Borrowed Wasm module instance.
	 * @param options Prefix, optional `self` handle, memory name, and optional hooks.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmListModel(WASM::ModuleInstance& instance,
						   DelegateOptions options = {},
						   WasmModelCallbacks callbacks = {})
		: ops_(instance, std::move(options), std::move(callbacks))
	{
	}

	/**
	 * @brief Constructs a list model adopting an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmListModel(Delegate delegate, WasmModelCallbacks callbacks = {}) noexcept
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
	/**
	 * @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle.
	 * @param topRow Top row index.
	 * @param leftColumn Left column index.
	 * @param bottomRow Bottom row index.
	 * @param rightColumn Right column index.
	 * @param roles Roles whose values changed.
	 */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Detaches the Wasm delegate before module unload/teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live module instance. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable WasmModelOps ops_;
};

/** @brief Flat multi-column `Lotte::Gui::AbstractTableModel` delegated to a Wasm module instance. */
class WasmTableModel final : public Lotte::Gui::AbstractTableModel {
public:
	/**
	 * @brief Constructs a table model bound to @p instance.
	 * @param instance Borrowed Wasm module instance.
	 * @param fallbackColumns Column count used when the guest does not export `columnCount`.
	 * @param options Prefix, optional `self` handle, memory name, and optional hooks.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmTableModel(WASM::ModuleInstance& instance,
							int fallbackColumns = 0,
							DelegateOptions options = {},
							WasmModelCallbacks callbacks = {})
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(instance, std::move(options), std::move(callbacks))
	{
	}

	/**
	 * @brief Constructs a table model adopting an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param fallbackColumns Column count used when the guest does not export `columnCount`.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmTableModel(Delegate delegate,
							int fallbackColumns = 0,
							WasmModelCallbacks callbacks = {}) noexcept
		: Lotte::Gui::AbstractTableModel(fallbackColumns)
		, ops_(std::move(delegate), std::move(callbacks))
	{
	}

	int rowCount(const Lotte::Gui::ItemIndex& parent = {}) const override { return ops_.rowCount(parent); }
	int columnCount(const Lotte::Gui::ItemIndex& parent = {}) const override
	{
		return ops_.columnCount(parent, tableColumnCount());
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
	/**
	 * @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle.
	 * @param topRow Top row index.
	 * @param leftColumn Left column index.
	 * @param bottomRow Bottom row index.
	 * @param rightColumn Right column index.
	 * @param roles Roles whose values changed.
	 */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Detaches the Wasm delegate before module unload/teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live module instance. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	mutable WasmModelOps ops_;
};

/** @brief Hierarchical `Lotte::Gui::AbstractItemModel` delegated to a Wasm module instance. */
class WasmItemModel final : public Lotte::Gui::AbstractItemModel {
public:
	/**
	 * @brief Constructs a hierarchical item model bound to @p instance.
	 * @param instance Borrowed Wasm module instance.
	 * @param fallbackColumns Column count used when the guest does not export `columnCount`.
	 * @param options Prefix, optional `self` handle, memory name, and optional hooks.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmItemModel(WASM::ModuleInstance& instance,
						   int fallbackColumns = 1,
						   DelegateOptions options = {},
						   WasmModelCallbacks callbacks = {})
		: fallbackColumns_(std::max(fallbackColumns, 0))
		, ops_(instance, std::move(options), std::move(callbacks))
	{
	}

	/**
	 * @brief Constructs a hierarchical item model adopting an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param fallbackColumns Column count used when the guest does not export `columnCount`.
	 * @param callbacks Optional error sink.
	 */
	explicit WasmItemModel(Delegate delegate,
						   int fallbackColumns = 1,
						   WasmModelCallbacks callbacks = {}) noexcept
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
	/**
	 * @brief Emits @ref Lotte::Gui::AbstractItemModel::dataChanged for an inclusive cell rectangle.
	 * @param topRow Top row index.
	 * @param leftColumn Left column index.
	 * @param bottomRow Bottom row index.
	 * @param rightColumn Right column index.
	 * @param roles Roles whose values changed.
	 */
	void notifyDataChanged(int topRow,
						   int leftColumn,
						   int bottomRow,
						   int rightColumn,
						   const std::vector<Lotte::Gui::ItemRole>& roles = {})
	{
		dataChanged.emit(createIndex(topRow, leftColumn), createIndex(bottomRow, rightColumn), roles);
	}

	/** @brief Detaches the Wasm delegate before module unload/teardown. */
	void releaseDelegate() noexcept { ops_.release(); }
	/** @brief True while bound to a live module instance. */
	bool alive() const noexcept { return ops_.alive(); }
	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return ops_.delegate(); }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return ops_.delegate(); }

private:
	int fallbackColumns_ = 1;
	mutable WasmModelOps ops_;
};

} // namespace Mh::Scripting::Wasm

#endif // MH_SCRIPTING_WASM_WASMITEMMODEL_HPP
