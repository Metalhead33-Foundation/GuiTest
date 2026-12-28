#ifndef SANDBOX_GUISCENE_HPP
#define SANDBOX_GUISCENE_HPP
/**
 * @file GuiScene.hpp
 * @brief Engine-side GUI objects that a sandbox script creates and drives.
 *
 * The script never touches a `Lotte::Gui` object directly. It asks this scene to
 * make one (`loadTexture()`, `addButton()`), keeps the returned `shared_ptr` in
 * its wrapper object, and reads its state back through accessors. That split is
 * what keeps the JavaScript half disposable: when the scripting runtime
 * is replaced, the widgets, the input routing and the render path stay.
 *
 * Ownership rules:
 *
 * - **Textures** are cached by path and shared. A widget copies the
 *   @ref Lotte::Gui::GuiTextureBinding (a handle pair), so a button never owns a
 *   GPU resource and a texture can outlive the button that used it.
 * - **Widgets** are owned by this scene for as long as it lives, in addition to
 *   whatever the caller holds. Removing a button takes it off the screen but does
 *   not destroy it, which means a script handle can never dangle.
 * - **Lifetime** is tied to the `Lotte::Gfx::ResourceFactory`: textures and their
 *   widgets must be released before the factory's dispatcher and device, so the
 *   scene has to be destroyed first.
 *
 * The scene does not poll the window. `GameSystem` forwards the mouse position and the
 * button transitions; hit testing is this class's job because it owns the widget
 * rectangles.
 */
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Lotte/Gui/Core/LteHudLayout.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LtePopupHost.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <Lotte/Gui/Controls/LteToolTip.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteTween.hpp>
#include <Lotte/Gui/Core/LteUiSound.hpp>
#include <Lotte/Gui/Core/LteTextMeasureCache.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteGuiAtlasParts.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <Lotte/Text/LteTextLayout.hpp>
#include <Lotte/Text/LteTextRenderer.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Sandbox {

/** @brief The four looks a @ref ScriptButton distinguishes. */
enum class ButtonVisual : std::uint8_t {
	Idle,     /**< Enabled, not hovered, not pressed. */
	Hover,    /**< Enabled and hovered. */
	Pressed,  /**< Enabled and held down. */
	Disabled  /**< The `Enabled` state bit is clear. */
};

/** @brief Number of @ref ButtonVisual entries. */
inline constexpr std::size_t ButtonVisualCount = 4;

/**
 * @brief A widget's or label's rectangle in virtual canvas units.
 *
 * The scene keeps every geometry in *canvas* units and derives the real-pixel
 * rectangle through its @ref Lotte::Gui::GuiViewport, so a layout is written once
 * and re-applied whenever the window (or the GUI scale) changes. A script that
 * authors for 800x600 gets the same menu on any window size.
 */
struct CanvasRect {
	/** @brief Top-left corner in canvas units. */
	glm::fvec2 origin = glm::fvec2(0.0f);
	/** @brief Extent in canvas units. */
	glm::fvec2 size = glm::fvec2(0.0f);
};

/**
 * @brief Colours and atlas rectangles a @ref ScriptButton draws with.
 *
 * `colours` is indexed by @ref ButtonVisual and is used as the fill of an
 * untextured button, or as the tint of a textured one. `coordinates` is the
 * per-state table @ref Lotte::Gui::TexturedWidget already consumes, so the
 * widget keeps working if a future texture atlas supplies one rectangle per
 * state combination.
 */
struct ButtonStyle {
	/** @brief Fill/tint per visual state. */
	std::array<glm::fvec4, ButtonVisualCount> colours = {
		glm::fvec4(0.20f, 0.27f, 0.33f, 1.0f),
		glm::fvec4(0.29f, 0.38f, 0.47f, 1.0f),
		glm::fvec4(0.13f, 0.18f, 0.24f, 1.0f),
		glm::fvec4(0.15f, 0.15f, 0.15f, 0.6f)
	};
	/** @brief Atlas rectangle per @ref Lotte::Gui::Widget::stateIndex(). */
	std::array<Lotte::Gui::TextureCoordDuo, Lotte::Gui::WidgetStateCount> coordinates {};
};

/**
 * @brief A decoded PNG mirrored into a Kaldi texture, shared by widgets.
 *
 * The object owns the CPU pixels as well as the GPU handle, so it has to outlive
 * every recorded upload command and every draw that samples it.
 */
class ScriptTexture
{
public:
	/**
	 * @brief Adopts an uploaded surface.
	 * @param texture Owning surface; must be valid.
	 * @param path Virtual path the image was read from, used for caching and logs.
	 */
	ScriptTexture(std::unique_ptr<Lotte::Gfx::WriteableTexture2D> texture, std::string path);

	/** @brief The handle pair a widget binds. */
	const Lotte::Gui::GuiTextureBinding& binding() const noexcept { return bindingInfo; }
	/** @brief Image width in pixels. */
	std::uint32_t width() const noexcept;
	/** @brief Image height in pixels. */
	std::uint32_t height() const noexcept;
	/** @brief Virtual path the image was decoded from. */
	const std::string& path() const noexcept { return sourcePath; }

private:
	/** @brief The owning RGBA8 surface and its GPU handle. */
	std::unique_ptr<Lotte::Gfx::WriteableTexture2D> texture;
	/** @brief The handle pair copied into every widget that uses this image. */
	Lotte::Gui::GuiTextureBinding bindingInfo {};
	/** @brief Where the image came from. */
	std::string sourcePath;
};

/**
 * @brief A push button that reports completed clicks to its listeners.
 *
 * The visual state is the widget's own bitmask: `Enabled` selects between the
 * normal and the disabled look, `InMouseFocus` is hover, and `Clicked` is the
 * held-down state. A click is *completed* when a press and its release both
 * happen inside the rectangle; @ref activated is emitted exactly then, which is
 * the event a script's `onClick` handler corresponds to. Dragging off the button
 * before releasing cancels instead of firing.
 *
 * The button is both textured and coloured on purpose: with a texture it draws a
 * tinted @ref Lotte::Gui::ColouredTexturedQuad, without one a plain
 * @ref Lotte::Gui::ColouredQuad. That lets a script skin a button from a PNG
 * when one is available and still get a visible control when it is not.
 */
class ScriptButton final : public Lotte::Gui::TexturedWidget
{
public:
	/**
	 * @brief Creates a button with a style and an optional texture.
	 * @param binding Texture and sampler to sample; a zero texture means "untextured".
	 * @param style Colours and per-state atlas rectangles.
	 */
	ScriptButton(Lotte::Gui::GuiTextureBinding binding, const ButtonStyle& style);

	/// @name Widget
	///@{
	/**
	 * @brief Applies a press or a release.
	 * @param offset Click position relative to the top-left corner; a press and its
	 *        release only count when this lies inside the rectangle.
	 * @param button Backend mouse-button index; unused.
	 * @param state Zero for a release, non-zero for a press.
	 * @param clicks Click count of the event; unused.
	 * @return Always true: a button consumes the event.
	 */
	bool onClick(const glm::fvec2& offset, std::uint8_t button,
				 std::uint8_t state, std::uint8_t clicks) override;
	/**
	 * @brief Draws the current state's quad, if the widget is visible.
	 * @param renderer Renderer to submit the quad to.
	 *
	 * When a theme element is set (@ref setThemeElement) and the theme resolves a skin
	 * for the current state, that skin's rectangle, tint and texture win. Otherwise the
	 * widget falls back to its own style, which keeps an unthemed sandbox working.
	 */
	void render(Lotte::Gui::GuiRenderer& renderer) override;
	///@}

	/**
	 * @brief Draws this button through a theme element instead of its own style.
	 * @param theme Theme to query; null restores the self-contained look.
	 * @param element Element whose skins describe the button (normally `Button`).
	 */
	void setThemeElement(const Lotte::Gui::Theme* theme, Lotte::Gui::ThemeElement element) noexcept;
	/** @brief The theme this button draws through, or null. */
	const Lotte::Gui::Theme* themedBy() const noexcept { return themedTheme; }

	/**
	 * @brief Sets or clears the hover bit.
	 * @param hovered True when the pointer is over the button.
	 */
	void setHovered(bool hovered);
	/** @brief True while the primary button is held on this widget. */
	bool pressed() const noexcept;
	/** @brief The colours and atlas rectangles this button draws with. */
	const ButtonStyle& buttonStyle() const noexcept { return style; }
	/**
	 * @brief Replaces the style of a live button.
	 * @param newStyle Colours and per-state atlas rectangles to adopt.
	 */
	void setButtonStyle(const ButtonStyle& newStyle);

	/** @brief Emitted when a press and its release both landed inside the button. */
	Elv::Util::Signal<> activated;

private:
	/** @brief The colour or tint that matches the current state bitmask. */
	glm::fvec4 currentTint() const noexcept;

	/** @brief Colours and atlas rectangles. */
	ButtonStyle style;
	/** @brief True between a press inside the rectangle and its release. */
	bool pressInside = false;
	/** @brief Theme this button draws through; null keeps @ref style. */
	const Lotte::Gui::Theme* themedTheme = nullptr;
	/** @brief Element whose skins the theme is asked for. */
	Lotte::Gui::ThemeElement themedElement = Lotte::Gui::ThemeElement::Button;
};

/**
 * @brief Horizontal placement of a label's text inside its box.
 */
enum class LabelAlign : std::uint8_t {
	Left,   /**< Text starts at the box's left edge. */
	Centre, /**< Text is centred horizontally. */
	Right   /**< Text ends at the box's right edge. */
};

/**
 * @brief A text block the script owns and the text pass draws.
 *
 * Labels are deliberately *not* `Lotte::Gui::Widget`s: a widget draws through
 * @ref Lotte::Gui::GuiRenderer, while text goes through the SDF pipeline of
 * @ref Lotte::Text::TextRenderer. Keeping them apart means the widget layer needs no
 * font knowledge and the text layer needs no widget knowledge; the scene owns both
 * lists and draws them in order.
 *
 * A label stores its source text, its attributes and a box; the *layout* is produced
 * by the application (which owns the fonts) through
 * @ref GuiScene::setLabelLayoutService(), and this class only signals when it has to
 * be redone via @ref dirty().
 */
class ScriptLabel
{
public:
	/**
	 * @brief Creates a label.
	 * @param text UTF-8 source text.
	 * @param attributes Styling the text is laid out with.
	 */
	ScriptLabel(std::string text, Lotte::Text::TextAttributes attributes);

	/** @brief Replaces the source text and requests a new layout. */
	void setText(std::string newText);
	/** @brief The source text. */
	const std::string& text() const noexcept { return source; }
	/** @brief Replaces the styling and requests a new layout. */
	void setAttributes(const Lotte::Text::TextAttributes& newAttributes);
	/** @brief The styling the text is laid out with. */
	const Lotte::Text::TextAttributes& attributes() const noexcept { return style; }

	/**
	 * @brief Replaces the box the text is centred in.
	 * @param newTopLeft Top-left corner in window pixels.
	 * @param newBottomRight Bottom-right corner in window pixels.
	 */
	void setBox(const glm::fvec2& newTopLeft, const glm::fvec2& newBottomRight);
	/** @brief Top-left corner of the box. */
	const glm::fvec2& topLeft() const noexcept { return boxTopLeft; }
	/** @brief Bottom-right corner of the box. */
	const glm::fvec2& bottomRight() const noexcept { return boxBottomRight; }
	/** @brief Size of the box. */
	glm::fvec2 size() const noexcept { return boxBottomRight - boxTopLeft; }
	/** @brief Replaces the horizontal alignment and requests a new layout. */
	void setAlign(LabelAlign newAlign) noexcept;
	/** @brief Horizontal alignment inside the box. */
	LabelAlign align() const noexcept { return alignment; }
	/** @brief Enables or disables drawing. */
	void setHidden(bool newHidden) noexcept { hiddenFlag = newHidden; }
	/** @brief True when the label is not drawn. */
	bool hidden() const noexcept { return hiddenFlag; }
	/** @brief Global scale applied on top of the attribute size; requests a new layout. */
	void setScale(float newScale) noexcept;
	/** @brief Global scale applied on top of the attribute size. */
	float scale() const noexcept { return layoutScale; }
	/**
	 * @brief Sets the real-pixels-per-canvas-unit factor the scene's viewport asks for.
	 *
	 * Kept apart from @ref setScale() so a script's own multiplier and the resolution
	 * scale do not overwrite each other: the layout service multiplies the two.
	 */
	void setPixelScale(float newScale) noexcept;
	/** @brief Real pixels per canvas unit, as applied to the font size. */
	float pixelScale() const noexcept { return resolutionScale; }
	/** @brief Sets the render layer key used for z-interleaved quad/text ordering. */
	void setZIndex(std::int32_t value) noexcept { layerIndex = value; }
	/** @brief Render layer key used for z-interleaved quad/text ordering. */
	std::int32_t zIndex() const noexcept { return layerIndex; }
	/** @brief Sets an optional scissor rectangle in top-left window pixels. */
	void setClipRect(std::optional<Lotte::Gfx::PixelRect> value) noexcept { clip = value; }
	/** @brief Optional scissor rectangle in top-left window pixels. */
	const std::optional<Lotte::Gfx::PixelRect>& clipRect() const noexcept { return clip; }

	/** @brief True when the layout has to be recomputed before drawing. */
	bool dirty() const noexcept { return needsLayout; }
	/** @brief Requests a new layout. */
	void invalidate() noexcept { needsLayout = true; }
	/** @brief Adopts a freshly computed layout and clears @ref dirty(). */
	void setLayout(Lotte::Text::TextLayout&& newLayout);
	/** @brief The laid-out glyphs, in window pixels. */
	const Lotte::Text::TextLayout& layout() const noexcept { return placed; }

private:
	/** @brief UTF-8 source text. */
	std::string source;
	/** @brief Styling the text is laid out with. */
	Lotte::Text::TextAttributes style;
	/** @brief Layout result, positioned in window pixels. */
	Lotte::Text::TextLayout placed;
	/** @brief Top-left corner of the box the text is centred in. */
	glm::fvec2 boxTopLeft = glm::fvec2(0.0f);
	/** @brief Bottom-right corner of the box the text is centred in. */
	glm::fvec2 boxBottomRight = glm::fvec2(0.0f);
	/** @brief Horizontal alignment inside the box. */
	LabelAlign alignment = LabelAlign::Centre;
	/** @brief Global scale on top of the attribute size. */
	float layoutScale = 1.0f;
	/** @brief Real pixels per canvas unit, from the scene's viewport. */
	float resolutionScale = 1.0f;
	/** @brief True when @ref placed is stale. */
	bool needsLayout = true;
	/** @brief True when the label is not drawn. */
	bool hiddenFlag = false;
	/** @brief Render layer key for z-interleaved text emission. */
	std::int32_t layerIndex = 0;
	/** @brief Optional scissor rectangle captured from the owning control. */
	std::optional<Lotte::Gfx::PixelRect> clip;
};

/**
 * @brief Ownership root, hit tester and renderer of the script-created widgets.
 *
 * See the file comment for the ownership rules. The class is deliberately not a
 * `Lotte::Gui::Widget`: it is a scene, not a drawable node.
 */
class GuiScene
{
public:
	/** @brief Shared ownership of a decoded texture. */
	using TexturePtr = std::shared_ptr<ScriptTexture>;
	/** @brief Shared ownership of a scripted button. */
	using ButtonPtr = std::shared_ptr<ScriptButton>;
	/** @brief Shared ownership of a slider. */
	using SliderPtr = std::shared_ptr<Lotte::Gui::Slider>;
	/** @brief Shared ownership of a text label. */
	using LabelPtr = std::shared_ptr<ScriptLabel>;
	/**
	 * @brief Produces a label's layout.
	 *
	 * The application supplies this because it owns the font repository; the scene
	 * only knows *when* a layout is needed and where the result goes (see
	 * @ref relayoutLabels()). The callable lays the label's text out at the origin,
	 * measured from its own baseline; placement inside the box is the scene's job.
	 */
	using LabelLayoutFunction = std::function<Lotte::Text::TextLayout(const ScriptLabel&)>;

	/**
	 * @brief Creates an empty scene.
	 * @param factory Factory that records the texture create/destroy commands.
	 */
	explicit GuiScene(Lotte::Gfx::ResourceFactory& factory);

	/**
	 * @brief Decodes a PNG and caches the resulting texture by path.
	 * @param io Filesystem the image is read from.
	 * @param path Virtual path of the image.
	 * @return The cached or freshly decoded texture; never null.
	 * @throws std::runtime_error When the file cannot be opened or decoded.
	 */
	TexturePtr loadTexture(Elv::Io::System& io, const std::string& path);

	/**
	 * @brief Uploads an already decoded image and publishes it under a theme alias.
	 * @param alias Theme alias the resolver answers to.
	 * @param image Tightly packed RGBA8 pixels.
	 * @param manifest Optional atlas manifest, copied; lets part-based skins resolve.
	 * @return True when the image had pixels and a texture was created.
	 */
	bool addAtlas(const std::string& alias, const Lotte::Gfx::Rgba8Image& image,
				  const Lotte::Procedural::GuiAtlas* manifest = nullptr);

	/**
	 * @brief Resolves a theme atlas alias to its handles, size and manifest.
	 * @param alias Alias to look up.
	 * @return The binding, or `std::nullopt` when this scene has no such atlas.
	 */
	std::optional<Lotte::Gui::ThemeAtlasBinding> resolveAtlas(std::string_view alias) const;

	/**
	 * @brief Tiles one of the scene's theme atlases behind every widget.
	 * @param alias Theme atlas alias (for example `BACKGROUND`), or empty to disable.
	 *
	 * The menu uses this for the theme's stone tile. The background is painted only while the
	 * interface is drawn and is suppressed under a modal loading overlay, so it never appears
	 * over the 3D scene.
	 */
	void setBackgroundAtlas(std::string alias);
	/** @brief Alias of the background atlas, or empty when none is set. */
	const std::string& backgroundAtlas() const noexcept { return backgroundAtlas_; }

	/**
	 * @brief Selects the theme new and existing widgets are drawn through.
	 * @param theme Theme to adopt; null clears it. The caller keeps ownership.
	 */
	void setTheme(const Lotte::Gui::Theme* theme) noexcept;
	/** @brief The active theme, or null. */
	const Lotte::Gui::Theme* theme() const noexcept { return activeTheme; }

	/**
	 * @brief Replaces the canvas-to-window mapping every rectangle is derived from.
	 * @param viewport Viewport to adopt; null restores a 1:1 mapping. Shared ownership:
	 *        the script and the application may keep the same object and mutate it.
	 */
	void setViewport(std::shared_ptr<Lotte::Gui::GuiViewport> viewport);
	/** @brief The viewport in force; never null. */
	const std::shared_ptr<Lotte::Gui::GuiViewport>& viewport() const noexcept { return canvasViewport; }
	/**
	 * @brief The surface drop-downs and menus draw on.
	 *
	 * There is exactly one, it lives in this scene's tree above every other widget, and a control
	 * that needs a popup asks for it instead of growing a window of its own.
	 */
	Lotte::Gui::PopupHost& popups() noexcept { return *popupWidget; }
	/**
	 * @brief The scene's focus chain.
	 *
	 * One router per scene, because focus is a property of the form: Tab order, the focused widget and
	 * the focus ring all live here rather than in each control.
	 */
	Lotte::Gui::FocusRouter& focus() noexcept { return focusRouter; }
	/** @brief The render tree's root, for a caller that wants to walk it (`--headless`). */
	const Lotte::Gui::RootNode& rootNode() const noexcept { return root; }
	/** @brief One painted caption, as the text pass drew it. */
	struct PaintedTextInfo {
		/** @brief The text, UTF-8. */
		std::string text;
		/** @brief Top-left corner in window pixels. */
		glm::fvec2 topLeft = glm::fvec2(0.0f);
		/** @brief Bottom-right corner in window pixels. */
		glm::fvec2 bottomRight = glm::fvec2(0.0f);
		/** @brief Bytes the control asked to be painted as selected; empty when none. */
		Lotte::Gui::TextRange selection {};
	};
	/**
	 * @brief The text blocks the *last* frame painted.
	 *
	 * Widget captions are not widgets in this scene - they are text blocks handed to the painter -
	 * so a state dump that only walked the tree would say nothing about what is written on the
	 * screen. This is that missing half.
	 */
	const std::vector<PaintedTextInfo>& lastTexts() const noexcept { return paintedLastFrame; }
	/**
	 * @brief Adopts a new framebuffer size and re-applies every rectangle.
	 * @param pixels Real window size, as the renderer reports it.
	 */
	void setResolution(glm::fvec2 pixels);
	/**
	 * @brief Adopts the display and text scale the window is under and re-applies every label.
	 * @param scale Device and text factors, normally mapped from `Sph::WindowScale`.
	 *
	 * The canvas mapping does not move (see `Lotte::Gui::GuiViewport::setDisplayScale`); the
	 * labels are re-applied because the text factor changes the font scale they lay out with.
	 */
	void setDisplayScale(const Lotte::Gui::DpiScale& scale);

	/**
	 * @brief Stores a widget's rectangle in canvas units and applies it to the widget.
	 * @param widget Widget to place; it stays owned by the scene.
	 * @param rect Rectangle in canvas units.
	 */
	void setCanvasRect(Lotte::Gui::Widget& widget, const CanvasRect& rect);
	/** @brief The canvas rectangle of a widget, or a zero rectangle when unknown. */
	CanvasRect canvasRect(const Lotte::Gui::Widget& widget) const;
	/**
	 * @brief Stores a label's box in canvas units and applies it to the label.
	 * @param label Label to place.
	 * @param rect Box in canvas units; the text is centred in it.
	 */
	void setCanvasRect(ScriptLabel& label, const CanvasRect& rect);
	/** @brief The canvas box of a label, or a zero rectangle when unknown. */
	CanvasRect canvasRect(const ScriptLabel& label) const;
	/** @brief Sets the overscan safe area applied to HUD edge-anchored placements. */
	void setHudSafeArea(const Lotte::Gui::SafeAreaInsets& insets);
	/** @brief Current overscan safe area for HUD placements. */
	const Lotte::Gui::SafeAreaInsets& hudSafeArea() const noexcept { return hudSafeArea_; }
	/**
	 * @brief Anchors a widget to the full viewport edges instead of the centered canvas.
	 * @param widget Widget to place; clears any prior @ref setCanvasRect() entry for it.
	 * @param placement Edge anchor, size, offset, margins, and flags.
	 */
	void setHudPlacement(Lotte::Gui::Widget& widget, const Lotte::Gui::HudPlacement& placement);
	/** @brief Removes any HUD placement registered for @p widget. */
	void clearHudPlacement(Lotte::Gui::Widget& widget);
	/** @brief Returns the HUD placement registered for @p widget, if any. */
	std::optional<Lotte::Gui::HudPlacement> hudPlacement(const Lotte::Gui::Widget& widget) const;
	/**
	 * @brief Anchors a label to the full viewport edges instead of the centered canvas.
	 * @param label Label to place; clears any prior @ref setCanvasRect() entry for it.
	 * @param placement Edge anchor, size, offset, margins, and flags.
	 */
	void setHudPlacement(ScriptLabel& label, const Lotte::Gui::HudPlacement& placement);
	/** @brief Removes any HUD placement registered for @p label. */
	void clearHudPlacement(ScriptLabel& label);
	/**
	 * @brief Re-derives every pixel rectangle and font scale from the canvas rectangles.
	 *
	 * Called by @ref setViewport(), @ref setResolution() and @ref setCanvasRect(); a
	 * caller that mutated the shared viewport directly can call it to catch up.
	 */
	void applyViewport();

	/**
	 * @brief Registers a button so it is drawn and receives input.
	 * @param button Widget to add; null is ignored.
	 */
	void addButton(ButtonPtr button);
	/**
	 * @brief Registers a slider so it is drawn and receives input.
	 * @param slider Widget to add; null is ignored.
	 */
	void addSlider(SliderPtr slider);
	/**
	 * @brief Registers any control so it is drawn, hit-tested and updated.
	 * @param widget Widget to add; null is ignored.
	 *
	 * The generic form of @ref addButton and @ref addSlider : a Lotte control (`Label`,
	 * `Button`, `TextInput`, `SpinBox`, ...) is a `Renderable` like the sandbox's own
	 * widgets, so the render list, the pointer routing and the keep-alive list need no
	 * per-class entry.
	 */
	void addWidget(std::shared_ptr<Lotte::Gui::Widget> widget);
	/**
	 * @brief Re-applies the scene's services to a widget subtree.
	 *
	 * A composite that replaces its child array calls this so the new text fields get the
	 * measurer/painter and the pop-up host, exactly as if they had entered through `addWidget`.
	 */
	void refreshWidgetServices(Lotte::Gui::Widget& widget);

	/// @name Text painted by Lotte controls
	///@{
	/**
	 * @brief Queues a text block a control painted during this frame's render.
	 * @param block The block the control handed its `TextPainter`.
	 * @param clip Optional scissor rectangle active when the block was painted.
	 *
	 * Text is laid out and uploaded by the text pass, which happens *before* the frame
	 * opens (glyph atlases cannot be created inside a render pass). The blocks collected
	 * here are therefore drawn by the next frame's text pass, which is invisible for a
	 * static caption and costs one frame for a caret.
	 */
	void drawTextBlock(const Lotte::Gui::TextBlock& block,
					   std::optional<Lotte::Gfx::PixelRect> clip = std::nullopt);
	/**
	 * @brief The painter to install on a control's label or text field.
	 * @return A callback that routes the block into @ref drawTextBlock.
	 *
	 * The callback also draws the block's selection plate before the glyphs: the host is the only
	 * thing that knows where a byte offset lands, so the plate belongs to the painter and not to
	 * the control.
	 */
	Lotte::Gui::TextPainter textPainter();
	/**
	 * @brief Installs the host's text measurer for the controls that need one.
	 * @param value Callable that measures a line in window pixels; empty disables both uses.
	 *
	 * Two things ask it: a text field maps a pointer press to a caret through it, and this scene
	 * turns a selection's byte range into a highlight plate with it. Both use the same attributes
	 * the painter draws with, so one callback serves both and neither invents a character width.
	 * Already-created fields are updated, and every later one is handed the measurer when it is
	 * added.
	 */
	void setTextMeasurer(Lotte::Gui::TextMeasurer value);
	/** @brief The measurer in force, empty when the scene cannot measure text. */
	const Lotte::Gui::TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/**
	 * @brief Rebuilds the transient labels from the blocks painted last frame.
	 *
	 * Called by the application before @ref prepareText, so the layout service and the
	 * glyph preparation see them in the same pass as the script-owned labels.
	 */
	void beginTextFrame();
	///@}

	/// @name Keyboard
	///@{
	/** @brief The text field that currently owns the keyboard, or null. */
	[[nodiscard]] Lotte::Gui::TextInput* focusedTextInput() const;
	/**
	 * @brief Routes a key to the focused text field.
	 * @param event Backend-neutral key event.
	 * @return True when a field consumed it; false when the application should handle it.
	 */
	bool handleKeyEvent(const Lotte::Gui::KeyEvent& event);
	/**
	 * @brief Routes typed text to the focused text field.
	 * @param text UTF-8 text from the backend's text event.
	 * @return True when a field consumed it.
	 */
	bool handleTextInput(std::string_view text);
	/** @brief Advances per-control animation: a text field's caret blink, tweens and sound cooldowns. */
	void update(float deltaSeconds);
	/** @brief Continuous property tween and spring scheduler owned by this scene. */
	Lotte::Gui::TweenManager& tweens() noexcept { return tweenManager; }
	/** @brief Const accessor to the tween scheduler. */
	const Lotte::Gui::TweenManager& tweens() const noexcept { return tweenManager; }
	/** @brief Theme-driven UI sound cue router owned by this scene. */
	Lotte::Gui::UiSoundRouter& sounds() noexcept { return soundRouter; }
	/** @brief Const accessor to the UI sound router. */
	const Lotte::Gui::UiSoundRouter& sounds() const noexcept { return soundRouter; }
	///@}
	/**
	 * @brief Registers a label so it is laid out and drawn.
	 * @param label Label to add; null is ignored.
	 */
	void addLabel(LabelPtr label);
	/**
	 * @brief Takes a widget off the screen without destroying it.
	 * @param widget Widget to detach.
	 * @return True when the widget was on screen.
	 */
	bool removeWidget(const Lotte::Gui::Widget* widget);
	/**
	 * @brief Takes a label off the screen without destroying it.
	 * @param label Label to detach.
	 * @return True when the label was on screen.
	 */
	bool removeLabel(const ScriptLabel* label);
	/** @brief Takes every widget and label off the screen. */
	void clear();
	/**
	 * @brief Makes one widget the only interactive/painted page while a modal cover is up.
	 * @param overlay The cover widget, or the previously active overlay to release.
	 * @param active True to hide every other registered widget and label; false to restore the
	 *        exact hidden state that was captured.
	 *
	 * A loading screen paints a backdrop, but text is a second pass: without hiding the page's
	 * widgets and script labels, their captions would still be submitted over the cover. This is
	 * the document-level equivalent of a modal pop-up, expressed once here rather than in every
	 * caller.
	 */
	void setLoadingOverlay(Lotte::Gui::Widget* overlay, bool active);

	/**
	 * @brief Installs the layout producer for labels.
	 * @param service Callable that lays one label out, or an empty function to disable it.
	 */
	void setLabelLayoutService(LabelLayoutFunction service);
	/**
	 * @brief Lays out every label whose text, styling or box changed.
	 *
	 * Called once per frame by the application, before @ref prepareText().
	 */
	void relayoutLabels();
	/**
	 * @brief Ensures the glyphs of every label exist in the text renderer's atlases.
	 * @param renderer Text renderer to prepare through.
	 * @return True when new glyphs or atlas pages were recorded and have to be submitted
	 *         before the frame opens.
	 */
	bool prepareText(Lotte::Text::TextRenderer& renderer);
	/**
	 * @brief Queues every visible label into a text renderer.
	 * @param renderer Text renderer to submit through; its `flush()` stays the caller's.
	 */
	void renderText(Lotte::Text::TextRenderer& renderer);

	/**
	 * @brief Updates the hover state of every on-screen button.
	 * @param position Pointer position in window pixels.
	 */
	void setMousePosition(glm::fvec2 position);
	/**
	 * @brief Delivers a wheel notch to the widget under the pointer.
	 * @param notches Positive when the wheel turns away from the user.
	 * @param position Pointer position in window pixels.
	 */
	void setWheel(float notches, glm::fvec2 position);
	/**
	 * @brief Delivers a mouse-button transition to the button under the pointer.
	 * @param position Pointer position in window pixels.
	 * @param button Backend mouse-button index.
	 * @param down True for a press, false for a release.
	 * @param clicks Click count of the event.
	 * @param modifiers Key modifiers held at the time; Shift and Control mean something to a list.
	 */
	void setMouseButton(glm::fvec2 position, std::uint8_t button, bool down, std::uint8_t clicks,
						Lotte::Gui::KeyModifiers modifiers = 0);

	/**
	 * @brief Draws every on-screen widget in accumulated z-index order.
	 * @param renderer Renderer to submit the quads to.
	 */
	void render(Lotte::Gui::GuiRenderer& renderer);
	/**
	 * @brief Draws widgets and, when @p textRenderer is non-null, interleaves text per z-layer.
	 * @param renderer Renderer to submit the quads to.
	 * @param textRenderer Optional text renderer already begun for this frame.
	 */
	void render(Lotte::Gui::GuiRenderer& renderer, Lotte::Text::TextRenderer* textRenderer);
	/** @brief Last known pointer position in window pixels. */
	/** @brief The pointer shape of the widget under the pointer. */
	Lotte::Gui::PointerCursor hoveredPointerCursor() const noexcept { return hoverCursor; }
	const glm::fvec2& mousePosition() const noexcept { return mouse; }
	/** @brief Number of widgets currently on screen. */
	std::size_t visibleButtonCount() const noexcept { return root.childCount(); }
	/** @brief Number of widgets ever created by this scene. */
	std::size_t buttonCount() const noexcept { return buttons.size(); }
	/** @brief Number of labels this scene owns. */
	std::size_t labelCount() const noexcept { return labels.size(); }

private:
	/** @brief One uploaded theme atlas: its texture, size and optional manifest. */
	struct AtlasEntry {
		/** @brief Owning surface; records its destroy command through the factory. */
		std::unique_ptr<Lotte::Gfx::WriteableTexture2D> texture;
		/** @brief Atlas size in pixels, for the pixel-rect to UV conversion. */
		glm::fvec2 pixelSize = glm::fvec2(0.0f);
		/** @brief Manifest of a generated atlas, or null for a file atlas. */
		std::shared_ptr<const Lotte::Procedural::GuiAtlas> manifest;
	};

	/**
	 * @brief Applies one canvas rectangle to a widget as real pixels.
	 * @param widget Widget to place.
	 * @param rect Rectangle in canvas units.
	 */
	void applyWidgetRect(Lotte::Gui::Widget& widget, const CanvasRect& rect) const;
	/**
	 * @brief Applies one canvas box and the font scale to a label.
	 * @param label Label to place.
	 * @param rect Box in canvas units.
	 */
	void applyLabelRect(ScriptLabel& label, const CanvasRect& rect) const;
	/**
	 * @brief Forgets the placement of a label that is leaving the scene.
	 * @param label Label whose canvas box is no longer tracked.
	 */
	void forgetLabelPlacement(const ScriptLabel* label);

	/** @brief Factory used for every texture this scene creates. */
	Lotte::Gfx::ResourceFactory& factory;
	/** @brief On-screen widgets; the render list and hit testing walk these. */
	Lotte::Gui::RootNode root;
	/** @brief The surface content that has to escape its owner draws on (see `popups()`). */
	std::shared_ptr<Lotte::Gui::PopupHost> popupWidget;
	/** @brief The one tooltip, above the pop-up host and never modal. */
	std::shared_ptr<Lotte::Gui::ToolTip> toolTipWidget;
	/** @brief Who has the keyboard and in what order Tab visits them. */
	Lotte::Gui::FocusRouter focusRouter;
	/** @brief Continuous property tween and spring scheduler. */
	Lotte::Gui::TweenManager tweenManager;
	/** @brief Semantic UI audio event router. */
	Lotte::Gui::UiSoundRouter soundRouter;
	/** @brief Rebuilds the router's roots from the registered widgets. */
	void syncFocusRoots();
	/** @brief Re-applies viewport/DPI-scaled pixel metrics to registered controls and tooltip. */
	void applyScaledStyles();
	/** @brief Captures unscaled base styles for a widget subtree on first sight. */
	void captureBaseStyles(Lotte::Gui::Renderable& node);
	/** @brief Renders visible labels and transient labels in `(afterLayer, upToLayer]`. */
	void emitTextLayers(Lotte::Text::TextRenderer& textRenderer,
						std::int32_t afterLayer, std::int32_t upToLayer, bool includeLower);
	/** @brief Every widget this scene created, including detached ones. */
	std::vector<std::shared_ptr<Lotte::Gui::Widget>> buttons;
	/** @brief Active loading cover, or null. */
	Lotte::Gui::Widget* loadingOverlay = nullptr;
	/** @brief Widgets hidden by @ref setLoadingOverlay and their previous state. */
	std::vector<std::pair<std::shared_ptr<Lotte::Gui::Widget>, bool>> loadingHiddenWidgets;
	/** @brief Labels hidden by @ref setLoadingOverlay and their previous state. */
	std::vector<std::pair<LabelPtr, bool>> loadingHiddenLabels;
	/** @brief Every label this scene owns. */
	std::vector<LabelPtr> labels;
	/** @brief Lays a label out; supplied by the application, may be empty. */
	LabelLayoutFunction labelLayoutService;
	/** @brief Texture cache keyed by virtual path. */
	std::unordered_map<std::string, TexturePtr> textures;
	/** @brief Uploaded theme atlases keyed by their theme alias. */
	std::map<std::string, AtlasEntry> atlases;
	/** @brief Theme widgets are drawn through, or null. */
	const Lotte::Gui::Theme* activeTheme = nullptr;
	/** @brief Theme atlas alias tiled behind the page, or empty for a flat background. */
	std::string backgroundAtlas_;
	/** @brief Canvas-to-window mapping; never null. */
	std::shared_ptr<Lotte::Gui::GuiViewport> canvasViewport;
	/** @brief A widget and the canvas rectangle it was placed with. */
	struct WidgetPlacement {
		/** @brief The placed widget; the scene's keep-alive list owns it. */
		Lotte::Gui::Widget* widget = nullptr;
		/** @brief Rectangle in canvas units. */
		CanvasRect rect {};
	};
	/** @brief A label and the canvas box it was placed with. */
	struct LabelPlacement {
		/** @brief The placed label; @ref labels owns it. */
		ScriptLabel* label = nullptr;
		/** @brief Box in canvas units. */
		CanvasRect rect {};
	};
	/** @brief A widget anchored relative to the full viewport via @ref Lotte::Gui::HudPlacement. */
	struct HudWidgetPlacement {
		/** @brief The placed widget; owned by the scene's keep-alive list. */
		Lotte::Gui::Widget* widget = nullptr;
		/** @brief Viewport-relative placement rule. */
		Lotte::Gui::HudPlacement placement {};
	};
	/** @brief A label anchored relative to the full viewport via @ref Lotte::Gui::HudPlacement. */
	struct HudLabelPlacement {
		/** @brief The placed label; @ref labels owns it. */
		ScriptLabel* label = nullptr;
		/** @brief Viewport-relative placement rule. */
		Lotte::Gui::HudPlacement placement {};
	};

	/** @brief Every widget the scene placed, with its canvas rectangle. */
	std::vector<WidgetPlacement> widgetPlacements;
	/** @brief Every label the scene placed, with its canvas box. */
	std::vector<LabelPlacement> labelPlacements;
	/** @brief Every widget anchored directly to the viewport edges. */
	std::vector<HudWidgetPlacement> hudWidgetPlacements;
	/** @brief Every label anchored directly to the viewport edges. */
	std::vector<HudLabelPlacement> hudLabelPlacements;
	/** @brief Overscan safe-area insets applied to HUD edge anchors. */
	Lotte::Gui::SafeAreaInsets hudSafeArea_ {};
	/** @brief Last known pointer position in window pixels. */
	glm::fvec2 mouse = glm::fvec2(0.0f);
	/** @brief Pointer shape of the deepest widget under the mouse. */
	Lotte::Gui::PointerCursor hoverCursor = Lotte::Gui::PointerCursor::Arrow;

	/** @brief One text block a control painted during a frame. */
	struct PaintedText {
		/** @brief The text, UTF-8. */
		std::string text;
		/** @brief Styling the control asked for. */
		Lotte::Text::TextAttributes attributes;
		/** @brief Top-left corner in window pixels. */
		glm::fvec2 topLeft = glm::fvec2(0.0f);
		/** @brief Bottom-right corner in window pixels. */
		glm::fvec2 bottomRight = glm::fvec2(0.0f);
		/** @brief Horizontal placement inside the box. */
		LabelAlign align = LabelAlign::Left;
		/** @brief Bytes the control asked to be painted as selected. */
		Lotte::Gui::TextRange selection {};
		/** @brief Plate colour of @ref selection. */
		glm::fvec4 selectionColour = glm::fvec4(0.0f);
		/** @brief Render layer captured when the owning control painted this block. */
		std::int32_t layerOrder = 0;
		/** @brief Optional scissor rectangle active when the block was painted. */
		std::optional<Lotte::Gfx::PixelRect> clip;
	};

	/**
	 * @brief Draws the plate of a block's selected range with the measurer.
	 * @param block Block a control just handed the painter.
	 * @param renderer Renderer the control is drawing through; the frame is open.
	 *
	 * The plate is submitted immediately, before the block's text is queued, so it sits above the
	 * control's own frame and below its glyphs - the same order a text renderer would produce if
	 * it painted the selection itself.
	 */
	void paintSelection(const Lotte::Gui::TextBlock& block, Lotte::Gui::GuiRenderer& renderer);

	/** @brief Cache in front of @ref measurer; declared first so it outlives the callback. */
	std::unique_ptr<Lotte::Gui::TextMeasureCache> measureCache;
	/** @brief Measures text for caret hit testing and for a selection plate; may be empty. */
	Lotte::Gui::TextMeasurer measurer;

	/**
	 * @brief Visits the script-owned labels and the transient ones built from painted blocks.
	 * @param visit Callable taking each label.
	 */
	void forEachLabel(const std::function<void(const LabelPtr&)>& visit) const;

	/** @brief Layer order currently being rendered while collecting @ref paintedText. */
	std::int32_t currentRenderLayer = 0;
	/** @brief Unscaled baseline tooltip style scaled by viewport/DPI in @ref applyScaledStyles. */
	Lotte::Gui::ToolTipStyle baseToolTipStyle {};
	/** @brief Unscaled baseline styles captured per widget instance. */
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::ListBoxStyle> baseListBoxStyles;
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::ComboBoxStyle> baseComboBoxStyles;
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::TextInputStyle> baseTextInputStyles;
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::DialStyle> baseDialStyles;
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::MenuBarStyle> baseMenuBarStyles;
	std::unordered_map<const Lotte::Gui::Menu*, Lotte::Gui::MenuStyle> baseMenuStyles;
	std::unordered_map<const Lotte::Gui::Widget*, Lotte::Gui::SplitterStyle> baseSplitterStyles;
	/** @brief Blocks painted during the frame that is currently being rendered. */
	std::vector<PaintedText> paintedText;
	/** @brief What the last completed frame painted, kept for the headless state dump. */
	std::vector<PaintedTextInfo> paintedLastFrame;
	/** @brief Labels built from the previous frame's blocks, drawn by this frame's text pass. */
	std::vector<LabelPtr> transientLabels;
};

} // namespace Sandbox

#endif // SANDBOX_GUISCENE_HPP
