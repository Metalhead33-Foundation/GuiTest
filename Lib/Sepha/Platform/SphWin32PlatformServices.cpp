/**
 * @file SphWin32PlatformServices.cpp
 * @brief The Windows platform-service adapter (verified by review; `win32`-only).
 */
#include <Sepha/Platform/SphWin32PlatformServices.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <algorithm>
#include <string>
#include <vector>

namespace Sph {
namespace {

/** @brief `GetMonitorInfoW` callback: one `MonitorInfo` per monitor, in enumeration order. */
BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM userData)
{
	auto* monitors = reinterpret_cast<std::vector<MonitorInfo>*>(userData);
	MONITORINFOEXW info {};
	info.cbSize = sizeof(info);
	if (GetMonitorInfoW(monitor, &info) == FALSE) {
		return TRUE;
	}
	MonitorInfo entry;
	const std::wstring device(info.szDevice);
	entry.id.assign(device.begin(), device.end());
	entry.name = entry.id;
	entry.position = Position { info.rcMonitor.left, info.rcMonitor.top };
	entry.size = Extent { info.rcMonitor.right - info.rcMonitor.left,
			info.rcMonitor.bottom - info.rcMonitor.top };
	entry.workAreaPosition = Position { info.rcWork.left, info.rcWork.top };
	entry.workAreaSize = Extent { info.rcWork.right - info.rcWork.left,
			info.rcWork.bottom - info.rcWork.top };
	entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
	// Per-monitor DPI through the Shcore export when present; looked up so shcore is not linked.
	if (HMODULE shcore = GetModuleHandleW(L"Shcore.dll")) {
		using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
		auto getDpi = reinterpret_cast<GetDpiForMonitorFn>(
			GetProcAddress(shcore, "GetDpiForMonitor"));
		if (getDpi != nullptr) {
			UINT dpiX = 96;
			UINT dpiY = 96;
			if (SUCCEEDED(getDpi(monitor, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY))
					&& dpiX > 0) {
				entry.scale = static_cast<float>(dpiX) / 96.0f;
			}
		}
	}
	applyNetWorkArea(entry, entry.workAreaPosition.x, entry.workAreaPosition.y,
			entry.workAreaSize.width, entry.workAreaSize.height);
	monitors->push_back(entry);
	return TRUE;
}

/** @brief The double-null-terminated `lpstrFilter` string of @p filters. */
std::wstring filterString(const std::vector<std::string>& filters)
{
	std::wstring result;
	for (const std::string& filter : filters) {
		const std::string text = filter.empty() ? std::string("*.*") : filter;
		std::wstring wide(text.begin(), text.end());
		// The vocabulary is `description|pattern`; `GetOpenFileName` wants both parts separated by
		// a null so one entry is `description\0pattern\0`.
		const std::size_t separator = wide.find(L'|');
		if (separator == std::wstring::npos) {
			result += wide;
			result.push_back(L'\0');
			result += wide;
			result.push_back(L'\0');
		} else {
			result += wide.substr(0, separator);
			result.push_back(L'\0');
			result += wide.substr(separator + 1);
			result.push_back(L'\0');
		}
	}
	result.push_back(L'\0');
	return result;
}

/** @brief The narrow form of a wide string (the request/result contract is UTF-8-ish ASCII). */
std::string narrow(const wchar_t* text)
{
	if (text == nullptr) {
		return {};
	}
	const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
	if (length <= 1) {
		return {};
	}
	std::string result(static_cast<std::size_t>(length - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length - 1, nullptr, nullptr);
	return result;
}

} // namespace

Win32PlatformServices::Win32PlatformServices() = default;

std::vector<MonitorInfo> Win32PlatformServices::monitors() const
{
	std::vector<MonitorInfo> monitors;
	EnumDisplayMonitors(nullptr, nullptr, &collectMonitor,
			reinterpret_cast<LPARAM>(&monitors));
	return monitors;
}

PowerStatus Win32PlatformServices::powerStatus() const
{
	PowerStatus status;
	SYSTEM_POWER_STATUS raw {};
	if (GetSystemPowerStatus(&raw) == FALSE) {
		return status;
	}
	if (raw.ACLineStatus == 1) {
		status.source = PowerSource::Ac;
		status.batteryPercent = 1.0f;
	} else if (raw.ACLineStatus == 0) {
		status.source = PowerSource::Battery;
		status.batteryPercent = raw.BatteryLifePercent <= 100
			? static_cast<float>(raw.BatteryLifePercent) / 100.0f : 1.0f;
	}
	status.charging = (raw.BatteryFlag & 8) != 0;
	status.lowPower = status.source == PowerSource::Battery && status.batteryPercent <= 0.20f;
	return status;
}

void Win32PlatformServices::updateTrayItem(const TrayItem& item)
{
	// Bookkeeping only: the taskbar icon (`Shell_NotifyIconW`) needs an owner window and a
	// message loop, which a service object does not own.
	upsertTrayItem(trayItems_, item);
}

bool Win32PlatformServices::removeTrayItem(std::string_view id)
{
	return eraseTrayItem(trayItems_, id);
}

NativeDialogResult Win32PlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	NativeDialogResult result;
	const std::wstring title(request.title.begin(), request.title.end());
	switch (request.kind) {
	case NativeDialogKind::FolderOpen: {
		BROWSEINFOW browse {};
		browse.lpszTitle = title.empty() ? nullptr : title.c_str();
		browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
		if (PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse)) {
			wchar_t folder[MAX_PATH] {};
			if (SHGetPathFromIDListW(item, folder) != FALSE) {
				result.accepted = true;
				result.paths.push_back(narrow(folder));
			}
			CoTaskMemFree(item);
		}
		break;
	}
	case NativeDialogKind::FileOpen: {
		std::vector<wchar_t> buffer(4096, L'\0');
		const std::wstring filters = filterString(request.filters);
		OPENFILENAMEW dialog {};
		dialog.lStructSize = sizeof(dialog);
		dialog.lpstrFilter = filters.empty() ? nullptr : filters.c_str();
		dialog.lpstrFile = buffer.data();
		dialog.nMaxFile = static_cast<DWORD>(buffer.size());
		dialog.lpstrTitle = title.empty() ? nullptr : title.c_str();
		dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
		if (request.multiple) {
			dialog.Flags |= OFN_ALLOWMULTISELECT;
		}
		if (GetOpenFileNameW(&dialog) != FALSE) {
			result.accepted = true;
			// One name is a single file; several names are `directory\0name\0...\0\0`.
			const wchar_t* first = buffer.data();
			const std::size_t firstLength = std::wcslen(first);
			const wchar_t* second = first + firstLength + 1;
			if (*second == L'\0') {
				result.paths.push_back(narrow(first));
			} else {
				const std::string directory = narrow(first);
				for (const wchar_t* name = second; *name != L'\0';
						name += std::wcslen(name) + 1) {
					result.paths.push_back(directory + "\\" + narrow(name));
				}
			}
		}
		break;
	}
	case NativeDialogKind::FileSave: {
		std::vector<wchar_t> buffer(4096, L'\0');
		const std::wstring filters = filterString(request.filters);
		OPENFILENAMEW dialog {};
		dialog.lStructSize = sizeof(dialog);
		dialog.lpstrFilter = filters.empty() ? nullptr : filters.c_str();
		dialog.lpstrFile = buffer.data();
		dialog.nMaxFile = static_cast<DWORD>(buffer.size());
		dialog.lpstrTitle = title.empty() ? nullptr : title.c_str();
		dialog.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
		if (GetSaveFileNameW(&dialog) != FALSE) {
			result.accepted = true;
			result.paths.push_back(narrow(buffer.data()));
		}
		break;
	}
	case NativeDialogKind::Color: {
		COLORREF custom[16] {};
		CHOOSECOLORW dialog {};
		dialog.lStructSize = sizeof(dialog);
		dialog.lpCustColors = custom;
		dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
		if (ChooseColorW(&dialog) != FALSE) {
			result.accepted = true;
			result.colour.r = static_cast<float>(GetRValue(dialog.rgbResult)) / 255.0f;
			result.colour.g = static_cast<float>(GetGValue(dialog.rgbResult)) / 255.0f;
			result.colour.b = static_cast<float>(GetBValue(dialog.rgbResult)) / 255.0f;
			result.colour.a = 1.0f;
		}
		break;
	}
	case NativeDialogKind::Font: {
		LOGFONTW font {};
		font.lfHeight = -12;
		CHOOSEFONTW dialog {};
		dialog.lStructSize = sizeof(dialog);
		dialog.lpLogFont = &font;
		dialog.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT;
		if (ChooseFontW(&dialog) != FALSE) {
			result.accepted = true;
			result.fontFamily = narrow(font.lfFaceName);
			result.fontSize = static_cast<float>(dialog.iPointSize) / 10.0f;
		}
		break;
	}
	case NativeDialogKind::Message: {
		const std::wstring text(request.title.begin(), request.title.end());
		const UINT pressed = MessageBoxW(nullptr, text.c_str(), title.c_str(),
				MB_OK | MB_ICONINFORMATION);
		result.messageResult = pressed;
		result.accepted = pressed != IDCANCEL && pressed != 0;
		break;
	}
	}
	return result;
}

} // namespace Sph
#else
namespace Sph {
Win32PlatformServices::Win32PlatformServices() = default;
std::vector<MonitorInfo> Win32PlatformServices::monitors() const { return {}; }
PowerStatus Win32PlatformServices::powerStatus() const { return {}; }
void Win32PlatformServices::updateTrayItem(const TrayItem& item) { upsertTrayItem(trayItems_, item); }
bool Win32PlatformServices::removeTrayItem(std::string_view id) { return eraseTrayItem(trayItems_, id); }
NativeDialogResult Win32PlatformServices::showNativeDialog(const NativeDialogRequest&) { return {}; }
} // namespace Sph
#endif
