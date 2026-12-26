#ifndef LTEGUILAYOUTFORMAT_HPP
#define LTEGUILAYOUTFORMAT_HPP
/**
 * @file LteGuiLayoutFormat.hpp
 * @brief Declarative `.lgui` control-layout data model, binary/text codecs and widget instantiation.
 *
 * Keeps layout authoring and tooling decoupled from C++ widget construction and from external
 * JSON/YAML parsers (`docs/PROCEDURAL.md` §1, `docs/ASSET_PIPELINE.md` §4–§5):
 *
 * - **Binary codec** (`writeGuiLayoutBinary` / `readGuiLayoutBinary`): big-endian
 *   `Elv::Io::DataStream<Elv::Util::Endian::Big>` over any `Elv::Io::Device`, magic `LGUI`,
 *   version `major = 1, minor = 0`, bounded recursion depth and child counts.
 * - **Text codec** (`writeGuiLayoutText` / `parseGuiLayoutText`): human-editable brace
 *   format with `#`/`//` comments, quoted strings with escapes, and line-numbered diagnostics.
 * - **Instantiation** (`instantiateGuiLayout`): builds a `RootNode` widget tree, indexes
 *   widgets by id, applies properties, and delegates `Custom` (or overridden) entries to a
 *   host `GuiControlFactory`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Control types representable directly inside a `.lgui` layout document. */
enum class GuiControlKind : std::uint8_t {
	Panel,       /**< Generic panel container. */
	Label,       /**< Static text label. */
	Button,      /**< Push button. */
	CheckBox,    /**< Check box control. */
	RadioButton, /**< Radio button control. */
	Slider,      /**< Horizontal or vertical slider. */
	TextInput,   /**< Single- or multi-line text input. */
	TextArea,    /**< Multi-line wrapped scrollable text area. */
	ProgressBar, /**< Progress bar. */
	ComboBox,    /**< Drop-down combo box. */
	ListBox,     /**< List box. */
	GroupBox,    /**< Titled group box container. */
	ScrollArea,  /**< Scrollable clipped container. */
	Tabber,      /**< Tabbed container. */
	WindowFrame, /**< Movable, resizable inner window frame. */
	Custom       /**< Host-instantiated control identified by @ref GuiControlSpec::customType. */
};

/** @brief Stable lower-case snake_case name of @p kind. */
MH_LOTTE_API const char* guiControlKindName(GuiControlKind kind) noexcept;
/**
 * @brief Parses a @ref GuiControlKind name (case-insensitive, underscores/hyphens ignored).
 * @param text Control kind token (for example `"window_frame"` or `"TextArea"`).
 * @param out Receives the parsed enumerator on success.
 * @return `true` when @p text names a known kind.
 */
MH_LOTTE_API bool parseGuiControlKind(std::string_view text, GuiControlKind& out) noexcept;

/** @brief Declarative specification of one GUI widget and its children. */
struct GuiControlSpec {
	/** @brief Optional unique identifier for host lookup. */
	std::string id;
	/** @brief Widget kind. */
	GuiControlKind kind = GuiControlKind::Panel;
	/** @brief Host type name used when @ref kind is @ref GuiControlKind::Custom. */
	std::string customType;
	/** @brief Top-left position in canvas/parent pixels. */
	glm::fvec2 position { 0.0f, 0.0f };
	/** @brief Width and height in pixels. */
	glm::fvec2 size { 100.0f, 28.0f };
	/** @brief Caption, label text or window title. */
	std::string text;
	/** @brief Optional tooltip text key or message. */
	std::string tooltip;
	/** @brief Optional style/theme class identifier. */
	std::string styleClass;
	/** @brief Explicit focus tab index. */
	std::int32_t tabIndex = 0;
	/** @brief Z-order layer index. */
	std::int32_t zIndex = 0;
	/** @brief Initial visibility flag. */
	bool visible = true;
	/** @brief Initial enabled flag. */
	bool enabled = true;
	/** @brief Initial keyboard tab-stop flag. */
	bool tabStop = true;
	/** @brief Control-specific key/value properties (e.g. `wordWrap = "true"`). */
	std::vector<std::pair<std::string, std::string>> properties;
	/** @brief Nested child control specifications. */
	std::vector<GuiControlSpec> children;

	/** @brief Returns the value of property @p key, or empty view when absent. */
	[[nodiscard]] std::string_view property(std::string_view key) const noexcept;
	/** @brief Compares every field. */
	bool operator==(const GuiControlSpec&) const = default;
};

/** @brief Complete versioned `.lgui` control-layout document. */
struct GuiLayoutDocument {
	/** @brief Format major version (currently `1`). */
	std::uint16_t formatMajor = 1;
	/** @brief Format minor version (currently `0`). */
	std::uint16_t formatMinor = 0;
	/** @brief Logical layout name. */
	std::string name;
	/** @brief Reference canvas dimensions in pixels. */
	glm::fvec2 canvasSize { 800.0f, 600.0f };
	/** @brief Top-level control specifications. */
	std::vector<GuiControlSpec> roots;

	/** @brief Compares every field. */
	bool operator==(const GuiLayoutDocument&) const = default;
};

/** @brief Result of parsing a textual `.lgui` layout document. */
struct GuiLayoutParseResult {
	/** @brief True when parsing succeeded with zero errors. */
	bool ok = false;
	/** @brief Parsed layout document. */
	GuiLayoutDocument document;
	/** @brief Line-numbered error messages when @ref ok is false. */
	std::vector<std::string> problems;
};

/** @brief Optional host factory invoked for `Custom` (or overridden) controls. */
using GuiControlFactory = std::function<std::shared_ptr<Widget>(const GuiControlSpec&)>;

/** @brief Live widget tree produced by @ref instantiateGuiLayout(). */
struct InstantiatedGuiLayout {
	/** @brief Owning root node holding all instantiated top-level widgets. */
	std::shared_ptr<RootNode> root;
	/** @brief Map of non-empty control ids to their instantiated widgets. */
	std::unordered_map<std::string, std::shared_ptr<Widget>> byId;
	/** @brief Non-fatal diagnostics (for example ignored extra children on `WindowFrame`). */
	std::vector<std::string> warnings;
};

/**
 * @brief Serializes @p document as a big-endian binary `.lgui` payload.
 * @param device Open writable device.
 * @param document Layout document to serialize.
 * @throws std::runtime_error When @p device is invalid or writing fails.
 */
MH_LOTTE_API void writeGuiLayoutBinary(Elv::Io::Device& device, const GuiLayoutDocument& document);

/**
 * @brief Deserializes a big-endian binary `.lgui` payload.
 * @param device Open readable device.
 * @return Parsed layout document.
 * @throws std::runtime_error On invalid magic, unsupported version, truncated input or bounds violation.
 */
MH_LOTTE_API GuiLayoutDocument readGuiLayoutBinary(Elv::Io::Device& device);

/**
 * @brief Formats @p document as human-readable `.lgui` text.
 * @param document Layout document to format.
 * @return Formatted UTF-8 `.lgui` source text.
 */
MH_LOTTE_API std::string writeGuiLayoutText(const GuiLayoutDocument& document);

/**
 * @brief Parses a textual `.lgui` document.
 * @param text UTF-8 `.lgui` source text.
 * @return Parse result with line-numbered diagnostics on error.
 */
MH_LOTTE_API GuiLayoutParseResult parseGuiLayoutText(std::string_view text);

/**
 * @brief Instantiates a live widget tree from @p document.
 * @param document Layout document to instantiate.
 * @param customFactory Optional factory invoked for `Custom` controls (and checked first if supplied).
 * @return Owning `RootNode`, id lookup map and any non-fatal warnings.
 */
MH_LOTTE_API InstantiatedGuiLayout instantiateGuiLayout(
	const GuiLayoutDocument& document, const GuiControlFactory& customFactory = {});

} // namespace Gui
} // namespace Lotte

#endif // LTEGUILAYOUTFORMAT_HPP
