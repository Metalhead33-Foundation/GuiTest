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
| Consumer hook | `include(Lib/Sepha/Sepha.pri)` adds the include path and `-lSepha` |
| Dependency | **Kaldi - headers only**: `Lib/Kaldi/KldNativeWindow.hpp` defines the `Kld::SystemWindowInfo` descriptor this module produces, and Sepha links no Kaldi library. **Elvavena and Euphemy** provide shared string, file and memory helpers (`ElvStringUtil`, `Euph::Io::File`, etc.). A backend adds its own windowing library (`xcb`, `X11`, `user32`, `Cocoa`, `android`) |
| Optional dependencies | One per backend, each gated by `MH_SEPHA_HAS_<SYSTEM>`, the same shape Euphemy uses for io_uring and Haruka for PortAudio: `xcb` + `xcb-keysyms` + `x11` (XCB), `x11` (Xlib), `win32` scope (Win32), `macx` scope + `-framework Cocoa` (Cocoa), `android` scope + `-landroid` (Android). Input-scale helpers are optional too: `xkbcommon` (`xkbcommon-compose`), `xrandr`, `xi`, `xcb-randr`, `xcb-xinput` and the Wayland fractional-scale XML. A build with no backend at all is supported: `createWindow()` then hands back the null window and the application still runs |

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
| `Platform/SphXcbWindow.hpp` / `.cpp` | `XcbWindow` - XCB: the same protocol through cookies and replies, `xcb_key_symbols` for keysyms, and an Xlib connection opened **only** to hand a renderer its `Display*` |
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

## TODOs and known gaps

- [x] **X11 (Xlib) and XCB backends**, validated against a live server: creation, the
      `Kld::SystemWindowInfo` descriptor, a resize round trip, key/text/motion/click/wheel
      translation, and a real `libKaldiGL` frame read back through `XGetImage`.
- [ ] **Verify Win32, Cocoa and Android.** All three are written and reviewed; none has compiled on
      this host. Each needs a build on its own platform, then the same test case the X11 backends
      have (`UnitTests` `[sepha][window][native]`).
- [x] **Wayland backend**, written and built: `xdg-shell`, `wl_seat`, xkbcommon keymaps and the
      `wl_egl_window` wrapper, with the protocol code generated at build time. **Not exercised** -
      there is no compositor on this host, so it needs a session before it can be trusted.
- [ ] **A native cursor on Wayland.** `setCursorVisible()` records the request, but hiding a
      pointer there means setting a `wl_cursor` of your own through `wl_pointer.set_cursor`, which
      this backend does not do yet - the compositor keeps drawing its own.
- [ ] **iOS has no backend, on purpose.** There is no Metal backend in Kaldi, so a `UIWindow` /
      `CAMetalLayer` drawable would have no consumer - the same reason `Kld::WindowSystem` has no
      iOS enumerator.
- [x] **Composition on every backend.** `X11Window` uses XIM when the session offers one;
      `XcbWindow` speaks XIM through `xcb-imdkit` (`SphXcbXim`, optional); both X11 backends fall
      back to `xkbcommon-compose` for dead-key sequences. Wayland binds `zwp_text_input_v3` when the
      compositor offers it, and Cocoa implements `NSTextInputClient` (`SephaInputView`). Pre-edits
      arrive as `TextEditingEvent` (empty ends a composition) and commits arrive as `TextEvent`;
      `supportsTextComposition()` reflects the actual IM/compose availability.
- [x] **Physical key identification.** `KeyEvent::scancode` carries `Sph::Scancode` on X11/XCB,
      Wayland, Win32, Cocoa and Android; `KeyCode` keeps the layout-independent meaning and
      `TextEvent` the composed text.
- [x] **Per-monitor scale changes on X11, fractional scales on Wayland.** X11 and XCB select XRandR
      `ScreenChangeNotify`, query the monitor under the window on configure/screen changes and emit
      `ScaleChanged` from the monitor's pixel/physical size (falling back to `Xft.dpi`). Wayland
      tracks every `wl_output`, follows `wl_surface.enter`/`leave`, and binds
      `wp_fractional_scale_v1` when the compositor offers fractional scales (125%, 150%, ...).
      Android relays host-provided scale through `setScale()`.
- [x] **Scripted input, and rolling the application's headless mode onto it.** Every window accepts
      `injectEvent()`; `Sph::InputScript` replays a strict text grammar through it and Sandbox's
      headless steps inject into the same window queue before `drainEvents()`, so a scripted step
      exercises `pollEvent()` -> dispatch -> handler rather than a parallel path.
- [x] **Touch, gamepad and gestures.** `TouchEvent`, `GamepadButtonEvent`, `GamepadAxisEvent` and
      `GestureEvent` are in the event vocabulary and script grammar, and NullWindow replays them.
      Adapters: Android multi-touch and gamepad key/axis events; Wayland `wl_touch`; X11/XCB
      XInput2 touch; Win32 `WM_TOUCH` and `WM_GESTURE`; Cocoa magnify/rotate/swipe/smart-magnify
      gestures. Drag/drop adapters (X11/XCB XDND, Win32 OLE/WM_DROPFILES, Cocoa NSDraggingSession,
      Wayland data-device) are implemented alongside them; a host can still feed events through
      `injectEvent()` on backends whose OS does not report a device.
- [ ] **[Deferred]** **An Android integration example.** The backend takes a borrowed `ANativeWindow`
      and forwarded input events, which is the only shape a library can have - the activity hookup
      (`surfaceCreated`/`surfaceDestroyed`/`onInputEvent`) belongs to the host and is not written
      down anywhere yet. Live Android, iOS, macOS/Cocoa, Win32, and Wayland validation remains
      **deferred for the time being** (\ref doc_sdk_roadmap §8).
- [x] **Relative mouse capture and pointer lock ("raw mouse look").** Implemented on X11/XCB and
      headless: `MouseMoveEvent` carries `raw`/`rawDx`/`rawDy`, `Window::isRelativePointerMode()`
      tracks capture state, `RelativePointerAccumulator` preserves sub-pixel motion,
      `SphInputScript` supports `rawmove`, and X11/XCB confine the pointer via `XGrabPointer` /
      `xcb_grab_pointer` with XInput2 `XI_RawMotion` (warp fallback when XI2 is absent).
      **Deferred** (\ref doc_sdk_roadmap §8): Wayland `zwp_pointer_constraints_v1` +
      `zwp_relative_pointer_v1`, Win32 `WM_INPUT` + `ClipCursor`, Cocoa
      `CGAssociateMouseAndMouseCursorPosition`.
- [x] **OS hardware cursor shapes and custom bitmaps.** Implemented on X11/XCB and headless:
      `PointerCursorShape` (renamed to avoid `<X11/X.h>`'s `CursorShape` macro), `CursorBitmap`,
      `setCursorShape`/`cursorShape`/`setCustomCursor`/`clearCustomCursor`/`hasCustomCursor`,
      `XcursorLibraryLoadCursor`/`XcursorImageLoadCursor` on X11, `xcb-cursor` + glyph-font
      fallback + XRender ARGB32 cursors on XCB, and `premultiplyCursorArgb32` /
      `clampedCursorHotspot` helpers. **Deferred**: Wayland/Win32/Cocoa/Android live validation
      (\ref doc_sdk_roadmap §5, §8).
- [x] **Desktop gamepad backends, hotplug, layout mapping and haptics.** Implemented for Linux
      `evdev` and headless (`Platform/SphGamepad.hpp`/`.cpp`): `GamepadManager` with `inotify`
      hotplug, `EventKind::GamepadDevice` (`GamepadDeviceEvent`), `GamepadTranslator`, radial stick
      and linear trigger deadzones, `ABS_HAT0X`/`ABS_HAT0Y` D-pad transitions, `FF_RUMBLE`
      output via `EVIOCSFF`, and `SphInputScript` `gamepad connect`/`disconnect`. **Deferred**:
      Win32 (XInput/GameInput) and Cocoa (`GCController`) backends (\ref doc_sdk_roadmap §5, §8).
- [x] **Display modes, window lifecycle events and idle inhibition.** Implemented for Linux X11/XCB
      and headless: `DisplayMode` + `PlatformServices::displayModes()` (XRandR enumeration with
      `computeRefreshMillihertz`), `FullscreenMode` (`Windowed`, `BorderlessFullscreen`,
      `ExclusiveFullscreen` with `_NET_WM_BYPASS_COMPOSITOR`), `WindowEventKind::Maximized` and
      `Occluded` (`PropertyNotify`/`VisibilityNotify` + focus tracking), and ref-counted
      `acquireIdleInhibit`/`releaseIdleInhibit`/`isIdleInhibited` (D-Bus
      `org.freedesktop.ScreenSaver` + `XScreenSaverSuspend` fallback). **Deferred**:
      Wayland/Win32/Cocoa/Android live validation (\ref doc_sdk_roadmap §5, §8).
- [x] **IME candidate-window spot anchors and live input-language events.** Implemented on X11/XCB:
      `setTextInputCursor()` updates XIM `XNSpotLocation` on both `X11Window` and `XcbXim`
      (`xcb-imdkit`), and XKB state/names events emit `WindowEventKind::InputLanguageChanged`
      mapped via `bcp47FromXkbGroupName`. **Deferred**: Wayland `set_cursor_rectangle` and
      Win32/Cocoa/Android live IME validation (\ref doc_sdk_roadmap §5, §8).
- [ ] Frame pacing and vsync hints belong to the graphics backend; a window that also promised them
      would have to know the API. Nothing to add here - this row exists so the absence is deliberate
      rather than forgotten.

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
  anchor (recorded by the null window), and `WindowEventKind::InputLanguageChanged` with a
  `LanguageEvent` BCP-47 tag reports keyboard language changes, with `Window::inputLanguage()`
  answering the current tag. The OS hooks behind the anchor (XIM spot location, Win32 IME, Wayland
  `set_cursor_rectangle`) and behind the language event are still adapters to write.
- **Owner and modality flags.** `Window::setOwner`/`owner()` and `Window::setModal`/`isModal()`
  are best-effort virtuals: the defaults do nothing / answer false, the null window records them
  in `WindowState`. The OS adapters (Win32 `EnableWindow`/`GWLP_HWNDPARENT`, X11
  `WM_TRANSIENT_FOR` plus grab, Cocoa sheets/modal sessions) are deferred.

## Platform service additions

- `Platform/SphPlatformServices.hpp` / `.cpp`: `PlatformServices` contract (monitors/work areas, power status, tray items, native dialog requests/results), `NullPlatformServices` recording implementation, placement helpers `monitorForPoint`, `fitsInWorkArea`, `placeInWorkArea`, and `createPlatformServices()` (`Platform/SphPlatformServicesFactory.cpp`) picking the platform adapter from the build defines; `[sepha][platform]`, `[sepha][platform][factory]`.

## Adapter and accessibility additions

- `Access/SphAtSpi.*`: transport-neutral AT-SPI roles/states/object paths, flat `AtSpiTree` validation, `AtSpiTransport` + `RecordingAtSpiTransport`, and `AtSpiServer` (children, roles, interfaces, actions/events); `[sepha][atspi]`.
- `Platform/SphClipboard.*`: format-to-bytes `ClipboardPayload`, `Clipboard` adapter contract and `NullClipboard` recorder; `[gui][richtext][a3]`.

- Platform adapters: `Platform/SphPlatformAdapters.*` (`applyNetWorkArea`, `parseSysfsPowerStatus`, clipboard URI/file-list path codecs), `Window::clipboard()` / `Window::beginNativeDrag` seams with `NullWindow` recording implementations, `ClipboardFormatFileList`; `[sepha][platform][adapter]`.

- Native modal/owner adapters on the Linux backends: `X11Window` (`XSetTransientForHint`, `_NET_WM_STATE_MODAL`) and `XcbWindow` (`WM_TRANSIENT_FOR`, `_NET_WM_STATE_MODAL`) implement `setOwner`/`owner`/`setModal`/`isModal`.

- Clipboard adapters: `SphX11Clipboard` and `SphXcbClipboard` (own connection, format<->atom, TARGETS listing, `pump()` serving SelectionRequest), `SphWin32Clipboard` (CF_UNICODETEXT/PNG/registered formats, CF_HDROP paths), `SphCocoaClipboard` (NSPasteboard), and `SphAndroidClipboard` (host JNI bridge callbacks).
- Drag/drop: X11/XCB XDND targets and sources (`XdndSelection` ownership, pointer target tracking, `XdndStatus`/`Finished`, SelectionRequest serving); Win32 `WM_DROPFILES` target plus OLE `DoDragDrop` source (`SphWin32Drag.*`); Cocoa `NSDraggingSession` source; Wayland `wl_data_device.start_drag` source; Android host hook.
- IME: X11 XIM (pre-edit callbacks + `Xutf8LookupString`), XCB XIM through `SphXcbXim` (`xcb-imdkit`), Wayland `zwp_text_input_v3` (`preedit_string`/`commit_string`/`done`, cursor rectangle), Cocoa `NSTextInputClient` (`SephaInputView`), Win32 `WM_IME_COMPOSITION`/`Imm*` composition and result strings.
- Clipboard: `SphWaylandWindow::clipboard()` (`WaylandClipboard`: `wl_data_device.set_selection` + `wl_data_source` to write, the selection `wl_data_offer` received through a pipe to read).
- Platform services: `SphLinuxPlatformServices` (XRandR monitors, sysfs power, tray bookkeeping, zenity dialog fallback with override handler), `SphWin32PlatformServices` (`EnumDisplayMonitors`, `GetSystemPowerStatus`, comdlg32/user32 dialogs), `SphCocoaPlatformServices` (`NSScreen`, `NSProcessInfo`, `NSOpenPanel`/`NSSavePanel`/`NSAlert`), `SphAndroidPlatformServices` (host-bridge providers with headless defaults; compiles on every host), `createPlatformServices()` factory.
- Modal/owner: Wayland `xdg_toplevel.set_parent`; Win32 `GWLP_HWNDPARENT` + `EnableWindow`; Cocoa child window/sheet; Android bookkeeping. X11/XCB use `WM_TRANSIENT_FOR` and `_NET_WM_STATE_MODAL`.
- Accessibility transport: `SphAtSpiDbus` (`DbusAtSpiTransport`, libdbus; safe stub when libdbus is absent) publishes per-node object paths and answers Accessible/Action calls.
- Remaining native gaps: Win32/Cocoa gamepad polling; the Win32/Cocoa/Android adapters are compile-guarded and review-verified only on the Linux host. X11/XCB composition falls back to `xkbcommon-compose` when no XIM server is present.
