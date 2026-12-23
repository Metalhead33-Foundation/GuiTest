#ifndef KALDID3DCOMMON_NATIVEWIN32SHIM_HPP
#define KALDID3DCOMMON_NATIVEWIN32SHIM_HPP
/**
 * @file NativeWin32Shim.hpp
 * @brief The four Win32 calls the Direct3D translation units make that DXVK Native does not supply.
 *
 * @section kaldi_native_win32_shim Why this exists
 *
 * On Windows the Direct3D translation units call `GetClientRect` and the fence event API straight
 * out of `<windows.h>`. Under DXVK Native - the Linux build of the Direct3D backends described in
 * `docs/graphics/DIRECT3D_NATIVE.md` - DXVK's `windows.h` declares the types but none of those
 * four functions. The `linux` blocks of `KaldiD3D11.pro` and `KaldiD3D12.pro` therefore
 * force-include this header (`-include`) into every translation unit of those modules when the
 * meson-built DXVK Native / vkd3d-proton installs exist under `build/`. No Kaldi source includes
 * or mentions it: the backends stay unaware of the shim.
 *
 * @section kaldi_native_win32_shim_behaviour What each call does
 *
 * - `GetClientRect` reads the client area out of the `dxvk_xcb_window` a Direct3D context receives
 *   as its `HWND` in the native build (see `wsi/native_xcb.h` in the DXVK install).
 * - `CreateEvent` returns a non-null sentinel handle and `WaitForSingleObjectEx` reports the wait
 *   as immediately satisfied: the context only requires the handle to exist, and the Direct3D 12
 *   fence is awaited by polling `GetCompletedValue()`, not by blocking on the event object.
 * - `CloseHandle` accepts the sentinel without complaint.
 *
 * The header is only on the include path of the Linux native builds; on Windows `<windows.h>`
 * provides the real functions and this file is never force-included.
 */
#include <cstdint>
#include <windows.h>
#include <wsi/native_xcb.h>

/** @brief Reports the client area of the DXVK Native XCB window behind @p hwnd. */
static inline BOOL GetClientRect(HWND hwnd, RECT* rect)
{
	auto* window = reinterpret_cast<dxvk_xcb_window*>(hwnd);
	rect->left = 0;
	rect->top = 0;
	rect->right = static_cast<LONG>(window->width);
	rect->bottom = static_cast<LONG>(window->height);
	return TRUE;
}

/** @brief The native fence has no waitable event; the context only wants a non-null handle. */
static inline HANDLE CreateEventA(void*, BOOL, BOOL, const char*)
{
	return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(1));
}
#ifndef CreateEvent
#define CreateEvent CreateEventA
#endif

/** @brief Accepts the sentinel fence event without complaint. */
static inline BOOL CloseHandle(HANDLE) { return TRUE; }

/** @brief Reports every wait as satisfied, matching the polling fence path. */
static inline DWORD WaitForSingleObjectEx(HANDLE, DWORD, BOOL) { return 0; }

#endif // KALDID3DCOMMON_NATIVEWIN32SHIM_HPP
