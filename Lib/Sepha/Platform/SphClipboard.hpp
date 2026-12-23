#ifndef SPHCLIPBOARD_HPP
#define SPHCLIPBOARD_HPP
/**
 * @file SphClipboard.hpp
 * @brief Neutral clipboard payload and adapter contract.
 *
 * Sepha carries format -> bytes pairs, not Lotte data objects, so a host can bridge its own
 * clipboard model to any backend adapter. `NullClipboard` records reads/writes for tests.
 */
#include <Sepha/SephaLib.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Sph {

/// @brief Well-known clipboard format names.
inline constexpr const char* ClipboardFormatText = "text/plain;charset=utf-8";
inline constexpr const char* ClipboardFormatMml = "text/mml";
inline constexpr const char* ClipboardFormatPng = "image/png";
inline constexpr const char* ClipboardFormatUriList = "text/uri-list";
inline constexpr const char* ClipboardFormatFileList = "application/x-file-list";

/** @brief Ordered format -> bytes clipboard payload. */
struct ClipboardPayload {
	/// @brief One `(format, bytes)` entry.
	struct Entry { std::string format; std::vector<std::uint8_t> data; };
	std::vector<Entry> entries; ///< Entries in offer order.
	[[nodiscard]] bool empty() const noexcept { return entries.empty(); }
	[[nodiscard]] bool hasFormat(std::string_view format) const noexcept;
	[[nodiscard]] std::vector<std::uint8_t> bytes(std::string_view format) const;
	[[nodiscard]] std::vector<std::string> formats() const;
	/// @brief Stores or replaces @p format.
	void setBytes(std::string format, std::vector<std::uint8_t> data);
	/// @brief Stores UTF-8 text under @ref ClipboardFormatText.
	void setText(std::string text);
	/// @brief Text under @ref ClipboardFormatText, or empty.
	[[nodiscard]] std::string text() const;
};

/// @brief Byte helpers shared by adapters.
[[nodiscard]] MH_SEPHA_API std::vector<std::uint8_t> clipboardBytesFromString(std::string_view text);
[[nodiscard]] MH_SEPHA_API std::string clipboardStringFromBytes(std::span<const std::uint8_t> bytes);

/** @brief Clipboard adapter contract. */
class MH_SEPHA_API Clipboard {
public:
	virtual ~Clipboard() = default;
	/// @brief Reads the platform clipboard; empty when unavailable.
	virtual ClipboardPayload read() = 0;
	/// @brief Replaces the platform clipboard contents; false when unavailable.
	virtual bool write(const ClipboardPayload& payload) = 0;
	/// @brief Pumps pending platform events when ownership needs serving; no-op when unsupported.
	virtual void pump() {}
};

/** @brief Recording clipboard adapter for tests and the null backend. */
class MH_SEPHA_API NullClipboard final : public Clipboard {
public:
	ClipboardPayload read() override { ++readCount; return stored_; }
	bool write(const ClipboardPayload& payload) override
	{
		stored_ = payload;
		++writeCount;
		return true;
	}
	[[nodiscard]] const ClipboardPayload& contents() const noexcept { return stored_; }
	[[nodiscard]] int reads() const noexcept { return readCount; }
	[[nodiscard]] int writes() const noexcept { return writeCount; }
private:
	ClipboardPayload stored_;
	int readCount = 0;
	int writeCount = 0;
};

} // namespace Sph
#endif // SPHCLIPBOARD_HPP
