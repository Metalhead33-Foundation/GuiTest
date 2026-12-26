\page mod_sepha Sepha

# Sepha

![Mascot](Sepha.jpg)

Sepha is the window layer: one abstract class for a drawable and its event stream, one
implementation per windowing system, and one factory that decides which of them a host gets.
It is the hand-rolled replacement for the windowing library the application used to depend on -
window creation, events, keyboard and mouse input, text input, fullscreen and the native handles
a Kaldi backend is created from, with no third-party windowing library in the middle.

**Status: partial.** The contract, the factory and **six backends** exist. Two are validated on
this repository's host against a live X server: **X11 (Xlib)** and **XCB**, the latter through
the factory - input translation, plus a full render by `libKaldiGL` (`EGL_EXT_platform_xcb` with a
GLX fallback) and by `libKaldiVK` (`VK_KHR_xcb_surface`). **Wayland** is built here but not
exercised - there is no compositor on an X11 machine. **Win32**, **Cocoa** and **Android** are
written and reviewed but *not compiled*; they need their own hosts. iOS has no backend on purpose.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Sepha` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_SEPHA_EXPORT` while building, `MH_SEPHA_API` for consumers |
| Consumer hook | `include(Lib/Sepha/Sepha.pri)` adds the include path and links `-lSepha`, `-lEuphemy` and `-lElvavena` |
| Dependency | **Kaldi - headers only**: `Lib/Kaldi/KldNativeWindow.hpp` defines the `Kld::SystemWindowInfo` descriptor this module produces, and Sepha links no Kaldi library. **Elvavena and Euphemy** provide shared string, file and memory helpers (`ElvStringUtil`, `Euph::Io::File`, etc.). A backend adds its own windowing library (`xcb`, `X11`, `user32`, `Cocoa`, `android`) |
| Optional dependencies | One per backend, each gated by `MH_SEPHA_HAS_<SYSTEM>`, the same shape Euphemy uses for io_uring and Haruka for PortAudio: `xcb` + `xcb-keysyms` (XCB — no Xlib link), `x11` (Xlib), `win32` scope (Win32, linking `-limm32 -lshell32 -lole32 -luuid -lcomdlg32`), `macx` scope + `-framework Cocoa` (Cocoa), `android` scope + `-landroid` (Android). Additional optional helpers: `xkbcommon` (`xkbcommon-compose`), `xrandr`, `xi`, `xcursor`, `xscrnsaver`, `xcb-randr`, `xcb-xinput`, `xcb-cursor`, `xcb-render`, `xcb-xkb`, `xcb-imdkit`, `dbus-1`, and `wayland-client`/`wayland-egl`/`wayland-protocols` (incl. `text-input-unstable-v3` and fractional-scale XML). A build with no backend at all is supported: `createWindow()` then hands back the null window and the application still runs |

## Implemented

| Header | Contents |
|---|---|
| `SphWindow.hpp` | The contract. `Window` - the abstract class: `nativeWindowInfo()`, `clientSize()`/`resize()`, `scale()`, `position()`/`move()`, `setTitle()`, `show()`/`hide()`/`isVisible()`, `setFullscreen()`/`isFullscreen()`, `setCursorVisible()`, `setTextInputEnabled()`, `pollEvent()`/`waitForEvents()`, `requestClose()`, plus `backendName()`, `system()` and the `isValid() == nativeWindowInfo().usable()` invariant. It also owns the input vocabulary: `KeyCode`, `KeyModifier(s)`, `MouseButton`, `WindowScale` and the payloads one `Event` carries |
| `SphWindowFactory.hpp` / `.cpp` | `WindowDescriptor`, `createWindow()` (native, else null), `createNativeWindow()` (`nullptr` when this build has no backend), `createNullWindow()`, `nativeBackendName()`, `nativeBackendAvailable()` |
| `Platform/SphWindowState.hpp` | `WindowState` - the bookkeeping every backend keeps (size, position, title, visibility, mode flags, display scale) and `windowStateFrom()` |
| `Platform/SphDisplayScale.hpp` | The pure display-scale helpers: `parseDisplayDecimal()`, `xftDpiFromResourceString()`, `windowScaleFromXftDpi()` and `windowScaleFromMonitorSize()`, shared by the two X11 backends and testable without a server |
| `Platform/SphScancode.hpp` | Shared evdev/named-key-to-`Scancode` helpers used by the non-X11 backends |
| `Platform/SphTextCompose.hpp` | Header-only `xkbcommon-compose` wrapper that turns dead-key sequences into `TextEditingEvent` pre-edits and `TextEvent` commits |
| `Platform/SphX11Keysyms.hpp` | The X11 keysym table, the modifier masks, the chord-versus-text rule and the UTF-8 encoder, shared by the two X11 backends |
| `Platform/SphX11Window.hpp` / `.cpp` | `X11Window` - Xlib: `Display*` plus `Window`, `XkbSetDetectableAutoRepeat`, ICCCM/EWMH requests, inferred multi-click, buttons 4-7 as the wheel |
| `SphInputScript.hpp` / `.cpp` | Deterministic text-script grammar (`key`, `text`, `textediting`, `move`, `rawmove`, `click`, `wheel`, `drag*`, `language`, `touch`, `gamepad`, `gesture`, `resize`, `wait`, `close`) replayed through `Window::injectEvent()` |
| `Platform/SphXcbWindow.hpp` / `.cpp` | `XcbWindow` - XCB: the same protocol through cookies and replies, `xcb_key_symbols` for keysyms, returning `Kld::WindowSystem::Xcb` with `xcb_connection_t*` + `xcb_window_t` directly (opens no Xlib connection) |
| `Platform/SphXcbXim.hpp` / `.cpp` | Optional `xcb-imdkit` XIM adapter for `XcbWindow` (pre-edit, commit, spot-location anchor) |
| `Platform/SphGamepad.hpp` / `.cpp` | Linux `evdev` `GamepadManager` (`inotify` hotplug, `EventKind::GamepadDevice`, `FF_RUMBLE`), `GamepadTranslator`, radial/trigger deadzones and `ABS_HAT0X`/`ABS_HAT0Y` D-pad mapping |
| `Platform/SphClipboard.hpp` / `.cpp` | Format-to-bytes `ClipboardPayload`, `Clipboard` adapter contract and `NullClipboard` recorder |
| `Platform/SphX11Clipboard.hpp` / `.cpp`, `SphXcbClipboard.hpp` / `.cpp`, `SphWin32Clipboard.hpp` / `.cpp`, `SphCocoaClipboard.hpp` / `.mm`, `SphAndroidClipboard.hpp` / `.cpp` | Per-platform clipboard adapters (X11/XCB selection serving, Win32 `CF_UNICODETEXT`/`CF_HDROP`, Cocoa `NSPasteboard`, Android JNI bridge; Wayland clipboard lives in `SphWaylandWindow`) |
| `Platform/SphWin32Drag.hpp` / `.cpp`, `Platform/SphWin32Text.hpp` | Win32 OLE `DoDragDrop` / `WM_DROPFILES` drag-and-drop and Win32 IME/UTF-16 helpers |
| `Platform/SphPlatformServices.hpp` / `.cpp`, `SphPlatformServicesFactory.cpp` | `PlatformServices` contract (monitors/work areas, display modes, power status, tray items, native dialogs, idle inhibition), `NullPlatformServices`, placement helpers and `createPlatformServices()` factory |
| `Platform/SphLinuxPlatformServices.hpp` / `.cpp`, `SphWin32PlatformServices.hpp` / `.cpp`, `SphCocoaPlatformServices.hpp` / `.mm`, `SphAndroidPlatformServices.hpp` / `.cpp` | Per-platform `PlatformServices` implementations (Linux XRandR/sysfs/zenity/D-Bus ScreenSaver/XScreenSaver, Win32, Cocoa, Android host bridge) |
| `Platform/SphPlatformAdapters.hpp` / `.cpp` | Pure platform helpers (`applyNetWorkArea`, `parseSysfsPowerStatus`, clipboard URI/file-list codecs, `RelativePointerAccumulator`, `premultiplyCursorArgb32`, `clampedCursorHotspot`, `computeRefreshMillihertz`, `bcp47FromXkbGroupName`) |
| `Access/SphAtSpi.hpp` / `.cpp`, `Access/SphAtSpiDbus.hpp` / `.cpp` | Transport-neutral AT-SPI roles/states/tree (`AtSpiTree`, `AtSpiServer`, `RecordingAtSpiTransport`) and optional libdbus `DbusAtSpiTransport` |
| `Platform/SphWin32Window.hpp` / `.cpp` | `Win32Window` - a `WNDPROC`, `WM_CHAR` for text, `WM_SETCURSOR` for the pointer, `MsgWaitForMultipleObjects` for the wait |
| `Platform/SphCocoaWindow.hpp` / `.mm` | `CocoaWindow` - `NSWindow` plus one local event monitor, `NSEvent.characters` for composed text, points-to-pixels conversion for the descriptor |
| `Platform/SphAndroidWindow.hpp` / `.cpp` | `AndroidWindow` - a borrowed `ANativeWindow` and `handleInputEvent()` for the `AInputEvent`s the activity forwards |
| `Platform/SphWaylandWindow.hpp` / `.cpp` | `WaylandWindow` - `xdg-shell` for the surface role, `wl_seat`/xkbcommon for input, and the `wl_egl_window` a GL renderer needs. The `xdg-shell` protocol code is generated at build time by `wayland-scanner` |
| `Platform/SphNullWindow.hpp` / `.cpp` | `NullWindow` - the window that exists everywhere and draws nowhere: it records what it is told, reports no drawable and no events, and turns one `requestClose()` into one `Quit` |
| `SephaLib.hpp` | The export macro |

## Design notes

- **One Kaldi dependency, and it is a struct.** `nativeWindowInfo()` returns
  `Kld::SystemWindowInfo`; that is the entire coupling between the window layer and the renderer.
  The window produces the descriptor, Lotte passes it to a backend, and neither end knows the
  other. `Lib/Kaldi/KldNativeWindow.hpp` explains why the descriptor is a plain aggregate.
- **No `swapBuffers()`.** Which call presents a frame depends on the graphics API, not on the
  window, so presenting stays with the backend that owns the surface.
- **Keys are Sepha's own vocabulary, deliberately aligned with Lotte's.** Sepha sits below every
  consumer, so it cannot include `Lib/Lotte/Gui/Core/LteKeyEvent.hpp`; the two sets share the modifier
  bit values and the `character` convention so a host's adapter is a table lookup. The file block
  of `SphWindow.hpp` records the finding, as `docs/REUSE.md` §3.2 asks.
- **Display scale is a query, and a change is an event.** `scale()` returns `Sph::WindowScale` -
  physical pixels per logical pixel (`1.0` is 96 dpi) plus an accessibility text multiplier - and
  a backend that can observe a change reports `WindowEventKind::ScaleChanged`. The X11 backends
  query the monitor under the window with XRandR and fall back to the session `Xft.dpi` resource
  (through the shared parser in `Platform/SphDisplayScale.hpp`); Wayland follows the entered
  `wl_output` and `wp_fractional_scale_v1`; Win32 requests per-monitor-v2 awareness and follows
  `WM_DPICHANGED`; Cocoa reads `backingScaleFactor` and its backing-properties notification;
  Android takes the density from the host through `setScale()`. A backend that cannot ask its
  system answers the default, which is exactly the old behaviour.
- **Two X11 backends, one keysym table.** They speak the same protocol through different APIs, so everything protocol-level (keysyms, modifier bits, text encoding) lives once in `SphX11Keysyms.hpp`. The factory prefers XCB, because its event handling carries no Xlib global state; the Xlib backend links Xlib for its connection (and GLX/`VK_KHR_xlib_surface` consumers open one where their API requires it), while the XCB backend keeps its own dependency list to XCB plus the optional XInput/XRandR extensions.
- **Text is the platform's composition, and it is gated.** Every backend derives the chord character from the key and the typed text from the layout or input method, suppresses text while Control/Alt/Command is held, and delivers nothing until `setTextInputEnabled(true)` - which is why a game can leave an IME alone.
- **A closed display and an unloaded GL driver do not mix.** Closing an X display *after* the GL library it rendered with was `dlclose`d segfaults inside `XCloseDisplay`: the driver's close-display hook outlives the code it points at. That is a property of the host's teardown order (and the reason the Sandbox leaves its last destructor to the operating system), not of the backend; keeping `libGL` loaded - linking it directly is enough - avoids it.
- **The session picks the backend, not the build.** A Unix host can carry X11, XCB and Wayland at once, so `createNativeWindow()` asks the environment which compositor is running (`WAYLAND_DISPLAY`, then `DISPLAY`), and only falls back to the compile-time order when neither answers. The window own `backendName()` is always the authoritative answer.
- **`isValid()` is a statement about the OS window**, not about the object: the null window is a
  perfectly good object with no window behind it, which is how a host tells "headless on purpose"
  from "the backend could not create one".
- **iOS has no backend, on purpose.** There is no Metal backend in Kaldi, so a `UIWindow` /
  `CAMetalLayer` drawable would have no consumer - the same reason `Kld::WindowSystem` has no
  iOS enumerator.
- **Frame pacing and vsync belong to the graphics backend.** A window that promised them would
  have to know the graphics API, so swap/present pacing stays in Kaldi backends rather than in
  `Sph::Window`.

## Text composition, physical keys and scripted input

Three input facilities landed together, because each one needs the other two to be useful:

- **Composition** (`SphX11Window` / `SphXcbWindow` / `SphWaylandWindow` / `SphCocoaWindow`). The
  Xlib backend uses XIM (`XOpenIM`/`XCreateIC`, pre-edit callbacks, `XFilterEvent`,
  `Xutf8LookupString`); the XCB backend speaks the same protocol through `xcb-imdkit`
  (`SphXcbXim`: `xcb_xim_filter_event` before key translation, `xcb_xim_forward_event` for the
  trigger keys, `commit_string`/`preedit_draw` mapped to `TextEvent`/`TextEditingEvent`). Both X11
  backends also load `xkbcommon-compose` (`SphTextCompose.hpp`), so dead-key sequences work on a
  bare `Xvfb` as well as through XIM. Wayland binds `zwp_text_input_v3` (generated by
  `wayland-scanner` when `wayland-protocols` has the XML): `preedit_string`/`commit_string` are
  double-buffered to the protocol's `done` state commit. Cocoa carries an `NSTextInputClient`
  view (`SephaInputView`) and calls `interpretKeyEvents:` on key presses. A pre-edit arrives as
  `EventKind::TextEditing` with the caret in bytes, and the commit arrives as `TextEvent`;
  `supportsTextComposition()` reflects the IM/compose availability.
- **Physical keys** (`Sph::Scancode`). `KeyCode` names keys whose meaning survives a layout change;
  the letters, digits and punctuation do not, so `KeyEvent::scancode` names the *position* using the
  evdev numbering. An X server on Linux numbers its keycodes `evdev + 8`, so `SphX11Keysyms.hpp`
  maps with a subtraction and falls back to the unshifted keysym for a server that does not. A game
  binds `Scancode::W` and gets the same physical key on AZERTY; a text field keeps reading
  `KeyEvent::code` and `TextEvent`.
- **Scripted input** (`Sph::InputScript`). A small text grammar - `key w down`, `text "hello"`,
  `textediting "pre" 2`, `move`, `click`, `wheel`, `dragenter 10 20 copy+move move`, `dragover`,
  `dragleave`, `drop`, `language "hu-HU"`, `touch down 0 10 20 0.5`, `gamepad button a down`,
  `gamepad axis lx -0.5`, `gesture pinch 30 40 1.5`, `resize`, `wait`, `close` - parsed strictly (a
  bad line names its line number) and replayed through `Window::injectEvent`. Replay is
  post-translation, so it proves what a host does with an event without needing a display, which
  is what makes the demo and test paths deterministic; the `Lib/Sepha/Platform/` tests that drive
  real server input are the ones that prove the translation.
- **Composition and input-language contract.** `TextEditingEvent` is a pre-edit update; an empty
  pre-edit ends the composition without a commit, and a following `TextEvent` commits it (a host
  adapter maps that pair to `Lotte::Gui::TextInput::setCompositionText()` and
  `commitComposition()`). `Window::setTextInputCursor()` is the best-effort candidate-window
  anchor (implemented via XIM `XNSpotLocation` on X11/XCB, `zwp_text_input_v3` on Wayland, and
  Win32 IME), and `WindowEventKind::InputLanguageChanged` with a `LanguageEvent` BCP-47 tag
  reports keyboard language changes, with `Window::inputLanguage()` answering the current tag.
  Non-Linux and Wayland live validation remains deferred (\ref doc_sdk_roadmap §8).
- **Owner and modality flags.** `Window::setOwner`/`owner()` and `Window::setModal`/`isModal()`
  are best-effort virtuals: the defaults do nothing / answer false, the null window records them
  in `WindowState`, and the platform backends implement them (X11/XCB `WM_TRANSIENT_FOR` +
  `_NET_WM_STATE_MODAL`, Wayland `xdg_toplevel.set_parent`, Win32 `GWLP_HWNDPARENT` +
  `EnableWindow`, Cocoa child window/sheet, Android bookkeeping).

## Platform notes

- **Linux (X11/XCB):** validated live for window creation, events, clipboard, XDND, XIM/`xcb-imdkit`
  (plus `xkbcommon-compose` fallback), XRandR monitors/display modes, `evdev` gamepads/haptics,
  relative pointer lock, hardware/custom cursors, idle inhibition, and modal/owner hints.
- **Wayland:** built on Linux with `xdg-shell`, `zwp_text_input_v3`, `wp_fractional_scale_v1`,
  `wl_data_device` clipboard/drag-drop, and `xdg_toplevel.set_parent`; live compositor testing is
  deferred.
- **Win32, Cocoa, Android:** compile-guarded adapters exist for clipboard, drag-and-drop, IME,
  platform services, and modal/owner flags; native builds/live validation and Win32/Cocoa gamepad
  polling are deferred (\ref doc_sdk_roadmap §8).

## TODOs and known gaps

- [ ] **[Deferred]** Compile and validate **Win32**, **Cocoa**, and **Android** backends on
      their own platforms, then run the `[sepha][window][native]` parity suite
      (\ref doc_sdk_roadmap §8).
- [ ] **[Deferred]** Exercise the **Wayland** backend against a live compositor (creation, input,
      fractional scaling, `zwp_text_input_v3`, `wl_data_device`, and `xdg_toplevel.set_parent`).
- [ ] **A native cursor on Wayland.** `setCursorVisible()` records the request, but hiding a
      pointer requires setting a `wl_cursor` through `wl_pointer.set_cursor`, which this backend
      does not implement yet.
- [ ] **[Deferred]** **An Android integration example.** The activity hookup
      (`surfaceCreated`/`surfaceDestroyed`/`onInputEvent`) belongs to the host and is not written
      down yet.
- [ ] **[Deferred]** Non-Linux **relative pointer lock**: Wayland
      `zwp_pointer_constraints_v1` + `zwp_relative_pointer_v1`, Win32 `WM_INPUT` + `ClipCursor`,
      and Cocoa `CGAssociateMouseAndMouseCursorPosition` (\ref doc_sdk_roadmap §8).
- [ ] **[Deferred]** Non-Linux **gamepad backends**: Win32 (XInput/GameInput) and Cocoa
      (`GCController`) (\ref doc_sdk_roadmap §5, §8).
- [ ] **[Deferred]** Non-Linux **IME anchor, cursor, display-mode and idle-inhibit validation**:
      Wayland `set_cursor_rectangle`, plus Wayland/Win32/Cocoa/Android live validation for hardware
      cursors, display modes, lifecycle events and idle inhibition (\ref doc_sdk_roadmap §5, §8).
