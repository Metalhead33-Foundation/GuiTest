#ifndef MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
#define MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
/**
 * @file LottePresentationHost.hpp
 * @brief Header-only Q3-`cgame`/`ui`-style facade exposing high-level `Lotte` handles to scripts and Wasm.
 *
 * Strictly header-only so `libMhScriptingWasm.so` carries zero link dependency on `Lotte`.
 * Exposes `SceneGraph` node handles, `ScreenStack` queries, named custom GUI effect lookup
 * (`GuiRenderer::findCustomEffect`), and CPU `DebugDrawBuffer` primitives. Keeps all of Kaldi
 * (`GfxOp`, `CommandBuffer`, `Device`, `ResourceFactory`, raw GPU handles) strictly native.
 */
#include <Lotte/GFX/LteDebugDraw.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteScreenStack.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

namespace Mh::Scripting::Host::LottePresentation {

/** @brief Non-owning host pointers backing the `LottePresentation` script module. */
struct Context {
	/** @brief Optional 3D scene graph. */
	Lotte::Scene::SceneGraph* sceneGraph = nullptr;
	/** @brief Optional GUI screen stack. */
	Lotte::Gui::ScreenStack* screenStack = nullptr;
	/** @brief Optional GUI renderer (used for `findCustomEffect()` lookup). */
	Lotte::Gui::GuiRenderer* guiRenderer = nullptr;
	/** @brief Optional CPU immediate-mode 3D debug-draw accumulator. */
	Lotte::Gfx::DebugDrawBuffer* debugDraw = nullptr;
};

/** @brief Returns a mutable reference to the active `LottePresentation` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `LottePresentation` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `LottePresentation` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

/** @brief Handle-backed wrapper around a `Lotte::Scene::SceneTransform` node. */
class SceneNodeHandle {
public:
	/** @brief Creates and attaches a `SceneTransform` named @p name on the active `SceneGraph`. */
	explicit SceneNodeHandle(std::string name)
	{
		Context* c = activeHost();
		if (c == nullptr || c->sceneGraph == nullptr) {
			throw std::runtime_error("LottePresentation.SceneNode: no active SceneGraph");
		}
		node_ = std::make_shared<Lotte::Scene::SceneTransform>(std::move(name));
		c->sceneGraph->addChild(node_);
	}

	/** @brief Returns the node's stable `SceneNodeId`. */
	std::uint64_t nodeId() const noexcept { return node_ ? static_cast<std::uint64_t>(node_->id()) : 0u; }
	/** @brief Returns the node's name. */
	std::string name() const { return node_ ? node_->name() : std::string(); }
	/** @brief Returns whether the node is visible. */
	bool visible() const noexcept { return node_ && node_->visible(); }
	/** @brief Sets whether the node is visible. */
	void setVisible(bool v) noexcept { if (node_) node_->setVisible(v); }

	/** @brief Sets the node's local double-precision position. */
	void setPosition(double x, double y, double z)
	{
		if (node_) node_->setPosition(glm::dvec3(x, y, z));
	}

	/** @brief Sets the node's local double-precision scale. */
	void setScale(double x, double y, double z)
	{
		if (node_) node_->setScale(glm::dvec3(x, y, z));
	}

private:
	std::shared_ptr<Lotte::Scene::SceneTransform> node_;
};

/** @brief Returns the number of direct root children in the active `SceneGraph`. */
inline std::int32_t rootChildCount()
{
	const Context* c = activeHost();
	if (c == nullptr || c->sceneGraph == nullptr) return 0;
	return static_cast<std::int32_t>(c->sceneGraph->childCount());
}

/** @brief Resolves a named custom GUI shader effect to its 1-based id (`0` if unknown). */
inline std::uint32_t findCustomGuiEffect(std::string name)
{
	const Context* c = activeHost();
	if (c == nullptr || c->guiRenderer == nullptr) return 0u;
	return c->guiRenderer->findCustomEffect(name);
}

/** @brief Returns the identifier of the topmost active screen (`""` if stack is empty). */
inline std::string activeScreenId()
{
	const Context* c = activeHost();
	if (c == nullptr || c->screenStack == nullptr || c->screenStack->top() == nullptr) {
		return {};
	}
	return c->screenStack->top()->id;
}

/** @brief Returns the current number of screens on the active `ScreenStack`. */
inline std::int32_t screenDepth()
{
	const Context* c = activeHost();
	if (c == nullptr || c->screenStack == nullptr) return 0;
	return static_cast<std::int32_t>(c->screenStack->depth());
}

/** @brief Pops the topmost screen on the active `ScreenStack`; returns true if one was popped. */
inline bool popScreen()
{
	Context* c = activeHost();
	return c != nullptr && c->screenStack != nullptr && c->screenStack->pop();
}

/** @brief Queues one wireframe line segment on the CPU `DebugDrawBuffer`. */
inline void drawDebugLine(float x0, float y0, float z0, float x1, float y1, float z1,
						  float r, float g, float b)
{
	Context* c = activeHost();
	if (c == nullptr || c->debugDraw == nullptr) return;
	c->debugDraw->line(glm::fvec3(x0, y0, z0), glm::fvec3(x1, y1, z1),
					   glm::fvec4(r, g, b, 1.0f));
}

} // namespace Mh::Scripting::Host::LottePresentation

#endif // MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
