#ifndef SPHXCBCLIPBOARD_HPP
#define SPHXCBCLIPBOARD_HPP
/** @brief XCB ICCCM CLIPBOARD adapter with a private connection and hidden owner window. */
#include <Sepha/Platform/SphClipboard.hpp>
#include <memory>

namespace Sph {

class MH_SEPHA_API XcbClipboard final : public Clipboard {
public:
	XcbClipboard();
	~XcbClipboard() override;
	XcbClipboard(const XcbClipboard&) = delete;
	XcbClipboard& operator=(const XcbClipboard&) = delete;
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
#endif // SPHXCBCLIPBOARD_HPP
