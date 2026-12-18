#include "SphWin32Clipboard.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <cwchar>
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace Sph {
namespace {

std::string utf8FromWide(const wchar_t* data, int length)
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

std::wstring wideFromUtf8(std::string_view text)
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

UINT formatIdFor(const std::string& format)
{
	if (format == ClipboardFormatText)
		return CF_UNICODETEXT;
	if (format == ClipboardFormatPng)
		return RegisterClipboardFormatA("PNG");
	return RegisterClipboardFormatA(format.c_str());
}

std::string formatNameFor(UINT format)
{
	if (format == CF_UNICODETEXT)
		return ClipboardFormatText;
	char name[256] = {};
	const int length = GetClipboardFormatNameA(format, name, static_cast<int>(sizeof(name)));
	if (length <= 0)
		return {};
	std::string result(name, static_cast<std::size_t>(length));
	if (result == "PNG")
		return ClipboardFormatPng;
	return result;
}

} // namespace

Win32Clipboard::Win32Clipboard() = default;

ClipboardPayload Win32Clipboard::read()
{
	ClipboardPayload payload;
	if (!OpenClipboard(nullptr))
		return payload;
	for (UINT format = EnumClipboardFormats(0); format != 0; format = EnumClipboardFormats(format)) {
		if (format == CF_HDROP) {
			HANDLE handle = GetClipboardData(CF_HDROP);
			if (handle != nullptr) {
				auto drop = static_cast<HDROP>(handle);
				const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
				std::vector<std::string> paths;
				for (UINT index = 0; index < count; ++index) {
					const UINT length = DragQueryFileW(drop, index, nullptr, 0);
					std::wstring wide(static_cast<std::size_t>(length) + 1u, L'\0');
					DragQueryFileW(drop, index, wide.data(), length + 1u);
					paths.push_back(utf8FromWide(wide.c_str(), static_cast<int>(length)));
				}
				setClipboardPaths(payload, paths);
			}
			continue;
		}
		const std::string name = formatNameFor(format);
		if (name.empty())
			continue;
		HANDLE handle = GetClipboardData(format);
		if (handle == nullptr)
			continue;
		const void* data = GlobalLock(handle);
		if (data == nullptr)
			continue;
		const SIZE_T size = GlobalSize(handle);
		if (format == CF_UNICODETEXT) {
			const auto* wide = static_cast<const wchar_t*>(data);
			const std::string text = utf8FromWide(wide, static_cast<int>(wcsnlen(wide, size / sizeof(wchar_t))));
			if (!text.empty())
				payload.setBytes(ClipboardFormatText, clipboardBytesFromString(text));
		} else {
			const auto* bytes = static_cast<const std::uint8_t*>(data);
			payload.setBytes(name, std::vector<std::uint8_t>(bytes, bytes + size));
		}
		GlobalUnlock(handle);
	}
	CloseClipboard();
	return payload;
}

bool Win32Clipboard::write(const ClipboardPayload& payload)
{
	if (!OpenClipboard(nullptr))
		return false;
	if (!EmptyClipboard()) {
		CloseClipboard();
		return false;
	}
	bool wrote = false;
	for (const ClipboardPayload::Entry& entry : payload.entries) {
		const UINT format = formatIdFor(entry.format);
		if (format == 0)
			continue;
		HGLOBAL memory = nullptr;
		if (format == CF_UNICODETEXT) {
			const std::string text = clipboardStringFromBytes(entry.data);
			const std::wstring wide = wideFromUtf8(text);
			const SIZE_T bytes = (wide.size() + 1u) * sizeof(wchar_t);
			memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
			if (memory == nullptr)
				continue;
			auto* data = static_cast<wchar_t*>(GlobalLock(memory));
			if (data != nullptr) {
				std::memcpy(data, wide.data(), wide.size() * sizeof(wchar_t));
				data[wide.size()] = L'\0';
				GlobalUnlock(memory);
			}
		} else {
			memory = GlobalAlloc(GMEM_MOVEABLE, entry.data.size());
			if (memory == nullptr)
				continue;
			void* data = GlobalLock(memory);
			if (data != nullptr && !entry.data.empty()) {
				std::memcpy(data, entry.data.data(), entry.data.size());
				GlobalUnlock(memory);
			}
		}
		if (SetClipboardData(format, memory) != nullptr)
			wrote = true;
		else
			GlobalFree(memory);
	}
	CloseClipboard();
	return wrote;
}

} // namespace Sph
