# Windowing, input and gamepads {#doc_tutorial_window_input}

*Sepha and Elv::Input: native windows, DPI scale, layout-independent keys, IME, action maps, gamepads, and scripted replay*

Status: guide - Audience: developers wiring window creation, input routing, gamepads, and
deterministic input testing through \ref mod_sepha and `Elv::Input`.

## 1. Document map

| Section | What you build |
|---|---|
| §2 | Creating a `Sph::Window`, handling DPI scale, and handing `SystemWindowInfo` to Kaldi |
| §3 | Draining events and separating `Scancode`, `KeyCode`, and IME text |
| §4 | Context-stacked action/axis mapping with `Elv::Input::InputMap` |
| §5 | Gamepads, haptics, relative pointer lock, cursors, clipboard, and `PlatformServices` |
| §6 | Deterministic replay with `Sph::InputScript` and `Window::injectEvent` |
| §7 | References |

## 2. Creating a window and bridging to Kaldi

`Sph::createWindow()` selects the best native backend at run time (`Wayland` if
`WAYLAND_DISPLAY` is set, otherwise `XCB`/`X11` on Linux, `Win32` on Windows, `Cocoa` on macOS,
`Android` on Android) and falls back to `NullWindow` when no backend or display exists:

```cpp
#include <Kaldi/KldNativeWindow.hpp>
#include <Sepha/SphWindowFactory.hpp>

Sph::WindowDescriptor desc;
desc.title = "My Game";
desc.width = 1280;
desc.height = 720;
desc.resizable = true;

std::unique_ptr<Sph::Window> window = Sph::createWindow(desc);
if (window->isValid()) {
    // Only valid while `window` is alive; pass this to KaldiContext / Kaldi backends.
    Kld::SystemWindowInfo native = window->nativeWindowInfo();
    const Sph::WindowScale scale = window->scale(); // physical px / logical px + text scale
    window->show();
}
```

Watch three invariants:

- **`isValid()` means "backed by a real OS drawable"**, not "non-null". `NullWindow` is a valid
  C++ object whose `isValid()` is `false`.
- **No `swapBuffers()` lives on `Sph::Window`.** Presentation belongs to the Kaldi backend.
- **Scale changes arrive as `WindowEventKind::ScaleChanged`.** Re-query `window->scale()` and
  update your viewport/DPI factors instead of assuming 96 dpi.

## 3. Event loop: physical keys vs logical keys vs IME text

Drain the event queue once per frame using the pattern in `Sandbox/AppSystem.hpp`. Sepha splits
keyboard input into three distinct channels so international layouts and IMEs work cleanly:

| Channel | Field / Event | Use it for |
|---|---|---|
| Physical key position | `KeyEvent::scancode` (`Sph::Scancode`) | Gameplay movement (`Scancode::W` stays the same finger on AZERTY/QWERTZ) |
| Logical key meaning | `KeyEvent::code` (`Sph::KeyCode`) | Menu shortcuts, navigation (`Enter`, `Escape`, arrows) |
| Composed text / IME | `TextEditingEvent`, `TextEvent` | Text inputs (only delivered after `window->setTextInputEnabled(true)`) |

Call `window->setTextInputEnabled(true)` only while a text field has focus (and anchor the
candidate popup with `window->setTextInputCursor()`). While gameplay is active, leave text
composition disabled so stray keys never trigger an OS IME bar. An empty `TextEditingEvent`
cancels composition without committing.

## 4. Action mapping with `Elv::Input::InputMap`

Avoid scattering raw `Scancode` checks across gameplay code. `Elv::Input::InputMap` binds
keys, mouse buttons, wheel notches, gamepad buttons, and gamepad axes to named actions inside
push/pop contexts:

```cpp
#include <Elvavena/Input/ElvInputMapping.hpp>

using namespace Elv::Input;

InputMap map;
map.setThresholds(0.35f, 0.25f); // hold seconds, double-tap window seconds
map.defineAction("move_forward", InputActionKind::Axis);
map.defineAction("jump", InputActionKind::Button);
map.defineAction("use", InputActionKind::Button);

map.bind("gameplay", "move_forward", { InputDevice::Key, /*W*/ 17, 1.0f });
map.bind("gameplay", "move_forward", { InputDevice::Key, /*S*/ 31, -1.0f });
map.bind("gameplay", "jump", { InputDevice::Key, /*Space*/ 57, 1.0f });
map.bind("gameplay", "use", { InputDevice::GamepadButton, 0, 1.0f });
map.pushContext("gameplay");

// Each raw event returns updated action snapshots (pressed, justPressed, doubleTap, etc.):
const std::vector<InputActionValue> changes =
    map.apply({ InputDevice::Key, 57, 1.0f });
// Each frame advances hold and double-tap timers:
const std::vector<InputActionValue> timed = map.tick(deltaTime);

// Persist user keybinds to text and reload on next launch:
const std::string saved = map.serialize();
```

Push `"pause"` or `"dialogue"` on top when opening overlays so gameplay bindings stop firing
while modal UI owns input, then `popContext()` on close.

## 5. Gamepads, pointer lock, cursors and platform services

- **Gamepads and haptics (Linux `evdev`):** `Sph::GamepadManager` watches hotplug via `inotify`,
  emits `EventKind::GamepadDevice`, translates sticks/triggers with radial and trigger deadzones
  via `GamepadTranslator`, and drives `FF_RUMBLE` feedback. Win32 and Cocoa gamepad polling are
  deferred (\ref doc_sdk_roadmap §5, §8).
- **Pointer and cursors:** Toggle cursor visibility with `window->setCursorVisible(false)` when
  drawing a themed game cursor (or enable relative pointer accumulation via
  `RelativePointerAccumulator` for first-person cameras).
- **Modal windows:** `window->setOwner()` and `window->setModal()` expose best-effort native
  parent/modal hints (`WM_TRANSIENT_FOR` / `xdg_toplevel.set_parent` / `GWLP_HWNDPARENT`).
- **Clipboard, drag-drop and OS services:** `Sph::Clipboard` handles format-to-bytes payloads;
  `Sph::createPlatformServices()` exposes monitors, work areas, display modes, battery/power
  status, native file dialogs, tray items, and idle inhibition (useful during cutscenes).

## 6. Deterministic testing with `Sph::InputScript`

`Sph::InputScript` parses a strict line-based grammar (`key`, `text`, `textediting`, `move`,
`rawmove`, `click`, `wheel`, `dragenter`, `dragover`, `dragleave`, `drop`, `language`, `touch`,
`gamepad`, `gesture`, `resize`, `wait`, `close`) and feeds synthetic events into
`window->injectEvent()`:

```text
move 400 300
click left 400 300
key w down
wait 0.1
key w up
text "Grace"
close
```

Because `drainEvents()` processes injected events identically to real OS events, automated tests
and `Sandbox --headless --steps` exercise the exact same dispatch path as a live player.

## 7. References

- \ref doc_tutorial_game_roadmap — full application shell and shutdown order (`AppSystem`).
- \ref doc_gui_control_model — how GUI focus, pop-ups, and text fields consume Sepha events.
- \ref doc_sdk_roadmap — platform backend validation matrix (Wayland, Win32, Cocoa, Android).
- \ref mod_sepha, \ref mod_elvavena, \ref mod_sandbox — module status, input adapters, and TODOs.
