#ifndef SPHX11CLIPBOARD_HPP
#define SPHX11CLIPBOARD_HPP
/**
 * @file SphX11Clipboard.hpp
 * @brief Xlib ICCCM CLIPBOARD adapter: format <-> atom conversion with a private connection.
 *
 * The adapter owns its own `Display*` and 1x1 hidden window, so it can serve SelectionRequest
 * events independently of the window backend's event loop. `pump()` serves pending requests;
 * `read()` serves as it waits for SelectionNotify.
 */
#include <Sepha/Platform/SphClipboard.hpp>
#include <cstdint>
#include <memory>

namespace Sph {

/** @brief Xlib `Display`, kept out of this header. */
struct _XDisplay;

class MH_SEPHA_API X11Clipboard final : public Clipboard {
public:
X11Clipboard();
~X11Clipboard() override;
X11Clipboard(const X11Clipboard&) = delete;
X11Clipboard& operator=(const X11Clipboard&) = delete;
/// @brief True when the display opened and the hidden window exists.
[[nodiscard]] bool isValid() const noexcept;
ClipboardPayload read() override;
bool write(const ClipboardPayload& payload) override;
void pump() override;
/// @brief Starts an XDND drag of @p payload; @p allowedEffects is DragDropEffects bits.
bool beginDrag(const ClipboardPayload& payload, std::uint8_t allowedEffects);
/// @brief True while a started drag has not finished or been cancelled.
[[nodiscard]] bool isDragging() const noexcept;
private:
struct Impl;
std::unique_ptr<Impl> impl_;
};

} // namespace Sph
#endif // SPHX11CLIPBOARD_HPP
