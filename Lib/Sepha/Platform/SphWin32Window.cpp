/**
 * @file SphWin32Window.cpp
 * @brief The Win32 backend: a `WNDPROC` that translates messages into Sepha events.
 *
 * @warning Not compiled on this repository's host. `Sepha.pro` adds this file inside a `win32`
 *          scope only, so it is verified by review, like the Direct3D backends.
 */
#include "SphWin32Window.hpp"
#include "SphWin32Text.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include "SphWin32Clipboard.hpp"
#include "SphWin32Drag.hpp"
#include <Sepha/Platform/SphScancode.hpp>
#include <windows.h>
#include <shellapi.h>
#include <imm.h>
#include <windowsx.h>
#include <cstdint>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

namespace Sph {
namespace {

/** @brief Window class every Sepha window on this process uses. */
constexpr wchar_t kWindowClass[] = L"SephaWindowClass";

/** @brief Reads a window's DPI through `GetDpiForWindow`, or 96 when the API is not there. */
UINT dpiForWindow(HWND window) noexcept
{
	using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
	static const auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
	if (getDpi != nullptr) {
		const UINT dpi = getDpi(window);
		if (dpi != 0) {
			return dpi;
		}
	}
	// Before per-window DPI exists the device context's answer is the best available, and it is
	// right on a single-monitor system.
	const HDC context = GetDC(window);
	if (context != nullptr) {
		const int pixels = GetDeviceCaps(context, LOGPIXELSX);
		ReleaseDC(window, context);
		if (pixels > 0) {
			return static_cast<UINT>(pixels);
		}
	}
	return 96;
}

/**
 * @brief Asks Windows for per-monitor-v2 awareness, once per process.
 *
 * Without it the OS bitmap-stretches a mis-scaled window instead of reporting a DPI change - a
 * window that is not per-monitor aware never receives `WM_DPICHANGED` - so it is requested
 * before the first window exists. Resolved at run time so the binary still loads on a Windows
 * that predates the API.
 */
void requestPerMonitorAwareness() noexcept
{
	static bool requested = false;
	if (requested) {
		return;
	}
	requested = true;
	using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
	const auto setAwareness = reinterpret_cast<SetProcessDpiAwarenessContextFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"),
			"SetProcessDpiAwarenessContext")));
	if (setAwareness != nullptr) {
		// `(HANDLE)-4` is `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2`; spelled out so an older
		// SDK header still compiles this file.
		setAwareness(reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(-4)));
	}
}

/** @brief Maps a Win32 virtual key to Sepha's named keys. */
KeyCode keyCodeFromVirtualKey(WPARAM key) noexcept
{
	switch (key) {
		case VK_ESCAPE: return KeyCode::Escape;
		case VK_RETURN: return KeyCode::Enter;
		case VK_TAB: return KeyCode::Tab;
		case VK_BACK: return KeyCode::Backspace;
		case VK_DELETE: return KeyCode::Delete;
		case VK_INSERT: return KeyCode::Insert;
		case VK_HOME: return KeyCode::Home;
		case VK_END: return KeyCode::End;
		case VK_PRIOR: return KeyCode::PageUp;
		case VK_NEXT: return KeyCode::PageDown;
		case VK_LEFT: return KeyCode::Left;
		case VK_RIGHT: return KeyCode::Right;
		case VK_UP: return KeyCode::Up;
		case VK_DOWN: return KeyCode::Down;
		case VK_SPACE: return KeyCode::Space;
		case VK_SHIFT: return KeyCode::LeftShift;
		case VK_LSHIFT: return KeyCode::LeftShift;
		case VK_RSHIFT: return KeyCode::RightShift;
		case VK_CONTROL: return KeyCode::LeftControl;
		case VK_LCONTROL: return KeyCode::LeftControl;
		case VK_RCONTROL: return KeyCode::RightControl;
		case VK_MENU: return KeyCode::LeftAlt;
		case VK_LMENU: return KeyCode::LeftAlt;
		case VK_RMENU: return KeyCode::RightAlt;
		case VK_LWIN: return KeyCode::LeftSuper;
		case VK_RWIN: return KeyCode::RightSuper;
		case VK_CAPITAL: return KeyCode::CapsLock;
		case VK_NUMLOCK: return KeyCode::NumLock;
		case VK_SCROLL: return KeyCode::ScrollLock;
		case VK_SNAPSHOT: return KeyCode::PrintScreen;
		case VK_PAUSE: return KeyCode::Pause;
		case VK_APPS: return KeyCode::Menu;
		case VK_F1: case VK_F2: case VK_F3: case VK_F4: case VK_F5: case VK_F6:
		case VK_F7: case VK_F8: case VK_F9: case VK_F10: case VK_F11: case VK_F12:
			return static_cast<KeyCode>(static_cast<std::uint16_t>(KeyCode::F1)
						    + static_cast<std::uint16_t>(key - VK_F1));
		default: return KeyCode::Unknown;
	}
}

/**
 * @brief Maps a Win32 set-1 scan code (including the `E0` extended flag) to a physical position.
 *
 * The set-1 table is the PS/2 position order; converting it explicitly keeps the answer
 * independent of the active layout. Extended keys share their base scan code with the keypad
 * or navigation keys and are distinguished by `extended`.
 */
Scancode scancodeFromWin32(UINT scanCode, bool extended, KeyCode fallback) noexcept
{
	if (extended) {
		switch (scanCode) {
			case 0x1C: return Scancode::KpEnter;
			case 0x1D: return Scancode::RightControl;
			case 0x35: return Scancode::KpDivide;
			case 0x37: return Scancode::PrintScreen;
			case 0x38: return Scancode::RightAlt;
			case 0x47: return Scancode::Home;
			case 0x48: return Scancode::Up;
			case 0x49: return Scancode::PageUp;
			case 0x4B: return Scancode::Left;
			case 0x4D: return Scancode::Right;
			case 0x4F: return Scancode::End;
			case 0x50: return Scancode::Down;
			case 0x51: return Scancode::PageDown;
			case 0x52: return Scancode::Insert;
			case 0x53: return Scancode::Delete;
			case 0x5B: return Scancode::LeftSuper;
			case 0x5C: return Scancode::RightSuper;
			case 0x5D: return Scancode::Menu;
			default: break;
		}
	}
	switch (scanCode) {
		case 0x01: return Scancode::Escape;
		case 0x02: return Scancode::D1;
		case 0x03: return Scancode::D2;
		case 0x04: return Scancode::D3;
		case 0x05: return Scancode::D4;
		case 0x06: return Scancode::D5;
		case 0x07: return Scancode::D6;
		case 0x08: return Scancode::D7;
		case 0x09: return Scancode::D8;
		case 0x0A: return Scancode::D9;
		case 0x0B: return Scancode::D0;
		case 0x0C: return Scancode::Minus;
		case 0x0D: return Scancode::Equal;
		case 0x0E: return Scancode::Backspace;
		case 0x0F: return Scancode::Tab;
		case 0x10: return Scancode::Q;
		case 0x11: return Scancode::W;
		case 0x12: return Scancode::E;
		case 0x13: return Scancode::R;
		case 0x14: return Scancode::T;
		case 0x15: return Scancode::Y;
		case 0x16: return Scancode::U;
		case 0x17: return Scancode::I;
		case 0x18: return Scancode::O;
		case 0x19: return Scancode::P;
		case 0x1A: return Scancode::LeftBracket;
		case 0x1B: return Scancode::RightBracket;
		case 0x1C: return Scancode::Enter;
		case 0x1D: return Scancode::LeftControl;
		case 0x1E: return Scancode::A;
		case 0x1F: return Scancode::S;
		case 0x20: return Scancode::D;
		case 0x21: return Scancode::F;
		case 0x22: return Scancode::G;
		case 0x23: return Scancode::H;
		case 0x24: return Scancode::J;
		case 0x25: return Scancode::K;
		case 0x26: return Scancode::L;
		case 0x27: return Scancode::Semicolon;
		case 0x28: return Scancode::Apostrophe;
		case 0x29: return Scancode::Grave;
		case 0x2A: return Scancode::LeftShift;
		case 0x2B: return Scancode::Backslash;
		case 0x2C: return Scancode::Z;
		case 0x2D: return Scancode::X;
		case 0x2E: return Scancode::C;
		case 0x2F: return Scancode::V;
		case 0x30: return Scancode::B;
		case 0x31: return Scancode::N;
		case 0x32: return Scancode::M;
		case 0x33: return Scancode::Comma;
		case 0x34: return Scancode::Period;
		case 0x35: return Scancode::Slash;
		case 0x36: return Scancode::RightShift;
		case 0x37: return Scancode::KpMultiply;
		case 0x38: return Scancode::LeftAlt;
		case 0x39: return Scancode::Space;
		case 0x3A: return Scancode::CapsLock;
		case 0x3B: return Scancode::F1;
		case 0x3C: return Scancode::F2;
		case 0x3D: return Scancode::F3;
		case 0x3E: return Scancode::F4;
		case 0x3F: return Scancode::F5;
		case 0x40: return Scancode::F6;
		case 0x41: return Scancode::F7;
		case 0x42: return Scancode::F8;
		case 0x43: return Scancode::F9;
		case 0x44: return Scancode::F10;
		case 0x45: return Scancode::NumLock;
		case 0x46: return Scancode::ScrollLock;
		case 0x57: return Scancode::F11;
		case 0x58: return Scancode::F12;
		default: break;
	}
	return scancodeFromKeyCode(fallback);
}

/** @brief The modifiers currently held, straight from the keyboard state. */
KeyModifiers modifiersFromKeyboard() noexcept
{
	KeyModifiers modifiers = 0;
	if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Shift);
	}
	if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Control);
	}
	if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Alt);
	}
	if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) {
		modifiers |= static_cast<KeyModifiers>(KeyModifier::Super);
	}
	return modifiers;
}

} // namespace

/** @brief The `HWND`, the translated-event queue and the pointer bookkeeping. */
struct Win32Window::Impl {
	/** @brief The window handle. */
	HWND window = nullptr;
	/** @brief The module instance, which is also the `HINSTANCE` a renderer wants. */
	HINSTANCE instance = nullptr;
	/** @brief Owning object's state, so the message handler can update it. */
	WindowState* state = nullptr;
	/** @brief Translated events waiting for the host. */
	std::deque<Event> ready;
	/** @brief Window rectangle saved when fullscreen was entered, for the way back. */
	RECT windowedRect {};
	/** @brief Where the pointer was, so a move can report a delta. */
	int lastPointerX = 0;
	/** @brief See @ref lastPointerX. */
	int lastPointerY = 0;
	/** @brief True once a motion message has been seen. */
	bool hasPointer = false;
	/** @brief High half of a UTF-16 surrogate pair, while waiting for its low half. */
	char32_t pendingHighSurrogate = 0;
	/** @brief Owner window handle last installed through `setOwner`. */
	HWND ownerWindow = nullptr;
	/** @brief Input context removed while text input is disabled; restored on enable. */
	HIMC suspendedContext = nullptr;
	/** @brief Last zoom distance, for turning `GID_ZOOM` arguments into a relative scale. */
	double lastZoomDistance = 0.0;
	/** @brief Last pan location, for turning `GID_PAN` into a delta. */
	POINT lastPanPoint { 0, 0 };
	/** @brief True once @ref lastPanPoint holds a sample. */
	bool hasPanPoint = false;

	/** @brief Static entry point the window class is registered with. */
	static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
	/** @brief Per-window message handling behind @ref windowProc. */
	LRESULT handleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
	/** @brief The pointer and wheel half of @ref handleMessage. */
	LRESULT handlePointerMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
	/** @brief Pumps the queue until one event is translated. */
	bool pump(Event& event);
	/** @brief Translates `WM_KEYDOWN`/`WM_KEYUP`. */
	void translateKey(WPARAM key, UINT scanCode, bool extended, bool pressed, bool repeat);
	/** @brief Translates `WM_CHAR`. */
	void translateChar(WPARAM character);
	/** @brief Translates a mouse-button message. */
	void translateButton(MouseButton button, bool pressed, std::uint8_t clicks, int x, int y);
	/** @brief Translates `WM_MOUSEMOVE`. */
	void translateMove(int x, int y);
	/** @brief Translates `WM_TOUCH` into per-pointer `TouchEvent`s. */
	void translateTouch(HTOUCHINPUT handle, UINT count);
	/** @brief Translates `WM_GESTURE` into a `GestureEvent`. */
	void translateGesture(HGESTUREINFO handle);
};

LRESULT CALLBACK Win32Window::Impl::windowProc(HWND window, UINT message, WPARAM wparam,
					       LPARAM lparam)
{
	if (message == WM_NCCREATE) {
		// Carry the owning object through creation so every later message can find it.
		const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
		SetWindowLongPtrW(window, GWLP_USERDATA,
				  reinterpret_cast<LONG_PTR>(create->lpCreateParams));
	}
	auto* impl = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
	if (impl != nullptr) {
		return impl->handleMessage(window, message, wparam, lparam);
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT Win32Window::Impl::handleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	switch (message) {
		case WM_CLOSE: {
			// The system's close button: it asks, so this is a Quit event and not a teardown.
			state->quitRequested = true;
			Event event;
			event.kind = EventKind::Quit;
			ready.push_back(event);
			return 0;
		}
		case WM_SIZE: {
			state->size = Extent { LOWORD(lparam), HIWORD(lparam) };
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::Resized;
			event.window.size = state->size;
			ready.push_back(event);
			return 0;
		}
		case WM_MOVE: {
			state->position = Position { static_cast<short>(LOWORD(lparam)),
						     static_cast<short>(HIWORD(lparam)) };
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::Moved;
			event.window.position = state->position;
			ready.push_back(event);
			return 0;
		}
		case WM_DPICHANGED: {
			// The high word of `wParam` is the new DPI; the low word is the vertical one, and
			// Windows keeps the two equal for a window.
			const UINT dpi = HIWORD(wparam);
			const WindowScale next = normaliseScale(
				WindowScale { dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f, state->scale.text });
			// The suggested rectangle keeps the window inside the new monitor's work area.
			const auto* suggested = reinterpret_cast<const RECT*>(lparam);
			if (suggested != nullptr && window != nullptr) {
				SetWindowPos(window, nullptr, suggested->left, suggested->top,
					suggested->right - suggested->left, suggested->bottom - suggested->top,
					SWP_NOZORDER | SWP_NOACTIVATE);
			}
			if (next.device != state->scale.device) {
				state->scale = next;
				Event event;
				event.kind = EventKind::Window;
				event.window.kind = WindowEventKind::ScaleChanged;
				event.window.scale = next;
				ready.push_back(event);
			}
			return 0;
		}
		case WM_SETFOCUS: {
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusGained;
			ready.push_back(event);
			return 0;
		}
		case WM_KILLFOCUS: {
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::FocusLost;
			ready.push_back(event);
			return 0;
		}
		case WM_PAINT: {
			// A Win32 window must validate the update region or it is repainted forever.
			ValidateRect(window, nullptr);
			Event event;
			event.kind = EventKind::Window;
			event.window.kind = WindowEventKind::Exposed;
			event.window.size = state->size;
			ready.push_back(event);
			return 0;
		}
		case WM_ERASEBKGND:
			// The renderer owns every pixel; erasing would flash the background first.
			return 1;
		case WM_SHOWWINDOW:
			state->visible = wparam != 0;
			return 0;
		case WM_SETCURSOR:
			if (!state->cursorVisible && LOWORD(lparam) == HTCLIENT) {
				SetCursor(nullptr);
				return TRUE;
			}
			break;
		case WM_KEYDOWN:
		case WM_SYSKEYDOWN:
			translateKey(wparam, static_cast<UINT>((lparam >> 16) & 0xFF),
				     (lparam & 0x01000000) != 0, true,
				     (lparam & (1 << 30)) != 0);
			return 0;
		case WM_KEYUP:
		case WM_SYSKEYUP:
			translateKey(wparam, static_cast<UINT>((lparam >> 16) & 0xFF),
				     (lparam & 0x01000000) != 0, false, false);
			return 0;
		case WM_CHAR:
		case WM_SYSCHAR:
			translateChar(wparam);
			return 0;
		case WM_TOUCH:
			translateTouch(reinterpret_cast<HTOUCHINPUT>(lparam), LOWORD(wparam));
			return 0;
		case WM_GESTURENOTIFY: {
			GESTURECONFIG config {};
			config.dwID = 0;
			config.dwWant = GC_ZOOM | GC_ROTATE | GC_PAN
				| GC_PAN_WITH_SINGLE_FINGER_VERTICALLY | GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY
				| GC_PAN_WITH_GUTTER | GC_PAN_WITH_INERTIA;
			config.dwBlock = 0;
			SetGestureConfig(window, 0, 1, &config, sizeof(config));
			return 0;
		}
		case WM_GESTURE:
			translateGesture(reinterpret_cast<HGESTUREINFO>(lparam));
			return 0;
		case WM_DROPFILES: {
		auto drop = reinterpret_cast<HDROP>(wparam);
		POINT point { 0, 0 };
		DragQueryPoint(drop, &point);
		Event event;
		event.kind = EventKind::Drop;
		event.drag.x = point.x;
		event.drag.y = point.y;
		event.drag.allowed = static_cast<DragDropEffects>(DragDropEffect::Copy);
		event.drag.proposed = event.drag.allowed;
		ready.push_back(event);
		DragFinish(drop);
		return 0;
		}
		case WM_IME_STARTCOMPOSITION:
			return 0;
		case WM_IME_ENDCOMPOSITION: {
			if (state != nullptr && state->textInputEnabled) {
				Event event;
				event.kind = EventKind::TextEditing;
				ready.push_back(event);
			}
			return 0;
		}
		case WM_IME_COMPOSITION: {
			if (state == nullptr || !state->textInputEnabled)
				return 0;
			HIMC context = ImmGetContext(window);
			if (context == nullptr)
				return 0;
			if ((lparam & GCS_RESULTSTR) != 0) {
				const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
				if (bytes > 0) {
					std::wstring wide(static_cast<std::size_t>(bytes / 2), L'\0');
					ImmGetCompositionStringW(context, GCS_RESULTSTR, wide.data(), static_cast<DWORD>(bytes));
					const std::string utf8 = Win32::utf8FromWide(wide.data(), static_cast<int>(wide.size()));
					Event event;
					event.kind = EventKind::Text;
					event.text.length = static_cast<std::uint8_t>(std::min<std::size_t>(utf8.size(), sizeof(event.text.text)));
					std::memcpy(event.text.text, utf8.data(), event.text.length);
					ready.push_back(event);
				}
			}
			if ((lparam & GCS_COMPSTR) != 0) {
				const LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
				Event event;
				event.kind = EventKind::TextEditing;
				if (bytes > 0) {
					std::wstring wide(static_cast<std::size_t>(bytes / 2), L'\0');
					ImmGetCompositionStringW(context, GCS_COMPSTR, wide.data(), static_cast<DWORD>(bytes));
					const std::string utf8 = Win32::utf8FromWide(wide.data(), static_cast<int>(wide.size()));
					event.textEditing.length = static_cast<std::uint8_t>(std::min<std::size_t>(utf8.size(), sizeof(event.textEditing.text)));
					std::memcpy(event.textEditing.text, utf8.data(), event.textEditing.length);
					event.textEditing.cursor = static_cast<std::int32_t>(event.textEditing.length);
				}
				ready.push_back(event);
			}
			ImmReleaseContext(window, context);
			return 0;
		}
		default:
			break;
	}
	return handlePointerMessage(window, message, wparam, lparam);
}

LRESULT Win32Window::Impl::handlePointerMessage(HWND window, UINT message, WPARAM wparam,
						LPARAM lparam)
{
	switch (message) {
		case WM_MOUSEMOVE:
			translateMove(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
			return 0;
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
			translateButton(MouseButton::Left, true, message == WM_LBUTTONDBLCLK ? 2 : 1,
					GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
			return 0;
		case WM_LBUTTONUP:
			translateButton(MouseButton::Left, false, 0, GET_X_LPARAM(lparam),
					GET_Y_LPARAM(lparam));
			return 0;
		case WM_MBUTTONDOWN:
		case WM_MBUTTONDBLCLK:
			translateButton(MouseButton::Middle, true, message == WM_MBUTTONDBLCLK ? 2 : 1,
					GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
			return 0;
		case WM_MBUTTONUP:
			translateButton(MouseButton::Middle, false, 0, GET_X_LPARAM(lparam),
					GET_Y_LPARAM(lparam));
			return 0;
		case WM_RBUTTONDOWN:
		case WM_RBUTTONDBLCLK:
			translateButton(MouseButton::Right, true, message == WM_RBUTTONDBLCLK ? 2 : 1,
					GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
			return 0;
		case WM_RBUTTONUP:
			translateButton(MouseButton::Right, false, 0, GET_X_LPARAM(lparam),
					GET_Y_LPARAM(lparam));
			return 0;
		case WM_XBUTTONDOWN:
		case WM_XBUTTONDBLCLK:
		case WM_XBUTTONUP: {
			const MouseButton button = GET_XBUTTON_WPARAM(wparam) == XBUTTON1
				? MouseButton::Extra1
				: MouseButton::Extra2;
			translateButton(button, message != WM_XBUTTONUP,
					message == WM_XBUTTONDBLCLK ? 2 : 1, GET_X_LPARAM(lparam),
					GET_Y_LPARAM(lparam));
			return TRUE; // the documentation requires TRUE from an X-button message
		}
		case WM_MOUSEWHEEL:
		case WM_MOUSEHWHEEL: {
			// The wheel message carries screen coordinates, so they have to be converted.
			POINT point { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
			ScreenToClient(window, &point);
			Event event;
			event.kind = EventKind::MouseWheel;
			event.mouseWheel.x = point.x;
			event.mouseWheel.y = point.y;
			const float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam))
				/ static_cast<float>(WHEEL_DELTA);
			if (message == WM_MOUSEWHEEL) {
				event.mouseWheel.deltaY = notches;
			} else {
				event.mouseWheel.deltaX = notches;
			}
			event.mouseWheel.modifiers = modifiersFromKeyboard();
			ready.push_back(event);
			return 0;
		}
		default:
			break;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

void Win32Window::Impl::translateKey(WPARAM key, UINT scanCode, bool extended, bool pressed,
				     bool repeat)
{
	const KeyModifiers modifiers = modifiersFromKeyboard();
	Event event;
	event.kind = EventKind::Key;
	event.key.code = keyCodeFromVirtualKey(key);
	event.key.scancode = scancodeFromWin32(scanCode, extended, event.key.code);
	// A printable key reports the character it stands for - lower-case for letters - so a chord
	// like `Control+C` is recognisable even though `WM_CHAR` never arrives for it.
	if (pressed && key >= 'A' && key <= 'Z') {
		event.key.character = static_cast<char32_t>('a' + (key - 'A'));
	} else if (pressed && key >= '0' && key <= '9') {
		event.key.character = static_cast<char32_t>(key);
	}
	event.key.modifiers = modifiers;
	event.key.pressed = pressed;
	event.key.repeat = repeat;
	ready.push_back(event);
}

void Win32Window::Impl::translateChar(WPARAM character)
{
	if (!state->textInputEnabled) {
		return;
	}
	// `WM_CHAR` is UTF-16, so a code point outside the basic plane arrives as two messages: keep
	// the high half until the low half completes it.
	if (character >= 0xd800 && character <= 0xdbff) {
		pendingHighSurrogate = static_cast<char32_t>(character);
		return;
	}
	char32_t codepoint = static_cast<char32_t>(character);
	if (character >= 0xdc00 && character <= 0xdfff && pendingHighSurrogate != 0) {
		codepoint = 0x10000 + ((pendingHighSurrogate - 0xd800) << 10) + (codepoint - 0xdc00);
		pendingHighSurrogate = 0;
	}
	// Control characters (Backspace, Enter, Escape) reach `WM_CHAR` too; those are keys, not text.
	if (codepoint < 0x20 || codepoint == 0x7f) {
		return;
	}
	TextEvent text;
	appendTextCodePoint(text, codepoint);
	if (text.length == 0) {
		return;
	}
	Event event;
	event.kind = EventKind::Text;
	event.text = text;
	ready.push_back(event);
}

void Win32Window::Impl::translateButton(MouseButton button, bool pressed, std::uint8_t clicks,
				       int x, int y)
{
	Event event;
	event.kind = EventKind::MouseButton;
	event.mouseButton.x = x;
	event.mouseButton.y = y;
	event.mouseButton.button = button;
	event.mouseButton.pressed = pressed;
	event.mouseButton.clicks = clicks == 0 ? 1 : clicks;
	event.mouseButton.modifiers = modifiersFromKeyboard();
	ready.push_back(event);
}

void Win32Window::Impl::translateMove(int x, int y)
{
	Event event;
	event.kind = EventKind::MouseMove;
	event.mouseMove.x = x;
	event.mouseMove.y = y;
	event.mouseMove.dx = hasPointer ? x - lastPointerX : 0;
	event.mouseMove.dy = hasPointer ? y - lastPointerY : 0;
	event.mouseMove.modifiers = modifiersFromKeyboard();
	lastPointerX = x;
	lastPointerY = y;
	hasPointer = true;
	ready.push_back(event);
}

void Win32Window::Impl::translateTouch(HTOUCHINPUT handle, UINT count)
{
	if (handle == nullptr || count == 0) {
		return;
	}
	std::vector<TOUCHINPUT> inputs(count);
	if (GetTouchInputInfo(handle, count, inputs.data(), sizeof(TOUCHINPUT)) == 0) {
		CloseTouchInputHandle(handle);
		return;
	}
	for (const TOUCHINPUT& input : inputs) {
		TouchPhase phase = TouchPhase::Moved;
		if ((input.dwFlags & TOUCHEVENTF_DOWN) != 0) {
			phase = TouchPhase::Began;
		} else if ((input.dwFlags & TOUCHEVENTF_UP) != 0) {
			phase = TouchPhase::Ended;
		}
		POINT point { input.x / 100, input.y / 100 };
		ScreenToClient(window, &point);
		Event event;
		event.kind = EventKind::Touch;
		event.touch.id = static_cast<std::uint32_t>(input.dwID);
		event.touch.x = point.x;
		event.touch.y = point.y;
		event.touch.phase = phase;
		event.touch.modifiers = modifiersFromKeyboard();
		ready.push_back(event);
	}
	CloseTouchInputHandle(handle);
}

void Win32Window::Impl::translateGesture(HGESTUREINFO handle)
{
	if (handle == nullptr) {
		return;
	}
	GESTUREINFO info {};
	info.cbSize = sizeof(info);
	if (GetGestureInfo(handle, &info) == 0) {
		CloseGestureInfoHandle(handle);
		return;
	}
	POINT location { info.ptsLocation.x, info.ptsLocation.y };
	ScreenToClient(window, &location);
	Event event;
	event.kind = EventKind::Gesture;
	event.gesture.x = location.x;
	event.gesture.y = location.y;
	event.gesture.modifiers = modifiersFromKeyboard();
	switch (info.dwID) {
		case GID_ZOOM: {
			const double distance = static_cast<double>(info.ullArguments);
			event.gesture.kind = GestureKind::Pinch;
			event.gesture.fingers = 2;
			event.gesture.scale = lastZoomDistance > 0.0 && distance > 0.0
				? static_cast<float>(distance / lastZoomDistance) : 1.0f;
			lastZoomDistance = distance;
			break;
		}
		case GID_PAN: {
			event.gesture.kind = GestureKind::Pan;
			event.gesture.fingers = 1;
			if (hasPanPoint) {
				event.gesture.deltaX = static_cast<float>(location.x - lastPanPoint.x);
				event.gesture.deltaY = static_cast<float>(location.y - lastPanPoint.y);
			}
			lastPanPoint = location;
			hasPanPoint = true;
			break;
		}
		case GID_ROTATE: {
			event.gesture.kind = GestureKind::Rotate;
			event.gesture.fingers = 2;
			constexpr double pi = 3.14159265358979323846;
			event.gesture.rotation = static_cast<float>(
				(static_cast<double>(info.ullArguments) / 65535.0) * 4.0 * pi - 2.0 * pi);
			break;
		}
		case GID_TWOFINGERTAP:
			event.gesture.kind = GestureKind::DoubleTap;
			event.gesture.fingers = 2;
			break;
		case GID_PRESSANDTAP:
			event.gesture.kind = GestureKind::Tap;
			event.gesture.fingers = 1;
			break;
		default:
			CloseGestureInfoHandle(handle);
			return;
	}
	CloseGestureInfoHandle(handle);
	ready.push_back(event);
}

bool Win32Window::Impl::pump(Event& event)
{
	if (!ready.empty()) {
		event = ready.front();
		ready.pop_front();
		return true;
	}
	MSG message {};
	// Drain the queue until something worth reporting comes out of it.
	while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
		if (message.message == WM_QUIT) {
			state->quitRequested = true;
			Event quit;
			quit.kind = EventKind::Quit;
			ready.push_back(quit);
		} else {
			// TranslateMessage is what turns a WM_KEYDOWN into the WM_CHAR that carries text.
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		if (!ready.empty()) {
			event = ready.front();
			ready.pop_front();
			return true;
		}
	}
	return false;
}

Win32Window::Win32Window(const WindowDescriptor& descriptor)
	: impl_(std::make_unique<Impl>()), state_(windowStateFrom(descriptor))
{
	impl_->instance = GetModuleHandleW(nullptr);
	// Awareness has to be in place before the first window exists, or the OS never sends it a
	// DPI change.
	requestPerMonitorAwareness();
	impl_->state = &state_;

	// One class per process: registering it a second time is not an error, it just reports that
	// it already exists.
	WNDCLASSEXW windowClass {};
	windowClass.cbSize = sizeof(windowClass);
	// `CS_DBLCLKS` is what makes Windows deliver the double-click messages the click counter needs.
	windowClass.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
	windowClass.lpfnWndProc = &Impl::windowProc;
	windowClass.hInstance = impl_->instance;
	windowClass.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
	windowClass.lpszClassName = kWindowClass;
	if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
		throw std::runtime_error("Sph::Win32Window: RegisterClassExW failed");
	}

	const DWORD style = descriptor.resizable
		? WS_OVERLAPPEDWINDOW
		: (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
	// The descriptor asks for a *client* size, so the frame has to be added around it; otherwise
	// the drawable is smaller than requested by the caption and the borders.
	RECT rect { 0, 0, state_.size.width > 0 ? state_.size.width : 1,
		    state_.size.height > 0 ? state_.size.height : 1 };
	AdjustWindowRectEx(&rect, style, FALSE, 0);
	const int width = rect.right - rect.left;
	const int height = rect.bottom - rect.top;
	const int x = state_.position.x >= 0 ? state_.position.x : CW_USEDEFAULT;
	const int y = state_.position.y >= 0 ? state_.position.y : CW_USEDEFAULT;

	impl_->window = CreateWindowExW(0, kWindowClass, L"", style, x, y, width, height, nullptr,
					nullptr, impl_->instance, impl_.get());
	if (impl_->window == nullptr) {
		throw std::runtime_error("Sph::Win32Window: CreateWindowExW failed");
	}
	state_.scale = normaliseScale(
		WindowScale { static_cast<float>(dpiForWindow(impl_->window)) / 96.0f, 1.0f });
	DragAcceptFiles(impl_->window, TRUE);
	RegisterTouchWindow(impl_->window, 0);

	setTitle(descriptor.title);
	if (state_.visible) {
		show();
	}
	if (state_.fullscreen) {
		setFullscreen(true);
	}
}

Win32Window::~Win32Window()
{
	if (impl_ != nullptr && impl_->window != nullptr) {
		DestroyWindow(impl_->window);
	}
}

const char* Win32Window::backendName() const noexcept
{
	return "win32";
}

Kld::WindowSystem Win32Window::system() const noexcept
{
	return Kld::WindowSystem::Windows;
}

bool Win32Window::isValid() const noexcept
{
	return impl_ != nullptr && impl_->window != nullptr;
}

Kld::SystemWindowInfo Win32Window::nativeWindowInfo() const
{
	Kld::SystemWindowInfo info;
	if (!isValid()) {
		info.unsupportedReason = "the Win32 window was not created";
		return info;
	}
	// Direct3D and Vulkan take the HWND; WGL and EGL additionally take the HINSTANCE, which is
	// the display slot in this descriptor.
	info.system = Kld::WindowSystem::Windows;
	info.display = impl_->instance;
	info.window = impl_->window;
	return info;
}

Extent Win32Window::clientSize() const
{
	RECT rect {};
	if (!isValid() || GetClientRect(impl_->window, &rect) == 0) {
		return state_.size;
	}
	return Extent { rect.right - rect.left, rect.bottom - rect.top };
}

WindowScale Win32Window::scale() const
{
	return state_.scale;
}

void Win32Window::resize(const Extent& size)
{
	if (!isValid()) {
		return;
	}
	state_.size = size;
	SetWindowPos(impl_->window, nullptr, 0, 0, size.width, size.height,
		     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

Position Win32Window::position() const
{
	if (!isValid()) {
		return state_.position;
	}
	POINT origin { 0, 0 };
	if (ClientToScreen(impl_->window, &origin) == 0) {
		return state_.position;
	}
	return Position { origin.x, origin.y };
}

void Win32Window::move(const Position& position)
{
	if (!isValid()) {
		return;
	}
	state_.position = position;
	SetWindowPos(impl_->window, nullptr, position.x, position.y, 0, 0,
		     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win32Window::setTitle(std::string_view title)
{
	if (!isValid()) {
		return;
	}
	state_.title.assign(title);
	const std::wstring wide = Win32::wideFromUtf8(state_.title);
	SetWindowTextW(impl_->window, wide.c_str());
}

void Win32Window::show()
{
	if (!isValid()) {
		return;
	}
	state_.visible = true;
	ShowWindow(impl_->window, SW_SHOW);
	SetForegroundWindow(impl_->window);
}

void Win32Window::hide()
{
	if (!isValid()) {
		return;
	}
	state_.visible = false;
	ShowWindow(impl_->window, SW_HIDE);
}

bool Win32Window::isVisible() const
{
	return state_.visible;
}

void Win32Window::setFullscreen(bool fullscreen)
{
	if (!isValid() || state_.fullscreen == fullscreen) {
		return;
	}
	state_.fullscreen = fullscreen;
	if (fullscreen) {
		// Remember where the window was, because the way back is "put it there again".
		GetWindowRect(impl_->window, &impl_->windowedRect);
		MONITORINFO monitor {};
		monitor.cbSize = sizeof(monitor);
		const HMONITOR handle = MonitorFromWindow(impl_->window, MONITOR_DEFAULTTONEAREST);
		if (GetMonitorInfoW(handle, &monitor) == 0) {
			state_.fullscreen = false;
			return;
		}
		SetWindowLongPtrW(impl_->window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
		SetWindowPos(impl_->window, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top,
			     monitor.rcMonitor.right - monitor.rcMonitor.left,
			     monitor.rcMonitor.bottom - monitor.rcMonitor.top,
			     SWP_FRAMECHANGED | SWP_NOACTIVATE);
		return;
	}
	SetWindowLongPtrW(impl_->window, GWL_STYLE,
			  WS_OVERLAPPEDWINDOW | WS_VISIBLE);
	SetWindowPos(impl_->window, HWND_TOP, impl_->windowedRect.left, impl_->windowedRect.top,
		     impl_->windowedRect.right - impl_->windowedRect.left,
		     impl_->windowedRect.bottom - impl_->windowedRect.top,
		     SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

bool Win32Window::isFullscreen() const
{
	return state_.fullscreen;
}

void Win32Window::setCursorVisible(bool visible)
{
	state_.cursorVisible = visible;
	// Nothing is called here on purpose: `WM_SETCURSOR` runs every time the pointer moves over the
	// client area, and it is the only place where answering actually sticks. Setting the cursor
	// directly would be undone by the next mouse move.
	if (!visible && isValid()) {
		SetCursor(nullptr);
	}
}

Clipboard* Win32Window::clipboard()
{
	if (!clipboard_)
		clipboard_ = std::make_unique<Win32Clipboard>();
	return clipboard_.get();
}

bool Win32Window::beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
{
	if (!isValid() || impl_ == nullptr)
		return false;
	return win32BeginDrag(impl_->window, payload, static_cast<std::uint8_t>(allowedEffects));
}

void Win32Window::setOwner(Window* owner)
{
	state_.owner = owner;
	HWND native = nullptr;
	if (owner != nullptr) {
		const Kld::SystemWindowInfo info = owner->nativeWindowInfo();
		native = static_cast<HWND>(info.window);
	}
	if (impl_ != nullptr && impl_->window != nullptr) {
		SetWindowLongPtrW(impl_->window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(native));
		if (impl_->ownerWindow != nullptr && impl_->ownerWindow != native && state_.modal)
			EnableWindow(impl_->ownerWindow, TRUE);
		impl_->ownerWindow = native;
		if (native != nullptr && state_.modal)
			EnableWindow(native, FALSE);
	}
}

Window* Win32Window::owner() const
{
	return state_.owner;
}

void Win32Window::setModal(bool modal)
{
	state_.modal = modal;
	if (impl_ != nullptr && impl_->ownerWindow != nullptr)
		EnableWindow(impl_->ownerWindow, modal ? FALSE : TRUE);
}

bool Win32Window::isModal() const
{
	return state_.modal;
}

void Win32Window::setTextInputEnabled(bool enabled)
{
	state_.textInputEnabled = enabled;
	if (impl_ != nullptr && impl_->window != nullptr) {
		if (!enabled && impl_->suspendedContext == nullptr)
			impl_->suspendedContext = ImmAssociateContext(impl_->window, nullptr);
		else if (enabled && impl_->suspendedContext != nullptr) {
			ImmAssociateContext(impl_->window, impl_->suspendedContext);
			impl_->suspendedContext = nullptr;
		}
	}
}

bool Win32Window::supportsTextComposition() const
{
	return true;
}

void Win32Window::injectEvent(const Event& event)
{
	impl_->ready.push_back(event);
}

bool Win32Window::pollEvent(Event& event)
{
	if (!isValid()) {
		return false;
	}
	return impl_->pump(event);
}

void Win32Window::waitForEvents(int timeoutMilliseconds)
{
	if (!isValid()) {
		return;
	}
	if (!impl_->ready.empty()) {
		return;
	}
	// `MsgWaitForMultipleObjects` is the Win32 way to sleep until a message arrives: it wakes for
	// input, and the timeout wakes it for nothing, which is what a frame-paced loop needs.
	if (timeoutMilliseconds < 0) {
		MsgWaitForMultipleObjects(0, nullptr, FALSE, INFINITE, QS_ALLINPUT);
	} else {
		MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(timeoutMilliseconds),
					  QS_ALLINPUT);
	}
	// The messages are still queued; `pump` translates the first one it finds.
}

void Win32Window::requestClose()
{
	if (!isValid()) {
		return;
	}
	// The same path the system's close button takes, so there is one way to close a window.
	PostMessageW(impl_->window, WM_CLOSE, 0, 0);
}

}
