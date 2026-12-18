#include "GuiScene.hpp"
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LteDial.hpp>
#include <Lotte/Gui/Core/LteLayoutPass.hpp>
#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace Sandbox {

namespace {

/** @brief Maps a visual state to its index in @ref ButtonStyle::colours. */
constexpr std::size_t colourIndex(ButtonVisual visual) noexcept
{
	return static_cast<std::size_t>(visual);
}

/** @brief The first menu bar in a render tree, or null. */
Lotte::Gui::MenuBar* findMenuBar(Lotte::Gui::Renderable& node)
{
	if (auto* bar = dynamic_cast<Lotte::Gui::MenuBar*>(&node)) {
		return bar;
	}
	Lotte::Gui::MenuBar* found = nullptr;
	node.iterateOverChildren([&found](Lotte::Gui::Renderable& child) {
		if (found == nullptr) {
			found = findMenuBar(child);
		}
	});
	return found;
}

} // namespace

ScriptTexture::ScriptTexture(std::unique_ptr<Lotte::Gfx::WriteableTexture2D> newTexture,
							 std::string path)
	: texture(std::move(newTexture)), sourcePath(std::move(path))
{
	if (texture && texture->isValid()) {
		bindingInfo.texture = texture->handle();
	}
}

std::uint32_t ScriptTexture::width() const noexcept
{
	return texture ? texture->width() : 0u;
}

std::uint32_t ScriptTexture::height() const noexcept
{
	return texture ? texture->height() : 0u;
}

ScriptButton::ScriptButton(Lotte::Gui::GuiTextureBinding binding, const ButtonStyle& newStyle)
	: Lotte::Gui::TexturedWidget(binding, newStyle.coordinates), style(newStyle)
{
	// A script-created button is usable unless it says otherwise: the legacy API
	// defaulted `enabled` to false, which every script then had to undo.
	setFlag<Lotte::Gui::WidgetStateFlag::Enabled>(true);
}

bool ScriptButton::onClick(const glm::fvec2& offset, std::uint8_t button,
						   std::uint8_t state, std::uint8_t clicks)
{
	(void)button;
	(void)clicks;
	if (!getFlag(Lotte::Gui::WidgetStateFlag::Enabled)) {
		return true;
	}
	// `offset` is widget-local, so "inside" is something the widget can decide
	// itself: that is what lets a release delivered outside the rectangle cancel
	// the press instead of activating it.
	const glm::fvec2 extent = size();
	const bool inside = offset.x >= 0.0f && offset.y >= 0.0f &&
						offset.x <= extent.x && offset.y <= extent.y;
	if (state != 0) {
		if (!inside) return true;
		pressInside = true;
		setFlag<Lotte::Gui::WidgetStateFlag::Clicked>(true);
		return true;
	}
	const bool completed = pressInside && inside;
	pressInside = false;
	setFlag<Lotte::Gui::WidgetStateFlag::Clicked>(false);
	if (completed) {
		activated();
	}
	return true;
}

void ScriptButton::setHovered(bool hovered)
{
	setFlag<Lotte::Gui::WidgetStateFlag::InMouseFocus>(hovered);
}

bool ScriptButton::pressed() const noexcept
{
	return getFlag(Lotte::Gui::WidgetStateFlag::Clicked);
}

void ScriptButton::setButtonStyle(const ButtonStyle& newStyle)
{
	style = newStyle;
	setAtlasCoordinates(style.coordinates);
}

glm::fvec4 ScriptButton::currentTint() const noexcept
{
	if (!getFlag(Lotte::Gui::WidgetStateFlag::Enabled)) {
		return style.colours[colourIndex(ButtonVisual::Disabled)];
	}
	if (getFlag(Lotte::Gui::WidgetStateFlag::Clicked)) {
		return style.colours[colourIndex(ButtonVisual::Pressed)];
	}
	if (getFlag(Lotte::Gui::WidgetStateFlag::InMouseFocus)) {
		return style.colours[colourIndex(ButtonVisual::Hover)];
	}
	return style.colours[colourIndex(ButtonVisual::Idle)];
}

void ScriptButton::setThemeElement(const Lotte::Gui::Theme* theme,
								   Lotte::Gui::ThemeElement element) noexcept
{
	themedTheme = theme;
	themedElement = element;
}

void ScriptButton::render(Lotte::Gui::GuiRenderer& renderer)
{
	if (hidden()) return;
	// A themed button asks the theme for the skin of its *current* state, so hover and
	// press come from the theme's per-state variants instead of a local colour table.
	if (themedTheme != nullptr) {
		const std::optional<Lotte::Gui::ThemeSkin> skin = themedTheme->skin(themedElement, state());
		if (skin.has_value() && skin->binding.texture != 0) {
			Lotte::Gui::ColouredTexturedQuad quad;
			quad.topLeft = topLeft();
			quad.bottomRight = bottomRight();
			quad.uv[0] = skin->uv[0];
			quad.uv[1] = skin->uv[1];
			quad.binding = skin->binding;
			quad.colour = skin->tint;
			// The state mask cannot express "not enabled", so the disabled look is the
			// renderer's decision: the shared policy dims the idle tint instead of inventing
			// a variant.
			if (!getFlag(Lotte::Gui::WidgetStateFlag::Enabled)) {
				quad.colour = Lotte::Gui::disabledTint(quad.colour);
			}
			renderer.render(quad);
			return;
		}
	}
	const glm::fvec4 tint = currentTint();
	if (binding().texture != 0) {
		Lotte::Gui::ColouredTexturedQuad quad;
		quad.topLeft = topLeft();
		quad.bottomRight = bottomRight();
		const Lotte::Gui::TextureCoordDuo& coordinates = currentAtlasCoordinate();
		quad.uv[0] = coordinates.first;
		quad.uv[1] = coordinates.second;
		quad.binding = binding();
		quad.colour = tint;
		renderer.render(quad);
		return;
	}
	Lotte::Gui::ColouredQuad quad;
	quad.topLeft = topLeft();
	quad.bottomRight = bottomRight();
	quad.colour = tint;
	renderer.render(quad);
}

ScriptLabel::ScriptLabel(std::string newText, Lotte::Text::TextAttributes newAttributes)
	: source(std::move(newText)), style(std::move(newAttributes))
{
}

void ScriptLabel::setText(std::string newText)
{
	if (source == newText) {
		return;
	}
	source = std::move(newText);
	needsLayout = true;
}

void ScriptLabel::setAttributes(const Lotte::Text::TextAttributes& newAttributes)
{
	style = newAttributes;
	needsLayout = true;
}

void ScriptLabel::setBox(const glm::fvec2& newTopLeft, const glm::fvec2& newBottomRight)
{
	boxTopLeft = newTopLeft;
	boxBottomRight = newBottomRight;
	needsLayout = true;
}

void ScriptLabel::setAlign(LabelAlign newAlign) noexcept
{
	if (alignment == newAlign) {
		return;
	}
	alignment = newAlign;
	needsLayout = true;
}

void ScriptLabel::setScale(float newScale) noexcept
{
	const float clamped = newScale > 0.0f ? newScale : 1.0f;
	if (layoutScale == clamped) {
		return;
	}
	layoutScale = clamped;
	needsLayout = true;
}

void ScriptLabel::setPixelScale(float newScale) noexcept
{
	const float clamped = newScale > 0.0f ? newScale : 1.0f;
	if (resolutionScale == clamped) {
		return;
	}
	resolutionScale = clamped;
	needsLayout = true;
}

void ScriptLabel::setLayout(Lotte::Text::TextLayout&& newLayout)
{
	placed = std::move(newLayout);
	needsLayout = false;
}

GuiScene::GuiScene(Lotte::Gfx::ResourceFactory& factory) : factory(factory)
{
	// A scene always has a mapping: the default is a canvas that matches the window
	// once the application reports its size, i.e. the historical 1:1 behaviour that a
	// pixel-based layout expects. `setViewport()` replaces it with a designed canvas.
	canvasViewport = std::make_shared<Lotte::Gui::GuiViewport>(Lotte::Gui::ViewportSettings{},
															glm::fvec2(1.0f));
	// The popup surface is a sibling of every control and the last child of the root, so its high
	// z-index wins the sort and a drop-down is painted over the page it was opened from. A control
	// is handed it through `popups()`; the scene only has to keep it alive and keep it sized.
	popupWidget = std::make_shared<Lotte::Gui::PopupHost>();
	root.addChild(popupWidget);
	// The tooltip is the top layer: above the pop-up host, so a hint over an open menu is still
	// readable, but click-through, so the menu keeps the press that dismisses it.
	toolTipWidget = std::make_shared<Lotte::Gui::ToolTip>();
	toolTipWidget->setZIndex(2000);
	toolTipWidget->setTextPainter(textPainter());
	root.addChild(toolTipWidget);
}

GuiScene::TexturePtr GuiScene::loadTexture(Elv::Io::System& io, const std::string& path)
{
	const auto cached = textures.find(path);
	if (cached != textures.end()) {
		return cached->second;
	}
	Elv::Io::uDevice file = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
	if (!file || !file->isValid()) {
		throw std::runtime_error("Could not open texture image '" + path + "'");
	}
	Euph::Media::Image::DecodeTarget decoded;
	Euph::Media::Image::PNG::decode(*file, decoded);
	auto surface = std::make_unique<Lotte::Gfx::WriteableTexture2D>(
		Lotte::Gfx::WriteableTexture2D::fromDecodeTarget(factory, decoded));
	if (!surface->isValid()) {
		throw std::runtime_error("Could not upload texture image '" + path + "'");
	}
	auto entry = std::make_shared<ScriptTexture>(std::move(surface), path);
	textures.emplace(path, entry);
	return entry;
}

bool GuiScene::addAtlas(const std::string& alias, const Lotte::Gfx::Rgba8Image& image,
						const Lotte::Procedural::GuiAtlas* manifest)
{
	if (alias.empty() || image.getDimensions().width == 0 ||
		image.getDimensions().height == 0)
		return false;
	AtlasEntry entry;
	entry.texture = std::make_unique<Lotte::Gfx::WriteableTexture2D>(
		Lotte::Gfx::WriteableTexture2D::fromRgba8(factory, image));
	if (!entry.texture->isValid()) return false;
	entry.pixelSize = glm::fvec2(static_cast<float>(image.getDimensions().width),
								static_cast<float>(image.getDimensions().height));
	if (manifest != nullptr) {
		// The manifest is copied into a shared_ptr: the caller's builder result is usually
		// a local, and a resolved binding keeps the part lookup alive by holding it.
		entry.manifest = std::make_shared<const Lotte::Procedural::GuiAtlas>(*manifest);
	}
	atlases[alias] = std::move(entry);
	return true;
}

std::optional<Lotte::Gui::ThemeAtlasBinding> GuiScene::resolveAtlas(std::string_view alias) const
{
	const auto found = atlases.find(std::string(alias));
	if (found == atlases.end() || !found->second.texture->isValid()) return std::nullopt;
	Lotte::Gui::ThemeAtlasBinding binding;
	binding.binding.texture = found->second.texture->handle();
	binding.pixelSize = found->second.pixelSize;
	if (found->second.manifest) {
		// Holding the shared_ptr inside the binding keeps the manifest alive, so the
		// lambda stays valid even if the scene's atlas table is rebuilt later.
		const std::shared_ptr<const Lotte::Procedural::GuiAtlas> manifest = found->second.manifest;
		binding.partRect = [manifest](
							   Lotte::Procedural::GuiAtlasPart part) -> std::optional<Lotte::Gui::ThemeRect> {
			const Lotte::Procedural::GuiAtlasRect* rect = manifest->find(part);
			if (rect == nullptr) return std::nullopt;
			Lotte::Gui::ThemeRect result;
			result.x = static_cast<std::int32_t>(rect->x);
			result.y = static_cast<std::int32_t>(rect->y);
			result.width = rect->width;
			result.height = rect->height;
			return result;
		};
		binding.partTransform = [manifest](Lotte::Procedural::GuiAtlasPart part)
			-> std::optional<Lotte::Gui::ThemePartTransform> {
			const Lotte::Procedural::GuiAtlasRect* rect = manifest->find(part);
			if (rect == nullptr) return std::nullopt;
			Lotte::Gui::ThemePartTransform transform;
			transform.flipHorizontal = rect->flipHorizontal;
			transform.flipVertical = rect->flipVertical;
			transform.tileHorizontal = rect->tileHorizontal;
			transform.tileVertical = rect->tileVertical;
			transform.sliceMirrorHorizontal = rect->sliceMirrorHorizontal;
			transform.sliceMirrorVertical = rect->sliceMirrorVertical;
			return transform;
		};
	}
	return binding;
}

void GuiScene::setBackgroundAtlas(std::string alias)
{
	backgroundAtlas_ = std::move(alias);
}

void GuiScene::setTheme(const Lotte::Gui::Theme* theme) noexcept
{
	activeTheme = theme;
	// Existing widgets follow the scene: a theme installed after the script created the
	// buttons still dresses them, and clearing it puts them back on their own style.
	// Each widget kind maps the theme onto its own parts, which is the only place the
	// scene needs to know about concrete widget types.
	for (const auto& widget : buttons) {
		if (auto* button = dynamic_cast<ScriptButton*>(widget.get())) {
			button->setThemeElement(theme, Lotte::Gui::ThemeElement::Button);
		} else if (auto* slider = dynamic_cast<Lotte::Gui::Slider*>(widget.get())) {
			slider->setTheme(theme);
		} else if (auto* dial = dynamic_cast<Lotte::Gui::Dial*>(widget.get())) {
			dial->setTheme(theme);
		} else if (auto* bar = dynamic_cast<Lotte::Gui::MenuBar*>(widget.get())) {
			bar->setTheme(theme);
		} else if (auto* splitter = dynamic_cast<Lotte::Gui::Splitter*>(widget.get())) {
			splitter->setTheme(theme);
		}
	}
	if (toolTipWidget) {
		toolTipWidget->setTheme(theme);
	}
}

void GuiScene::addButton(ButtonPtr button)
{
	if (!button) return;
	// The keep-alive list is what makes a script handle safe: `removeWidget()`
	// only detaches the widget from the tree, it never frees it behind the
	// script's back.
	if (std::find(buttons.begin(), buttons.end(), button) == buttons.end()) {
		buttons.push_back(button);
		root.addChild(button);
	}
}

void GuiScene::addSlider(SliderPtr slider)
{
	if (!slider) return;
	if (std::find(buttons.begin(), buttons.end(), slider) == buttons.end()) {
		buttons.push_back(slider);
		root.addChild(slider);
	}
}

void GuiScene::addLabel(LabelPtr label)
{
	if (!label) return;
	if (std::find(labels.begin(), labels.end(), label) == labels.end()) {
		labels.push_back(std::move(label));
	}
}

bool GuiScene::removeWidget(const Lotte::Gui::Widget* widget)
{
	return widget != nullptr && root.removeChild(widget);
}

bool GuiScene::removeLabel(const ScriptLabel* label)
{
	const auto found = std::find_if(labels.begin(), labels.end(),
		[label](const LabelPtr& candidate) { return candidate.get() == label; });
	if (found == labels.end()) {
		return false;
	}
	labels.erase(found);
	// A placement outliving its label would be a stale raw pointer in `applyViewport()`.
	forgetLabelPlacement(label);
	return true;
}

void GuiScene::forgetLabelPlacement(const ScriptLabel* label)
{
	labelPlacements.erase(
		std::remove_if(labelPlacements.begin(), labelPlacements.end(),
			[label](const LabelPlacement& entry) { return entry.label == label; }),
		labelPlacements.end());
}

void GuiScene::setLoadingOverlay(Lotte::Gui::Widget* overlay, bool active)
{
	if (active) {
		if (loadingOverlay == overlay)
			return;
		if (loadingOverlay != nullptr)
			setLoadingOverlay(loadingOverlay, false);
		loadingOverlay = overlay;
		loadingHiddenWidgets.clear();
		loadingHiddenLabels.clear();
		for (const auto& widget : buttons) {
			if (!widget || widget.get() == overlay)
				continue;
			loadingHiddenWidgets.emplace_back(widget, widget->hidden());
			widget->setHidden(true);
		}
		for (const LabelPtr& label : labels) {
			if (!label)
				continue;
			loadingHiddenLabels.emplace_back(label, label->hidden());
			label->setHidden(true);
		}
		// The text pass rebuilds these from the last painted frame; that frame belongs to the page
		// that is now hidden, so drop it rather than letting one stale caption survive.
		transientLabels.clear();
		paintedText.clear();
		return;
	}
	for (const auto& [widget, wasHidden] : loadingHiddenWidgets) {
		if (widget)
			widget->setHidden(wasHidden);
	}
	for (const auto& [label, wasHidden] : loadingHiddenLabels) {
		if (label)
			label->setHidden(wasHidden);
	}
	loadingHiddenWidgets.clear();
	loadingHiddenLabels.clear();
	loadingOverlay = nullptr;
	transientLabels.clear();
	paintedText.clear();
}

void GuiScene::clear()
{
	root.clearChildren();
	labels.clear();
	// Placements are forgotten with the objects they describe; a widget rebuilt later
	// registers its canvas rectangle again through `setCanvasRect()`.
	widgetPlacements.clear();
	labelPlacements.clear();
}

void GuiScene::setLabelLayoutService(LabelLayoutFunction service)
{
	labelLayoutService = std::move(service);
}

void GuiScene::setViewport(std::shared_ptr<Lotte::Gui::GuiViewport> viewport)
{
	if (!viewport) {
		// "No viewport" means "one canvas unit is one pixel", which is only true for a
		// canvas that matches the window; keeping the old resolution does that.
		Lotte::Gui::ViewportSettings settings;
		settings.canvas = canvasViewport ? canvasViewport->resolution() : glm::fvec2(1.0f);
		viewport = std::make_shared<Lotte::Gui::GuiViewport>(settings,
			canvasViewport ? canvasViewport->resolution() : glm::fvec2(1.0f));
	}
	canvasViewport = std::move(viewport);
	applyViewport();
}

void GuiScene::setResolution(glm::fvec2 pixels)
{
	if (!canvasViewport) {
		return;
	}
	canvasViewport->setResolution(pixels);
	applyViewport();
}

void GuiScene::setDisplayScale(const Lotte::Gui::DpiScale& scale)
{
	if (!canvasViewport) {
		return;
	}
	canvasViewport->setDisplayScale(scale);
	applyViewport();
}

void GuiScene::setCanvasRect(Lotte::Gui::Widget& widget, const CanvasRect& rect)
{
	// Linear search on purpose: a menu has a handful of widgets, and a vector keeps the
	// placement order (and therefore the walk in `applyViewport()`) deterministic.
	const auto found = std::find_if(widgetPlacements.begin(), widgetPlacements.end(),
		[&widget](const WidgetPlacement& entry) { return entry.widget == &widget; });
	if (found != widgetPlacements.end()) {
		found->rect = rect;
	} else {
		widgetPlacements.push_back(WidgetPlacement{ &widget, rect });
	}
	applyWidgetRect(widget, rect);
}

CanvasRect GuiScene::canvasRect(const Lotte::Gui::Widget& widget) const
{
	const auto found = std::find_if(widgetPlacements.begin(), widgetPlacements.end(),
		[&widget](const WidgetPlacement& entry) { return entry.widget == &widget; });
	return found != widgetPlacements.end() ? found->rect : CanvasRect{};
}

void GuiScene::setCanvasRect(ScriptLabel& label, const CanvasRect& rect)
{
	const auto found = std::find_if(labelPlacements.begin(), labelPlacements.end(),
		[&label](const LabelPlacement& entry) { return entry.label == &label; });
	if (found != labelPlacements.end()) {
		found->rect = rect;
	} else {
		labelPlacements.push_back(LabelPlacement{ &label, rect });
	}
	applyLabelRect(label, rect);
}

CanvasRect GuiScene::canvasRect(const ScriptLabel& label) const
{
	const auto found = std::find_if(labelPlacements.begin(), labelPlacements.end(),
		[&label](const LabelPlacement& entry) { return entry.label == &label; });
	return found != labelPlacements.end() ? found->rect : CanvasRect{};
}

void GuiScene::applyWidgetRect(Lotte::Gui::Widget& widget, const CanvasRect& rect) const
{
	if (!canvasViewport) {
		return;
	}
	const glm::fvec2 topLeft = canvasViewport->toPixels(rect.origin);
	const glm::fvec2 bottomRight = canvasViewport->toPixels(rect.origin + rect.size);
	widget.setPosition(topLeft, bottomRight);
}

void GuiScene::applyLabelRect(ScriptLabel& label, const CanvasRect& rect) const
{
	if (!canvasViewport) {
		return;
	}
	label.setBox(canvasViewport->toPixels(rect.origin),
					canvasViewport->toPixels(rect.origin + rect.size));
	// The font size comes from the theme in canvas units, so the viewport scale is what
	// turns a 34 px canvas caption into 27.2 real pixels on a 0.8x window; the text scale is the
	// user's accessibility multiplier on top of that, and affects text only.
	label.setPixelScale(canvasViewport->scale() * canvasViewport->displayScale().text);
}

void GuiScene::applyViewport()
{
	for (const WidgetPlacement& entry : widgetPlacements) {
		if (entry.widget != nullptr) {
			applyWidgetRect(*entry.widget, entry.rect);
		}
	}
	for (const LabelPlacement& entry : labelPlacements) {
		if (entry.label != nullptr) {
			applyLabelRect(*entry.label, entry.rect);
		}
	}
	// The popup surface's bounds are the window: a drop-down asks them to decide whether it opens
	// downwards or upwards, so they have to follow every resolution change.
	if (canvasViewport) {
		root.setPosition(glm::fvec2(0.0f), canvasViewport->resolution());
	}
	if (popupWidget && canvasViewport) {
		popupWidget->setBounds(glm::fvec2(0.0f), canvasViewport->resolution());
	}
	if (toolTipWidget && canvasViewport) {
		toolTipWidget->setBounds(glm::fvec2(0.0f), canvasViewport->resolution());
	}
}

void GuiScene::relayoutLabels()
{
	if (!labelLayoutService) {
		return;
	}
	forEachLabel([&](const LabelPtr& label) {
		if (!label || !label->dirty()) {
			return;
		}
		Lotte::Text::TextLayout laidOut = labelLayoutService(*label);
		// The service produces glyphs around the origin; placing them inside the
		// label's box is the scene's job, so every label is centred the same way.
		if (!laidOut.glyphs.empty() || !laidOut.lines.empty()) {
			const Lotte::Text::TextBounds bounds = laidOut.bounds();
			const glm::fvec2 boxSize = label->size();
			float x = label->topLeft().x;
			switch (label->align()) {
				case LabelAlign::Left:
					break;
				case LabelAlign::Centre:
					x += (boxSize.x - bounds.width()) * 0.5f;
					break;
				case LabelAlign::Right:
					x += boxSize.x - bounds.width();
					break;
			}
			const float y = label->topLeft().y + (boxSize.y - bounds.height()) * 0.5f;
			laidOut.translate(glm::fvec2(x, y) - bounds.min);
		}
		label->setLayout(std::move(laidOut));
	});
}

bool GuiScene::prepareText(Lotte::Text::TextRenderer& renderer)
{
	relayoutLabels();
	bool recorded = false;
	forEachLabel([&](const LabelPtr& label) {
		if (!label || label->hidden() || label->layout().glyphs.empty()) {
			return;
		}
		// `prepare()` records atlas create/update work; the caller submits it before
		// beginFrame(), which is why this is separate from `renderText()`.
		if (renderer.prepare(label->layout())) {
			recorded = true;
		}
	});
	return recorded;
}

void GuiScene::renderText(Lotte::Text::TextRenderer& renderer)
{
	// Text is a second pass, so a pop-up or tooltip cannot occlude a caption by painting over it:
	// the words are submitted after every quad. A caption whose *glyphs* sit under the overlay is
	// therefore skipped for that frame, which is the only place the ordering can be corrected.
	//
	// The overlap test deliberately uses the laid-out glyph bounds, not the label's box: menu
	// captions use the whole button rectangle as their layout box and centre the text inside it,
	// so testing the box would drop a perfectly visible caption whenever a tooltip grazed the
	// button's edge (which is exactly what made "New Game" vanish while the Settings hint showed).
	const glm::fvec4 overlay = popupOverlay();
	const auto underOverlay = [&](const Lotte::Text::TextBounds& bounds) {
		if (bounds.empty || overlay.z <= overlay.x || overlay.w <= overlay.y) {
			return false;
		}
		return bounds.max.x > overlay.x && bounds.min.x < overlay.z &&
			bounds.max.y > overlay.y && bounds.min.y < overlay.w;
	};
	for (const LabelPtr& label : labels) {
		if (!label || label->hidden() || label->layout().glyphs.empty() ||
			underOverlay(label->layout().bounds())) {
			continue;
		}
		renderer.render(label->layout());
	}
	// The transient labels are the pop-up's/tooltip's own rows as well as the page's captions.
	// The page's (the prefix before `transientOverlayStart`) are filtered by glyph bounds here;
	// the overlay's own tail is drawn unconditionally.
	for (std::size_t index = 0; index < transientLabels.size(); ++index) {
		const LabelPtr& label = transientLabels[index];
		if (!label || label->hidden() || label->layout().glyphs.empty()) {
			continue;
		}
		if (index < transientOverlayStart && underOverlay(label->layout().bounds())) {
			continue;
		}
		renderer.render(label->layout());
	}
}

void GuiScene::setMousePosition(glm::fvec2 position)
{
	mouse = position;
	hoverCursor = Lotte::Gui::PointerCursor::Arrow;
	Lotte::Gui::Widget* tooltipTarget = nullptr;
	// Input routing is widget-generic and depth-first: a container's children are widgets too, and
	// a combo box header that is never told the pointer left keeps its hover highlight forever.
	// Every *visible* widget is told, hit or not - each one clears its own state when the local
	// offset falls outside, which is what makes a stale hover disappear without a special case.
	// A node that owns its children (`rendersOwnChildren()`, i.e. a scroll area) is asked once and
	// forwards to its own subtree in content space.
	std::function<void(Lotte::Gui::Renderable&)> visit = [&](Lotte::Gui::Renderable& node) {
		if (!node.visible()) {
			return;
		}
		auto* widget = dynamic_cast<Lotte::Gui::Widget*>(&node);
		if (widget != nullptr) {
			if (toolTipWidget && widget == toolTipWidget.get()) {
				return;
			}
			const bool inside = widget->contains(position);
			widget->setFlag<Lotte::Gui::WidgetStateFlag::InMouseFocus>(inside);
			if (inside) {
				hoverCursor = widget->pointerCursor();
			}
			if (inside && !widget->toolTip().empty()) {
				// The deepest hinted widget wins; a child without a hint does not clear its parent's.
				tooltipTarget = widget;
			}
			if (inside || widget->getFlag(Lotte::Gui::WidgetStateFlag::Clicked)) {
				widget->onPointerMove(position - widget->topLeft());
			}
			if (widget->rendersOwnChildren()) {
				return;
			}
		}
		node.iterateOverChildren([&](Lotte::Gui::Renderable& child) { visit(child); });
	};
	for (const auto& child : root.children()) {
		if (child) visit(*child);
	}
	if (popupWidget->isOpen()) {
		popupWidget->onPointerMove(position);
		hoverCursor = Lotte::Gui::PointerCursor::Arrow;
	}
	if (toolTipWidget) {
		// A popup is a modal surface; a hint about the page underneath it is not useful while the
		// pointer is on the popup, so only a page hover can arm the tooltip.
		toolTipWidget->hover(popupWidget->isOpen() ? nullptr : tooltipTarget);
	}
}

void GuiScene::setWheel(float notches, glm::fvec2 position)
{
	mouse = position;
	if (toolTipWidget) {
		toolTipWidget->hide();
	}
	// The wheel goes to the deepest widget under the pointer that claims it, which is what lets a
	// combo box's open list scroll without the scene knowing what a combo box is.
	Lotte::Gui::Widget* target = nullptr;
	std::function<void(Lotte::Gui::Renderable&)> visit = [&](Lotte::Gui::Renderable& node) {
		if (!node.visible()) {
			return;
		}
		auto* widget = dynamic_cast<Lotte::Gui::Widget*>(&node);
		if (widget != nullptr) {
			if (widget->contains(position)) {
				target = widget;
			}
			if (widget->rendersOwnChildren()) {
				return;
			}
		}
		node.iterateOverChildren([&](Lotte::Gui::Renderable& child) { visit(child); });
	};
	for (const auto& child : root.children()) {
		if (child) visit(*child);
	}
	// An open popup owns the wheel over its own rectangle: the control it was opened from is behind
	// it, and the page under it is not what the user is pointing at.
	if (popupWidget->isOpen() && popupWidget->onWheel(notches, position)) {
		return;
	}
	if (target != nullptr) {
		target->onWheel(notches, position - target->topLeft());
	}
}

void GuiScene::setMouseButton(glm::fvec2 position, std::uint8_t button, bool down,
							  std::uint8_t clicks, Lotte::Gui::KeyModifiers modifiers)
{
	// The hover state is a property of the pointer, not of the button: refreshing it here keeps a
	// click from leaving a widget highlighted when the pointer arrived without a motion event.
	setMousePosition(position);
	// A press dismisses a hint before it reaches anything: a tooltip that survived the click would
	// cover the very control the click was aimed at.
	if (toolTipWidget) {
		toolTipWidget->hide();
	}
	// An open popup is the first thing the pointer can hit. `PopupHost::onClick` consumes a press
	// inside its content and dismisses itself on one outside - and in both cases the event stops
	// there, so the click that closed a drop-down cannot also press the control underneath.
	if (popupWidget->isOpen() && popupWidget->onClick(position, button, down ? 1u : 0u, clicks)) {
		return;
	}
	const std::uint8_t state = down ? 1u : 0u;
	for (const auto& child : root.children()) {
		auto* widget = dynamic_cast<Lotte::Gui::Widget*>(child.get());
		if (widget == nullptr || widget->hidden()) {
			continue;
		}
		const bool inside = widget->contains(position);
		if (inside) {
			// A press with Shift or Control means something else to a list, and the widget asks; the
			// scene only has to say what was held.
			widget->setPointerModifiers(modifiers);
			// Focus moves on the press, not on the release: a drag that starts in a field belongs to
			// the field even if it ends somewhere else. A composite asks its children first, so a
			// field inside a script-made widget takes the click like a top-level field would.
			if (down && button == 0) {
				syncFocusRoots();
				if (Lotte::Gui::Widget* target =
						widget->focusTargetAt(position - widget->topLeft())) {
					focusRouter.setFocus(target);
				}
			}
			widget->onClick(position - widget->topLeft(), button, state, clicks);
		} else if (widget->getFlag(Lotte::Gui::WidgetStateFlag::Clicked)) {
			// The release happened outside the widget: deliver it so the widget
			// clears its pressed state, and let it decide what that means.
			widget->onClick(position - widget->topLeft(), button, 0u, clicks);
		}
	}
}

namespace {

/** @brief Hands the scene's measurer to every text field in one subtree. */
void applyTextMeasurer(Lotte::Gui::Renderable& node, const Lotte::Gui::TextMeasurer& measurer)
{
	if (auto* input = dynamic_cast<Lotte::Gui::TextInput*>(&node)) {
		input->setTextMeasurer(measurer);
	} else if (auto* bar = dynamic_cast<Lotte::Gui::MenuBar*>(&node)) {
		bar->setTextMeasurer(measurer);
	} else if (auto* label = dynamic_cast<Lotte::Gui::Label*>(&node)) {
		// A splitter pane is a label in the sandbox wrapper; the scene owns the measurer, so it hands
		// it to every label it walks past as well as to the fields that need one for a caret.
		label->setTextMeasurer(measurer);
	}
	node.iterateOverChildren(
		[&measurer](Lotte::Gui::Renderable& child) { applyTextMeasurer(child, measurer); });
}

/** @brief Hands the scene's painter to every list in one subtree. */
void applyTextPainter(Lotte::Gui::Renderable& node, const Lotte::Gui::TextPainter& painter)
{
	if (auto* list = dynamic_cast<Lotte::Gui::ListBox*>(&node)) {
		list->setTextPainter(painter);
	}
	node.iterateOverChildren(
		[&painter](Lotte::Gui::Renderable& child) { applyTextPainter(child, painter); });
}

/** @brief Gives every text field the pop-up surface its right-click menu opens on. */
void applyPopupHost(Lotte::Gui::Renderable& node, Lotte::Gui::PopupHost* host)
{
	if (auto* input = dynamic_cast<Lotte::Gui::TextInput*>(&node)) {
		input->setPopupHost(host);
	}
	node.iterateOverChildren(
		[host](Lotte::Gui::Renderable& child) { applyPopupHost(child, host); });
}

} // namespace

void GuiScene::addWidget(std::shared_ptr<Lotte::Gui::Widget> widget)
{
	if (!widget) return;
	if (std::find(buttons.begin(), buttons.end(), widget) != buttons.end()) return;
	// A text field needs the host's measurer to turn a press into a caret; the scene is the one
	// place that knows what the host installed, so it hands it over as the field enters the page.
	// The walk is recursive because a composite (a spin box) owns its editor instead of adding it.
	applyTextMeasurer(*widget, measurer);
	applyTextPainter(*widget, textPainter());
	applyPopupHost(*widget, popupWidget.get());
	// A menu bar needs the same host services every control gets from the scene: the pop-up surface
	// its menus open on, the caption collector, the measurer and the theme. It forwards them to the
	// menus it owns, so a menu created by a script needs no scene-specific setup.
	if (auto* bar = dynamic_cast<Lotte::Gui::MenuBar*>(widget.get())) {
		bar->setPopupHost(popupWidget.get());
		bar->setTextPainter(textPainter());
		bar->setTheme(activeTheme);
	}
	if (auto* splitter = dynamic_cast<Lotte::Gui::Splitter*>(widget.get())) {
		// The divider is the splitter's only painted part; its panes were styled when they were
		// created, exactly like any other child the script owns.
		splitter->setTheme(activeTheme);
	}
	buttons.push_back(widget);
	root.addChild(widget);
}

void GuiScene::refreshWidgetServices(Lotte::Gui::Widget& widget)
{
	applyTextMeasurer(widget, measurer);
	applyTextPainter(widget, textPainter());
	applyPopupHost(widget, popupWidget.get());
}

void GuiScene::setTextMeasurer(Lotte::Gui::TextMeasurer value)
{
	// Every preferred-size query and caret hit test goes through the measurer, and a layout pass
	// asks again for the same captions; the cache in front of it keeps that from being a text
	// layout per frame.
	if (value) {
		measureCache = std::make_unique<Lotte::Gui::TextMeasureCache>(std::move(value));
		measurer = measureCache->measurer();
	} else {
		measureCache.reset();
		measurer = {};
	}
	// Existing fields follow the scene, like they follow the theme: a measurer installed after a
	// script created its field still makes the field's caret clickable.
	for (const auto& widget : buttons) {
		if (widget) {
			applyTextMeasurer(*widget, measurer);
		}
	}
	if (toolTipWidget) {
		toolTipWidget->setTextMeasurer(measurer);
		toolTipWidget->setTextPainter(textPainter());
	}
}

void GuiScene::paintSelection(const Lotte::Gui::TextBlock& block,
							  Lotte::Gui::GuiRenderer& renderer)
{
	if (!measurer || block.selection.empty() || block.text.empty()) {
		return;
	}
	const std::size_t begin = std::min(block.selection.begin, block.text.size());
	const std::size_t end = std::min(block.selection.end, block.text.size());
	if (begin >= end) {
		return;
	}
	const glm::fvec2 boxMin = glm::min(block.topLeft, block.bottomRight);
	const glm::fvec2 boxMax = glm::max(block.topLeft, block.bottomRight);
	const glm::fvec2 whole = measurer(block.text, block.attributes);
	if (whole.y <= 0.0f) {
		return;
	}
	std::size_t lineCount = 1;
	for (const char character : block.text) {
		if (character == '\n') {
			++lineCount;
		}
	}
	const float lineHeight = whole.y / float(lineCount);
	const float textTop = boxMin.y + std::max((boxMax.y - boxMin.y - whole.y) * 0.5f, 0.0f);
	const float textLeft = block.align == Lotte::Gui::LabelAlign::Right
		? boxMax.x - whole.x
		: (block.align == Lotte::Gui::LabelAlign::Centre
			   ? boxMin.x + (boxMax.x - boxMin.x - whole.x) * 0.5f
			   : boxMin.x);

	// One plate per line, measured from that line's start: a selection that crosses a newline is
	// several rectangles, and measuring a prefix of the whole text would fold the lines together.
	std::size_t lineStart = 0;
	for (std::size_t line = 0; line < lineCount; ++line) {
		const std::size_t lineBreak = block.text.find('\n', lineStart);
		const std::size_t lineEnd =
			lineBreak == std::string::npos ? block.text.size() : lineBreak;
		const std::size_t from = std::max(begin, lineStart);
		const std::size_t to = std::min(end, lineEnd);
		if (from < to) {
			const glm::fvec2 prefix =
				measurer(block.text.substr(lineStart, from - lineStart), block.attributes);
			const glm::fvec2 selected =
				measurer(block.text.substr(lineStart, to - lineStart), block.attributes);
			Lotte::Gui::ColouredQuad plate;
			plate.topLeft = glm::fvec2(textLeft + prefix.x, textTop + float(line) * lineHeight);
			plate.bottomRight =
				glm::fvec2(textLeft + selected.x, plate.topLeft.y + lineHeight);
			plate.colour = block.selectionColour;
			renderer.render(plate);
		}
		if (lineBreak == std::string::npos) {
			break;
		}
		lineStart = lineBreak + 1;
	}
}

Lotte::Gui::TextPainter GuiScene::textPainter()
{
	// The painter *collects* the block and draws the one thing that has to be immediate: the
	// selection plate. Text is laid out and uploaded by the text pass, which runs before the frame
	// opens (see `drawTextBlock`), but a plate is an ordinary quad and belongs to this pass.
	return [this](const Lotte::Gui::TextBlock& block, Lotte::Gui::GuiRenderer& renderer) {
		paintSelection(block, renderer);
		drawTextBlock(block);
	};
}

void GuiScene::drawTextBlock(const Lotte::Gui::TextBlock& block)
{
	if (block.text.empty()) return;
	PaintedText painted;
	painted.text = block.text;
	painted.attributes = block.attributes;
	painted.topLeft = glm::min(block.topLeft, block.bottomRight);
	painted.bottomRight = glm::max(block.topLeft, block.bottomRight);
	painted.selection = block.selection;
	painted.selectionColour = block.selectionColour;
	switch (block.align) {
		case Lotte::Gui::LabelAlign::Left: painted.align = LabelAlign::Left; break;
		case Lotte::Gui::LabelAlign::Centre: painted.align = LabelAlign::Centre; break;
		case Lotte::Gui::LabelAlign::Right: painted.align = LabelAlign::Right; break;
	}
	paintedText.push_back(std::move(painted));
}

void GuiScene::beginTextFrame()
{
	transientLabels.clear();
	// The dump half of this frame: what was painted, kept before the queue is cleared, so
	// `--headless` can describe the screen without reading the GPU.
	paintedLastFrame.clear();
	paintedLastFrame.reserve(paintedText.size());
	for (const PaintedText& painted : paintedText) {
		PaintedTextInfo info;
		info.text = painted.text;
		info.topLeft = glm::min(painted.topLeft, painted.bottomRight);
		info.bottomRight = glm::max(painted.topLeft, painted.bottomRight);
		info.selection = painted.selection;
		paintedLastFrame.push_back(std::move(info));
	}
	const float pixelScale = canvasViewport
		? canvasViewport->scale() * canvasViewport->displayScale().text
		: 1.0f;
	transientLabels.reserve(paintedText.size());

	// The popup's own captions are the *tail* of the block list (the popup is drawn last), so they
	// are built after the page's and therefore painted over it. The page prefix is kept here and
	// filtered against the overlay by actual glyph bounds in `renderText`, after layout.
	const std::size_t split = std::min(overlayTextStart, paintedText.size());
	transientOverlayStart = split;
	for (std::size_t index = 0; index < paintedText.size(); ++index) {
		const PaintedText& painted = paintedText[index];
		auto label = std::make_shared<ScriptLabel>(painted.text, painted.attributes);
		label->setBox(painted.topLeft, painted.bottomRight);
		label->setAlign(painted.align);
		label->setPixelScale(pixelScale);
		transientLabels.push_back(std::move(label));
	}
	paintedText.clear();
	overlayTextStart = 0;
}

void GuiScene::forEachLabel(const std::function<void(const LabelPtr&)>& visit) const
{
	for (const LabelPtr& label : labels) visit(label);
	for (const LabelPtr& label : transientLabels) visit(label);
}

Lotte::Gui::TextInput* GuiScene::focusedTextInput() const
{
	Lotte::Gui::TextInput* found = nullptr;
	// Depth-first over the renderable tree: a spin box owns its editor without registering it.
	std::function<void(const Lotte::Gui::Renderable&)> visit =
		[&](const Lotte::Gui::Renderable& node) {
			if (found != nullptr) return;
			if (const auto* input = dynamic_cast<const Lotte::Gui::TextInput*>(&node)) {
				if (input->hasFocus()) {
					found = const_cast<Lotte::Gui::TextInput*>(input);
					return;
				}
			}
			node.iterateOverChildren(
				[&](const Lotte::Gui::Renderable& child) { visit(child); });
		};
	for (const auto& widget : buttons) {
		if (widget && found == nullptr) visit(*widget);
	}
	return found;
}

bool GuiScene::handleKeyEvent(const Lotte::Gui::KeyEvent& event)
{
	if (toolTipWidget) {
		toolTipWidget->hide();
	}
	// An open popup is modal for the keyboard: while a drop-down is down, the arrows, Enter and
	// Escape are the list's, and a key it does not want must not reach the field that was being
	// edited before it opened.
	if (popupWidget->isOpen() && popupWidget->keyPress(event)) {
		return true;
	}
	// Alt+letter and F10 belong to the bar even when the focus is in a field: that is the whole
	// point of a mnemonic. The popup above had the first refusal, so Alt+O inside an open File menu
	// reached the row, not the bar's sibling titles.
	if (event.pressed
		&& (Lotte::Gui::hasModifier(event.modifiers, Lotte::Gui::KeyModifier::Alt)
			|| event.code == Lotte::Gui::KeyCode::F10)) {
		if (Lotte::Gui::MenuBar* bar = findMenuBar(root)) {
			if (bar->keyPress(event)) {
				return true;
			}
		}
	}
	// With a menu down, a Left/Right the menu itself declined moves to the neighbouring title.
	if (event.pressed
		&& (event.code == Lotte::Gui::KeyCode::Left
			|| event.code == Lotte::Gui::KeyCode::Right)) {
		if (Lotte::Gui::MenuBar* bar = findMenuBar(root)) {
			if ((bar->openIndex() >= 0 || bar->isOverflowOpen()) && bar->keyPress(event)) {
				return true;
			}
		}
	}
	// A popup that declined the key closed itself and stepped out of the way; the key carries on to
	// the focus chain, which is what makes Tab leave a drop-down instead of being swallowed by it.
	// Everything else is the focus chain's: Tab and Shift+Tab move it, and a key the focused widget
	// does not take falls through to the activation keys.
	syncFocusRoots();
	return focusRouter.keyPress(event);
}

glm::fvec4 GuiScene::popupOverlay() const
{
	glm::fvec2 minimum(0.0f);
	glm::fvec2 maximum(-1.0f);
	bool first = true;
	const auto include = [&](const Lotte::Gui::Widget& level) {
		const glm::fvec2 levelMin = glm::min(level.topLeft(), level.bottomRight());
		const glm::fvec2 levelMax = glm::max(level.topLeft(), level.bottomRight());
		minimum = first ? levelMin : glm::min(minimum, levelMin);
		maximum = first ? levelMax : glm::max(maximum, levelMax);
		first = false;
	};
	if (popupWidget && popupWidget->isOpen()) {
		for (const std::shared_ptr<Lotte::Gui::Widget>& level : popupWidget->contents()) {
			if (level) {
				include(*level);
			}
		}
	}
	// A tooltip is drawn above the pop-up host, so page captions under it have to be dropped from
	// the text pass as well; its own caption is the last block and is never dropped.
	if (toolTipWidget && toolTipWidget->isShown()) {
		include(*toolTipWidget);
	}
	return glm::fvec4(minimum.x, minimum.y, maximum.x, maximum.y);
}

void GuiScene::syncFocusRoots()
{
	Lotte::Gui::FocusRouter::Roots roots;
	roots.reserve(buttons.size());
	for (const auto& widget : buttons) {
		if (widget) roots.push_back(widget.get());
	}
	focusRouter.setRoots(std::move(roots));
}

bool GuiScene::handleTextInput(std::string_view text)
{
	Lotte::Gui::TextInput* input = focusedTextInput();
	if (input == nullptr || text.empty()) return false;
	if (toolTipWidget) {
		toolTipWidget->hide();
	}
	input->insertText(text);
	return true;
}

void GuiScene::update(float deltaSeconds)
{
	Lotte::Gui::layoutTree(root);
	if (toolTipWidget) {
		toolTipWidget->tick(deltaSeconds);
	}
	std::function<void(Lotte::Gui::Renderable&)> visit = [&](Lotte::Gui::Renderable& node) {
		if (auto* input = dynamic_cast<Lotte::Gui::TextInput*>(&node)) {
			input->tick(deltaSeconds);
		}
		node.iterateOverChildren([&](Lotte::Gui::Renderable& child) { visit(child); });
	};
	for (const auto& widget : buttons) {
		if (widget) visit(*widget);
	}
}

void GuiScene::render(Lotte::Gui::GuiRenderer& renderer)
{
	// The page background is the theme's stone tile, repeated at its native pixel size. It is
	// drawn before every widget and skipped under a modal cover (the loading screen paints its
	// own opaque backdrop, and the 3D scene does not render the interface at all).
	if (!backgroundAtlas_.empty() && loadingOverlay == nullptr) {
		const auto found = atlases.find(backgroundAtlas_);
		if (found != atlases.end() && found->second.texture && found->second.texture->isValid()) {
			const glm::fvec2 window = canvasViewport ? canvasViewport->resolution()
				: glm::fvec2(1.0f);
			const glm::fvec2 tile = glm::max(found->second.pixelSize, glm::fvec2(1.0f));
			Lotte::Gui::GuiTextureBinding binding;
			binding.texture = found->second.texture->handle();
			for (float y = 0.0f; y < window.y; y += tile.y) {
				for (float x = 0.0f; x < window.x; x += tile.x) {
					const float width = std::min(tile.x, window.x - x);
					const float height = std::min(tile.y, window.y - y);
					if (width <= 0.0f || height <= 0.0f)
						continue;
					Lotte::Gui::ColouredTexturedQuad quad;
					quad.topLeft = glm::fvec2(x, y);
					quad.bottomRight = glm::fvec2(x + width, y + height);
					quad.uv[0] = glm::fvec2(0.0f);
					quad.uv[1] = glm::fvec2(width / tile.x, height / tile.y);
					quad.binding = binding;
					// Darken the tile so the gold captions and stone buttons keep their contrast.
					quad.colour = glm::fvec4(0.52f, 0.56f, 0.64f, 1.0f);
					renderer.render(quad);
				}
			}
		}
	}
	Lotte::Gui::RenderList list;
	// The root itself is part of the list; its `render()` is a no-op by design.
	bool ringDrawn = false;
	syncFocusRoots();
	root.updateRenderList(list, 0, true, false);
	for (const auto& [zIndex, node] : list) {
		(void)zIndex;
		if (node == nullptr) {
			continue;
		}
		if (node == popupWidget.get()) {
			// The popup is drawn last, and the text its content paints is the tail of this frame's
			// block list. `beginTextFrame` uses that boundary to draw the popup's own captions after
			// the page's, which is what keeps a drop-down above the words it covers.
			// The focus ring belongs to the page, so it goes down before the popup does.
			focusRouter.renderFocusRing(renderer);
			ringDrawn = true;
			overlayTextStart = paintedText.size();
		}
		node->render(renderer);
	}
	if (!ringDrawn) {
		focusRouter.renderFocusRing(renderer);
	}
}

} // namespace Sandbox
