#ifndef LTELABEL_HPP
#define LTELABEL_HPP
/**
 * @file LteLabel.hpp
 * @brief The display primitive: a colour, a texture region, or a line of text.
 *
 * A label is the first *leaf* control of the GUI layer and the thing every other control is
 * partly made of: a button's caption, a check box's text, a dialog's message and a combo box's
 * current item are all labels. Keeping it one class with three content kinds - instead of a
 * `TextLabel` and an `ImageLabel` - is what lets a caller swap "the same label, now an icon"
 * without changing the composed widget.
 *
 * @section lte_label_text How text reaches the screen
 *
 * Text is not drawn with `GuiRenderer`: the GUI renderer's vocabulary is quads and triangles,
 * while glyphs come from `Text::TextRenderer` (SDF atlas pages, its own pipeline, its own upload
 * timing). A widget therefore cannot paint text by itself, and pretending otherwise is how a
 * second text renderer gets written. The seam is @ref Lotte::Gui::TextPainter the application owns a text
 * renderer, installs a callback, and the label hands it the text, the attributes, the rectangle
 * and the alignment.
 *
 * Until a painter is installed a text label paints nothing, which is the honest state for a
 * headless test or a build with no font loaded. @ref Lotte::Gui::Label::textBlock still reports exactly what
 * would have been handed over, so the composition is testable without a GPU.
 *
 * @section lte_label_image The texture case
 *
 * A texture label draws one `ColouredTexturedQuad` from @ref Lotte::Gui::GuiTextureBinding and an atlas
 * rectangle, which is the "partial view inside a texture atlas" case (an icon, a frame, a logo).
 * The whole texture is the default rectangle, so a plain image needs no UV plumbing.
 *
 * A texture label can also carry a frame table: `setAnimation()` installs atlas rectangles and a
 * per-frame duration, and `timedUpdate()` / `advance()` move the clock. The render path is the same
 * one quad; only the sampled UV rectangle changes. The label owns no animation graph and no sprite
 * state - a scene that needs branching frames drives this table or composes the label into a node
 * that does.
 *
 * @note For a label whose texture is an SDF, MSDF, or MSDFA distance field requiring custom
 *       shading (metallic bevels, glowing runes, animated flame or energy effects), submit a
 *       @ref Lotte::Gui::CustomEffectQuad backed by an offline fragment shader registered via
 *       @ref Lotte::Gui::KaldiGuiRenderer::registerCustomEffect().
 *
 * @section lte_label_selection A caret is a position, a selection is a range
 *
 * The block reports text in the only coordinate a widget and a painter can both name without
 * owning a font: **UTF-8 byte offsets into the string the block carries**. A caret is one offset;
 * a selection is a half-open @ref Lotte::Gui::TextRange. Both travel in the same block, so a host
 * draws a caret, a selected span, or both from one report, and neither the widget nor the painter
 * has to know the other's glyph metrics.
 *
 * The painter owns the plate. It knows where byte offsets land in pixels, so it draws the
 * selection behind the glyphs; the widget only decides *which* bytes are selected and what colour
 * the plate should be. That split is why a themed field and a flat field select their text the same
 * way, and why a test can check the report without a font (@ref Lotte::Gui::TextBlock::selection).
 *
 * @section lte_label_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the quad vocabulary | `GuiRenderer::render(const ColouredQuad&)` / `(const ColouredTexturedQuad&)` | a second draw interface |
 * | an atlas rectangle | `TextureCoordDuo` (`LteTexturedWidget.hpp`) | another two-UV pair |
 * | the text styling | `Text::TextAttributes` | a label-only font struct |
 * | the text output | @ref Lotte::Gui::TextPainter, installed by the application over `Text::TextRenderer` | a text renderer inside the GUI |
 * | geometry and visibility | `Gui::Widget` | a second node base |
 * | the atlas binding | `GuiTextureBinding` | a texture handle pair |
 * | a text span | @ref Lotte::Gui::TextRange - its own type, because no range in Elvavena or Euphemy speaks UTF-8 buffer offsets | a pair of unnamed `size_t`s at every call site |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabelAnimation.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTextMeasureCache.hpp>
#include <Lotte/Gui/Core/LteTexturedWidget.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Horizontal placement of a label's content inside its rectangle. */
enum class LabelAlign : std::uint8_t {
	Left,   /**< Start at the left edge. */
	Centre, /**< Centre horizontally. */
	Right   /**< End at the right edge. */
};

/** @brief What a @ref Lotte::Gui::Label draws. */
enum class LabelContent : std::uint8_t {
	Empty,   /**< Draw nothing; useful as a spacer or a placeholder. */
	Colour,  /**< A solid fill of @ref Lotte::Gui::Label::colour. */
	Texture, /**< One quad from an atlas region. */
	Text     /**< A text run, handed to the @ref Lotte::Gui::TextPainter. */
};

/**
 * @brief A half-open range of UTF-8 byte offsets inside one text buffer.
 *
 * The unit is bytes in the same `std::string` a @ref Lotte::Gui::TextBlock carries, because that
 * is the coordinate both halves of the seam can name: the widget addresses its buffer in bytes,
 * and the painter turns a byte into a glyph position with its own metrics. An empty range is a
 * position, which is why a caret and a selection can be described by the same type.
 *
 * Both ends are expected to sit on UTF-8 code-point boundaries; @ref between normalizes the
 * order but cannot repair a half-character, so the widget is the one that keeps that promise.
 */
struct TextRange {
	/** @brief First byte of the range. */
	std::size_t begin = 0;
	/** @brief One past the last byte of the range. */
	std::size_t end = 0;

	/**
	 * @brief Builds a range from two positions in either order.
	 * @param first One end.
	 * @param second The other end.
	 * @return The range with its smaller end in @ref begin.
	 */
	static TextRange between(std::size_t first, std::size_t second) noexcept
	{
		return first <= second ? TextRange { first, second } : TextRange { second, first };
	}
	/** @brief True when the range covers no bytes. */
	bool empty() const noexcept { return begin >= end; }
	/** @brief Number of bytes covered; zero for an empty range. */
	std::size_t length() const noexcept { return end > begin ? end - begin : 0u; }
	/** @brief True when @p offset lies inside the range (the end is exclusive). */
	bool contains(std::size_t offset) const noexcept { return offset >= begin && offset < end; }
	/** @brief Compares both ends. */
	bool operator==(const TextRange&) const = default;
};

/**
 * @brief Everything a text painter needs to draw one label's line.
 *
 * The block is *what the label would have drawn*, not a layout: the painter decides the font
 * metrics, the line breaking and the run order, because it owns the text renderer that knows
 * them. `topLeft`/`bottomRight` are window pixels, the same space the GUI renderer draws in, and
 * a painter is expected to centre the line vertically inside the box - that is what a caption in
 * a control row wants.
 *
 * `caret` is the one field a *text label* never sets: an editable field names the byte offset the
 * caret sits at (and whether it is in its visible blink phase), because only the painter knows
 * where a byte offset lands in pixels. A painter that ignores it draws read-only text, which is
 * exactly right for a label. @ref selection is its ranged counterpart: the painter draws
 * @ref selectionColour behind the selected bytes and then the glyphs, and an empty range draws
 * nothing, so a label needs no special case.
 */
struct TextBlock {
	/** @brief Sentinel for "no caret" in @ref caret. */
	static constexpr std::size_t NoCaret = ~std::size_t(0);
	/** @brief The text, UTF-8. */
	std::string text;
	/** @brief Attributes the label asks for. */
	Text::TextAttributes attributes;
	/** @brief Top-left corner of the label in window pixels. */
	glm::fvec2 topLeft { 0.0f };
	/** @brief Bottom-right corner of the label in window pixels. */
	glm::fvec2 bottomRight { 0.0f };
	/** @brief Horizontal placement inside the box. */
	LabelAlign align = LabelAlign::Left;
	/** @brief Byte offset a caret should be drawn at, or @ref NoCaret. */
	std::size_t caret = NoCaret;
	/** @brief Whether that caret is currently visible (a blink phase, or focus lost). */
	bool caretVisible = false;
	/** @brief Bytes the host should paint as selected; empty when nothing is selected. */
	TextRange selection {};
	/** @brief Plate colour drawn behind @ref selection. */
	glm::fvec4 selectionColour { 0.25f, 0.42f, 0.72f, 0.55f };
	/**
	 * @brief In-progress composition (IME pre-edit) drawn at @ref compositionOffset.
	 *
	 * Empty when the field is not composing. The painter draws it as text with an underline in
	 * @ref compositionColour and places its cursor at @ref compositionCursor; the buffer itself
	 * is untouched until the composition commits.
	 */
	std::string composition;
	/** @brief Byte offset in @ref text where @ref composition appears, or @ref NoCaret. */
	std::size_t compositionOffset = NoCaret;
	/** @brief Byte offset inside @ref composition of the pre-edit cursor, or @ref NoCaret. */
	std::size_t compositionCursor = NoCaret;
	/** @brief Colour of the underline drawn beneath @ref composition. */
	glm::fvec4 compositionColour { 0.85f, 0.85f, 0.95f, 0.9f };
};

/** @brief Callback that draws one @ref Lotte::Gui::TextBlock; see the file documentation. */
using TextPainter = std::function<void(const TextBlock&, GuiRenderer&)>;

// `TextMeasurer` - the host's measure callback - now lives next to `TextMeasureCache` in
// `Lotte/Gui/Core/LteTextMeasureCache.hpp`, which this header includes.



/**
 * @brief A display-only control: a colour, an atlas region, or a line of text.
 *
 * A label does not consume clicks (`onClick()` returns false), so a scene's hit test passes
 * through it to whatever is under it. A *clickable* label is a @ref Lotte::Gui::Button with no
 * face - the "text that reacts to the pointer" case @ref Lotte::Gui::AbstractButton documents.
 */
class MH_LOTTE_API Label : public Widget {
public:
	/** @brief Creates an empty label with no content. */
	Label();
	/** @brief Creates a text label. */
	explicit Label(std::string text);

	/// @name Content
	///@{
	/** @brief What the label draws. */
	LabelContent content() const noexcept { return contentKind; }
	/** @brief Switches the content kind; the other contents are kept, so switching back is free. */
	void setContent(LabelContent kind) noexcept { contentKind = kind; }
	///@}

	/// @name Text
	///@{
	/** @brief The text; empty for a non-text label. */
	const std::string& text() const noexcept { return labelText; }
	/** @brief Replaces the text and switches to @ref Lotte::Gui::LabelContent::Text. */
	void setText(std::string value);
	/** @brief Styling the painter is asked to use. */
	const Text::TextAttributes& attributes() const noexcept { return textAttributes; }
	/** @brief Replaces the styling. */
	void setAttributes(const Text::TextAttributes& value) noexcept { textAttributes = value; }
	/** @brief Horizontal placement of the text inside the rectangle. */
	LabelAlign align() const noexcept { return textAlign; }
	/** @brief Replaces the horizontal placement. */
	void setAlign(LabelAlign value) noexcept { textAlign = value; }
	/** @brief The painter that draws text, or an empty function. */
	const TextPainter& painter() const noexcept { return textPainter; }
	/** @brief Installs the painter; an empty function leaves text labels invisible. */
	void setPainter(TextPainter value) noexcept { textPainter = std::move(value); }
	/** @brief The block handed to the painter on the last @ref render. */
	const TextBlock& textBlock() const noexcept { return lastBlock; }
	/**
	 * @brief Installs the measurer auto sizing needs.
	 *
	 * The same callback the painter's host owns, for the same reason: only the host knows the face and
	 * the size the text will be drawn with, so only the host can answer how wide it is.
	 */
	void setTextMeasurer(TextMeasurer value) noexcept { measurer = std::move(value); }
	/** @brief The measurer, empty when the label cannot size itself. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/** @brief Whether the label resizes itself to its content. */
	bool autoSize() const noexcept { return sizesToContent; }
	/**
	 * @brief Turns auto sizing on or off.
	 * @param value True to size the label from its content now and on every later text change.
	 *
	 * Without a measurer the label keeps whatever box it was given: a size it cannot compute is not a
	 * size it should guess.
	 */
	void setAutoSize(bool value);
	/** @brief The size this label wants for its content, or its current size when it cannot measure. */
	glm::fvec2 preferredSize() const;
	/** @brief Resizes the label to @ref preferredSize, keeping its top-left corner. */
	void adjustSize();
	///@}

	/// @name Colour and texture
	///@{
	/** @brief Fill/tint colour. */
	const glm::fvec4& colour() const noexcept { return fillColour; }
	/** @brief Replaces the fill/tint colour. */
	void setColour(const glm::fvec4& value) noexcept { fillColour = value; }
	/** @brief The texture and sampler a texture label draws with. */
	const GuiTextureBinding& binding() const noexcept { return textureBinding; }
	/** @brief Replaces the texture and sampler. */
	void setBinding(GuiTextureBinding value) noexcept { textureBinding = value; }
	/** @brief Atlas rectangle: top-left and bottom-right UV. */
	const TextureCoordDuo& atlasRect() const noexcept { return atlasRegion; }
	/** @brief Replaces the atlas rectangle and switches to @ref Lotte::Gui::LabelContent::Texture. */
	void setAtlasRect(const TextureCoordDuo& region) noexcept;
	/** @brief Uses the whole texture as the atlas rectangle. */
	void clearAtlasRect() noexcept;
	///@}

	/// @name Texture animation
	///@{
	/**
	 * @brief Installs a frame table for a texture label.
	 * @param frames Atlas regions, in display order.
	 * @param secondsPerFrame Time each frame stays on screen; clamped to a positive value.
	 * @param loop True to wrap after the last frame; false to stop there.
	 *
	 * Installing frames switches the label to @ref Lotte::Gui::LabelContent::Texture and points it at
	 * frame zero. It does not start playback: a caller that wants the animation to run from the
	 * first paint calls @ref playAnimation(). The label owns the clock; it never samples a texture or
	 * a font, so an animated image is exactly the same quad as a static one.
	 */
	void setAnimation(std::vector<TextureCoordDuo> frames, float secondsPerFrame, bool loop = true);
	/** @brief Removes the frame table and returns to the current single atlas rectangle. */
	void clearAnimation();
	/** @brief True when a frame table is installed. */
	bool hasAnimation() const noexcept { return !animationFrames.empty(); }
	/** @brief Starts or resumes playback; a finished non-looping animation restarts at zero. */
	void playAnimation();
	/** @brief Pauses playback at the current frame. */
	void pauseAnimation() noexcept;
	/** @brief Stops playback and rewinds to frame zero. */
	void stopAnimation() noexcept;
	/** @brief True while the frame clock is advancing. */
	bool animationPlaying() const noexcept;
	/** @brief Whether the animation wraps after the last frame. */
	bool animationLoops() const noexcept { return animationLoop; }
	/** @brief Replaces the looping flag. */
	void setAnimationLooping(bool value) noexcept { animationLoop = value; }
	/** @brief Seconds each frame stays on screen. */
	float animationFrameSeconds() const noexcept { return animationFrameDuration; }
	/** @brief Replaces the frame duration; non-positive values clamp to a millisecond. */
	void setAnimationFrameSeconds(float value) noexcept;
	/** @brief The frame currently sampled, or `-1` when no animation is installed. */
	int animationFrame() const noexcept;
	/** @brief Selects a frame and rewinds its clock; out-of-range is ignored. */
	void setAnimationFrame(int frame) noexcept;
	/** @brief Advances the frame clock; the same clock @ref Lotte::Gui::Widget::timedUpdate drives. */
	void advance(float deltaSeconds) { timedUpdate(deltaSeconds); }
	/** @brief Emitted with the new frame when the clock moves it. */
	Elv::Util::Signal<int> frameChanged;
	/** @brief Emitted once when a non-looping animation reaches its last frame. */
	Elv::Util::Signal<> animationFinished;
	/** @brief Emitted with the new state name when a graph transitions. */
	Elv::Util::Signal<std::string> animationStateChanged;
	/**
	 * @brief Installs a branching animation graph, replacing any flat frame table.
	 *
	 * The graph owns the state machine and the label relays its frame/state/finish signals; the
	 * render path still samples one atlas rectangle. A null graph returns to the static atlas.
	 */
	void setAnimationGraph(std::shared_ptr<LabelAnimationGraph> graph);
	/** @brief The installed graph, or null. */
	const std::shared_ptr<LabelAnimationGraph>& animationGraph() const noexcept { return labelGraph; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief Label role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Label role and the text as name. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief Display-only: a click is not consumed. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Paints the content according to @ref content. */
	void render(GuiRenderer& renderer) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation yet; an animated label needs the frame table this primitive defers. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief What is drawn. */
	LabelContent contentKind = LabelContent::Empty;
	/** @brief Text of a @ref Lotte::Gui::LabelContent::Text label. */
	std::string labelText;
	/** @brief Styling handed to the painter. */
	Text::TextAttributes textAttributes;
	/** @brief Horizontal placement inside the rectangle. */
	LabelAlign textAlign = LabelAlign::Left;
	/** @brief Application-installed text painter. */
	TextPainter textPainter;
	/** @brief The block produced by the last render. */
	TextBlock lastBlock;
	/** @brief Fill or tint colour. */
	glm::fvec4 fillColour { 1.0f };
	/** @brief Measurement the host provides; empty when the label cannot size itself. */
	TextMeasurer measurer;
	/** @brief Whether the box follows the content. */
	bool sizesToContent = false;
	/** @brief Texture a @ref Lotte::Gui::LabelContent::Texture label samples. */
	GuiTextureBinding textureBinding;
	/** @brief Atlas rectangle of a @ref Lotte::Gui::LabelContent::Texture label. */
	TextureCoordDuo atlasRegion {};
	/** @brief Animated texture frames, empty for a static texture. */
	std::vector<TextureCoordDuo> animationFrames;
	/** @brief Seconds each animated frame stays on screen. */
	float animationFrameDuration = 0.1f;
	/** @brief Time spent in the current frame. */
	float animationClock = 0.0f;
	/** @brief Index of the current animated frame. */
	int animationFrameIndex = 0;
	/** @brief True while the frame clock advances. */
	bool animationClockRunning = false;
	/** @brief True when playback wraps after the last frame. */
	bool animationLoop = true;
	/** @brief Optional branching state graph; when set it takes precedence over the flat frames. */
	std::shared_ptr<LabelAnimationGraph> labelGraph;
	/** @brief Relays the graph's state changes. */
	Elv::Util::ScopedConnection<std::string> graphStateLink;
	/** @brief Relays the graph's frame changes. */
	Elv::Util::ScopedConnection<int> graphFrameLink;
	/** @brief Relays the graph's finished clip. */
	Elv::Util::ScopedConnection<std::string> graphFinishedLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELABEL_HPP
