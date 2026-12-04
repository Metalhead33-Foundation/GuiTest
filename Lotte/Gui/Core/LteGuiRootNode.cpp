#include "Lotte/Gui/Core/LteGuiRootNode.hpp"
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

RootNode::RootNode() = default;

void RootNode::addChild(ChildPtr child)
{
	if (!child) return;
	const auto existing = std::find(children_.begin(), children_.end(), child);
	if (existing == children_.end()) {
		if (auto* widget = dynamic_cast<Widget*>(child.get())) {
			widget->setParent(this);
		}
		child->setParentNode(this);
		children_.push_back(std::move(child));
	}
}

bool RootNode::removeChild(const Renderable* child)
{
	const auto existing = std::find_if(children_.begin(), children_.end(),
									   [child](const ChildPtr& candidate) {
										   return candidate.get() == child;
									   });
	if (existing == children_.end()) return false;
	if (*existing) {
		if (auto* widget = dynamic_cast<Widget*>(existing->get())) {
			widget->setParent(nullptr);
		}
		(*existing)->setParentNode(nullptr);
	}
	children_.erase(existing);
	return true;
}

void RootNode::clearChildren()
{
	for (const ChildPtr& child : children_) {
		if (child) {
			if (auto* widget = dynamic_cast<Widget*>(child.get())) {
				widget->setParent(nullptr);
			}
			child->setParentNode(nullptr);
		}
	}
	children_.clear();
}

int RootNode::indexOf(const Renderable* child) const
{
	for (std::size_t index = 0; index < children_.size(); ++index) {
		if (children_[index].get() == child) {
			return int(index);
		}
	}
	return -1;
}

bool RootNode::moveChild(int from, int to)
{
	if (from < 0 || from >= int(children_.size()) || to < 0 || to >= int(children_.size())
		|| from == to) {
		return false;
	}
	ChildPtr child = std::move(children_[std::size_t(from)]);
	children_.erase(children_.begin() + from);
	children_.insert(children_.begin() + to, std::move(child));
	return true;
}

bool RootNode::bringToFront(const Renderable* child)
{
	const int index = indexOf(child);
	return index >= 0 && moveChild(index, int(children_.size()) - 1);
}

bool RootNode::sendToBack(const Renderable* child)
{
	const int index = indexOf(child);
	return index >= 0 && moveChild(index, 0);
}

bool RootNode::raiseChild(const Renderable* child)
{
	const int index = indexOf(child);
	return index >= 0 && index + 1 < int(children_.size()) && moveChild(index, index + 1);
}

bool RootNode::lowerChild(const Renderable* child)
{
	const int index = indexOf(child);
	return index >= 0 && index > 0 && moveChild(index, index - 1);
}


void RootNode::render(GuiRenderer& renderer)
{
	(void)renderer;
}

bool RootNode::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	return false;
}

void RootNode::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

void RootNode::iterateOverChildren(const ChildIterator& iterator)
{
	for (const ChildPtr& child : children_) iterator(*child);
}

void RootNode::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const ChildPtr& child : children_) iterator(*child);
}

} // namespace Gui
} // namespace Lotte
