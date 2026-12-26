#ifndef LTETHEMERECIPE_HPP
#define LTETHEMERECIPE_HPP
/**
 * @file LteThemeRecipe.hpp
 * @brief The GUI generation recipe: what each themed element is made of.
 *
 * A theme document no longer places an element on an atlas rectangle. It describes a
 * recipe for the element (a shape recipe, a material and optional state variants); the
 * procedural atlas turns the recipe into pixels, and the atlas manifest carries the
 * resulting layout. `defaultGuiThemeRecipe()` is the C++ fallback for every element the
 * GUI renders; a theme JSON overrides individual element entries.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Procedural/LteGuiAtlasParts.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Shape/painting recipe family of one themed element. */
enum class GuiRecipeKind : std::uint8_t {
	Panel, Button, Slot, TitlePlate, Checkbox, SliderTrack, SliderTrackVertical,
	SliderWedgeTrack, SliderWedgeFill, SliderThumb, SliderDetent,
	DialFace, DialTick, DialNeedle, Bar, Radio, Arrow, Triangle,
	ScrollTrack, ScrollThumb, Tab, FrameText, SlotGroup, BorderStrip, GemTile,
	Parchment, WindowCorner, TabWidget, Count
};

/** @brief Material/palette name a recipe asks the painter for. */
enum class GuiRecipeMaterial : std::uint8_t {
	BlueStone, DeepStone, GreyStone, RimStone, Steel, Navy, Void, SlotStone,
	Parchment, Gold, Gem, Count
};

/** @brief One state-specific recipe variant of an element. */
struct GuiRecipeVariant {
	/** @brief State bits this variant requires; zero is the fallback. */
	WidgetState stateMask = 0;
	/** @brief Shape recipe family. */
	GuiRecipeKind kind = GuiRecipeKind::Panel;
	/** @brief Material the recipe asks for. */
	GuiRecipeMaterial material = GuiRecipeMaterial::BlueStone;
	/** @brief Sub-recipe token (idle/hover/pressed, up/down, horizontal/vertical...). */
	std::string variant;
	/** @brief Nine-slice recipe margins; zero means a plain quad. */
	ThemeSlice slice;
	/** @brief Tint multiplied into the generated skin. */
	glm::fvec4 tint = glm::fvec4(1.0f);
};

/** @brief Recipe description of one ThemeElement. */
struct GuiThemeElementRecipe {
	/** @brief State variants; the first zero-mask entry is the fallback. */
	std::vector<GuiRecipeVariant> variants;
	/** @brief Optional layout/decoration hints. */
	ThemeMetrics metrics;
	/** @brief Optional caption styling. */
	std::optional<ThemeTextStyleDefinition> textStyle;
};

/** @brief Complete recipe document: all non-excluded GUI elements plus roles. */
struct GuiThemeRecipe {
	/** @brief Display name. */
	std::string name = "default";
	/** @brief Per-element generation recipes. */
	std::array<std::optional<GuiThemeElementRecipe>, ThemeElementCount> elements;
	/** @brief Per-role text styles. */
	std::array<std::optional<ThemeTextStyleDefinition>, ThemeTextRoleCount> roles;
	/** @brief Optional export-only asset recipes (not ThemeElements). */
	std::vector<std::pair<Procedural::GuiAtlasPart, GuiRecipeVariant>> assets;
};

/** @brief Stable name of a recipe kind. */
MH_LOTTE_API const char* guiRecipeKindName(GuiRecipeKind kind) noexcept;
/** @brief Resolves a recipe kind from its stable name. */
MH_LOTTE_API bool parseGuiRecipeKind(std::string_view name, GuiRecipeKind& kind) noexcept;
/** @brief Stable name of a recipe material. */
MH_LOTTE_API const char* guiRecipeMaterialName(GuiRecipeMaterial material) noexcept;
/** @brief Resolves a recipe material from its stable name. */
MH_LOTTE_API bool parseGuiRecipeMaterial(std::string_view name, GuiRecipeMaterial& material) noexcept;

/**
 * @brief Resolves a recipe variant to the atlas part it generates.
 * @return True and the part on success; false with a readable problem otherwise.
 */
MH_LOTTE_API bool resolveGuiRecipe(const GuiRecipeVariant& recipe, Procedural::GuiAtlasPart& part,
		std::string* problem = nullptr);

/** @brief The C++ default recipe covering every non-excluded ThemeElement. */
MH_LOTTE_API GuiThemeRecipe defaultGuiThemeRecipe();

/**
 * @brief Returns a complete contrasting theme recipe for @p recipe.
 *
 * Provides `CrpgStone` (default), `Parchment`, `TacticalMilitary`, and `SciFiHolo`.
 */
MH_LOTTE_API GuiThemeRecipe guiThemeRecipeFor(ThemeAtlasRecipe recipe);

/**
 * @brief Builds a ready-to-validate @ref Lotte::Gui::ThemeDefinition for one preset recipe.
 *
 * Includes procedural atlas wiring, contrasting text roles, semantic sound cues, and
 * style-class variants (`button.primary`, `button.close`, `button.icon`, `panel.parchment`,
 * `panel.holo`) using multi-layer skins.
 */
MH_LOTTE_API ThemeDefinition makePresetThemeDefinition(ThemeAtlasRecipe recipe,
														std::uint32_t seed = 1337);

/** @brief True when a ThemeElement is intentionally left untextured for now. */
MH_LOTTE_API bool guiThemeElementIsRecipeExcluded(ThemeElement element) noexcept;

/**
 * @brief Overlays @p override onto @p defaults. Elements present in @p override replace
 *        the corresponding default; roles/name follow the same rule.
 */
MH_LOTTE_API GuiThemeRecipe mergeGuiThemeRecipes(const GuiThemeRecipe& defaults,
		const GuiThemeRecipe& overrideRecipe);

/**
 * @brief Materialises a recipe into the runtime ThemeDefinition (part names, slices,
 *        tints and metrics), ready for DefinitionTheme.
 */
MH_LOTTE_API ThemeDefinition materializeGuiThemeRecipe(const GuiThemeRecipe& recipe,
		const std::vector<ThemeAtlasDefinition>& atlases, std::vector<std::string>* problems = nullptr);

} // namespace Gui
} // namespace Lotte

#endif // LTETHEMERECIPE_HPP
