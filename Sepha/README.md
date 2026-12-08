\page mod_sepha Sepha

# Sepha

![Mascot](Sepha.jpg)

Sepha is the window layer: one abstract class for a drawable and its event stream, one
implementation per windowing system, and one factory that decides which of them a host gets.
It is the hand-rolled replacement for the windowing library the application used to depend on -
window creation, events, keyboard and mouse input, text input, fullscreen and the native handles
a Kaldi backend is created from, with no third-party windowing library in the middle.

**Status: partial.** The contract, the factory and the platform-independent window exist and are
tested. **No native backend has landed yet**, so on every host the factory currently hands back
the null window; that is the next piece of work, not a placeholder.

## Build and consumption

| Item | Value |
|---|---|
| qmake target | `Sepha` (`TEMPLATE = lib`, `CONFIG += shared c++2a`, no Qt) |
| Export macro | `MH_SEPHA_EXPORT` while building, `MH_SEPHA_API` for consumers |
| Consumer hook | `include(Sepha/Sepha.pri)` adds the include path and `-lSepha` |
| Dependency | **Kaldi - headers only**: `Kaldi/KldNativeWindow.hpp` defines the `Kld::SystemWindowInfo` descriptor this module produces, and Sepha links no Kaldi library. Elvavena, for the export and pointer macros every module shares. Nothing else: a native backend adds its own windowing library (`xcb`, `wayland-client`, `user32`, `Cocoa`), never a library of ours |
| Optional dependencies | Per-platform backend, gated by `MH_SEPHA_HAS_<SYSTEM>`, the same shape Euphemy uses for io_uring and Haruka for PortAudio |

## Implemented

| Header | Contents |
|---|---|
| `SphWindow.hpp` | The contract. `Window` - the abstract class: `nativeWindowInfo()`, `clientSize()`/`resize()`, `position()`/`move()`, `setTitle()`, `show()`/`hide()`/`isVisible()`, `setFullscreen()`/`isFullscreen()`, `setCursorVisible()`, `setTextInputEnabled()`, `pollEvent()`/`waitForEvents()`, `requestClose()`, plus `backendName()`, `system()` and the `isValid() == nativeWindowInfo().usable()` invariant. It also owns the input vocabulary: `KeyCode`, `KeyModifier(s)`, `MouseButton`, and the payloads one `Event` carries |
| `SphWindowFactory.hpp` / `.cpp` | `WindowDescriptor`, `createWindow()` (native, else null), `createNativeWindow()` (`nullptr` when this build has no backend), `createNullWindow()`, `nativeBackendName()`, `nativeBackendAvailable()` |
| `Platform/SphNullWindow.hpp` / `.cpp` | `NullWindow` - the window that exists everywhere and draws nowhere: it records what it is told, reports no drawable and no events, and turns one `requestClose()` into one `Quit` |
| `SephaLib.hpp` | The export macro |

## Design notes

- **One Kaldi dependency, and it is a struct.** `nativeWindowInfo()` returns
  `Kld::SystemWindowInfo`; that is the entire coupling between the window layer and the renderer.
  The window produces the descriptor, Lotte passes it to a backend, and neither end knows the
  other. `Kaldi/KldNativeWindow.hpp` explains why the descriptor is a plain aggregate.
- **No `swapBuffers()`.** Which call presents a frame depends on the graphics API, not on the
  window, so presenting stays with the backend that owns the surface.
- **Keys are Sepha's own vocabulary, deliberately aligned with Lotte's.** Sepha sits below every
  consumer, so it cannot include `Lotte/Gui/Core/LteKeyEvent.hpp`; the two sets share the modifier
  bit values and the `character` convention so a host's adapter is a table lookup. The file block
  of `SphWindow.hpp` records the finding, as `docs/REUSE.md` §3.2 asks.
- **`isValid()` is a statement about the OS window**, not about the object: the null window is a
  perfectly good object with no window behind it, which is how a host tells "headless on purpose"
  from "the backend could not create one".

## TODOs and known gaps

- [ ] **A first native backend.** X11 (XCB) is the smallest step that makes the module useful: it
      can report `Kld::WindowSystem::X11` with a `Display*`/`Window` pair, which is what GLX and
      `VK_KHR_xlib_surface` were already tested against. It needs its `Sepha.pro` block, the
      pkg-config probe, `Platform/SphX11Window.{hpp,cpp}`, and one branch in
      `SphWindowFactory.cpp`.
- [ ] Wayland, Win32, Cocoa and Android backends. Each needs its own event translation table
      (keysyms, virtual keys, `NSEvent`, `AInputEvent`), and the Android one needs the
      `ANativeWindow` acquisition dance that no desktop backend has.
- [ ] Physical key identification. `KeyCode` names keys by *meaning*, so a game that wants
      "the key where Z is on QWERTY" cannot ask for it. SDL separates the scancode from the
      keycode for this reason; Sepha does not model it yet.
- [ ] Scripted input, and rolling the application's headless mode onto it. The step format drives
      the real event handlers by fabricating input events; a `NullWindow` (or a native one) that
      accepts a queue of synthetic events would let that run through `pollEvent()` instead of
      beside it.
- [ ] Touch, gamepad, drag-and-drop and gesture input are not modelled. The application this
      replaces has empty handlers for all of them, so nothing regresses by leaving them out;
      the two that are actually missing for a finished GUI are multi-touch and IME pre-edit
      positioning on the Android/Cocoa side.
- [ ] Frame pacing and vsync hints belong to the graphics backend; a window that also promised
      them would have to know the API. Nothing to add here - this row exists so the absence is
      deliberate rather than forgotten.
