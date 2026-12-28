#ifndef MH_SCRIPTING_LUA_LUACOMPOSITEWIDGET_HPP
#define MH_SCRIPTING_LUA_LUACOMPOSITEWIDGET_HPP
/**
 * @file LuaCompositeWidget.hpp
 * @brief Header-only composite `Lotte::Gui::Widget` backed by `Lua::Delegate`.
 *
 * Implements the Composition shape from `docs/gui/DELEGATION.md` §4 for Lua without
 * linking `Lotte` into `libMhScriptingLua.so`.
 */
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Scripting/Lua/LuaDelegate.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace Mh::Scripting::Lua {

/**
 * @brief Concrete `Lotte::Gui::Widget` forwarding clicks to native children or a Lua `onClick`.
 */
class LuaCompositeWidget final : public Lotte::Gui::Widget {
public:
	/** @brief Optional error reporting callback invoked if `onClick` throws. */
	using ErrorCallback = std::function<void(std::string_view method, std::string_view error)>;

	/**
	 * @brief Constructs a composite rooted at the Lua table/userdata at @p targetIdx.
	 * @param L Active Lua state.
	 * @param targetIdx Stack index of the Lua composite object.
	 * @param onError Optional error sink.
	 */
	LuaCompositeWidget(lua_State* L, int targetIdx, ErrorCallback onError = {})
		: delegate_(L, targetIdx)
		, onError_(std::move(onError))
	{
		setFlag(true, Lotte::Gui::WidgetStateFlag::Enabled);
	}

	/**
	 * @brief Constructs a composite adopting an existing @ref Delegate.
	 * @param delegate Delegate to move in.
	 * @param onError Optional error sink.
	 */
	explicit LuaCompositeWidget(Delegate delegate, ErrorCallback onError = {}) noexcept
		: delegate_(std::move(delegate))
		, onError_(std::move(onError))
	{
		setFlag(true, Lotte::Gui::WidgetStateFlag::Enabled);
	}

	/** @brief Replaces the native child list and updates parent pointers. */
	void setChildren(std::vector<Lotte::Gui::Widget*> children)
	{
		for (Lotte::Gui::Widget* prev : children_) {
			if (prev != nullptr && prev->parent() == this) {
				prev->setParent(nullptr);
			}
		}
		children_ = std::move(children);
		for (Lotte::Gui::Widget* child : children_) {
			if (child != nullptr) {
				child->setParent(this);
			}
		}
	}

	/** @brief Appends a non-null native child widget and sets its parent to this composite. */
	void addChild(Lotte::Gui::Widget* child)
	{
		if (child == nullptr) {
			return;
		}
		child->setParent(this);
		children_.push_back(child);
	}

	/** @brief Removes @p child from this composite and clears its parent pointer if owned. */
	bool removeChild(Lotte::Gui::Widget* child)
	{
		if (child == nullptr) {
			return false;
		}
		const auto it = std::find(children_.begin(), children_.end(), child);
		if (it == children_.end()) {
			return false;
		}
		if (child->parent() == this) {
			child->setParent(nullptr);
		}
		children_.erase(it);
		return true;
	}

	/** @brief Returns the current native child list. */
	const std::vector<Lotte::Gui::Widget*>& children() const noexcept { return children_; }

	/** @brief Releases the rooted Lua delegate before closing `lua_State*`. */
	void releaseDelegate() noexcept { delegate_.release(); }

	/** @brief True while bound to a live Lua object. */
	bool alive() const noexcept { return delegate_.alive(); }

	/** @brief Mutable access to the underlying @ref Delegate. */
	Delegate& delegate() noexcept { return delegate_; }
	/** @brief Read-only access to the underlying @ref Delegate. */
	const Delegate& delegate() const noexcept { return delegate_; }

	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state, std::uint8_t clicks) override
	{
		const glm::fvec2 pos = topLeft() + offset;
		for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(pos)) {
				continue;
			}
			child->onClick(pos - child->topLeft(), button, state, clicks);
			return true;
		}
		if (!delegate_.alive()) {
			return false;
		}
		try {
			return delegate_.callOr<bool>(
				"onClick",
				false,
				static_cast<double>(offset.x),
				static_cast<double>(offset.y),
				static_cast<int>(button),
				static_cast<int>(state),
				static_cast<int>(clicks));
		} catch (const std::exception& e) {
			if (onError_) {
				try {
					onError_("onClick", e.what());
				} catch (...) {
				}
			}
			return false;
		}
	}

	Lotte::Gui::Widget* focusTargetAt(const glm::fvec2& offset) override
	{
		const glm::fvec2 pos = topLeft() + offset;
		for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
			Lotte::Gui::Widget* child = *it;
			if (child == nullptr || child->hidden() || !child->contains(pos)) {
				continue;
			}
			if (auto* target = child->focusTargetAt(pos - child->topLeft())) {
				return target;
			}
		}
		return selectable() ? this : nullptr;
	}

	void render(Lotte::Gui::GuiRenderer&) override {}
	void timedUpdate(float) override {}

	void iterateOverChildren(const ChildIterator& it) override
	{
		for (auto* child : children_) {
			if (child != nullptr) {
				it(*child);
			}
		}
	}

	void iterateOverChildren(const ConstChildIterator& it) const override
	{
		for (const auto* child : children_) {
			if (child != nullptr) {
				it(*child);
			}
		}
	}

private:
	Delegate delegate_;
	ErrorCallback onError_{};
	std::vector<Lotte::Gui::Widget*> children_;
};

} // namespace Mh::Scripting::Lua

#endif // MH_SCRIPTING_LUA_LUACOMPOSITEWIDGET_HPP
