// Sandbox menu: the composition root.
//
// Everything the player sees is declared in the modules under `scripts/`: `lib/` holds
// the localization and canvas helpers, `audio/` owns the sound state and `ui/` builds
// the screens and the menu bar. This file only chooses the order: the sound first (the
// settings screen reads its volumes), then the canvas, then the screens, then the bar
// that can switch between them.
//
// Two rules keep the modules free of things that belong in C++:
//
// * No visible string is written literally. Every caption is a localization key read
//   through `lib/localization`; a key the table does not have falls back to the key
//   itself, which is visible but never empty.
// * No layout constant pretends to be a theme. Captions take their font, size and
//   colour from the theme through `element: 'button'` / `role: 'heading'`, so a new
//   theme restyles the menu without touching a script.
//
// `require()` resolves a name against the resource root: `audio/sound` is
// `scripts/audio/sound.js`. The loader caches by name, and every module shares this
// realm, so a widget built in one module is an ordinary object in the others.

const Localization = require('Localization');

print(`Localization: ${Localization.count} key(s) loaded`);

const Sound = require('audio/sound');
Sound.initialise();

const Layout = require('lib/layout');
const Screens = require('ui/screens');
const Menu = require('ui/menu');
const Settings = require('ui/settings');
const MenuBar = require('ui/menu-bar');

Menu.build();
Settings.build();
MenuBar.build();
Settings.buildFooter();

// Start on the menu; the settings screen exists but is hidden.
Screens.showScreen('menu');
print(`Menu ready: ${Screens.screens.menu.widgets.length + Screens.screens.settings.widgets.length} widget(s)`);
