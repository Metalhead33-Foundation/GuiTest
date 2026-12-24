#ifndef LTELAYOUTPASS_HPP
#define LTELAYOUTPASS_HPP
/**
 * @file LteLayoutPass.hpp
 * @brief One recursive layout pass over any render tree.
 *
 * A scene cannot know every container type, so it does not enumerate them: `layoutTree()` asks each
 * `Widget` to lay out its own children and then recurses. The base `Widget::layout()` understands the
 * per-widget `dock()`/`anchors()` properties, which is what lets an arbitrary container participate;
 * a specialised container overrides the hook without the pass needing a branch for it.
 *
 * The pass is idempotent. Containers guard their `setPosition()` calls, so running it every frame is a
 * rectangle comparison rather than a stream of change signals.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>

namespace Lotte {
namespace Gui {

/** @brief Lays out @p root and every widget below it, parents before children. */
void layoutTree(Renderable& root);

} // namespace Gui
} // namespace Lotte

#endif // LTELAYOUTPASS_HPP
