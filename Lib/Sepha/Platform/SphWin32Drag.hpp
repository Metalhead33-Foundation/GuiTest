#ifndef SPHWIN32DRAG_HPP
#define SPHWIN32DRAG_HPP
/** @brief Win32 OLE drag source (`DoDragDrop`) over a @ref ClipboardPayload. */
#include <Sepha/Platform/SphClipboard.hpp>
#include <cstdint>

namespace Sph {

/// @brief Runs a modal OLE drag loop; @p allowedEffects is DragDropEffects bits. False on failure.
bool win32BeginDrag(void* ownerHwnd, const ClipboardPayload& payload, std::uint8_t allowedEffects);

} // namespace Sph
#endif // SPHWIN32DRAG_HPP
