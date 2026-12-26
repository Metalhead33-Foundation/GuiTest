#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

bool rectContains(const Gfx::PixelRect& rect, const glm::fvec2& point) noexcept
{
	return rect.width > 0.0f && rect.height > 0.0f
		&& point.x >= rect.x && point.x <= rect.right()
		&& point.y >= rect.y && point.y <= rect.bottom();
}

void drawSolidRect(GuiRenderer& renderer, const glm::fvec2& tl, const glm::fvec2& br,
				   const glm::fvec4& colour)
{
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	ColouredQuad quad;
	quad.topLeft = tl;
	quad.bottomRight = br;
	quad.colour = colour;
	renderer.render(quad);
}

void drawFrameOutline(GuiRenderer& renderer, const glm::fvec2& tl, const glm::fvec2& br,
					  float thickness, const glm::fvec4& colour)
{
	const float t = std::max(1.0f, thickness);
	drawSolidRect(renderer, tl, glm::fvec2(br.x, tl.y + t), colour);
	drawSolidRect(renderer, glm::fvec2(tl.x, br.y - t), br, colour);
	drawSolidRect(renderer, tl, glm::fvec2(tl.x + t, br.y), colour);
	drawSolidRect(renderer, glm::fvec2(br.x - t, tl.y), br, colour);
}

} // namespace

WindowFrame::WindowFrame()
{
	setFlag(true, WidgetStateFlag::Enabled);
	titleLabel_.setAlign(LabelAlign::Left);
}

WindowFrame::WindowFrame(std::string title)
	: WindowFrame()
{
	setTitle(std::move(title));
}

void WindowFrame::setTitle(std::string value)
{
	titleLabel_.setText(std::move(value));
}

void WindowFrame::setTextPainter(TextPainter painter)
{
	titleLabel_.setPainter(std::move(painter));
}

void WindowFrame::setWindowFrameStyle(const WindowFrameStyle& value)
{
	style_ = value;
	style_.titleBarHeight = std::max(12.0f, style_.titleBarHeight);
	style_.borderThickness = std::max(1.0f, style_.borderThickness);
	style_.buttonSize = std::max(8.0f, style_.buttonSize);
	layoutContent();
}

void WindowFrame::setMinimumSize(glm::fvec2 value) noexcept
{
	minimumSize_ = glm::max(value, glm::fvec2(0.0f));
}

void WindowFrame::setMaximumSize(glm::fvec2 value) noexcept
{
	maximumSize_ = glm::max(value, glm::fvec2(0.0f));
}

void WindowFrame::setCollapsed(bool value)
{
	if (collapsed_ == value) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	collapsed_ = value;
	if (collapsed_) {
		expandedHeight_ = br.y - tl.y;
		activeResizeEdges_ = WindowResizeEdge::None;
		const float barH = std::max(style_.titleBarHeight, 12.0f);
		setPosition(tl, glm::fvec2(br.x, tl.y + barH));
	} else {
		const float targetH = std::max(expandedHeight_,
			std::max(minimumSize_.y, style_.titleBarHeight + style_.contentPadding * 2.0f));
		setPosition(tl, glm::fvec2(br.x, tl.y + targetH));
		layoutContent();
	}
	collapsedChanged.emit(this, collapsed_);
}

void WindowFrame::setContent(std::shared_ptr<Widget> widget)
{
	content_ = std::move(widget);
	layoutContent();
}

void WindowFrame::bringToFront()
{
	if (zOrderHost_ != nullptr) {
		zOrderHost_->bringToFront(this);
	}
	active_ = true;
	activated.emit(this);
}

Gfx::PixelRect WindowFrame::titleBarRect() const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float width = std::max(0.0f, br.x - tl.x);
	const float height = std::min(std::max(0.0f, br.y - tl.y), style_.titleBarHeight);
	return Gfx::PixelRect { tl.x, tl.y, width, height };
}

Gfx::PixelRect WindowFrame::closeButtonRect() const noexcept
{
	if (!closable_) {
		return {};
	}
	const Gfx::PixelRect bar = titleBarRect();
	const float side = std::min(style_.buttonSize, std::max(0.0f, bar.height - 4.0f));
	if (side <= 0.0f || bar.width < side + 4.0f) {
		return {};
	}
	const float x = bar.right() - side - 4.0f;
	const float y = bar.y + (bar.height - side) * 0.5f;
	return Gfx::PixelRect { x, y, side, side };
}

Gfx::PixelRect WindowFrame::clientRect() const noexcept
{
	if (collapsed_) {
		return {};
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float pad = std::max(0.0f, style_.contentPadding);
	const float left = tl.x + pad;
	const float top = tl.y + style_.titleBarHeight + pad;
	const float right = br.x - pad;
	const float bottom = br.y - pad;
	return Gfx::PixelRect { left, top, std::max(0.0f, right - left),
							std::max(0.0f, bottom - top) };
}

WindowResizeEdge WindowFrame::hitTestResizeEdge(const glm::fvec2& point) const noexcept
{
	if (!resizable_ || collapsed_) {
		return WindowResizeEdge::None;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float grab = std::max(2.0f, style_.borderThickness);
	if (point.x < tl.x - grab || point.x > br.x + grab
		|| point.y < tl.y - grab || point.y > br.y + grab) {
		return WindowResizeEdge::None;
	}
	WindowResizeEdge edges = WindowResizeEdge::None;
	if (std::abs(point.x - tl.x) <= grab) {
		edges = edges | WindowResizeEdge::Left;
	} else if (std::abs(point.x - br.x) <= grab) {
		edges = edges | WindowResizeEdge::Right;
	}
	if (std::abs(point.y - tl.y) <= grab) {
		edges = edges | WindowResizeEdge::Top;
	} else if (std::abs(point.y - br.y) <= grab) {
		edges = edges | WindowResizeEdge::Bottom;
	}
	return edges;
}

PointerCursor WindowFrame::cursorForEdge(WindowResizeEdge edges) noexcept
{
	const bool left = hasResizeEdge(edges, WindowResizeEdge::Left);
	const bool right = hasResizeEdge(edges, WindowResizeEdge::Right);
	const bool top = hasResizeEdge(edges, WindowResizeEdge::Top);
	const bool bottom = hasResizeEdge(edges, WindowResizeEdge::Bottom);
	if ((left && top) || (right && bottom)) {
		return PointerCursor::ResizeNwSe;
	}
	if ((right && top) || (left && bottom)) {
		return PointerCursor::ResizeNeSw;
	}
	if (left || right) {
		return PointerCursor::ResizeHorizontal;
	}
	if (top || bottom) {
		return PointerCursor::ResizeVertical;
	}
	return PointerCursor::Arrow;
}

void WindowFrame::layoutContent()
{
	if (!content_ || collapsed_) {
		return;
	}
	const Gfx::PixelRect client = clientRect();
	content_->setPosition(glm::fvec2(client.x, client.y),
						  glm::fvec2(client.right(), client.bottom()));
}

AccessibleInfo WindowFrame::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = AccessibleRole::Window;
	info.name = title();
	return info;
}

bool WindowFrame::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
						  std::uint8_t clicks)
{
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (button == 1 && state == 1) {
		bringToFront();
		const Gfx::PixelRect closeRect = closeButtonRect();
		if (closable_ && rectContains(closeRect, offset)) {
			closePressed_ = true;
			setFlag(true, WidgetStateFlag::Clicked);
			return true;
		}
		const WindowResizeEdge edges = hitTestResizeEdge(offset);
		if (edges != WindowResizeEdge::None) {
			activeResizeEdges_ = edges;
			resizeStartPointer_ = offset;
			resizeStartMin_ = glm::min(topLeft(), bottomRight());
			resizeStartMax_ = glm::max(topLeft(), bottomRight());
			hoverCursor_ = cursorForEdge(edges);
			setFlag(true, WidgetStateFlag::Clicked);
			return true;
		}
		if (movable_ && rectContains(titleBarRect(), offset)) {
			draggingMove_ = true;
			moveOffset_ = offset - glm::min(topLeft(), bottomRight());
			hoverCursor_ = PointerCursor::ResizeAll;
			setFlag(true, WidgetStateFlag::Clicked);
			return true;
		}
		if (!collapsed_ && content_ && content_->visible() && content_->contains(offset)) {
			return content_->onClick(offset, button, state, clicks);
		}
		return contains(offset);
	}
	if (button == 1 && state == 0) {
		const bool wasClosePressed = closePressed_;
		const bool wasDragging = draggingMove_ || activeResizeEdges_ != WindowResizeEdge::None;
		closePressed_ = false;
		draggingMove_ = false;
		activeResizeEdges_ = WindowResizeEdge::None;
		setFlag(false, WidgetStateFlag::Clicked);
		hoverCursor_ = cursorForEdge(hitTestResizeEdge(offset));
		if (wasClosePressed) {
			if (closable_ && rectContains(closeButtonRect(), offset)) {
				closeRequested.emit(this);
			}
			return true;
		}
		if (wasDragging) {
			return true;
		}
		if (!collapsed_ && content_ && content_->visible() && content_->contains(offset)) {
			return content_->onClick(offset, button, state, clicks);
		}
	}
	return false;
}

void WindowFrame::onPointerMove(const glm::fvec2& offset)
{
	if (draggingMove_) {
		const glm::fvec2 size = glm::max(topLeft(), bottomRight())
			- glm::min(topLeft(), bottomRight());
		glm::fvec2 nextTopLeft = offset - moveOffset_;
		if (workspaceBounds_.has_value()) {
			const Gfx::PixelRect& ws = *workspaceBounds_;
			const float maxX = std::max(ws.x, ws.right() - size.x);
			const float maxY = std::max(ws.y, ws.bottom() - size.y);
			nextTopLeft.x = std::clamp(nextTopLeft.x, ws.x, maxX);
			nextTopLeft.y = std::clamp(nextTopLeft.y, ws.y, maxY);
		}
		setPosition(nextTopLeft, nextTopLeft + size);
		layoutContent();
		moved.emit(this, nextTopLeft);
		return;
	}
	if (activeResizeEdges_ != WindowResizeEdge::None) {
		const glm::fvec2 delta = offset - resizeStartPointer_;
		glm::fvec2 nextMin = resizeStartMin_;
		glm::fvec2 nextMax = resizeStartMax_;

		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Left)) {
			nextMin.x += delta.x;
		}
		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Right)) {
			nextMax.x += delta.x;
		}
		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Top)) {
			nextMin.y += delta.y;
		}
		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Bottom)) {
			nextMax.y += delta.y;
		}

		if (workspaceBounds_.has_value()) {
			const Gfx::PixelRect& ws = *workspaceBounds_;
			nextMin.x = std::max(nextMin.x, ws.x);
			nextMin.y = std::max(nextMin.y, ws.y);
			nextMax.x = std::min(nextMax.x, ws.right());
			nextMax.y = std::min(nextMax.y, ws.bottom());
		}

		const float minW = std::max(minimumSize_.x, style_.buttonSize + 24.0f);
		const float minH = std::max(minimumSize_.y, style_.titleBarHeight + style_.contentPadding * 2.0f);
		const float maxW = maximumSize_.x > 0.0f ? maximumSize_.x : 1.0e9f;
		const float maxH = maximumSize_.y > 0.0f ? maximumSize_.y : 1.0e9f;

		const float width = std::clamp(nextMax.x - nextMin.x, minW, maxW);
		const float height = std::clamp(nextMax.y - nextMin.y, minH, maxH);
		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Left)) {
			nextMin.x = nextMax.x - width;
		} else {
			nextMax.x = nextMin.x + width;
		}
		if (hasResizeEdge(activeResizeEdges_, WindowResizeEdge::Top)) {
			nextMin.y = nextMax.y - height;
		} else {
			nextMax.y = nextMin.y + height;
		}
		setPosition(nextMin, nextMax);
		layoutContent();
		resized.emit(this, nextMax - nextMin);
		return;
	}

	closeHovered_ = closable_ && rectContains(closeButtonRect(), offset);
	const WindowResizeEdge edges = hitTestResizeEdge(offset);
	hoverCursor_ = cursorForEdge(edges);
	if (!collapsed_ && content_ && content_->visible() && rectContains(clientRect(), offset)) {
		content_->onPointerMove(offset);
	}
}

void WindowFrame::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());

	if (!collapsed_) {
		if (themedTheme_ != nullptr) {
			if (const std::optional<ThemeSkin> bg = themedTheme_->skin(ThemeElement::WindowBackground, state())) {
				drawSkin(renderer, *bg, tl, br);
			} else {
				drawSolidRect(renderer, tl, br, style_.background);
			}
		} else {
			drawSolidRect(renderer, tl, br, style_.background);
		}
	}

	const Gfx::PixelRect bar = titleBarRect();
	const glm::fvec2 barTl(bar.x, bar.y);
	const glm::fvec2 barBr(bar.right(), bar.bottom());
	if (themedTheme_ != nullptr) {
		if (const std::optional<ThemeSkin> barSkin = themedTheme_->skin(ThemeElement::WindowTitleBar, state())) {
			drawSkin(renderer, *barSkin, barTl, barBr);
		} else {
			drawSolidRect(renderer, barTl, barBr, active_ ? style_.titleBarActive : style_.titleBar);
		}
	} else {
		drawSolidRect(renderer, barTl, barBr, active_ ? style_.titleBarActive : style_.titleBar);
	}

	const Gfx::PixelRect closeRect = closeButtonRect();
	const float titleRight = closable_ && closeRect.width > 0.0f ? closeRect.x - 4.0f : barBr.x - 6.0f;
	titleLabel_.setPosition(glm::fvec2(barTl.x + 8.0f, barTl.y + 2.0f),
							glm::fvec2(std::max(barTl.x + 8.0f, titleRight), barBr.y - 2.0f));
	titleLabel_.render(renderer);

	if (closable_ && closeRect.width > 0.0f) {
		const glm::fvec2 ctl(closeRect.x, closeRect.y);
		const glm::fvec2 cbr(closeRect.right(), closeRect.bottom());
		drawSolidRect(renderer, ctl, cbr,
					  (closeHovered_ || closePressed_) ? style_.closeButtonHover : style_.closeButton);
		ColouredLine diag1;
		diag1.position[0] = ctl + glm::fvec2(4.0f);
		diag1.position[1] = cbr - glm::fvec2(4.0f);
		diag1.thickness = 1.5f;
		diag1.colour = style_.closeGlyph;
		ColouredLine diag2 = diag1;
		diag2.position[0] = glm::fvec2(cbr.x - 4.0f, ctl.y + 4.0f);
		diag2.position[1] = glm::fvec2(ctl.x + 4.0f, cbr.y - 4.0f);
		renderer.render(diag1);
		renderer.render(diag2);
	}

	drawFrameOutline(renderer, tl, br, 1.0f, style_.border);

	if (!collapsed_ && content_ && content_->visible()) {
		layoutContent();
		const Gfx::PixelRect client = clientRect();
		if (client.width > 0.0f && client.height > 0.0f) {
			const bool clipped = renderer.supportsClipping();
			if (clipped) {
				renderer.pushClip(client);
			}
			content_->render(renderer);
			if (clipped) {
				renderer.popClip();
			}
		}
	}
}

void WindowFrame::iterateOverChildren(const ChildIterator& iterator)
{
	if (!collapsed_ && content_) {
		iterator(*content_);
	}
}

void WindowFrame::iterateOverChildren(const ConstChildIterator& iterator) const
{
	if (!collapsed_ && content_) {
		iterator(*content_);
	}
}

void WindowFrame::timedUpdate(float)
{
}

} // namespace Gui
} // namespace Lotte
