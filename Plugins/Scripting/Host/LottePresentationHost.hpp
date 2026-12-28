#ifndef MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
#define MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
/**
 * @file LottePresentationHost.hpp
 * @brief Header-only Q3-`cgame`/`ui`-style facade exposing high-level `Lotte` handles to scripts and Wasm.
 *
 * Strictly header-only so `libMhScripting*.so` carries zero link dependency on `Lotte`.
 * Covers:
 * - **2D GUI & Text**: `.lgui` binary/text layout loading, `ScreenStack`, `HudLayout`,
 *   `WorldHud`, MML label updates, and named custom GUI shader effect lookup/params.
 * - **3D Scene**: `SceneNode` handles (position, rotation, scale, visibility), `Camera`
 *   controls, CPU `ScenePickVisitor` ray queries, `SceneAnimation` clip parameters,
 *   named mesh/material/shader/skybox/light hooks, and `DebugDrawBuffer` primitives.
 *
 * Keeps all of Kaldi (`GfxOp`, `CommandBuffer`, `Device`, `ResourceFactory`, raw GPU
 * handles) strictly native per `Plugins/Scripting/README.md`.
 */
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteDebugDraw.hpp>
#include <Lotte/Gui/Core/LteGuiLayoutFormat.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Lotte/Gui/Core/LteHudLayout.hpp>
#include <Lotte/Gui/Core/LteScreenStack.hpp>
#include <Lotte/Gui/Core/LteWorldHud.hpp>
#include <Lotte/Scene/LteSceneAnimation.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteScenePicking.hpp>
#include <Scripting/Binary/SandboxIoGuard.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Mh::Scripting::Host::LottePresentation {

/** @brief Non-owning host pointers and asset hooks backing the `LottePresentation` script module. */
struct Context {
	/** @brief Optional 3D scene graph. */
	Lotte::Scene::SceneGraph* sceneGraph = nullptr;
	/** @brief Optional GUI screen stack. */
	Lotte::Gui::ScreenStack* screenStack = nullptr;
	/** @brief Optional GUI renderer (used for `findCustomEffect()` lookup). */
	Lotte::Gui::GuiRenderer* guiRenderer = nullptr;
	/** @brief Optional CPU immediate-mode 3D debug-draw accumulator. */
	Lotte::Gfx::DebugDrawBuffer* debugDraw = nullptr;
	/** @brief Optional virtual filesystem used for sandboxed `.lgui` loading. */
	Elv::Io::System* fileSystem = nullptr;
	/** @brief Optional active 3D camera. */
	Lotte::Gfx::Camera* camera = nullptr;
	/** @brief Optional GUI viewport used by `HudLayout` and `WorldHud` helpers. */
	Lotte::Gui::GuiViewport* viewport = nullptr;
	/** @brief Optional scene animation manager. */
	Lotte::Scene::SceneAnimationManager* animations = nullptr;
	/** @brief Optional named animation clips exposed for weight/speed/loop control. */
	std::map<std::string, std::shared_ptr<Lotte::Scene::SceneAnimation>> namedAnimations;
	/** @brief Optional hook updating a named scalar parameter on a custom GUI shader effect. */
	std::function<bool(std::string_view effectName, std::string_view paramName, float value)> onCustomEffectParam;
	/** @brief Optional hook updating an MML label by id. */
	std::function<bool(std::string_view labelId, std::string_view mmlText)> onSetMmlLabelText;
	/** @brief Optional hook assigning a mesh asset (validated virtual path) to a scene node. */
	std::function<bool(std::uint64_t nodeId, std::string_view virtualPath)> onAssignNodeMesh;
	/** @brief Optional hook assigning a named material or custom shader library entry to a node. */
	std::function<bool(std::uint64_t nodeId, std::string_view materialOrShaderName)> onAssignNodeMaterial;
	/** @brief Optional hook switching the active skybox by name. */
	std::function<bool(std::string_view skyboxName)> onSetSkybox;
	/** @brief Optional hook updating a named light's intensity. */
	std::function<bool(std::string_view lightName, float intensity)> onSetLightIntensity;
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

namespace detail {

inline bool parseViewportAnchor(std::string_view name, Lotte::Gui::ViewportAnchor& out) noexcept
{
	using Lotte::Gui::ViewportAnchor;
	if (name == "topLeft") { out = ViewportAnchor::TopLeft; return true; }
	if (name == "topCenter") { out = ViewportAnchor::TopCenter; return true; }
	if (name == "topRight") { out = ViewportAnchor::TopRight; return true; }
	if (name == "centerLeft") { out = ViewportAnchor::CenterLeft; return true; }
	if (name == "center") { out = ViewportAnchor::Center; return true; }
	if (name == "centerRight") { out = ViewportAnchor::CenterRight; return true; }
	if (name == "bottomLeft") { out = ViewportAnchor::BottomLeft; return true; }
	if (name == "bottomCenter") { out = ViewportAnchor::BottomCenter; return true; }
	if (name == "bottomRight") { out = ViewportAnchor::BottomRight; return true; }
	if (name == "topStretch") { out = ViewportAnchor::TopStretch; return true; }
	if (name == "bottomStretch") { out = ViewportAnchor::BottomStretch; return true; }
	if (name == "leftStretch") { out = ViewportAnchor::LeftStretch; return true; }
	if (name == "rightStretch") { out = ViewportAnchor::RightStretch; return true; }
	if (name == "fill") { out = ViewportAnchor::Fill; return true; }
	return false;
}

inline Lotte::Gfx::PixelRect resolveHud(std::string_view anchorName,
										float width,
										float height,
										float offsetX,
										float offsetY)
{
	const Context* c = activeHost();
	if (c == nullptr || c->viewport == nullptr) {
		return Lotte::Gfx::PixelRect{};
	}
	Lotte::Gui::HudPlacement placement;
	Lotte::Gui::ViewportAnchor anchor = Lotte::Gui::ViewportAnchor::TopLeft;
	if (!parseViewportAnchor(anchorName, anchor)) {
		return Lotte::Gfx::PixelRect{};
	}
	placement.anchor = anchor;
	placement.size = glm::fvec2(width, height);
	placement.offset = glm::fvec2(offsetX, offsetY);
	return Lotte::Gui::resolveHudRect(*c->viewport, placement);
}

inline Lotte::Gui::ProjectedHudPoint projectHud(float wx, float wy, float wz)
{
	const Context* c = activeHost();
	if (c == nullptr || c->camera == nullptr || c->viewport == nullptr) {
		return Lotte::Gui::ProjectedHudPoint{};
	}
	const glm::fvec2 res = c->viewport->resolution();
	const Lotte::Gfx::PixelRect rect{ 0.0f, 0.0f, res.x, res.y };
	return Lotte::Gui::projectWorldToHud(glm::fvec3(wx, wy, wz), *c->camera, rect);
}

inline Lotte::Scene::ScenePickResult runRayPick(float ox, float oy, float oz,
												float dx, float dy, float dz)
{
	const Context* c = activeHost();
	if (c == nullptr || c->sceneGraph == nullptr) {
		return Lotte::Scene::ScenePickResult{};
	}
	const glm::fvec3 dir(dx, dy, dz);
	const float len = glm::length(dir);
	if (!(len > 1e-6f)) {
		return Lotte::Scene::ScenePickResult{};
	}
	const Elv::Util::Ray ray{ glm::fvec3(ox, oy, oz), dir / len };
	Lotte::Scene::ScenePickVisitor visitor(ray);
	c->sceneGraph->accept(visitor);
	return visitor.closest();
}

} // namespace detail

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
	/** @brief Returns local X position. */
	double positionX() const noexcept { return node_ ? node_->position().x : 0.0; }
	/** @brief Returns local Y position. */
	double positionY() const noexcept { return node_ ? node_->position().y : 0.0; }
	/** @brief Returns local Z position. */
	double positionZ() const noexcept { return node_ ? node_->position().z : 0.0; }

	/** @brief Sets the node's local double-precision position. */
	void setPosition(double x, double y, double z)
	{
		if (node_) node_->setPosition(glm::dvec3(x, y, z));
	}

	/** @brief Sets the node's local rotation from Euler angles `(pitch, yaw, roll)` in radians. */
	void setRotationEuler(double pitch, double yaw, double roll)
	{
		if (node_) node_->setRotation(glm::dquat(glm::dvec3(pitch, yaw, roll)));
	}

	/** @brief Sets the node's local rotation from quaternion components `(x, y, z, w)`. */
	void setRotationQuat(double x, double y, double z, double w)
	{
		if (node_) node_->setRotation(glm::dquat(w, x, y, z));
	}

	/** @brief Sets the node's local double-precision scale. */
	void setScale(double x, double y, double z)
	{
		if (node_) node_->setScale(glm::dvec3(x, y, z));
	}

private:
	std::shared_ptr<Lotte::Scene::SceneTransform> node_;
};

// ─── 2D GUI & Text ───────────────────────────────────────────────────────────

/** @brief Loads a sandboxed binary or text `.lgui` document and returns its root widget count (`-1` on error). */
inline std::int32_t loadGuiLayoutRootCount(std::string virtualPath)
{
	Binary::validateSandboxPath(virtualPath);
	const Context* c = activeHost();
	if (c == nullptr || c->fileSystem == nullptr) {
		return -1;
	}
	Elv::Io::sDevice dev = c->fileSystem->openShared(virtualPath.c_str(), Elv::Io::Mode::READ);
	if (!dev || !dev->isValid()) {
		return -1;
	}
	const std::size_t sz = dev->size();
	if (sz >= 4u) {
		char magic[4]{};
		dev->read(magic, 1u, 4u);
		dev->seek(0, Elv::Io::SeekOrigin::SET);
		if (std::memcmp(magic, "LGUI", 4u) == 0) {
			try {
				const auto doc = Lotte::Gui::readGuiLayoutBinary(*dev);
				return static_cast<std::int32_t>(doc.roots.size());
			} catch (...) {
				return -1;
			}
		}
	}
	std::string text(sz, '\0');
	if (sz > 0u) {
		const std::size_t got = dev->read(text.data(), 1u, sz);
		text.resize(got);
	}
	const auto parsed = Lotte::Gui::parseGuiLayoutText(text);
	return parsed.ok ? static_cast<std::int32_t>(parsed.document.roots.size()) : -1;
}

/** @brief Resolves a named custom GUI shader effect to its 1-based id (`0` if unknown). */
inline std::uint32_t findCustomGuiEffect(std::string name)
{
	const Context* c = activeHost();
	if (c == nullptr || c->guiRenderer == nullptr) return 0u;
	return c->guiRenderer->findCustomEffect(name);
}

/** @brief Requests updating a named scalar parameter on a custom GUI shader effect. */
inline bool setCustomGuiEffectParam(std::string effectName, std::string paramName, float value)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onCustomEffectParam) return false;
	return c->onCustomEffectParam(effectName, paramName, value);
}

/** @brief Requests updating an MML caption label identified by @p labelId. */
inline bool setMmlLabelText(std::string labelId, std::string mmlText)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onSetMmlLabelText) return false;
	return c->onSetMmlLabelText(labelId, mmlText);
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

/** @brief Resolves a `HudLayout` anchor and returns its left pixel coordinate. */
inline float resolveHudRectX(std::string anchor, float width, float height, float offsetX, float offsetY)
{
	return detail::resolveHud(anchor, width, height, offsetX, offsetY).x;
}

/** @brief Resolves a `HudLayout` anchor and returns its top pixel coordinate. */
inline float resolveHudRectY(std::string anchor, float width, float height, float offsetX, float offsetY)
{
	return detail::resolveHud(anchor, width, height, offsetX, offsetY).y;
}

/** @brief Resolves a `HudLayout` anchor and returns its pixel width. */
inline float resolveHudRectWidth(std::string anchor, float width, float height, float offsetX, float offsetY)
{
	return detail::resolveHud(anchor, width, height, offsetX, offsetY).width;
}

/** @brief Resolves a `HudLayout` anchor and returns its pixel height. */
inline float resolveHudRectHeight(std::string anchor, float width, float height, float offsetX, float offsetY)
{
	return detail::resolveHud(anchor, width, height, offsetX, offsetY).height;
}

/** @brief Reports whether world position `(wx, wy, wz)` projects inside the active viewport. */
inline bool worldToHudOnScreen(float wx, float wy, float wz)
{
	return detail::projectHud(wx, wy, wz).onScreen;
}

/** @brief Returns the projected HUD X coordinate for world position `(wx, wy, wz)`. */
inline float worldToHudX(float wx, float wy, float wz)
{
	return detail::projectHud(wx, wy, wz).screenPosition.x;
}

/** @brief Returns the projected HUD Y coordinate for world position `(wx, wy, wz)`. */
inline float worldToHudY(float wx, float wy, float wz)
{
	return detail::projectHud(wx, wy, wz).screenPosition.y;
}

/** @brief Computes horizontal signed bearing in radians from camera forward to target. */
inline float relativeBearingRadians(float camX, float camY, float camZ,
									float fwdX, float fwdY, float fwdZ,
									float tgtX, float tgtY, float tgtZ)
{
	return Lotte::Gui::computeRelativeBearingRadians(
		glm::fvec3(camX, camY, camZ),
		glm::fvec3(fwdX, fwdY, fwdZ),
		glm::fvec3(tgtX, tgtY, tgtZ));
}

// ─── 3D Scene, Camera, Picking, Animation, Assets & DebugDraw ────────────────

/** @brief Returns the number of direct root children in the active `SceneGraph`. */
inline std::int32_t rootChildCount()
{
	const Context* c = activeHost();
	if (c == nullptr || c->sceneGraph == nullptr) return 0;
	return static_cast<std::int32_t>(c->sceneGraph->childCount());
}

/** @brief Aims the active 3D `Camera` from `(ex, ey, ez)` toward `(tx, ty, tz)`. */
inline void setCameraLookAt(float ex, float ey, float ez, float tx, float ty, float tz)
{
	Context* c = activeHost();
	if (c == nullptr || c->camera == nullptr) return;
	c->camera->lookAt(glm::vec3(ex, ey, ez), glm::vec3(tx, ty, tz));
}

/** @brief Configures perspective projection on the active 3D `Camera`. */
inline void setCameraPerspective(float fovYRad, float aspect, float nearPlane, float farPlane)
{
	Context* c = activeHost();
	if (c == nullptr || c->camera == nullptr) return;
	c->camera->setPerspective(fovYRad, aspect, nearPlane, farPlane);
}

/** @brief Casts a CPU ray against the active `SceneGraph` and returns the closest hit node id (`0` on miss). */
inline std::uint64_t pickRayNodeId(float ox, float oy, float oz, float dx, float dy, float dz)
{
	const auto res = detail::runRayPick(ox, oy, oz, dx, dy, dz);
	return res.hit ? static_cast<std::uint64_t>(res.node) : 0u;
}

/** @brief Casts a CPU ray against the active `SceneGraph` and returns the closest hit distance (`-1` on miss). */
inline float pickRayDistance(float ox, float oy, float oz, float dx, float dy, float dz)
{
	const auto res = detail::runRayPick(ox, oy, oz, dx, dy, dz);
	return res.hit ? res.distance : -1.0f;
}

/** @brief Returns the number of active or named animation clips. */
inline std::int32_t animationClipCount()
{
	const Context* c = activeHost();
	if (c == nullptr) return 0;
	if (c->animations != nullptr) {
		return static_cast<std::int32_t>(c->animations->size());
	}
	return static_cast<std::int32_t>(c->namedAnimations.size());
}

/** @brief Sets blend weight on a named `SceneAnimation` clip. */
inline bool setAnimationWeight(std::string name, float weight)
{
	Context* c = activeHost();
	if (c == nullptr) return false;
	const auto it = c->namedAnimations.find(name);
	if (it == c->namedAnimations.end() || !it->second) return false;
	it->second->weight = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
	return true;
}

/** @brief Sets playback speed on a named `SceneAnimation` clip. */
inline bool setAnimationSpeed(std::string name, float speed)
{
	Context* c = activeHost();
	if (c == nullptr) return false;
	const auto it = c->namedAnimations.find(name);
	if (it == c->namedAnimations.end() || !it->second) return false;
	it->second->speed = static_cast<double>(speed);
	return true;
}

/** @brief Sets loop mode on a named `SceneAnimation` clip. */
inline bool setAnimationLoop(std::string name, bool loop)
{
	Context* c = activeHost();
	if (c == nullptr) return false;
	const auto it = c->namedAnimations.find(name);
	if (it == c->namedAnimations.end() || !it->second) return false;
	it->second->loop = loop;
	return true;
}

/** @brief Requests assigning a sandboxed `.lmesh`/`.lmodel` virtual path to scene node @p nodeId. */
inline bool assignNodeMesh(std::uint64_t nodeId, std::string virtualPath)
{
	Binary::validateSandboxPath(virtualPath);
	Context* c = activeHost();
	if (c == nullptr || !c->onAssignNodeMesh) return false;
	return c->onAssignNodeMesh(nodeId, virtualPath);
}

/** @brief Requests assigning a named `.lss` material or custom shader library entry to @p nodeId. */
inline bool assignNodeMaterial(std::uint64_t nodeId, std::string materialOrShaderName)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onAssignNodeMaterial) return false;
	return c->onAssignNodeMaterial(nodeId, materialOrShaderName);
}

/** @brief Requests switching the active skybox by name. */
inline bool setSkybox(std::string skyboxName)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onSetSkybox) return false;
	return c->onSetSkybox(skyboxName);
}

/** @brief Requests updating a named light's intensity. */
inline bool setLightIntensity(std::string lightName, float intensity)
{
	Context* c = activeHost();
	if (c == nullptr || !c->onSetLightIntensity) return false;
	return c->onSetLightIntensity(lightName, intensity);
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

/** @brief Queues one wireframe axis-aligned box on the CPU `DebugDrawBuffer`. */
inline void drawDebugBox(float minX, float minY, float minZ,
						 float maxX, float maxY, float maxZ,
						 float r, float g, float b)
{
	Context* c = activeHost();
	if (c == nullptr || c->debugDraw == nullptr) return;
	const Elv::Util::Aabb box{ glm::fvec3(minX, minY, minZ), glm::fvec3(maxX, maxY, maxZ) };
	c->debugDraw->aabb(box, glm::fvec4(r, g, b, 1.0f));
}

/** @brief Clears queued primitives and labels on the CPU `DebugDrawBuffer`. */
inline void clearDebugDraw()
{
	Context* c = activeHost();
	if (c == nullptr || c->debugDraw == nullptr) return;
	c->debugDraw->clear();
}

} // namespace Mh::Scripting::Host::LottePresentation

#endif // MH_SCRIPTING_HOST_LOTTEPRESENTATIONHOST_HPP
