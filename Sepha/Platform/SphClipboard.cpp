#include <Sepha/Platform/SphClipboard.hpp>

namespace Sph {

bool ClipboardPayload::hasFormat(std::string_view format) const noexcept
{
	for (const Entry& entry : entries)
		if (entry.format == format)
			return true;
	return false;
}

std::vector<std::uint8_t> ClipboardPayload::bytes(std::string_view format) const
{
	for (const Entry& entry : entries)
		if (entry.format == format)
			return entry.data;
	return {};
}

std::vector<std::string> ClipboardPayload::formats() const
{
	std::vector<std::string> result;
	for (const Entry& entry : entries)
		result.push_back(entry.format);
	return result;
}

void ClipboardPayload::setBytes(std::string format, std::vector<std::uint8_t> data)
{
	for (Entry& entry : entries)
		if (entry.format == format) {
			entry.data = std::move(data);
			return;
		}
	entries.push_back(Entry { std::move(format), std::move(data) });
}

void ClipboardPayload::setText(std::string text)
{
	setBytes(ClipboardFormatText, clipboardBytesFromString(text));
}

std::string ClipboardPayload::text() const
{
	return clipboardStringFromBytes(bytes(ClipboardFormatText));
}

std::vector<std::uint8_t> clipboardBytesFromString(std::string_view text)
{
	return std::vector<std::uint8_t>(text.begin(), text.end());
}

std::string clipboardStringFromBytes(std::span<const std::uint8_t> bytes)
{
	return std::string(bytes.begin(), bytes.end());
}

} // namespace Sph
