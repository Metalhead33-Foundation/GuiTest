#ifndef LTEITEMMODEL_HPP
#define LTEITEMMODEL_HPP
/**
 * @file LteItemModel.hpp
 * @brief The model/index/role vocabulary shared by list, table and combo views.
 *
 * This is a Lotte shape inspired by the Qt item-model idea, not a Qt wrapper: there is no
 * `QObject`, no `QVariant`, no metatype system and no dependency on Qt. A model is a plain
 * polymorphic C++ object that answers five questions - how many rows, how many columns, what is
 * in a cell, what may the user do with it, and what is its parent. Views subscribe to its
 * @ref Elv::Util::Signal notifications with @ref Elv::Util::ScopedConnection, exactly the way a
 * widget subscribes to a button.
 *
 * @section lte_item_model_index ItemIndex
 *
 * An @ref Lotte::Gui::ItemIndex is the model pointer, a row, a column and an opaque internal id.
 * The id is what lets a tree model keep a node stable across a reorder without making the view
 * remember pointer identities. A default-constructed index is invalid and is the root index; a
 * flat list/table model never produces a valid parent.
 *
 * @section lte_item_model_roles Roles
 *
 * A role is an integer enum, not a property bag. @ref Lotte::Gui::ItemRole has the roles a view
 * actually consumes (display, decoration, edit, tooltip, check state, colours, size hint); a host
 * can use the `User` base for private data. @ref Lotte::Gui::ItemData is the small value type a
 * model returns; it is deliberately not a general variant and has no conversion operator.
 *
 * @section lte_item_model_changes Changes
 *
 * A structural change emits @ref Lotte::Gui::AbstractItemModel::modelReset "modelReset" or one of
 * `rowsInserted`/`rowsRemoved`/`rowsMoved`; a content change emits `dataChanged`. The signals are
 * emitted **after** the backing store changed, because a view only needs to re-clamp and repaint;
 * there is no half-mutated state a view has to defend against.
 *
 * @section lte_item_model_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | notifications and lifetime-safe subscriptions | `Elv::Util::Signal`, `Elv::Util::ScopedConnection` | a second observer interface |
 * | image atlas descriptor | `ListRowIcon` (moved here from `LteListBox.hpp`) | a second icon type |
 * | check vocabulary | `CheckState` | a fourth enum |
 * | pixel colours | `glm::fvec4` | a private colour struct |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteCheckState.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One row's optional image: an atlas region drawn at the row's left. */
struct ListRowIcon {
	/** @brief Texture and sampler to draw through. */
	GuiTextureBinding binding;
	/** @brief Atlas region, in normalized UVs. */
	TextureCoordDuo coordinates;
	/** @brief Drawn size in pixels; the UV rectangle's aspect is not forced. */
	glm::fvec2 size { 0.0f };

	/** @brief True when the icon has a texture, a non-empty UV rectangle and a visible size. */
	bool visible() const noexcept
	{
		return binding.texture != 0u && coordinates.second.x > coordinates.first.x
			&& coordinates.second.y > coordinates.first.y && size.x > 0.0f && size.y > 0.0f;
	}
};

/** @brief The values a model may return for one role. */
enum class ItemRole : int {
	Display = 0,       /**< User-visible text. */
	Decoration = 1,    /**< A @ref Lotte::Gui::ListRowIcon. */
	Edit = 2,          /**< Text an editor starts with. */
	ToolTip = 3,       /**< Hover text. */
	CheckState = 4,    /**< A @ref Lotte::Gui::CheckState. */
	TextAlignment = 5, /**< A `LabelAlign` stored as an integer. */
	Background = 6,    /**< A fill colour (`glm::fvec4`). */
	Foreground = 7,    /**< A text colour (`glm::fvec4`). */
	SizeHint = 8,      /**< A preferred row height in pixels. */
	User = 0x100       /**< First role a host owns. */
};

/** @brief Whether a header section is a column or a row. */
enum class ItemOrientation : std::uint8_t {
	Horizontal, /**< Header of a column. */
	Vertical    /**< Header of a row. */
};

/** @brief One capability bit of an @ref Lotte::Gui::ItemIndex. */
enum class ItemFlag : std::uint32_t {
	NoFlags = 0,          /**< Nothing is allowed. */
	Selectable = 1u << 0, /**< The user may select it. */
	Editable = 1u << 1,   /**< `setData(EditRole)` may succeed. */
	Enabled = 1u << 2,    /**< It accepts interaction. */
	Checkable = 1u << 3,  /**< It has a check state. */
	DragEnabled = 1u << 4,/**< It may begin a drag. */
	DropEnabled = 1u << 5,/**< It may receive a drop. */
	UserCheckable = 1u << 6 /**< The user may change the check state. */
};

/** @brief Bitmask of @ref Lotte::Gui::ItemFlag values. */
using ItemFlags = std::uint32_t;

/** @brief Combines two item flags. */
constexpr ItemFlags operator|(ItemFlag left, ItemFlag right) noexcept
{
	return static_cast<ItemFlags>(left) | static_cast<ItemFlags>(right);
}

/** @brief Combines a bitmask with one more flag. */
constexpr ItemFlags operator|(ItemFlags left, ItemFlag right) noexcept
{
	return left | static_cast<ItemFlags>(right);
}

/** @brief Tests whether @p flags contains @p flag. */
constexpr bool hasItemFlag(ItemFlags flags, ItemFlag flag) noexcept
{
	return (flags & static_cast<ItemFlags>(flag)) != 0;
}

/**
 * @brief The value a model returns for one role.
 *
 * The small closed variant is intentional: a view knows how to draw text, an icon, a colour and a
 * check mark, and anything else is the host's private data. `Invalid` is the default so a model can
 * return `{}` for every role it does not implement.
 */
class MH_LOTTE_API ItemData {
public:
	/** @brief The value alternatives a role may carry. */
	using Value = std::variant<std::monostate, std::string, int, double, bool, CheckState,
		ListRowIcon, glm::fvec4>;

	/** @brief Creates invalid data. */
	ItemData() = default;
	/** @brief Creates text data. */
	ItemData(std::string value) : stored(std::move(value)) {}
	/** @brief Creates text data from a literal. */
	ItemData(const char* value) : stored(std::string(value == nullptr ? "" : value)) {}
	/** @brief Creates integer data. */
	ItemData(int value) : stored(value) {}
	/** @brief Creates floating-point data. */
	ItemData(double value) : stored(value) {}
	/** @brief Creates boolean data. */
	ItemData(bool value) : stored(value) {}
	/** @brief Creates check-state data. */
	ItemData(CheckState value) : stored(value) {}
	/** @brief Creates icon data. */
	ItemData(ListRowIcon value) : stored(std::move(value)) {}
	/** @brief Creates colour data. */
	ItemData(glm::fvec4 value) : stored(value) {}

	/** @brief True when the value is not `Invalid`. */
	bool isValid() const noexcept { return stored.index() != 0u; }
	/** @brief True when the value is text. */
	bool isText() const noexcept { return std::holds_alternative<std::string>(stored); }
	/** @brief True when the value is an icon. */
	bool isIcon() const noexcept { return std::holds_alternative<ListRowIcon>(stored); }
	/** @brief True when the value is a colour. */
	bool isColour() const noexcept { return std::holds_alternative<glm::fvec4>(stored); }
	/** @brief True when @ref number() has a meaningful answer. */
	bool isNumeric() const noexcept
	{
		return std::holds_alternative<int>(stored) || std::holds_alternative<double>(stored)
			|| std::holds_alternative<bool>(stored) || std::holds_alternative<CheckState>(stored);
	}

	/** @brief The text, or an empty string when the value is not text. */
	const std::string& text() const noexcept
	{
		static const std::string empty;
		const std::string* value = std::get_if<std::string>(&stored);
		return value == nullptr ? empty : *value;
	}
	/** @brief The icon, or an all-zero icon. */
	const ListRowIcon& icon() const noexcept
	{
		static const ListRowIcon empty;
		const ListRowIcon* value = std::get_if<ListRowIcon>(&stored);
		return value == nullptr ? empty : *value;
	}
	/** @brief The colour, or transparent black. */
	glm::fvec4 colour() const noexcept
	{
		const glm::fvec4* value = std::get_if<glm::fvec4>(&stored);
		return value == nullptr ? glm::fvec4(0.0f) : *value;
	}
	/** @brief A numeric interpretation, or zero when the value is not numeric. */
	double number() const noexcept
	{
		if (const double* value = std::get_if<double>(&stored)) return *value;
		if (const int* value = std::get_if<int>(&stored)) return double(*value);
		if (const bool* value = std::get_if<bool>(&stored)) return *value ? 1.0 : 0.0;
		if (const CheckState* value = std::get_if<CheckState>(&stored)) return double(*value);
		return 0.0;
	}
	/** @brief A text form used by a view that has no richer renderer for the role. */
	std::string sortText() const
	{
		if (const std::string* value = std::get_if<std::string>(&stored)) return *value;
		if (const int* value = std::get_if<int>(&stored)) return std::to_string(*value);
		if (const double* value = std::get_if<double>(&stored)) return std::to_string(*value);
		if (const bool* value = std::get_if<bool>(&stored)) return *value ? "true" : "false";
		if (const CheckState* value = std::get_if<CheckState>(&stored)) return checkStateName(*value);
		return {};
	}

private:
	/** @brief The role value. */
	Value stored;
};

/** @brief Opaque identity of a model, a row, a column and a model-defined internal id. */
class MH_LOTTE_API ItemIndex {
public:
	/** @brief Creates an invalid root index. */
	constexpr ItemIndex() noexcept = default;
	/** @brief Creates an index; models use @ref Lotte::Gui::AbstractItemModel::createIndex. */
	constexpr ItemIndex(int row, int column, std::uint64_t internalId,
						const class AbstractItemModel* model) noexcept
		: rowValue(row), columnValue(column), id(internalId), owner(model) {}

	/** @brief True when the row, column and model are all present. */
	constexpr bool isValid() const noexcept { return rowValue >= 0 && columnValue >= 0 && owner != nullptr; }
	/** @brief The row, or `-1`. */
	constexpr int row() const noexcept { return rowValue; }
	/** @brief The column, or `-1`. */
	constexpr int column() const noexcept { return columnValue; }
	/** @brief The opaque internal id; zero when the model does not use one. */
	constexpr std::uint64_t internalId() const noexcept { return id; }
	/** @brief The model that produced the index, or null. */
	constexpr const AbstractItemModel* model() const noexcept { return owner; }

	/** @brief The parent index, or invalid at a root. */
	ItemIndex parent() const;
	/** @brief A sibling at @p row and @p column, or invalid. */
	ItemIndex sibling(int row, int column) const;
	/** @brief One role value, or invalid data. */
	ItemData data(ItemRole role = ItemRole::Display) const;
	/** @brief The capabilities of the index. */
	ItemFlags flags() const;

	/** @brief Two indexes are equal when they name the same model, row, column and id. */
	friend bool operator==(const ItemIndex& left, const ItemIndex& right) noexcept
	{
		return left.rowValue == right.rowValue && left.columnValue == right.columnValue
			&& left.id == right.id && left.owner == right.owner;
	}
	/** @brief Inequality. */
	friend bool operator!=(const ItemIndex& left, const ItemIndex& right) noexcept { return !(left == right); }

private:
	/** @brief Row, or `-1`. */
	int rowValue = -1;
	/** @brief Column, or `-1`. */
	int columnValue = -1;
	/** @brief Model-defined stable id. */
	std::uint64_t id = 0;
	/** @brief The producing model. */
	const AbstractItemModel* owner = nullptr;
};

/**
 * @brief The common model contract: indexes, rows, columns, roles and change signals.
 *
 * A subclass implements @ref index(), @ref parent(), @ref rowCount(), @ref columnCount() and
 * @ref data(); the base supplies flag defaults, sibling lookup and the signal vocabulary. A flat
 * list or table derives from @ref AbstractListModel or @ref AbstractTableModel and gets the index
 * arithmetic for free.
 */
class MH_LOTTE_API AbstractItemModel {
public:
	/** @brief A structural change invalidated every index. */
	Elv::Util::Signal<> modelReset;
	/** @brief Emitted after @p count rows were inserted at @p first under @p parent. */
	Elv::Util::Signal<ItemIndex, int, int> rowsInserted;
	/** @brief Emitted after @p count rows were removed at @p first under @p parent. */
	Elv::Util::Signal<ItemIndex, int, int> rowsRemoved;
	/** @brief Emitted after a row run moved; arguments are source parent, first, last, target parent, row. */
	Elv::Util::Signal<ItemIndex, int, int, ItemIndex, int> rowsMoved;
	/** @brief Emitted after cells in the inclusive rectangle changed. */
	Elv::Util::Signal<ItemIndex, ItemIndex, std::vector<ItemRole>> dataChanged;
	/** @brief Emitted when the row/column order changed without a reset. */
	Elv::Util::Signal<> layoutChanged;

	/** @brief Virtual destruction. */
	virtual ~AbstractItemModel() = default;

	/// @name Indexes
	///@{
	/** @brief Creates an index for @p row and @p column under @p parent, or invalid. */
	virtual ItemIndex index(int row, int column, const ItemIndex& parent = {}) const = 0;
	/** @brief The parent of @p child, or invalid at a root. */
	virtual ItemIndex parent(const ItemIndex& child) const = 0;
	/** @brief A sibling of @p index; the default asks @ref index() through the parent. */
	virtual ItemIndex sibling(int row, int column, const ItemIndex& index) const;
	/** @brief Number of rows under @p parent. */
	virtual int rowCount(const ItemIndex& parent = {}) const = 0;
	/** @brief Number of columns under @p parent. */
	virtual int columnCount(const ItemIndex& parent = {}) const = 0;
	/** @brief True when @p parent has at least one child. */
	virtual bool hasChildren(const ItemIndex& parent = {}) const;
	///@}

	/// @name Data
	///@{
	/** @brief The value of @p index for @p role. */
	virtual ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const = 0;
	/** @brief Writes @p value into @p index; the default refuses. */
	virtual bool setData(const ItemIndex& index, ItemData value, ItemRole role = ItemRole::Edit);
	/** @brief The capabilities of @p index; the default is selectable and enabled. */
	virtual ItemFlags flags(const ItemIndex& index) const;
	/** @brief A header caption for a column or row. */
	virtual std::string headerData(int section, ItemOrientation orientation,
								   ItemRole role = ItemRole::Display) const;
	///@}

protected:
	/** @brief Makes an index owned by this model. */
	ItemIndex createIndex(int row, int column, std::uint64_t internalId = 0) const;
};



/** @brief A flat, one-column model: @ref index() and @ref parent() are already implemented. */
class MH_LOTTE_API AbstractListModel : public AbstractItemModel {
public:
	/** @brief Creates an index in the root list. */
	ItemIndex index(int row, int column, const ItemIndex& parent = {}) const override;
	/** @brief A flat list has no parent below the root. */
	ItemIndex parent(const ItemIndex& child) const override;
	/** @brief One column. */
	int columnCount(const ItemIndex& parent = {}) const override;
};

/**
 * @brief A flat table model with a fixed number of columns.
 *
 * The row count and @ref data() are still the subclass's; this base only supplies the flat index
 * arithmetic and the column count, so a table model is a data source, not another container.
 */
class MH_LOTTE_API AbstractTableModel : public AbstractItemModel {
public:
	/** @brief Creates a table with @p columns columns. */
	explicit AbstractTableModel(int columns = 0) noexcept : tableColumns(std::max(columns, 0)) {}
	/** @brief Creates an index in the root table. */
	ItemIndex index(int row, int column, const ItemIndex& parent = {}) const override;
	/** @brief A flat table has no parent below the root. */
	ItemIndex parent(const ItemIndex& child) const override;
	/** @brief Number of columns, or zero under a valid parent. */
	int columnCount(const ItemIndex& parent = {}) const override;
	/** @brief Replaces the column count. */
	void setColumnCount(int columns) noexcept { tableColumns = std::max(columns, 0); }
	/** @brief The configured column count. */
	int tableColumnCount() const noexcept { return tableColumns; }

private:
	/** @brief Number of columns. */
	int tableColumns = 0;
};

/**
 * @brief The compatibility row source that predates the full model stack.
 *
 * It is now a subclass of @ref AbstractItemModel, so a host that implemented the old
 * `count()`/`text()`/`cells()` seam keeps working, while a new host can derive from
 * @ref AbstractListModel directly. `text()` is the display value of column zero,
 * `cells()` supplies the other columns and the other roles map to icon, height and check state.
 */
class MH_LOTTE_API ItemModel : public AbstractListModel {
public:
	/** @brief Number of rows. */
	virtual int count() const = 0;
	/** @brief One row's text. */
	virtual std::string text(int index) const = 0;
	/** @brief One row's icon; the default is no icon. */
	virtual ListRowIcon icon(int index) const
	{
		(void)index;
		return {};
	}
	/** @brief A row height in pixels; zero or less means the list's fixed pitch. */
	virtual float height(int index) const
	{
		(void)index;
		return 0.0f;
	}
	/** @brief One row's cells for a list view; the default is the row's text as one cell. */
	virtual std::vector<std::string> cells(int index) const { return { text(index) }; }

	/** @brief Number of rows, from @ref count(). */
	int rowCount(const ItemIndex& parent = {}) const override;
	/** @brief One role value, mapped onto the compatibility methods. */
	ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const override;
	/** @brief A column beyond zero is valid, because @ref cells() may answer it. */
	ItemIndex index(int row, int column, const ItemIndex& parent = {}) const override;
};

/** @brief The default list model: a vector of strings owned by the model. */
class MH_LOTTE_API StringItemModel : public ItemModel {
public:
	/** @brief Creates an empty model. */
	StringItemModel() = default;
	/** @brief Creates a model from explicit rows. */
	explicit StringItemModel(std::vector<std::string> rows) : rowTexts(std::move(rows)) {}

	/** @brief Replaces the rows and emits @ref AbstractItemModel::modelReset. */
	void setItems(std::vector<std::string> rows);
	/** @brief The stored rows. */
	const std::vector<std::string>& items() const noexcept { return rowTexts; }

	int count() const override { return int(rowTexts.size()); }
	std::string text(int index) const override
	{
		return index >= 0 && index < int(rowTexts.size()) ? rowTexts[std::size_t(index)]
																: std::string();
	}

private:
	/** @brief Stored rows. */
	std::vector<std::string> rowTexts;
};

/** @brief A compact table model backed by a vector of string cells. */
class MH_LOTTE_API StringTableModel : public AbstractTableModel {
public:
	/** @brief Creates an empty table with @p columns columns. */
	explicit StringTableModel(int columns = 0) : AbstractTableModel(columns) {}
	/** @brief Replaces every row, updates the column count and emits modelReset. */
	void setRows(std::vector<std::vector<std::string>> rows);
	/** @brief The stored rows. */
	const std::vector<std::vector<std::string>>& rows() const noexcept { return tableRows; }
	/** @brief Number of stored rows. */
	int rowCount(const ItemIndex& parent = {}) const override;
	/** @brief One cell's text as display data. */
	ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const override;

private:
	/** @brief Stored rows. */
	std::vector<std::vector<std::string>> tableRows;
};

/** @brief A string node used by @ref Lotte::Gui::StringTreeModel. */
struct MH_LOTTE_API StringTreeNode {
	/** @brief Caption shown on the row. */
	std::string text;
	/** @brief Optional icon shown before the caption. */
	ListRowIcon icon;
	/** @brief Child nodes, in display order. */
	std::vector<std::shared_ptr<StringTreeNode>> children;

	/** @brief Creates a node with a caption. */
	static std::shared_ptr<StringTreeNode> make(std::string caption)
	{
		auto node = std::make_shared<StringTreeNode>();
		node->text = std::move(caption);
		return node;
	}
};

/**
 * @brief A small hierarchical model backed by @ref Lotte::Gui::StringTreeNode values.
 *
 * The model is the bridge between the flat `AbstractItemModel` vocabulary and a tree view: an
 * @ref Lotte::Gui::ItemIndex carries the node id, `parent()` walks back to the node's parent, and
 * `rowCount()` answers a node's children. It is deliberately an ordinary model - no TreeNode is
 * stored here, so the view's adapter is what turns indexes into its own nodes.
 */
class MH_LOTTE_API StringTreeModel : public AbstractItemModel {
public:
	/** @brief Creates an empty tree. */
	StringTreeModel() = default;
	/** @brief Creates a tree from roots. */
	explicit StringTreeModel(std::vector<std::shared_ptr<StringTreeNode>> roots);
	/** @brief Replaces the roots and emits @ref AbstractItemModel::modelReset. */
	void setRoots(std::vector<std::shared_ptr<StringTreeNode>> roots);
	/** @brief The root nodes. */
	const std::vector<std::shared_ptr<StringTreeNode>>& roots() const noexcept { return rootNodes; }

	/** @brief An index into the root list or a node's children. */
	ItemIndex index(int row, int column, const ItemIndex& parent = {}) const override;
	/** @brief The parent index of @p child, or invalid at a root. */
	ItemIndex parent(const ItemIndex& child) const override;
	/** @brief Number of roots, or of a node's children. */
	int rowCount(const ItemIndex& parent = {}) const override;
	/** @brief One column. */
	int columnCount(const ItemIndex& parent = {}) const override;
	/** @brief Caption or icon of @p index. */
	ItemData data(const ItemIndex& index, ItemRole role = ItemRole::Display) const override;

private:
	/** @brief One node's identity and its place in the tree. */
	struct Record {
		std::shared_ptr<StringTreeNode> node;
		std::shared_ptr<StringTreeNode> parent;
		int row = 0;
		std::uint64_t id = 0;
	};
	/** @brief Reassigns ids and parent/row records after the roots changed. */
	void rebuildIndex();
	/** @brief The record named by @p index, or null. */
	const Record* recordFor(const ItemIndex& index) const;
	/** @brief The index of a record; its row comes from the record. */
	ItemIndex indexFor(std::uint64_t id) const;

	/** @brief Root nodes. */
	std::vector<std::shared_ptr<StringTreeNode>> rootNodes;
	/** @brief Id to node record. */
	std::unordered_map<std::uint64_t, Record> records;
	/** @brief Node pointer to stable id; ids are retained across a rebuild. */
	std::unordered_map<const StringTreeNode*, std::uint64_t> nodeIds;
	/** @brief Next id to hand out; monotonic for the model's lifetime. */
	std::uint64_t nextId = 1;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEITEMMODEL_HPP
