#ifndef SPHWIN32TEXT_HPP
#define SPHWIN32TEXT_HPP
/**
 * @file SphWin32Text.hpp
 * @brief Win32 UTF-8/UTF-16 conversion and clipboard format-id helpers shared by the
 *        Win32 clipboard, drag-source and window translation units.
 */
#include <Sepha/Platform/SphClipboard.hpp>
#include <windows.h>
#include <string>
#include <string_view>

namespace Sph {
namespace Win32 {

inline std::string utf8FromWide(const wchar_t* data, int length)
{
	if (data == nullptr || length <= 0)
		return {};
	const int count = WideCharToMultiByte(CP_UTF8, 0, data, length, nullptr, 0, nullptr, nullptr);
	if (count <= 0)
		return {};
	std::string result(static_cast<std::size_t>(count), '\0');
	WideCharToMultiByte(CP_UTF8, 0, data, length, result.data(), count, nullptr, nullptr);
	return result;
}

inline std::wstring wideFromUtf8(std::string_view text)
{
	if (text.empty())
		return {};
	const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
		nullptr, 0);
	if (count <= 0)
		return {};
	std::wstring result(static_cast<std::size_t>(count), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count);
	return result;
}

inline UINT clipboardFormatIdFor(const std::string& format)
{
	if (format == ClipboardFormatText)
		return CF_UNICODETEXT;
	if (format == ClipboardFormatPng)
		return RegisterClipboardFormatA("PNG");
	return RegisterClipboardFormatA(format.c_str());
}

} // namespace Win32
} // namespace Sph
#endif // SPHWIN32TEXT_HPP
